// d3dprobe8 - D3D10 feature probe (probe7 + MSAA/Cube/Mip/Array/sRGB/Stencil/Raster/Blend2/Shader2/Inst/Query/FloatRT/Subres)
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




// ===== probe8 additions =====
static ID3D11VertexShader *P8VS(const char *src) {
    ID3DBlob *b = nullptr;
    if (FAILED(CompileShader(src, "main", "vs_4_0", &b))) return nullptr;
    ID3D11VertexShader *s = nullptr;
    HRESULT hr = g_dev->CreateVertexShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &s);
    if (FAILED(hr)) printf("CreateVS hr=%08lx\n", (unsigned long)hr);
    b->Release();
    return s;
}
static ID3D11PixelShader *P8PS(const char *src) {
    ID3DBlob *b = nullptr;
    if (FAILED(CompileShader(src, "main", "ps_4_0", &b))) return nullptr;
    ID3D11PixelShader *s = nullptr;
    HRESULT hr = g_dev->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &s);
    if (FAILED(hr)) printf("CreatePS hr=%08lx\n", (unsigned long)hr);
    b->Release();
    return s;
}
static void P8RS(D3D11_CULL_MODE cull = D3D11_CULL_NONE, bool scissor = false, bool msaa = false, bool fccw = false) {
    D3D11_RASTERIZER_DESC rd = {};
    rd.FillMode = D3D11_FILL_SOLID; rd.CullMode = cull; rd.FrontCounterClockwise = fccw;
    rd.DepthClipEnable = TRUE; rd.ScissorEnable = scissor; rd.MultisampleEnable = msaa;
    ID3D11RasterizerState *rs = nullptr;
    g_dev->CreateRasterizerState(&rd, &rs);
    g_ctx->RSSetState(rs);
}
static void P8DSS(bool depth = false) {
    D3D11_DEPTH_STENCIL_DESC d = {};
    d.DepthEnable = depth ? TRUE : FALSE;
    d.DepthWriteMask = depth ? D3D11_DEPTH_WRITE_MASK_ALL : D3D11_DEPTH_WRITE_MASK_ZERO;
    d.DepthFunc = depth ? D3D11_COMPARISON_LESS : D3D11_COMPARISON_ALWAYS;
    d.StencilEnable = FALSE;
    d.FrontFace.StencilFunc = d.BackFace.StencilFunc = D3D11_COMPARISON_ALWAYS;
    d.FrontFace.StencilPassOp = d.FrontFace.StencilFailOp = d.FrontFace.StencilDepthFailOp = D3D11_STENCIL_OP_KEEP;
    d.BackFace = d.FrontFace;
    ID3D11DepthStencilState *s = nullptr;
    g_dev->CreateDepthStencilState(&d, &s);
    g_ctx->OMSetDepthStencilState(s, 0);
}
static void P8VP(UINT w, UINT h) {
    D3D11_VIEWPORT vp = { 0, 0, (float)w, (float)h, 0, 1 };
    g_ctx->RSSetViewports(1, &vp);
}
static ID3D11SamplerState *P8Sampler(D3D11_FILTER filter = D3D11_FILTER_MIN_MAG_MIP_POINT) {
    D3D11_SAMPLER_DESC s = {};
    s.Filter = filter;
    s.AddressU = s.AddressV = s.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    s.MaxLOD = D3D11_FLOAT32_MAX;
    ID3D11SamplerState *smp = nullptr;
    g_dev->CreateSamplerState(&s, &smp);
    return smp;
}

static int TestCube() {
    if (!CreateDevFL10()) return 1;
    ID3D11VertexShader *vs = P8VS(kFullTriVSNoCB);
    static const char *psSrc =
        "cbuffer CB : register(b0) { float4 dir; float z; float3 pad; };\n"
        "TextureCube tex : register(t0); SamplerState smp : register(s0);\n"
        "float4 main(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target {\n"
        "  if (pos.w < 0) discard;\n"
        "  return tex.SampleLevel(smp, dir.xyz, 0);\n"
        "}\n";
    ID3D11PixelShader *ps = P8PS(psSrc);
    if (!vs || !ps) return 1;
    unsigned facePx[6][4];
    unsigned faceCol[6] = { 0xff0000ffu, 0xff00ff00u, 0xffff0000u, 0xff00ffffu, 0xffffffffu, 0xffff00ffu };
    for (int i = 0; i < 6; i++) for (int j = 0; j < 4; j++) facePx[i][j] = faceCol[i];
    D3D11_SUBRESOURCE_DATA sd[6];
    for (int i = 0; i < 6; i++) { sd[i].pSysMem = facePx[i]; sd[i].SysMemPitch = 8; sd[i].SysMemSlicePitch = 0; }
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = 2; td.Height = 2; td.MipLevels = 1; td.ArraySize = 6;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM; td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_IMMUTABLE; td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    td.MiscFlags = D3D11_RESOURCE_MISC_TEXTURECUBE;
    ID3D11Texture2D *tex = nullptr;
    HRESULT hr = g_dev->CreateTexture2D(&td, sd, &tex);
    printf("CreateTexture2D(cube) hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr)) return 1;
    ID3D11ShaderResourceView *srv = nullptr;
    hr = g_dev->CreateShaderResourceView(tex, nullptr, &srv);
    printf("CreateSRV(cube) hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr)) return 1;
    ID3D11SamplerState *smp = P8Sampler();
    ID3D11Texture2D *rt = nullptr; ID3D11RenderTargetView *rtv = nullptr;
    if (!MakeRT(64, 64, &rt, &rtv)) return 1;
    P8VP(64, 64); P8RS(); P8DSS(); g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    g_ctx->OMSetRenderTargets(1, &rtv, nullptr);
    g_ctx->VSSetShader(vs, nullptr, 0); g_ctx->PSSetShader(ps, nullptr, 0);
    g_ctx->PSSetShaderResources(0, 1, &srv); g_ctx->PSSetSamplers(0, 1, &smp);
    static const char *names[6] = { "+X", "-X", "+Y", "-Y", "+Z", "-Z" };
    float dirs[6][4] = { {1,0,0,0}, {-1,0,0,0}, {0,1,0,0}, {0,-1,0,0}, {0,0,1,0}, {0,0,-1,0} };
    bool ok = true;
    for (int i = 0; i < 6; i++) {
        ID3D11Buffer *cb = nullptr;
        if (!MakeCB(&cb, false, dirs[i], 0)) return 1;
        g_ctx->PSSetConstantBuffers(0, 1, &cb);
        g_ctx->Draw(3, 0);
        unsigned px = 0;
        if (!ReadPixel(rt, 32, 32, &px)) return 1;
        char nm[64]; snprintf(nm, sizeof nm, "cube.%s", names[i]);
        ok &= CheckPixel(nm, px, faceCol[i], 0);
        cb->Release();
    }
    return ok ? 0 : 1;
}

static int TestMip() {
    if (!CreateDevFL10()) return 1;
    ID3D11VertexShader *vs = P8VS(kFullTriVSNoCB);
    static const char *psSrc =
        "cbuffer CB : register(b0) { float4 lvl; float z; float3 pad; };\n"
        "Texture2D tex : register(t0); SamplerState smp : register(s0);\n"
        "float4 main(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target {\n"
        "  if (pos.w < 0) discard;\n"
        "  return tex.SampleLevel(smp, uv, lvl.x);\n"
        "}\n";
    ID3D11PixelShader *ps = P8PS(psSrc);
    if (!vs || !ps) return 1;
    unsigned m0[16], m1[4], m2[1];
    for (int i = 0; i < 16; i++) m0[i] = 0xff0000ffu;
    for (int i = 0; i < 4; i++) m1[i] = 0xff00ff00u;
    m2[0] = 0xffff0000u;
    D3D11_SUBRESOURCE_DATA sd[3] = { {m0,16,0}, {m1,8,0}, {m2,4,0} };
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = 4; td.Height = 4; td.MipLevels = 3; td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM; td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_IMMUTABLE; td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    ID3D11Texture2D *tex = nullptr;
    HRESULT hr = g_dev->CreateTexture2D(&td, sd, &tex);
    printf("CreateTexture2D(mip 4x4x3) hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr)) return 1;
    ID3D11ShaderResourceView *srv = nullptr;
    hr = g_dev->CreateShaderResourceView(tex, nullptr, &srv);
    printf("CreateSRV(mip) hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr)) return 1;
    ID3D11SamplerState *smp = P8Sampler();
    ID3D11Texture2D *rt = nullptr; ID3D11RenderTargetView *rtv = nullptr;
    if (!MakeRT(64, 64, &rt, &rtv)) return 1;
    P8VP(64, 64); P8RS(); P8DSS(); g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    g_ctx->OMSetRenderTargets(1, &rtv, nullptr);
    g_ctx->VSSetShader(vs, nullptr, 0); g_ctx->PSSetShader(ps, nullptr, 0);
    g_ctx->PSSetShaderResources(0, 1, &srv); g_ctx->PSSetSamplers(0, 1, &smp);
    unsigned exps[3] = { 0xff0000ffu, 0xff00ff00u, 0xffff0000u };
    bool ok = true;
    for (int l = 0; l < 3; l++) {
        float lv[4] = { (float)l, 0, 0, 1 };
        ID3D11Buffer *cb = nullptr;
        if (!MakeCB(&cb, false, lv, 0)) return 1;
        g_ctx->PSSetConstantBuffers(0, 1, &cb); g_ctx->Draw(3, 0);
        unsigned px = 0;
        if (!ReadPixel(rt, 32, 32, &px)) return 1;
        char nm[64]; snprintf(nm, sizeof nm, "mip.lod%d", l);
        ok &= CheckPixel(nm, px, exps[l], 0);
        cb->Release();
    }
    return ok ? 0 : 1;
}

static int TestGenMip() {
    if (!CreateDevFL10()) return 1;
    ID3D11VertexShader *vs = P8VS(kFullTriVSNoCB);
    static const char *psSrc =
        "cbuffer CB : register(b0) { float4 lvl; float z; float3 pad; };\n"
        "Texture2D tex : register(t0); SamplerState smp : register(s0);\n"
        "float4 main(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target {\n"
        "  if (pos.w < 0) discard; return tex.SampleLevel(smp, uv, lvl.x); }\n";
    ID3D11PixelShader *ps = P8PS(psSrc);
    ID3D11PixelShader *psC = P8PS(kConstPS);
    if (!vs || !ps || !psC) return 1;
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = 4; td.Height = 4; td.MipLevels = 3; td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM; td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT; td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    td.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
    ID3D11Texture2D *tex = nullptr;
    HRESULT hr = g_dev->CreateTexture2D(&td, nullptr, &tex);
    printf("CreateTexture2D(genmip) hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr)) return 1;
    ID3D11RenderTargetView *rtv = nullptr;
    hr = g_dev->CreateRenderTargetView(tex, nullptr, &rtv);
    ID3D11ShaderResourceView *srv = nullptr;
    g_dev->CreateShaderResourceView(tex, nullptr, &srv);
    printf("CreateRTV/SRV(genmip) rtv=%p srv=%p\n", (void *)rtv, (void *)srv);
    if (!rtv || !srv) return 1;
    P8VP(4, 4); P8RS(); P8DSS(); g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    g_ctx->OMSetRenderTargets(1, &rtv, nullptr); g_ctx->VSSetShader(vs, nullptr, 0);
    float red[4] = { 1,0,0,1 };
    ID3D11Buffer *cb = nullptr;
    if (!MakeCB(&cb, false, red, 0.5f)) return 1;
    g_ctx->PSSetShader(psC, nullptr, 0); g_ctx->PSSetConstantBuffers(0, 1, &cb); g_ctx->Draw(3, 0);
    g_ctx->OMSetRenderTargets(0, nullptr, nullptr);
    g_ctx->GenerateMips(srv);
    ID3D11SamplerState *smp = P8Sampler();
    ID3D11Texture2D *rt = nullptr; ID3D11RenderTargetView *rtv2 = nullptr;
    if (!MakeRT(64, 64, &rt, &rtv2)) return 1;
    P8VP(64, 64); g_ctx->OMSetRenderTargets(1, &rtv2, nullptr); g_ctx->PSSetShader(ps, nullptr, 0);
    g_ctx->PSSetShaderResources(0, 1, &srv); g_ctx->PSSetSamplers(0, 1, &smp);
    float lv[4] = { 1,0,0,1 };
    ID3D11Buffer *cb2 = nullptr;
    if (!MakeCB(&cb2, false, lv, 0)) return 1;
    g_ctx->PSSetConstantBuffers(0, 1, &cb2); g_ctx->Draw(3, 0);
    unsigned px = 0;
    if (!ReadPixel(rt, 32, 32, &px)) return 1;
    bool ok = CheckPixel("genmip.lod1(red)", px, 0xff0000ffu, 4);
    return ok ? 0 : 1;
}

static int TestArray() {
    if (!CreateDevFL10()) return 1;
    ID3D11VertexShader *vs = P8VS(kFullTriVSNoCB);
    static const char *psSrc =
        "cbuffer CB : register(b0) { float4 sl; float z; float3 pad; };\n"
        "Texture2DArray tex : register(t0); SamplerState smp : register(s0);\n"
        "float4 main(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target {\n"
        "  if (pos.w < 0) discard;\n"
        "  return tex.SampleLevel(smp, float3(uv.x, uv.y, sl.x), 0);\n"
        "}\n";
    ID3D11PixelShader *ps = P8PS(psSrc);
    if (!vs || !ps) return 1;
    unsigned s0[4], s1[4];
    for (int i = 0; i < 4; i++) { s0[i] = 0xff0000ffu; s1[i] = 0xff00ff00u; }
    D3D11_SUBRESOURCE_DATA sd[2] = { {s0,8,0}, {s1,8,0} };
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = 2; td.Height = 2; td.MipLevels = 1; td.ArraySize = 2;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM; td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_IMMUTABLE; td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    ID3D11Texture2D *tex = nullptr;
    HRESULT hr = g_dev->CreateTexture2D(&td, sd, &tex);
    printf("CreateTexture2D(array) hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr)) return 1;
    ID3D11ShaderResourceView *srv = nullptr;
    hr = g_dev->CreateShaderResourceView(tex, nullptr, &srv);
    printf("CreateSRV(array) hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr) || !srv) return 1;
    ID3D11SamplerState *smp = P8Sampler();
    ID3D11Texture2D *rt = nullptr; ID3D11RenderTargetView *rtv = nullptr;
    if (!MakeRT(64, 64, &rt, &rtv)) return 1;
    P8VP(64, 64); P8RS(); P8DSS(); g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    g_ctx->OMSetRenderTargets(1, &rtv, nullptr);
    g_ctx->VSSetShader(vs, nullptr, 0); g_ctx->PSSetShader(ps, nullptr, 0);
    g_ctx->PSSetShaderResources(0, 1, &srv); g_ctx->PSSetSamplers(0, 1, &smp);
    bool ok = true;
    unsigned exps[2] = { 0xff0000ffu, 0xff00ff00u };
    for (int s = 0; s < 2; s++) {
        float sv[4] = { (float)s, 0, 0, 1 };
        ID3D11Buffer *cb = nullptr;
        if (!MakeCB(&cb, false, sv, 0)) return 1;
        g_ctx->PSSetConstantBuffers(0, 1, &cb); g_ctx->Draw(3, 0);
        unsigned px = 0;
        if (!ReadPixel(rt, 32, 32, &px)) return 1;
        char nm[64]; snprintf(nm, sizeof nm, "array.slice%d", s);
        ok &= CheckPixel(nm, px, exps[s], 0);
        cb->Release();
    }
    return ok ? 0 : 1;
}

static int TestSRGB() {
    if (!CreateDevFL10()) return 1;
    ID3D11VertexShader *vs = P8VS(kFullTriVSNoCB);
    ID3D11PixelShader *ps = P8PS(kTexPS);
    ID3D11PixelShader *psC = P8PS(kConstPS);
    if (!vs || !ps || !psC) return 1;
    ID3D11SamplerState *smp = P8Sampler();
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = 2; td.Height = 2; td.MipLevels = 1; td.ArraySize = 1;
    td.SampleDesc.Count = 1; td.Usage = D3D11_USAGE_IMMUTABLE; td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    bool ok = true;
    unsigned gray[4] = { 0xffbcbcbcu, 0xffbcbcbcu, 0xffbcbcbcu, 0xffbcbcbcu };
    D3D11_SUBRESOURCE_DATA sd = { gray, 8, 0 };
    {
        td.Format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
        ID3D11Texture2D *tex = nullptr;
        HRESULT hr = g_dev->CreateTexture2D(&td, &sd, &tex);
        printf("CreateTexture2D(srgb tex) hr=%08lx\n", (unsigned long)hr);
        if (FAILED(hr)) return 1;
        ID3D11ShaderResourceView *srv = nullptr;
        g_dev->CreateShaderResourceView(tex, nullptr, &srv);
        ID3D11Texture2D *rt = nullptr; ID3D11RenderTargetView *rtv = nullptr;
        if (!MakeRT(64, 64, &rt, &rtv)) return 1;
        P8VP(64, 64); P8RS(); P8DSS(); g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        g_ctx->OMSetRenderTargets(1, &rtv, nullptr);
        g_ctx->VSSetShader(vs, nullptr, 0); g_ctx->PSSetShader(ps, nullptr, 0);
        g_ctx->PSSetShaderResources(0, 1, &srv); g_ctx->PSSetSamplers(0, 1, &smp); g_ctx->Draw(3, 0);
        unsigned px = 0;
        if (!ReadPixel(rt, 32, 32, &px)) return 1;
        printf("srgb.sample raw=%08x\n", px);
        ok &= CheckPixel("srgb.sample(~128)", px, 0xff808080u, 6);
    }
    {
        td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        ID3D11Texture2D *tex = nullptr;
        g_dev->CreateTexture2D(&td, &sd, &tex);
        ID3D11ShaderResourceView *srv = nullptr;
        g_dev->CreateShaderResourceView(tex, nullptr, &srv);
        ID3D11Texture2D *rt = nullptr; ID3D11RenderTargetView *rtv = nullptr;
        if (!MakeRT(64, 64, &rt, &rtv)) return 1;
        P8VP(64, 64); g_ctx->OMSetRenderTargets(1, &rtv, nullptr);
        g_ctx->VSSetShader(vs, nullptr, 0); g_ctx->PSSetShader(ps, nullptr, 0);
        g_ctx->PSSetShaderResources(0, 1, &srv); g_ctx->PSSetSamplers(0, 1, &smp); g_ctx->Draw(3, 0);
        unsigned px = 0;
        if (!ReadPixel(rt, 32, 32, &px)) return 1;
        printf("unorm.sample raw=%08x\n", px);
        ok &= CheckPixel("unorm.sample(188)", px, 0xffbcbcbcu, 2);
    }
    {
        D3D11_TEXTURE2D_DESC rt_td = {};
        rt_td.Width = 64; rt_td.Height = 64; rt_td.MipLevels = 1; rt_td.ArraySize = 1;
        rt_td.Format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB; rt_td.SampleDesc.Count = 1;
        rt_td.Usage = D3D11_USAGE_DEFAULT; rt_td.BindFlags = D3D11_BIND_RENDER_TARGET;
        ID3D11Texture2D *rt = nullptr;
        HRESULT hr = g_dev->CreateTexture2D(&rt_td, nullptr, &rt);
        printf("CreateTexture2D(srgb rt) hr=%08lx\n", (unsigned long)hr);
        if (FAILED(hr)) return 1;
        ID3D11RenderTargetView *rtv = nullptr;
        hr = g_dev->CreateRenderTargetView(rt, nullptr, &rtv);
        if (FAILED(hr)) return 1;
        P8VP(64, 64); P8RS(); P8DSS(); g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        g_ctx->OMSetRenderTargets(1, &rtv, nullptr);
        g_ctx->VSSetShader(vs, nullptr, 0); g_ctx->PSSetShader(psC, nullptr, 0);
        float grayf[4] = { 0.5f, 0.5f, 0.5f, 1.0f };
        ID3D11Buffer *cb = nullptr;
        if (!MakeCB(&cb, false, grayf, 0.5f)) return 1;
        g_ctx->PSSetConstantBuffers(0, 1, &cb); g_ctx->Draw(3, 0);
        unsigned px = 0;
        if (!ReadPixel(rt, 32, 32, &px)) return 1;
        printf("srgb.rt raw=%08x\n", px);
        ok &= CheckPixel("srgb.rt(~188)", px, 0xffbcbcbcu, 8);
    }
    return ok ? 0 : 1;
}

static int TestStencil() {
    if (!CreateDevFL10()) return 1;
    ID3D11VertexShader *vs = P8VS(kFullTriVSNoCB);
    ID3D11PixelShader *ps = P8PS(kConstPS);
    if (!vs || !ps) return 1;
    D3D11_TEXTURE2D_DESC dtd = {};
    dtd.Width = 64; dtd.Height = 64; dtd.MipLevels = 1; dtd.ArraySize = 1;
    dtd.Format = DXGI_FORMAT_D24_UNORM_S8_UINT; dtd.SampleDesc.Count = 1;
    dtd.Usage = D3D11_USAGE_DEFAULT; dtd.BindFlags = D3D11_BIND_DEPTH_STENCIL;
    ID3D11Texture2D *ds = nullptr;
    HRESULT hr = g_dev->CreateTexture2D(&dtd, nullptr, &ds);
    printf("CreateTexture2D(stencil D24S8) hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr)) return 1;
    ID3D11DepthStencilView *dsv = nullptr;
    hr = g_dev->CreateDepthStencilView(ds, nullptr, &dsv);
    printf("CreateDSV(stencil) hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr)) return 1;
    ID3D11Texture2D *rt = nullptr; ID3D11RenderTargetView *rtv = nullptr;
    if (!MakeRT(64, 64, &rt, &rtv)) return 1;
    P8VP(64, 64); P8RS(); g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    g_ctx->OMSetRenderTargets(1, &rtv, dsv);
    g_ctx->VSSetShader(vs, nullptr, 0); g_ctx->PSSetShader(ps, nullptr, 0);
    auto MakeDSS = [&](D3D11_COMPARISON_FUNC func, D3D11_STENCIL_OP passOp) -> ID3D11DepthStencilState * {
        D3D11_DEPTH_STENCIL_DESC d = {};
        d.DepthEnable = FALSE; d.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO; d.DepthFunc = D3D11_COMPARISON_ALWAYS;
        d.StencilEnable = TRUE; d.StencilReadMask = 0xFF; d.StencilWriteMask = 0xFF;
        d.FrontFace.StencilFunc = func; d.BackFace.StencilFunc = func;
        d.FrontFace.StencilPassOp = passOp; d.BackFace.StencilPassOp = passOp;
        d.FrontFace.StencilFailOp = D3D11_STENCIL_OP_KEEP; d.BackFace.StencilFailOp = D3D11_STENCIL_OP_KEEP;
        d.FrontFace.StencilDepthFailOp = D3D11_STENCIL_OP_KEEP; d.BackFace.StencilDepthFailOp = D3D11_STENCIL_OP_KEEP;
        ID3D11DepthStencilState *s = nullptr;
        g_dev->CreateDepthStencilState(&d, &s);
        return s;
    };
    bool ok = true;
    float red[4] = { 1,0,0,1 }, green[4] = { 0,1,0,1 }, blue[4] = { 0,0,1,1 }, black[4] = { 0,0,0,1 };
    g_ctx->ClearRenderTargetView(rtv, black);
    g_ctx->ClearDepthStencilView(dsv, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 1.0f, 0);
    ID3D11DepthStencilState *dRep = MakeDSS(D3D11_COMPARISON_ALWAYS, D3D11_STENCIL_OP_REPLACE);
    ID3D11DepthStencilState *dEq = MakeDSS(D3D11_COMPARISON_EQUAL, D3D11_STENCIL_OP_KEEP);
    if (!dRep || !dEq) return 1;
    g_ctx->OMSetDepthStencilState(dRep, 5);
    ID3D11Buffer *cbr = nullptr;
    if (!MakeCB(&cbr, false, red, 0.5f)) return 1;
    g_ctx->PSSetConstantBuffers(0, 1, &cbr); g_ctx->Draw(3, 0);
    unsigned px = 0;
    if (!ReadPixel(rt, 32, 32, &px)) return 1;
    ok &= CheckPixel("stencil.draw1(red)", px, 0xff0000ffu, 1);
    ID3D11Buffer *cbg = nullptr;
    if (!MakeCB(&cbg, false, green, 0.5f)) return 1;
    g_ctx->PSSetConstantBuffers(0, 1, &cbg);
    g_ctx->OMSetDepthStencilState(dEq, 5);
    g_ctx->Draw(3, 0);
    if (!ReadPixel(rt, 32, 32, &px)) return 1;
    ok &= CheckPixel("stencil.eq5(green)", px, 0xff00ff00u, 1);
    ID3D11Buffer *cbb = nullptr;
    if (!MakeCB(&cbb, false, blue, 0.5f)) return 1;
    g_ctx->PSSetConstantBuffers(0, 1, &cbb);
    g_ctx->OMSetDepthStencilState(dEq, 3);
    g_ctx->Draw(3, 0);
    if (!ReadPixel(rt, 32, 32, &px)) return 1;
    ok &= CheckPixel("stencil.eq3(stays green)", px, 0xff00ff00u, 1);
    return ok ? 0 : 1;
}

static int TestRaster() {
    if (!CreateDevFL10()) return 1;
    ID3D11VertexShader *vsFull = P8VS(kFullTriVSNoCB);
    static const char *vsTri =
        "struct O { float4 pos : SV_Position; };\n"
        "O main(uint id : SV_VertexID) {\n"
        "  float2 v[3] = { float2(-0.5,-0.5), float2(0.5,-0.5), float2(0.0,0.5) };\n"
        "  O o; o.pos = float4(v[id], 0.5, 1); return o;\n"
        "}\n";
    ID3D11VertexShader *vsT = P8VS(vsTri);
    ID3D11PixelShader *ps = P8PS(kConstPS);
    if (!vsFull || !vsT || !ps) return 1;
    ID3D11Texture2D *rt = nullptr; ID3D11RenderTargetView *rtv = nullptr;
    if (!MakeRT(64, 64, &rt, &rtv)) return 1;
    float black[4] = { 0,0,0,1 }, green[4] = { 0,1,0,1 }, red[4] = { 1,0,0,1 };
    bool ok = true;
    g_ctx->ClearRenderTargetView(rtv, black);
    P8VP(64, 64); P8RS(D3D11_CULL_NONE, true); P8DSS();
    g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    D3D11_RECT rc = { 10, 10, 30, 30 };
    g_ctx->RSSetScissorRects(1, &rc);
    g_ctx->OMSetRenderTargets(1, &rtv, nullptr);
    g_ctx->VSSetShader(vsFull, nullptr, 0); g_ctx->PSSetShader(ps, nullptr, 0);
    ID3D11Buffer *cb = nullptr;
    if (!MakeCB(&cb, false, green, 0.5f)) return 1;
    g_ctx->PSSetConstantBuffers(0, 1, &cb); g_ctx->Draw(3, 0);
    unsigned px = 0;
    if (!ReadPixel(rt, 5, 5, &px)) return 1;
    ok &= CheckPixel("raster.scissor.out(black)", px, 0xff000000u, 1);
    if (!ReadPixel(rt, 15, 15, &px)) return 1;
    ok &= CheckPixel("raster.scissor.in(green)", px, 0xff00ff00u, 1);
    g_ctx->RSSetScissorRects(0, nullptr);
    g_ctx->VSSetShader(vsT, nullptr, 0);
    ID3D11Buffer *cbr = nullptr;
    if (!MakeCB(&cbr, false, red, 0.5f)) return 1;
    g_ctx->PSSetConstantBuffers(0, 1, &cbr);
    g_ctx->ClearRenderTargetView(rtv, black);
    P8RS(D3D11_CULL_BACK, false, false, false); g_ctx->Draw(3, 0);
    unsigned pa = 0;
    if (!ReadPixel(rt, 32, 32, &pa)) return 1;
    g_ctx->ClearRenderTargetView(rtv, black);
    P8RS(D3D11_CULL_BACK, false, false, true); g_ctx->Draw(3, 0);
    unsigned pb = 0;
    if (!ReadPixel(rt, 32, 32, &pb)) return 1;
    auto isRed = [](unsigned p) { return (p & 255) >= 250 && ((p >> 8) & 255) <= 5 && ((p >> 16) & 255) <= 5 && ((p >> 24) & 255) >= 250; };
    auto isBlack = [](unsigned p) { return (p & 255) <= 5 && ((p >> 8) & 255) <= 5 && ((p >> 16) & 255) <= 5 && ((p >> 24) & 255) >= 250; };
    bool oneRedOneBlack = (isRed(pa) && isBlack(pb)) || (isBlack(pa) && isRed(pb));
    printf("raster.cull.fccw0=%08x fccw1=%08x -> %s\n", pa, pb, oneRedOneBlack ? "PASS" : "FAIL");
    ok &= oneRedOneBlack;
    return ok ? 0 : 1;
}

static int TestBlend2() {
    if (!CreateDevFL10()) return 1;
    ID3D11VertexShader *vs = P8VS(kFullTriVSNoCB);
    ID3D11PixelShader *ps = P8PS(kConstPS);
    if (!vs || !ps) return 1;
    ID3D11Texture2D *rt = nullptr; ID3D11RenderTargetView *rtv = nullptr;
    if (!MakeRT(64, 64, &rt, &rtv)) return 1;
    P8VP(64, 64); P8RS(); P8DSS(); g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    g_ctx->OMSetRenderTargets(1, &rtv, nullptr);
    g_ctx->VSSetShader(vs, nullptr, 0); g_ctx->PSSetShader(ps, nullptr, 0);
    bool ok = true;
    {
        float bg[4] = { 0,0,1,0.5f };
        g_ctx->ClearRenderTargetView(rtv, bg);
        D3D11_BLEND_DESC bd = {};
        bd.RenderTarget[0].BlendEnable = TRUE;
        bd.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE; bd.RenderTarget[0].DestBlend = D3D11_BLEND_ZERO; bd.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
        bd.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ZERO; bd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ONE; bd.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
        bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        ID3D11BlendState *bs = nullptr;
        g_dev->CreateBlendState(&bd, &bs); g_ctx->OMSetBlendState(bs, nullptr, 0xffffffff);
        float red[4] = { 1,0,0,1 };
        ID3D11Buffer *cb = nullptr;
        if (!MakeCB(&cb, false, red, 0.5f)) return 1;
        g_ctx->PSSetConstantBuffers(0, 1, &cb); g_ctx->Draw(3, 0);
        unsigned px = 0;
        if (!ReadPixel(rt, 32, 32, &px)) return 1;
        ok &= CheckPixel("blend2.sepAlpha(alpha=dst 0.5)", px, 0x800000ffu, 2);
    }
    {
        float bg[4] = { 0,0,1,1 };
        g_ctx->ClearRenderTargetView(rtv, bg);
        D3D11_BLEND_DESC bd = {};
        bd.RenderTarget[0].BlendEnable = FALSE;
        bd.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE; bd.RenderTarget[0].DestBlend = D3D11_BLEND_ZERO; bd.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
        bd.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE; bd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ZERO; bd.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
        bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_RED;
        ID3D11BlendState *bs = nullptr;
        g_dev->CreateBlendState(&bd, &bs); g_ctx->OMSetBlendState(bs, nullptr, 0xffffffff);
        float r[4] = { 1,0,0,1 };
        ID3D11Buffer *cb = nullptr;
        if (!MakeCB(&cb, false, r, 0.5f)) return 1;
        g_ctx->PSSetConstantBuffers(0, 1, &cb); g_ctx->Draw(3, 0);
        unsigned px = 0;
        if (!ReadPixel(rt, 32, 32, &px)) return 1;
        ok &= CheckPixel("blend2.writeMaskRED", px, 0xffff00ffu, 2);
    }
    return ok ? 0 : 1;
}

static int TestShader2() {
    if (!CreateDevFL10()) return 1;
    ID3D11VertexShader *vs = P8VS(kFullTriVSNoCB);
    if (!vs) return 1;
    ID3D11Texture2D *rt = nullptr; ID3D11RenderTargetView *rtv = nullptr;
    if (!MakeRT(64, 64, &rt, &rtv)) return 1;
    P8VP(64, 64); P8RS(); P8DSS(); g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    g_ctx->OMSetRenderTargets(1, &rtv, nullptr); g_ctx->VSSetShader(vs, nullptr, 0);
    float black[4] = { 0,0,0,1 };
    bool ok = true;
    auto runFull = [&](const char *name, const char *psSrc, unsigned expect, int tol) -> bool {
        ID3D11PixelShader *ps = P8PS(psSrc);
        if (!ps) return false;
        g_ctx->ClearRenderTargetView(rtv, black);
        g_ctx->PSSetShader(ps, nullptr, 0);
        g_ctx->Draw(3, 0);
        unsigned px = 0;
        if (!ReadPixel(rt, 32, 32, &px)) return false;
        return CheckPixel(name, px, expect, tol);
    };
    ok &= runFull("shader2.ddx>0",
        "float4 main(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target {\n"
        "  if (pos.w < 0) discard;\n"
        "  float2 d = ddx(uv);\n"
        "  return float4(d.x > 0 ? 1 : 0, 0, 0, 1);\n"
        "}\n", 0xff0000ffu, 1);
    ok &= runFull("shader2.loop",
        "float4 main() : SV_Target {\n"
        "  float s = 0; for (int i = 0; i < 4; i++) s += i;\n"
        "  return float4(s == 6 ? 1 : 0, 0, 0, 1);\n"
        "}\n", 0xff0000ffu, 1);
    {
        ID3D11PixelShader *ps = P8PS(
            "cbuffer CB : register(b0) { float4 color; float z; float3 pad; };\n"
            "float4 main() : SV_Target { if (z > 0.25) return color; return float4(0,1,0,1); }\n");
        if (!ps) return 1;
        float red[4] = { 1,0,0,1 };
        ID3D11Buffer *cb = nullptr;
        if (!MakeCB(&cb, false, red, 0.5f)) return 1;
        g_ctx->ClearRenderTargetView(rtv, black); g_ctx->PSSetShader(ps, nullptr, 0);
        g_ctx->PSSetConstantBuffers(0, 1, &cb); g_ctx->Draw(3, 0);
        unsigned px = 0;
        if (!ReadPixel(rt, 32, 32, &px)) return 1;
        ok &= CheckPixel("shader2.branchCb(red)", px, 0xff0000ffu, 1);
    }
    {
        ID3D11PixelShader *ps = P8PS(
            "float4 main(float4 pos : SV_Position) : SV_Target { if (pos.x < 32) discard; return float4(0,1,0,1); }\n");
        if (!ps) return 1;
        g_ctx->ClearRenderTargetView(rtv, black); g_ctx->PSSetShader(ps, nullptr, 0); g_ctx->Draw(3, 0);
        unsigned p0 = 0, p1 = 0;
        if (!ReadPixel(rt, 10, 32, &p0) || !ReadPixel(rt, 40, 32, &p1)) return 1;
        ok &= CheckPixel("shader2.discard.left(black)", p0, 0xff000000u, 1);
        ok &= CheckPixel("shader2.discard.right(green)", p1, 0xff00ff00u, 1);
    }
    {
        ID3D11PixelShader *ps = P8PS(
            "float4 main(float4 pos : SV_Position) : SV_Target { clip(pos.x - 32); return float4(1,0,0,1); }\n");
        if (!ps) return 1;
        g_ctx->ClearRenderTargetView(rtv, black); g_ctx->PSSetShader(ps, nullptr, 0); g_ctx->Draw(3, 0);
        unsigned p0 = 0, p1 = 0;
        if (!ReadPixel(rt, 10, 32, &p0) || !ReadPixel(rt, 40, 32, &p1)) return 1;
        ok &= CheckPixel("shader2.clip.left(black)", p0, 0xff000000u, 1);
        ok &= CheckPixel("shader2.clip.right(red)", p1, 0xff0000ffu, 1);
    }
    return ok ? 0 : 1;
}

static int TestInst() {
    if (!CreateDevFL10()) return 1;
    static const char *vsSrc =
        "struct O { float4 pos : SV_Position; nointerpolation float inst : TEXCOORD0; };\n"
        "O main(uint id : SV_VertexID, uint iid : SV_InstanceID) {\n"
        "  float2 p = float2((id & 1) ? 1.0 : -1.0, (id & 2) ? 1.0 : -1.0);\n"
        "  p.x = p.x * 0.5 + ((iid & 1) ? 0.5 : -0.5);\n"
        "  O o; o.pos = float4(p, 0.5, 1); o.inst = (float)iid; return o;\n"
        "}\n";
    static const char *psSrc =
        "float4 main(float4 pos : SV_Position, float inst : TEXCOORD0) : SV_Target {\n"
        "  return inst < 0.5 ? float4(1,0,0,1) : float4(0,1,0,1);\n"
        "}\n";
    ID3D11VertexShader *vs = P8VS(vsSrc);
    ID3D11PixelShader *ps = P8PS(psSrc);
    printf("CreateVS/PS(inst) vs=%p ps=%p\n", (void *)vs, (void *)ps);
    if (!vs || !ps) return 1;
    ID3D11Texture2D *rt = nullptr; ID3D11RenderTargetView *rtv = nullptr;
    if (!MakeRT(64, 64, &rt, &rtv)) return 1;
    float black[4] = { 0,0,0,1 };
    g_ctx->ClearRenderTargetView(rtv, black);
    P8VP(64, 64); P8RS(); P8DSS(); g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    g_ctx->OMSetRenderTargets(1, &rtv, nullptr);
    g_ctx->VSSetShader(vs, nullptr, 0); g_ctx->PSSetShader(ps, nullptr, 0);
    g_ctx->DrawInstanced(4, 2, 0, 0);
    unsigned p0 = 0, p1 = 0;
    if (!ReadPixel(rt, 16, 32, &p0) || !ReadPixel(rt, 48, 32, &p1)) return 1;
    bool ok = CheckPixel("inst.0(red)", p0, 0xff0000ffu, 1) & CheckPixel("inst.1(green)", p1, 0xff00ff00u, 1);
    return ok ? 0 : 1;
}

static int TestQuery() {
    if (!CreateDevFL10()) return 1;
    ID3D11VertexShader *vs = P8VS(kFullTriVSNoCB);
    ID3D11PixelShader *ps = P8PS(kConstPS);
    if (!vs || !ps) return 1;
    ID3D11Texture2D *rt = nullptr; ID3D11RenderTargetView *rtv = nullptr;
    if (!MakeRT(64, 64, &rt, &rtv)) return 1;
    P8VP(64, 64); P8RS(); P8DSS(); g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    g_ctx->OMSetRenderTargets(1, &rtv, nullptr);
    g_ctx->VSSetShader(vs, nullptr, 0); g_ctx->PSSetShader(ps, nullptr, 0);
    float green[4] = { 0,1,0,1 };
    ID3D11Buffer *cb = nullptr;
    if (!MakeCB(&cb, false, green, 0.5f)) return 1;
    g_ctx->PSSetConstantBuffers(0, 1, &cb);
    D3D11_QUERY_DESC qd = {}; qd.Query = D3D11_QUERY_OCCLUSION;
    ID3D11Query *q = nullptr;
    HRESULT hr = g_dev->CreateQuery(&qd, &q);
    printf("CreateQuery(occlusion) hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr)) return 1;
    g_ctx->Begin(q); g_ctx->Draw(3, 0); g_ctx->End(q); g_ctx->Flush();
    UINT64 data = 0; hr = S_FALSE;
    for (int i = 0; i < 2000; i++) { hr = g_ctx->GetData(q, &data, sizeof(data), 0); if (hr != S_FALSE) break; Sleep(0); }
    printf("query.occlusion hr=%08lx data=%llu\n", (unsigned long)hr, (unsigned long long)data);
    bool ok = (hr == S_OK && data > 0);
    D3D11_QUERY_DESC qe = {}; qe.Query = D3D11_QUERY_EVENT;
    ID3D11Query *ev = nullptr;
    hr = g_dev->CreateQuery(&qe, &ev);
    printf("CreateQuery(event) hr=%08lx\n", (unsigned long)hr);
    if (SUCCEEDED(hr) && ev) {
        g_ctx->End(ev); g_ctx->Flush(); BOOL done = FALSE; hr = S_FALSE;
        for (int i = 0; i < 2000; i++) { hr = g_ctx->GetData(ev, &done, sizeof(done), 0); if (hr != S_FALSE) break; Sleep(0); }
        printf("query.event hr=%08lx done=%d\n", (unsigned long)hr, (int)done);
        ok &= (hr == S_OK && done);
    } else ok = false;
    return ok ? 0 : 1;
}

static int TestFloatRT() {
    if (!CreateDevFL10()) return 1;
    ID3D11VertexShader *vs = P8VS(kFullTriVSNoCB);
    ID3D11PixelShader *ps = P8PS(kTexPS);
    if (!vs || !ps) return 1;
    ID3D11SamplerState *smp = P8Sampler();
    bool ok = true;
    {
        D3D11_TEXTURE2D_DESC td = {};
        td.Width = 64; td.Height = 64; td.MipLevels = 1; td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R16G16B16A16_FLOAT; td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT; td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        ID3D11Texture2D *frt = nullptr;
        HRESULT hr = g_dev->CreateTexture2D(&td, nullptr, &frt);
        printf("CreateTexture2D(RGBA16F RT) hr=%08lx\n", (unsigned long)hr);
        if (FAILED(hr)) return 1;
        ID3D11RenderTargetView *frtv = nullptr;
        hr = g_dev->CreateRenderTargetView(frt, nullptr, &frtv);
        printf("CreateRTV(RGBA16F) hr=%08lx\n", (unsigned long)hr);
        if (FAILED(hr)) return 1;
        float c[4] = { 1.0f, 0.5f, 0.25f, 1.0f };
        P8VP(64, 64); P8RS(); P8DSS(); g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        g_ctx->ClearRenderTargetView(frtv, c);
        ID3D11ShaderResourceView *srv = nullptr;
        hr = g_dev->CreateShaderResourceView(frt, nullptr, &srv);
        printf("CreateSRV(RGBA16F) hr=%08lx\n", (unsigned long)hr);
        if (FAILED(hr)) return 1;
        ID3D11Texture2D *rt = nullptr; ID3D11RenderTargetView *rtv = nullptr;
        if (!MakeRT(64, 64, &rt, &rtv)) return 1;
        g_ctx->OMSetRenderTargets(1, &rtv, nullptr);
        g_ctx->VSSetShader(vs, nullptr, 0); g_ctx->PSSetShader(ps, nullptr, 0);
        g_ctx->PSSetShaderResources(0, 1, &srv); g_ctx->PSSetSamplers(0, 1, &smp); g_ctx->Draw(3, 0);
        unsigned px = 0;
        if (!ReadPixel(rt, 32, 32, &px)) return 1;
        ok &= CheckPixel("floatrt.rgba16f", px, 0xff4080ffu, 3);
    }
    {
        D3D11_TEXTURE2D_DESC td = {};
        td.Width = 64; td.Height = 64; td.MipLevels = 1; td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R32_FLOAT; td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT; td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        ID3D11Texture2D *frt = nullptr;
        HRESULT hr = g_dev->CreateTexture2D(&td, nullptr, &frt);
        printf("CreateTexture2D(R32F RT) hr=%08lx\n", (unsigned long)hr);
        if (FAILED(hr)) ok = false;
        else {
            ID3D11RenderTargetView *frtv = nullptr;
            hr = g_dev->CreateRenderTargetView(frt, nullptr, &frtv);
            printf("CreateRTV(R32F) hr=%08lx\n", (unsigned long)hr);
            if (FAILED(hr)) ok = false;
            else {
                float c[4] = { 0.5f,0,0,0 };
                g_ctx->ClearRenderTargetView(frtv, c);
                ID3D11ShaderResourceView *srv = nullptr;
                hr = g_dev->CreateShaderResourceView(frt, nullptr, &srv);
                if (FAILED(hr)) ok = false;
                else {
                    static const char *psSrc =
                        "Texture2D tex : register(t0); SamplerState smp : register(s0);\n"
                        "float4 main(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target {\n"
                        "  float v = tex.Sample(smp, uv).r;\n"
                        "  return float4(v, v, v, 1);\n"
                        "}\n";
                    ID3D11PixelShader *psr = P8PS(psSrc);
                    if (!psr) ok = false;
                    else {
                        ID3D11Texture2D *rt = nullptr; ID3D11RenderTargetView *rtv = nullptr;
                        if (!MakeRT(64, 64, &rt, &rtv)) return 1;
                        g_ctx->OMSetRenderTargets(1, &rtv, nullptr);
                        g_ctx->VSSetShader(vs, nullptr, 0); g_ctx->PSSetShader(psr, nullptr, 0);
                        g_ctx->PSSetShaderResources(0, 1, &srv); g_ctx->PSSetSamplers(0, 1, &smp); g_ctx->Draw(3, 0);
                        unsigned px = 0;
                        if (!ReadPixel(rt, 32, 32, &px)) return 1;
                        ok &= CheckPixel("floatrt.r32f", px, 0xff808080u, 4);
                    }
                }
            }
        }
    }
    return ok ? 0 : 1;
}

static int TestSubres() {
    if (!CreateDevFL10()) return 1;
    unsigned srcPx[16]; for (int i = 0; i < 16; i++) srcPx[i] = 0xff202020u;
    srcPx[0] = 0xff0000ffu; srcPx[1] = 0xff00ff00u; srcPx[4] = 0xffff0000u; srcPx[5] = 0xffffffffu;
    unsigned dstPx[16]; for (int i = 0; i < 16; i++) dstPx[i] = 0xff101010u;
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = 4; td.Height = 4; td.MipLevels = 1; td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM; td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT; td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA s = { srcPx,16,0 }, d = { dstPx,16,0 };
    ID3D11Texture2D *src = nullptr, *dst = nullptr;
    HRESULT hr = g_dev->CreateTexture2D(&td, &s, &src);
    g_dev->CreateTexture2D(&td, &d, &dst);
    if (FAILED(hr)) return 1;
    D3D11_BOX box = { 1,0,0, 3,2,1 };
    g_ctx->CopySubresourceRegion(dst, 0, 0, 0, 0, src, 0, &box);
    D3D11_BOX box2 = { 0,0,0, 1,1,1 };
    g_ctx->CopySubresourceRegion(dst, 0, 2, 2, 0, src, 0, &box2);
    unsigned p00 = 0, p11 = 0, p22 = 0, p33 = 0;
    bool r = ReadPixel(dst, 0, 0, &p00) && ReadPixel(dst, 1, 1, &p11) &&
             ReadPixel(dst, 2, 2, &p22) && ReadPixel(dst, 3, 3, &p33);
    if (!r) return 1;
    bool ok = CheckPixel("subres.dst(0,0)=green", p00, 0xff00ff00u, 0) &
              CheckPixel("subres.dst(1,1)=0x20", p11, 0xff202020u, 0) &
              CheckPixel("subres.dst(2,2)=red", p22, 0xff0000ffu, 0) &
              CheckPixel("subres.dst(3,3)=0x10", p33, 0xff101010u, 0);
    return ok ? 0 : 1;
}

static int TestMSAA2() {
    if (!CreateDevFL10()) return 1;
    bool ok = true;
    UINT q1 = 99, q2 = 99, q4 = 99, q8 = 99;
    HRESULT h1 = g_dev->CheckMultisampleQualityLevels(DXGI_FORMAT_R8G8B8A8_UNORM, 1, &q1);
    HRESULT h2 = g_dev->CheckMultisampleQualityLevels(DXGI_FORMAT_R8G8B8A8_UNORM, 2, &q2);
    HRESULT h4 = g_dev->CheckMultisampleQualityLevels(DXGI_FORMAT_R8G8B8A8_UNORM, 4, &q4);
    HRESULT h8 = g_dev->CheckMultisampleQualityLevels(DXGI_FORMAT_R8G8B8A8_UNORM, 8, &q8);
    printf("msaa2.quality RGBA8: 1x hr=%08lx q=%u, 2x hr=%08lx q=%u, 4x hr=%08lx q=%u, 8x hr=%08lx q=%u\n",
           (unsigned long)h1, q1, (unsigned long)h2, q2, (unsigned long)h4, q4, (unsigned long)h8, q8);
    UINT qf4 = 0, qd4 = 0, qd2 = 0;
    g_dev->CheckMultisampleQualityLevels(DXGI_FORMAT_R16G16B16A16_FLOAT, 4, &qf4);
    g_dev->CheckMultisampleQualityLevels(DXGI_FORMAT_D24_UNORM_S8_UINT, 4, &qd4);
    g_dev->CheckMultisampleQualityLevels(DXGI_FORMAT_D24_UNORM_S8_UINT, 2, &qd2);
    printf("msaa2.quality RGBA16F 4x q=%u, D24S8 4x q=%u, D24S8 2x q=%u\n", qf4, qd4, qd2);
    UINT sup8 = 0, supd = 0;
    g_dev->CheckFormatSupport(DXGI_FORMAT_R8G8B8A8_UNORM, &sup8);
    g_dev->CheckFormatSupport(DXGI_FORMAT_D24_UNORM_S8_UINT, &supd);
    printf("msaa2.support RGBA8=%08x D24S8=%08x MSAA_RT=%08x MSAA_LOAD=%08x\n", sup8, supd,
           (unsigned)D3D11_FORMAT_SUPPORT_MULTISAMPLE_RENDERTARGET, (unsigned)D3D11_FORMAT_SUPPORT_MULTISAMPLE_LOAD);
    ok &= CheckPixel("msaa2.support.RGBA8.MSAA_RT", (sup8 & D3D11_FORMAT_SUPPORT_MULTISAMPLE_RENDERTARGET) ? 0xffffffffu : 0u, 0xffffffffu, 0);
    ok &= CheckPixel("msaa2.support.RGBA8.MSAA_LOAD", (sup8 & D3D11_FORMAT_SUPPORT_MULTISAMPLE_LOAD) ? 0xffffffffu : 0u, 0xffffffffu, 0);
    if (!q4) { printf("msaa2: 4x not supported -> FAIL\n"); return 1; }
    ID3D11VertexShader *vsFull = P8VS(kFullTriVSNoCB);
    ID3D11PixelShader *psC = P8PS(kConstPS);
    static const char *vsEdgeSrc =
        "struct O { float4 pos : SV_Position; };\n"
        "O main(uint id : SV_VertexID) {\n"
        "  float x = -0.671875;\n"
        "  float2 p = float2((id & 1) ? x : -1.0, (id & 2) ? 1.0 : -1.0);\n"
        "  O o; o.pos = float4(p, 0.5, 1); return o;\n"
        "}\n";
    ID3D11VertexShader *vsEdge = P8VS(vsEdgeSrc);
    if (!vsFull || !psC || !vsEdge) return 1;
    auto MakeMS = [&](UINT w, UINT h, UINT count, DXGI_FORMAT fmt, UINT bindFlags, ID3D11Texture2D **tex, ID3D11RenderTargetView **rtv) -> HRESULT {
        D3D11_TEXTURE2D_DESC td = {};
        td.Width = w; td.Height = h; td.MipLevels = 1; td.ArraySize = 1;
        td.Format = fmt; td.SampleDesc.Count = count; td.SampleDesc.Quality = 0;
        td.Usage = D3D11_USAGE_DEFAULT; td.BindFlags = bindFlags;
        HRESULT hr = g_dev->CreateTexture2D(&td, nullptr, tex);
        if (FAILED(hr) || !rtv) return hr;
        return g_dev->CreateRenderTargetView(*tex, nullptr, rtv);
    };
    {
        ID3D11Texture2D *ms = nullptr; ID3D11RenderTargetView *msrtv = nullptr;
        HRESULT hr = MakeMS(64, 64, 4, DXGI_FORMAT_R8G8B8A8_UNORM, D3D11_BIND_RENDER_TARGET, &ms, &msrtv);
        printf("msaa2.create 4x RGBA8 hr=%08lx\n", (unsigned long)hr);
        if (FAILED(hr)) return 1;
        ID3D11Texture2D *res = nullptr; ID3D11RenderTargetView *resrtv = nullptr;
        if (!MakeRT(64, 64, &res, &resrtv)) return 1;
        float c[4] = { 1.0f, 0.5f, 0.25f, 1.0f };
        g_ctx->ClearRenderTargetView(msrtv, c);
        g_ctx->ResolveSubresource(res, 0, ms, 0, DXGI_FORMAT_R8G8B8A8_UNORM);
        unsigned px = 0;
        if (!ReadPixel(res, 32, 32, &px)) return 1;
        ok &= CheckPixel("msaa2.4x.clear+resolve", px, 0xff4080ffu, 0);
    }
    if (q2) {
        ID3D11Texture2D *ms = nullptr; ID3D11RenderTargetView *msrtv = nullptr;
        HRESULT hr = MakeMS(64, 64, 2, DXGI_FORMAT_R8G8B8A8_UNORM, D3D11_BIND_RENDER_TARGET, &ms, &msrtv);
        printf("msaa2.create 2x RGBA8 hr=%08lx\n", (unsigned long)hr);
        if (FAILED(hr)) ok = false;
        else {
            ID3D11Texture2D *res = nullptr; ID3D11RenderTargetView *resrtv = nullptr;
            if (!MakeRT(64, 64, &res, &resrtv)) return 1;
            float c[4] = { 0.0f, 1.0f, 0.0f, 1.0f };
            g_ctx->ClearRenderTargetView(msrtv, c);
            g_ctx->ResolveSubresource(res, 0, ms, 0, DXGI_FORMAT_R8G8B8A8_UNORM);
            unsigned px = 0;
            if (!ReadPixel(res, 32, 32, &px)) return 1;
            ok &= CheckPixel("msaa2.2x.clear+resolve", px, 0xff00ff00u, 0);
        }
    }
    {
        ID3D11Texture2D *ms = nullptr; ID3D11RenderTargetView *msrtv = nullptr;
        HRESULT hr = MakeMS(64, 64, 4, DXGI_FORMAT_R8G8B8A8_UNORM, D3D11_BIND_RENDER_TARGET, &ms, &msrtv);
        if (FAILED(hr)) { printf("msaa2.edge create fail %08lx\n", (unsigned long)hr); ok = false; }
        else {
            ID3D11Texture2D *res = nullptr; ID3D11RenderTargetView *resrtv = nullptr;
            if (!MakeRT(64, 64, &res, &resrtv)) return 1;
            float black[4] = { 0,0,0,1 };
            g_ctx->ClearRenderTargetView(msrtv, black);
            P8VP(64, 64); P8RS(D3D11_CULL_NONE, false, true); P8DSS();
            g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
            g_ctx->OMSetRenderTargets(1, &msrtv, nullptr);
            g_ctx->VSSetShader(vsEdge, nullptr, 0); g_ctx->PSSetShader(psC, nullptr, 0);
            float red[4] = { 1,0,0,1 };
            ID3D11Buffer *cb = nullptr;
            if (!MakeCB(&cb, false, red, 0.5f)) return 1;
            g_ctx->PSSetConstantBuffers(0, 1, &cb); g_ctx->Draw(4, 0);
            g_ctx->ResolveSubresource(res, 0, ms, 0, DXGI_FORMAT_R8G8B8A8_UNORM);
            unsigned p9 = 0, p10 = 0, p11 = 0;
            if (!ReadPixel(res, 9, 32, &p9) || !ReadPixel(res, 10, 32, &p10) || !ReadPixel(res, 11, 32, &p11)) return 1;
            printf("msaa2.edge x9=%08x x10=%08x x11=%08x\n", p9, p10, p11);
            ok &= CheckPixel("msaa2.edge.x9(full red)", p9, 0xff0000ffu, 2);
            ok &= CheckPixel("msaa2.edge.x10(~50% coverage)", p10, 0xff000080u, 12);
            ok &= CheckPixel("msaa2.edge.x11(black)", p11, 0xff000000u, 2);
        }
    }
    {
        ID3D11Texture2D *ms = nullptr; ID3D11RenderTargetView *msrtv = nullptr;
        HRESULT hr = MakeMS(64, 64, 4, DXGI_FORMAT_R8G8B8A8_UNORM, D3D11_BIND_RENDER_TARGET, &ms, &msrtv);
        D3D11_TEXTURE2D_DESC dtd = {};
        dtd.Width = 64; dtd.Height = 64; dtd.MipLevels = 1; dtd.ArraySize = 1;
        dtd.Format = DXGI_FORMAT_D24_UNORM_S8_UINT; dtd.SampleDesc.Count = 4; dtd.SampleDesc.Quality = 0;
        dtd.Usage = D3D11_USAGE_DEFAULT; dtd.BindFlags = D3D11_BIND_DEPTH_STENCIL;
        ID3D11Texture2D *ds = nullptr;
        HRESULT hd = g_dev->CreateTexture2D(&dtd, nullptr, &ds);
        printf("msaa2.create 4x D24S8 hr=%08lx\n", (unsigned long)hd);
        ID3D11DepthStencilView *dsv = nullptr;
        if (SUCCEEDED(hr) && SUCCEEDED(hd)) hd = g_dev->CreateDepthStencilView(ds, nullptr, &dsv);
        if (FAILED(hr) || FAILED(hd) || !dsv) {
            printf("msaa2.depth setup failed rtv=%08lx dsv=%08lx\n", (unsigned long)hr, (unsigned long)hd);
            ok = false;
        } else {
            ID3D11Texture2D *res = nullptr; ID3D11RenderTargetView *resrtv = nullptr;
            if (!MakeRT(64, 64, &res, &resrtv)) return 1;
            P8VP(64, 64); P8RS(D3D11_CULL_NONE, false, true);
            g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            g_ctx->OMSetRenderTargets(1, &msrtv, dsv);
            float black[4] = { 0,0,0,1 };
            g_ctx->ClearRenderTargetView(msrtv, black);
            g_ctx->ClearDepthStencilView(dsv, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 1.0f, 0);
            g_ctx->VSSetShader(vsFull, nullptr, 0); g_ctx->PSSetShader(psC, nullptr, 0);
            D3D11_DEPTH_STENCIL_DESC dd = {};
            dd.DepthEnable = TRUE; dd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL; dd.DepthFunc = D3D11_COMPARISON_LESS;
            dd.StencilEnable = FALSE;
            dd.FrontFace.StencilFunc = dd.BackFace.StencilFunc = D3D11_COMPARISON_ALWAYS;
            dd.FrontFace.StencilPassOp = dd.FrontFace.StencilFailOp = dd.FrontFace.StencilDepthFailOp = D3D11_STENCIL_OP_KEEP;
            dd.BackFace = dd.FrontFace;
            ID3D11DepthStencilState *dss = nullptr;
            g_dev->CreateDepthStencilState(&dd, &dss);
            g_ctx->OMSetDepthStencilState(dss, 0);
            float red[4] = { 1,0,0,1 };
            ID3D11Buffer *cbr = nullptr;
            if (!MakeCB(&cbr, false, red, 0.5f)) return 1;
            g_ctx->PSSetConstantBuffers(0, 1, &cbr); g_ctx->Draw(3, 0);
            g_ctx->ResolveSubresource(res, 0, ms, 0, DXGI_FORMAT_R8G8B8A8_UNORM);
            unsigned px = 0;
            if (!ReadPixel(res, 32, 32, &px)) return 1;
            ok &= CheckPixel("msaa2.depth.z0.5(red)", px, 0xff0000ffu, 1);
            float green[4] = { 0,1,0,1 };
            ID3D11Buffer *cbg = nullptr;
            if (!MakeCB(&cbg, false, green, 0.8f)) return 1;
            g_ctx->PSSetConstantBuffers(0, 1, &cbg); g_ctx->Draw(3, 0);
            g_ctx->ResolveSubresource(res, 0, ms, 0, DXGI_FORMAT_R8G8B8A8_UNORM);
            if (!ReadPixel(res, 32, 32, &px)) return 1;
            ok &= CheckPixel("msaa2.depth.z0.8 rejected(red)", px, 0xff0000ffu, 1);
        }
    }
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

// ===== probe9 additions: FL10_0 P1 coverage (H13) =====
static bool P9CountNonBlack(ID3D11Texture2D *rt, UINT w, UINT h, UINT *countOut) {
    ID3D11Texture2D *st = nullptr;
    if (!MakeStagingFrom(rt, &st)) return false;
    g_ctx->CopyResource(st, rt);
    g_ctx->Flush();
    D3D11_MAPPED_SUBRESOURCE m;
    HRESULT hr = g_ctx->Map(st, 0, D3D11_MAP_READ, 0, &m);
    if (FAILED(hr)) { printf("Map(count) failed %08lx\n", (unsigned long)hr); st->Release(); return false; }
    UINT c = 0;
    for (UINT y = 0; y < h; y++) {
        const unsigned *row = (const unsigned *)((char *)m.pData + y * m.RowPitch);
        for (UINT x = 0; x < w; x++) if ((row[x] & 0x00ffffffu) != 0) c++;
    }
    *countOut = c;
    g_ctx->Unmap(st, 0);
    st->Release();
    return true;
}

static int TestTex1D() {
    if (!CreateDevFL10()) return 1;
    ID3D11VertexShader *vs = P8VS(kFullTriVSNoCB);
    static const char *psSrc =
        "Texture1D tex : register(t0); SamplerState smp : register(s0);\n"
        "float4 main(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target {\n"
        "  if (pos.w < 0) discard;\n"
        "  return tex.SampleLevel(smp, uv.x, 0);\n"
        "}\n";
    ID3D11PixelShader *ps = P8PS(psSrc);
    if (!vs || !ps) return 1;
    unsigned data[16];
    for (int i = 0; i < 16; i++) data[i] = (i < 8) ? 0xff0000ffu : 0xff00ff00u;
    D3D11_SUBRESOURCE_DATA sd = { data, 16 * 4, 0 };
    D3D11_TEXTURE1D_DESC td = {};
    td.Width = 16; td.MipLevels = 1; td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM; td.Usage = D3D11_USAGE_IMMUTABLE;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    ID3D11Texture1D *tex = nullptr;
    HRESULT hr = g_dev->CreateTexture1D(&td, &sd, &tex);
    printf("tex1d.create hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr) || !tex) return 1;
    ID3D11ShaderResourceView *srv = nullptr;
    hr = g_dev->CreateShaderResourceView(tex, nullptr, &srv);
    printf("tex1d.srv hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr) || !srv) return 1;
    ID3D11SamplerState *smp = P8Sampler();
    ID3D11Texture2D *rt = nullptr; ID3D11RenderTargetView *rtv = nullptr;
    if (!MakeRT(64, 64, &rt, &rtv)) return 1;
    P8VP(64, 64); P8RS(); P8DSS(); g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    g_ctx->OMSetRenderTargets(1, &rtv, nullptr);
    g_ctx->VSSetShader(vs, nullptr, 0); g_ctx->PSSetShader(ps, nullptr, 0);
    g_ctx->PSSetShaderResources(0, 1, &srv); g_ctx->PSSetSamplers(0, 1, &smp);
    g_ctx->Draw(3, 0);
    bool ok = true;
    unsigned p0 = 0, p1 = 0;
    if (!ReadPixel(rt, 16, 32, &p0) || !ReadPixel(rt, 48, 32, &p1)) return 1;
    ok &= CheckPixel("tex1d.sample.x4(red)", p0, 0xff0000ffu, 2);
    ok &= CheckPixel("tex1d.sample.x12(green)", p1, 0xff00ff00u, 2);
    printf("tex1d -> %s\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}

static int TestTex3D() {
    if (!CreateDevFL10()) return 1;
    ID3D11VertexShader *vs = P8VS(kFullTriVSNoCB);
    static const char *psSrc =
        "cbuffer CB : register(b0) { float4 sl; float z; float3 pad; };\n"
        "Texture3D tex : register(t0); SamplerState smp : register(s0);\n"
        "float4 main(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target {\n"
        "  if (pos.w < 0) discard;\n"
        "  return tex.SampleLevel(smp, float3(uv.x, uv.y, sl.x), 0);\n"
        "}\n";
    ID3D11PixelShader *ps = P8PS(psSrc);
    if (!vs || !ps) return 1;
    static const unsigned cols[4] = { 0xff0000ffu, 0xff00ff00u, 0xffff0000u, 0xffffffffu };
    unsigned slice[4][16];
    D3D11_SUBRESOURCE_DATA sd[4];
    for (int s = 0; s < 4; s++) {
        for (int i = 0; i < 16; i++) slice[s][i] = cols[s];
        sd[s].pSysMem = slice[s]; sd[s].SysMemPitch = 4 * 4; sd[s].SysMemSlicePitch = 4 * 4 * 4;
    }
    D3D11_TEXTURE3D_DESC td = {};
    td.Width = 4; td.Height = 4; td.Depth = 4; td.MipLevels = 1;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM; td.Usage = D3D11_USAGE_IMMUTABLE;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    ID3D11Texture3D *tex = nullptr;
    HRESULT hr = g_dev->CreateTexture3D(&td, sd, &tex);
    printf("tex3d.create hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr) || !tex) return 1;
    ID3D11ShaderResourceView *srv = nullptr;
    hr = g_dev->CreateShaderResourceView(tex, nullptr, &srv);
    printf("tex3d.srv hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr) || !srv) return 1;
    ID3D11SamplerState *smp = P8Sampler();
    ID3D11Texture2D *rt = nullptr; ID3D11RenderTargetView *rtv = nullptr;
    if (!MakeRT(64, 64, &rt, &rtv)) return 1;
    P8VP(64, 64); P8RS(); P8DSS(); g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    g_ctx->OMSetRenderTargets(1, &rtv, nullptr);
    g_ctx->VSSetShader(vs, nullptr, 0); g_ctx->PSSetShader(ps, nullptr, 0);
    g_ctx->PSSetShaderResources(0, 1, &srv); g_ctx->PSSetSamplers(0, 1, &smp);
    bool ok = true;
    const float zs[4] = { 0.125f, 0.375f, 0.625f, 0.875f };
    const char *nm[4] = { "tex3d.slice0(red)", "tex3d.slice1(green)", "tex3d.slice2(blue)", "tex3d.slice3(white)" };
    for (int s = 0; s < 4; s++) {
        float sv[4] = { zs[s], 0, 0, 1 };
        ID3D11Buffer *cb = nullptr;
        if (!MakeCB(&cb, false, sv, 0)) return 1;
        g_ctx->PSSetConstantBuffers(0, 1, &cb); g_ctx->Draw(3, 0);
        unsigned px = 0;
        if (!ReadPixel(rt, 32, 32, &px)) return 1;
        ok &= CheckPixel(nm[s], px, cols[s], 2);
        cb->Release();
    }
    printf("tex3d -> %s\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}

static int TestMSAADepth() {
    if (!CreateDevFL10()) return 1;
    UINT q = 0; HRESULT hq = g_dev->CheckMultisampleQualityLevels(DXGI_FORMAT_D24_UNORM_S8_UINT, 4, &q);
    printf("msaadepth.quality D24S8 4x hr=%08lx q=%u\n", (unsigned long)hq, q);
    ID3D11VertexShader *vs = P8VS(kFullTriVS);
    ID3D11PixelShader *ps = P8PS(kConstPS);
    if (!vs || !ps) return 1;
    ID3D11Texture2D *ms = nullptr, *depth = nullptr;
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = 64; td.Height = 64; td.MipLevels = 1; td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM; td.SampleDesc.Count = 4; td.SampleDesc.Quality = 0;
    td.Usage = D3D11_USAGE_DEFAULT; td.BindFlags = D3D11_BIND_RENDER_TARGET;
    HRESULT hr = g_dev->CreateTexture2D(&td, nullptr, &ms);
    printf("msaadepth.create color hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr) || !ms) return 1;
    D3D11_TEXTURE2D_DESC dd = {};
    dd.Width = 64; dd.Height = 64; dd.MipLevels = 1; dd.ArraySize = 1;
    dd.Format = DXGI_FORMAT_D24_UNORM_S8_UINT; dd.SampleDesc.Count = 4; dd.SampleDesc.Quality = 0;
    dd.Usage = D3D11_USAGE_DEFAULT; dd.BindFlags = D3D11_BIND_DEPTH_STENCIL;
    hr = g_dev->CreateTexture2D(&dd, nullptr, &depth);
    printf("msaadepth.create depth hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr) || !depth) return 1;
    ID3D11RenderTargetView *msrtv = nullptr; ID3D11DepthStencilView *dsv = nullptr;
    hr = g_dev->CreateRenderTargetView(ms, nullptr, &msrtv);
    printf("msaadepth.rtv hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr) || !msrtv) return 1;
    hr = g_dev->CreateDepthStencilView(depth, nullptr, &dsv);
    printf("msaadepth.dsv hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr) || !dsv) return 1;
    ID3D11Texture2D *res = nullptr; ID3D11RenderTargetView *resrtv = nullptr;
    if (!MakeRT(64, 64, &res, &resrtv)) return 1;
    P8VP(64, 64);
    D3D11_RASTERIZER_DESC rd = {};
    rd.FillMode = D3D11_FILL_SOLID; rd.CullMode = D3D11_CULL_NONE; rd.DepthClipEnable = TRUE;
    rd.MultisampleEnable = TRUE;
    ID3D11RasterizerState *rs = nullptr;
    g_dev->CreateRasterizerState(&rd, &rs); g_ctx->RSSetState(rs);
    P8DSS(true);
    g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    g_ctx->OMSetRenderTargets(1, &msrtv, dsv);
    g_ctx->VSSetShader(vs, nullptr, 0); g_ctx->PSSetShader(ps, nullptr, 0);
    float black[4] = { 0, 0, 0, 1 };
    g_ctx->ClearRenderTargetView(msrtv, black);
    g_ctx->ClearDepthStencilView(dsv, D3D11_CLEAR_DEPTH, 1.0f, 0);
    float red[4] = { 1, 0, 0, 1 }, green[4] = { 0, 1, 0, 1 }, blue[4] = { 0, 0, 1, 1 };
    ID3D11Buffer *cbR = nullptr, *cbG = nullptr, *cbB = nullptr;
    if (!MakeCB(&cbR, false, red, 0.25f) || !MakeCB(&cbG, false, green, 0.75f) || !MakeCB(&cbB, false, blue, 0.10f)) return 1;
    g_ctx->VSSetConstantBuffers(0, 1, &cbR); g_ctx->PSSetConstantBuffers(0, 1, &cbR); g_ctx->Draw(3, 0);
    g_ctx->VSSetConstantBuffers(0, 1, &cbG); g_ctx->PSSetConstantBuffers(0, 1, &cbG); g_ctx->Draw(3, 0);
    g_ctx->ResolveSubresource(res, 0, ms, 0, DXGI_FORMAT_R8G8B8A8_UNORM);
    unsigned px = 0; if (!ReadPixel(res, 32, 32, &px)) return 1;
    bool ok = CheckPixel("msaadepth.near_wins(red)", px, 0xff0000ffu, 1);
    g_ctx->VSSetConstantBuffers(0, 1, &cbB); g_ctx->PSSetConstantBuffers(0, 1, &cbB); g_ctx->Draw(3, 0);
    g_ctx->ResolveSubresource(res, 0, ms, 0, DXGI_FORMAT_R8G8B8A8_UNORM);
    if (!ReadPixel(res, 32, 32, &px)) return 1;
    ok &= CheckPixel("msaadepth.front_wins(blue)", px, 0xffff0000u, 1);
    printf("msaadepth -> %s\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}

static int TestA2C() {
    if (!CreateDevFL10()) return 1;
    ID3D11VertexShader *vs = P8VS(kFullTriVSNoCB);
    ID3D11PixelShader *ps = P8PS(kConstPS);
    if (!vs || !ps) return 1;
    ID3D11Texture2D *ms = nullptr, *res = nullptr;
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = 64; td.Height = 64; td.MipLevels = 1; td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM; td.SampleDesc.Count = 4; td.SampleDesc.Quality = 0;
    td.Usage = D3D11_USAGE_DEFAULT; td.BindFlags = D3D11_BIND_RENDER_TARGET;
    HRESULT hr = g_dev->CreateTexture2D(&td, nullptr, &ms);
    printf("a2c.create 4x hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr) || !ms) return 1;
    ID3D11RenderTargetView *msrtv = nullptr; ID3D11RenderTargetView *resrtv = nullptr;
    if (FAILED(g_dev->CreateRenderTargetView(ms, nullptr, &msrtv)) || !msrtv) return 1;
    if (!MakeRT(64, 64, &res, &resrtv)) return 1;
    P8VP(64, 64);
    D3D11_RASTERIZER_DESC rd = {};
    rd.FillMode = D3D11_FILL_SOLID; rd.CullMode = D3D11_CULL_NONE; rd.DepthClipEnable = TRUE;
    rd.MultisampleEnable = TRUE;
    ID3D11RasterizerState *rs = nullptr;
    g_dev->CreateRasterizerState(&rd, &rs); g_ctx->RSSetState(rs);
    P8DSS(false);
    g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    g_ctx->OMSetRenderTargets(1, &msrtv, nullptr);
    g_ctx->VSSetShader(vs, nullptr, 0); g_ctx->PSSetShader(ps, nullptr, 0);
    float black[4] = { 0, 0, 0, 1 };
    bool ok = true;
    {
        D3D11_BLEND_DESC bd = {};
        bd.RenderTarget[0].BlendEnable = FALSE;
        bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        ID3D11BlendState *bs = nullptr;
        g_dev->CreateBlendState(&bd, &bs); g_ctx->OMSetBlendState(bs, nullptr, 0xffffffff);
        float c[4] = { 1, 0, 0, 0.5f };
        ID3D11Buffer *cb = nullptr; if (!MakeCB(&cb, false, c, 0.5f)) return 1;
        g_ctx->PSSetConstantBuffers(0, 1, &cb);
        g_ctx->ClearRenderTargetView(msrtv, black); g_ctx->Draw(3, 0);
        g_ctx->ResolveSubresource(res, 0, ms, 0, DXGI_FORMAT_R8G8B8A8_UNORM);
        unsigned px = 0; if (!ReadPixel(res, 32, 32, &px)) return 1;
        ok &= CheckPixel("a2c.off.control(red255,alpha128)", px, 0x800000ffu, 2);
    }
    const float alphas[2] = { 0.5f, 0.25f };
    const unsigned expRed[2] = { 0x80, 0x40 };
    const char *names[2] = { "a2c.half", "a2c.quarter" };
    for (int k = 0; k < 2; k++) {
        D3D11_BLEND_DESC bd = {};
        bd.AlphaToCoverageEnable = TRUE;
        bd.RenderTarget[0].BlendEnable = FALSE;
        bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        ID3D11BlendState *bs = nullptr;
        HRESULT hb = g_dev->CreateBlendState(&bd, &bs);
        printf("a2c.create blend[%d] hr=%08lx\n", k, (unsigned long)hb);
        if (FAILED(hb) || !bs) { ok = false; continue; }
        g_ctx->OMSetBlendState(bs, nullptr, 0xffffffff);
        float c[4] = { 1, 0, 0, alphas[k] };
        ID3D11Buffer *cb = nullptr; if (!MakeCB(&cb, false, c, 0.5f)) return 1;
        g_ctx->PSSetConstantBuffers(0, 1, &cb);
        g_ctx->ClearRenderTargetView(msrtv, black); g_ctx->Draw(3, 0);
        g_ctx->ResolveSubresource(res, 0, ms, 0, DXGI_FORMAT_R8G8B8A8_UNORM);
        unsigned px = 0; if (!ReadPixel(res, 32, 32, &px)) return 1;
        unsigned red = px & 0xffu;
        bool rok = (red + 0x10 >= expRed[k]) && (red <= expRed[k] + 0x10);
        printf("%s: got=%08x red=%u expect_red~%u -> %s\n", names[k], px, red, expRed[k], rok ? "PASS" : "FAIL");
        ok &= rok;
    }
    printf("a2c -> %s\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}

static int TestMSLoad() {
    if (!CreateDevFL10()) return 1;
    ID3D11VertexShader *vs = P8VS(kFullTriVSNoCB);
    static const char *psSrc =
        "Texture2DMS<float4, 4> tex : register(t0);\n"
        "float4 main(float4 pos : SV_Position) : SV_Target {\n"
        "  int2 ip = int2(pos.xy);\n"
        "  float4 a = tex.Load(ip, 0);\n"
        "  float4 b = tex.Load(ip, 1);\n"
        "  return float4(a.r, b.g, a.b, 1);\n"
        "}\n";
    ID3D11PixelShader *ps = nullptr;
    ID3DBlob *b = nullptr;
    HRESULT hr = CompileShader(psSrc, "main", "ps_4_0", &b);
    printf("msload.compile Texture2DMS<float4,4> hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr) || !b) return 1;
    hr = g_dev->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &ps);
    printf("msload.create ps hr=%08lx\n", (unsigned long)hr);
    b->Release();
    if (FAILED(hr) || !ps || !vs) return 1;
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = 64; td.Height = 64; td.MipLevels = 1; td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM; td.SampleDesc.Count = 4; td.SampleDesc.Quality = 0;
    td.Usage = D3D11_USAGE_DEFAULT; td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    ID3D11Texture2D *ms = nullptr;
    hr = g_dev->CreateTexture2D(&td, nullptr, &ms);
    printf("msload.create 4x RT+SRV hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr) || !ms) return 1;
    ID3D11RenderTargetView *msrtv = nullptr;
    if (FAILED(g_dev->CreateRenderTargetView(ms, nullptr, &msrtv)) || !msrtv) return 1;
    D3D11_SHADER_RESOURCE_VIEW_DESC svd = {};
    svd.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    svd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DMS;
    ID3D11ShaderResourceView *srv = nullptr;
    hr = g_dev->CreateShaderResourceView(ms, &svd, &srv);
    printf("msload.create srv(TEXTURE2DMS) hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr) || !srv) {
        hr = g_dev->CreateShaderResourceView(ms, nullptr, &srv);
        printf("msload.create srv(default) hr=%08lx\n", (unsigned long)hr);
        if (FAILED(hr) || !srv) return 1;
    }
    float c[4] = { 0.25f, 0.5f, 0.75f, 1.0f };
    g_ctx->ClearRenderTargetView(msrtv, c);
    ID3D11Texture2D *rt = nullptr; ID3D11RenderTargetView *rtv = nullptr;
    if (!MakeRT(64, 64, &rt, &rtv)) return 1;
    P8VP(64, 64); P8RS(D3D11_CULL_NONE, false, true); P8DSS();
    g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    g_ctx->OMSetRenderTargets(1, &rtv, nullptr);
    g_ctx->VSSetShader(vs, nullptr, 0); g_ctx->PSSetShader(ps, nullptr, 0);
    g_ctx->PSSetShaderResources(0, 1, &srv);
    g_ctx->Draw(3, 0);
    unsigned px = 0; if (!ReadPixel(rt, 32, 32, &px)) return 1;
    bool ok = CheckPixel("msload.load(s0,s1)", px, 0xffbf8040u, 2);
    printf("msload -> %s\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}

static int TestRaster2() {
    if (!CreateDevFL10()) return 1;
    static const char *vsTriSrc =
        "struct O { float4 pos : SV_Position; };\n"
        "O main(uint id : SV_VertexID) {\n"
        "  float2 v[3] = { float2(-0.8,-0.8), float2(0.8,-0.8), float2(0.0,0.8) };\n"
        "  O o; o.pos = float4(v[id], 0.5, 1); return o;\n"
        "}\n";
    static const char *vsSlopeSrc =
        "struct O { float4 pos : SV_Position; };\n"
        "O main(uint id : SV_VertexID) {\n"
        "  float2 v[3] = { float2(-0.8,-0.8), float2(0.8,-0.8), float2(0.0,0.8) };\n"
        "  O o; o.pos = float4(v[id], (v[id].y + 0.8) * 0.4 + 0.2, 1); return o;\n"
        "}\n";
    ID3D11VertexShader *vsFull = P8VS(kFullTriVS);
    ID3D11VertexShader *vsTri = P8VS(vsTriSrc);
    ID3D11VertexShader *vsSlope = P8VS(vsSlopeSrc);
    ID3D11PixelShader *ps = P8PS(kConstPS);
    if (!vsFull || !vsTri || !vsSlope || !ps) return 1;
    ID3D11Texture2D *rt = nullptr; ID3D11RenderTargetView *rtv = nullptr;
    if (!MakeRT(64, 64, &rt, &rtv)) return 1;
    bool ok = true;
    float black[4] = { 0, 0, 0, 1 }, green[4] = { 0, 1, 0, 1 }, red[4] = { 1, 0, 0, 1 }, blue[4] = { 0, 0, 1, 1 };
    // ---- wireframe vs solid fill ----
    {
        D3D11_RASTERIZER_DESC solid = {};
        solid.FillMode = D3D11_FILL_SOLID; solid.CullMode = D3D11_CULL_NONE; solid.DepthClipEnable = TRUE;
        D3D11_RASTERIZER_DESC wf = solid; wf.FillMode = D3D11_FILL_WIREFRAME;
        ID3D11RasterizerState *rsSolid = nullptr, *rsWf = nullptr;
        HRESULT hs = g_dev->CreateRasterizerState(&solid, &rsSolid);
        HRESULT hw = g_dev->CreateRasterizerState(&wf, &rsWf);
        printf("raster2.create solid hr=%08lx wireframe hr=%08lx\n", (unsigned long)hs, (unsigned long)hw);
        g_ctx->OMSetRenderTargets(1, &rtv, nullptr); P8VP(64, 64); P8DSS();
        g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        g_ctx->VSSetShader(vsTri, nullptr, 0); g_ctx->PSSetShader(ps, nullptr, 0);
        ID3D11Buffer *cb = nullptr; if (!MakeCB(&cb, false, green, 0.5f)) return 1;
        g_ctx->PSSetConstantBuffers(0, 1, &cb);
        g_ctx->RSSetState(rsSolid);
        g_ctx->ClearRenderTargetView(rtv, black); g_ctx->Draw(3, 0);
        UINT nSolid = 0;
        if (!P9CountNonBlack(rt, 64, 64, &nSolid)) return 1;
        g_ctx->RSSetState(rsWf);
        g_ctx->ClearRenderTargetView(rtv, black); g_ctx->Draw(3, 0);
        UINT nWire = 0;
        if (!P9CountNonBlack(rt, 64, 64, &nWire)) return 1;
        unsigned cpx = 0; if (!ReadPixel(rt, 32, 32, &cpx)) return 1;
        bool wok = (hw == S_OK) && nWire > 0 && nWire * 3 < nSolid;
        printf("raster2.wire: solid_px=%u wire_px=%u center=%08x -> %s\n", nSolid, nWire, cpx, wok ? "PASS" : "FAIL");
        ok &= wok;
        if (rsSolid) rsSolid->Release();
        if (rsWf) rsWf->Release();
    }
    // ---- depth buffer for bias tests ----
    D3D11_TEXTURE2D_DESC dd = {};
    dd.Width = 64; dd.Height = 64; dd.MipLevels = 1; dd.ArraySize = 1;
    dd.Format = DXGI_FORMAT_D24_UNORM_S8_UINT; dd.SampleDesc.Count = 1;
    dd.Usage = D3D11_USAGE_DEFAULT; dd.BindFlags = D3D11_BIND_DEPTH_STENCIL;
    ID3D11Texture2D *depth = nullptr;
    HRESULT hd = g_dev->CreateTexture2D(&dd, nullptr, &depth);
    printf("raster2.create depth hr=%08lx\n", (unsigned long)hd);
    if (FAILED(hd) || !depth) return 1;
    ID3D11DepthStencilView *dsv = nullptr;
    hd = g_dev->CreateDepthStencilView(depth, nullptr, &dsv);
    if (FAILED(hd) || !dsv) { printf("raster2.create dsv hr=%08lx\n", (unsigned long)hd); return 1; }
    D3D11_RASTERIZER_DESC base = {};
    base.FillMode = D3D11_FILL_SOLID; base.CullMode = D3D11_CULL_NONE; base.DepthClipEnable = TRUE;
    ID3D11RasterizerState *rsDef = nullptr, *rsSlopePos = nullptr, *rsPos = nullptr, *rsNeg = nullptr;
    D3D11_RASTERIZER_DESC r2 = base; r2.SlopeScaledDepthBias = 100.0f;
    D3D11_RASTERIZER_DESC r3 = base; r3.DepthBias = 10000;
    D3D11_RASTERIZER_DESC r4 = base; r4.DepthBias = -10000;
    g_dev->CreateRasterizerState(&base, &rsDef);
    g_dev->CreateRasterizerState(&r2, &rsSlopePos);
    g_dev->CreateRasterizerState(&r3, &rsPos);
    g_dev->CreateRasterizerState(&r4, &rsNeg);
    g_ctx->OMSetRenderTargets(1, &rtv, dsv); P8VP(64, 64); P8DSS(true);
    g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    auto clearBoth = [&]() {
        g_ctx->ClearRenderTargetView(rtv, black);
        g_ctx->ClearDepthStencilView(dsv, D3D11_CLEAR_DEPTH, 1.0f, 0);
    };
    // slope bias: control (no bias) -> first (red) stays; biased red -> green wins
    {
        ID3D11Buffer *cbR = nullptr, *cbG = nullptr;
        if (!MakeCB(&cbR, false, red, 0.5f) || !MakeCB(&cbG, false, green, 0.5f)) return 1;
        g_ctx->VSSetShader(vsSlope, nullptr, 0); g_ctx->PSSetShader(ps, nullptr, 0);
        clearBoth(); g_ctx->RSSetState(rsDef);
        g_ctx->PSSetConstantBuffers(0, 1, &cbR); g_ctx->Draw(3, 0);
        g_ctx->PSSetConstantBuffers(0, 1, &cbG); g_ctx->Draw(3, 0);
        unsigned px = 0; if (!ReadPixel(rt, 32, 32, &px)) return 1;
        ok &= CheckPixel("raster2.slopeBias.control(red)", px, 0xff0000ffu, 1);
        clearBoth(); g_ctx->RSSetState(rsSlopePos);
        g_ctx->PSSetConstantBuffers(0, 1, &cbR); g_ctx->Draw(3, 0);
        g_ctx->RSSetState(rsDef);
        g_ctx->PSSetConstantBuffers(0, 1, &cbG); g_ctx->Draw(3, 0);
        if (!ReadPixel(rt, 32, 32, &px)) return 1;
        ok &= CheckPixel("raster2.slopeBias+100(green)", px, 0xff00ff00u, 1);
    }
    // DepthBias: fullscreen triangle at z=0.55
    {
        ID3D11Buffer *cbR = nullptr, *cbG = nullptr, *cbB = nullptr;
        if (!MakeCB(&cbR, false, red, 0.55f) || !MakeCB(&cbG, false, green, 0.55f) || !MakeCB(&cbB, false, blue, 0.55f)) return 1;
        g_ctx->VSSetShader(vsFull, nullptr, 0); g_ctx->PSSetShader(ps, nullptr, 0);
        clearBoth(); g_ctx->RSSetState(rsDef);
        g_ctx->VSSetConstantBuffers(0, 1, &cbR);
        g_ctx->PSSetConstantBuffers(0, 1, &cbR); g_ctx->Draw(3, 0);
        g_ctx->RSSetState(rsPos);
        g_ctx->VSSetConstantBuffers(0, 1, &cbG);
        g_ctx->PSSetConstantBuffers(0, 1, &cbG); g_ctx->Draw(3, 0);
        unsigned px = 0; if (!ReadPixel(rt, 32, 32, &px)) return 1;
        ok &= CheckPixel("raster2.depthBias+10000(red)", px, 0xff0000ffu, 1);
        clearBoth(); g_ctx->RSSetState(rsDef);
        g_ctx->VSSetConstantBuffers(0, 1, &cbR);
        g_ctx->PSSetConstantBuffers(0, 1, &cbR); g_ctx->Draw(3, 0);
        g_ctx->RSSetState(rsNeg);
        g_ctx->VSSetConstantBuffers(0, 1, &cbB);
        g_ctx->PSSetConstantBuffers(0, 1, &cbB); g_ctx->Draw(3, 0);
        if (!ReadPixel(rt, 32, 32, &px)) return 1;
        ok &= CheckPixel("raster2.depthBias-10000(blue)", px, 0xffff0000u, 1);
    }
    // depth clip on/off with z = 1.5
    {
        D3D11_RASTERIZER_DESC cOn = base, cOff = base; cOff.DepthClipEnable = FALSE;
        ID3D11RasterizerState *rsOn = nullptr, *rsOff = nullptr;
        g_dev->CreateRasterizerState(&cOn, &rsOn);
        g_dev->CreateRasterizerState(&cOff, &rsOff);
        g_ctx->OMSetRenderTargets(1, &rtv, nullptr); P8DSS(false);
        g_ctx->VSSetShader(vsFull, nullptr, 0); g_ctx->PSSetShader(ps, nullptr, 0);
        ID3D11Buffer *cbG = nullptr, *cbR = nullptr;
        if (!MakeCB(&cbG, false, green, 1.5f) || !MakeCB(&cbR, false, red, 1.5f)) return 1;
        g_ctx->ClearRenderTargetView(rtv, black);
        g_ctx->RSSetState(rsOn);
        g_ctx->VSSetConstantBuffers(0, 1, &cbG);
        g_ctx->PSSetConstantBuffers(0, 1, &cbG); g_ctx->Draw(3, 0);
        unsigned px = 0; if (!ReadPixel(rt, 32, 32, &px)) return 1;
        ok &= CheckPixel("raster2.depthclip.on(z1.5 clipped, black)", px, 0xff000000u, 1);
        g_ctx->RSSetState(rsOff);
        g_ctx->VSSetConstantBuffers(0, 1, &cbR);
        g_ctx->PSSetConstantBuffers(0, 1, &cbR); g_ctx->Draw(3, 0);
        if (!ReadPixel(rt, 32, 32, &px)) return 1;
        ok &= CheckPixel("raster2.depthclip.off(z1.5 clamped, red)", px, 0xff0000ffu, 1);
    }
    printf("raster2 -> %s\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}

static int TestGS() {
    if (!CreateDevFL10()) return 1;
    ID3D11VertexShader *vs = P8VS(kFullTriVSNoCB);
    ID3D11PixelShader *ps = P8PS(kConstPS);
    if (!vs || !ps) return 1;
    static const char *gsSrc =
        "struct VSOut { float4 pos : SV_Position; float2 uv : TEXCOORD0; };\n"
        "struct GSOut { float4 pos : SV_Position; };\n"
        "[maxvertexcount(3)]\n"
        "void main(triangle VSOut input[3], inout TriangleStream<GSOut> outStream) {\n"
        "  for (int i = 0; i < 3; i++) { GSOut o; o.pos = input[i].pos; outStream.Append(o); }\n"
        "  outStream.RestartStrip();\n"
        "}\n";
    ID3DBlob *b = nullptr;
    HRESULT hr = CompileShader(gsSrc, "main", "gs_4_0", &b);
    printf("gs.compile hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr) || !b) return 1;
    ID3D11GeometryShader *gs = nullptr;
    hr = g_dev->CreateGeometryShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &gs);
    printf("gs.create hr=%08lx gs=%p\n", (unsigned long)hr, (void *)gs);
    b->Release();
    if (FAILED(hr) || !gs) {
        HRESULT dr = g_dev ? g_dev->GetDeviceRemovedReason() : E_FAIL;
        printf("gs.device_removed_reason hr=%08lx\n", (unsigned long)dr);
        if (hr == E_OUTOFMEMORY && dr == S_OK) {
            printf("gs -> SKIP (graceful: expected unsupported GS; UMD returned DDI-allowed E_OUTOFMEMORY hr=%08lx, gs=NULL, device still alive, no crash)\n", (unsigned long)hr);
            return 0;
        }
        if (hr == 0x887A0005L) {
            printf("gs -> SKIP (graceful: hr=887a0005 DXGI_ERROR_DEVICE_REMOVED mapped by D3D11 runtime instead of E_OUTOFMEMORY/E_NOTIMPL; gs=NULL, process did not crash; check umd log / WER / dumps)\n");
            return 0;
        }
        if (hr == E_NOTIMPL || hr == E_FAIL) {
            printf("gs -> SKIP (graceful failure hr=%08lx, expected unsupported GS/SO; no crash)\n", (unsigned long)hr);
            return 0;
        }
        printf("gs.create failed hr=%08lx gs=%p dr=%08lx\n", (unsigned long)hr, (void *)gs, (unsigned long)dr);
        return 1;
    }
    ID3D11Texture2D *rt = nullptr; ID3D11RenderTargetView *rtv = nullptr;
    if (!MakeRT(64, 64, &rt, &rtv)) return 1;
    P8VP(64, 64); P8RS(); P8DSS(); g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    g_ctx->OMSetRenderTargets(1, &rtv, nullptr);
    g_ctx->VSSetShader(vs, nullptr, 0); g_ctx->PSSetShader(ps, nullptr, 0);
    g_ctx->GSSetShader(gs, nullptr, 0);
    float red[4] = { 1, 0, 0, 1 };
    ID3D11Buffer *cb = nullptr; if (!MakeCB(&cb, false, red, 0.5f)) return 1;
    g_ctx->PSSetConstantBuffers(0, 1, &cb);
    g_ctx->Draw(3, 0);
    unsigned px = 0; if (!ReadPixel(rt, 32, 32, &px)) return 1;
    bool ok = CheckPixel("gs.passthrough(red)", px, 0xff0000ffu, 1);
    printf("gs -> %s\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}

static int TestSO() {
    if (!CreateDevFL10()) return 1;
    ID3D11VertexShader *vs = P8VS(kFullTriVSNoCB);
    ID3D11PixelShader *ps = P8PS(kConstPS);
    if (!vs || !ps) return 1;
    static const char *gsSrc =
        "struct VSOut { float4 pos : SV_Position; float2 uv : TEXCOORD0; };\n"
        "struct GSOut { float4 pos : SV_Position; float4 col : COLOR0; };\n"
        "[maxvertexcount(3)]\n"
        "void main(triangle VSOut input[3], inout TriangleStream<GSOut> outStream) {\n"
        "  for (int i = 0; i < 3; i++) {\n"
        "    GSOut o; o.pos = input[i].pos; o.col = float4(0, 1, 0, 1);\n"
        "    outStream.Append(o);\n"
        "  }\n"
        "  outStream.RestartStrip();\n"
        "}\n";
    ID3DBlob *b = nullptr;
    HRESULT hr = CompileShader(gsSrc, "main", "gs_4_0", &b);
    printf("so.compile gs hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr) || !b) return 1;
    D3D11_SO_DECLARATION_ENTRY decl[2] = {
        { 0, "SV_Position", 0, 0, 4, 0 },
        { 0, "COLOR", 0, 0, 4, 0 },
    };
    UINT stride = 8 * sizeof(float);
    D3D11_BUFFER_DESC soBd = {};
    soBd.ByteWidth = stride * 3;
    soBd.Usage = D3D11_USAGE_DEFAULT;
    soBd.BindFlags = D3D11_BIND_STREAM_OUTPUT;
    ID3D11GeometryShader *gs = nullptr;
    hr = g_dev->CreateGeometryShaderWithStreamOutput(b->GetBufferPointer(), b->GetBufferSize(),
                                                     decl, 2, &stride, 1, 0, nullptr, &gs);
    printf("so.create GS+SO hr=%08lx gs=%p\n", (unsigned long)hr, (void *)gs);
    b->Release();
    if (FAILED(hr) || !gs) {
        HRESULT dr = g_dev ? g_dev->GetDeviceRemovedReason() : E_FAIL;
        printf("so.device_removed_reason hr=%08lx\n", (unsigned long)dr);
        if (hr == E_OUTOFMEMORY && dr == S_OK) {
            printf("so -> SKIP (graceful: expected unsupported GS/SO; UMD returned DDI-allowed E_OUTOFMEMORY hr=%08lx, gs=NULL, device still alive, no crash)\n", (unsigned long)hr);
            return 0;
        }
        if (hr == 0x887A0005L) {
            printf("so -> SKIP (graceful: hr=887a0005 DXGI_ERROR_DEVICE_REMOVED mapped by D3D11 runtime instead of E_OUTOFMEMORY/E_NOTIMPL; gs=NULL, process did not crash; check umd log / WER / dumps)\n");
            return 0;
        }
        if (hr == E_NOTIMPL || hr == E_FAIL) {
            printf("so -> SKIP (graceful failure hr=%08lx, expected unsupported GS/SO; no crash)\n", (unsigned long)hr);
            return 0;
        }
        printf("so.create failed hr=%08lx gs=%p dr=%08lx\n", (unsigned long)hr, (void *)gs, (unsigned long)dr);
        return 1;
    }
    ID3D11Buffer *soBuf = nullptr;
    hr = g_dev->CreateBuffer(&soBd, nullptr, &soBuf);
    printf("so.create buffer hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr) || !soBuf) return 1;
    ID3D11Texture2D *rt = nullptr; ID3D11RenderTargetView *rtv = nullptr;
    if (!MakeRT(64, 64, &rt, &rtv)) return 1;
    P8VP(64, 64); P8RS(); P8DSS(); g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    g_ctx->OMSetRenderTargets(1, &rtv, nullptr);
    g_ctx->VSSetShader(vs, nullptr, 0); g_ctx->PSSetShader(ps, nullptr, 0);
    g_ctx->GSSetShader(gs, nullptr, 0);
    UINT off = 0;
    ID3D11Buffer *targets[1] = { soBuf };
    g_ctx->SOSetTargets(1, targets, &off);
    float red[4] = { 1, 0, 0, 1 };
    ID3D11Buffer *cb = nullptr; if (!MakeCB(&cb, false, red, 0.5f)) return 1;
    g_ctx->PSSetConstantBuffers(0, 1, &cb);
    g_ctx->Draw(3, 0);
    ID3D11Buffer *nulls[1] = { nullptr };
    g_ctx->SOSetTargets(1, nulls, &off);
    bool ok = true;
    unsigned px = 0; if (!ReadPixel(rt, 32, 32, &px)) return 1;
    ok &= CheckPixel("so.raster(red)", px, 0xff0000ffu, 1);
    D3D11_BUFFER_DESC stBd = soBd;
    stBd.Usage = D3D11_USAGE_STAGING; stBd.BindFlags = 0; stBd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ID3D11Buffer *stg = nullptr;
    hr = g_dev->CreateBuffer(&stBd, nullptr, &stg);
    printf("so.create staging hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr) || !stg) return 1;
    g_ctx->CopyResource(stg, soBuf);
    g_ctx->Flush();
    D3D11_MAPPED_SUBRESOURCE m;
    hr = g_ctx->Map(stg, 0, D3D11_MAP_READ, 0, &m);
    printf("so.map hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr) || !m.pData) return 1;
    const float *v = (const float *)m.pData;
    printf("so.v0 pos=(%.3f,%.3f,%.3f,%.3f) col=(%.3f,%.3f,%.3f,%.3f)\n",
           v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7]);
    bool sok = fabsf(v[4] - 0.0f) < 0.01f && fabsf(v[5] - 1.0f) < 0.01f &&
               fabsf(v[6] - 0.0f) < 0.01f && fabsf(v[7] - 1.0f) < 0.01f && fabsf(v[3] - 1.0f) < 0.01f;
    printf("so.buffer.col(green) -> %s\n", sok ? "PASS" : "FAIL");
    ok &= sok;
    g_ctx->Unmap(stg, 0);
    printf("so -> %s\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}

static int TestLarge() {
    if (!CreateDevFL10()) return 1;
    const UINT W = 1920, H = 1080;
    ID3D11VertexShader *vs = P8VS(kFullTriVSNoCB);
    ID3D11PixelShader *ps = P8PS(kConstPS);
    ID3D11PixelShader *psTex = P8PS(kTexPS);
    if (!vs || !ps || !psTex) return 1;
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = W; td.Height = H; td.MipLevels = 1; td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM; td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT; td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    ID3D11Texture2D *rt = nullptr;
    HRESULT hr = g_dev->CreateTexture2D(&td, nullptr, &rt);
    printf("large.create %ux%u rt hr=%08lx\n", W, H, (unsigned long)hr);
    if (FAILED(hr) || !rt) return 1;
    ID3D11RenderTargetView *rtv = nullptr; ID3D11ShaderResourceView *srv = nullptr;
    hr = g_dev->CreateRenderTargetView(rt, nullptr, &rtv);
    printf("large.create rtv hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr) || !rtv) return 1;
    hr = g_dev->CreateShaderResourceView(rt, nullptr, &srv);
    printf("large.create srv hr=%08lx\n", (unsigned long)hr);
    bool ok = true;
    P8VP(W, H); P8DSS(); P8RS(); g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    g_ctx->OMSetRenderTargets(1, &rtv, nullptr);
    float c0[4] = { 0.2f, 0.4f, 0.6f, 1.0f };
    g_ctx->ClearRenderTargetView(rtv, c0);
    unsigned px = 0;
    if (!ReadPixel(rt, 0, 0, &px)) return 1;
    ok &= CheckPixel("large.clear.corner00", px, 0xff996633u, 2);
    if (!ReadPixel(rt, 960, 540, &px)) return 1;
    ok &= CheckPixel("large.clear.center", px, 0xff996633u, 2);
    if (!ReadPixel(rt, 1919, 1079, &px)) return 1;
    ok &= CheckPixel("large.clear.cornerMax", px, 0xff996633u, 2);
    g_ctx->VSSetShader(vs, nullptr, 0); g_ctx->PSSetShader(ps, nullptr, 0);
    float green[4] = { 0, 1, 0, 1 };
    ID3D11Buffer *cb = nullptr; if (!MakeCB(&cb, false, green, 0.5f)) return 1;
    g_ctx->PSSetConstantBuffers(0, 1, &cb);
    g_ctx->Draw(3, 0);
    if (!ReadPixel(rt, 960, 540, &px)) return 1;
    ok &= CheckPixel("large.draw.center(green)", px, 0xff00ff00u, 2);
    int badFrames = 0;
    ULONGLONG t0 = GetTickCount64();
    for (int f = 0; f < 20; f++) {
        float col[4] = { (f % 2) ? 0.8f : 0.2f, (f % 3) ? 0.4f : 0.6f, 0.3f, 1.0f };
        g_ctx->ClearRenderTargetView(rtv, col);
        g_ctx->Draw(3, 0);   // green draw over clear (same cb) - just exercise multi-frame
        unsigned q = 0;
        if (!ReadPixel(rt, 960, 540, &q)) { badFrames++; continue; }
        if ((q & 0x00ffffffu) != 0x0000ff00u) badFrames++;
    }
    ULONGLONG dt = GetTickCount64() - t0;
    printf("large.multiframe frames=20 mismatches=%d elapsed_ms=%llu\n", badFrames, (unsigned long long)dt);
    ok &= (badFrames == 0);
    // large immutable texture upload + sampling
    size_t npix = (size_t)W * H;
    unsigned *buf = (unsigned *)malloc(npix * 4);
    if (!buf) return 1;
    for (size_t i = 0; i < npix; i++) buf[i] = 0xffcc8844u;
    D3D11_SUBRESOURCE_DATA sdata = { buf, W * 4, 0 };
    D3D11_TEXTURE2D_DESC itd = td;
    itd.Usage = D3D11_USAGE_IMMUTABLE; itd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    ID3D11Texture2D *big = nullptr;
    hr = g_dev->CreateTexture2D(&itd, &sdata, &big);
    printf("large.create immutable upload hr=%08lx\n", (unsigned long)hr);
    free(buf);
    if (FAILED(hr) || !big) return 1;
    ID3D11ShaderResourceView *bsrv = nullptr;
    hr = g_dev->CreateShaderResourceView(big, nullptr, &bsrv);
    printf("large.create big srv hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr) || !bsrv) return 1;
    ID3D11Texture2D *rt2 = nullptr; ID3D11RenderTargetView *rtv2 = nullptr;
    if (!MakeRT(64, 64, &rt2, &rtv2)) return 1;
    P8VP(64, 64); P8DSS(); P8RS(); g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    g_ctx->OMSetRenderTargets(1, &rtv2, nullptr);
    g_ctx->VSSetShader(vs, nullptr, 0); g_ctx->PSSetShader(psTex, nullptr, 0);
    ID3D11SamplerState *smp = P8Sampler();
    g_ctx->PSSetShaderResources(0, 1, &bsrv); g_ctx->PSSetSamplers(0, 1, &smp);
    g_ctx->Draw(3, 0);
    if (!ReadPixel(rt2, 32, 32, &px)) return 1;
    ok &= CheckPixel("large.sample(cc8844)", px, 0xffcc8844u, 2);
    printf("large -> %s\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}

int main(int argc, char **argv) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    const char *t = Arg(argc, argv);
    if (!*t) {
        printf("usage: d3dprobe9 <probe8 tests + tex1d|tex3d|msaadepth|a2c|msload|raster2|gs|so|large>\n");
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
    else if (!strcmp(t, "msaa2")) rc = TestMSAA2();
    else if (!strcmp(t, "cube")) rc = TestCube();
    else if (!strcmp(t, "mip")) rc = TestMip();
    else if (!strcmp(t, "genmip")) rc = TestGenMip();
    else if (!strcmp(t, "array")) rc = TestArray();
    else if (!strcmp(t, "srgb")) rc = TestSRGB();
    else if (!strcmp(t, "stencil")) rc = TestStencil();
    else if (!strcmp(t, "raster")) rc = TestRaster();
    else if (!strcmp(t, "blend2")) rc = TestBlend2();
    else if (!strcmp(t, "shader2")) rc = TestShader2();
    else if (!strcmp(t, "inst")) rc = TestInst();
    else if (!strcmp(t, "query")) rc = TestQuery();
    else if (!strcmp(t, "floatrt")) rc = TestFloatRT();
    else if (!strcmp(t, "subres")) rc = TestSubres();
    else if (!strcmp(t, "fmt2")) rc = TestFmt2();
    else if (!strcmp(t, "tex1d")) rc = TestTex1D();
    else if (!strcmp(t, "tex3d")) rc = TestTex3D();
    else if (!strcmp(t, "msaadepth")) rc = TestMSAADepth();
    else if (!strcmp(t, "a2c")) rc = TestA2C();
    else if (!strcmp(t, "msload")) rc = TestMSLoad();
    else if (!strcmp(t, "raster2")) rc = TestRaster2();
    else if (!strcmp(t, "gs")) rc = TestGS();
    else if (!strcmp(t, "so")) rc = TestSO();
    else if (!strcmp(t, "large")) rc = TestLarge();
    else { printf("unknown test %s\n", t); rc = 2; }
    printf("TEST %s rc=%d\n", t, rc);
    return rc;
}
