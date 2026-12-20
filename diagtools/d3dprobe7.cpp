// d3dprobe7 - D3D10/10.1/11 feature probe (probe6 + BC7/BC6H caps & BC7 sample test).
// Usage: d3dprobe <adapter|format|tex|cbu|cbmap|vb|depth|blend|msaa|mrt|cs>
// Each test creates its own device and exits 0 on PASS / 1 on FAIL, 2 on setup error.
#include <windows.h>
#include <d3d11.h>
#include <dxgi.h>
#include <d3dcompiler.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

static IDXGIFactory1 *g_factory = nullptr;
static IDXGIAdapter1 *g_adapter = nullptr;

static bool PickAdapter() {
    if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), (void **)&g_factory))) {
        printf("CreateDXGIFactory1 failed\n");
        return false;
    }
    IDXGIAdapter1 *a = nullptr;
    for (UINT i = 0; g_factory->EnumAdapters1(i, &a) == S_OK; i++) {
        DXGI_ADAPTER_DESC1 d;
        a->GetDesc1(&d);
        wprintf(L"adapter %u: %s vendor=%04x device=%04x\n", i, d.Description, d.VendorId, d.DeviceId);
        const char *env = getenv("D3DPROBE_ADAPTER");
        bool wantWarp = env && (!strcmp(env, "warp") || !strcmp(env, "1"));
        const wchar_t *want = wantWarp ? L"Basic Render Driver" : L"Adreno";
        if (!g_adapter && wcsstr(d.Description, want)) {
            g_adapter = a;
        } else {
            a->Release();
        }
    }
    if (!g_adapter) {
        printf("Adreno adapter not found\n");
        return false;
    }
    return true;
}

static ID3D11Device *g_dev = nullptr;
static ID3D11DeviceContext *g_ctx = nullptr;
static D3D_FEATURE_LEVEL g_fl = (D3D_FEATURE_LEVEL)0;

static bool CreateDev(const D3D_FEATURE_LEVEL *levels, UINT n) {
    HRESULT hr = D3D11CreateDevice(g_adapter, D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, levels, n,
                                   D3D11_SDK_VERSION, &g_dev, &g_fl, &g_ctx);
    printf("D3D11CreateDevice: hr=%08lx fl=%x\n", (unsigned long)hr, (unsigned)g_fl);
    return SUCCEEDED(hr);
}

static bool CreateDevFL10() {
    const D3D_FEATURE_LEVEL lv[] = { D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0 };
    return CreateDev(lv, 2);
}

static HRESULT CompileShader(const char *src, const char *entry, const char *target, ID3DBlob **out) {
    ID3DBlob *err = nullptr;
    HRESULT hr = D3DCompile(src, strlen(src), "probe", nullptr, nullptr, entry, target, 0, 0, out, &err);
    if (FAILED(hr)) {
        printf("D3DCompile(%s/%s) failed hr=%08lx: %s\n", entry, target, (unsigned long)hr,
               err ? (const char *)err->GetBufferPointer() : "");
    }
    if (err) err->Release();
    return hr;
}

static bool MakeRT(UINT w, UINT h, ID3D11Texture2D **rt, ID3D11RenderTargetView **rtv) {
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = w; td.Height = h; td.MipLevels = 1; td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_RENDER_TARGET;
    HRESULT hr = g_dev->CreateTexture2D(&td, nullptr, rt);
    if (FAILED(hr)) { printf("CreateTexture2D(RT) failed %08lx\n", (unsigned long)hr); return false; }
    hr = g_dev->CreateRenderTargetView(*rt, nullptr, rtv);
    if (FAILED(hr)) { printf("CreateRenderTargetView failed %08lx\n", (unsigned long)hr); return false; }
    return true;
}

static bool MakeStagingFrom(ID3D11Texture2D *src, ID3D11Texture2D **staging) {
    D3D11_TEXTURE2D_DESC td = {};
    src->GetDesc(&td);
    td.Usage = D3D11_USAGE_STAGING;
    td.BindFlags = 0;
    td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    td.MiscFlags = 0;
    HRESULT hr = g_dev->CreateTexture2D(&td, nullptr, staging);
    if (FAILED(hr)) { printf("CreateTexture2D(staging) failed %08lx\n", (unsigned long)hr); return false; }
    return true;
}

static bool ReadPixel(ID3D11Texture2D *rt, UINT x, UINT y, unsigned *px) {
    ID3D11Texture2D *st = nullptr;
    if (!MakeStagingFrom(rt, &st)) return false;
    g_ctx->CopyResource(st, rt);
    g_ctx->Flush();
    D3D11_MAPPED_SUBRESOURCE m;
    HRESULT hr = g_ctx->Map(st, 0, D3D11_MAP_READ, 0, &m);
    if (FAILED(hr)) { printf("Map failed %08lx\n", (unsigned long)hr); st->Release(); return false; }
    *px = *(unsigned *)((char *)m.pData + y * m.RowPitch + x * 4);
    g_ctx->Unmap(st, 0);
    st->Release();
    return true;
}

static bool ReadRect(ID3D11Texture2D *rt, UINT x, UINT y, unsigned *px, UINT *pitchOut = nullptr) {
    ID3D11Texture2D *st = nullptr;
    if (!MakeStagingFrom(rt, &st)) return false;
    g_ctx->CopyResource(st, rt);
    g_ctx->Flush();
    D3D11_MAPPED_SUBRESOURCE m;
    HRESULT hr = g_ctx->Map(st, 0, D3D11_MAP_READ, 0, &m);
    if (FAILED(hr)) { printf("Map failed %08lx\n", (unsigned long)hr); st->Release(); return false; }
    *px = *(unsigned *)((char *)m.pData + y * m.RowPitch + x * 4);
    if (pitchOut) *pitchOut = m.RowPitch;
    g_ctx->Unmap(st, 0);
    st->Release();
    return true;
}

// Fullscreen triangle shader with optional UV and color from cb0.
static const char *kFullTriVS =
    "cbuffer CB : register(b0) { float4 color; float z; float3 pad; };\n"
    "struct VSOut { float4 pos : SV_Position; float2 uv : TEXCOORD0; };\n"
    "VSOut main(uint id : SV_VertexID) {\n"
    "  float2 p = float2((id << 1) & 2, id & 2);\n"
    "  VSOut o;\n"
    "  o.pos = float4(p * float2(2, -2) + float2(-1, 1), z, 1);\n"
    "  o.uv = p;\n"
    "  return o;\n"
    "}\n";

static const char *kFullTriVSNoCB =
    "struct VSOut { float4 pos : SV_Position; float2 uv : TEXCOORD0; };\n"
    "VSOut main(uint id : SV_VertexID) {\n"
    "  float2 p = float2((id << 1) & 2, id & 2);\n"
    "  VSOut o;\n"
    "  o.pos = float4(p * float2(2, -2) + float2(-1, 1), 0.5, 1);\n"
    "  o.uv = p;\n"
    "  return o;\n"
    "}\n";

static const char *kConstPS =
    "cbuffer CB : register(b0) { float4 color; float z; float3 pad; };\n"
    "float4 main() : SV_Target { return color; }\n";

static const char *kTexPS =
    "Texture2D tex : register(t0);\n"
    "SamplerState smp : register(s0);\n"
    "float4 main(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target {\n"
    "  return tex.Sample(smp, uv);\n"
    "}\n";

static bool CheckPixel(const char *name, unsigned got, unsigned expect, int tol = 0) {
    int dr = abs((int)((got >> 0) & 255) - (int)((expect >> 0) & 255));
    int dg = abs((int)((got >> 8) & 255) - (int)((expect >> 8) & 255));
    int db = abs((int)((got >> 16) & 255) - (int)((expect >> 16) & 255));
    int da = abs((int)((got >> 24) & 255) - (int)((expect >> 24) & 255));
    bool ok = dr <= tol && dg <= tol && db <= tol && da <= tol;
    printf("%s: got=%08x expect=%08x tol=%d -> %s\n", name, got, expect, tol, ok ? "PASS" : "FAIL");
    return ok;
}

static const char *Arg(int argc, char **argv) { return argc > 1 ? argv[1] : ""; }

static bool MakeCB(ID3D11Buffer **cb, bool dynamic, const float color[4], float z) {
    struct CB { float c[4]; float z; float pad[3]; } data;
    memcpy(data.c, color, 16); data.z = z; data.pad[0] = data.pad[1] = data.pad[2] = 0;
    D3D11_BUFFER_DESC bd = {};
    bd.ByteWidth = 32;
    bd.Usage = dynamic ? D3D11_USAGE_DYNAMIC : D3D11_USAGE_DEFAULT;
    bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    bd.CPUAccessFlags = dynamic ? D3D11_CPU_ACCESS_WRITE : 0;
    D3D11_SUBRESOURCE_DATA sd = { &data, 0, 0 };
    HRESULT hr = g_dev->CreateBuffer(&bd, dynamic ? nullptr : &sd, cb);
    if (FAILED(hr)) { printf("CreateBuffer(CB) failed %08lx\n", (unsigned long)hr); return false; }
    if (dynamic) {
        D3D11_MAPPED_SUBRESOURCE m;
        hr = g_ctx->Map(*cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &m);
        if (FAILED(hr)) { printf("Map(CB) failed %08lx\n", (unsigned long)hr); return false; }
        memcpy(m.pData, &data, sizeof(data));
        g_ctx->Unmap(*cb, 0);
    }
    return true;
}

static bool UpdateCB(ID3D11Buffer *cb, bool dynamic, const float color[4], float z) {
    struct CB { float c[4]; float z; float pad[3]; } data;
    memcpy(data.c, color, 16); data.z = z; data.pad[0] = data.pad[1] = data.pad[2] = 0;
    if (dynamic) {
        D3D11_MAPPED_SUBRESOURCE m;
        HRESULT hr = g_ctx->Map(cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &m);
        if (FAILED(hr)) { printf("Map(CB) failed %08lx\n", (unsigned long)hr); return false; }
        memcpy(m.pData, &data, sizeof(data));
        g_ctx->Unmap(cb, 0);
    } else {
        g_ctx->UpdateSubresource(cb, 0, nullptr, &data, 0, 0);
    }
    return true;
}

static int TestAdapter() {
    printf("== adapter / feature levels ==\n");
    // Query feature level via CheckFeatureSupport-ish: create device with all levels.
    const D3D_FEATURE_LEVEL lv[] = { D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0,
                                     D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0 };
    if (!CreateDev(lv, 4)) return 1;
    printf("max feature level = 0x%x\n", (unsigned)g_fl);
    bool ok = (g_fl >= D3D_FEATURE_LEVEL_10_0);
    // Try forcing 11_0 in a separate device to confirm runtime rejection.
    ID3D11Device *d11 = nullptr; ID3D11DeviceContext *c11 = nullptr; D3D_FEATURE_LEVEL got11 = (D3D_FEATURE_LEVEL)0;
    const D3D_FEATURE_LEVEL only11[] = { D3D_FEATURE_LEVEL_11_0 };
    HRESULT hr = D3D11CreateDevice(g_adapter, D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, only11, 1,
                                   D3D11_SDK_VERSION, &d11, &got11, &c11);
    printf("CreateDevice(only 11_0): hr=%08lx fl=%x\n", (unsigned long)hr, (unsigned)got11);
    if (d11) { c11->Release(); d11->Release(); }
    D3D11_FEATURE_DATA_D3D10_X_HARDWARE_OPTIONS opt = {};
    hr = g_dev->CheckFeatureSupport(D3D11_FEATURE_D3D10_X_HARDWARE_OPTIONS, &opt, sizeof(opt));
    printf("D3D10_X_HARDWARE_OPTIONS hr=%08lx ComputeShaders_Plus_RawAndStructuredBuffers_Via_Shader_4_x=%d\n",
           (unsigned long)hr, opt.ComputeShaders_Plus_RawAndStructuredBuffers_Via_Shader_4_x);
    // Adapter desc details
    DXGI_ADAPTER_DESC1 desc; g_adapter->GetDesc1(&desc);
    wprintf(L"desc: %s vram=%llu shared=%llu flags=%x\n", desc.Description,
            (unsigned long long)desc.DedicatedVideoMemory, (unsigned long long)desc.SharedSystemMemory, desc.Flags);
    printf("adapter test -> %s\n", ok ? "PASS" : "FAIL");
    return 0;
}

static int TestFormat() {
    if (!CreateDevFL10()) return 1;
    struct { const char *name; DXGI_FORMAT fmt; } fmts[] = {
        {"R8G8B8A8_UNORM", DXGI_FORMAT_R8G8B8A8_UNORM},
        {"R8G8B8A8_UNORM_SRGB", DXGI_FORMAT_R8G8B8A8_UNORM_SRGB},
        {"B8G8R8A8_UNORM", DXGI_FORMAT_B8G8R8A8_UNORM},
        {"R8G8B8A8_UINT", DXGI_FORMAT_R8G8B8A8_UINT},
        {"R16G16B16A16_FLOAT", DXGI_FORMAT_R16G16B16A16_FLOAT},
        {"R32G32B32A32_FLOAT", DXGI_FORMAT_R32G32B32A32_FLOAT},
        {"R32G32_FLOAT", DXGI_FORMAT_R32G32_FLOAT},
        {"R32_FLOAT", DXGI_FORMAT_R32_FLOAT},
        {"R16G16_FLOAT", DXGI_FORMAT_R16G16_FLOAT},
        {"R8G8_UNORM", DXGI_FORMAT_R8G8_UNORM},
        {"R8_UNORM", DXGI_FORMAT_R8_UNORM},
        {"D24_UNORM_S8_UINT", DXGI_FORMAT_D24_UNORM_S8_UINT},
        {"D32_FLOAT", DXGI_FORMAT_D32_FLOAT},
        {"D16_UNORM", DXGI_FORMAT_D16_UNORM},
        {"BC1_UNORM", DXGI_FORMAT_BC1_UNORM},
        {"BC3_UNORM", DXGI_FORMAT_BC3_UNORM},
        {"BC7_UNORM", DXGI_FORMAT_BC7_UNORM},
    };
    printf("format support (hex: 1=BUFFER 2=TEX1D 4=TEX2D 8=TEX3D 0x10=CUBE 0x80=SHADER_SAMPLE 0x100=RT 0x200=BLEND 0x800=DEPTH 0x1000=SRV 0x2000=UAV 0x40000=MIP_AUTOGEN 0x80000=MIP)\n");
    for (auto &f : fmts) {
        UINT sup = 0;
        HRESULT hr = g_dev->CheckFormatSupport(f.fmt, &sup);
        printf("  %-22s hr=%08lx support=%08x\n", f.name, (unsigned long)hr, sup);
    }
    return 0;
}

static int TestTex() {
    if (!CreateDevFL10()) return 1;
    ID3DBlob *vsb = nullptr, *psb = nullptr;
    if (FAILED(CompileShader(kFullTriVSNoCB, "main", "vs_4_0", &vsb))) return 2;
    if (FAILED(CompileShader(kTexPS, "main", "ps_4_0", &psb))) return 2;
    ID3D11VertexShader *vs = nullptr; ID3D11PixelShader *ps = nullptr;
    HRESULT hr = g_dev->CreateVertexShader(vsb->GetBufferPointer(), vsb->GetBufferSize(), nullptr, &vs);
    printf("CreateVertexShader hr=%08lx\n", (unsigned long)hr);
    hr = g_dev->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, &ps);
    printf("CreatePixelShader hr=%08lx\n", (unsigned long)hr);
    if (!vs || !ps) return 1;
    // 2x2 RGBA8 texture: TL=red, TR=green, BL=blue, BR=white
    unsigned texels[4] = { 0xff0000ffu, 0xff00ff00u, 0xffff0000u, 0xffffffffu };
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = 2; td.Height = 2; td.MipLevels = 1; td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM; td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_IMMUTABLE; td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA sd = { texels, 8, 0 };
    ID3D11Texture2D *tex = nullptr;
    hr = g_dev->CreateTexture2D(&td, &sd, &tex);
    printf("CreateTexture2D(tex) hr=%08lx\n", (unsigned long)hr);
    ID3D11ShaderResourceView *srv = nullptr;
    hr = g_dev->CreateShaderResourceView(tex, nullptr, &srv);
    printf("CreateShaderResourceView hr=%08lx\n", (unsigned long)hr);
    D3D11_SAMPLER_DESC sdesc = {};
    sdesc.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
    sdesc.AddressU = sdesc.AddressV = sdesc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sdesc.MaxLOD = D3D11_FLOAT32_MAX;
    ID3D11SamplerState *smp = nullptr;
    hr = g_dev->CreateSamplerState(&sdesc, &smp);
    printf("CreateSamplerState hr=%08lx\n", (unsigned long)hr);
    ID3D11Texture2D *rt = nullptr; ID3D11RenderTargetView *rtv = nullptr;
    if (!MakeRT(64, 64, &rt, &rtv)) return 1;
    D3D11_VIEWPORT vp = { 0, 0, 64, 64, 0, 1 };
    g_ctx->RSSetViewports(1, &vp);
    D3D11_RASTERIZER_DESC rd = {};
    rd.FillMode = D3D11_FILL_SOLID; rd.CullMode = D3D11_CULL_NONE; rd.DepthClipEnable = TRUE;
    ID3D11RasterizerState *rs = nullptr; g_dev->CreateRasterizerState(&rd, &rs); g_ctx->RSSetState(rs);
    D3D11_DEPTH_STENCIL_DESC dsd = {};
    dsd.DepthEnable = FALSE; dsd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
    dsd.DepthFunc = D3D11_COMPARISON_ALWAYS;
    dsd.StencilEnable = FALSE;
    dsd.FrontFace.StencilFunc = dsd.BackFace.StencilFunc = D3D11_COMPARISON_ALWAYS;
    dsd.FrontFace.StencilPassOp = dsd.FrontFace.StencilFailOp = dsd.FrontFace.StencilDepthFailOp = D3D11_STENCIL_OP_KEEP;
    dsd.BackFace = dsd.FrontFace;
    ID3D11DepthStencilState *dss = nullptr;
    g_dev->CreateDepthStencilState(&dsd, &dss);
    g_ctx->OMSetDepthStencilState(dss, 0);
    g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    g_ctx->OMSetRenderTargets(1, &rtv, nullptr);
    g_ctx->VSSetShader(vs, nullptr, 0);
    g_ctx->PSSetShader(ps, nullptr, 0);
    g_ctx->PSSetShaderResources(0, 1, &srv);
    g_ctx->PSSetSamplers(0, 1, &smp);
    g_ctx->Draw(3, 0);
    unsigned p0 = 0, p1 = 0, p2 = 0, p3 = 0;
    bool r = ReadPixel(rt, 5, 5, &p0) && ReadPixel(rt, 58, 5, &p1) &&
             ReadPixel(rt, 5, 58, &p2) && ReadPixel(rt, 58, 58, &p3);
    if (!r) return 1;
    printf("samples: TL=%08x TR=%08x BL=%08x BR=%08x\n", p0, p1, p2, p3);
    bool ok = CheckPixel("tex.TL(red)", p0, 0xff0000ffu) & CheckPixel("tex.TR(green)", p1, 0xff00ff00u) &
              CheckPixel("tex.BL(blue)", p2, 0xffff0000u) & CheckPixel("tex.BR(white)", p3, 0xffffffffu);
    return ok ? 0 : 1;
}




static int TestFmt2() {
    if (!CreateDevFL10()) return 1;
    struct { const char *name; DXGI_FORMAT fmt; } fmts[] = {
        {"BC6H_TYPELESS", DXGI_FORMAT_BC6H_TYPELESS},
        {"BC6H_UF16", DXGI_FORMAT_BC6H_UF16},
        {"BC6H_SF16", DXGI_FORMAT_BC6H_SF16},
        {"BC7_TYPELESS", DXGI_FORMAT_BC7_TYPELESS},
        {"BC7_UNORM", DXGI_FORMAT_BC7_UNORM},
        {"BC7_UNORM_SRGB", DXGI_FORMAT_BC7_UNORM_SRGB},
        {"BC4_UNORM", DXGI_FORMAT_BC4_UNORM},
        {"BC5_UNORM", DXGI_FORMAT_BC5_UNORM},
        {"R8G8B8A8_SNORM", DXGI_FORMAT_R8G8B8A8_SNORM},
        {"R16G16B16A16_SNORM", DXGI_FORMAT_R16G16B16A16_SNORM},
    };
    for (auto &f : fmts) {
        UINT sup = 0;
        HRESULT hr = g_dev->CheckFormatSupport(f.fmt, &sup);
        printf("  %-22s hr=%08lx support=%08x\n", f.name, (unsigned long)hr, sup);
    }
    return 0;
}

static int TestBC7() {
    if (!CreateDevFL10()) return 1;
    UINT sup = 0;
    HRESULT hr = g_dev->CheckFormatSupport(DXGI_FORMAT_BC7_UNORM, &sup);
    printf("BC7_UNORM CheckFormatSupport hr=%08lx support=%08x\n", (unsigned long)hr, sup);
    if (FAILED(hr) || !(sup & 0x200)) { printf("BC7 unsupported (no SHADER_SAMPLE) sup=%08x\n", sup); return 1; }
    ID3DBlob *vsb = nullptr, *psb = nullptr;
    if (FAILED(CompileShader(kFullTriVSNoCB, "main", "vs_4_0", &vsb))) return 2;
    if (FAILED(CompileShader(kTexPS, "main", "ps_4_0", &psb))) return 2;
    ID3D11VertexShader *vs = nullptr; ID3D11PixelShader *ps = nullptr;
    hr = g_dev->CreateVertexShader(vsb->GetBufferPointer(), vsb->GetBufferSize(), nullptr, &vs);
    hr = g_dev->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, &ps);
    if (!vs || !ps) { printf("CreateShader failed\n"); return 1; }
    // BC7 mode 6 solid white block: bit6=1 (mode 6), 6 endpoints x7 bits = 0x7F, 2 alpha x7 = 0x7F,
    // pbits=1,1 => 8-bit 0xFF for all channels; all index bits 0. Every texel decodes to RGBA(255,255,255,255).
    static const unsigned char bc7white[16] = {
        0xC0,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0x01,0x00,0x00,0x00,0x00,0x00,0x00,0x00
    };
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = 4; td.Height = 4; td.MipLevels = 1; td.ArraySize = 1;
    td.Format = DXGI_FORMAT_BC7_UNORM; td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_IMMUTABLE; td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA sd = { bc7white, 16, 0 };
    ID3D11Texture2D *tex = nullptr;
    hr = g_dev->CreateTexture2D(&td, &sd, &tex);
    printf("CreateTexture2D(BC7 4x4) hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr)) return 1;
    ID3D11ShaderResourceView *srv = nullptr;
    hr = g_dev->CreateShaderResourceView(tex, nullptr, &srv);
    printf("CreateShaderResourceView(BC7) hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr)) return 1;
    D3D11_SAMPLER_DESC sdesc = {};
    sdesc.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
    sdesc.AddressU = sdesc.AddressV = sdesc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sdesc.MaxLOD = D3D11_FLOAT32_MAX;
    ID3D11SamplerState *smp = nullptr;
    hr = g_dev->CreateSamplerState(&sdesc, &smp);
    if (FAILED(hr)) { printf("CreateSamplerState failed %08lx\n", (unsigned long)hr); return 1; }
    ID3D11Texture2D *rt = nullptr; ID3D11RenderTargetView *rtv = nullptr;
    if (!MakeRT(64, 64, &rt, &rtv)) return 1;
    D3D11_VIEWPORT vp = { 0, 0, 64, 64, 0, 1 };
    g_ctx->RSSetViewports(1, &vp);
    D3D11_RASTERIZER_DESC rd = {};
    rd.FillMode = D3D11_FILL_SOLID; rd.CullMode = D3D11_CULL_NONE; rd.DepthClipEnable = TRUE;
    ID3D11RasterizerState *rs = nullptr; g_dev->CreateRasterizerState(&rd, &rs); g_ctx->RSSetState(rs);
    D3D11_DEPTH_STENCIL_DESC dsd = {};
    dsd.DepthEnable = FALSE; dsd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
    dsd.DepthFunc = D3D11_COMPARISON_ALWAYS;
    dsd.FrontFace.StencilFunc = dsd.BackFace.StencilFunc = D3D11_COMPARISON_ALWAYS;
    dsd.FrontFace.StencilPassOp = dsd.FrontFace.StencilFailOp = dsd.FrontFace.StencilDepthFailOp = D3D11_STENCIL_OP_KEEP;
    dsd.BackFace = dsd.FrontFace;
    ID3D11DepthStencilState *dss = nullptr;
    g_dev->CreateDepthStencilState(&dsd, &dss);
    g_ctx->OMSetDepthStencilState(dss, 0);
    g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    g_ctx->OMSetRenderTargets(1, &rtv, nullptr);
    g_ctx->VSSetShader(vs, nullptr, 0);
    g_ctx->PSSetShader(ps, nullptr, 0);
    g_ctx->PSSetShaderResources(0, 1, &srv);
    g_ctx->PSSetSamplers(0, 1, &smp);
    g_ctx->Draw(3, 0);
    unsigned p0 = 0, p1 = 0, p2 = 0, p3 = 0;
    bool r = ReadPixel(rt, 5, 5, &p0) && ReadPixel(rt, 58, 5, &p1) &&
             ReadPixel(rt, 5, 58, &p2) && ReadPixel(rt, 58, 58, &p3);
    if (!r) return 1;
    printf("bc7 samples: TL=%08x TR=%08x BL=%08x BR=%08x\n", p0, p1, p2, p3);
    bool ok = CheckPixel("bc7.TL(white)", p0, 0xffffffffu) & CheckPixel("bc7.TR(white)", p1, 0xffffffffu) &
              CheckPixel("bc7.BL(white)", p2, 0xffffffffu) & CheckPixel("bc7.BR(white)", p3, 0xffffffffu);
    return ok ? 0 : 1;
}

static int TestDisasm() {
    struct { const char *name; const char *src; } cases[] = {
        { "PS_uv_bad_v0", "float4 main(float2 uv : TEXCOORD0) : SV_Target { return float4(uv.x, uv.y, 0, 1); }\n" },
        { "PS_uv_fix", "float4 main(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target { if (pos.w < 0) discard; return float4(uv.x, uv.y, 0, 1); }\n" },
        { "PS_tex_pos_unused", "Texture2D tex : register(t0); SamplerState smp : register(s0);\nfloat4 main(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target {\n  return tex.Sample(smp, uv);\n}\n" },
        { "PS_tex_pos_used", "Texture2D tex : register(t0); SamplerState smp : register(s0);\nfloat4 main(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target {\n  if (pos.w < 0) discard;\n  return tex.Sample(smp, uv);\n}\n" },
    };
    ID3DBlob *vsb = nullptr;
    if (FAILED(CompileShader(kFullTriVSNoCB, "main", "vs_4_0", &vsb))) return 2;
    ID3DBlob *txt = nullptr;
    printf("===== VS disasm =====\n");
    if (SUCCEEDED(D3DDisassemble(vsb->GetBufferPointer(), vsb->GetBufferSize(), 0, nullptr, &txt)) && txt) {
        printf("%s\n", (const char *)txt->GetBufferPointer()); txt->Release();
    }
    for (int i = 0; i < 4; i++) {
        ID3DBlob *psb = nullptr;
        if (FAILED(CompileShader(cases[i].src, "main", "ps_4_0", &psb))) return 2;
        printf("===== %s disasm =====\n", cases[i].name);
        txt = nullptr;
        if (SUCCEEDED(D3DDisassemble(psb->GetBufferPointer(), psb->GetBufferSize(), 0, nullptr, &txt)) && txt) {
            printf("%s\n", (const char *)txt->GetBufferPointer()); txt->Release();
        }
        psb->Release();
    }
    return 0;
}

static int TestUV(bool fix) {
    if (!CreateDevFL10()) return 1;
    static const char *psBad =
        "float4 main(float2 uv : TEXCOORD0) : SV_Target { return float4(uv.x, uv.y, 0, 1); }\n";
    static const char *psFix =
        "float4 main(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target { if (pos.w < 0) discard; return float4(uv.x, uv.y, 0, 1); }\n";
    const char *psSrc = fix ? psFix : psBad;
    ID3DBlob *vsb = nullptr, *psb = nullptr;
    if (FAILED(CompileShader(kFullTriVSNoCB, "main", "vs_4_0", &vsb))) return 2;
    if (FAILED(CompileShader(psSrc, "main", "ps_4_0", &psb))) return 2;
    ID3D11VertexShader *vs = nullptr; ID3D11PixelShader *ps = nullptr;
    g_dev->CreateVertexShader(vsb->GetBufferPointer(), vsb->GetBufferSize(), nullptr, &vs);
    HRESULT hr = g_dev->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, &ps);
    printf("CreatePS(%s) hr=%08lx\n", fix ? "uvfix" : "uv", (unsigned long)hr);
    if (FAILED(hr)) return 1;
    ID3D11Texture2D *rt = nullptr; ID3D11RenderTargetView *rtv = nullptr;
    if (!MakeRT(64, 64, &rt, &rtv)) return 1;
    D3D11_VIEWPORT vp = { 0, 0, 64, 64, 0, 1 };
    g_ctx->RSSetViewports(1, &vp);
    D3D11_RASTERIZER_DESC rd = {};
    rd.FillMode = D3D11_FILL_SOLID; rd.CullMode = D3D11_CULL_NONE; rd.DepthClipEnable = TRUE;
    ID3D11RasterizerState *rs = nullptr; g_dev->CreateRasterizerState(&rd, &rs); g_ctx->RSSetState(rs);
    D3D11_DEPTH_STENCIL_DESC dsd = {};
    dsd.DepthEnable = FALSE; dsd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
    dsd.DepthFunc = D3D11_COMPARISON_ALWAYS;
    dsd.FrontFace.StencilFunc = dsd.BackFace.StencilFunc = D3D11_COMPARISON_ALWAYS;
    dsd.FrontFace.StencilPassOp = dsd.FrontFace.StencilFailOp = dsd.FrontFace.StencilDepthFailOp = D3D11_STENCIL_OP_KEEP;
    dsd.BackFace = dsd.FrontFace;
    ID3D11DepthStencilState *dss = nullptr; g_dev->CreateDepthStencilState(&dsd, &dss);
    g_ctx->OMSetDepthStencilState(dss, 0);
    g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    g_ctx->OMSetRenderTargets(1, &rtv, nullptr);
    g_ctx->VSSetShader(vs, nullptr, 0);
    g_ctx->PSSetShader(ps, nullptr, 0);
    g_ctx->Draw(3, 0);
    unsigned p0=0,p1=0,p2=0,p3=0;
    if (!ReadPixel(rt,5,5,&p0) || !ReadPixel(rt,58,5,&p1) || !ReadPixel(rt,5,58,&p2) || !ReadPixel(rt,58,58,&p3)) return 1;
    printf("uv samples: TL=%08x TR=%08x BL=%08x BR=%08x\n", p0,p1,p2,p3);
    unsigned r0=p0&255, g0=(p0>>8)&255, r1=p1&255, g1=(p1>>8)&255, r2=p2&255, g2=(p2>>8)&255;
    bool ok = r1 > 150 && g0 < 60 && g2 > 150 && r2 < 60;
    printf("uv%s interpolation TL(r=%u,g=%u) TR(r=%u,g=%u) BL(r=%u,g=%u) -> %s\n", fix?"(fix)":"", r0,g0,r1,g1,r2,g2, ok?"PASS":"FAIL");
    return ok ? 0 : 1;
}

static int TestTexVariant(int variant) {
    if (!CreateDevFL10()) return 1;
    const char *psSrc = nullptr;
    static const char *kPS2 = "Texture2D tex : register(t0); SamplerState smp : register(s0);\n"
        "float4 main(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target { if (pos.w < 0) discard; return tex.Sample(smp, uv); }\n";
    static const char *kPSLoad = "Texture2D tex : register(t0);\n"
        "float4 main(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target { if (pos.w < 0) discard; return tex.Load(int3(1,0,0)); }\n";
    static const char *kPSLoad2 = "Texture2D tex : register(t0);\n"
        "float4 main(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target { if (pos.w < 0) discard; return tex.Load(int3(uv.x > 0.5 ? 1 : 0, uv.y > 0.5 ? 1 : 0, 0)); }\n";
    static const char *kPSLv = "Texture2D tex : register(t0); SamplerState smp : register(s0);\n"
        "float4 main(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target { if (pos.w < 0) discard; return tex.SampleLevel(smp, uv, 0); }\n";
    static const char *kPSPos = "Texture2D tex : register(t0); SamplerState smp : register(s0);\n"
        "float4 main(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target {\n"
        "  float2 u2 = pos.xy / float2(64.0, 64.0);\n"
        "  return tex.Sample(smp, u2);\n"
        "}\n";
    static const char *kPSFix = "Texture2D tex : register(t0); SamplerState smp : register(s0);\n"
        "float4 main(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target {\n"
        "  if (pos.w < 0) discard;\n"
        "  return tex.Sample(smp, uv);\n"
        "}\n";
    if (variant == 0) psSrc = kPS2;
    else if (variant == 1) psSrc = kPSLoad;
    else if (variant == 2) psSrc = kPSLoad2;
    else if (variant == 3) psSrc = kPSLv;
    else if (variant == 4) psSrc = kPSPos;
    else psSrc = kPSFix;
    ID3DBlob *vsb = nullptr, *psb = nullptr;
    if (FAILED(CompileShader(kFullTriVSNoCB, "main", "vs_4_0", &vsb))) return 2;
    if (FAILED(CompileShader(psSrc, "main", "ps_4_0", &psb))) return 2;
    ID3D11VertexShader *vs = nullptr; ID3D11PixelShader *ps = nullptr;
    g_dev->CreateVertexShader(vsb->GetBufferPointer(), vsb->GetBufferSize(), nullptr, &vs);
    HRESULT hr = g_dev->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, &ps);
    printf("CreatePS(var%d) hr=%08lx\n", variant, (unsigned long)hr);
    if (FAILED(hr)) return 1;
    unsigned texels[4] = { 0xff0000ffu, 0xff00ff00u, 0xffff0000u, 0xffffffffu };
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = 2; td.Height = 2; td.MipLevels = 1; td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM; td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_IMMUTABLE; td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA sd = { texels, 8, 0 };
    ID3D11Texture2D *tex = nullptr;
    g_dev->CreateTexture2D(&td, &sd, &tex);
    ID3D11ShaderResourceView *srv = nullptr;
    g_dev->CreateShaderResourceView(tex, nullptr, &srv);
    D3D11_SAMPLER_DESC sdesc = {};
    sdesc.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
    sdesc.AddressU = sdesc.AddressV = sdesc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sdesc.MaxLOD = D3D11_FLOAT32_MAX;
    ID3D11SamplerState *smp = nullptr;
    g_dev->CreateSamplerState(&sdesc, &smp);
    ID3D11Texture2D *rt = nullptr; ID3D11RenderTargetView *rtv = nullptr;
    if (!MakeRT(64, 64, &rt, &rtv)) return 1;
    D3D11_VIEWPORT vp = { 0, 0, 64, 64, 0, 1 };
    g_ctx->RSSetViewports(1, &vp);
    D3D11_RASTERIZER_DESC rd = {};
    rd.FillMode = D3D11_FILL_SOLID; rd.CullMode = D3D11_CULL_NONE; rd.DepthClipEnable = TRUE;
    ID3D11RasterizerState *rs = nullptr; g_dev->CreateRasterizerState(&rd, &rs); g_ctx->RSSetState(rs);
    D3D11_DEPTH_STENCIL_DESC dsd = {};
    dsd.DepthEnable = FALSE; dsd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
    dsd.DepthFunc = D3D11_COMPARISON_ALWAYS;
    dsd.FrontFace.StencilFunc = dsd.BackFace.StencilFunc = D3D11_COMPARISON_ALWAYS;
    dsd.FrontFace.StencilPassOp = dsd.FrontFace.StencilFailOp = dsd.FrontFace.StencilDepthFailOp = D3D11_STENCIL_OP_KEEP;
    dsd.BackFace = dsd.FrontFace;
    ID3D11DepthStencilState *dss = nullptr; g_dev->CreateDepthStencilState(&dsd, &dss);
    g_ctx->OMSetDepthStencilState(dss, 0);
    g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    g_ctx->OMSetRenderTargets(1, &rtv, nullptr);
    g_ctx->VSSetShader(vs, nullptr, 0);
    g_ctx->PSSetShader(ps, nullptr, 0);
    g_ctx->PSSetShaderResources(0, 1, &srv);
    g_ctx->PSSetSamplers(0, 1, &smp);
    g_ctx->Draw(3, 0);
    unsigned p0=0,p1=0,p2=0,p3=0;
    if (!ReadPixel(rt,5,5,&p0) || !ReadPixel(rt,58,5,&p1) || !ReadPixel(rt,5,58,&p2) || !ReadPixel(rt,58,58,&p3)) return 1;
    printf("texvar%d samples: TL=%08x TR=%08x BL=%08x BR=%08x\n", variant, p0,p1,p2,p3);
    bool ok = false;
    if (variant == 1) ok = CheckPixel("texload.const(1,0)=green", p0, 0xff00ff00u);
    else ok = CheckPixel("texvar.TL(red)", p0, 0xff0000ffu) & CheckPixel("texvar.TR(green)", p1, 0xff00ff00u) &
              CheckPixel("texvar.BL(blue)", p2, 0xffff0000u) & CheckPixel("texvar.BR(white)", p3, 0xffffffffu);
    return ok ? 0 : 1;
}

static int TestCB(bool dynamic) {
    if (!CreateDevFL10()) return 1;
    ID3DBlob *vsb = nullptr, *psb = nullptr;
    if (FAILED(CompileShader(kFullTriVS, "main", "vs_4_0", &vsb))) return 2;
    if (FAILED(CompileShader(kConstPS, "main", "ps_4_0", &psb))) return 2;
    ID3D11VertexShader *vs = nullptr; ID3D11PixelShader *ps = nullptr;
    HRESULT hr = g_dev->CreateVertexShader(vsb->GetBufferPointer(), vsb->GetBufferSize(), nullptr, &vs);
    hr = g_dev->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, &ps);
    printf("CreateVS/PS hr=%08lx\n", (unsigned long)hr);
    if (!vs || !ps) return 1;
    const float c1[4] = { 1.0f, 0.5f, 0.25f, 1.0f };
    const float c2[4] = { 0.0f, 1.0f, 0.0f, 1.0f };
    ID3D11Buffer *cb = nullptr;
    if (!MakeCB(&cb, dynamic, c1, 0.5f)) return 1;
    ID3D11Texture2D *rt = nullptr; ID3D11RenderTargetView *rtv = nullptr;
    if (!MakeRT(64, 64, &rt, &rtv)) return 1;
    D3D11_VIEWPORT vp = { 0, 0, 64, 64, 0, 1 };
    g_ctx->RSSetViewports(1, &vp);
    D3D11_RASTERIZER_DESC rd = {};
    rd.FillMode = D3D11_FILL_SOLID; rd.CullMode = D3D11_CULL_NONE; rd.DepthClipEnable = TRUE;
    ID3D11RasterizerState *rs = nullptr; g_dev->CreateRasterizerState(&rd, &rs); g_ctx->RSSetState(rs);
    D3D11_DEPTH_STENCIL_DESC dsd = {};
    dsd.DepthEnable = FALSE; dsd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
    dsd.DepthFunc = D3D11_COMPARISON_ALWAYS;
    dsd.FrontFace.StencilFunc = dsd.BackFace.StencilFunc = D3D11_COMPARISON_ALWAYS;
    dsd.FrontFace.StencilPassOp = dsd.FrontFace.StencilFailOp = dsd.FrontFace.StencilDepthFailOp = D3D11_STENCIL_OP_KEEP;
    dsd.BackFace = dsd.FrontFace;
    ID3D11DepthStencilState *dss = nullptr;
    g_dev->CreateDepthStencilState(&dsd, &dss);
    g_ctx->OMSetDepthStencilState(dss, 0);
    g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    g_ctx->OMSetRenderTargets(1, &rtv, nullptr);
    g_ctx->VSSetShader(vs, nullptr, 0);
    g_ctx->PSSetShader(ps, nullptr, 0);
    g_ctx->VSSetConstantBuffers(0, 1, &cb);
    g_ctx->PSSetConstantBuffers(0, 1, &cb);
    g_ctx->Draw(3, 0);
    unsigned p0 = 0;
    if (!ReadPixel(rt, 32, 32, &p0)) return 1;
    bool ok = CheckPixel(dynamic ? "cb.map.first" : "cb.update.first", p0, 0xff4080ffu);
    // Update CB and draw again to a second target
    ID3D11Texture2D *rt2 = nullptr; ID3D11RenderTargetView *rtv2 = nullptr;
    if (!MakeRT(64, 64, &rt2, &rtv2)) return 1;
    if (!UpdateCB(cb, dynamic, c2, 0.5f)) return 1;
    g_ctx->OMSetRenderTargets(1, &rtv2, nullptr);
    g_ctx->Draw(3, 0);
    unsigned p1 = 0;
    if (!ReadPixel(rt2, 32, 32, &p1)) return 1;
    ok &= CheckPixel(dynamic ? "cb.map.second" : "cb.update.second", p1, 0xff00ff00u);
    return ok ? 0 : 1;
}

static int TestVB() {
    if (!CreateDevFL10()) return 1;
    static const char *vsSrc =
        "struct In { float2 pos : POSITION; float4 col : COLOR0; };\n"
        "struct Out { float4 pos : SV_Position; float4 col : COLOR0; };\n"
        "Out main(In i) { Out o; o.pos = float4(i.pos, 0.5, 1); o.col = i.col; return o; }\n";
    static const char *psSrc =
        "float4 main(float4 pos : SV_Position, float4 col : COLOR0) : SV_Target { return col; }\n";
    ID3DBlob *vsb = nullptr, *psb = nullptr;
    if (FAILED(CompileShader(vsSrc, "main", "vs_4_0", &vsb))) return 2;
    if (FAILED(CompileShader(psSrc, "main", "ps_4_0", &psb))) return 2;
    ID3D11VertexShader *vs = nullptr; ID3D11PixelShader *ps = nullptr;
    g_dev->CreateVertexShader(vsb->GetBufferPointer(), vsb->GetBufferSize(), nullptr, &vs);
    g_dev->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, &ps);
    D3D11_INPUT_ELEMENT_DESC il[] = {
        { "POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0 },
        { "COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 8, D3D11_INPUT_PER_VERTEX_DATA, 0 },
    };
    ID3D11InputLayout *layout = nullptr;
    HRESULT hr = g_dev->CreateInputLayout(il, 2, vsb->GetBufferPointer(), vsb->GetBufferSize(), &layout);
    printf("CreateInputLayout hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr)) return 1;
    struct V { float x, y, r, g, b, a; };
    V verts[3] = { {-1, -1, 0.2f, 0.4f, 0.8f, 1}, { 3, -1, 0.2f, 0.4f, 0.8f, 1}, {-1, 3, 0.2f, 0.4f, 0.8f, 1} };
    D3D11_BUFFER_DESC bd = {};
    bd.ByteWidth = sizeof(verts); bd.Usage = D3D11_USAGE_IMMUTABLE;
    bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
    D3D11_SUBRESOURCE_DATA sd = { verts, 0, 0 };
    ID3D11Buffer *vb = nullptr;
    hr = g_dev->CreateBuffer(&bd, &sd, &vb);
    printf("CreateBuffer(VB) hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr)) return 1;
    unsigned short idx[3] = { 0, 1, 2 };
    D3D11_BUFFER_DESC ibd = {};
    ibd.ByteWidth = sizeof(idx); ibd.Usage = D3D11_USAGE_IMMUTABLE; ibd.BindFlags = D3D11_BIND_INDEX_BUFFER;
    D3D11_SUBRESOURCE_DATA isd = { idx, 0, 0 };
    ID3D11Buffer *ib = nullptr;
    hr = g_dev->CreateBuffer(&ibd, &isd, &ib);
    printf("CreateBuffer(IB) hr=%08lx\n", (unsigned long)hr);
    ID3D11Texture2D *rt = nullptr; ID3D11RenderTargetView *rtv = nullptr;
    if (!MakeRT(64, 64, &rt, &rtv)) return 1;
    D3D11_VIEWPORT vp = { 0, 0, 64, 64, 0, 1 };
    g_ctx->RSSetViewports(1, &vp);
    D3D11_RASTERIZER_DESC rd = {};
    rd.FillMode = D3D11_FILL_SOLID; rd.CullMode = D3D11_CULL_NONE; rd.DepthClipEnable = TRUE;
    ID3D11RasterizerState *rs = nullptr; g_dev->CreateRasterizerState(&rd, &rs); g_ctx->RSSetState(rs);
    D3D11_DEPTH_STENCIL_DESC dsd = {};
    dsd.DepthEnable = FALSE; dsd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
    dsd.DepthFunc = D3D11_COMPARISON_ALWAYS;
    dsd.FrontFace.StencilFunc = dsd.BackFace.StencilFunc = D3D11_COMPARISON_ALWAYS;
    dsd.FrontFace.StencilPassOp = dsd.FrontFace.StencilFailOp = dsd.FrontFace.StencilDepthFailOp = D3D11_STENCIL_OP_KEEP;
    dsd.BackFace = dsd.FrontFace;
    ID3D11DepthStencilState *dss = nullptr;
    g_dev->CreateDepthStencilState(&dsd, &dss);
    g_ctx->OMSetDepthStencilState(dss, 0);
    g_ctx->OMSetRenderTargets(1, &rtv, nullptr);
    g_ctx->IASetInputLayout(layout);
    UINT stride = sizeof(V), off = 0;
    g_ctx->IASetVertexBuffers(0, 1, &vb, &stride, &off);
    g_ctx->IASetIndexBuffer(ib, DXGI_FORMAT_R16_UINT, 0);
    g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    g_ctx->VSSetShader(vs, nullptr, 0);
    g_ctx->PSSetShader(ps, nullptr, 0);
    g_ctx->DrawIndexed(3, 0, 0);
    unsigned p0 = 0;
    if (!ReadPixel(rt, 32, 32, &p0)) return 1;
    unsigned expect = 0xffcc6633u; // B=0.8->cc, G=0.4->66, R=0.2->33, A=ff
    bool ok = CheckPixel("vb.drawindexed", p0, expect, 3);
    return ok ? 0 : 1;
}

static int TestDepth() {
    if (!CreateDevFL10()) return 1;
    ID3DBlob *vsb = nullptr, *psb = nullptr;
    if (FAILED(CompileShader(kFullTriVS, "main", "vs_4_0", &vsb))) return 2;
    if (FAILED(CompileShader(kConstPS, "main", "ps_4_0", &psb))) return 2;
    ID3D11VertexShader *vs = nullptr; ID3D11PixelShader *ps = nullptr;
    g_dev->CreateVertexShader(vsb->GetBufferPointer(), vsb->GetBufferSize(), nullptr, &vs);
    g_dev->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, &ps);
    const float c1[4] = { 1, 0, 0, 1 };
    const float c2[4] = { 0, 1, 0, 1 };
    const float c3[4] = { 0, 0, 1, 1 };
    ID3D11Buffer *cb = nullptr;
    if (!MakeCB(&cb, false, c1, 0.5f)) return 1;
    ID3D11Texture2D *rt = nullptr; ID3D11RenderTargetView *rtv = nullptr;
    if (!MakeRT(64, 64, &rt, &rtv)) return 1;
    D3D11_TEXTURE2D_DESC dd = {};
    dd.Width = 64; dd.Height = 64; dd.MipLevels = 1; dd.ArraySize = 1;
    dd.Format = DXGI_FORMAT_D24_UNORM_S8_UINT; dd.SampleDesc.Count = 1;
    dd.Usage = D3D11_USAGE_DEFAULT; dd.BindFlags = D3D11_BIND_DEPTH_STENCIL;
    ID3D11Texture2D *ds = nullptr;
    HRESULT hr = g_dev->CreateTexture2D(&dd, nullptr, &ds);
    printf("CreateTexture2D(depth) hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr)) return 1;
    ID3D11DepthStencilView *dsv = nullptr;
    hr = g_dev->CreateDepthStencilView(ds, nullptr, &dsv);
    printf("CreateDepthStencilView hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr)) return 1;
    D3D11_DEPTH_STENCIL_DESC dsd = {};
    dsd.DepthEnable = TRUE; dsd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
    dsd.DepthFunc = D3D11_COMPARISON_LESS;
    dsd.FrontFace.StencilFunc = dsd.BackFace.StencilFunc = D3D11_COMPARISON_ALWAYS;
    dsd.FrontFace.StencilPassOp = dsd.FrontFace.StencilFailOp = dsd.FrontFace.StencilDepthFailOp = D3D11_STENCIL_OP_KEEP;
    dsd.BackFace = dsd.FrontFace;
    ID3D11DepthStencilState *dss = nullptr;
    hr = g_dev->CreateDepthStencilState(&dsd, &dss);
    printf("CreateDepthStencilState(depth) hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr)) return 1;
    D3D11_VIEWPORT vp = { 0, 0, 64, 64, 0, 1 };
    g_ctx->RSSetViewports(1, &vp);
    D3D11_RASTERIZER_DESC rd = {};
    rd.FillMode = D3D11_FILL_SOLID; rd.CullMode = D3D11_CULL_NONE; rd.DepthClipEnable = TRUE;
    ID3D11RasterizerState *rs = nullptr; g_dev->CreateRasterizerState(&rd, &rs); g_ctx->RSSetState(rs);
    g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    g_ctx->OMSetRenderTargets(1, &rtv, dsv);
    g_ctx->OMSetDepthStencilState(dss, 0);
    g_ctx->VSSetShader(vs, nullptr, 0);
    g_ctx->PSSetShader(ps, nullptr, 0);
    g_ctx->VSSetConstantBuffers(0, 1, &cb);
    g_ctx->PSSetConstantBuffers(0, 1, &cb);
    const float clear[4] = { 0, 0, 0, 1 };
    g_ctx->ClearRenderTargetView(rtv, clear);
    g_ctx->ClearDepthStencilView(dsv, D3D11_CLEAR_DEPTH, 1.0f, 0);
    // draw red z=0.5 -> pass
    g_ctx->Draw(3, 0);
    unsigned pRed = 0;
    if (!ReadPixel(rt, 32, 32, &pRed)) return 1;
    bool ok = CheckPixel("depth.red(z=.5)", pRed, 0xff0000ffu);
    // draw green z=0.7 -> depth fail
    if (!UpdateCB(cb, false, c2, 0.7f)) return 1;
    g_ctx->Draw(3, 0);
    unsigned pGreen = 0;
    if (!ReadPixel(rt, 32, 32, &pGreen)) return 1;
    ok &= CheckPixel("depth.green(z=.7,fail)", pGreen, 0xff0000ffu);
    // draw blue z=0.25 -> pass
    if (!UpdateCB(cb, false, c3, 0.25f)) return 1;
    g_ctx->Draw(3, 0);
    unsigned pBlue = 0;
    if (!ReadPixel(rt, 32, 32, &pBlue)) return 1;
    ok &= CheckPixel("depth.blue(z=.25)", pBlue, 0xffff0000u);
    return ok ? 0 : 1;
}

static int TestBlend() {
    if (!CreateDevFL10()) return 1;
    ID3DBlob *vsb = nullptr, *psb = nullptr;
    if (FAILED(CompileShader(kFullTriVS, "main", "vs_4_0", &vsb))) return 2;
    if (FAILED(CompileShader(kConstPS, "main", "ps_4_0", &psb))) return 2;
    ID3D11VertexShader *vs = nullptr; ID3D11PixelShader *ps = nullptr;
    g_dev->CreateVertexShader(vsb->GetBufferPointer(), vsb->GetBufferSize(), nullptr, &vs);
    g_dev->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, &ps);
    const float c1[4] = { 1, 0, 0, 0.5f };
    ID3D11Buffer *cb = nullptr;
    if (!MakeCB(&cb, false, c1, 0.5f)) return 1;
    ID3D11Texture2D *rt = nullptr; ID3D11RenderTargetView *rtv = nullptr;
    if (!MakeRT(64, 64, &rt, &rtv)) return 1;
    D3D11_BLEND_DESC bd = {};
    bd.RenderTarget[0].BlendEnable = TRUE;
    bd.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
    bd.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    bd.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
    bd.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
    bd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ZERO;
    bd.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    ID3D11BlendState *bs = nullptr;
    HRESULT hr = g_dev->CreateBlendState(&bd, &bs);
    printf("CreateBlendState hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr)) return 1;
    D3D11_DEPTH_STENCIL_DESC dsd = {};
    dsd.DepthEnable = FALSE; dsd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
    dsd.DepthFunc = D3D11_COMPARISON_ALWAYS;
    dsd.FrontFace.StencilFunc = dsd.BackFace.StencilFunc = D3D11_COMPARISON_ALWAYS;
    dsd.FrontFace.StencilPassOp = dsd.FrontFace.StencilFailOp = dsd.FrontFace.StencilDepthFailOp = D3D11_STENCIL_OP_KEEP;
    dsd.BackFace = dsd.FrontFace;
    ID3D11DepthStencilState *dss = nullptr;
    g_dev->CreateDepthStencilState(&dsd, &dss);
    D3D11_VIEWPORT vp = { 0, 0, 64, 64, 0, 1 };
    g_ctx->RSSetViewports(1, &vp);
    D3D11_RASTERIZER_DESC rd = {};
    rd.FillMode = D3D11_FILL_SOLID; rd.CullMode = D3D11_CULL_NONE; rd.DepthClipEnable = TRUE;
    ID3D11RasterizerState *rs = nullptr; g_dev->CreateRasterizerState(&rd, &rs); g_ctx->RSSetState(rs);
    const float clear[4] = { 0, 0, 0, 1 };
    g_ctx->ClearRenderTargetView(rtv, clear);
    g_ctx->OMSetRenderTargets(1, &rtv, nullptr);
    g_ctx->OMSetDepthStencilState(dss, 0);
    g_ctx->OMSetBlendState(bs, nullptr, 0xffffffff);
    g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    g_ctx->VSSetShader(vs, nullptr, 0);
    g_ctx->PSSetShader(ps, nullptr, 0);
    g_ctx->VSSetConstantBuffers(0, 1, &cb);
    g_ctx->PSSetConstantBuffers(0, 1, &cb);
    g_ctx->Draw(3, 0);
    unsigned p0 = 0;
    if (!ReadPixel(rt, 32, 32, &p0)) return 1;
    bool ok = CheckPixel("blend.50%red_over_black", p0, 0x80000080u, 3);
    return ok ? 0 : 1;
}

static int TestMSAA() {
    if (!CreateDevFL10()) return 1;
    UINT q2 = 0, q4 = 0, q8 = 0;
    HRESULT hr2 = g_dev->CheckMultisampleQualityLevels(DXGI_FORMAT_R8G8B8A8_UNORM, 2, &q2);
    HRESULT hr4 = g_dev->CheckMultisampleQualityLevels(DXGI_FORMAT_R8G8B8A8_UNORM, 4, &q4);
    HRESULT hr8 = g_dev->CheckMultisampleQualityLevels(DXGI_FORMAT_R8G8B8A8_UNORM, 8, &q8);
    printf("MSAA quality: 2x hr=%08lx q=%u, 4x hr=%08lx q=%u, 8x hr=%08lx q=%u\n",
           (unsigned long)hr2, q2, (unsigned long)hr4, q4, (unsigned long)hr8, q8);
    UINT count = q4 ? 4 : (q2 ? 2 : 0);
    if (!count) { printf("msaa: no MSAA supported -> SKIP/PASS\n"); return 0; }
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = 64; td.Height = 64; td.MipLevels = 1; td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM; td.SampleDesc.Count = count; td.SampleDesc.Quality = 0;
    td.Usage = D3D11_USAGE_DEFAULT; td.BindFlags = D3D11_BIND_RENDER_TARGET;
    ID3D11Texture2D *ms = nullptr;
    HRESULT hr = g_dev->CreateTexture2D(&td, nullptr, &ms);
    printf("CreateTexture2D(MSAA %ux) hr=%08lx\n", count, (unsigned long)hr);
    if (FAILED(hr)) return 1;
    ID3D11RenderTargetView *msrtv = nullptr;
    hr = g_dev->CreateRenderTargetView(ms, nullptr, &msrtv);
    if (FAILED(hr)) { printf("CreateRTV(MSAA) hr=%08lx\n", (unsigned long)hr); return 1; }
    ID3D11Texture2D *res = nullptr; ID3D11RenderTargetView *resrtv = nullptr;
    if (!MakeRT(64, 64, &res, &resrtv)) return 1;
    const float c[4] = { 1.0f, 0.5f, 0.25f, 1.0f };
    g_ctx->ClearRenderTargetView(msrtv, c);
    g_ctx->ResolveSubresource(res, 0, ms, 0, DXGI_FORMAT_R8G8B8A8_UNORM);
    unsigned p0 = 0;
    if (!ReadPixel(res, 32, 32, &p0)) return 1;
    bool ok = CheckPixel("msaa.clear+resolve", p0, 0xff4080ffu);
    return ok ? 0 : 1;
}

static int TestMRT() {
    if (!CreateDevFL10()) return 1;
    static const char *vsSrc =
        "struct Out { float4 pos : SV_Position; };\n"
        "Out main(uint id : SV_VertexID) {\n"
        "  float2 p = float2((id << 1) & 2, id & 2);\n"
        "  Out o; o.pos = float4(p * float2(2, -2) + float2(-1, 1), 0.5, 1); return o;\n"
        "}\n";
    static const char *psSrc =
        "struct PSOut { float4 c0 : SV_Target0; float4 c1 : SV_Target1; };\n"
        "PSOut main() { PSOut o; o.c0 = float4(1, 0.5, 0.25, 1); o.c1 = float4(0, 1, 0, 1); return o; }\n";
    ID3DBlob *vsb = nullptr, *psb = nullptr;
    if (FAILED(CompileShader(vsSrc, "main", "vs_4_0", &vsb))) return 2;
    if (FAILED(CompileShader(psSrc, "main", "ps_4_0", &psb))) return 2;
    ID3D11VertexShader *vs = nullptr; ID3D11PixelShader *ps = nullptr;
    g_dev->CreateVertexShader(vsb->GetBufferPointer(), vsb->GetBufferSize(), nullptr, &vs);
    HRESULT hr = g_dev->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, &ps);
    printf("CreatePS(MRT) hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr)) return 1;
    ID3D11Texture2D *rt0 = nullptr, *rt1 = nullptr;
    ID3D11RenderTargetView *rtv0 = nullptr, *rtv1 = nullptr;
    if (!MakeRT(64, 64, &rt0, &rtv0)) return 1;
    if (!MakeRT(64, 64, &rt1, &rtv1)) return 1;
    D3D11_VIEWPORT vp = { 0, 0, 64, 64, 0, 1 };
    g_ctx->RSSetViewports(1, &vp);
    D3D11_RASTERIZER_DESC rd = {};
    rd.FillMode = D3D11_FILL_SOLID; rd.CullMode = D3D11_CULL_NONE; rd.DepthClipEnable = TRUE;
    ID3D11RasterizerState *rs = nullptr; g_dev->CreateRasterizerState(&rd, &rs); g_ctx->RSSetState(rs);
    D3D11_DEPTH_STENCIL_DESC dsd = {};
    dsd.DepthEnable = FALSE; dsd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
    dsd.DepthFunc = D3D11_COMPARISON_ALWAYS;
    dsd.FrontFace.StencilFunc = dsd.BackFace.StencilFunc = D3D11_COMPARISON_ALWAYS;
    dsd.FrontFace.StencilPassOp = dsd.FrontFace.StencilFailOp = dsd.FrontFace.StencilDepthFailOp = D3D11_STENCIL_OP_KEEP;
    dsd.BackFace = dsd.FrontFace;
    ID3D11DepthStencilState *dss = nullptr;
    g_dev->CreateDepthStencilState(&dsd, &dss);
    g_ctx->OMSetDepthStencilState(dss, 0);
    g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ID3D11RenderTargetView *rtvs[2] = { rtv0, rtv1 };
    g_ctx->OMSetRenderTargets(2, rtvs, nullptr);
    g_ctx->VSSetShader(vs, nullptr, 0);
    g_ctx->PSSetShader(ps, nullptr, 0);
    g_ctx->Draw(3, 0);
    unsigned p0 = 0, p1 = 0;
    if (!ReadPixel(rt0, 32, 32, &p0) || !ReadPixel(rt1, 32, 32, &p1)) return 1;
    bool ok = CheckPixel("mrt.rt0(orange)", p0, 0xff4080ffu) & CheckPixel("mrt.rt1(green)", p1, 0xff00ff00u);
    return ok ? 0 : 1;
}

static int TestCS() {
    if (!CreateDevFL10()) return 1;
    static const char *csSrc =
        "StructuredBuffer<uint> inb : register(t0);\n"
        "RWStructuredBuffer<uint> outb : register(u0);\n"
        "[numthreads(4,1,1)]\n"
        "void main(uint3 id : SV_DispatchThreadID) { outb[id.x] = inb[id.x] * 2 + 1; }\n";
    ID3DBlob *csb = nullptr;
    HRESULT hr = CompileShader(csSrc, "main", "cs_4_0", &csb);
    if (FAILED(hr)) return 2;
    ID3D11ComputeShader *cs = nullptr;
    hr = g_dev->CreateComputeShader(csb->GetBufferPointer(), csb->GetBufferSize(), nullptr, &cs);
    printf("CreateComputeShader(cs_4_0) hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr)) return 1;
    unsigned inData[4] = { 1, 2, 3, 4 };
    D3D11_BUFFER_DESC ibd = {};
    ibd.ByteWidth = 16; ibd.Usage = D3D11_USAGE_IMMUTABLE;
    ibd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    ibd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
    ibd.StructureByteStride = 4;
    D3D11_SUBRESOURCE_DATA isd = { inData, 0, 0 };
    ID3D11Buffer *inBuf = nullptr;
    hr = g_dev->CreateBuffer(&ibd, &isd, &inBuf);
    printf("CreateBuffer(in) hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr)) return 1;
    D3D11_BUFFER_DESC obd = {};
    obd.ByteWidth = 16; obd.Usage = D3D11_USAGE_DEFAULT;
    obd.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
    obd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
    obd.StructureByteStride = 4;
    ID3D11Buffer *outBuf = nullptr;
    hr = g_dev->CreateBuffer(&obd, nullptr, &outBuf);
    printf("CreateBuffer(out) hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr)) return 1;
    D3D11_BUFFER_DESC sbd = {};
    sbd.ByteWidth = 16; sbd.Usage = D3D11_USAGE_STAGING;
    sbd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    sbd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
    sbd.StructureByteStride = 4;
    ID3D11Buffer *stg = nullptr;
    hr = g_dev->CreateBuffer(&sbd, nullptr, &stg);
    if (FAILED(hr)) { printf("CreateBuffer(stg) hr=%08lx\n", (unsigned long)hr); return 1; }
    D3D11_SHADER_RESOURCE_VIEW_DESC srvd = {};
    srvd.Format = DXGI_FORMAT_UNKNOWN;
    srvd.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
    srvd.Buffer.NumElements = 4;
    ID3D11ShaderResourceView *srv = nullptr;
    hr = g_dev->CreateShaderResourceView(inBuf, &srvd, &srv);
    if (FAILED(hr)) { printf("CreateSRV(buf) hr=%08lx\n", (unsigned long)hr); return 1; }
    D3D11_UNORDERED_ACCESS_VIEW_DESC uavd = {};
    uavd.Format = DXGI_FORMAT_UNKNOWN;
    uavd.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
    uavd.Buffer.NumElements = 4;
    ID3D11UnorderedAccessView *uav = nullptr;
    hr = g_dev->CreateUnorderedAccessView(outBuf, &uavd, &uav);
    printf("CreateUAV(buf) hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr)) return 1;
    g_ctx->CSSetShader(cs, nullptr, 0);
    g_ctx->CSSetShaderResources(0, 1, &srv);
    g_ctx->CSSetUnorderedAccessViews(0, 1, &uav, nullptr);
    g_ctx->Dispatch(1, 1, 1);
    ID3D11UnorderedAccessView *nullUAV = nullptr;
    g_ctx->CSSetUnorderedAccessViews(0, 1, &nullUAV, nullptr);
    g_ctx->CopyResource(stg, outBuf);
    g_ctx->Flush();
    D3D11_MAPPED_SUBRESOURCE m;
    hr = g_ctx->Map(stg, 0, D3D11_MAP_READ, 0, &m);
    if (FAILED(hr)) { printf("Map(stg) hr=%08lx\n", (unsigned long)hr); return 1; }
    unsigned *res = (unsigned *)m.pData;
    printf("cs result: %u %u %u %u (expect 3 5 7 9)\n", res[0], res[1], res[2], res[3]);
    bool ok = res[0] == 3 && res[1] == 5 && res[2] == 7 && res[3] == 9;
    g_ctx->Unmap(stg, 0);
    printf("cs.compute -> %s\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}

int main(int argc, char **argv) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    const char *t = Arg(argc, argv);
    if (!*t) {
        printf("usage: d3dprobe7 <adapter|format|tex|uv|uvbad|texfix|tex2|texload|texload2|texlv|texpos|cbu|cbmap|vb|depth|blend|msaa|mrt|cs|disasm>\n");
        return 2;
    }
    if (!PickAdapter()) return 2;
    int rc = 2;
    if (!strcmp(t, "adapter")) rc = TestAdapter();
    else if (!strcmp(t, "format")) rc = TestFormat();
    else if (!strcmp(t, "tex")) rc = TestTex();
    else if (!strcmp(t, "cbu")) rc = TestCB(false);
    else if (!strcmp(t, "cbmap")) rc = TestCB(true);
    else if (!strcmp(t, "vb")) rc = TestVB();
    else if (!strcmp(t, "depth")) rc = TestDepth();
    else if (!strcmp(t, "blend")) rc = TestBlend();
    else if (!strcmp(t, "msaa")) rc = TestMSAA();
    else if (!strcmp(t, "mrt")) rc = TestMRT();
    else if (!strcmp(t, "cs")) rc = TestCS();
    else if (!strcmp(t, "uv")) rc = TestUV(true);
    else if (!strcmp(t, "uvfix")) rc = TestUV(true);
    else if (!strcmp(t, "uvbad")) rc = TestUV(false);
    else if (!strcmp(t, "texfix")) rc = TestTexVariant(5);
    else if (!strcmp(t, "tex2")) rc = TestTexVariant(0);
    else if (!strcmp(t, "texload")) rc = TestTexVariant(1);
    else if (!strcmp(t, "texload2")) rc = TestTexVariant(2);
    else if (!strcmp(t, "texlv")) rc = TestTexVariant(3);
    else if (!strcmp(t, "texpos")) rc = TestTexVariant(4);
    else if (!strcmp(t, "disasm")) rc = TestDisasm();
    else if (!strcmp(t, "bc7")) rc = TestBC7();
    else if (!strcmp(t, "fmt2")) rc = TestFmt2();
    else { printf("unknown test %s\n", t); rc = 2; }
    printf("TEST %s rc=%d\n", t, rc);
    return rc;
}
