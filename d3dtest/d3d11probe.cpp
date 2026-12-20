// d3d11probe - FL11_0 / SM5 rendering verification on the TopazGpuW (Adreno 660) UMD.
// Creates a D3D11 FL11_0 device through our D3D11 DDI (TOPAZ_D3D11=1), compiles vs_5_0/ps_5_0
// shaders with d3dcompiler, draws full-screen triangles (SV_VertexID, VB+input layout with
// interpolation, constant buffer, texture+sampler), copies the 64x64 RTV to a staging texture
// and verifies the pixel colors.  Also checks that unsupported D3D11 stages (compute/GS)
// fail cleanly without crashing.
#include <windows.h>
#include <d3d11.h>
#include <dxgi.h>
#include <d3dcompiler.h>
#include <stdio.h>
#include <string.h>
#include "t19_shader.inc"
#include "t23_shader.inc"

static int g_pass = 0, g_fail = 0;

static void print_addr(void *a)
{
    HMODULE m = nullptr;
    char name[MAX_PATH] = "?";
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           (LPCSTR)a, &m)) {
        GetModuleFileNameA(m, name, sizeof(name));
    }
    const char *base = strrchr(name, '\\');
    printf("  %s+0x%llx\n", base ? base + 1 : name, (unsigned long long)((char *)a - (char *)m));
}

static LONG WINAPI crash_handler(EXCEPTION_POINTERS *ep)
{
    printf("EXCEPTION %08lx at", (unsigned long)ep->ExceptionRecord->ExceptionCode);
    print_addr(ep->ExceptionRecord->ExceptionAddress);
    if (ep->ExceptionRecord->NumberParameters >= 2) {
        printf("  access %llu addr %llx\n", (unsigned long long)ep->ExceptionRecord->ExceptionInformation[0],
               (unsigned long long)ep->ExceptionRecord->ExceptionInformation[1]);
    }
    CONTEXT c = *ep->ContextRecord;
    for (int i = 0; i < 48 && c.Pc; i++) {
        print_addr((void *)c.Pc);
        DWORD64 image = 0;
        PRUNTIME_FUNCTION f = RtlLookupFunctionEntry(c.Pc, &image, nullptr);
        if (!f) {
            c.Pc = c.Lr;
            c.Lr = 0;
            continue;
        }
        void *handler_data;
        DWORD64 frame;
        RtlVirtualUnwind(UNW_FLAG_NHANDLER, image, c.Pc, f, &c, &handler_data, &frame, nullptr);
    }
    fflush(stdout);
    return EXCEPTION_CONTINUE_SEARCH;
}

static int g_blob_no = 0;

static ID3DBlob *compile_hlsl(const char *src, const char *entry, const char *profile)
{
    ID3DBlob *blob = nullptr, *err = nullptr;
    HRESULT hr = D3DCompile(src, strlen(src), "d3d11probe.hlsl", nullptr, nullptr, entry, profile, 0, 0,
                            &blob, &err);
    printf("    D3DCompile(%s/%s) hr=%08lx size=%zu\n", entry, profile, (unsigned long)hr,
           blob ? blob->GetBufferSize() : 0);
    if (FAILED(hr) && err) {
        printf("      %.*s\n", (int)err->GetBufferSize(), (const char *)err->GetBufferPointer());
    }
    if (err) err->Release();
    if (FAILED(hr)) {
        if (blob) blob->Release();
        return nullptr;
    }
    if (blob) {
        char path[260];
        snprintf(path, sizeof(path), "C:\\ProgramData\\topaz\\dxbc_%02d_%s_%s.bin",
                 ++g_blob_no, entry, profile);
        FILE *f = fopen(path, "wb");
        if (f) {
            fwrite(blob->GetBufferPointer(), 1, blob->GetBufferSize(), f);
            fclose(f);
        }
    }
    return blob;
}

static void dump_dxbc(ID3DBlob *blob, const char *tag, int mode)
{
    if (!blob) return;
    ID3DBlob *dis = nullptr;
    HRESULT hd = D3DDisassemble(blob->GetBufferPointer(), blob->GetBufferSize(), 0, nullptr, &dis);
    printf("    D3DDisassemble(%s) hr=%08lx size=%zu mode=%d\n", tag, (unsigned long)hd,
           dis ? dis->GetBufferSize() : 0, mode);
    if (!dis) return;
    const char *txt = (const char *)dis->GetBufferPointer();
    size_t n = dis->GetBufferSize();
    char line[512];
    int li = 0;
    static const char *keys[] = {
        "switch", "case", "default", "endswitch", "loop", "break", "continue",
        "if_", "else", "endif", "bufinfo", "dcl_", "store_", "ld_", "ret", "discard",
        "numthreads", nullptr
    };
    for (size_t i = 0; i <= n; i++) {
        char ch = (i < n) ? txt[i] : '\n';
        if (ch == '\r') continue;
        if (ch == '\n' || li >= (int)sizeof(line) - 1) {
            line[li] = 0;
            if (li > 0) {
                int show = (mode == 0);
                if (mode == 1) {
                    for (int k = 0; keys[k]; k++) {
                        if (strstr(line, keys[k])) { show = 1; break; }
                    }
                }
                if (show) {
                    if (li > 300) line[300] = 0;
                    printf("      | %s\n", line);
                }
            }
            li = 0;
            continue;
        }
        line[li++] = ch;
    }
    dis->Release();
}

static ID3D11Buffer *make_uav_buf(ID3D11Device *dev, UINT bytes, UINT misc, UINT stride,
                                  const void *init, const char *tag)
{
    D3D11_BUFFER_DESC bd = {};
    bd.ByteWidth = bytes;
    bd.Usage = D3D11_USAGE_DEFAULT;
    bd.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
    bd.MiscFlags = misc;
    bd.StructureByteStride = stride;
    D3D11_SUBRESOURCE_DATA sd = {};
    sd.pSysMem = init;
    ID3D11Buffer *b = nullptr;
    HRESULT hr = dev->CreateBuffer(&bd, init ? &sd : nullptr, &b);
    printf("    CreateBuffer(%s %uB) hr=%08lx buf=%p\n", tag, bytes, (unsigned long)hr, (void *)b);
    if (FAILED(hr)) return nullptr;
    return b;
}

static ID3D11Buffer *make_stg_buf(ID3D11Device *dev, UINT bytes, const char *tag)
{
    D3D11_BUFFER_DESC sd = {};
    sd.ByteWidth = bytes;
    sd.Usage = D3D11_USAGE_STAGING;
    sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ID3D11Buffer *s = nullptr;
    HRESULT hr = dev->CreateBuffer(&sd, nullptr, &s);
    printf("    CreateBuffer(%s stg %uB) hr=%08lx stg=%p\n", tag, bytes, (unsigned long)hr, (void *)s);
    if (FAILED(hr)) return nullptr;
    return s;
}

static ID3D11UnorderedAccessView *make_uav(ID3D11Device *dev, ID3D11Buffer *buf,
    DXGI_FORMAT fmt, UINT first, UINT num, UINT flags, const char *tag)
{
    D3D11_UNORDERED_ACCESS_VIEW_DESC ud = {};
    ud.Format = fmt;
    ud.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
    ud.Buffer.FirstElement = first;
    ud.Buffer.NumElements = num;
    ud.Buffer.Flags = flags;
    ID3D11UnorderedAccessView *u = nullptr;
    HRESULT hr = buf ? dev->CreateUnorderedAccessView(buf, &ud, &u) : E_FAIL;
    printf("    CreateUAV(%s) hr=%08lx uav=%p\n", tag, (unsigned long)hr, (void *)u);
    if (FAILED(hr)) return nullptr;
    return u;
}

static ID3D11UnorderedAccessView *make_uav_tex(ID3D11Device *dev, ID3D11Resource *tex,
    D3D11_UAV_DIMENSION vdim, DXGI_FORMAT fmt, UINT mip, UINT first, UINT count, const char *tag)
{
    D3D11_UNORDERED_ACCESS_VIEW_DESC ud = {};
    ud.Format = fmt;
    ud.ViewDimension = vdim;
    switch (vdim) {
    case D3D11_UAV_DIMENSION_TEXTURE1D:
        ud.Texture1D.MipSlice = mip;
        break;
    case D3D11_UAV_DIMENSION_TEXTURE1DARRAY:
        ud.Texture1DArray.MipSlice = mip;
        ud.Texture1DArray.FirstArraySlice = first;
        ud.Texture1DArray.ArraySize = count;
        break;
    case D3D11_UAV_DIMENSION_TEXTURE2D:
        ud.Texture2D.MipSlice = mip;
        break;
    case D3D11_UAV_DIMENSION_TEXTURE2DARRAY:
        ud.Texture2DArray.MipSlice = mip;
        ud.Texture2DArray.FirstArraySlice = first;
        ud.Texture2DArray.ArraySize = count;
        break;
    case D3D11_UAV_DIMENSION_TEXTURE3D:
        ud.Texture3D.MipSlice = mip;
        ud.Texture3D.FirstWSlice = first;
        ud.Texture3D.WSize = count;
        break;
    default:
        break;
    }
    ID3D11UnorderedAccessView *u = nullptr;
    HRESULT hr = tex ? dev->CreateUnorderedAccessView(tex, &ud, &u) : E_FAIL;
    printf("    CreateUAVTex(%s vdim=%d fmt=%u mip=%u first=%u count=%u) hr=%08lx uav=%p\n",
           tag, (int)vdim, (unsigned)fmt, mip, first, count, (unsigned long)hr, (void *)u);
    if (FAILED(hr)) return nullptr;
    return u;
}

static bool make_tex2d_uav_pair(ID3D11Device *dev, UINT w, UINT height, DXGI_FORMAT fmt,
                                ID3D11Texture2D **tex, ID3D11Texture2D **stg,
                                ID3D11UnorderedAccessView **uav, const char *tag)
{
    *tex = nullptr; *stg = nullptr; *uav = nullptr;
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = w; td.Height = height; td.MipLevels = 1; td.ArraySize = 1;
    td.Format = fmt; td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT; td.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
    HRESULT hr = dev->CreateTexture2D(&td, nullptr, tex);
    printf("    CreateTexture2D(%s %ux%u fmt=%d uav) hr=%08lx tex=%p\n",
           tag, w, height, (int)fmt, (unsigned long)hr, (void *)*tex);
    if (FAILED(hr) || !*tex) return false;
    td.Usage = D3D11_USAGE_STAGING; td.BindFlags = 0; td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    hr = dev->CreateTexture2D(&td, nullptr, stg);
    printf("    CreateTexture2D(%s stg) hr=%08lx stg=%p\n", tag, (unsigned long)hr, (void *)*stg);
    if (FAILED(hr) || !*stg) return false;
    *uav = make_uav_tex(dev, *tex, D3D11_UAV_DIMENSION_TEXTURE2D, fmt, 0, 0, 0, tag);
    return *uav != nullptr;
}

static ID3D11Buffer *make_srv_buf(ID3D11Device *dev, UINT bytes, UINT misc, UINT stride,
                                  const void *init, const char *tag)
{
    D3D11_BUFFER_DESC bd = {};
    bd.ByteWidth = bytes;
    bd.Usage = D3D11_USAGE_DEFAULT;
    bd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    bd.MiscFlags = misc;
    bd.StructureByteStride = stride;
    D3D11_SUBRESOURCE_DATA sd = {};
    sd.pSysMem = init;
    ID3D11Buffer *b = nullptr;
    HRESULT hr = dev->CreateBuffer(&bd, init ? &sd : nullptr, &b);
    printf("    CreateBuffer(%s %uB) hr=%08lx buf=%p\n", tag, bytes, (unsigned long)hr, (void *)b);
    if (FAILED(hr)) return nullptr;
    return b;
}

static ID3D11ShaderResourceView *make_srv(ID3D11Device *dev, ID3D11Buffer *buf,
    bool raw, DXGI_FORMAT fmt, UINT first, UINT num, const char *tag)
{
    D3D11_SHADER_RESOURCE_VIEW_DESC sd = {};
    sd.Format = fmt;
    if (raw) {
        sd.ViewDimension = D3D11_SRV_DIMENSION_BUFFEREX;
        sd.BufferEx.FirstElement = first;
        sd.BufferEx.NumElements = num;
        sd.BufferEx.Flags = D3D11_BUFFEREX_SRV_FLAG_RAW;
    } else {
        sd.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
        sd.Buffer.FirstElement = first;
        sd.Buffer.NumElements = num;
    }
    ID3D11ShaderResourceView *s = nullptr;
    HRESULT hr = buf ? dev->CreateShaderResourceView(buf, &sd, &s) : E_FAIL;
    printf("    CreateSRV(%s raw=%d first=%u num=%u) hr=%08lx srv=%p\n",
           tag, raw ? 1 : 0, first, num, (unsigned long)hr, (void *)s);
    if (FAILED(hr)) return nullptr;
    return s;
}

static bool rb_words(ID3D11DeviceContext *ctx, ID3D11Buffer *buf, ID3D11Buffer *stg,
                     UINT bytes, unsigned *out, const char *tag)
{
    ctx->CopyResource(stg, buf);
    ctx->Flush();
    D3D11_MAPPED_SUBRESOURCE m = {};
    HRESULT hr = ctx->Map(stg, 0, D3D11_MAP_READ, 0, &m);
    if (FAILED(hr)) {
        printf("    Map(%s) hr=%08lx\n", tag, (unsigned long)hr);
        return false;
    }
    memcpy(out, m.pData, bytes);
    ctx->Unmap(stg, 0);
    return true;
}

static int check_words(const char *tag, const unsigned *got, const unsigned *exp, int n, int *shown)
{
    int bad = 0;
    for (int i = 0; i < n; i++) {
        if (got[i] != exp[i]) {
            bad++;
            if (*shown < 16) {
                printf("    MISMATCH %s[%d] exp=%08x got=%08x\n", tag, i, exp[i], got[i]);
                (*shown)++;
            }
        }
    }
    return bad;
}

struct Target {
    ID3D11Texture2D *rt = nullptr;
    ID3D11RenderTargetView *rtv = nullptr;
    ID3D11Texture2D *staging = nullptr;
};

static bool create_target(ID3D11Device *dev, Target *t)
{
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = 64;
    td.Height = 64;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_RENDER_TARGET;
    HRESULT hr = dev->CreateTexture2D(&td, nullptr, &t->rt);
    printf("  CreateTexture2D(RT): hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr)) return false;
    hr = dev->CreateRenderTargetView(t->rt, nullptr, &t->rtv);
    printf("  CreateRenderTargetView: hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr)) return false;
    td.Usage = D3D11_USAGE_STAGING;
    td.BindFlags = 0;
    td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    hr = dev->CreateTexture2D(&td, nullptr, &t->staging);
    printf("  CreateTexture2D(staging): hr=%08lx\n", (unsigned long)hr);
    return SUCCEEDED(hr);
}

static bool read_pixels(ID3D11DeviceContext *ctx, Target *t, unsigned *p00, unsigned *pmid, unsigned *p63)
{
    ctx->CopyResource(t->staging, t->rt);
    ctx->Flush();
    D3D11_MAPPED_SUBRESOURCE m = {};
    HRESULT hr = ctx->Map(t->staging, 0, D3D11_MAP_READ, 0, &m);
    if (FAILED(hr)) {
        printf("  Map(staging) hr=%08lx\n", (unsigned long)hr);
        return false;
    }
    *p00 = *(unsigned *)m.pData;
    *pmid = *(unsigned *)((char *)m.pData + 32 * m.RowPitch + 32 * 4);
    *p63 = *(unsigned *)((char *)m.pData + 63 * m.RowPitch + 63 * 4);
    ctx->Unmap(t->staging, 0);
    return true;
}

static bool near_rgba(unsigned px, int r, int g, int b, int a, int tol)
{
    int gr = px & 0xff, gg = (px >> 8) & 0xff, gb = (px >> 16) & 0xff, ga = (px >> 24) & 0xff;
    return abs(gr - r) <= tol && abs(gg - g) <= tol && abs(gb - b) <= tol && abs(ga - a) <= tol;
}

static void report_pixel(const char *name, unsigned px, bool ok)
{
    printf("    %s: pixel=%08x (R=%u G=%u B=%u A=%u) -> %s\n", name, px, px & 0xff, (px >> 8) & 0xff,
           (px >> 16) & 0xff, (px >> 24) & 0xff, ok ? "OK" : "MISMATCH");
}

static const char HLSL_SVID[] =
    "float4 vs(uint id : SV_VertexID) : SV_Position {\n"
    "  float2 p = float2((id << 1) & 2, id & 2);\n"
    "  return float4(p * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);\n"
    "}\n"
    "float4 ps() : SV_Target { return float4(1.0, 0.5, 0.25, 1.0); }\n";

static const char HLSL_VB_IL[] =
    "struct VSIn { float3 pos : POSITION; float4 col : COLOR0; };\n"
    "struct PSIn { float4 pos : SV_Position; float4 col : COLOR0; };\n"
    "PSIn vs(VSIn i) { PSIn o; o.pos = float4(i.pos, 1.0); o.col = i.col; return o; }\n"
    "float4 ps(PSIn i) : SV_Target { return i.col; }\n";

static const char HLSL_CB[] =
    "cbuffer Params : register(b0) { float4 tint; };\n"
    "float4 vs(uint id : SV_VertexID) : SV_Position {\n"
    "  float2 p = float2((id << 1) & 2, id & 2);\n"
    "  return float4(p * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);\n"
    "}\n"
    "float4 ps() : SV_Target { return tint * float4(1.0, 0.5, 0.25, 1.0); }\n";

static const char HLSL_TEX[] =
    "Texture2D tex : register(t0);\n"
    "SamplerState smp : register(s0);\n"
    "struct PSIn { float4 pos : SV_Position; float2 uv : TEXCOORD0; };\n"
    "PSIn vs(uint id : SV_VertexID) {\n"
    "  float2 p = float2((id << 1) & 2, id & 2);\n"
    "  PSIn o;\n"
    "  o.pos = float4(p * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);\n"
    "  o.uv = p;\n"
    "  return o;\n"
    "}\n"
    "float4 ps(PSIn i) : SV_Target { return tex.Sample(smp, i.uv); }\n";

static const char HLSL_CS[] = "[numthreads(1,1,1)] void cs() { }\n";

static const char HLSL_CS2[] =
    "RWStructuredBuffer<uint> outBuf : register(u0);\n"
    "[numthreads(4,1,1)]\n"
    "void cs(uint3 tid : SV_GroupThreadID, uint3 gid : SV_GroupID, uint3 did : SV_DispatchThreadID, uint gi : SV_GroupIndex) {\n"
    "  outBuf[did.x] = did.x * 1000u + gid.x * 100u + gi * 10u + tid.x;\n"
    "}\n";

static const char HLSL_CS_ATOMIC_UAV[] =
    "RWStructuredBuffer<uint> u0 : register(u0);\n"
    "RWStructuredBuffer<int>  u1 : register(u1);\n"
    "RWByteAddressBuffer      u2 : register(u2);\n"
    "RWStructuredBuffer<uint> res : register(u3);\n"
    "[numthreads(16,1,1)]\n"
    "void cs(uint3 tid : SV_GroupThreadID) {\n"
    "  uint t = tid.x;\n"
    "  uint old;\n"
    "  InterlockedAdd(u0[0u*16u+t], t + 1u, old); res[0u*16u+t] = old;\n"
    "  InterlockedAnd(u0[1u*16u+t], 0x0FF0FF0Fu, old); res[1u*16u+t] = old;\n"
    "  InterlockedOr(u0[2u*16u+t], 0xF000F000u, old); res[2u*16u+t] = old;\n"
    "  InterlockedXor(u0[3u*16u+t], 0xAAAA0000u, old); res[3u*16u+t] = old;\n"
    "  InterlockedMin(u0[4u*16u+t], 500u, old); res[4u*16u+t] = old;\n"
    "  InterlockedMax(u0[5u*16u+t], 2000u, old); res[5u*16u+t] = old;\n"
    "  InterlockedExchange(u0[6u*16u+t], 0xDEAD0000u + t, old); res[6u*16u+t] = old;\n"
    "  InterlockedCompareExchange(u0[7u*16u+t], 0x10000u + t, 0x9000u + t, old); res[7u*16u+t] = old;\n"
    "  InterlockedCompareExchange(u0[8u*16u+t], 0x1111u, 0x12345678u, old); res[8u*16u+t] = old;\n"
    "  InterlockedCompareStore(u0[9u*16u+t], 0x7000u + t, 0x8000u + t);\n"
    "  InterlockedCompareStore(u0[10u*16u+t], 0x2222u, 0x3333u);\n"
    "  InterlockedAnd(u0[11u*16u+t], 0x0FF0FF0Fu);\n"
    "  InterlockedOr(u0[12u*16u+t], 0xF000F000u);\n"
    "  InterlockedXor(u0[13u*16u+t], 0xAAAA0000u);\n"
    "  InterlockedMin(u0[14u*16u+t], 500u);\n"
    "  InterlockedMax(u0[15u*16u+t], 2000u);\n"
    "  InterlockedAdd(u0[256u], t + 1u);\n"
    "  InterlockedAnd(u0[257u], ~(1u << t));\n"
    "  InterlockedOr(u0[258u], 1u << t);\n"
    "  InterlockedXor(u0[259u], (t + 1u) * 0x01010101u);\n"
    "  InterlockedMin(u0[260u], 1000u + t);\n"
    "  InterlockedMax(u0[261u], 1000u + t);\n"
    "  int iold;\n"
    "  InterlockedMin(u1[0u*16u+t], -50, iold); res[160u+0u*16u+t] = (uint)iold;\n"
    "  InterlockedMax(u1[1u*16u+t], -50, iold); res[160u+1u*16u+t] = (uint)iold;\n"
    "  InterlockedMin(u1[2u*16u+t], 500);\n"
    "  InterlockedMax(u1[3u*16u+t], 500);\n"
    "  uint rold;\n"
    "  u2.InterlockedAdd(t*4u, 1000u + t, rold); res[192u+t] = rold;\n"
    "  u2.InterlockedOr(64u + t*4u, 0x0F0F000Fu, rold); res[208u+t] = rold;\n"
    "  u2.InterlockedCompareExchange(128u + t*4u, 0x1000u + t, 0x2000u + t, rold); res[224u+t] = rold;\n"
    "  u2.InterlockedExchange(192u + t*4u, 0xFFFFFFFFu - t, rold); res[240u+t] = rold;\n"
    "  u2.InterlockedAdd(256u, t + 1u);\n"
    "  u2.Store(320u + t*4u, u2.Load(320u + t*4u) + 7u);\n"
    "  u2.InterlockedCompareStore(384u + t*4u, 0x5000u + t, 0x6000u + t);\n"
    "  u2.InterlockedCompareStore(448u + t*4u, 0x7777u, 0x8888u);\n"
    "}\n";

static const char HLSL_CS_TYPED_UAV[] =
    "RWBuffer<uint> ub : register(u0);\n"
    "RWBuffer<float> fb : register(u1);\n"
    "RWBuffer<int> ib : register(u2);\n"
    "RWStructuredBuffer<uint> res : register(u3);\n"
    "RWStructuredBuffer<float> fres : register(u4);\n"
    "[numthreads(16,1,1)]\n"
    "void cs(uint3 tid : SV_GroupThreadID) {\n"
    "  uint t = tid.x;\n"
    "  uint u = ub[t];\n"
    "  ub[t] = u + 100u;\n"
    "  uint u2 = ub[16u + t];\n"
    "  ub[16u + t] = u2 ^ 0x5A5A0000u;\n"
    "  float f = fb[t];\n"
    "  fb[t] = f * 2.0f + 1.0f;\n"
    "  float g = fb[16u + t];\n"
    "  fb[16u + t] = -g;\n"
    "  int iv = ib[32u + t];\n"
    "  ib[32u + t] = iv + (int)t;\n"
    "  uint old;\n"
    "  InterlockedAdd(ub[48u + t], t + 1u, old); res[48u + t] = old;\n"
    "  InterlockedCompareExchange(ub[64u + t], 0x1000u + t, 0x2000u + t, old); res[64u + t] = old;\n"
    "  InterlockedCompareExchange(ub[80u + t], 0x9999u, 0x7777u, old); res[80u + t] = old;\n"
    "  int iold;\n"
    "  InterlockedMin(ib[96u + t], -5, iold); res[96u + t] = (uint)iold;\n"
    "  InterlockedMax(ib[112u + t], 50, iold); res[112u + t] = (uint)iold;\n"
    "  res[t] = ub[t];\n"
    "  res[16u + t] = ub[16u + t];\n"
    "  res[32u + t] = (uint)ib[32u + t];\n"
    "  res[128u + t] = ub[48u + t];\n"
    "  res[144u + t] = ub[64u + t];\n"
    "  res[160u + t] = ub[80u + t];\n"
    "  res[176u + t] = (uint)ib[96u + t];\n"
    "  res[192u + t] = (uint)ib[112u + t];\n"
    "  fres[t] = fb[t];\n"
    "  fres[16u + t] = fb[16u + t];\n"
    "  res[208u + t] = ub[256u + t];\n"
    "  ub[256u + t] = ub[256u + t] + 0x100u;\n"
    "  res[224u + t] = ub[256u + t];\n"
    "  res[240u + t] = ub[272u + t];\n"
    "}\n";

static const char HLSL_CS_TGSM[] =
    "RWStructuredBuffer<uint> outb : register(u0);\n"
    "groupshared uint raw0;\n"
    "groupshared uint raw1;\n"
    "groupshared uint raw2;\n"
    "groupshared uint arr[32];\n"
    "struct Pair { uint a; uint b; };\n"
    "groupshared Pair pairs[16];\n"
    "[numthreads(16,1,1)]\n"
    "void cs(uint3 tid : SV_GroupThreadID) {\n"
    "  uint t = tid.x;\n"
    "  if (t == 0) { raw0 = 0u; raw1 = 0x55AA0000u; raw2 = 0xCAFEBABEu; }\n"
    "  arr[t] = 100u + t;\n"
    "  arr[16u + t] = 200u + t * 2u;\n"
    "  pairs[t].a = 0x1000u + t;\n"
    "  pairs[t].b = 0x2000u + t;\n"
    "  GroupMemoryBarrierWithGroupSync();\n"
    "  InterlockedOr(pairs[t].a, 0x00F00000u);\n"
    "  InterlockedAdd(pairs[t].b, 0x10u);\n"
    "  uint old;\n"
    "  InterlockedAdd(raw0, 1u, old);\n"
    "  outb[64u + t] = old;\n"
    "  GroupMemoryBarrierWithGroupSync();\n"
    "  outb[t] = arr[15u - t];\n"
    "  outb[16u + t] = arr[16u + ((t + 3u) & 15u)];\n"
    "  outb[32u + t] = pairs[t].a;\n"
    "  outb[48u + t] = pairs[t].b;\n"
    "  if (t == 0) { outb[80u] = raw0; outb[81u] = raw1; outb[82u] = raw2; }\n"
    "}\n";

static const char HLSL_CS_UAV_MULTI[] =
    "struct Pair { uint a; uint b; };\n"
    "RWStructuredBuffer<uint4> u0 : register(u0);\n"
    "RWByteAddressBuffer u1 : register(u1);\n"
    "RWStructuredBuffer<Pair> u2 : register(u2);\n"
    "RWStructuredBuffer<uint> outb : register(u3);\n"
    "[numthreads(8,1,1)]\n"
    "void cs(uint3 tid : SV_GroupThreadID) {\n"
    "  uint t = tid.x;\n"
    "  uint4 v = u0[t];\n"
    "  uint4 w = uint4(v.w, v.z, v.y, v.x) + uint4(t, t + 1u, t + 1u, t * 2u);\n"
    "  u0[8u + t] = w;\n"
    "  uint4 p = u0[16u + t];\n"
    "  u1.Store4(t * 16u, p);\n"
    "  uint2 a = u1.Load2(128u + t * 8u);\n"
    "  uint3 b = u1.Load3(256u + t * 12u);\n"
    "  uint4 c = u1.Load4(384u + t * 16u);\n"
    "  u1.Store2(512u + t * 8u, a.yx);\n"
    "  u1.Store3(640u + t * 12u, b.zyx);\n"
    "  u1.Store4(768u + t * 16u, c.wzyx);\n"
    "  Pair pr = u2[t];\n"
    "  pr.a += 1u;\n"
    "  pr.b ^= 0xFFFF0000u;\n"
    "  u2[8u + t] = pr;\n"
    "  GroupMemoryBarrierWithGroupSync();\n"
    "  outb[t] = u0[t].w;\n"
    "  outb[8u + t] = u0[8u + t].z;\n"
    "  outb[16u + t] = a.x ^ (a.y << 16);\n"
    "  outb[24u + t] = b.x + b.y + b.z;\n"
    "  outb[32u + t] = c.x + c.y + c.z + c.w;\n"
    "  outb[40u + t] = u2[8u + t].b;\n"
    "  outb[48u + t] = u2[t].a;\n"
    "}\n";

static const char HLSL_CS_SRV[] =
    "struct Pair { uint a; uint b; };\n"
    "StructuredBuffer<uint>  srcU : register(t0);\n"
    "StructuredBuffer<Pair>  srcP : register(t1);\n"
    "ByteAddressBuffer       srcR : register(t2);\n"
    "StructuredBuffer<uint4> srcV : register(t3);\n"
    "RWStructuredBuffer<uint> outb : register(u0);\n"
    "[numthreads(16,1,1)]\n"
    "void cs(uint3 tid : SV_GroupThreadID) {\n"
    "  uint t = tid.x;\n"
    "  uint u = srcU[t];\n"
    "  Pair p = srcP[t];\n"
    "  uint r0 = srcR.Load(t * 8u);\n"
    "  uint r1 = srcR.Load(t * 8u + 4u);\n"
    "  uint4 v = srcV[t];\n"
    "  outb[t * 16u + 0u] = u;\n"
    "  outb[t * 16u + 1u] = p.a;\n"
    "  outb[t * 16u + 2u] = p.b;\n"
    "  outb[t * 16u + 3u] = r0;\n"
    "  outb[t * 16u + 4u] = r1;\n"
    "  outb[t * 16u + 5u] = v.x;\n"
    "  outb[t * 16u + 6u] = v.y;\n"
    "  outb[t * 16u + 7u] = v.z;\n"
    "  outb[t * 16u + 8u] = v.w;\n"
    "  outb[t * 16u + 9u] = p.b ^ p.a;\n"
    "}\n";

static const char HLSL_INFO[] =
    "float4 vs(uint id : SV_VertexID) : SV_Position {\n"
    "  float2 p = float2((id << 1) & 2, id & 2);\n"
    "  return float4(p * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);\n"
    "}\n"
    "Texture2D tex : register(t0);\n"
    "float4 ps() : SV_Target {\n"
    "  uint w, h, n;\n"
    "  tex.GetDimensions(0, w, h, n);\n"
    "  return float4((float)w, (float)h, (float)n, 255.0) / 255.0;\n"
    "}\n";

static const char HLSL_LOD[] =
    "Texture2D tex : register(t0);\n"
    "SamplerState smp : register(s0);\n"
    "struct PSIn { float4 pos : SV_Position; float2 uv : TEXCOORD0; };\n"
    "PSIn vs(uint id : SV_VertexID) {\n"
    "  float2 p = float2((id << 1) & 2, id & 2);\n"
    "  PSIn o;\n"
    "  o.pos = float4(p * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);\n"
    "  o.uv = p;\n"
    "  return o;\n"
    "}\n"
    "float4 ps(PSIn i) : SV_Target {\n"
    "  float a = tex.CalculateLevelOfDetail(smp, i.uv);\n"
    "  float b = tex.CalculateLevelOfDetailUnclamped(smp, i.uv);\n"
    "  return float4((a + 4.0) / 8.0, (b + 4.0) / 8.0, 0.0, 1.0);\n"
    "}\n";

static const char HLSL_GATHER_R[] =
    "float4 vs(uint id : SV_VertexID) : SV_Position {\n"
    "  float2 p = float2((id << 1) & 2, id & 2);\n"
    "  return float4(p * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);\n"
    "}\n"
    "Texture2D tex : register(t0);\n"
    "SamplerState smp : register(s0);\n"
    "float4 ps() : SV_Target {\n"
    "  float4 g = tex.GatherRed(smp, float2(0.5, 0.5));\n"
    "  return float4(g.x, g.y, g.z, 1.0);\n"
    "}\n";

static const char HLSL_GATHER_G[] =
    "float4 vs(uint id : SV_VertexID) : SV_Position {\n"
    "  float2 p = float2((id << 1) & 2, id & 2);\n"
    "  return float4(p * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);\n"
    "}\n"
    "Texture2D tex : register(t0);\n"
    "SamplerState smp : register(s0);\n"
    "float4 ps() : SV_Target {\n"
    "  float4 g = tex.GatherGreen(smp, float2(0.5, 0.5));\n"
    "  return float4(g.x, g.y, 0.0, 1.0);\n"
    "}\n";

static const char HLSL_GATHERCMP[] =
    "float4 vs(uint id : SV_VertexID) : SV_Position {\n"
    "  float2 p = float2((id << 1) & 2, id & 2);\n"
    "  return float4(p * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);\n"
    "}\n"
    "Texture2D tex : register(t0);\n"
    "SamplerComparisonState smp : register(s0);\n"
    "float4 ps() : SV_Target {\n"
    "  float4 g = tex.GatherCmp(smp, float2(0.5, 0.5), 0.5);\n"
    "  return float4(g.x, g.y, g.z, 1.0);\n"
    "}\n";


static const char HLSL_MISC[] =
    "Texture2D tex : register(t0);\n"
    "float4 vs(uint id : SV_VertexID) : SV_Position {\n"
    "  float2 p = float2((id << 1) & 2, id & 2);\n"
    "  return float4(p * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);\n"
    "}\n"
    "float4 ps() : SV_Target {\n"
    "  float4 t = tex.Load(int3(1, 1, 0));\n"
    "  uint h0 = f32tof16(t.r);\n"
    "  uint h1 = f32tof16(t.g);\n"
    "  float f0 = f16tof32(h0);\n"
    "  float f1 = f16tof32(h1);\n"
    "  return float4(f0, f1, t.r, 1.0);\n"
    "}\n";

static const char HLSL_MISC64[] =
    "Texture2D tex : register(t0);\n"
    "float4 vs(uint id : SV_VertexID) : SV_Position {\n"
    "  float2 p = float2((id << 1) & 2, id & 2);\n"
    "  return float4(p * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);\n"
    "}\n"
    "float4 ps() : SV_Target {\n"
    "  float4 t = tex.Load(int3(1, 1, 0));\n"
    "  uint dyn = (uint)(t.b * 255.0 + 0.5);\n"
    "  uint64_t a = ((uint64_t)dyn << 32) | 0xffffffffull;\n"
    "  uint64_t b = (uint64_t)(dyn & 7) + 1ull;\n"
    "  uint64_t c = a + b;\n"
    "  uint64_t d = c - b;\n"
    "  uint lo = (uint)c;\n"
    "  uint hi = (uint)(c >> 32);\n"
    "  uint dhi = (uint)(d >> 32);\n"
    "  bool ok = (c == 0x4100000000ull) && (d == 0x40ffffffffull);\n"
    "  return float4(ok ? 1.0 : 0.0, (float)(lo + hi + dhi) / 255.0, 1.0, 1.0);\n"
    "}\n";

static const char HLSL_MS[] =
    "Texture2DMS<float4> mstex : register(t0);\n"
    "float4 vs(uint id : SV_VertexID) : SV_Position {\n"
    "  float2 p = float2((id << 1) & 2, id & 2);\n"
    "  return float4(p * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);\n"
    "}\n"
    "float4 ps() : SV_Target {\n"
    "  uint w, h, n;\n"
    "  mstex.GetDimensions(w, h, n);\n"
    "  float2 sp = mstex.GetSamplePosition(0);\n"
    "  return float4((float)w / 16.0, sp.x * 0.5 + 0.5, sp.y * 0.5 + 0.5, (float)n * 0.25);\n"
    "}\n";

static const char HLSL_GS[] =
    "struct GSO { float4 pos : SV_Position; };\n"
    "[maxvertexcount(1)]\n"
    "void gs(point GSO input[1], inout PointStream<GSO> o) { o.Append(input[0]); }\n";

static const char HLSL_GS2[] =
    "struct VSOut { float4 pos : SV_Position; float4 col : COLOR0; };\n"
    "struct GSOut { float4 pos : SV_Position; float4 col : COLOR0; };\n"
    "VSOut vs(uint id : SV_VertexID) {\n"
    "  VSOut o;\n"
    "  o.pos = float4(0.0, 0.0, 0.0, 1.0);\n"
    "  o.col = float4(0.25, 0.5, 0.75, 1.0);\n"
    "  return o;\n"
    "}\n"
    "[maxvertexcount(3)]\n"
    "void gs(point VSOut input[1], uint pid : SV_PrimitiveID, inout TriangleStream<GSOut> o) {\n"
    "  GSOut v;\n"
    "  float4 c = input[0].col;\n"
    "  float2 base = input[0].pos.xy;\n"
    "  v.col = float4(c.r * ((pid == 0) ? 1.0 : 0.0), c.g, c.b, 1.0);\n"
    "  v.pos = float4(base + float2(-1.0, -1.0), 0.0, 1.0); o.Append(v);\n"
    "  v.pos = float4(base + float2( 3.0, -1.0), 0.0, 1.0); o.Append(v);\n"
    "  v.pos = float4(base + float2(-1.0,  3.0), 0.0, 1.0); o.Append(v);\n"
    "  o.RestartStrip();\n"
    "}\n"
    "float4 ps(GSOut i) : SV_Target { return i.col; }\n";

static void bind_fullscreen(ID3D11DeviceContext *ctx)
{
    D3D11_VIEWPORT vp = { 0, 0, 64, 64, 0, 1 };
    ctx->RSSetViewports(1, &vp);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
}

int main(void)
{
    setvbuf(stdout, nullptr, _IONBF, 0);
    SetEnvironmentVariableA("TOPAZGPU_ENABLE", "1");
    CreateDirectoryA("C:\\ProgramData\\topaz", nullptr);
    printf("==== d3d11probe start ====\n");
    printf("TOPAZ_D3D11=%s\n", getenv("TOPAZ_D3D11") ? getenv("TOPAZ_D3D11") : "(unset)");
    AddVectoredExceptionHandler(1, crash_handler);

    IDXGIFactory1 *factory = nullptr;
    IDXGIAdapter1 *adapter = nullptr, *pick = nullptr;
    DXGI_ADAPTER_DESC1 desc;
    if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), (void **)&factory))) {
        printf("CreateDXGIFactory1 failed\n");
        return 1;
    }
    for (UINT i = 0; factory->EnumAdapters1(i, &adapter) == S_OK; i++) {
        adapter->GetDesc1(&desc);
        if (!pick && wcsstr(desc.Description, L"Adreno")) {
            pick = adapter;
        } else {
            adapter->Release();
        }
    }
    factory->Release();
    if (!pick) {
        printf("Adreno adapter not found\n");
        return 2;
    }
    printf("adapter selected\n");

    const D3D_FEATURE_LEVEL fls[] = { D3D_FEATURE_LEVEL_11_0 };
    ID3D11Device *dev = nullptr;
    ID3D11DeviceContext *ctx = nullptr;
    D3D_FEATURE_LEVEL got = (D3D_FEATURE_LEVEL)0;
    HRESULT hr = D3D11CreateDevice(pick, D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, fls, 1, D3D11_SDK_VERSION,
                                   &dev, &got, &ctx);
    printf("D3D11CreateDevice(11_0): hr=%08lx got_fl=0x%x\n", (unsigned long)hr, (unsigned)got);
    if (FAILED(hr)) {
        printf("RESULT: FAIL device create\n");
        return 3;
    }

    Target t;
    if (!create_target(dev, &t)) {
        printf("RESULT: FAIL target create\n");
        return 4;
    }
    D3D11_RASTERIZER_DESC rd = {};
    rd.FillMode = D3D11_FILL_SOLID;
    rd.CullMode = D3D11_CULL_NONE;
    rd.DepthClipEnable = TRUE;
    ID3D11RasterizerState *rs = nullptr;
    hr = dev->CreateRasterizerState(&rd, &rs);
    printf("CreateRasterizerState: hr=%08lx\n", (unsigned long)hr);
    if (SUCCEEDED(hr)) ctx->RSSetState(rs);
    D3D11_DEPTH_STENCIL_DESC dsd = {};
    dsd.DepthEnable = FALSE;
    dsd.DepthFunc = D3D11_COMPARISON_ALWAYS;
    dsd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
    dsd.StencilEnable = FALSE;
    dsd.StencilReadMask = dsd.StencilWriteMask = 0xff;
    dsd.FrontFace.StencilFunc = dsd.BackFace.StencilFunc = D3D11_COMPARISON_ALWAYS;
    dsd.FrontFace.StencilPassOp = dsd.FrontFace.StencilFailOp = dsd.FrontFace.StencilDepthFailOp = D3D11_STENCIL_OP_KEEP;
    dsd.BackFace = dsd.FrontFace;
    ID3D11DepthStencilState *dss = nullptr;
    hr = dev->CreateDepthStencilState(&dsd, &dss);
    printf("CreateDepthStencilState: hr=%08lx\n", (unsigned long)hr);
    if (SUCCEEDED(hr)) ctx->OMSetDepthStencilState(dss, 0);
    ctx->OMSetRenderTargets(1, &t.rtv, nullptr);
    bind_fullscreen(ctx);

    const float black[4] = { 0, 0, 0, 1 };

    // ---- T1: vs_5_0 SV_VertexID + ps_5_0 constant ----
    printf("-- T1 svid_vs5_ps5 --\n");
    {
        bool ok = false;
        ID3DBlob *vsb = compile_hlsl(HLSL_SVID, "vs", "vs_5_0");
        ID3DBlob *psb = compile_hlsl(HLSL_SVID, "ps", "ps_5_0");
        if (vsb && psb) {
            ID3D11VertexShader *vs = nullptr;
            ID3D11PixelShader *ps = nullptr;
            hr = dev->CreateVertexShader(vsb->GetBufferPointer(), vsb->GetBufferSize(), nullptr, &vs);
            printf("    CreateVertexShader(vs_5_0) hr=%08lx vs=%p\n", (unsigned long)hr, (void *)vs);
            HRESULT hr2 = dev->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, &ps);
            printf("    CreatePixelShader(ps_5_0) hr=%08lx ps=%p\n", (unsigned long)hr2, (void *)ps);
            if (SUCCEEDED(hr) && SUCCEEDED(hr2)) {
                float clear[4] = { 0, 0, 0, 1 };
                ctx->ClearRenderTargetView(t.rtv, clear);
                ctx->IASetInputLayout(nullptr);
                ctx->VSSetShader(vs, nullptr, 0);
                ctx->PSSetShader(ps, nullptr, 0);
                ctx->Draw(3, 0);
                unsigned p00 = 0, pmid = 0, p63 = 0;
                if (read_pixels(ctx, &t, &p00, &pmid, &p63)) {
                    bool k1 = near_rgba(p00, 255, 128, 64, 255, 2);
                    bool k2 = near_rgba(pmid, 255, 128, 64, 255, 2);
                    bool k3 = near_rgba(p63, 255, 128, 64, 255, 2);
                    report_pixel("p00", p00, k1);
                    report_pixel("pmid", pmid, k2);
                    report_pixel("p63", p63, k3);
                    ok = k1 && k2 && k3;
                }
            }
            if (vs) vs->Release();
            if (ps) ps->Release();
        }
        printf("  T1 -> %s\n", ok ? "PASS" : "FAIL");
        if (ok) g_pass++; else g_fail++;
        if (vsb) vsb->Release();
        if (psb) psb->Release();
    }

    // ---- T2: vs_5_0/ps_5_0 with vertex buffer + input layout + interpolated color ----
    printf("-- T2 vb_inputlayout_interp --\n");
    {
        bool ok = false;
        ID3DBlob *vsb = compile_hlsl(HLSL_VB_IL, "vs", "vs_5_0");
        ID3DBlob *psb = compile_hlsl(HLSL_VB_IL, "ps", "ps_5_0");
        if (vsb && psb) {
            ID3D11VertexShader *vs = nullptr;
            ID3D11PixelShader *ps = nullptr;
            ID3D11InputLayout *il = nullptr;
            ID3D11Buffer *vb = nullptr;
            HRESULT h1 = dev->CreateVertexShader(vsb->GetBufferPointer(), vsb->GetBufferSize(), nullptr, &vs);
            HRESULT h2 = dev->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, &ps);
            D3D11_INPUT_ELEMENT_DESC ie[2] = {
                { "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0 },
                { "COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0 },
            };
            HRESULT h3 = dev->CreateInputLayout(ie, 2, vsb->GetBufferPointer(), vsb->GetBufferSize(), &il);
            struct Vtx { float x, y, z, r, g, b, a; };
            Vtx verts[3] = {
                { -1.0f, -1.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f },
                {  3.0f, -1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 1.0f },
                { -1.0f,  3.0f, 0.0f, 0.0f, 0.0f, 1.0f, 1.0f },
            };
            D3D11_BUFFER_DESC bd = {};
            bd.ByteWidth = sizeof(verts);
            bd.Usage = D3D11_USAGE_DEFAULT;
            bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
            D3D11_SUBRESOURCE_DATA init = { verts, 0, 0 };
            HRESULT h4 = dev->CreateBuffer(&bd, &init, &vb);
            printf("    CreateVertexShader=%08lx CreatePixelShader=%08lx CreateInputLayout=%08lx CreateBuffer(VB)=%08lx\n",
                   (unsigned long)h1, (unsigned long)h2, (unsigned long)h3, (unsigned long)h4);
            printf("    vs=%p ps=%p il=%p vb=%p\n", (void *)vs, (void *)ps, (void *)il, (void *)vb);
            if (SUCCEEDED(h1) && SUCCEEDED(h2) && SUCCEEDED(h3) && SUCCEEDED(h4)) {
                ctx->ClearRenderTargetView(t.rtv, black);
                UINT stride = sizeof(Vtx), offset = 0;
                ctx->IASetVertexBuffers(0, 1, &vb, &stride, &offset);
                ctx->IASetInputLayout(il);
                ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
                ctx->VSSetShader(vs, nullptr, 0);
                ctx->PSSetShader(ps, nullptr, 0);
                ctx->Draw(3, 0);
                unsigned p00 = 0, pmid = 0, p63 = 0;
                if (read_pixels(ctx, &t, &p00, &pmid, &p63)) {
                    bool k1 = near_rgba(p00, 128, 1, 127, 255, 4);
                    bool k2 = near_rgba(pmid, 128, 65, 63, 255, 4);
                    bool k3 = near_rgba(p63, 128, 127, 1, 255, 4);
                    report_pixel("p00(exp 128,1,127,255)", p00, k1);
                    report_pixel("pmid(exp 128,65,63,255)", pmid, k2);
                    report_pixel("p63(exp 128,127,1,255)", p63, k3);
                    ok = k1 && k2 && k3;
                }
            }
            if (vs) vs->Release();
            if (ps) ps->Release();
            if (il) il->Release();
            if (vb) vb->Release();
        }
        printf("  T2 -> %s\n", ok ? "PASS" : "FAIL");
        if (ok) g_pass++; else g_fail++;
        if (vsb) vsb->Release();
        if (psb) psb->Release();
    }

    // ---- T3: vs_5_0/ps_5_0 with constant buffer ----
    printf("-- T3 cbuffer --\n");
    {
        bool ok = false;
        ID3DBlob *vsb = compile_hlsl(HLSL_CB, "vs", "vs_5_0");
        ID3DBlob *psb = compile_hlsl(HLSL_CB, "ps", "ps_5_0");
        if (vsb && psb) {
            ID3D11VertexShader *vs = nullptr;
            ID3D11PixelShader *ps = nullptr;
            ID3D11Buffer *cb = nullptr;
            HRESULT h1 = dev->CreateVertexShader(vsb->GetBufferPointer(), vsb->GetBufferSize(), nullptr, &vs);
            HRESULT h2 = dev->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, &ps);
            float cbdata[4] = { 0.5f, 1.0f, 1.0f, 1.0f };
            D3D11_BUFFER_DESC cbd = {};
            cbd.ByteWidth = sizeof(cbdata);
            cbd.Usage = D3D11_USAGE_DEFAULT;
            cbd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
            D3D11_SUBRESOURCE_DATA cinit = { cbdata, 0, 0 };
            HRESULT h3 = dev->CreateBuffer(&cbd, &cinit, &cb);
            printf("    CreateVertexShader=%08lx CreatePixelShader=%08lx CreateBuffer(CB)=%08lx cb=%p\n",
                   (unsigned long)h1, (unsigned long)h2, (unsigned long)h3, (void *)cb);
            if (SUCCEEDED(h1) && SUCCEEDED(h2) && SUCCEEDED(h3)) {
                ctx->ClearRenderTargetView(t.rtv, black);
                ctx->IASetInputLayout(nullptr);
                ctx->PSSetConstantBuffers(0, 1, &cb);
                ctx->VSSetShader(vs, nullptr, 0);
                ctx->PSSetShader(ps, nullptr, 0);
                ctx->Draw(3, 0);
                unsigned p00 = 0, pmid = 0, p63 = 0;
                if (read_pixels(ctx, &t, &p00, &pmid, &p63)) {
                    bool k1 = near_rgba(p00, 128, 128, 64, 255, 2);
                    bool k2 = near_rgba(pmid, 128, 128, 64, 255, 2);
                    bool k3 = near_rgba(p63, 128, 128, 64, 255, 2);
                    report_pixel("p00(exp 128,128,64,255)", p00, k1);
                    report_pixel("pmid(exp 128,128,64,255)", pmid, k2);
                    report_pixel("p63(exp 128,128,64,255)", p63, k3);
                    ok = k1 && k2 && k3;
                }
            }
            if (vs) vs->Release();
            if (ps) ps->Release();
            if (cb) cb->Release();
        }
        printf("  T3 -> %s\n", ok ? "PASS" : "FAIL");
        if (ok) g_pass++; else g_fail++;
        if (vsb) vsb->Release();
        if (psb) psb->Release();
    }

    // ---- T4: vs_5_0/ps_5_0 with texture SRV + sampler ----
    printf("-- T4 texture_sampler --\n");
    {
        bool ok = false;
        ID3DBlob *vsb = compile_hlsl(HLSL_TEX, "vs", "vs_5_0");
        ID3DBlob *psb = compile_hlsl(HLSL_TEX, "ps", "ps_5_0");
        if (vsb && psb) {
            ID3D11VertexShader *vs = nullptr;
            ID3D11PixelShader *ps = nullptr;
            ID3D11Texture2D *tex = nullptr;
            ID3D11ShaderResourceView *srv = nullptr;
            ID3D11SamplerState *smp = nullptr;
            HRESULT h1 = dev->CreateVertexShader(vsb->GetBufferPointer(), vsb->GetBufferSize(), nullptr, &vs);
            HRESULT h2 = dev->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, &ps);
            unsigned texels[4] = { 0xffbf8040, 0xffbf8040, 0xffbf8040, 0xffbf8040 };
            D3D11_TEXTURE2D_DESC td = {};
            td.Width = 2;
            td.Height = 2;
            td.MipLevels = 1;
            td.ArraySize = 1;
            td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            td.SampleDesc.Count = 1;
            td.Usage = D3D11_USAGE_DEFAULT;
            td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            D3D11_SUBRESOURCE_DATA tinit = { texels, 2 * 4, 0 };
            HRESULT h3 = dev->CreateTexture2D(&td, &tinit, &tex);
            HRESULT h4 = SUCCEEDED(h3) ? dev->CreateShaderResourceView(tex, nullptr, &srv) : E_FAIL;
            D3D11_SAMPLER_DESC sd = {};
            sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
            sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
            sd.MaxAnisotropy = 1;
            sd.ComparisonFunc = D3D11_COMPARISON_NEVER;
            sd.MaxLOD = D3D11_FLOAT32_MAX;
            HRESULT h5 = dev->CreateSamplerState(&sd, &smp);
            printf("    vs=%08lx ps=%08lx tex=%08lx srv=%08lx smp=%08lx\n",
                   (unsigned long)h1, (unsigned long)h2, (unsigned long)h3, (unsigned long)h4, (unsigned long)h5);
            printf("    vs=%p ps=%p tex=%p srv=%p smp=%p\n", (void *)vs, (void *)ps, (void *)tex, (void *)srv, (void *)smp);
            if (SUCCEEDED(h1) && SUCCEEDED(h2) && SUCCEEDED(h3) && SUCCEEDED(h4) && SUCCEEDED(h5)) {
                ctx->ClearRenderTargetView(t.rtv, black);
                ctx->IASetInputLayout(nullptr);
                ctx->PSSetShaderResources(0, 1, &srv);
                ctx->PSSetSamplers(0, 1, &smp);
                ctx->VSSetShader(vs, nullptr, 0);
                ctx->PSSetShader(ps, nullptr, 0);
                ctx->Draw(3, 0);
                unsigned p00 = 0, pmid = 0, p63 = 0;
                if (read_pixels(ctx, &t, &p00, &pmid, &p63)) {
                    bool k1 = near_rgba(p00, 64, 128, 191, 255, 2);
                    bool k2 = near_rgba(pmid, 64, 128, 191, 255, 2);
                    bool k3 = near_rgba(p63, 64, 128, 191, 255, 2);
                    report_pixel("p00(exp 64,128,191,255)", p00, k1);
                    report_pixel("pmid(exp 64,128,191,255)", pmid, k2);
                    report_pixel("p63(exp 64,128,191,255)", p63, k3);
                    ok = k1 && k2 && k3;
                }
            }
            if (vs) vs->Release();
            if (ps) ps->Release();
            if (tex) tex->Release();
            if (srv) srv->Release();
            if (smp) smp->Release();
        }
        printf("  T4 -> %s\n", ok ? "PASS" : "FAIL");
        if (ok) g_pass++; else g_fail++;
        if (vsb) vsb->Release();
        if (psb) psb->Release();
    }

    // ---- T5: vs_5_0/ps_5_0 texture GetDimensions (RESINFO/SVIEWINFO) ----
    printf("-- T5 texture_getdimensions --\n");
    {
        bool ok = false;
        ID3DBlob *vsb = compile_hlsl(HLSL_INFO, "vs", "vs_5_0");
        ID3DBlob *psb = compile_hlsl(HLSL_INFO, "ps", "ps_5_0");
        if (vsb && psb) {
            ID3D11VertexShader *vs = nullptr;
            ID3D11PixelShader *ps = nullptr;
            ID3D11Texture2D *tex = nullptr;
            ID3D11ShaderResourceView *srv = nullptr;
            HRESULT h1 = dev->CreateVertexShader(vsb->GetBufferPointer(), vsb->GetBufferSize(), nullptr, &vs);
            HRESULT h2 = dev->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, &ps);
            unsigned texels[16 * 8];
            for (int i = 0; i < 16 * 8; i++) texels[i] = 0xffbf8040;
            D3D11_TEXTURE2D_DESC td = {};
            td.Width = 16;
            td.Height = 8;
            td.MipLevels = 1;
            td.ArraySize = 1;
            td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            td.SampleDesc.Count = 1;
            td.Usage = D3D11_USAGE_DEFAULT;
            td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            D3D11_SUBRESOURCE_DATA tinit = { texels, 16 * 4, 0 };
            HRESULT h3 = dev->CreateTexture2D(&td, &tinit, &tex);
            HRESULT h4 = SUCCEEDED(h3) ? dev->CreateShaderResourceView(tex, nullptr, &srv) : E_FAIL;
            printf("    vs=%08lx ps=%08lx tex=%08lx srv=%08lx\n",
                   (unsigned long)h1, (unsigned long)h2, (unsigned long)h3, (unsigned long)h4);
            if (SUCCEEDED(h1) && SUCCEEDED(h2) && SUCCEEDED(h3) && SUCCEEDED(h4)) {
                ctx->ClearRenderTargetView(t.rtv, black);
                ctx->IASetInputLayout(nullptr);
                ctx->PSSetShaderResources(0, 1, &srv);
                ctx->VSSetShader(vs, nullptr, 0);
                ctx->PSSetShader(ps, nullptr, 0);
                ctx->Draw(3, 0);
                unsigned p00 = 0, pmid = 0, p63 = 0;
                if (read_pixels(ctx, &t, &p00, &pmid, &p63)) {
                    bool k1 = near_rgba(p00, 16, 8, 1, 255, 1);
                    bool k2 = near_rgba(pmid, 16, 8, 1, 255, 1);
                    bool k3 = near_rgba(p63, 16, 8, 1, 255, 1);
                    report_pixel("p00(exp 16,8,1,255)", p00, k1);
                    report_pixel("pmid(exp 16,8,1,255)", pmid, k2);
                    report_pixel("p63(exp 16,8,1,255)", p63, k3);
                    ok = k1 && k2 && k3;
                }
            }
            if (vs) vs->Release();
            if (ps) ps->Release();
            if (tex) tex->Release();
            if (srv) srv->Release();
        }
        printf("  T5 -> %s\n", ok ? "PASS" : "FAIL");
        if (ok) g_pass++; else g_fail++;
        if (vsb) vsb->Release();
        if (psb) psb->Release();
    }

    // ---- T6: vs_5_0/ps_5_0 CalculateLevelOfDetail / Unclamped (LOD) ----
    printf("-- T6 calculate_lod --\n");
    {
        bool ok = false;
        ID3DBlob *vsb = compile_hlsl(HLSL_LOD, "vs", "vs_5_0");
        ID3DBlob *psb = compile_hlsl(HLSL_LOD, "ps", "ps_5_0");
        if (vsb && psb) {
            ID3D11VertexShader *vs = nullptr;
            ID3D11PixelShader *ps = nullptr;
            ID3D11Texture2D *tex = nullptr;
            ID3D11ShaderResourceView *srv = nullptr;
            ID3D11SamplerState *smp = nullptr;
            HRESULT h1 = dev->CreateVertexShader(vsb->GetBufferPointer(), vsb->GetBufferSize(), nullptr, &vs);
            HRESULT h2 = dev->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, &ps);
            unsigned texels[16 * 16];
            for (int i = 0; i < 16 * 16; i++) texels[i] = 0xffbf8040;
            D3D11_TEXTURE2D_DESC td = {};
            td.Width = 16;
            td.Height = 16;
            td.MipLevels = 1;
            td.ArraySize = 1;
            td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            td.SampleDesc.Count = 1;
            td.Usage = D3D11_USAGE_DEFAULT;
            td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            D3D11_SUBRESOURCE_DATA tinit = { texels, 16 * 4, 0 };
            HRESULT h3 = dev->CreateTexture2D(&td, &tinit, &tex);
            HRESULT h4 = SUCCEEDED(h3) ? dev->CreateShaderResourceView(tex, nullptr, &srv) : E_FAIL;
            D3D11_SAMPLER_DESC sd = {};
            sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
            sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
            sd.MaxAnisotropy = 1;
            sd.ComparisonFunc = D3D11_COMPARISON_NEVER;
            sd.MaxLOD = D3D11_FLOAT32_MAX;
            HRESULT h5 = dev->CreateSamplerState(&sd, &smp);
            printf("    vs=%08lx ps=%08lx tex=%08lx srv=%08lx smp=%08lx\n",
                   (unsigned long)h1, (unsigned long)h2, (unsigned long)h3, (unsigned long)h4, (unsigned long)h5);
            if (SUCCEEDED(h1) && SUCCEEDED(h2) && SUCCEEDED(h3) && SUCCEEDED(h4) && SUCCEEDED(h5)) {
                ctx->ClearRenderTargetView(t.rtv, black);
                ctx->IASetInputLayout(nullptr);
                ctx->PSSetShaderResources(0, 1, &srv);
                ctx->PSSetSamplers(0, 1, &smp);
                ctx->VSSetShader(vs, nullptr, 0);
                ctx->PSSetShader(ps, nullptr, 0);
                ctx->Draw(3, 0);
                unsigned p00 = 0, pmid = 0, p63 = 0;
                if (read_pixels(ctx, &t, &p00, &pmid, &p63)) {
                    bool k1 = near_rgba(p00, 128, 64, 0, 255, 4);
                    bool k2 = near_rgba(pmid, 128, 64, 0, 255, 4);
                    bool k3 = near_rgba(p63, 128, 64, 0, 255, 4);
                    report_pixel("p00(exp 128,64,0,255)", p00, k1);
                    report_pixel("pmid(exp 128,64,0,255)", pmid, k2);
                    report_pixel("p63(exp 128,64,0,255)", p63, k3);
                    ok = k1 && k2 && k3;
                }
            }
            if (vs) vs->Release();
            if (ps) ps->Release();
            if (tex) tex->Release();
            if (srv) srv->Release();
            if (smp) smp->Release();
        }
        printf("  T6 -> %s\n", ok ? "PASS" : "FAIL");
        if (ok) g_pass++; else g_fail++;
        if (vsb) vsb->Release();
        if (psb) psb->Release();
    }

    // ---- T7: vs_5_0/ps_5_0 GatherRed / GatherGreen (GATHER4) ----
    printf("-- T7 gather4 --\n");
    {
        bool ok = false;
        ID3DBlob *vsb = compile_hlsl(HLSL_GATHER_R, "vs", "vs_5_0");
        ID3DBlob *psrb = compile_hlsl(HLSL_GATHER_R, "ps", "ps_5_0");
        ID3DBlob *psgb = compile_hlsl(HLSL_GATHER_G, "ps", "ps_5_0");
        if (vsb && psrb && psgb) {
            ID3D11VertexShader *vs = nullptr;
            ID3D11PixelShader *psr = nullptr, *psg = nullptr;
            ID3D11Texture2D *tex = nullptr;
            ID3D11ShaderResourceView *srv = nullptr;
            ID3D11SamplerState *smp = nullptr;
            HRESULT h1 = dev->CreateVertexShader(vsb->GetBufferPointer(), vsb->GetBufferSize(), nullptr, &vs);
            HRESULT h2 = dev->CreatePixelShader(psrb->GetBufferPointer(), psrb->GetBufferSize(), nullptr, &psr);
            HRESULT h3 = dev->CreatePixelShader(psgb->GetBufferPointer(), psgb->GetBufferSize(), nullptr, &psg);
            /* row0 R = 64, 128; row1 R = 192, 16 (G = 128 everywhere) */
            unsigned texels[4] = { 0xffbf8040, 0xffbf8080, 0xffbf80c0, 0xffbf8010 };
            D3D11_TEXTURE2D_DESC td = {};
            td.Width = 2;
            td.Height = 2;
            td.MipLevels = 1;
            td.ArraySize = 1;
            td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            td.SampleDesc.Count = 1;
            td.Usage = D3D11_USAGE_DEFAULT;
            td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            D3D11_SUBRESOURCE_DATA tinit = { texels, 2 * 4, 0 };
            HRESULT h4 = dev->CreateTexture2D(&td, &tinit, &tex);
            HRESULT h5 = SUCCEEDED(h4) ? dev->CreateShaderResourceView(tex, nullptr, &srv) : E_FAIL;
            D3D11_SAMPLER_DESC sd = {};
            sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
            sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
            sd.MaxAnisotropy = 1;
            sd.ComparisonFunc = D3D11_COMPARISON_NEVER;
            sd.MaxLOD = D3D11_FLOAT32_MAX;
            HRESULT h6 = dev->CreateSamplerState(&sd, &smp);
            printf("    vs=%08lx psr=%08lx psg=%08lx tex=%08lx srv=%08lx smp=%08lx\n",
                   (unsigned long)h1, (unsigned long)h2, (unsigned long)h3, (unsigned long)h4,
                   (unsigned long)h5, (unsigned long)h6);
            if (SUCCEEDED(h1) && SUCCEEDED(h2) && SUCCEEDED(h3) && SUCCEEDED(h4) &&
                SUCCEEDED(h5) && SUCCEEDED(h6)) {
                ctx->IASetInputLayout(nullptr);
                ctx->PSSetShaderResources(0, 1, &srv);
                ctx->PSSetSamplers(0, 1, &smp);
                ctx->VSSetShader(vs, nullptr, 0);

                ctx->ClearRenderTargetView(t.rtv, black);
                ctx->PSSetShader(psr, nullptr, 0);
                ctx->Draw(3, 0);
                unsigned p00 = 0, pmid = 0, p63 = 0;
                bool r_ok = false;
                if (read_pixels(ctx, &t, &p00, &pmid, &p63)) {
                    bool k1 = near_rgba(p00, 192, 16, 128, 255, 2);
                    bool k2 = near_rgba(pmid, 192, 16, 128, 255, 2);
                    bool k3 = near_rgba(p63, 192, 16, 128, 255, 2);
                    report_pixel("R p00(exp 192,16,128,255)", p00, k1);
                    report_pixel("R pmid(exp 192,16,128,255)", pmid, k2);
                    report_pixel("R p63(exp 192,16,128,255)", p63, k3);
                    r_ok = k1 && k2 && k3;
                }

                ctx->ClearRenderTargetView(t.rtv, black);
                ctx->PSSetShader(psg, nullptr, 0);
                ctx->Draw(3, 0);
                bool g_ok = false;
                if (read_pixels(ctx, &t, &p00, &pmid, &p63)) {
                    bool k1 = near_rgba(p00, 128, 128, 0, 255, 2);
                    bool k2 = near_rgba(pmid, 128, 128, 0, 255, 2);
                    bool k3 = near_rgba(p63, 128, 128, 0, 255, 2);
                    report_pixel("G p00(exp 128,128,0,255)", p00, k1);
                    report_pixel("G pmid(exp 128,128,0,255)", pmid, k2);
                    report_pixel("G p63(exp 128,128,0,255)", p63, k3);
                    g_ok = k1 && k2 && k3;
                }
                ok = r_ok && g_ok;
            }
            if (vs) vs->Release();
            if (psr) psr->Release();
            if (psg) psg->Release();
            if (tex) tex->Release();
            if (srv) srv->Release();
            if (smp) smp->Release();
        }
        printf("  T7 -> %s\n", ok ? "PASS" : "FAIL");
        if (ok) g_pass++; else g_fail++;
        if (vsb) vsb->Release();
        if (psrb) psrb->Release();
        if (psgb) psgb->Release();
    }

    // ---- T8: vs_5_0/ps_5_0 GatherCmp (GATHER4_C, comparison ALWAYS) ----
    printf("-- T8 gather4_cmp --\n");
    {
        bool ok = false;
        ID3DBlob *vsb = compile_hlsl(HLSL_GATHERCMP, "vs", "vs_5_0");
        ID3DBlob *psb = compile_hlsl(HLSL_GATHERCMP, "ps", "ps_5_0");
        if (vsb && psb) {
            ID3D11VertexShader *vs = nullptr;
            ID3D11PixelShader *ps = nullptr;
            ID3D11Texture2D *tex = nullptr;
            ID3D11ShaderResourceView *srv = nullptr;
            ID3D11SamplerState *smp = nullptr;
            HRESULT h1 = dev->CreateVertexShader(vsb->GetBufferPointer(), vsb->GetBufferSize(), nullptr, &vs);
            HRESULT h2 = dev->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, &ps);
            unsigned texels[4] = { 0xffbf8040, 0xffbf8080, 0xffbf80c0, 0xffbf8010 };
            D3D11_TEXTURE2D_DESC td = {};
            td.Width = 2;
            td.Height = 2;
            td.MipLevels = 1;
            td.ArraySize = 1;
            td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            td.SampleDesc.Count = 1;
            td.Usage = D3D11_USAGE_DEFAULT;
            td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            D3D11_SUBRESOURCE_DATA tinit = { texels, 2 * 4, 0 };
            HRESULT h3 = dev->CreateTexture2D(&td, &tinit, &tex);
            HRESULT h4 = SUCCEEDED(h3) ? dev->CreateShaderResourceView(tex, nullptr, &srv) : E_FAIL;
            D3D11_SAMPLER_DESC sd = {};
            sd.Filter = D3D11_FILTER_COMPARISON_MIN_MAG_MIP_LINEAR;
            sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
            sd.MaxAnisotropy = 1;
            sd.ComparisonFunc = D3D11_COMPARISON_ALWAYS;
            sd.MaxLOD = D3D11_FLOAT32_MAX;
            HRESULT h5 = dev->CreateSamplerState(&sd, &smp);
            printf("    vs=%08lx ps=%08lx tex=%08lx srv=%08lx smp=%08lx\n",
                   (unsigned long)h1, (unsigned long)h2, (unsigned long)h3, (unsigned long)h4, (unsigned long)h5);
            if (SUCCEEDED(h1) && SUCCEEDED(h2) && SUCCEEDED(h3) && SUCCEEDED(h4) && SUCCEEDED(h5)) {
                ctx->ClearRenderTargetView(t.rtv, black);
                ctx->IASetInputLayout(nullptr);
                ctx->PSSetShaderResources(0, 1, &srv);
                ctx->PSSetSamplers(0, 1, &smp);
                ctx->VSSetShader(vs, nullptr, 0);
                ctx->PSSetShader(ps, nullptr, 0);
                ctx->Draw(3, 0);
                unsigned p00 = 0, pmid = 0, p63 = 0;
                if (read_pixels(ctx, &t, &p00, &pmid, &p63)) {
                    bool k1 = near_rgba(p00, 255, 255, 255, 255, 1);
                    bool k2 = near_rgba(pmid, 255, 255, 255, 255, 1);
                    bool k3 = near_rgba(p63, 255, 255, 255, 255, 1);
                    report_pixel("p00(exp 255,255,255,255)", p00, k1);
                    report_pixel("pmid(exp 255,255,255,255)", pmid, k2);
                    report_pixel("p63(exp 255,255,255,255)", p63, k3);
                    ok = k1 && k2 && k3;
                }
            }
            if (vs) vs->Release();
            if (ps) ps->Release();
            if (tex) tex->Release();
            if (srv) srv->Release();
            if (smp) smp->Release();
        }
        printf("  T8 -> %s\n", ok ? "PASS" : "FAIL");
        if (ok) g_pass++; else g_fail++;
        if (vsb) vsb->Release();
        if (psb) psb->Release();
    }


    // ---- T9: SM5 F32TOF16/F16TOF32 (TGSI PK2H/UP2H) ----
    printf("-- T9 f32tof16_f16tof32 --\n");
    {
        bool ok = false;
        ID3DBlob *vsb = compile_hlsl(HLSL_MISC, "vs", "vs_5_0");
        ID3DBlob *psb = compile_hlsl(HLSL_MISC, "ps", "ps_5_0");
        if (vsb && psb) {
            ID3D11VertexShader *vs = nullptr;
            ID3D11PixelShader *ps = nullptr;
            ID3D11Texture2D *tex = nullptr;
            ID3D11ShaderResourceView *srv = nullptr;
            HRESULT h1 = dev->CreateVertexShader(vsb->GetBufferPointer(), vsb->GetBufferSize(), nullptr, &vs);
            HRESULT h2 = dev->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, &ps);
            unsigned texels[4] = { 0xff000000, 0xff000000, 0xff000000, 0xff4080c0 };
            D3D11_TEXTURE2D_DESC td = {};
            td.Width = 2;
            td.Height = 2;
            td.MipLevels = 1;
            td.ArraySize = 1;
            td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            td.SampleDesc.Count = 1;
            td.Usage = D3D11_USAGE_DEFAULT;
            td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            D3D11_SUBRESOURCE_DATA tinit = { texels, 2 * 4, 0 };
            HRESULT h3 = dev->CreateTexture2D(&td, &tinit, &tex);
            HRESULT h4 = SUCCEEDED(h3) ? dev->CreateShaderResourceView(tex, nullptr, &srv) : E_FAIL;
            printf("    vs=%08lx ps=%08lx tex=%08lx srv=%08lx\n",
                   (unsigned long)h1, (unsigned long)h2, (unsigned long)h3, (unsigned long)h4);
            if (SUCCEEDED(h1) && SUCCEEDED(h2) && SUCCEEDED(h3) && SUCCEEDED(h4)) {
                ctx->ClearRenderTargetView(t.rtv, black);
                ctx->IASetInputLayout(nullptr);
                ctx->PSSetShaderResources(0, 1, &srv);
                ctx->VSSetShader(vs, nullptr, 0);
                ctx->PSSetShader(ps, nullptr, 0);
                ctx->Draw(3, 0);
                unsigned p00 = 0, pmid = 0, p63 = 0;
                if (read_pixels(ctx, &t, &p00, &pmid, &p63)) {
                    bool k1 = near_rgba(p00, 192, 128, 192, 255, 2);
                    bool k2 = near_rgba(pmid, 192, 128, 192, 255, 2);
                    bool k3 = near_rgba(p63, 192, 128, 192, 255, 2);
                    report_pixel("p00(exp 192,128,192,255)", p00, k1);
                    report_pixel("pmid(exp 192,128,192,255)", pmid, k2);
                    report_pixel("p63(exp 192,128,192,255)", p63, k3);
                    ok = k1 && k2 && k3;
                }
            }
            if (vs) vs->Release();
            if (ps) ps->Release();
            if (tex) tex->Release();
            if (srv) srv->Release();
        }
        printf("  T9 -> %s\n", ok ? "PASS" : "FAIL");
        if (ok) g_pass++; else g_fail++;
        if (vsb) vsb->Release();
        if (psb) psb->Release();
    }

    // ---- T9b diagnostic: uint64_t HLSL (UADDC/USUBB/SWAPC), info only ----
    printf("-- T9b diag: uint64 uaddc_usubb_swapc --\n");
    {
        ID3DBlob *vsb = compile_hlsl(HLSL_MISC64, "vs", "vs_5_0");
        ID3DBlob *psb = compile_hlsl(HLSL_MISC64, "ps", "ps_5_0");
        if (vsb && psb) {
            ID3D11VertexShader *vs = nullptr;
            ID3D11PixelShader *ps = nullptr;
            ID3D11Texture2D *tex = nullptr;
            ID3D11ShaderResourceView *srv = nullptr;
            HRESULT h1 = dev->CreateVertexShader(vsb->GetBufferPointer(), vsb->GetBufferSize(), nullptr, &vs);
            HRESULT h2 = dev->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, &ps);
            unsigned texels[4] = { 0xff000000, 0xff000000, 0xff000000, 0xff4080c0 };
            D3D11_TEXTURE2D_DESC td = {};
            td.Width = 2;
            td.Height = 2;
            td.MipLevels = 1;
            td.ArraySize = 1;
            td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            td.SampleDesc.Count = 1;
            td.Usage = D3D11_USAGE_DEFAULT;
            td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            D3D11_SUBRESOURCE_DATA tinit = { texels, 2 * 4, 0 };
            HRESULT h3 = dev->CreateTexture2D(&td, &tinit, &tex);
            HRESULT h4 = SUCCEEDED(h3) ? dev->CreateShaderResourceView(tex, nullptr, &srv) : E_FAIL;
            printf("    vs=%08lx ps=%08lx tex=%08lx srv=%08lx\n",
                   (unsigned long)h1, (unsigned long)h2, (unsigned long)h3, (unsigned long)h4);
            if (SUCCEEDED(h1) && SUCCEEDED(h2) && SUCCEEDED(h3) && SUCCEEDED(h4)) {
                ctx->ClearRenderTargetView(t.rtv, black);
                ctx->IASetInputLayout(nullptr);
                ctx->PSSetShaderResources(0, 1, &srv);
                ctx->VSSetShader(vs, nullptr, 0);
                ctx->PSSetShader(ps, nullptr, 0);
                ctx->Draw(3, 0);
                unsigned p00 = 0, pmid = 0, p63 = 0;
                if (read_pixels(ctx, &t, &p00, &pmid, &p63)) {
                    bool k1 = near_rgba(p00, 255, 129, 255, 255, 2);
                    bool k2 = near_rgba(pmid, 255, 129, 255, 255, 2);
                    bool k3 = near_rgba(p63, 255, 129, 255, 255, 2);
                    report_pixel("p00(exp 255,129,255,255)", p00, k1);
                    report_pixel("pmid(exp 255,129,255,255)", pmid, k2);
                    report_pixel("p63(exp 255,129,255,255)", p63, k3);
                    printf("  T9b -> %s (info only)\n", (k1 && k2 && k3) ? "PASS" : "FAIL");
                }
            }
            if (vs) vs->Release();
            if (ps) ps->Release();
            if (tex) tex->Release();
            if (srv) srv->Release();
        } else {
            printf("  T9b -> SKIP (D3DCompile failed, info only)\n");
        }
        if (vsb) vsb->Release();
        if (psb) psb->Release();
    }

    // ---- T10: Texture2DMS sample_info/sample_pos (MSAA 2x SRV) ----
    printf("-- T10 texture2dms_sample_info_pos --\n");
    {
        bool ok = false;
        ID3DBlob *vsb = compile_hlsl(HLSL_MS, "vs", "vs_5_0");
        ID3DBlob *psb = compile_hlsl(HLSL_MS, "ps", "ps_5_0");
        if (vsb && psb) {
            ID3D11VertexShader *vs = nullptr;
            ID3D11PixelShader *ps = nullptr;
            ID3D11Texture2D *tex = nullptr;
            ID3D11ShaderResourceView *srv = nullptr;
            HRESULT h1 = dev->CreateVertexShader(vsb->GetBufferPointer(), vsb->GetBufferSize(), nullptr, &vs);
            HRESULT h2 = dev->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, &ps);
            D3D11_TEXTURE2D_DESC td = {};
            td.Width = 4;
            td.Height = 4;
            td.MipLevels = 1;
            td.ArraySize = 1;
            td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            td.SampleDesc.Count = 2;
            td.Usage = D3D11_USAGE_DEFAULT;
            td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
            HRESULT h3 = dev->CreateTexture2D(&td, nullptr, &tex);
            HRESULT h4 = SUCCEEDED(h3) ? dev->CreateShaderResourceView(tex, nullptr, &srv) : E_FAIL;
            printf("    vs=%08lx ps=%08lx msaa_tex=%08lx srv=%08lx\n",
                   (unsigned long)h1, (unsigned long)h2, (unsigned long)h3, (unsigned long)h4);
            if (SUCCEEDED(h1) && SUCCEEDED(h2) && SUCCEEDED(h3) && SUCCEEDED(h4)) {
                ctx->ClearRenderTargetView(t.rtv, black);
                ctx->IASetInputLayout(nullptr);
                ctx->PSSetShaderResources(0, 1, &srv);
                ctx->VSSetShader(vs, nullptr, 0);
                ctx->PSSetShader(ps, nullptr, 0);
                ctx->Draw(3, 0);
                unsigned p00 = 0, pmid = 0, p63 = 0;
                if (read_pixels(ctx, &t, &p00, &pmid, &p63)) {
                    /* w=4 -> R=64; 2x sample0=(0.25,0.25) -> G=B=159; n=2 -> A=128 */
                    bool k1 = near_rgba(p00, 64, 159, 159, 128, 2);
                    bool k2 = near_rgba(pmid, 64, 159, 159, 128, 2);
                    bool k3 = near_rgba(p63, 64, 159, 159, 128, 2);
                    report_pixel("p00(exp 64,159,159,128)", p00, k1);
                    report_pixel("pmid(exp 64,159,159,128)", pmid, k2);
                    report_pixel("p63(exp 64,159,159,128)", p63, k3);
                    ok = k1 && k2 && k3;
                }
            }
            if (vs) vs->Release();
            if (ps) ps->Release();
            if (tex) tex->Release();
            if (srv) srv->Release();
        }
        printf("  T10 -> %s\n", ok ? "PASS" : "FAIL");
        if (ok) g_pass++; else g_fail++;
        if (vsb) vsb->Release();
        if (psb) psb->Release();
    }

    // ---- T11: geometry shader (point -> 3-vertex TriangleStream) ----
    printf("-- T11 geometry_shader --\n");
    {
        bool ok = false;
        ID3DBlob *vsb = compile_hlsl(HLSL_GS2, "vs", "vs_5_0");
        ID3DBlob *gsb = compile_hlsl(HLSL_GS2, "gs", "gs_5_0");
        ID3DBlob *psb = compile_hlsl(HLSL_GS2, "ps", "ps_5_0");
        if (vsb && gsb && psb) {
            ID3D11VertexShader *vs = nullptr;
            ID3D11GeometryShader *gs = nullptr;
            ID3D11PixelShader *ps = nullptr;
            HRESULT h1 = dev->CreateVertexShader(vsb->GetBufferPointer(), vsb->GetBufferSize(), nullptr, &vs);
            HRESULT h2 = dev->CreateGeometryShader(gsb->GetBufferPointer(), gsb->GetBufferSize(), nullptr, &gs);
            HRESULT h3 = dev->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, &ps);
            printf("    vs=%08lx gs=%08lx ps=%08lx\n",
                   (unsigned long)h1, (unsigned long)h2, (unsigned long)h3);
            if (SUCCEEDED(h1) && SUCCEEDED(h2) && SUCCEEDED(h3)) {
                ctx->ClearRenderTargetView(t.rtv, black);
                ctx->IASetInputLayout(nullptr);
                ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
                ctx->VSSetShader(vs, nullptr, 0);
                ctx->GSSetShader(gs, nullptr, 0);
                ctx->PSSetShader(ps, nullptr, 0);
                ctx->Draw(1, 0);
                unsigned p00 = 0, pmid = 0, p63 = 0;
                if (read_pixels(ctx, &t, &p00, &pmid, &p63)) {
                    bool k1 = near_rgba(p00, 64, 128, 191, 255, 2);
                    bool k2 = near_rgba(pmid, 64, 128, 191, 255, 2);
                    bool k3 = near_rgba(p63, 64, 128, 191, 255, 2);
                    report_pixel("p00(exp 64,128,191,255)", p00, k1);
                    report_pixel("pmid(exp 64,128,191,255)", pmid, k2);
                    report_pixel("p63(exp 64,128,191,255)", p63, k3);
                    ok = k1 && k2 && k3;
                }
                bind_fullscreen(ctx);
            }
            if (vs) vs->Release();
            if (gs) gs->Release();
            if (ps) ps->Release();
        }
        printf("  T11 -> %s\n", ok ? "PASS" : "FAIL");
        if (ok) g_pass++; else g_fail++;
        if (vsb) vsb->Release();
        if (gsb) gsb->Release();
        if (psb) psb->Release();
    }

    // ---- T12: compute shader + structured UAV (RWStructuredBuffer<uint>) ----
    printf("-- T12 compute_shader_uav --\n");
    {
        bool ok = false;
        ID3DBlob *csb = compile_hlsl(HLSL_CS2, "cs", "cs_5_0");
        if (csb) {
            ID3D11ComputeShader *cs = nullptr;
            HRESULT hc = dev->CreateComputeShader(csb->GetBufferPointer(), csb->GetBufferSize(), nullptr, &cs);
            printf("    CreateComputeShader(cs_5_0) hr=%08lx cs=%p\n", (unsigned long)hc, (void *)cs);
            if (SUCCEEDED(hc) && cs) {
                D3D11_BUFFER_DESC bd = {};
                bd.ByteWidth = 32;
                bd.Usage = D3D11_USAGE_DEFAULT;
                bd.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
                bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
                bd.StructureByteStride = 4;
                ID3D11Buffer *buf = nullptr;
                HRESULT hb = dev->CreateBuffer(&bd, nullptr, &buf);
                printf("    CreateBuffer(UAV structured) hr=%08lx buf=%p\n", (unsigned long)hb, (void *)buf);

                D3D11_UNORDERED_ACCESS_VIEW_DESC ud = {};
                ud.Format = DXGI_FORMAT_UNKNOWN;
                ud.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
                ud.Buffer.FirstElement = 0;
                ud.Buffer.NumElements = 8;
                ud.Buffer.Flags = 0;
                ID3D11UnorderedAccessView *uav = nullptr;
                HRESULT hu = buf ? dev->CreateUnorderedAccessView(buf, &ud, &uav) : E_FAIL;
                printf("    CreateUnorderedAccessView hr=%08lx uav=%p\n", (unsigned long)hu, (void *)uav);

                D3D11_BUFFER_DESC sd = {};
                sd.ByteWidth = 32;
                sd.Usage = D3D11_USAGE_STAGING;
                sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
                ID3D11Buffer *stg = nullptr;
                HRESULT hs = dev->CreateBuffer(&sd, nullptr, &stg);
                printf("    CreateBuffer(staging) hr=%08lx stg=%p\n", (unsigned long)hs, (void *)stg);

                if (SUCCEEDED(hb) && SUCCEEDED(hu) && SUCCEEDED(hs) && buf && uav && stg) {
                    ctx->CSSetShader(cs, nullptr, 0);
                    ctx->CSSetUnorderedAccessViews(0, 1, &uav, nullptr);
                    ctx->Dispatch(2, 1, 1);
                    ctx->CopyResource(stg, buf);
                    ctx->Flush();
                    D3D11_MAPPED_SUBRESOURCE m = {};
                    HRESULT hm = ctx->Map(stg, 0, D3D11_MAP_READ, 0, &m);
                    printf("    Map(staging) hr=%08lx\n", (unsigned long)hm);
                    if (SUCCEEDED(hm)) {
                        const unsigned *v = (const unsigned *)m.pData;
                        printf("    out:");
                        for (int i = 0; i < 8; i++)
                            printf(" %u", v[i]);
                        printf("\n");
                        ok = true;
                        for (int i = 0; i < 8; i++) {
                            unsigned gid = (unsigned)i / 4;
                            unsigned gi = (unsigned)i % 4;
                            unsigned exp = (unsigned)i * 1000u + gid * 100u + gi * 10u + gi;
                            if (v[i] != exp)
                                ok = false;
                        }
                        ctx->Unmap(stg, 0);
                    }
                    ID3D11UnorderedAccessView *nullUAV = nullptr;
                    ctx->CSSetUnorderedAccessViews(0, 1, &nullUAV, nullptr);
                    ctx->CSSetShader(nullptr, nullptr, 0);
                }
                if (stg) stg->Release();
                if (uav) uav->Release();
                if (buf) buf->Release();
            }
            if (cs) cs->Release();
            csb->Release();
        }
        printf("  T12 -> %s\n", ok ? "PASS" : "FAIL");
        if (ok) g_pass++; else g_fail++;
    }

    // ---- T13: structured + raw UAV atomics (imm/non-imm, multi-UAV) ----
    printf("-- T13 uav_atomics --\n");
    {
        bool ok = false;
        ID3DBlob *csb = compile_hlsl(HLSL_CS_ATOMIC_UAV, "cs", "cs_5_0");
        if (csb) {
            ID3D11ComputeShader *cs = nullptr;
            HRESULT hc = dev->CreateComputeShader(csb->GetBufferPointer(), csb->GetBufferSize(), nullptr, &cs);
            printf("    CreateComputeShader(T13) hr=%08lx cs=%p\n", (unsigned long)hc, (void *)cs);
            if (SUCCEEDED(hc) && cs) {
                unsigned u0_init[288], u1_init[64], u2_init[128], res_init[256];
                for (int i = 0; i < 288; i++) u0_init[i] = 0xFEED0000u + (unsigned)i;
                for (int t = 0; t < 16; t++) {
                    u0_init[0*16+t] = 1000u + (unsigned)t;
                    u0_init[1*16+t] = 0xF0F0F000u | (unsigned)t;
                    u0_init[2*16+t] = 0x000F0000u | (unsigned)t;
                    u0_init[3*16+t] = 0x55550000u ^ (unsigned)t;
                    u0_init[4*16+t] = 1000u + (unsigned)t;
                    u0_init[5*16+t] = 1000u + (unsigned)t;
                    u0_init[6*16+t] = 0x12340000u + (unsigned)t;
                    u0_init[7*16+t] = 0x00010000u + (unsigned)t;
                    u0_init[8*16+t] = 0x00020000u + (unsigned)t;
                    u0_init[9*16+t] = 0x00007000u + (unsigned)t;
                    u0_init[10*16+t] = 0x00002000u + (unsigned)t;
                    u0_init[11*16+t] = 0xF0F0F000u | (unsigned)t;
                    u0_init[12*16+t] = 0x000F0000u | (unsigned)t;
                    u0_init[13*16+t] = 0x55550000u ^ (unsigned)t;
                    u0_init[14*16+t] = 1000u + (unsigned)t;
                    u0_init[15*16+t] = 1000u + (unsigned)t;
                    for (int g = 0; g < 4; g++)
                        u1_init[g*16+t] = (unsigned)(((int)t - 8) * 100);
                }
                u0_init[256] = 0; u0_init[257] = 0xFFFFFFFFu; u0_init[258] = 0;
                u0_init[259] = 0; u0_init[260] = 0xFFFFFFFFu; u0_init[261] = 0;
                for (int i = 0; i < 128; i++) u2_init[i] = 0xEEEE0000u + (unsigned)i;
                for (int t = 0; t < 16; t++) {
                    u2_init[0+t] = 100u + (unsigned)t;
                    u2_init[16+t] = 0xF0000000u | (unsigned)t;
                    u2_init[32+t] = 0x1000u + (unsigned)t;
                    u2_init[48+t] = 0x3000u + (unsigned)t;
                    u2_init[80+t] = 400u + (unsigned)t;
                    u2_init[96+t] = 0x5000u + (unsigned)t;
                    u2_init[112+t] = 0x5500u + (unsigned)t;
                }
                u2_init[64] = 0;
                for (int i = 0; i < 256; i++) res_init[i] = 0xCCCCCCCCu;

                ID3D11Buffer *b0 = make_uav_buf(dev, 1152, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 4, u0_init, "T13 u0");
                ID3D11Buffer *b1 = make_uav_buf(dev, 256, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 4, u1_init, "T13 u1");
                ID3D11Buffer *b2 = make_uav_buf(dev, 512, D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS, 0, u2_init, "T13 u2raw");
                ID3D11Buffer *bres = make_uav_buf(dev, 1024, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 4, res_init, "T13 res");
                ID3D11UnorderedAccessView *uav0 = make_uav(dev, b0, DXGI_FORMAT_UNKNOWN, 0, 288, 0, "T13 u0");
                ID3D11UnorderedAccessView *uav1 = make_uav(dev, b1, DXGI_FORMAT_UNKNOWN, 0, 64, 0, "T13 u1");
                ID3D11UnorderedAccessView *uav2 = make_uav(dev, b2, DXGI_FORMAT_R32_TYPELESS, 0, 128, D3D11_BUFFER_UAV_FLAG_RAW, "T13 u2raw");
                ID3D11UnorderedAccessView *uav3 = make_uav(dev, bres, DXGI_FORMAT_UNKNOWN, 0, 256, 0, "T13 res");
                ID3D11Buffer *s0 = make_stg_buf(dev, 1152, "T13 u0");
                ID3D11Buffer *s1 = make_stg_buf(dev, 256, "T13 u1");
                ID3D11Buffer *s2 = make_stg_buf(dev, 512, "T13 u2raw");
                ID3D11Buffer *sres = make_stg_buf(dev, 1024, "T13 res");
                if (b0 && b1 && b2 && bres && uav0 && uav1 && uav2 && uav3 && s0 && s1 && s2 && sres) {
                    ctx->CSSetShader(cs, nullptr, 0);
                    ID3D11UnorderedAccessView *uavs[4] = { uav0, uav1, uav2, uav3 };
                    ctx->CSSetUnorderedAccessViews(0, 4, uavs, nullptr);
                    ctx->Dispatch(1, 1, 1);
                    unsigned u0_got[288], u1_got[64], u2_got[128], res_got[256];
                    bool rb = rb_words(ctx, b0, s0, 1152, u0_got, "u0");
                    rb = rb_words(ctx, b1, s1, 256, u1_got, "u1") && rb;
                    rb = rb_words(ctx, b2, s2, 512, u2_got, "u2raw") && rb;
                    rb = rb_words(ctx, bres, sres, 1024, res_got, "res") && rb;
                    if (rb) {
                        unsigned u0_exp[288], u1_exp[64], u2_exp[128], res_exp[256];
                        memcpy(u0_exp, u0_init, sizeof u0_exp);
                        memcpy(u1_exp, u1_init, sizeof u1_exp);
                        memcpy(u2_exp, u2_init, sizeof u2_exp);
                        for (int i = 0; i < 256; i++) res_exp[i] = 0xCCCCCCCCu;
                        for (int t = 0; t < 16; t++) {
                            unsigned ut = (unsigned)t;
                            u0_exp[0*16+t] = 1000u + ut + (ut + 1u);
                            u0_exp[1*16+t] = (0xF0F0F000u | ut) & 0x0FF0FF0Fu;
                            u0_exp[2*16+t] = (0x000F0000u | ut) | 0xF000F000u;
                            u0_exp[3*16+t] = (0x55550000u ^ ut) ^ 0xAAAA0000u;
                            u0_exp[4*16+t] = 500u;
                            u0_exp[5*16+t] = 2000u;
                            u0_exp[6*16+t] = 0xDEAD0000u + ut;
                            u0_exp[7*16+t] = 0x9000u + ut;
                            u0_exp[8*16+t] = 0x20000u + ut;
                            u0_exp[9*16+t] = 0x8000u + ut;
                            u0_exp[10*16+t] = 0x2000u + ut;
                            u0_exp[11*16+t] = (0xF0F0F000u | ut) & 0x0FF0FF0Fu;
                            u0_exp[12*16+t] = (0x000F0000u | ut) | 0xF000F000u;
                            u0_exp[13*16+t] = (0x55550000u ^ ut) ^ 0xAAAA0000u;
                            u0_exp[14*16+t] = 500u;
                            u0_exp[15*16+t] = 2000u;
                            res_exp[0*16+t] = 1000u + ut;
                            res_exp[1*16+t] = 0xF0F0F000u | ut;
                            res_exp[2*16+t] = 0x000F0000u | ut;
                            res_exp[3*16+t] = 0x55550000u ^ ut;
                            res_exp[4*16+t] = 1000u + ut;
                            res_exp[5*16+t] = 1000u + ut;
                            res_exp[6*16+t] = 0x12340000u + ut;
                            res_exp[7*16+t] = 0x10000u + ut;
                            res_exp[8*16+t] = 0x20000u + ut;
                            int ini = ((int)t - 8) * 100;
                            u1_exp[0*16+t] = (unsigned)(ini < -50 ? ini : -50);
                            u1_exp[1*16+t] = (unsigned)(ini > -50 ? ini : -50);
                            u1_exp[2*16+t] = (unsigned)(ini < 500 ? ini : 500);
                            u1_exp[3*16+t] = (unsigned)(ini > 500 ? ini : 500);
                            res_exp[160+t] = (unsigned)ini;
                            res_exp[176+t] = (unsigned)ini;
                            u2_exp[0+t] = (100u + ut) + (1000u + ut);
                            u2_exp[16+t] = (0xF0000000u | ut) | 0x0F0F000Fu;
                            u2_exp[32+t] = 0x2000u + ut;
                            u2_exp[48+t] = 0xFFFFFFFFu - ut;
                            u2_exp[80+t] = (400u + ut) + 7u;
                            u2_exp[96+t] = 0x6000u + ut;
                            res_exp[192+t] = 100u + ut;
                            res_exp[208+t] = 0xF0000000u | ut;
                            res_exp[224+t] = 0x1000u + ut;
                            res_exp[240+t] = 0x3000u + ut;
                        }
                        u0_exp[256] = 136u; u0_exp[257] = 0xFFFF0000u;
                        u0_exp[258] = 0xFFFFu; u0_exp[259] = 0x10101010u;
                        u0_exp[260] = 1000u; u0_exp[261] = 1015u;
                        u2_exp[64] = 136u;
                        int shown = 0, bad = 0;
                        bad += check_words("u0", u0_got, u0_exp, 288, &shown);
                        bad += check_words("u1", u1_got, u1_exp, 64, &shown);
                        bad += check_words("u2raw", u2_got, u2_exp, 128, &shown);
                        bad += check_words("res", res_got, res_exp, 256, &shown);
                        printf("    T13 mismatches=%d\n", bad);
                        ok = (bad == 0);
                    }
                    ID3D11UnorderedAccessView *nulls[4] = {};
                    ctx->CSSetUnorderedAccessViews(0, 4, nulls, nullptr);
                    ctx->CSSetShader(nullptr, nullptr, 0);
                }
                if (sres) sres->Release();
                if (s2) s2->Release();
                if (s1) s1->Release();
                if (s0) s0->Release();
                if (uav3) uav3->Release();
                if (uav2) uav2->Release();
                if (uav1) uav1->Release();
                if (uav0) uav0->Release();
                if (bres) bres->Release();
                if (b2) b2->Release();
                if (b1) b1->Release();
                if (b0) b0->Release();
            }
            if (cs) cs->Release();
            csb->Release();
        }
        printf("  T13 -> %s\n", ok ? "PASS" : "FAIL");
        if (ok) g_pass++; else g_fail++;
    }

    // ---- T14: typed UAV (RWBuffer uint/float/int) + typed atomics + Clear UAV ----
    printf("-- T14 typed_uav_clear --\n");
    {
        bool ok = false;
        ID3DBlob *csb = compile_hlsl(HLSL_CS_TYPED_UAV, "cs", "cs_5_0");
        if (csb) {
            ID3D11ComputeShader *cs = nullptr;
            HRESULT hc = dev->CreateComputeShader(csb->GetBufferPointer(), csb->GetBufferSize(), nullptr, &cs);
            printf("    CreateComputeShader(T14) hr=%08lx cs=%p\n", (unsigned long)hc, (void *)cs);
            if (SUCCEEDED(hc) && cs) {
                unsigned ub_init[300], ib_init[128], res_init[256];
                float fb_init[64], fres_init[32];
                for (int i = 0; i < 300; i++) ub_init[i] = 0xAAAA0000u + (unsigned)i;
                for (int i = 0; i < 128; i++) ib_init[i] = 0;
                for (int i = 0; i < 64; i++) fb_init[i] = 0.0f;
                for (int i = 0; i < 32; i++) fres_init[i] = 0.0f;
                for (int i = 0; i < 256; i++) res_init[i] = 0xCCCCCCCCu;
                for (int t = 0; t < 16; t++) {
                    unsigned ut = (unsigned)t;
                    ub_init[0+t] = 10u + ut;
                    ub_init[16+t] = 0x12340000u + ut;
                    ib_init[32+t] = (unsigned)(-100 + t);
                    ub_init[48+t] = 500u + ut;
                    ub_init[64+t] = 0x1000u + ut;
                    ub_init[80+t] = 0x3000u + ut;
                    ib_init[96+t] = (unsigned)(-10 + t);
                    ib_init[112+t] = (unsigned)(40 + t);
                    ub_init[256+t] = 0x11110000u + ut;
                    ub_init[272+t] = 0xC0DE0000u + ut;
                    fb_init[0+t] = (float)(t + 1) * 0.5f;
                    fb_init[16+t] = (float)(t + 1) * 1.5f;
                }
                ID3D11Buffer *bub = make_uav_buf(dev, 1200, 0, 0, ub_init, "T14 ub");
                ID3D11Buffer *bfb = make_uav_buf(dev, 256, 0, 0, fb_init, "T14 fb");
                ID3D11Buffer *bib = make_uav_buf(dev, 512, 0, 0, ib_init, "T14 ib");
                ID3D11Buffer *bres = make_uav_buf(dev, 1024, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 4, res_init, "T14 res");
                ID3D11Buffer *bfres = make_uav_buf(dev, 128, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 4, fres_init, "T14 fres");
                ID3D11UnorderedAccessView *uav_ub = make_uav(dev, bub, DXGI_FORMAT_R32_UINT, 0, 300, 0, "T14 ub");
                ID3D11UnorderedAccessView *uav_fb = make_uav(dev, bfb, DXGI_FORMAT_R32_FLOAT, 0, 64, 0, "T14 fb");
                ID3D11UnorderedAccessView *uav_ib = make_uav(dev, bib, DXGI_FORMAT_R32_SINT, 0, 128, 0, "T14 ib");
                ID3D11UnorderedAccessView *uav_res = make_uav(dev, bres, DXGI_FORMAT_UNKNOWN, 0, 256, 0, "T14 res");
                ID3D11UnorderedAccessView *uav_fres = make_uav(dev, bfres, DXGI_FORMAT_UNKNOWN, 0, 32, 0, "T14 fres");
                ID3D11UnorderedAccessView *uav_clr = make_uav(dev, bub, DXGI_FORMAT_R32_UINT, 256, 16, 0, "T14 clr256");
                ID3D11Buffer *sres = make_stg_buf(dev, 1024, "T14 res");
                ID3D11Buffer *sfres = make_stg_buf(dev, 128, "T14 fres");
                if (bub && bfb && bib && bres && bfres && uav_ub && uav_fb && uav_ib && uav_res && uav_fres && uav_clr && sres && sfres) {
                    UINT cv[4] = { 0xABCD1234u, 0, 0, 0 };
                    ctx->ClearUnorderedAccessViewUint(uav_clr, cv);
                    ctx->Flush();
                    ctx->CSSetShader(cs, nullptr, 0);
                    ID3D11UnorderedAccessView *uavs[5] = { uav_ub, uav_fb, uav_ib, uav_res, uav_fres };
                    ctx->CSSetUnorderedAccessViews(0, 5, uavs, nullptr);
                    ctx->Dispatch(1, 1, 1);
                    unsigned res_got[256];
                    float fres_got[32];
                    bool rb = rb_words(ctx, bres, sres, 1024, res_got, "res");
                    rb = rb_words(ctx, bfres, sfres, 128, (unsigned *)fres_got, "fres") && rb;
                    if (rb) {
                        unsigned res_exp[256];
                        for (int i = 0; i < 256; i++) res_exp[i] = 0xCCCCCCCCu;
                        for (int t = 0; t < 16; t++) {
                            unsigned ut = (unsigned)t;
                            int ini = ((int)t - 8) * 100;
                            (void)ini;
                            res_exp[0+t] = 110u + ut;
                            res_exp[16+t] = (0x12340000u + ut) ^ 0x5A5A0000u;
                            res_exp[32+t] = (unsigned)(-100 + 2 * t);
                            res_exp[48+t] = 500u + ut;
                            res_exp[64+t] = 0x1000u + ut;
                            res_exp[80+t] = 0x3000u + ut;
                            res_exp[96+t] = (unsigned)(-10 + t);
                            res_exp[112+t] = (unsigned)(40 + t);
                            res_exp[128+t] = 501u + 2u * ut;
                            res_exp[144+t] = 0x2000u + ut;
                            res_exp[160+t] = 0x3000u + ut;
                            res_exp[176+t] = (unsigned)(((-10 + t) < -5) ? (-10 + t) : -5);
                            res_exp[192+t] = (unsigned)(((40 + t) > 50) ? (40 + t) : 50);
                            res_exp[208+t] = 0xABCD1234u;
                            res_exp[224+t] = 0xABCD1334u;
                            res_exp[240+t] = 0xC0DE0000u + ut;
                        }
                        int shown = 0, bad = 0;
                        bad += check_words("res", res_got, res_exp, 256, &shown);
                        for (int t = 0; t < 16; t++) {
                            float e0 = (float)(t + 1) * 0.5f * 2.0f + 1.0f;
                            float e1 = -((float)(t + 1) * 1.5f);
                            if (fres_got[t] != e0) {
                                bad++;
                                if (shown < 16) { printf("    MISMATCH fres[%d] exp=%f got=%f\n", t, e0, fres_got[t]); shown++; }
                            }
                            if (fres_got[16+t] != e1) {
                                bad++;
                                if (shown < 16) { printf("    MISMATCH fres[%d] exp=%f got=%f\n", 16+t, e1, fres_got[16+t]); shown++; }
                            }
                        }
                        printf("    T14 mismatches=%d\n", bad);
                        ok = (bad == 0);
                    }
                    ID3D11UnorderedAccessView *nulls[5] = {};
                    ctx->CSSetUnorderedAccessViews(0, 5, nulls, nullptr);
                    ctx->CSSetShader(nullptr, nullptr, 0);
                }
                if (sfres) sfres->Release();
                if (sres) sres->Release();
                if (uav_clr) uav_clr->Release();
                if (uav_fres) uav_fres->Release();
                if (uav_res) uav_res->Release();
                if (uav_ib) uav_ib->Release();
                if (uav_fb) uav_fb->Release();
                if (uav_ub) uav_ub->Release();
                if (bfres) bfres->Release();
                if (bres) bres->Release();
                if (bib) bib->Release();
                if (bfb) bfb->Release();
                if (bub) bub->Release();
            }
            if (cs) cs->Release();
            csb->Release();
        }
        printf("  T14 -> %s\n", ok ? "PASS" : "FAIL");
        if (ok) g_pass++; else g_fail++;
    }

    // ---- T15: TGSM raw/structured + barriers + TGSM atomics ----
    printf("-- T15 tgsm_barrier --\n");
    {
        bool ok = false;
        ID3DBlob *csb = compile_hlsl(HLSL_CS_TGSM, "cs", "cs_5_0");
        if (csb) {
            ID3D11ComputeShader *cs = nullptr;
            HRESULT hc = dev->CreateComputeShader(csb->GetBufferPointer(), csb->GetBufferSize(), nullptr, &cs);
            printf("    CreateComputeShader(T15) hr=%08lx cs=%p\n", (unsigned long)hc, (void *)cs);
            if (SUCCEEDED(hc) && cs) {
                unsigned out_init[96];
                for (int i = 0; i < 96; i++) out_init[i] = 0xEEEE0000u + (unsigned)i;
                ID3D11Buffer *bout = make_uav_buf(dev, 384, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 4, out_init, "T15 out");
                ID3D11UnorderedAccessView *uav_out = make_uav(dev, bout, DXGI_FORMAT_UNKNOWN, 0, 96, 0, "T15 out");
                ID3D11Buffer *sout = make_stg_buf(dev, 384, "T15 out");
                if (bout && uav_out && sout) {
                    ctx->CSSetShader(cs, nullptr, 0);
                    ctx->CSSetUnorderedAccessViews(0, 1, &uav_out, nullptr);
                    ctx->Dispatch(1, 1, 1);
                    unsigned got[96];
                    if (rb_words(ctx, bout, sout, 384, got, "out")) {
                        unsigned exp[96];
                        memcpy(exp, out_init, sizeof exp);
                        int seen[16] = {};
                        bool perm_bad = false;
                        for (int t = 0; t < 16; t++) {
                            unsigned ut = (unsigned)t;
                            exp[0+t] = 115u - ut;
                            exp[16+t] = 200u + 2u * ((ut + 3u) & 15u);
                            exp[32+t] = 0x00F01000u + ut;
                            exp[48+t] = 0x2010u + ut;
                            unsigned v = got[64+t];
                            if (v >= 16u || seen[v]) perm_bad = true;
                            else seen[v] = 1;
                        }
                        for (int i = 0; i < 16; i++) if (!seen[i]) perm_bad = true;
                        exp[80] = 16u; exp[81] = 0x55AA0000u; exp[82] = 0xCAFEBABEu;
                        int shown = 0, bad = 0;
                        /* out[64..79] holds atomic old values: order is not
                         * guaranteed, validate the full permutation above and
                         * compare all deterministic ranges here. */
                        bad += check_words("out", got, exp, 64, &shown);
                        bad += check_words("out_hi", got + 80, exp + 80, 16, &shown);
                        if (perm_bad) {
                            bad++;
                            printf("    MISMATCH out[64..79] atomic old values not a permutation of 0..15\n");
                        }
                        printf("    T15 mismatches=%d\n", bad);
                        ok = (bad == 0);
                    }
                    ID3D11UnorderedAccessView *nullUAV = nullptr;
                    ctx->CSSetUnorderedAccessViews(0, 1, &nullUAV, nullptr);
                    ctx->CSSetShader(nullptr, nullptr, 0);
                }
                if (sout) sout->Release();
                if (uav_out) uav_out->Release();
                if (bout) bout->Release();
            }
            if (cs) cs->Release();
            csb->Release();
        }
        printf("  T15 -> %s\n", ok ? "PASS" : "FAIL");
        if (ok) g_pass++; else g_fail++;
    }

    // ---- T16: multi-component structured/raw LD/STORE + swizzles ----
    printf("-- T16 uav_multi_ldst --\n");
    {
        bool ok = false;
        ID3DBlob *csb = compile_hlsl(HLSL_CS_UAV_MULTI, "cs", "cs_5_0");
        if (csb) {
            ID3D11ComputeShader *cs = nullptr;
            HRESULT hc = dev->CreateComputeShader(csb->GetBufferPointer(), csb->GetBufferSize(), nullptr, &cs);
            printf("    CreateComputeShader(T16) hr=%08lx cs=%p\n", (unsigned long)hc, (void *)cs);
            if (SUCCEEDED(hc) && cs) {
                unsigned u0_init[96], u1_init[224], u2_init[32], out_init[64];
                for (int i = 0; i < 96; i++) u0_init[i] = 0xEEEE0000u + (unsigned)i;
                for (int i = 0; i < 224; i++) u1_init[i] = 0xEEEE0000u + (unsigned)i;
                for (int i = 0; i < 32; i++) u2_init[i] = 0xDDDD0000u + (unsigned)i;
                for (int i = 0; i < 64; i++) out_init[i] = 0xEEEE0000u + (unsigned)i;
                for (int t = 0; t < 8; t++) {
                    unsigned ut = (unsigned)t;
                    u0_init[(t)*4+0] = 0x1000u + ut;
                    u0_init[(t)*4+1] = 0x2000u + ut;
                    u0_init[(t)*4+2] = 0x3000u + ut;
                    u0_init[(t)*4+3] = 0x4000u + ut;
                    u0_init[(16+t)*4+0] = 0x5000u + ut;
                    u0_init[(16+t)*4+1] = 0x6000u + ut;
                    u0_init[(16+t)*4+2] = 0x7000u + ut;
                    u0_init[(16+t)*4+3] = 0x8000u + ut;
                    u1_init[32+2*t+0] = 0xA000u + ut;
                    u1_init[32+2*t+1] = 0xB000u + ut;
                    for (int k = 0; k < 3; k++)
                        u1_init[64+3*t+k] = (unsigned)(k + 1) * 0x100u + ut;
                    for (int k = 0; k < 4; k++)
                        u1_init[96+4*t+k] = (unsigned)(k + 1) * 0x10000u + ut;
                    u2_init[2*t+0] = 0x1100u + ut;
                    u2_init[2*t+1] = 0x2200u + ut;
                }
                ID3D11Buffer *b0 = make_uav_buf(dev, 384, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 16, u0_init, "T16 u0");
                ID3D11Buffer *b1 = make_uav_buf(dev, 896, D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS, 0, u1_init, "T16 u1raw");
                ID3D11Buffer *b2 = make_uav_buf(dev, 128, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 8, u2_init, "T16 u2pair");
                ID3D11Buffer *bout = make_uav_buf(dev, 256, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 4, out_init, "T16 out");
                ID3D11UnorderedAccessView *uav0 = make_uav(dev, b0, DXGI_FORMAT_UNKNOWN, 0, 24, 0, "T16 u0");
                ID3D11UnorderedAccessView *uav1 = make_uav(dev, b1, DXGI_FORMAT_R32_TYPELESS, 0, 224, D3D11_BUFFER_UAV_FLAG_RAW, "T16 u1raw");
                ID3D11UnorderedAccessView *uav2 = make_uav(dev, b2, DXGI_FORMAT_UNKNOWN, 0, 16, 0, "T16 u2pair");
                ID3D11UnorderedAccessView *uav3 = make_uav(dev, bout, DXGI_FORMAT_UNKNOWN, 0, 64, 0, "T16 out");
                ID3D11Buffer *s0 = make_stg_buf(dev, 384, "T16 u0");
                ID3D11Buffer *s1 = make_stg_buf(dev, 896, "T16 u1raw");
                ID3D11Buffer *s2 = make_stg_buf(dev, 128, "T16 u2pair");
                ID3D11Buffer *sout = make_stg_buf(dev, 256, "T16 out");
                if (b0 && b1 && b2 && bout && uav0 && uav1 && uav2 && uav3 && s0 && s1 && s2 && sout) {
                    ctx->CSSetShader(cs, nullptr, 0);
                    ID3D11UnorderedAccessView *uavs[4] = { uav0, uav1, uav2, uav3 };
                    ctx->CSSetUnorderedAccessViews(0, 4, uavs, nullptr);
                    ctx->Dispatch(1, 1, 1);
                    unsigned u0_got[96], u1_got[224], u2_got[32], out_got[64];
                    bool rb = rb_words(ctx, b0, s0, 384, u0_got, "u0");
                    rb = rb_words(ctx, b1, s1, 896, u1_got, "u1raw") && rb;
                    rb = rb_words(ctx, b2, s2, 128, u2_got, "u2pair") && rb;
                    rb = rb_words(ctx, bout, sout, 256, out_got, "out") && rb;
                    if (rb) {
                        unsigned u0_exp[96], u1_exp[224], u2_exp[32], out_exp[64];
                        memcpy(u0_exp, u0_init, sizeof u0_exp);
                        memcpy(u1_exp, u1_init, sizeof u1_exp);
                        memcpy(u2_exp, u2_init, sizeof u2_exp);
                        memcpy(out_exp, out_init, sizeof out_exp);
                        for (int t = 0; t < 8; t++) {
                            unsigned ut = (unsigned)t;
                            u0_exp[(8+t)*4+0] = 0x4000u + 2u * ut;
                            u0_exp[(8+t)*4+1] = 0x3000u + 2u * ut + 1u;
                            u0_exp[(8+t)*4+2] = 0x2000u + 2u * ut + 1u;
                            u0_exp[(8+t)*4+3] = 0x1000u + 3u * ut;
                            u1_exp[4*t+0] = 0x5000u + ut;
                            u1_exp[4*t+1] = 0x6000u + ut;
                            u1_exp[4*t+2] = 0x7000u + ut;
                            u1_exp[4*t+3] = 0x8000u + ut;
                            u1_exp[128+2*t+0] = 0xB000u + ut;
                            u1_exp[128+2*t+1] = 0xA000u + ut;
                            u1_exp[160+3*t+0] = 0x300u + ut;
                            u1_exp[160+3*t+1] = 0x200u + ut;
                            u1_exp[160+3*t+2] = 0x100u + ut;
                            u1_exp[192+4*t+0] = 0x40000u + ut;
                            u1_exp[192+4*t+1] = 0x30000u + ut;
                            u1_exp[192+4*t+2] = 0x20000u + ut;
                            u1_exp[192+4*t+3] = 0x10000u + ut;
                            u2_exp[2*(8+t)+0] = 0x1101u + ut;
                            u2_exp[2*(8+t)+1] = 0xFFFF2200u + ut;
                            out_exp[t] = 0x4000u + ut;
                            out_exp[8+t] = 0x2000u + 2u * ut + 1u;
                            unsigned ax = 0xA000u + ut, ay = 0xB000u + ut;
                            out_exp[16+t] = ax ^ (ay << 16);
                            out_exp[24+t] = 0x600u + 3u * ut;
                            out_exp[32+t] = 0xA0000u + 4u * ut;
                            out_exp[40+t] = 0xFFFF2200u + ut;
                            out_exp[48+t] = 0x1100u + ut;
                        }
                        int shown = 0, bad = 0;
                        bad += check_words("u0", u0_got, u0_exp, 96, &shown);
                        bad += check_words("u1raw", u1_got, u1_exp, 224, &shown);
                        bad += check_words("u2pair", u2_got, u2_exp, 32, &shown);
                        bad += check_words("out", out_got, out_exp, 64, &shown);
                        printf("    T16 mismatches=%d\n", bad);
                        ok = (bad == 0);
                    }
                    ID3D11UnorderedAccessView *nulls[4] = {};
                    ctx->CSSetUnorderedAccessViews(0, 4, nulls, nullptr);
                    ctx->CSSetShader(nullptr, nullptr, 0);
                }
                if (sout) sout->Release();
                if (s2) s2->Release();
                if (s1) s1->Release();
                if (s0) s0->Release();
                if (uav3) uav3->Release();
                if (uav2) uav2->Release();
                if (uav1) uav1->Release();
                if (uav0) uav0->Release();
                if (bout) bout->Release();
                if (b2) b2->Release();
                if (b1) b1->Release();
                if (b0) b0->Release();
            }
            if (cs) cs->Release();
            csb->Release();
        }
        printf("  T16 -> %s\n", ok ? "PASS" : "FAIL");
        if (ok) g_pass++; else g_fail++;
    }

    // ---- T17: SRV raw/structured buffer loads (StructuredBuffer/ByteAddressBuffer) ----
    printf("-- T17 srv_buffer_read --\n");
    {
        bool ok = false;
        ID3DBlob *csb = compile_hlsl(HLSL_CS_SRV, "cs", "cs_5_0");
        if (csb) {
            ID3D11ComputeShader *cs = nullptr;
            HRESULT hc = dev->CreateComputeShader(csb->GetBufferPointer(), csb->GetBufferSize(), nullptr, &cs);
            printf("    CreateComputeShader(T17) hr=%08lx cs=%p\n", (unsigned long)hc, (void *)cs);
            if (SUCCEEDED(hc) && cs) {
                unsigned u_init[32], p_init[48], r_init[64], v_init[96], out_init[256];
                for (int i = 0; i < 32; i++) u_init[i] = 0x1000u + (unsigned)i;
                for (int i = 0; i < 24; i++) {
                    p_init[2*i+0] = 0x2000u + (unsigned)i;
                    p_init[2*i+1] = 0x3000u + (unsigned)i;
                }
                for (int i = 0; i < 64; i++) r_init[i] = 0x8000u + (unsigned)i;
                for (int i = 0; i < 24; i++) {
                    v_init[4*i+0] = 0x4000u + (unsigned)i;
                    v_init[4*i+1] = 0x5000u + (unsigned)i;
                    v_init[4*i+2] = 0x6000u + (unsigned)i;
                    v_init[4*i+3] = 0x7000u + (unsigned)i;
                }
                for (int i = 0; i < 256; i++) out_init[i] = 0;
                ID3D11Buffer *bu = make_srv_buf(dev, 128, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 4, u_init, "T17 srcU");
                ID3D11Buffer *bp = make_srv_buf(dev, 192, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 8, p_init, "T17 srcP");
                ID3D11Buffer *br = make_srv_buf(dev, 256, D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS, 0, r_init, "T17 srcR");
                ID3D11Buffer *bv = make_srv_buf(dev, 384, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 16, v_init, "T17 srcV");
                ID3D11Buffer *bo = make_uav_buf(dev, 1024, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 4, out_init, "T17 out");
                ID3D11ShaderResourceView *su = make_srv(dev, bu, false, DXGI_FORMAT_UNKNOWN, 4, 16, "T17 u");
                ID3D11ShaderResourceView *sp = make_srv(dev, bp, false, DXGI_FORMAT_UNKNOWN, 2, 16, "T17 p");
                ID3D11ShaderResourceView *sr = make_srv(dev, br, true, DXGI_FORMAT_R32_TYPELESS, 8, 40, "T17 r");
                ID3D11ShaderResourceView *sv = make_srv(dev, bv, false, DXGI_FORMAT_UNKNOWN, 3, 16, "T17 v");
                ID3D11UnorderedAccessView *uav = make_uav(dev, bo, DXGI_FORMAT_UNKNOWN, 0, 256, 0, "T17 out");
                ID3D11Buffer *sout = make_stg_buf(dev, 1024, "T17 out");
                if (bu && bp && br && bv && bo && su && sp && sr && sv && uav && sout) {
                    ID3D11ShaderResourceView *srvs[4] = { su, sp, sr, sv };
                    ctx->CSSetShader(cs, nullptr, 0);
                    ctx->CSSetShaderResources(0, 4, srvs);
                    ctx->CSSetUnorderedAccessViews(0, 1, &uav, nullptr);
                    ctx->Dispatch(1, 1, 1);
                    ID3D11ShaderResourceView *null_srvs[4] = {};
                    ID3D11UnorderedAccessView *null_uavs[1] = {};
                    ctx->CSSetShaderResources(0, 4, null_srvs);
                    ctx->CSSetUnorderedAccessViews(0, 1, null_uavs, nullptr);
                    ctx->CSSetShader(nullptr, nullptr, 0);
                    unsigned got[256];
                    if (rb_words(ctx, bo, sout, 1024, got, "out")) {
                        unsigned exp[256];
                        memset(exp, 0, sizeof exp);
                        for (int t = 0; t < 16; t++) {
                            unsigned ut = (unsigned)t;
                            exp[t*16+0] = 0x1000u + 4u + ut;
                            exp[t*16+1] = 0x2000u + 2u + ut;
                            exp[t*16+2] = 0x3000u + 2u + ut;
                            exp[t*16+3] = 0x8000u + 8u + 2u * ut;
                            exp[t*16+4] = 0x8000u + 8u + 2u * ut + 1u;
                            exp[t*16+5] = 0x4000u + 3u + ut;
                            exp[t*16+6] = 0x5000u + 3u + ut;
                            exp[t*16+7] = 0x6000u + 3u + ut;
                            exp[t*16+8] = 0x7000u + 3u + ut;
                            exp[t*16+9] = exp[t*16+2] ^ exp[t*16+1];
                        }
                        int shown = 0, bad = 0;
                        bad += check_words("out", got, exp, 256, &shown);
                        printf("    T17 mismatches=%d\n", bad);
                        ok = (bad == 0);
                    }
                }
                if (sout) sout->Release();
                if (uav) uav->Release();
                if (sv) sv->Release();
                if (sr) sr->Release();
                if (sp) sp->Release();
                if (su) su->Release();
                if (bo) bo->Release();
                if (bv) bv->Release();
                if (br) br->Release();
                if (bp) bp->Release();
                if (bu) bu->Release();
            }
            if (cs) cs->Release();
            csb->Release();
        }
        printf("  T17 -> %s\n", ok ? "PASS" : "FAIL");
        if (ok) g_pass++; else g_fail++;
    }

    // ---- T18: DispatchIndirect (DRAWINDIRECT_ARGS buffer + non-zero aligned offset) ----
    printf("-- T18 dispatch_indirect --\n");
    {
        bool ok = false;
        static const char *hlsl =
            "RWStructuredBuffer<uint> outb : register(u0);\n"
            "[numthreads(4,1,1)]\n"
            "void cs(uint3 id : SV_DispatchThreadID)\n"
            "{\n"
            "    outb[id.x] = id.x * 7u + 3u;\n"
            "}\n";
        ID3DBlob *csb = compile_hlsl(hlsl, "cs", "cs_5_0");
        if (csb) {
            ID3D11ComputeShader *cs = nullptr;
            HRESULT hc = dev->CreateComputeShader(csb->GetBufferPointer(), csb->GetBufferSize(), nullptr, &cs);
            printf("    CreateComputeShader(T18) hr=%08lx cs=%p\n", (unsigned long)hc, (void *)cs);
            if (SUCCEEDED(hc) && cs) {
                unsigned args_init[8] = {999u, 999u, 999u, 999u, 4u, 1u, 1u, 0u};
                D3D11_BUFFER_DESC ad = {};
                ad.ByteWidth = sizeof(args_init);
                ad.Usage = D3D11_USAGE_DEFAULT;
                ad.BindFlags = 0;
                ad.MiscFlags = D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS;
                D3D11_SUBRESOURCE_DATA asd = {};
                asd.pSysMem = args_init;
                ID3D11Buffer *argbuf = nullptr;
                HRESULT ha = dev->CreateBuffer(&ad, &asd, &argbuf);
                printf("    CreateBuffer(T18 args DRAWINDIRECT_ARGS 32B) hr=%08lx buf=%p\n", (unsigned long)ha, (void *)argbuf);
                unsigned out_init[16];
                for (int i = 0; i < 16; i++) out_init[i] = 0xCCCCCCCCu;
                ID3D11Buffer *buf = make_uav_buf(dev, 64, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 4, out_init, "T18 out");
                ID3D11UnorderedAccessView *uav = make_uav(dev, buf, DXGI_FORMAT_UNKNOWN, 0, 16, 0, "T18 out");
                ID3D11Buffer *stg = make_stg_buf(dev, 64, "T18 out");
                if (argbuf && buf && uav && stg) {
                    ctx->CSSetShader(cs, nullptr, 0);
                    ctx->CSSetUnorderedAccessViews(0, 1, &uav, nullptr);
                    ctx->DispatchIndirect(argbuf, 16);
                    unsigned got[16] = {};
                    if (rb_words(ctx, buf, stg, 64, got, "T18 out")) {
                        unsigned exp[16];
                        int bad = 0;
                        for (int i = 0; i < 16; i++) exp[i] = (unsigned)i * 7u + 3u;
                        printf("    out:");
                        for (int i = 0; i < 16; i++) printf(" %u", got[i]);
                        printf("\n");
                        for (int i = 0; i < 16; i++) {
                            if (got[i] != exp[i]) {
                                if (bad < 8) printf("    MISMATCH T18[%d] exp=%u got=%u\n", i, exp[i], got[i]);
                                bad++;
                            }
                        }
                        printf("    T18 mismatches=%d/16\n", bad);
                        ok = (bad == 0);
                    }
                    ID3D11UnorderedAccessView *nullUAV = nullptr;
                    ctx->CSSetUnorderedAccessViews(0, 1, &nullUAV, nullptr);
                    ctx->CSSetShader(nullptr, nullptr, 0);
                }
                if (stg) stg->Release();
                if (uav) uav->Release();
                if (buf) buf->Release();
                if (argbuf) argbuf->Release();
            }
            if (cs) cs->Release();
            csb->Release();
        }
        printf("  T18 -> %s\n", ok ? "PASS" : "FAIL");
        if (ok) g_pass++; else g_fail++;
    }

    // ---- T19: hand-built SM5.0 DXBC exercising UADDC / USUBB / SWAPC ----
    // (FXC cannot emit uint64 add/sub/compare on SM5.0, so the shader bytecode is
    //  assembled directly: 4 threads, structured UAV u0, 8 dwords per thread.)
    printf("-- T19 uaddc_usubb_swapc (hand-built DXBC) --\n");
    {
        bool ok = false;
        ID3DBlob *dis = nullptr;
        HRESULT hd = D3DDisassemble(k_t19_dxbc, sizeof(k_t19_dxbc), 0, nullptr, &dis);
        printf("    D3DDisassemble(T19) hr=%08lx size=%zu\n", (unsigned long)hd, dis ? dis->GetBufferSize() : 0);
        if (dis) {
            const char *txt = (const char *)dis->GetBufferPointer();
            char line[256];
            int li = 0;
            for (size_t i = 0; i < dis->GetBufferSize(); i++) {
                char ch = txt[i];
                if (ch == '\r') continue;
                if (ch == '\n' || li >= (int)sizeof(line) - 1) {
                    line[li] = 0;
                    if (li > 0) printf("      | %s\n", line);
                    li = 0;
                    if (ch == '\n') continue;
                }
                line[li++] = ch;
            }
            if (li > 0) { line[li] = 0; printf("      | %s\n", line); }
            dis->Release();
        }
        ID3D11ComputeShader *cs = nullptr;
        HRESULT hc = dev->CreateComputeShader(k_t19_dxbc, sizeof(k_t19_dxbc), nullptr, &cs);
        printf("    CreateComputeShader(T19) hr=%08lx cs=%p\n", (unsigned long)hc, (void *)cs);
        if (SUCCEEDED(hc) && cs) {
            unsigned out_init[32];
            for (int i = 0; i < 32; i++) out_init[i] = 0xCCCCCCCCu;
            ID3D11Buffer *buf = make_uav_buf(dev, 128, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 4, out_init, "T19 out");
            ID3D11UnorderedAccessView *uav = make_uav(dev, buf, DXGI_FORMAT_UNKNOWN, 0, 32, 0, "T19 out");
            ID3D11Buffer *stg = make_stg_buf(dev, 128, "T19 out");
            if (buf && uav && stg) {
                ctx->CSSetShader(cs, nullptr, 0);
                ctx->CSSetUnorderedAccessViews(0, 1, &uav, nullptr);
                ctx->Dispatch(1, 1, 1);
                unsigned got[32] = {};
                if (rb_words(ctx, buf, stg, 128, got, "T19 out")) {
                    int bad = 0;
                    for (int t = 0; t < 4; t++) {
                        printf("    t%d sum=%08x c=%u diff=%08x b=%u swap=(%08x,%08x) chain=%08x/%08x\n",
                               t, got[t*8+0], got[t*8+1], got[t*8+2], got[t*8+3],
                               got[t*8+4], got[t*8+5], got[t*8+6], got[t*8+7]);
                        for (int k = 0; k < 8; k++) {
                            int idx = t*8 + k;
                            if (got[idx] != k_t19_exp[idx]) {
                                if (bad < 8)
                                    printf("    MISMATCH T19[%d] (t%d+%d) exp=%08x got=%08x\n",
                                           idx, t, k, k_t19_exp[idx], got[idx]);
                                bad++;
                            }
                        }
                    }
                    printf("    T19 mismatches=%d/32\n", bad);
                    ok = (bad == 0);
                }
                ID3D11UnorderedAccessView *nullUAV = nullptr;
                ctx->CSSetUnorderedAccessViews(0, 1, &nullUAV, nullptr);
                ctx->CSSetShader(nullptr, nullptr, 0);
            }
            if (stg) stg->Release();
            if (uav) uav->Release();
            if (buf) buf->Release();
        }
        if (cs) cs->Release();
        printf("  T19 -> %s\n", ok ? "PASS" : "FAIL");
        if (ok) g_pass++; else g_fail++;
    }

    // ---- T20diag: D3D11 options2 + format support caps (H39) ----
    printf("-- T20diag options2/format caps --\n");
    {
        D3D11_FEATURE_DATA_D3D11_OPTIONS2 opt2 = {};
        HRESULT hf = dev->CheckFeatureSupport(D3D11_FEATURE_D3D11_OPTIONS2, &opt2, sizeof(opt2));
        printf("    CheckFeatureSupport(OPTIONS2) hr=%08lx TypedUAVLoadAdditionalFormats=%d PSSpecifiedStencilRef=%d\n",
               (unsigned long)hf, opt2.TypedUAVLoadAdditionalFormats ? 1 : 0,
               opt2.PSSpecifiedStencilRefSupported ? 1 : 0);
        struct { DXGI_FORMAT f; const char *n; } fm[] = {
            { DXGI_FORMAT_R32_UINT, "R32_UINT" },
            { DXGI_FORMAT_R8G8B8A8_UNORM, "RGBA8_UNORM" },
            { DXGI_FORMAT_R16G16B16A16_FLOAT, "RGBA16F" },
            { DXGI_FORMAT_R16G16_FLOAT, "RG16F" },
            { DXGI_FORMAT_R32G32_UINT, "R32G32_UINT" },
            { DXGI_FORMAT_R32G32B32A32_UINT, "R32G32B32A32_UINT" },
        };
        for (int i = 0; i < 6; i++) {
            UINT sup = 0;
            HRESULT h = dev->CheckFormatSupport(fm[i].f, &sup);
            printf("    CFS %s(%d) hr=%08lx caps=0x%08x uav_wr=%d shader_load=%d\n",
                   fm[i].n, (int)fm[i].f, (unsigned long)h, sup,
                   (sup & D3D11_FORMAT_SUPPORT_TYPED_UNORDERED_ACCESS_VIEW) ? 1 : 0,
                   (sup & D3D11_FORMAT_SUPPORT_SHADER_LOAD) ? 1 : 0);
        }
    }

    // ---- T20: typed texture UAV (2D, multiple formats & slots) ----
    printf("-- T20 tex_uav_2d --\n");
    {
        bool ok = false;
        static const char hlsl[] =
            "RWTexture2D<float4> u0 : register(u0);\n"
            "RWTexture2D<uint> u1 : register(u1);\n"
            "RWTexture2D<float4> u2 : register(u2);\n"
            "[numthreads(8,8,1)]\n"
            "void cs(uint3 tid : SV_GroupThreadID) {\n"
            "  uint2 c = tid.xy;\n"
            "  float4 f = u0[c];\n"
            "  u0[c] = f + float4((float)c.x * 0.03125, (float)c.y * 0.03125, 0.125, 0.0);\n"
            "  uint v = u1[c];\n"
            "  u1[c] = v + c.x * 3u + c.y * 17u;\n"
            "  float4 g = u2[c];\n"
            "  u2[c] = g + float4(0.5, 0.25, 0.125, 0.0625);\n"
            "}\n";
        ID3DBlob *csb = compile_hlsl(hlsl, "cs", "cs_5_0");
        if (csb) {
            ID3D11ComputeShader *cs = nullptr;
            HRESULT hc = dev->CreateComputeShader(csb->GetBufferPointer(), csb->GetBufferSize(), nullptr, &cs);
            printf("    CreateComputeShader(T20) hr=%08lx cs=%p\n", (unsigned long)hc, (void *)cs);
            if (SUCCEEDED(hc) && cs) {
                ID3D11Texture2D *tex[3] = {};
                ID3D11Texture2D *stg[3] = {};
                ID3D11UnorderedAccessView *uav[3] = {};
                DXGI_FORMAT fmts[3] = { DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_R32_UINT,
                                        DXGI_FORMAT_R16G16B16A16_FLOAT };
                const char *tags[3] = { "T20 u0", "T20 u1", "T20 u2" };
                bool made = true;
                for (int i = 0; i < 3; i++) {
                    D3D11_TEXTURE2D_DESC td = {};
                    td.Width = 8; td.Height = 8; td.MipLevels = 1; td.ArraySize = 1;
                    td.Format = fmts[i]; td.SampleDesc.Count = 1;
                    td.Usage = D3D11_USAGE_DEFAULT; td.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
                    HRESULT h = dev->CreateTexture2D(&td, nullptr, &tex[i]);
                    printf("    CreateTexture2D(%s 8x8 fmt=%d) hr=%08lx tex=%p\n",
                           tags[i], (int)fmts[i], (unsigned long)h, (void *)tex[i]);
                    if (FAILED(h) || !tex[i]) { made = false; continue; }
                    td.Usage = D3D11_USAGE_STAGING; td.BindFlags = 0; td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
                    h = dev->CreateTexture2D(&td, nullptr, &stg[i]);
                    printf("    CreateTexture2D(%s stg) hr=%08lx stg=%p\n", tags[i], (unsigned long)h, (void *)stg[i]);
                    if (FAILED(h) || !stg[i]) { made = false; continue; }
                    uav[i] = make_uav_tex(dev, tex[i], D3D11_UAV_DIMENSION_TEXTURE2D, fmts[i], 0, 0, 0, tags[i]);
                    if (!uav[i]) made = false;
                }
                if (made) {
                    const float c0[4] = { 0.25f, 0.5f, 0.75f, 1.0f };
                    const UINT c1[4] = { 100u, 0, 0, 0 };
                    const float c2[4] = { 1.0f, 2.0f, 3.0f, 4.0f };
                    ctx->ClearUnorderedAccessViewFloat(uav[0], c0);
                    ctx->ClearUnorderedAccessViewUint(uav[1], c1);
                    ctx->ClearUnorderedAccessViewFloat(uav[2], c2);
                    ctx->CSSetShader(cs, nullptr, 0);
                    ctx->CSSetUnorderedAccessViews(0, 3, uav, nullptr);
                    ctx->Dispatch(1, 1, 1);
                    ID3D11UnorderedAccessView *nullUAV[3] = {};
                    ctx->CSSetUnorderedAccessViews(0, 3, nullUAV, nullptr);
                    ctx->CSSetShader(nullptr, nullptr, 0);
                    int bad0 = 0, bad1 = 0, bad2 = 0;
                    bool mapok = true;
                    {
                        ctx->CopyResource(stg[0], tex[0]);
                        ctx->Flush();
                        D3D11_MAPPED_SUBRESOURCE m = {};
                        HRESULT hm = ctx->Map(stg[0], 0, D3D11_MAP_READ, 0, &m);
                        printf("    Map(T20 u0) hr=%08lx pitch=%u\n", (unsigned long)hm, m.RowPitch);
                        if (FAILED(hm)) mapok = false;
                        else {
                            for (int y = 0; y < 8; y++) {
                                const unsigned char *row = (const unsigned char *)m.pData + y * m.RowPitch;
                                for (int x = 0; x < 8; x++) {
                                    float fr = 64.0f / 255.0f + x * 0.03125f;
                                    float fg = 128.0f / 255.0f + y * 0.03125f;
                                    float fb = 191.0f / 255.0f + 0.125f;
                                    int er = (int)(fr * 255.0f + 0.5f);
                                    int eg = (int)(fg * 255.0f + 0.5f);
                                    int eb = (int)(fb * 255.0f + 0.5f);
                                    int ar = row[x * 4 + 0], ag = row[x * 4 + 1], ab = row[x * 4 + 2], aa = row[x * 4 + 3];
                                    if (abs(ar - er) > 2 || abs(ag - eg) > 2 || abs(ab - eb) > 2 || aa != 255) {
                                        if (bad0 < 8)
                                            printf("    MISMATCH T20 u0 (%d,%d) exp=%d,%d,%d,255 got=%d,%d,%d,%d\n",
                                                   x, y, er, eg, eb, ar, ag, ab, aa);
                                        bad0++;
                                    }
                                }
                            }
                            ctx->Unmap(stg[0], 0);
                        }
                    }
                    {
                        ctx->CopyResource(stg[1], tex[1]);
                        ctx->Flush();
                        D3D11_MAPPED_SUBRESOURCE m = {};
                        HRESULT hm = ctx->Map(stg[1], 0, D3D11_MAP_READ, 0, &m);
                        printf("    Map(T20 u1) hr=%08lx pitch=%u\n", (unsigned long)hm, m.RowPitch);
                        if (FAILED(hm)) mapok = false;
                        else {
                            for (int y = 0; y < 8; y++) {
                                const unsigned *row = (const unsigned *)((const unsigned char *)m.pData + y * m.RowPitch);
                                for (int x = 0; x < 8; x++) {
                                    unsigned exp = 100u + 3u * (unsigned)x + 17u * (unsigned)y;
                                    if (row[x] != exp) {
                                        if (bad1 < 8)
                                            printf("    MISMATCH T20 u1 (%d,%d) exp=%u got=%u\n", x, y, exp, row[x]);
                                        bad1++;
                                    }
                                }
                            }
                            ctx->Unmap(stg[1], 0);
                        }
                    }
                    {
                        ctx->CopyResource(stg[2], tex[2]);
                        ctx->Flush();
                        D3D11_MAPPED_SUBRESOURCE m = {};
                        HRESULT hm = ctx->Map(stg[2], 0, D3D11_MAP_READ, 0, &m);
                        printf("    Map(T20 u2) hr=%08lx pitch=%u\n", (unsigned long)hm, m.RowPitch);
                        if (FAILED(hm)) mapok = false;
                        else {
                            for (int y = 0; y < 8; y++) {
                                const unsigned char *row = (const unsigned char *)m.pData + y * m.RowPitch;
                                for (int x = 0; x < 8; x++) {
                                    const unsigned short *h = (const unsigned short *)(row + x * 8);
                                    if (h[0] != 0x3e00 || h[1] != 0x4080 || h[2] != 0x4240 || h[3] != 0x4410) {
                                        if (bad2 < 8)
                                            printf("    MISMATCH T20 u2 (%d,%d) exp=3e00,4080,4240,4410 got=%04x,%04x,%04x,%04x\n",
                                                   x, y, h[0], h[1], h[2], h[3]);
                                        bad2++;
                                    }
                                }
                            }
                            ctx->Unmap(stg[2], 0);
                        }
                    }
                    printf("    T20 mismatches u0=%d/64 u1=%d/64 u2=%d/64\n", bad0, bad1, bad2);
                    ok = mapok && bad0 == 0 && bad1 == 0 && bad2 == 0;
                }
                for (int i = 0; i < 3; i++) {
                    if (uav[i]) uav[i]->Release();
                    if (stg[i]) stg[i]->Release();
                    if (tex[i]) tex[i]->Release();
                }
            }
            if (cs) cs->Release();
            csb->Release();
        }
        printf("  T20 -> %s\n", ok ? "PASS" : "FAIL");
        if (ok) g_pass++; else g_fail++;
    }

    // ---- T20a: RGBA8 typed UAV 2D read-modify-write coords ----
    printf("-- T20a tex_uav_2d_rgba8_rmw --\n");
    {
        bool ok = false;
        static const char hlsl[] =
            "RWTexture2D<float4> u0 : register(u0);\n"
            "[numthreads(4,4,1)]\n"
            "void cs(uint3 tid : SV_GroupThreadID) {\n"
            "  uint2 c = tid.xy;\n"
            "  float4 f = u0[c];\n"
            "  u0[c] = f + float4((float)c.x * 0.125, (float)c.y * 0.125, 0.25, 0.0);\n"
            "}\n";
        ID3DBlob *csb = compile_hlsl(hlsl, "cs", "cs_5_0");
        dump_dxbc(csb, "T20a", 1);
        if (csb) {
            ID3D11ComputeShader *cs = nullptr;
            HRESULT hc = dev->CreateComputeShader(csb->GetBufferPointer(), csb->GetBufferSize(), nullptr, &cs);
            printf("    CreateComputeShader(T20a) hr=%08lx cs=%p\n", (unsigned long)hc, (void *)cs);
            if (SUCCEEDED(hc) && cs) {
                ID3D11Texture2D *tex = nullptr, *stg = nullptr;
                ID3D11UnorderedAccessView *uav = nullptr;
                if (make_tex2d_uav_pair(dev, 4, 4, DXGI_FORMAT_R8G8B8A8_UNORM, &tex, &stg, &uav, "T20a u0")) {
                    const float cv[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
                    ctx->ClearUnorderedAccessViewFloat(uav, cv);
                    ctx->CSSetShader(cs, nullptr, 0);
                    ctx->CSSetUnorderedAccessViews(0, 1, &uav, nullptr);
                    ctx->Dispatch(1, 1, 1);
                    ID3D11UnorderedAccessView *nullUAV = nullptr;
                    ctx->CSSetUnorderedAccessViews(0, 1, &nullUAV, nullptr);
                    ctx->CSSetShader(nullptr, nullptr, 0);
                    ctx->CopyResource(stg, tex);
                    ctx->Flush();
                    D3D11_MAPPED_SUBRESOURCE m = {};
                    HRESULT hm = ctx->Map(stg, 0, D3D11_MAP_READ, 0, &m);
                    printf("    Map(T20a) hr=%08lx pitch=%u\n", (unsigned long)hm, m.RowPitch);
                    if (SUCCEEDED(hm)) {
                        int bad = 0;
                        for (int y = 0; y < 4; y++) {
                            const unsigned char *row = (const unsigned char *)m.pData + y * m.RowPitch;
                            for (int x = 0; x < 4; x++) {
                                int er = (int)(x * 0.125f * 255.0f + 0.5f);
                                int eg = (int)(y * 0.125f * 255.0f + 0.5f);
                                int eb = (int)(0.25f * 255.0f + 0.5f);
                                int ar = row[x * 4 + 0], ag = row[x * 4 + 1], ab = row[x * 4 + 2], aa = row[x * 4 + 3];
                                if (abs(ar - er) > 2 || abs(ag - eg) > 2 || abs(ab - eb) > 2 || aa < 253) {
                                    if (bad < 8)
                                        printf("    MISMATCH T20a (%d,%d) exp=%d,%d,%d,255 got=%d,%d,%d,%d\n",
                                               x, y, er, eg, eb, ar, ag, ab, aa);
                                    bad++;
                                }
                            }
                        }
                        printf("    T20a mismatches=%d/16\n", bad);
                        ok = (bad == 0);
                        ctx->Unmap(stg, 0);
                    }
                }
                if (uav) uav->Release();
                if (stg) stg->Release();
                if (tex) tex->Release();
            }
            if (cs) cs->Release();
            csb->Release();
        }
        printf("  T20a -> %s\n", ok ? "PASS" : "FAIL");
        if (ok) g_pass++; else g_fail++;
    }

    // ---- T20b: RGBA16F typed UAV 2D read-modify-write ----
    printf("-- T20b tex_uav_2d_rgba16f_rmw --\n");
    {
        bool ok = false;
        static const char hlsl[] =
            "RWTexture2D<float4> u0 : register(u0);\n"
            "[numthreads(4,4,1)]\n"
            "void cs(uint3 tid : SV_GroupThreadID) {\n"
            "  uint2 c = tid.xy;\n"
            "  float4 f = u0[c];\n"
            "  u0[c] = f + float4(0.5, 0.5, 0.5, 0.0);\n"
            "}\n";
        ID3DBlob *csb = compile_hlsl(hlsl, "cs", "cs_5_0");
        dump_dxbc(csb, "T20b", 1);
        if (csb) {
            ID3D11ComputeShader *cs = nullptr;
            HRESULT hc = dev->CreateComputeShader(csb->GetBufferPointer(), csb->GetBufferSize(), nullptr, &cs);
            printf("    CreateComputeShader(T20b) hr=%08lx cs=%p\n", (unsigned long)hc, (void *)cs);
            if (SUCCEEDED(hc) && cs) {
                ID3D11Texture2D *tex = nullptr, *stg = nullptr;
                ID3D11UnorderedAccessView *uav = nullptr;
                if (make_tex2d_uav_pair(dev, 4, 4, DXGI_FORMAT_R16G16B16A16_FLOAT, &tex, &stg, &uav, "T20b u0")) {
                    const float cv[4] = { 1.0f, 2.0f, 3.0f, 4.0f };
                    ctx->ClearUnorderedAccessViewFloat(uav, cv);
                    ctx->CSSetShader(cs, nullptr, 0);
                    ctx->CSSetUnorderedAccessViews(0, 1, &uav, nullptr);
                    ctx->Dispatch(1, 1, 1);
                    ID3D11UnorderedAccessView *nullUAV = nullptr;
                    ctx->CSSetUnorderedAccessViews(0, 1, &nullUAV, nullptr);
                    ctx->CSSetShader(nullptr, nullptr, 0);
                    ctx->CopyResource(stg, tex);
                    ctx->Flush();
                    D3D11_MAPPED_SUBRESOURCE m = {};
                    HRESULT hm = ctx->Map(stg, 0, D3D11_MAP_READ, 0, &m);
                    printf("    Map(T20b) hr=%08lx pitch=%u\n", (unsigned long)hm, m.RowPitch);
                    if (SUCCEEDED(hm)) {
                        int bad = 0;
                        for (int y = 0; y < 4; y++) {
                            const unsigned char *row = (const unsigned char *)m.pData + y * m.RowPitch;
                            for (int x = 0; x < 4; x++) {
                                const unsigned short *h = (const unsigned short *)(row + x * 8);
                                if (h[0] != 0x3e00 || h[1] != 0x4100 || h[2] != 0x4300 || h[3] != 0x4400) {
                                    if (bad < 8)
                                        printf("    MISMATCH T20b (%d,%d) exp=3e00,4100,4300,4400 got=%04x,%04x,%04x,%04x\n",
                                               x, y, h[0], h[1], h[2], h[3]);
                                    bad++;
                                }
                            }
                        }
                        printf("    T20b mismatches=%d/16\n", bad);
                        ok = (bad == 0);
                        ctx->Unmap(stg, 0);
                    }
                }
                if (uav) uav->Release();
                if (stg) stg->Release();
                if (tex) tex->Release();
            }
            if (cs) cs->Release();
            csb->Release();
        }
        printf("  T20b -> %s\n", ok ? "PASS" : "FAIL");
        if (ok) g_pass++; else g_fail++;
    }

    // ---- T20c: RGBA8 typed UAV 2D store-only (no load) ----
    printf("-- T20c tex_uav_2d_rgba8_store --\n");
    {
        bool ok = false;
        static const char hlsl[] =
            "RWTexture2D<float4> u0 : register(u0);\n"
            "[numthreads(4,4,1)]\n"
            "void cs(uint3 tid : SV_GroupThreadID) {\n"
            "  uint2 c = tid.xy;\n"
            "  u0[c] = float4((float)c.x * 0.125, (float)c.y * 0.125, 0.25, 1.0);\n"
            "}\n";
        ID3DBlob *csb = compile_hlsl(hlsl, "cs", "cs_5_0");
        dump_dxbc(csb, "T20c", 1);
        if (csb) {
            ID3D11ComputeShader *cs = nullptr;
            HRESULT hc = dev->CreateComputeShader(csb->GetBufferPointer(), csb->GetBufferSize(), nullptr, &cs);
            printf("    CreateComputeShader(T20c) hr=%08lx cs=%p\n", (unsigned long)hc, (void *)cs);
            if (SUCCEEDED(hc) && cs) {
                ID3D11Texture2D *tex = nullptr, *stg = nullptr;
                ID3D11UnorderedAccessView *uav = nullptr;
                if (make_tex2d_uav_pair(dev, 4, 4, DXGI_FORMAT_R8G8B8A8_UNORM, &tex, &stg, &uav, "T20c u0")) {
                    const float cv[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
                    ctx->ClearUnorderedAccessViewFloat(uav, cv);
                    ctx->CSSetShader(cs, nullptr, 0);
                    ctx->CSSetUnorderedAccessViews(0, 1, &uav, nullptr);
                    ctx->Dispatch(1, 1, 1);
                    ID3D11UnorderedAccessView *nullUAV = nullptr;
                    ctx->CSSetUnorderedAccessViews(0, 1, &nullUAV, nullptr);
                    ctx->CSSetShader(nullptr, nullptr, 0);
                    ctx->CopyResource(stg, tex);
                    ctx->Flush();
                    D3D11_MAPPED_SUBRESOURCE m = {};
                    HRESULT hm = ctx->Map(stg, 0, D3D11_MAP_READ, 0, &m);
                    printf("    Map(T20c) hr=%08lx pitch=%u\n", (unsigned long)hm, m.RowPitch);
                    if (SUCCEEDED(hm)) {
                        int bad = 0;
                        for (int y = 0; y < 4; y++) {
                            const unsigned char *row = (const unsigned char *)m.pData + y * m.RowPitch;
                            for (int x = 0; x < 4; x++) {
                                int er = (int)(x * 0.125f * 255.0f + 0.5f);
                                int eg = (int)(y * 0.125f * 255.0f + 0.5f);
                                int eb = (int)(0.25f * 255.0f + 0.5f);
                                int ar = row[x * 4 + 0], ag = row[x * 4 + 1], ab = row[x * 4 + 2], aa = row[x * 4 + 3];
                                if (abs(ar - er) > 2 || abs(ag - eg) > 2 || abs(ab - eb) > 2 || aa < 253) {
                                    if (bad < 8)
                                        printf("    MISMATCH T20c (%d,%d) exp=%d,%d,%d,255 got=%d,%d,%d,%d\n",
                                               x, y, er, eg, eb, ar, ag, ab, aa);
                                    bad++;
                                }
                            }
                        }
                        printf("    T20c mismatches=%d/16\n", bad);
                        ok = (bad == 0);
                        ctx->Unmap(stg, 0);
                    }
                }
                if (uav) uav->Release();
                if (stg) stg->Release();
                if (tex) tex->Release();
            }
            if (cs) cs->Release();
            csb->Release();
        }
        printf("  T20c -> %s\n", ok ? "PASS" : "FAIL");
        if (ok) g_pass++; else g_fail++;
    }

    // ---- T21: typed texture UAV 3D / 2DArray (full & partial view) / 1DArray ----
    printf("-- T21 tex_uav_3d_array --\n");
    {
        bool oka = false, okb = false, okc = false, okd = false;
        // (a) 3D
        {
            static const char hlsl[] =
                "RWTexture3D<uint> u0 : register(u0);\n"
                "[numthreads(4,4,2)]\n"
                "void cs(uint3 tid : SV_GroupThreadID) {\n"
                "  uint3 p = tid;\n"
                "  uint v = u0[p];\n"
                "  u0[p] = v + p.x + p.y * 10u + p.z * 100u;\n"
                "}\n";
            ID3DBlob *csb = compile_hlsl(hlsl, "cs", "cs_5_0");
            if (csb) {
                ID3D11ComputeShader *cs = nullptr;
                HRESULT hc = dev->CreateComputeShader(csb->GetBufferPointer(), csb->GetBufferSize(), nullptr, &cs);
                printf("    CreateComputeShader(T21a) hr=%08lx cs=%p\n", (unsigned long)hc, (void *)cs);
                if (SUCCEEDED(hc) && cs) {
                    D3D11_TEXTURE3D_DESC td = {};
                    td.Width = 4; td.Height = 4; td.Depth = 2; td.MipLevels = 1;
                    td.Format = DXGI_FORMAT_R32_UINT;
                    td.Usage = D3D11_USAGE_DEFAULT; td.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
                    ID3D11Texture3D *tex = nullptr, *stg = nullptr;
                    HRESULT ht = dev->CreateTexture3D(&td, nullptr, &tex);
                    printf("    CreateTexture3D(4x4x2 R32_UINT uav) hr=%08lx tex=%p\n", (unsigned long)ht, (void *)tex);
                    td.Usage = D3D11_USAGE_STAGING; td.BindFlags = 0; td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
                    HRESULT hs = dev->CreateTexture3D(&td, nullptr, &stg);
                    printf("    CreateTexture3D(stg) hr=%08lx stg=%p\n", (unsigned long)hs, (void *)stg);
                    ID3D11UnorderedAccessView *uav = make_uav_tex(dev, tex, D3D11_UAV_DIMENSION_TEXTURE3D,
                                                                  DXGI_FORMAT_R32_UINT, 0, 0, 2, "T21a");
                    if (tex && stg && uav) {
                        const UINT cv[4] = { 0x1000u, 0, 0, 0 };
                        ctx->ClearUnorderedAccessViewUint(uav, cv);
                        ctx->CSSetShader(cs, nullptr, 0);
                        ctx->CSSetUnorderedAccessViews(0, 1, &uav, nullptr);
                        ctx->Dispatch(1, 1, 1);
                        ID3D11UnorderedAccessView *nullUAV = nullptr;
                        ctx->CSSetUnorderedAccessViews(0, 1, &nullUAV, nullptr);
                        ctx->CSSetShader(nullptr, nullptr, 0);
                        ctx->CopyResource(stg, tex);
                        ctx->Flush();
                        D3D11_MAPPED_SUBRESOURCE m = {};
                        HRESULT hm = ctx->Map(stg, 0, D3D11_MAP_READ, 0, &m);
                        printf("    Map(T21a 3D) hr=%08lx row=%u depth=%u\n",
                               (unsigned long)hm, m.RowPitch, m.DepthPitch);
                        if (SUCCEEDED(hm)) {
                            int bad = 0;
                            unsigned dpitch = m.DepthPitch ? m.DepthPitch : m.RowPitch * 4u;
                            for (unsigned z = 0; z < 2; z++) {
                                for (unsigned y = 0; y < 4; y++) {
                                    const unsigned *row = (const unsigned *)((const unsigned char *)m.pData +
                                                                              z * dpitch + y * m.RowPitch);
                                    for (unsigned x = 0; x < 4; x++) {
                                        unsigned exp = 0x1000u + x + 10u * y + 100u * z;
                                        if (row[x] != exp) {
                                            if (bad < 8)
                                                printf("    MISMATCH T21a (%u,%u,%u) exp=%u got=%u\n",
                                                       x, y, z, exp, row[x]);
                                            bad++;
                                        }
                                    }
                                }
                            }
                            printf("    T21a mismatches=%d/32\n", bad);
                            oka = (bad == 0);
                            ctx->Unmap(stg, 0);
                        }
                    }
                    if (uav) uav->Release();
                    if (stg) stg->Release();
                    if (tex) tex->Release();
                }
                if (cs) cs->Release();
                csb->Release();
            }
            printf("    T21a 3d -> %s\n", oka ? "PASS" : "FAIL");
        }
        // (b) 2DArray full view (2 layers)
        {
            static const char hlsl[] =
                "RWTexture2DArray<uint> u0 : register(u0);\n"
                "[numthreads(4,4,2)]\n"
                "void cs(uint3 tid : SV_GroupThreadID) {\n"
                "  uint3 p = tid;\n"
                "  uint v = u0[p];\n"
                "  u0[p] = v + p.x + p.y * 10u + p.z * 100u;\n"
                "}\n";
            ID3DBlob *csb = compile_hlsl(hlsl, "cs", "cs_5_0");
            if (csb) {
                ID3D11ComputeShader *cs = nullptr;
                HRESULT hc = dev->CreateComputeShader(csb->GetBufferPointer(), csb->GetBufferSize(), nullptr, &cs);
                printf("    CreateComputeShader(T21b) hr=%08lx cs=%p\n", (unsigned long)hc, (void *)cs);
                if (SUCCEEDED(hc) && cs) {
                    D3D11_TEXTURE2D_DESC td = {};
                    td.Width = 4; td.Height = 4; td.MipLevels = 1; td.ArraySize = 2;
                    td.Format = DXGI_FORMAT_R32_UINT; td.SampleDesc.Count = 1;
                    td.Usage = D3D11_USAGE_DEFAULT; td.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
                    ID3D11Texture2D *tex = nullptr, *stg = nullptr;
                    HRESULT ht = dev->CreateTexture2D(&td, nullptr, &tex);
                    printf("    CreateTexture2D(T21b 4x4x2 R32_UINT arr) hr=%08lx tex=%p\n", (unsigned long)ht, (void *)tex);
                    td.Usage = D3D11_USAGE_STAGING; td.BindFlags = 0; td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
                    HRESULT hs = dev->CreateTexture2D(&td, nullptr, &stg);
                    printf("    CreateTexture2D(T21b stg arr) hr=%08lx stg=%p\n", (unsigned long)hs, (void *)stg);
                    ID3D11UnorderedAccessView *uav = make_uav_tex(dev, tex, D3D11_UAV_DIMENSION_TEXTURE2DARRAY,
                                                                  DXGI_FORMAT_R32_UINT, 0, 0, 2, "T21b");
                    if (tex && stg && uav) {
                        const UINT cv[4] = { 0x2000u, 0, 0, 0 };
                        ctx->ClearUnorderedAccessViewUint(uav, cv);
                        ctx->CSSetShader(cs, nullptr, 0);
                        ctx->CSSetUnorderedAccessViews(0, 1, &uav, nullptr);
                        ctx->Dispatch(1, 1, 1);
                        ID3D11UnorderedAccessView *nullUAV = nullptr;
                        ctx->CSSetUnorderedAccessViews(0, 1, &nullUAV, nullptr);
                        ctx->CSSetShader(nullptr, nullptr, 0);
                        ctx->CopyResource(stg, tex);
                        ctx->Flush();
                        int bad = 0;
                        bool mapok = true;
                        for (UINT l = 0; l < 2; l++) {
                            D3D11_MAPPED_SUBRESOURCE m = {};
                            HRESULT hm = ctx->Map(stg, l, D3D11_MAP_READ, 0, &m);
                            printf("    Map(T21b slice %u) hr=%08lx pitch=%u\n", l, (unsigned long)hm, m.RowPitch);
                            if (FAILED(hm)) { mapok = false; break; }
                            for (unsigned y = 0; y < 4; y++) {
                                const unsigned *row = (const unsigned *)((const unsigned char *)m.pData + y * m.RowPitch);
                                for (unsigned x = 0; x < 4; x++) {
                                    unsigned exp = 0x2000u + x + 10u * y + 100u * l;
                                    if (row[x] != exp) {
                                        if (bad < 8)
                                            printf("    MISMATCH T21b l=%u (%u,%u) exp=%u got=%u\n",
                                                   l, x, y, exp, row[x]);
                                        bad++;
                                    }
                                }
                            }
                            ctx->Unmap(stg, l);
                        }
                        printf("    T21b mismatches=%d/32 mapok=%d\n", bad, mapok ? 1 : 0);
                        okb = mapok && bad == 0;
                    }
                    if (uav) uav->Release();
                    if (stg) stg->Release();
                    if (tex) tex->Release();
                }
                if (cs) cs->Release();
                csb->Release();
            }
            printf("    T21b 2darray -> %s\n", okb ? "PASS" : "FAIL");
        }
        // (c) 2DArray partial view (FirstArraySlice=1, ArraySize=1)
        {
            static const char hlsl[] =
                "RWTexture2DArray<uint> u0 : register(u0);\n"
                "[numthreads(4,4,1)]\n"
                "void cs(uint3 tid : SV_GroupThreadID) {\n"
                "  uint3 p = uint3(tid.x, tid.y, 0);\n"
                "  uint v = u0[p];\n"
                "  u0[p] = v + 0x10u + p.x;\n"
                "}\n";
            ID3DBlob *csb = compile_hlsl(hlsl, "cs", "cs_5_0");
            if (csb) {
                ID3D11ComputeShader *cs = nullptr;
                HRESULT hc = dev->CreateComputeShader(csb->GetBufferPointer(), csb->GetBufferSize(), nullptr, &cs);
                printf("    CreateComputeShader(T21c) hr=%08lx cs=%p\n", (unsigned long)hc, (void *)cs);
                if (SUCCEEDED(hc) && cs) {
                    D3D11_TEXTURE2D_DESC td = {};
                    td.Width = 4; td.Height = 4; td.MipLevels = 1; td.ArraySize = 2;
                    td.Format = DXGI_FORMAT_R32_UINT; td.SampleDesc.Count = 1;
                    td.Usage = D3D11_USAGE_DEFAULT; td.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
                    ID3D11Texture2D *tex = nullptr, *stg = nullptr;
                    HRESULT ht = dev->CreateTexture2D(&td, nullptr, &tex);
                    printf("    CreateTexture2D(T21c 4x4x2 R32_UINT arr) hr=%08lx tex=%p\n", (unsigned long)ht, (void *)tex);
                    td.Usage = D3D11_USAGE_STAGING; td.BindFlags = 0; td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
                    HRESULT hs = dev->CreateTexture2D(&td, nullptr, &stg);
                    printf("    CreateTexture2D(T21c stg arr) hr=%08lx stg=%p\n", (unsigned long)hs, (void *)stg);
                    ID3D11UnorderedAccessView *full_uav = make_uav_tex(dev, tex, D3D11_UAV_DIMENSION_TEXTURE2DARRAY,
                                                                       DXGI_FORMAT_R32_UINT, 0, 0, 2, "T21c full");
                    ID3D11UnorderedAccessView *part_uav = make_uav_tex(dev, tex, D3D11_UAV_DIMENSION_TEXTURE2DARRAY,
                                                                       DXGI_FORMAT_R32_UINT, 0, 1, 1, "T21c part");
                    if (tex && stg && full_uav && part_uav) {
                        const UINT cv[4] = { 0x3000u, 0, 0, 0 };
                        ctx->ClearUnorderedAccessViewUint(full_uav, cv);
                        ctx->CSSetShader(cs, nullptr, 0);
                        ctx->CSSetUnorderedAccessViews(0, 1, &part_uav, nullptr);
                        ctx->Dispatch(1, 1, 1);
                        ID3D11UnorderedAccessView *nullUAV = nullptr;
                        ctx->CSSetUnorderedAccessViews(0, 1, &nullUAV, nullptr);
                        ctx->CSSetShader(nullptr, nullptr, 0);
                        ctx->CopyResource(stg, tex);
                        ctx->Flush();
                        int bad = 0;
                        bool mapok = true;
                        for (UINT l = 0; l < 2; l++) {
                            D3D11_MAPPED_SUBRESOURCE m = {};
                            HRESULT hm = ctx->Map(stg, l, D3D11_MAP_READ, 0, &m);
                            printf("    Map(T21c slice %u) hr=%08lx pitch=%u\n", l, (unsigned long)hm, m.RowPitch);
                            if (FAILED(hm)) { mapok = false; break; }
                            for (unsigned y = 0; y < 4; y++) {
                                const unsigned *row = (const unsigned *)((const unsigned char *)m.pData + y * m.RowPitch);
                                for (unsigned x = 0; x < 4; x++) {
                                    unsigned exp = (l == 0) ? 0x3000u : (0x3000u + 0x10u + x);
                                    if (row[x] != exp) {
                                        if (bad < 8)
                                            printf("    MISMATCH T21c l=%u (%u,%u) exp=%u got=%u\n",
                                                   l, x, y, exp, row[x]);
                                        bad++;
                                    }
                                }
                            }
                            ctx->Unmap(stg, l);
                        }
                        printf("    T21c mismatches=%d/32 mapok=%d\n", bad, mapok ? 1 : 0);
                        okc = mapok && bad == 0;
                    }
                    if (part_uav) part_uav->Release();
                    if (full_uav) full_uav->Release();
                    if (stg) stg->Release();
                    if (tex) tex->Release();
                }
                if (cs) cs->Release();
                csb->Release();
            }
            printf("    T21c partial -> %s\n", okc ? "PASS" : "FAIL");
        }
        // (d) 1DArray (2 slices)
        {
            static const char hlsl[] =
                "RWTexture1DArray<uint> u0 : register(u0);\n"
                "[numthreads(8,2,1)]\n"
                "void cs(uint3 tid : SV_GroupThreadID) {\n"
                "  uint2 p = tid.xy;\n"
                "  uint v = u0[p];\n"
                "  u0[p] = v + p.x + 100u * p.y;\n"
                "}\n";
            ID3DBlob *csb = compile_hlsl(hlsl, "cs", "cs_5_0");
            if (csb) {
                ID3D11ComputeShader *cs = nullptr;
                HRESULT hc = dev->CreateComputeShader(csb->GetBufferPointer(), csb->GetBufferSize(), nullptr, &cs);
                printf("    CreateComputeShader(T21d) hr=%08lx cs=%p\n", (unsigned long)hc, (void *)cs);
                if (SUCCEEDED(hc) && cs) {
                    D3D11_TEXTURE1D_DESC td = {};
                    td.Width = 8; td.MipLevels = 1; td.ArraySize = 2;
                    td.Format = DXGI_FORMAT_R32_UINT;
                    td.Usage = D3D11_USAGE_DEFAULT; td.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
                    ID3D11Texture1D *tex = nullptr, *stg = nullptr;
                    HRESULT ht = dev->CreateTexture1D(&td, nullptr, &tex);
                    printf("    CreateTexture1D(T21d 8x2 R32_UINT arr) hr=%08lx tex=%p\n", (unsigned long)ht, (void *)tex);
                    td.Usage = D3D11_USAGE_STAGING; td.BindFlags = 0; td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
                    HRESULT hs = dev->CreateTexture1D(&td, nullptr, &stg);
                    printf("    CreateTexture1D(T21d stg arr) hr=%08lx stg=%p\n", (unsigned long)hs, (void *)stg);
                    ID3D11UnorderedAccessView *uav = make_uav_tex(dev, tex, D3D11_UAV_DIMENSION_TEXTURE1DARRAY,
                                                                  DXGI_FORMAT_R32_UINT, 0, 0, 2, "T21d");
                    if (tex && stg && uav) {
                        const UINT cv[4] = { 0x4000u, 0, 0, 0 };
                        ctx->ClearUnorderedAccessViewUint(uav, cv);
                        ctx->CSSetShader(cs, nullptr, 0);
                        ctx->CSSetUnorderedAccessViews(0, 1, &uav, nullptr);
                        ctx->Dispatch(1, 1, 1);
                        ID3D11UnorderedAccessView *nullUAV = nullptr;
                        ctx->CSSetUnorderedAccessViews(0, 1, &nullUAV, nullptr);
                        ctx->CSSetShader(nullptr, nullptr, 0);
                        ctx->CopyResource(stg, tex);
                        ctx->Flush();
                        int bad = 0;
                        bool mapok = true;
                        for (UINT l = 0; l < 2; l++) {
                            D3D11_MAPPED_SUBRESOURCE m = {};
                            HRESULT hm = ctx->Map(stg, l, D3D11_MAP_READ, 0, &m);
                            printf("    Map(T21d slice %u) hr=%08lx pitch=%u\n", l, (unsigned long)hm, m.RowPitch);
                            if (FAILED(hm)) { mapok = false; break; }
                            const unsigned *row = (const unsigned *)m.pData;
                            for (unsigned x = 0; x < 8; x++) {
                                unsigned exp = 0x4000u + x + 100u * l;
                                if (row[x] != exp) {
                                    if (bad < 8)
                                        printf("    MISMATCH T21d l=%u x=%u exp=%u got=%u\n", l, x, exp, row[x]);
                                    bad++;
                                }
                            }
                            ctx->Unmap(stg, l);
                        }
                        printf("    T21d mismatches=%d/16 mapok=%d\n", bad, mapok ? 1 : 0);
                        okd = mapok && bad == 0;
                    }
                    if (uav) uav->Release();
                    if (stg) stg->Release();
                    if (tex) tex->Release();
                }
                if (cs) cs->Release();
                csb->Release();
            }
            printf("    T21d 1darray -> %s\n", okd ? "PASS" : "FAIL");
        }
        bool ok = oka && okb && okc && okd;
        printf("  T21 -> %s\n", ok ? "PASS" : "FAIL");
        if (ok) g_pass++; else g_fail++;
    }

    // ---- T22: buffer SRV slots t16..t22 ----
    printf("-- T22 srv_buffer_t16_t22 --\n");
    {
        bool ok = false;
        static const char hlsl[] =
            "StructuredBuffer<uint> s16 : register(t16);\n"
            "StructuredBuffer<uint> s22 : register(t22);\n"
            "RWStructuredBuffer<uint> outb : register(u0);\n"
            "[numthreads(16,1,1)]\n"
            "void cs(uint3 tid : SV_GroupThreadID) {\n"
            "  uint t = tid.x;\n"
            "  outb[t] = s16[t] ^ (s22[t] + 1u);\n"
            "  outb[16u + t] = s22[32u + t] + s16[48u + t];\n"
            "}\n";
        unsigned in16[64], in22[64];
        for (int i = 0; i < 64; i++) {
            in16[i] = 0x6000u + (unsigned)i;
            in22[i] = 0x5000u + (unsigned)i;
        }
        ID3DBlob *csb = compile_hlsl(hlsl, "cs", "cs_5_0");
        if (csb) {
            ID3D11ComputeShader *cs = nullptr;
            HRESULT hc = dev->CreateComputeShader(csb->GetBufferPointer(), csb->GetBufferSize(), nullptr, &cs);
            printf("    CreateComputeShader(T22) hr=%08lx cs=%p\n", (unsigned long)hc, (void *)cs);
            if (SUCCEEDED(hc) && cs) {
                ID3D11Buffer *b16 = make_srv_buf(dev, 256, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 4, in16, "T22 s16");
                ID3D11Buffer *b22 = make_srv_buf(dev, 256, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 4, in22, "T22 s22");
                ID3D11ShaderResourceView *srv16 = make_srv(dev, b16, false, DXGI_FORMAT_UNKNOWN, 0, 64, "T22 s16");
                ID3D11ShaderResourceView *srv22 = make_srv(dev, b22, false, DXGI_FORMAT_UNKNOWN, 0, 64, "T22 s22");
                unsigned out_init[32];
                for (int i = 0; i < 32; i++) out_init[i] = 0xCCCCCCCCu;
                ID3D11Buffer *obuf = make_uav_buf(dev, 128, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 4, out_init, "T22 out");
                ID3D11UnorderedAccessView *uav = make_uav(dev, obuf, DXGI_FORMAT_UNKNOWN, 0, 32, 0, "T22 out");
                ID3D11Buffer *stg = make_stg_buf(dev, 128, "T22 out");
                if (srv16 && srv22 && obuf && uav && stg) {
                    ctx->CSSetShader(cs, nullptr, 0);
                    ctx->CSSetShaderResources(16, 1, &srv16);
                    ctx->CSSetShaderResources(22, 1, &srv22);
                    ctx->CSSetUnorderedAccessViews(0, 1, &uav, nullptr);
                    ctx->Dispatch(1, 1, 1);
                    ID3D11ShaderResourceView *nullSRV = nullptr;
                    ID3D11UnorderedAccessView *nullUAV = nullptr;
                    ctx->CSSetShaderResources(16, 1, &nullSRV);
                    ctx->CSSetShaderResources(22, 1, &nullSRV);
                    ctx->CSSetUnorderedAccessViews(0, 1, &nullUAV, nullptr);
                    ctx->CSSetShader(nullptr, nullptr, 0);
                    unsigned got[32] = {};
                    if (rb_words(ctx, obuf, stg, 128, got, "T22 out")) {
                        unsigned exp[32];
                        for (int t = 0; t < 16; t++) {
                            exp[t] = in16[t] ^ (in22[t] + 1u);
                            exp[16 + t] = in22[32 + t] + in16[48 + t];
                        }
                        int bad = 0, shown = 0;
                        for (int i = 0; i < 32; i++) {
                            if (got[i] != exp[i]) {
                                if (shown < 8)
                                    printf("    MISMATCH T22[%d] exp=%08x got=%08x\n", i, exp[i], got[i]);
                                bad++;
                                shown++;
                            }
                        }
                        printf("    T22 mismatches=%d/32\n", bad);
                        ok = (bad == 0);
                    }
                }
                if (stg) stg->Release();
                if (uav) uav->Release();
                if (obuf) obuf->Release();
                if (srv22) srv22->Release();
                if (srv16) srv16->Release();
                if (b22) b22->Release();
                if (b16) b16->Release();
            }
            if (cs) cs->Release();
            csb->Release();
        }
        printf("  T22 -> %s\n", ok ? "PASS" : "FAIL");
        if (ok) g_pass++; else g_fail++;
    }

    // ---- T23: hand-built SM5.0 DXBC exercising BUFINFO ----
    printf("-- T23 bufinfo (hand-built DXBC) --\n");
    {
        bool ok = false;
        ID3DBlob *dis = nullptr;
        HRESULT hd = D3DDisassemble(k_t23_dxbc, sizeof(k_t23_dxbc), 0, nullptr, &dis);
        printf("    D3DDisassemble(T23) hr=%08lx size=%zu\n", (unsigned long)hd, dis ? dis->GetBufferSize() : 0);
        if (dis) {
            const char *txt = (const char *)dis->GetBufferPointer();
            char line[256];
            int li = 0;
            for (size_t i = 0; i < dis->GetBufferSize(); i++) {
                char ch = txt[i];
                if (ch == '\r') continue;
                if (ch == '\n' || li >= (int)sizeof(line) - 1) {
                    line[li] = 0;
                    if (li > 0) printf("      | %s\n", line);
                    li = 0;
                    if (ch == '\n') continue;
                }
                line[li++] = ch;
            }
            if (li > 0) { line[li] = 0; printf("      | %s\n", line); }
            dis->Release();
        }
        ID3D11ComputeShader *cs = nullptr;
        HRESULT hc = dev->CreateComputeShader(k_t23_dxbc, sizeof(k_t23_dxbc), nullptr, &cs);
        printf("    CreateComputeShader(T23) hr=%08lx cs=%p\n", (unsigned long)hc, (void *)cs);
        if (SUCCEEDED(hc) && cs) {
            unsigned out_init[300];
            for (int i = 0; i < 300; i++) out_init[i] = 0xCCCCCCCCu;
            ID3D11Buffer *buf = make_uav_buf(dev, 1200, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 4, out_init, "T23 out");
            ID3D11UnorderedAccessView *uav = make_uav(dev, buf, DXGI_FORMAT_UNKNOWN, 0, 300, 0, "T23 out");
            ID3D11Buffer *stg = make_stg_buf(dev, 1200, "T23 out");
            if (buf && uav && stg) {
                ctx->CSSetShader(cs, nullptr, 0);
                ctx->CSSetUnorderedAccessViews(0, 1, &uav, nullptr);
                ctx->Dispatch(1, 1, 1);
                ID3D11UnorderedAccessView *nullUAV = nullptr;
                ctx->CSSetUnorderedAccessViews(0, 1, &nullUAV, nullptr);
                ctx->CSSetShader(nullptr, nullptr, 0);
                unsigned got[300] = {};
                if (rb_words(ctx, buf, stg, 1200, got, "T23 out")) {
                    int bad = 0, shown = 0;
                    for (int i = 0; i < 300; i++) {
                        unsigned exp = (i == 0) ? 300u : 0xCCCCCCCCu;
                        if (got[i] != exp) {
                            if (shown < 8) {
                                printf("    MISMATCH T23[%d] exp=%08x got=%08x\n", i, exp, got[i]);
                                shown++;
                            }
                            bad++;
                        }
                    }
                    printf("    T23 out[0]=%u out[1]=%u mismatches=%d/300\n", got[0], got[1], bad);
                    ok = (bad == 0);
                }
            }
            if (stg) stg->Release();
            if (uav) uav->Release();
            if (buf) buf->Release();
        }
        if (cs) cs->Release();
        printf("  T23 -> %s\n", ok ? "PASS" : "FAIL");
        if (ok) g_pass++; else g_fail++;
    }

    // ---- T23b: HLSL RWStructuredBuffer.GetDimensions (UAV bufinfo) ----
    printf("-- T23b bufinfo_hlsl_uav --\n");
    {
        bool ok = false;
        static const char hlsl[] =
            "RWStructuredBuffer<uint> buf : register(u0);\n"
            "RWStructuredBuffer<uint> outb : register(u1);\n"
            "[numthreads(1,1,1)]\n"
            "void cs() {\n"
            "  uint n, s;\n"
            "  buf.GetDimensions(n, s);\n"
            "  outb[0] = n;\n"
            "  outb[1] = s;\n"
            "  outb[2] = 0x12345678u;\n"
            "}\n";
        ID3DBlob *csb = compile_hlsl(hlsl, "cs", "cs_5_0");
        dump_dxbc(csb, "T23b", 1);
        if (csb) {
            ID3D11ComputeShader *cs = nullptr;
            HRESULT hc = dev->CreateComputeShader(csb->GetBufferPointer(), csb->GetBufferSize(), nullptr, &cs);
            printf("    CreateComputeShader(T23b) hr=%08lx cs=%p\n", (unsigned long)hc, (void *)cs);
            if (SUCCEEDED(hc) && cs) {
                unsigned in_init[300];
                for (int i = 0; i < 300; i++) in_init[i] = 0x11110000u + (unsigned)i;
                unsigned out_init[32];
                for (int i = 0; i < 32; i++) out_init[i] = 0xCCCCCCCCu;
                ID3D11Buffer *buf = make_uav_buf(dev, 1200, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 4, in_init, "T23b buf");
                ID3D11Buffer *obuf = make_uav_buf(dev, 128, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 4, out_init, "T23b out");
                ID3D11UnorderedAccessView *uav0 = make_uav(dev, buf, DXGI_FORMAT_UNKNOWN, 0, 300, 0, "T23b buf");
                ID3D11UnorderedAccessView *uav1 = make_uav(dev, obuf, DXGI_FORMAT_UNKNOWN, 0, 32, 0, "T23b out");
                ID3D11Buffer *stg = make_stg_buf(dev, 128, "T23b out");
                if (buf && obuf && uav0 && uav1 && stg) {
                    ID3D11UnorderedAccessView *uavs[2] = { uav0, uav1 };
                    ctx->CSSetShader(cs, nullptr, 0);
                    ctx->CSSetUnorderedAccessViews(0, 2, uavs, nullptr);
                    ctx->Dispatch(1, 1, 1);
                    ID3D11UnorderedAccessView *nullUAVs[2] = { nullptr, nullptr };
                    ctx->CSSetUnorderedAccessViews(0, 2, nullUAVs, nullptr);
                    ctx->CSSetShader(nullptr, nullptr, 0);
                    unsigned got[32] = {};
                    if (rb_words(ctx, obuf, stg, 128, got, "T23b out")) {
                        unsigned exp[32];
                        for (int i = 0; i < 32; i++) exp[i] = 0xCCCCCCCCu;
                        exp[0] = 300u;
                        exp[1] = 4u;
                        exp[2] = 0x12345678u;
                        int bad = 0, shown = 0;
                        bad += check_words("T23b", got, exp, 32, &shown);
                        printf("    T23b out[0]=%u out[1]=%u out[2]=%08x mismatches=%d/32\n",
                               got[0], got[1], got[2], bad);
                        ok = (bad == 0);
                    }
                }
                if (stg) stg->Release();
                if (uav1) uav1->Release();
                if (uav0) uav0->Release();
                if (obuf) obuf->Release();
                if (buf) buf->Release();
            }
            if (cs) cs->Release();
            csb->Release();
        }
        printf("  T23b -> %s\n", ok ? "PASS" : "FAIL");
        if (ok) g_pass++; else g_fail++;
    }

    // ---- T23d: HLSL StructuredBuffer.GetDimensions (SRV bufinfo) ----
    printf("-- T23d bufinfo_hlsl_srv --\n");
    {
        bool ok = false;
        static const char hlsl[] =
            "StructuredBuffer<uint> src : register(t0);\n"
            "RWStructuredBuffer<uint> outb : register(u0);\n"
            "[numthreads(1,1,1)]\n"
            "void cs() {\n"
            "  uint n, s;\n"
            "  src.GetDimensions(n, s);\n"
            "  outb[0] = n;\n"
            "  outb[1] = s;\n"
            "  outb[2] = 0xABCDu;\n"
            "}\n";
        ID3DBlob *csb = compile_hlsl(hlsl, "cs", "cs_5_0");
        dump_dxbc(csb, "T23d", 1);
        if (csb) {
            ID3D11ComputeShader *cs = nullptr;
            HRESULT hc = dev->CreateComputeShader(csb->GetBufferPointer(), csb->GetBufferSize(), nullptr, &cs);
            printf("    CreateComputeShader(T23d) hr=%08lx cs=%p\n", (unsigned long)hc, (void *)cs);
            if (SUCCEEDED(hc) && cs) {
                unsigned in_init[64];
                for (int i = 0; i < 64; i++) in_init[i] = 0x22220000u + (unsigned)i;
                unsigned out_init[32];
                for (int i = 0; i < 32; i++) out_init[i] = 0xCCCCCCCCu;
                ID3D11Buffer *sbuf = make_srv_buf(dev, 256, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 4, in_init, "T23d src");
                ID3D11ShaderResourceView *srv = make_srv(dev, sbuf, false, DXGI_FORMAT_UNKNOWN, 0, 64, "T23d src");
                ID3D11Buffer *obuf = make_uav_buf(dev, 128, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 4, out_init, "T23d out");
                ID3D11UnorderedAccessView *uav = make_uav(dev, obuf, DXGI_FORMAT_UNKNOWN, 0, 32, 0, "T23d out");
                ID3D11Buffer *stg = make_stg_buf(dev, 128, "T23d out");
                if (sbuf && srv && obuf && uav && stg) {
                    ctx->CSSetShader(cs, nullptr, 0);
                    ctx->CSSetShaderResources(0, 1, &srv);
                    ctx->CSSetUnorderedAccessViews(0, 1, &uav, nullptr);
                    ctx->Dispatch(1, 1, 1);
                    ID3D11ShaderResourceView *nullSRV = nullptr;
                    ID3D11UnorderedAccessView *nullUAV = nullptr;
                    ctx->CSSetShaderResources(0, 1, &nullSRV);
                    ctx->CSSetUnorderedAccessViews(0, 1, &nullUAV, nullptr);
                    ctx->CSSetShader(nullptr, nullptr, 0);
                    unsigned got[32] = {};
                    if (rb_words(ctx, obuf, stg, 128, got, "T23d out")) {
                        unsigned exp[32];
                        for (int i = 0; i < 32; i++) exp[i] = 0xCCCCCCCCu;
                        exp[0] = 64u;
                        exp[1] = 4u;
                        exp[2] = 0xABCDu;
                        int bad = 0, shown = 0;
                        bad += check_words("T23d", got, exp, 32, &shown);
                        printf("    T23d out[0]=%u out[1]=%u out[2]=%08x mismatches=%d/32\n",
                               got[0], got[1], got[2], bad);
                        ok = (bad == 0);
                    }
                }
                if (stg) stg->Release();
                if (uav) uav->Release();
                if (obuf) obuf->Release();
                if (srv) srv->Release();
                if (sbuf) sbuf->Release();
            }
            if (cs) cs->Release();
            csb->Release();
        }
        printf("  T23d -> %s\n", ok ? "PASS" : "FAIL");
        if (ok) g_pass++; else g_fail++;
    }

    // ---- T24a: DXBC SWITCH lowering (cases, fallthrough, default middle, values) ----
    printf("-- T24a switch_basic --\n");
    {
        bool ok = false;
        static const char hlsl[] =
            "StructuredBuffer<uint> inb : register(t0);\n"
            "RWStructuredBuffer<uint> outb : register(u0);\n"
            "[numthreads(16,1,1)]\n"
            "void cs(uint3 tid : SV_GroupThreadID) {\n"
            "  uint t = tid.x;\n"
            "  uint v = inb[t];\n"
            "  uint r1 = 0;\n"
            "  switch (v) {\n"
            "    case 1u: r1 = 11; break;\n"
            "    case 5u: r1 = 15; break;\n"
            "    case 7u: r1 = 17; break;\n"
            "    case 100u: r1 = 100; break;\n"
            "    case 0x80000000u: r1 = 0x8000; break;\n"
            "    default: r1 = 999; break;\n"
            "    case 0xffffffffu: r1 = 0xffff; break;\n"
            "  }\n"
            "  outb[t] = r1;\n"
            "  uint w = inb[16u + t];\n"
            "  uint r2;\n"
            "  switch (w) {\n"
            "    default: r2 = 888; break;\n"
            "    case 3u: r2 = 33; break;\n"
            "    case 9u: r2 = 99; break;\n"
            "  }\n"
            "  outb[16u + t] = r2;\n"
            "  uint x = inb[32u + t];\n"
            "  uint r3 = 0;\n"
            "  switch (x) {\n"
            "    case 2u: r3 = 22; r3 += 7; break;\n"
            "    case 4u: r3 += 40; break;\n"
            "    case 6u: r3 = 66; break;\n"
            "  }\n"
            "  outb[32u + t] = r3;\n"
            "}\n";
        static const unsigned tv[16] = { 0u, 1u, 5u, 7u, 100u, 0x80000000u, 0xffffffffu, 2u,
                                         3u, 4u, 6u, 8u, 9u, 10u, 0x7fffffffu, 12345u };
        static const unsigned tw[16] = { 0u, 3u, 9u, 1u, 2u, 4u, 8u, 0xffffffffu,
                                         3u, 9u, 3u, 0u, 7u, 10u, 11u, 12u };
        static const unsigned tx[16] = { 2u, 4u, 6u, 0u, 1u, 3u, 5u, 7u,
                                         2u, 4u, 6u, 2u, 4u, 6u, 8u, 9u };
        ID3DBlob *csb = compile_hlsl(hlsl, "cs", "cs_5_0");
        dump_dxbc(csb, "T24a", 1);
        if (csb) {
            ID3D11ComputeShader *cs = nullptr;
            HRESULT hc = dev->CreateComputeShader(csb->GetBufferPointer(), csb->GetBufferSize(), nullptr, &cs);
            printf("    CreateComputeShader(T24a) hr=%08lx cs=%p\n", (unsigned long)hc, (void *)cs);
            if (SUCCEEDED(hc) && cs) {
                unsigned in[48], out_init[48];
                for (int i = 0; i < 16; i++) {
                    in[i] = tv[i];
                    in[16 + i] = tw[i];
                    in[32 + i] = tx[i];
                }
                for (int i = 0; i < 48; i++) out_init[i] = 0xCCCCCCCCu;
                ID3D11Buffer *inb = make_srv_buf(dev, 192, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 4, in, "T24a in");
                ID3D11ShaderResourceView *srv = make_srv(dev, inb, false, DXGI_FORMAT_UNKNOWN, 0, 48, "T24a in");
                ID3D11Buffer *obuf = make_uav_buf(dev, 192, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 4, out_init, "T24a out");
                ID3D11UnorderedAccessView *uav = make_uav(dev, obuf, DXGI_FORMAT_UNKNOWN, 0, 48, 0, "T24a out");
                ID3D11Buffer *stg = make_stg_buf(dev, 192, "T24a out");
                if (inb && srv && obuf && uav && stg) {
                    ctx->CSSetShader(cs, nullptr, 0);
                    ctx->CSSetShaderResources(0, 1, &srv);
                    ctx->CSSetUnorderedAccessViews(0, 1, &uav, nullptr);
                    ctx->Dispatch(1, 1, 1);
                    ID3D11ShaderResourceView *nullSRV = nullptr;
                    ID3D11UnorderedAccessView *nullUAV = nullptr;
                    ctx->CSSetShaderResources(0, 1, &nullSRV);
                    ctx->CSSetUnorderedAccessViews(0, 1, &nullUAV, nullptr);
                    ctx->CSSetShader(nullptr, nullptr, 0);
                    unsigned got[48] = {};
                    if (rb_words(ctx, obuf, stg, 192, got, "T24a out")) {
                        unsigned exp[48];
                        for (int i = 0; i < 16; i++) {
                            unsigned v = tv[i], w = tw[i], x = tx[i];
                            unsigned r1 = 0;
                            if (v == 1u) r1 = 11;
                            else if (v == 5u) r1 = 15;
                            else if (v == 7u) { r1 = 17; }
                            else if (v == 100u) { r1 = 100; }
                            else if (v == 0x80000000u) r1 = 0x8000;
                            else if (v == 0xffffffffu) r1 = 0xffff;
                            else { r1 = 999; }
                            exp[i] = r1;
                            unsigned r2;
                            if (w == 3u) r2 = 33;
                            else if (w == 9u) r2 = 99;
                            else r2 = 888;
                            exp[16 + i] = r2;
                            unsigned r3 = 0;
                            if (x == 2u) { r3 = 22; r3 += 7; }
                            else if (x == 4u) { r3 += 40; }
                            else if (x == 6u) { r3 = 66; }
                            exp[32 + i] = r3;
                        }
                        int bad = 0, shown = 0;
                        bad += check_words("T24a", got, exp, 48, &shown);
                        printf("    T24a mismatches=%d/48\n", bad);
                        ok = (bad == 0);
                    }
                }
                if (stg) stg->Release();
                if (uav) uav->Release();
                if (obuf) obuf->Release();
                if (srv) srv->Release();
                if (inb) inb->Release();
            }
            if (cs) cs->Release();
            csb->Release();
        }
        printf("  T24a -> %s\n", ok ? "PASS" : "FAIL");
        if (ok) g_pass++; else g_fail++;
    }

    // ---- T24b: DXBC SWITCH nested with loop/continue/break/fallthrough ----
    printf("-- T24b switch_loop_nested --\n");
    {
        bool ok = false;
        static const char hlsl[] =
            "StructuredBuffer<uint> inb : register(t0);\n"
            "RWStructuredBuffer<uint> outb : register(u0);\n"
            "[numthreads(8,1,1)]\n"
            "void cs(uint3 tid : SV_GroupThreadID) {\n"
            "  uint t = tid.x;\n"
            "  uint v = inb[t * 4u + 0u];\n"
            "  uint w = inb[t * 4u + 1u];\n"
            "  uint acc = 0;\n"
            "  for (uint k = 0; k < 4u; k++) {\n"
            "    bool skip = false;\n"
            "    switch ((v + k) & 3u) {\n"
            "      case 0u: acc += 1u; break;\n"
            "      case 1u: acc += 10u; if (w == 1u) k = 3u; break;\n"
            "      case 2u: skip = true; break;\n"
            "      default: acc += 100u; break;\n"
            "    }\n"
            "    if (skip) continue;\n"
            "    acc += 1000u;\n"
            "  }\n"
            "  outb[t * 4u + 0u] = acc;\n"
            "  uint acc2 = 0;\n"
            "  for (uint k2 = 0; k2 < 3u; k2++) {\n"
            "    bool skip2 = false;\n"
            "    switch (v & 1u) {\n"
            "      case 0u:\n"
            "        switch (w + k2) {\n"
            "          case 2u: acc2 += 5u; skip2 = true; break;\n"
            "          case 3u: acc2 += 7u; break;\n"
            "          default: acc2 += 9u; break;\n"
            "        }\n"
            "        if (!skip2) acc2 += 100u;\n"
            "        break;\n"
            "      default:\n"
            "        acc2 += 50u;\n"
            "        break;\n"
            "    }\n"
            "    if (skip2) continue;\n"
            "    acc2 += 1000u;\n"
            "  }\n"
            "  outb[t * 4u + 1u] = acc2;\n"
            "  uint acc3 = 0;\n"
            "  switch (v & 3u) {\n"
            "    case 0u:\n"
            "      for (uint j = 0; j < 5u; j++) {\n"
            "        acc3 += 2u;\n"
            "        if (j == 1u) continue;\n"
            "        if (j == 3u) break;\n"
            "        acc3 += 1u;\n"
            "      }\n"
            "      acc3 += 50u;\n"
            "      break;\n"
            "    case 1u: acc3 = 111u; break;\n"
            "    default: acc3 = 222u; break;\n"
            "  }\n"
            "  outb[t * 4u + 2u] = acc3;\n"
            "  uint acc4 = 0;\n"
            "  switch (w & 7u) {\n"
            "    case 1u: acc4 = 1u; break;\n"
            "    case 2u: acc4 = 2u; break;\n"
            "    case 3u: acc4 = 3u; break;\n"
            "    case 4u: acc4 = 4u; break;\n"
            "    case 5u: acc4 = 5u; break;\n"
            "    case 6u: acc4 = 6u; break;\n"
            "    default: acc4 = 77u; break;\n"
            "  }\n"
            "  outb[t * 4u + 3u] = acc4;\n"
            "}\n";
        static const unsigned pairs[16] = {
            0u, 0u,  0u, 1u,  0u, 2u,  0u, 3u,
            1u, 4u,  1u, 5u,  2u, 6u,  3u, 7u
        };
        ID3DBlob *csb = compile_hlsl(hlsl, "cs", "cs_5_0");
        dump_dxbc(csb, "T24b", 1);
        if (csb) {
            ID3D11ComputeShader *cs = nullptr;
            HRESULT hc = dev->CreateComputeShader(csb->GetBufferPointer(), csb->GetBufferSize(), nullptr, &cs);
            printf("    CreateComputeShader(T24b) hr=%08lx cs=%p\n", (unsigned long)hc, (void *)cs);
            if (SUCCEEDED(hc) && cs) {
                unsigned in[32], out_init[32];
                for (int i = 0; i < 16; i++) {
                    in[i * 2 + 0] = pairs[i * 2 + 0];
                    in[i * 2 + 1] = pairs[i * 2 + 1];
                }
                for (int i = 0; i < 32; i++) out_init[i] = 0xCCCCCCCCu;
                ID3D11Buffer *inb = make_srv_buf(dev, 128, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 4, in, "T24b in");
                ID3D11ShaderResourceView *srv = make_srv(dev, inb, false, DXGI_FORMAT_UNKNOWN, 0, 32, "T24b in");
                ID3D11Buffer *obuf = make_uav_buf(dev, 128, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 4, out_init, "T24b out");
                ID3D11UnorderedAccessView *uav = make_uav(dev, obuf, DXGI_FORMAT_UNKNOWN, 0, 32, 0, "T24b out");
                ID3D11Buffer *stg = make_stg_buf(dev, 128, "T24b out");
                if (inb && srv && obuf && uav && stg) {
                    ctx->CSSetShader(cs, nullptr, 0);
                    ctx->CSSetShaderResources(0, 1, &srv);
                    ctx->CSSetUnorderedAccessViews(0, 1, &uav, nullptr);
                    ctx->Dispatch(1, 1, 1);
                    ID3D11ShaderResourceView *nullSRV = nullptr;
                    ID3D11UnorderedAccessView *nullUAV = nullptr;
                    ctx->CSSetShaderResources(0, 1, &nullSRV);
                    ctx->CSSetUnorderedAccessViews(0, 1, &nullUAV, nullptr);
                    ctx->CSSetShader(nullptr, nullptr, 0);
                    unsigned got[32] = {};
                    if (rb_words(ctx, obuf, stg, 128, got, "T24b out")) {
                        unsigned exp[32];
                        for (int t = 0; t < 8; t++) {
                            unsigned v = in[t * 2 + 0], w = in[t * 2 + 1];
                            unsigned acc = 0;
                            for (unsigned k = 0; k < 4; k++) {
                                unsigned sel = (v + k) & 3u;
                                if (sel == 0u) { acc += 1; }
                                else if (sel == 1u) { acc += 10; if (w == 1u) k = 3; }
                                else if (sel == 2u) { continue; }
                                else { acc += 100; }
                                acc += 1000;
                            }
                            exp[t * 4 + 0] = acc;
                            unsigned acc2 = 0;
                            for (unsigned k2 = 0; k2 < 3; k2++) {
                                if ((v & 1u) == 0u) {
                                    unsigned sel2 = w + k2;
                                    if (sel2 == 2u) { acc2 += 5; continue; }
                                    else if (sel2 == 3u) { acc2 += 7; }
                                    else { acc2 += 9; }
                                    acc2 += 100;
                                } else {
                                    acc2 += 50;
                                }
                                acc2 += 1000;
                            }
                            exp[t * 4 + 1] = acc2;
                            unsigned acc3 = 0;
                            switch (v & 3u) {
                            case 0u:
                                for (unsigned j = 0; j < 5; j++) {
                                    acc3 += 2;
                                    if (j == 1u) continue;
                                    if (j == 3u) break;
                                    acc3 += 1;
                                }
                                acc3 += 50;
                                break;
                            case 1u: acc3 = 111; break;
                            default: acc3 = 222; break;
                            }
                            exp[t * 4 + 2] = acc3;
                            unsigned acc4 = 0;
                            switch (w & 7u) {
                            case 1u: acc4 = 1; break;
                            case 2u: acc4 = 2; break;
                            case 3u: acc4 = 3; break;
                            case 4u: acc4 = 4; break;
                            case 5u: acc4 = 5; break;
                            case 6u: acc4 = 6; break;
                            default: acc4 = 77; break;
                            }
                            exp[t * 4 + 3] = acc4;
                        }
                        int bad = 0, shown = 0;
                        bad += check_words("T24b", got, exp, 32, &shown);
                        printf("    T24b mismatches=%d/32\n", bad);
                        if (bad) {
                            for (int t = 0; t < 8; t++) {
                                printf("    T24b t=%d v=%u w=%u got=%u,%u,%u,%u exp=%u,%u,%u,%u\n",
                                       t, in[t * 2], in[t * 2 + 1],
                                       got[t*4+0], got[t*4+1], got[t*4+2], got[t*4+3],
                                       exp[t*4+0], exp[t*4+1], exp[t*4+2], exp[t*4+3]);
                            }
                        }
                        ok = (bad == 0);
                    }
                }
                if (stg) stg->Release();
                if (uav) uav->Release();
                if (obuf) obuf->Release();
                if (srv) srv->Release();
                if (inb) inb->Release();
            }
            if (cs) cs->Release();
            csb->Release();
        }
        printf("  T24b -> %s\n", ok ? "PASS" : "FAIL");
        if (ok) g_pass++; else g_fail++;
    }

    // ---- T25: query timestamp software fallback (TIMESTAMP_DISJOINT + TIMESTAMP) ----
    printf("-- T25 query_timestamp_fallback --\n");
    {
        bool ok = false;
        ID3D11Query *qdis = nullptr, *qts = nullptr;
        D3D11_QUERY_DESC qd = {};
        qd.Query = D3D11_QUERY_TIMESTAMP_DISJOINT;
        HRESULT hr1 = dev->CreateQuery(&qd, &qdis);
        qd.Query = D3D11_QUERY_TIMESTAMP;
        HRESULT hr2 = dev->CreateQuery(&qd, &qts);
        printf("    CreateQuery disjoint hr=%08lx q=%p; timestamp hr=%08lx q=%p\n",
               (unsigned long)hr1, (void *)qdis, (unsigned long)hr2, (void *)qts);
        if (SUCCEEDED(hr1) && SUCCEEDED(hr2) && qdis && qts) {
            ctx->Begin(qdis);
            ctx->End(qdis);
            ctx->End(qts);
            ctx->Flush();
            HRESULT hp0 = ctx->GetData(qdis, nullptr, 0, 0);
            D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dj = {};
            HRESULT hdj = E_FAIL;
            for (int i = 0; i < 400; i++) {
                hdj = ctx->GetData(qdis, &dj, sizeof(dj), 0);
                if (hdj == S_OK) break;
                Sleep(1);
            }
            UINT64 ts = 0;
            HRESULT hts = E_FAIL;
            for (int i = 0; i < 400; i++) {
                hts = ctx->GetData(qts, &ts, sizeof(ts), 0);
                if (hts == S_OK) break;
                Sleep(1);
            }
            printf("    poll0 hr=%08lx disjoint hr=%08lx freq=%llu disjoint=%d ts hr=%08lx ts=%llu\n",
                   (unsigned long)hp0, (unsigned long)hdj,
                   (unsigned long long)dj.Frequency, (int)dj.Disjoint,
                   (unsigned long)hts, (unsigned long long)ts);
            ok = SUCCEEDED(hdj) && SUCCEEDED(hts) && dj.Frequency != 0 && !dj.Disjoint && ts != 0;
        }
        if (qts) qts->Release();
        if (qdis) qdis->Release();
        printf("  T25 -> %s\n", ok ? "PASS" : "FAIL");
        if (ok) g_pass++; else g_fail++;
    }

    // ---- T26: typed texture UAV atomics (RWTexture2D<uint>) ----
    printf("-- T26 tex_uav_atomics --\n");
    {
        static const char hlsl[] =
            "RWTexture2D<uint> u0 : register(u0);\n"
            "RWStructuredBuffer<uint> u1 : register(u1);\n"
            "[numthreads(1,1,1)]\n"
            "void cs(uint3 id : SV_DispatchThreadID) {\n"
            "  if (id.x == 0) {\n"
            "    uint old;\n"
            "    InterlockedAdd(u0[uint2(0,0)], 5u, old); u1[0] = old;\n"
            "    InterlockedAdd(u0[uint2(1,0)], 7u, old); u1[1] = old;\n"
            "    InterlockedCompareExchange(u0[uint2(0,0)], 5u, 100u, old); u1[2] = old;\n"
            "    InterlockedCompareExchange(u0[uint2(0,0)], 5u, 200u, old); u1[3] = old;\n"
            "    InterlockedExchange(u0[uint2(1,0)], 42u, old); u1[4] = old;\n"
            "    InterlockedMax(u0[uint2(0,0)], 150u, old); u1[5] = old;\n"
            "    InterlockedMin(u0[uint2(0,0)], 50u, old); u1[6] = old;\n"
            "    InterlockedOr(u0[uint2(0,0)], 0x100u, old); u1[7] = old;\n"
            "    InterlockedAnd(u0[uint2(0,0)], 0xFFu, old); u1[8] = old;\n"
            "    InterlockedXor(u0[uint2(0,0)], 3u, old); u1[9] = old;\n"
            "    u1[10] = u0[uint2(0,0)];\n"
            "    u1[11] = u0[uint2(1,0)];\n"
            "  }\n"
            "}\n";
        bool ok = false;
        ID3DBlob *csb = compile_hlsl(hlsl, "cs", "cs_5_0");
        ID3D11ComputeShader *cs = nullptr;
        HRESULT hcs = csb ? dev->CreateComputeShader(csb->GetBufferPointer(), csb->GetBufferSize(), nullptr, &cs) : E_FAIL;
        printf("    CreateComputeShader(T26) hr=%08lx cs=%p\n", (unsigned long)hcs, (void *)cs);
        if (csb) csb->Release();
        if (cs) {
            ID3D11Texture2D *tex = nullptr, *stg = nullptr;
            ID3D11Buffer *obuf = nullptr, *stg2 = nullptr;
            ID3D11UnorderedAccessView *tuav = nullptr, *buav = nullptr;
            unsigned tinit[2] = { 0, 0 };
            D3D11_TEXTURE2D_DESC td = {};
            td.Width = 2; td.Height = 1; td.MipLevels = 1; td.ArraySize = 1;
            td.Format = DXGI_FORMAT_R32_UINT; td.SampleDesc.Count = 1;
            td.Usage = D3D11_USAGE_DEFAULT; td.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
            D3D11_SUBRESOURCE_DATA sd = {};
            sd.pSysMem = tinit; sd.SysMemPitch = 8;
            HRESULT ht = dev->CreateTexture2D(&td, &sd, &tex);
            printf("    CreateTexture2D(T26 2x1 R32_UINT) hr=%08lx tex=%p\n", (unsigned long)ht, (void *)tex);
            td.Usage = D3D11_USAGE_STAGING; td.BindFlags = 0; td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            HRESULT hs = dev->CreateTexture2D(&td, nullptr, &stg);
            printf("    CreateTexture2D(T26 stg) hr=%08lx stg=%p\n", (unsigned long)hs, (void *)stg);
            tuav = make_uav_tex(dev, tex, D3D11_UAV_DIMENSION_TEXTURE2D, DXGI_FORMAT_R32_UINT, 0, 0, 0, "T26 tex");
            unsigned oinit[16] = {};
            obuf = make_uav_buf(dev, 64, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 4, oinit, "T26 out");
            buav = make_uav(dev, obuf, DXGI_FORMAT_UNKNOWN, 0, 16, 0, "T26 out");
            stg2 = make_stg_buf(dev, 64, "T26 out");
            if (tex && stg && tuav && obuf && buav && stg2) {
                ctx->CSSetShader(cs, nullptr, 0);
                ID3D11UnorderedAccessView *uavs[2] = { tuav, buav };
                ctx->CSSetUnorderedAccessViews(0, 2, uavs, nullptr);
                ctx->Dispatch(1, 1, 1);
                ID3D11UnorderedAccessView *nullUAVs[2] = { nullptr, nullptr };
                ctx->CSSetUnorderedAccessViews(0, 2, nullUAVs, nullptr);
                ctx->CSSetShader(nullptr, nullptr, 0);
                unsigned got[16] = {};
                bool rb = rb_words(ctx, obuf, stg2, 64, got, "T26 out");
                unsigned tgot[2] = {};
                bool trb = false;
                ctx->CopyResource(stg, tex);
                ctx->Flush();
                D3D11_MAPPED_SUBRESOURCE m = {};
                HRESULT hm = ctx->Map(stg, 0, D3D11_MAP_READ, 0, &m);
                printf("    Map(T26 tex) hr=%08lx pitch=%u\n", (unsigned long)hm, (unsigned)m.RowPitch);
                if (SUCCEEDED(hm)) {
                    memcpy(tgot, m.pData, 8);
                    ctx->Unmap(stg, 0);
                    trb = true;
                }
                if (rb && trb) {
                    unsigned exp[12] = { 0, 0, 5, 100, 7, 100, 150, 50, 306, 50, 49, 42 };
                    int bad = 0, shown = 0;
                    bad += check_words("T26 out", got, exp, 12, &shown);
                    unsigned texp[2] = { 49, 42 };
                    bad += check_words("T26 tex", tgot, texp, 2, &shown);
                    printf("    T26 out=%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x tex=%u,%u mismatches=%d\n",
                           got[0], got[1], got[2], got[3], got[4], got[5],
                           got[6], got[7], got[8], got[9], got[10], got[11], tgot[0], tgot[1], bad);
                    ok = (bad == 0);
                }
            }
            if (stg2) stg2->Release();
            if (stg) stg->Release();
            if (tex) tex->Release();
            if (buav) buav->Release();
            if (tuav) tuav->Release();
            if (obuf) obuf->Release();
            cs->Release();
        }
        printf("  T26 -> %s\n", ok ? "PASS" : "FAIL");
        if (ok) g_pass++; else g_fail++;
    }

    // ---- Negative/robustness: unsupported stages fail cleanly, no crash ----
    printf("-- negative stages --\n");
    {
        ID3DBlob *csb = compile_hlsl(HLSL_CS, "cs", "cs_5_0");
        if (csb) {
            ID3D11ComputeShader *cs = nullptr;
            hr = dev->CreateComputeShader(csb->GetBufferPointer(), csb->GetBufferSize(), nullptr, &cs);
            printf("    CreateComputeShader hr=%08lx cs=%p (informational)\n", (unsigned long)hr, (void *)cs);
            if (cs) cs->Release();
            csb->Release();
        }
        ID3DBlob *gsb = compile_hlsl(HLSL_GS, "gs", "gs_5_0");
        if (gsb) {
            ID3D11GeometryShader *gs = nullptr;
            hr = dev->CreateGeometryShader(gsb->GetBufferPointer(), gsb->GetBufferSize(), nullptr, &gs);
            printf("    CreateGeometryShader(simple) hr=%08lx gs=%p (informational)\n", (unsigned long)hr, (void *)gs);
            if (gs) gs->Release();
            gsb->Release();
        }
        ID3D11DeviceContext *dc = nullptr;
        hr = dev->CreateDeferredContext(0, &dc);
        printf("    CreateDeferredContext(0) hr=%08lx dc=%p\n", (unsigned long)hr, (void *)dc);
        if (dc) dc->Release();
    }

    printf("==== d3d11probe done: pass=%d fail=%d ====\n", g_pass, g_fail);
    printf("RESULT: %s\n", g_fail == 0 ? "PASS" : "FAIL");
    return g_fail == 0 ? 0 : 7;
}
