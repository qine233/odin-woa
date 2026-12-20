// gpuprobe - GPU stack diagnostic probe (no CRT, runs as ARM64 or x64 on WoA)
// Tests: identity, DXGI adapters, D3D11 device matrix, shaders, swapchain,
//        D3D9/9Ex, OpenGL, MF hardware MFTs, D3D11 Video, ANGLE (x64 DLLs).
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d11.h>
#include <d3d11_1.h>
#include <dxgi1_2.h>
#include <d3d9.h>
#include <mfapi.h>
#include <mfobjects.h>
#include <stdarg.h>

// ---------------------------------------------------------------- CRT-free
extern "C" {
void* __cdecl memset(void* d, int c, size_t n) {
    unsigned char* p = (unsigned char*)d;
    while (n--) *p++ = (unsigned char)c;
    return d;
}
void* __cdecl memcpy(void* d, const void* s, size_t n) {
    unsigned char* p = (unsigned char*)d;
    const unsigned char* q = (const unsigned char*)s;
    while (n--) *p++ = *q++;
    return d;
}
int _fltused = 1;
}

static HANDLE g_out = INVALID_HANDLE_VALUE;

static void WriteStr(const char* s) {
    DWORD len = 0;
    while (s[len]) len++;
    DWORD wr = 0;
    if (g_out != INVALID_HANDLE_VALUE && len) WriteFile(g_out, s, len, &wr, NULL);
}

static char* AppendStr(char* p, const char* s) { while (*s) *p++ = *s++; return p; }

static char* AppendUInt(char* p, unsigned long long v, int base, int width, char pad) {
    char tmp[32]; int n = 0;
    if (v == 0) tmp[n++] = '0';
    while (v) {
        unsigned d = (unsigned)(v % (unsigned)base);
        tmp[n++] = (char)(d < 10 ? '0' + d : 'a' + d - 10);
        v /= (unsigned)base;
    }
    while (n < width) tmp[n++] = pad;
    while (n) *p++ = tmp[--n];
    return p;
}

static void OutFmt(const char* fmt, ...) {
    char buf[1024];
    char* p = buf;
    char* end = buf + sizeof(buf) - 2;
    va_list ap;
    va_start(ap, fmt);
    for (; *fmt && p < end; fmt++) {
        if (*fmt != '%') { *p++ = *fmt; continue; }
        fmt++;
        char pad = ' ';
        int left = 0;
        int width = 0;
        if (*fmt == '-') { left = 1; fmt++; }
        if (*fmt == '0') { pad = '0'; fmt++; }
        while (*fmt >= '0' && *fmt <= '9') { width = width * 10 + (*fmt - '0'); fmt++; }
        int lng = 0;
        while (*fmt == 'l') { lng++; fmt++; }
        if (*fmt == 's') {
            const char* s = va_arg(ap, const char*);
            if (!s) s = "(null)";
            int slen = 0; while (s[slen]) slen++;
            if (!left) { int i; for (i = slen; i < width && p < end; i++) *p++ = ' '; }
            while (*s && p < end) *p++ = *s++;
            if (left) { int i; for (i = slen; i < width && p < end; i++) *p++ = ' '; }
        } else if (*fmt == 'c') {
            *p++ = (char)va_arg(ap, int);
        } else if (*fmt == 'd') {
            long long v = (lng >= 2) ? va_arg(ap, long long) : (long long)va_arg(ap, int);
            char* start = p;
            if (v < 0) { *p++ = '-'; v = -v; }
            p = AppendUInt(p, (unsigned long long)v, 10, width, pad);
            if (left) { int n = (int)(p - start); while (n < width && p < end) { *p++ = ' '; n++; } }
        } else if (*fmt == 'u') {
            unsigned long long v = (lng >= 2) ? va_arg(ap, unsigned long long) : (unsigned long long)va_arg(ap, unsigned int);
            char* start = p;
            p = AppendUInt(p, v, 10, width, pad);
            if (left) { int n = (int)(p - start); while (n < width && p < end) { *p++ = ' '; n++; } }
        } else if (*fmt == 'x' || *fmt == 'X') {
            unsigned long long v = (lng >= 2) ? va_arg(ap, unsigned long long) : (unsigned long long)va_arg(ap, unsigned int);
            char* start = p;
            p = AppendUInt(p, v, 16, width, pad);
            if (left) { int n = (int)(p - start); while (n < width && p < end) { *p++ = ' '; n++; } }
        } else if (*fmt == 'p') {
            unsigned long long v = (unsigned long long)(unsigned long long)(size_t)va_arg(ap, void*);
            *p++ = '0'; *p++ = 'x';
            p = AppendUInt(p, v, 16, 0, '0');
        } else if (*fmt == '%') {
            *p++ = '%';
        }
    }
    va_end(ap);
    *p = 0;
    WriteStr(buf);
}

static void WideToAscii(const wchar_t* w, char* out, int outsz) {
    int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, out, outsz, NULL, NULL);
    if (n <= 0 && outsz > 0) out[0] = 0;
    out[outsz - 1] = 0;
}

static const char* GuidStr(const GUID& g, char* buf) {
    // {xxxxxxxx-xxxx-xxxx-xxxx-xxxxxxxxxxxx}
    static const char hex[] = "0123456789abcdef";
    char* p = buf;
    *p++ = '{';
    unsigned long d1 = g.Data1;
    for (int i = 7; i >= 0; i--) *p++ = hex[(d1 >> (i * 4)) & 0xF];
    *p++ = '-';
    for (int i = 3; i >= 0; i--) *p++ = hex[(g.Data2 >> (i * 4)) & 0xF];
    *p++ = '-';
    for (int i = 3; i >= 0; i--) *p++ = hex[(g.Data3 >> (i * 4)) & 0xF];
    *p++ = '-';
    for (int i = 0; i < 2; i++) { *p++ = hex[(g.Data4[i] >> 4) & 0xF]; *p++ = hex[g.Data4[i] & 0xF]; }
    *p++ = '-';
    for (int i = 2; i < 8; i++) { *p++ = hex[(g.Data4[i] >> 4) & 0xF]; *p++ = hex[g.Data4[i] & 0xF]; }
    *p++ = '}'; *p = 0;
    return buf;
}

// ---------------------------------------------------------------- globals
static HWND g_hwnd = NULL;
static HMODULE g_d3dcompiler = NULL;
static void* g_pD3DCompile = NULL;
static HMODULE g_dxgi = NULL;
static IDXGIFactory1* g_fac1 = NULL;
static IDXGIFactory2* g_fac2 = NULL;
static IDXGIAdapter1* g_adreno = NULL;
static IDXGIAdapter1* g_adapter0 = NULL;
static bool g_did_swap = false;

static LRESULT CALLBACK WndProcA(HWND h, UINT m, WPARAM w, LPARAM l) {
    return DefWindowProcA(h, m, w, l);
}

static bool MakeHiddenWindow() {
    WNDCLASSA wc;
    memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc = WndProcA;
    wc.hInstance = GetModuleHandleA(NULL);
    wc.lpszClassName = "OdinGpuProbeWnd";
    RegisterClassA(&wc);
    g_hwnd = CreateWindowExA(0, "OdinGpuProbeWnd", "probe", WS_OVERLAPPEDWINDOW,
                             0, 0, 64, 64, NULL, NULL, wc.hInstance, NULL);
    return g_hwnd != NULL;
}

// ---------------------------------------------------------------- identity
static void TestIdentity() {
    OutFmt("== identity ==\n");
    HMODULE k32 = GetModuleHandleA("kernel32.dll");
    typedef BOOL (WINAPI *PFN_IsWow64Process2)(HANDLE, USHORT*, USHORT*);
    PFN_IsWow64Process2 p = (PFN_IsWow64Process2)GetProcAddress(k32, "IsWow64Process2");
    if (p) {
        USHORT pm = 0, nm = 0;
        BOOL ok = p(GetCurrentProcess(), &pm, &nm);
        OutFmt("IsWow64Process2 ok=%d proc_machine=0x%04x native_machine=0x%04x\n", ok, pm, nm);
    } else {
        OutFmt("IsWow64Process2 not available\n");
    }
    char path[MAX_PATH];
    DWORD n = GetModuleFileNameA(NULL, path, sizeof(path));
    OutFmt("exe path (%lu): %s\n", (unsigned long)n, path);
}

// ---------------------------------------------------------------- DXGI
static void TestDXGI() {
    OutFmt("== dxgi ==\n");
    g_dxgi = LoadLibraryA("dxgi.dll");
    OutFmt("LoadLibrary dxgi.dll -> %p err=%lu\n", g_dxgi, (unsigned long)GetLastError());
    if (!g_dxgi) return;
    typedef HRESULT (WINAPI *PFN_CreateDXGIFactory1)(REFIID, void**);
    PFN_CreateDXGIFactory1 pCreate1 = (PFN_CreateDXGIFactory1)GetProcAddress(g_dxgi, "CreateDXGIFactory1");
    OutFmt("CreateDXGIFactory1 ptr=%p\n", (void*)pCreate1);
    if (!pCreate1) return;
    HRESULT hr = pCreate1(__uuidof(IDXGIFactory1), (void**)&g_fac1);
    OutFmt("CreateDXGIFactory1 hr=%08lx fac=%p\n", (unsigned long)hr, g_fac1);
    if (FAILED(hr) || !g_fac1) return;
    OutFmt("IsCurrent=%d\n", g_fac1->IsCurrent());
    g_fac1->QueryInterface(__uuidof(IDXGIFactory2), (void**)&g_fac2);
    OutFmt("QI IDXGIFactory2 fac2=%p\n", g_fac2);

    IDXGIAdapter1* a = NULL;
    for (UINT i = 0; i < 8; i++) {
        hr = g_fac1->EnumAdapters1(i, &a);
        if (hr == DXGI_ERROR_NOT_FOUND) { OutFmt("adapter %u: NOT_FOUND\n", i); break; }
        OutFmt("adapter %u: EnumAdapters1 hr=%08lx ptr=%p\n", i, (unsigned long)hr, a);
        if (FAILED(hr) || !a) break;
        DXGI_ADAPTER_DESC1 d;
        memset(&d, 0, sizeof(d));
        a->GetDesc1(&d);
        char desc[256];
        WideToAscii(d.Description, desc, sizeof(desc));
        OutFmt("  desc=%s vendor=%04x device=%04x subsys=%08x rev=%u\n", desc,
               (unsigned)d.VendorId, (unsigned)d.DeviceId, (unsigned)d.SubSysId, (unsigned)d.Revision);
        OutFmt("  vram=%llu sysmem=%llu shared=%llu luid=%08lx:%08lx flags=0x%x\n",
               (unsigned long long)d.DedicatedVideoMemory,
               (unsigned long long)d.DedicatedSystemMemory,
               (unsigned long long)d.SharedSystemMemory,
               (unsigned long)d.AdapterLuid.LowPart, (unsigned long)d.AdapterLuid.HighPart,
               (unsigned)d.Flags);
        bool isAdreno = (d.VendorId == 0x4d4f4351) || (d.VendorId == 0x5143);
        if (isAdreno && !g_adreno) g_adreno = a;
        else if (!g_adapter0) g_adapter0 = a;
        else a->Release();
    }
    // fallback: use adapter 0 as Adreno if not matched by vendor (avoid double release bookkeeping)
    if (!g_adreno) { g_adreno = g_adapter0; OutFmt("adreno: fallback adapter0=%p\n", g_adreno); }
    else OutFmt("adreno: using %p\n", g_adreno);
}

// ---------------------------------------------------------------- D3D11
static void TestShaders(ID3D11Device* dev, const char* tag) {
    if (!g_d3dcompiler) {
        g_d3dcompiler = LoadLibraryA("D3DCompiler_47.dll");
        if (!g_d3dcompiler) g_d3dcompiler = LoadLibraryA("C:\\Program Files\\miHoYo Launcher\\1.20.1.392\\d3dcompiler_47.dll");
        if (g_d3dcompiler) g_pD3DCompile = (void*)GetProcAddress(g_d3dcompiler, "D3DCompile");
    }
    OutFmt("  [%s] d3dcompiler=%p D3DCompile=%p\n", tag, g_d3dcompiler, g_pD3DCompile);
    if (!g_pD3DCompile) return;
    typedef HRESULT (WINAPI *PFN_D3DCompile)(LPCVOID, SIZE_T, LPCSTR, const D3D_SHADER_MACRO*, ID3DInclude*,
                                             LPCSTR, LPCSTR, UINT, UINT, ID3DBlob**, ID3DBlob**);
    PFN_D3DCompile pCompile = (PFN_D3DCompile)g_pD3DCompile;
    static const char* vsSrc = "float4 main(float2 p : POSITION) : SV_Position { return float4(p, 0.0, 1.0); }\n";
    static const char* psSrc = "float4 main(float4 p : SV_Position) : SV_Target { return float4(1, 0, 0, 1); }\n";
    static const char* vsT[] = { "vs_4_0", "vs_5_0", "vs_4_0_level_9_3" };
    static const char* psT[] = { "ps_4_0", "ps_5_0", "ps_4_0_level_9_3" };
    for (int i = 0; i < 3; i++) {
        ID3DBlob* b = NULL; ID3DBlob* err = NULL;
        SIZE_T vsLen = 0; while (vsSrc[vsLen]) vsLen++;
        HRESULT hr = pCompile(vsSrc, vsLen, "p", NULL, NULL, "main", vsT[i], 0, 0, &b, &err);
        OutFmt("    %s compile(vs) hr=%08lx size=%lu\n", vsT[i], (unsigned long)hr, b ? (unsigned long)b->GetBufferSize() : 0UL);
        if (SUCCEEDED(hr) && b) {
            ID3D11VertexShader* s = NULL;
            HRESULT hr2 = dev->CreateVertexShader(b->GetBufferPointer(), b->GetBufferSize(), NULL, &s);
            OutFmt("    %s CreateVertexShader hr=%08lx s=%p\n", vsT[i], (unsigned long)hr2, s);
            if (s) s->Release();
        }
        if (b) b->Release(); if (err) err->Release();
        b = NULL; err = NULL;
        SIZE_T psLen = 0; while (psSrc[psLen]) psLen++;
        hr = pCompile(psSrc, psLen, "p", NULL, NULL, "main", psT[i], 0, 0, &b, &err);
        OutFmt("    %s compile(ps) hr=%08lx size=%lu\n", psT[i], (unsigned long)hr, b ? (unsigned long)b->GetBufferSize() : 0UL);
        if (SUCCEEDED(hr) && b) {
            ID3D11PixelShader* s = NULL;
            HRESULT hr2 = dev->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), NULL, &s);
            OutFmt("    %s CreatePixelShader hr=%08lx s=%p\n", psT[i], (unsigned long)hr2, s);
            if (s) s->Release();
        }
        if (b) b->Release(); if (err) err->Release();
    }
}

static void TestSwapChain(ID3D11Device* dev, const char* tag) {
    if (g_did_swap || !g_fac2 || !g_hwnd) return;
    g_did_swap = true;
    OutFmt("  [%s] swapchain tests (hwnd=%p)\n", tag, g_hwnd);
    struct { const char* name; DXGI_SWAP_EFFECT eff; UINT count; DXGI_FORMAT fmt; } cases[] = {
        { "FLIP_DISCARD BGRA8", DXGI_SWAP_EFFECT_FLIP_DISCARD, 2, DXGI_FORMAT_B8G8R8A8_UNORM },
        { "FLIP_SEQUENTIAL BGRA8", DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL, 2, DXGI_FORMAT_B8G8R8A8_UNORM },
        { "DISCARD BGRA8", DXGI_SWAP_EFFECT_DISCARD, 1, DXGI_FORMAT_B8G8R8A8_UNORM },
        { "FLIP_DISCARD RGBA8", DXGI_SWAP_EFFECT_FLIP_DISCARD, 2, DXGI_FORMAT_R8G8B8A8_UNORM },
    };
    for (int i = 0; i < 4; i++) {
        DXGI_SWAP_CHAIN_DESC1 sd;
        memset(&sd, 0, sizeof(sd));
        sd.Width = 64; sd.Height = 64; sd.Format = cases[i].fmt;
        sd.SampleDesc.Count = 1;
        sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        sd.BufferCount = cases[i].count;
        sd.Scaling = DXGI_SCALING_STRETCH;
        sd.SwapEffect = cases[i].eff;
        IDXGISwapChain1* sc = NULL;
        HRESULT hr = g_fac2->CreateSwapChainForHwnd(dev, g_hwnd, &sd, NULL, NULL, &sc);
        OutFmt("    %s: CreateSwapChainForHwnd hr=%08lx sc=%p\n", cases[i].name, (unsigned long)hr, sc);
        if (SUCCEEDED(hr) && sc) {
            ID3D11Texture2D* bb = NULL;
            hr = sc->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&bb);
            OutFmt("    %s: GetBuffer hr=%08lx tex=%p\n", cases[i].name, (unsigned long)hr, bb);
            if (SUCCEEDED(hr) && bb) {
                ID3D11RenderTargetView* rtv = NULL;
                hr = dev->CreateRenderTargetView(bb, NULL, &rtv);
                OutFmt("    %s: CreateRTV hr=%08lx rtv=%p\n", cases[i].name, (unsigned long)hr, rtv);
                if (rtv) {
                    float red[4] = { 1.0f, 0.0f, 0.0f, 1.0f };
                    ID3D11DeviceContext* ctx = NULL;
                    dev->GetImmediateContext(&ctx);
                    if (ctx) {
                        ctx->ClearRenderTargetView(rtv, red);
                        ctx->Flush();
                        ctx->Release();
                    }
                    rtv->Release();
                }
                bb->Release();
            }
            hr = sc->Present(0, 0);
            UINT last = 0;
            sc->GetLastPresentCount(&last);
            OutFmt("    %s: Present hr=%08lx last_present=%u\n", cases[i].name, (unsigned long)hr, last);
            hr = sc->Present(1, 0);
            OutFmt("    %s: Present(1) hr=%08lx\n", cases[i].name, (unsigned long)hr);
            sc->Release();
        }
    }
}

static void TestD3D11Video(ID3D11Device* dev, const char* tag) {
    OutFmt("  [%s] video device test\n", tag);
    ID3D11VideoDevice* vd = NULL;
    HRESULT hr = dev->QueryInterface(__uuidof(ID3D11VideoDevice), (void**)&vd);
    OutFmt("    QI ID3D11VideoDevice hr=%08lx vd=%p\n", (unsigned long)hr, vd);
    if (SUCCEEDED(hr) && vd) {
        UINT n = vd->GetVideoDecoderProfileCount();
        OutFmt("    GetVideoDecoderProfileCount=%u\n", n);
        for (UINT i = 0; i < n && i < 32; i++) {
            GUID g;
            memset(&g, 0, sizeof(g));
            hr = vd->GetVideoDecoderProfile(i, &g);
            char gb[48];
            OutFmt("      profile[%u] hr=%08lx %s\n", i, (unsigned long)hr, GuidStr(g, gb));
        }
        static const GUID h264 = { 0x1b81be68, 0xa0c7, 0x11d3, { 0xb9, 0x84, 0x00, 0xc0, 0x4f, 0x2e, 0x73, 0xc5 } };
        static const GUID hevc = { 0x5b11d51b, 0x2f4c, 0x4452, { 0xbc, 0xc3, 0x09, 0xf2, 0xa1, 0x16, 0x0c, 0xc0 } };
        BOOL ok = FALSE;
        hr = vd->CheckVideoDecoderFormat(&h264, DXGI_FORMAT_NV12, &ok);
        OutFmt("    CheckVideoDecoderFormat(H264_VLD_NOFGT, NV12) hr=%08lx ok=%d\n", (unsigned long)hr, ok);
        ok = FALSE;
        hr = vd->CheckVideoDecoderFormat(&hevc, DXGI_FORMAT_NV12, &ok);
        OutFmt("    CheckVideoDecoderFormat(HEVC_VLD_MAIN, NV12) hr=%08lx ok=%d\n", (unsigned long)hr, ok);
        D3D11_VIDEO_PROCESSOR_CONTENT_DESC cd;
        memset(&cd, 0, sizeof(cd));
        cd.InputFrameFormat = D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE;
        cd.InputWidth = 1920; cd.InputHeight = 1080;
        cd.OutputWidth = 1920; cd.OutputHeight = 1080;
        cd.Usage = D3D11_VIDEO_USAGE_PLAYBACK_NORMAL;
        ID3D11VideoProcessorEnumerator* vpe = NULL;
        hr = vd->CreateVideoProcessorEnumerator(&cd, &vpe);
        OutFmt("    CreateVideoProcessorEnumerator hr=%08lx vpe=%p\n", (unsigned long)hr, vpe);
        if (vpe) vpe->Release();
        vd->Release();
    }
}

static void InspectDevice(ID3D11Device* dev, D3D_FEATURE_LEVEL fl, const char* tag, UINT flags) {
    OutFmt("  [%s] device=%p fl=0x%x flags=0x%x\n", tag, dev, (unsigned)fl, flags);
    // QI checks
    struct { const char* name; const GUID* iid; } qis[] = {
        { "IDXGIDevice", &__uuidof(IDXGIDevice) },
        { "IDXGIDevice1", &__uuidof(IDXGIDevice1) },
        { "IDXGIDevice2", &__uuidof(IDXGIDevice2) },
        { "ID3D10Multithread", &__uuidof(ID3D10Multithread) },
        { "ID3D11Device1", &__uuidof(ID3D11Device1) },
        { "ID3D11VideoDevice", &__uuidof(ID3D11VideoDevice) },
        { "ID3D11VideoContext", &__uuidof(ID3D11VideoContext) },
    };
    for (int i = 0; i < 7; i++) {
        void* p = NULL;
        HRESULT hr = dev->QueryInterface(*qis[i].iid, &p);
        OutFmt("    QI %-20s hr=%08lx%s\n", qis[i].name, (unsigned long)hr, SUCCEEDED(hr) ? " OK" : "");
        if (p) ((IUnknown*)p)->Release();
    }
    // Feature support
    {
        D3D11_FEATURE_DATA_THREADING t; memset(&t, 0, sizeof(t));
        HRESULT hr = dev->CheckFeatureSupport(D3D11_FEATURE_THREADING, &t, sizeof(t));
        OutFmt("    Threading hr=%08lx concurrent=%d cmdlists=%d\n", (unsigned long)hr, t.DriverConcurrentCreates, t.DriverCommandLists);
        D3D11_FEATURE_DATA_D3D10_X_HARDWARE_OPTIONS x; memset(&x, 0, sizeof(x));
        hr = dev->CheckFeatureSupport(D3D11_FEATURE_D3D10_X_HARDWARE_OPTIONS, &x, sizeof(x));
        OutFmt("    D3D10_X_HW_OPTIONS hr=%08lx cs4x=%d\n", (unsigned long)hr, x.ComputeShaders_Plus_RawAndStructuredBuffers_Via_Shader_4_x);
        D3D11_FEATURE_DATA_DOUBLES db; memset(&db, 0, sizeof(db));
        hr = dev->CheckFeatureSupport(D3D11_FEATURE_DOUBLES, &db, sizeof(db));
        OutFmt("    Doubles hr=%08lx double_ops=%d\n", (unsigned long)hr, db.DoublePrecisionFloatShaderOps);
        D3D11_FEATURE_DATA_D3D11_OPTIONS o; memset(&o, 0, sizeof(o));
        hr = dev->CheckFeatureSupport(D3D11_FEATURE_D3D11_OPTIONS, &o, sizeof(o));
        OutFmt("    D3D11_OPTIONS hr=%08lx\n", (unsigned long)hr);
    }
    TestShaders(dev, tag);
    TestSwapChain(dev, tag);
    if (flags & D3D11_CREATE_DEVICE_VIDEO_SUPPORT) TestD3D11Video(dev, tag);
}

typedef HRESULT (WINAPI *PFN_D3D11CreateDevice)(IDXGIAdapter*, D3D_DRIVER_TYPE, HMODULE, UINT,
                                                const D3D_FEATURE_LEVEL*, UINT, UINT,
                                                ID3D11Device**, D3D_FEATURE_LEVEL*, ID3D11DeviceContext**);

static PFN_D3D11CreateDevice g_pD3D11CreateDevice = NULL;

static void TryD3D11(const char* name, IDXGIAdapter* ad, D3D_DRIVER_TYPE dt, UINT flags,
                     const D3D_FEATURE_LEVEL* fls, UINT nfl, bool inspect, bool videoTest) {
    if (!g_pD3D11CreateDevice) { OutFmt("  [%s] SKIP no D3D11CreateDevice\n", name); return; }
    ID3D11Device* dev = NULL;
    ID3D11DeviceContext* ctx = NULL;
    D3D_FEATURE_LEVEL got = (D3D_FEATURE_LEVEL)0;
    HRESULT hr = g_pD3D11CreateDevice(ad, dt, NULL, flags, fls, nfl, D3D11_SDK_VERSION, &dev, &got, &ctx);
    OutFmt("  [%s] D3D11CreateDevice hr=%08lx got_fl=0x%x dev=%p ctx=%p\n",
           name, (unsigned long)hr, (unsigned)got, dev, ctx);
    if (SUCCEEDED(hr) && dev) {
        if (inspect) InspectDevice(dev, got, name, flags);
        if (videoTest) TestD3D11Video(dev, name);
        dev->Release();
    }
    if (ctx) ctx->Release();
}

static void TestD3D11() {
    OutFmt("== d3d11 ==\n");
    HMODULE h = LoadLibraryA("d3d11.dll");
    OutFmt("LoadLibrary d3d11.dll -> %p err=%lu\n", h, (unsigned long)GetLastError());
    if (!h) return;
    g_pD3D11CreateDevice = (PFN_D3D11CreateDevice)GetProcAddress(h, "D3D11CreateDevice");
    OutFmt("D3D11CreateDevice ptr=%p\n", (void*)g_pD3D11CreateDevice);
    if (!g_pD3D11CreateDevice) return;

    static const D3D_FEATURE_LEVEL flFull[] = { D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0,
                                                D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0 };
    static const D3D_FEATURE_LEVEL fl11[] = { D3D_FEATURE_LEVEL_11_0 };
    static const D3D_FEATURE_LEVEL fl101[] = { D3D_FEATURE_LEVEL_10_1 };
    static const D3D_FEATURE_LEVEL fl100[] = { D3D_FEATURE_LEVEL_10_0 };
    static const D3D_FEATURE_LEVEL fl11down[] = { D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0 };

    IDXGIAdapter* ad = (IDXGIAdapter*)g_adreno;
    OutFmt("-- matrix with adreno adapter %p --\n", ad);
    if (ad) {
        TryD3D11("adreno/UNKNOWN/f0/full", ad, D3D_DRIVER_TYPE_UNKNOWN, 0, flFull, 4, true, false);
        TryD3D11("adreno/UNKNOWN/BGRA/full", ad, D3D_DRIVER_TYPE_UNKNOWN, D3D11_CREATE_DEVICE_BGRA_SUPPORT, flFull, 4, false, false);
        TryD3D11("adreno/UNKNOWN/f0/11_0", ad, D3D_DRIVER_TYPE_UNKNOWN, 0, fl11, 1, false, false);
        TryD3D11("adreno/UNKNOWN/f0/10_1", ad, D3D_DRIVER_TYPE_UNKNOWN, 0, fl101, 1, false, false);
        TryD3D11("adreno/UNKNOWN/f0/10_0", ad, D3D_DRIVER_TYPE_UNKNOWN, 0, fl100, 1, false, false);
        TryD3D11("adreno/UNKNOWN/BGRA/10_0", ad, D3D_DRIVER_TYPE_UNKNOWN, D3D11_CREATE_DEVICE_BGRA_SUPPORT, fl100, 1, false, false);
        TryD3D11("adreno/UNKNOWN/f0/default", ad, D3D_DRIVER_TYPE_UNKNOWN, 0, NULL, 0, false, false);
        TryD3D11("adreno/UNKNOWN/BGRA+VIDEO/10_0", ad, D3D_DRIVER_TYPE_UNKNOWN,
                 D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_VIDEO_SUPPORT, fl100, 1, false, true);
    }
    OutFmt("-- matrix with pAdapter=NULL --\n");
    TryD3D11("null/HARDWARE/f0/full", NULL, D3D_DRIVER_TYPE_HARDWARE, 0, flFull, 4, true, false);
    TryD3D11("null/HARDWARE/BGRA/full", NULL, D3D_DRIVER_TYPE_HARDWARE, D3D11_CREATE_DEVICE_BGRA_SUPPORT, flFull, 4, false, false);
    TryD3D11("null/HARDWARE/f0/11_0", NULL, D3D_DRIVER_TYPE_HARDWARE, 0, fl11, 1, false, false);
    TryD3D11("null/HARDWARE/f0/11_0down", NULL, D3D_DRIVER_TYPE_HARDWARE, 0, fl11down, 3, false, false);
    TryD3D11("null/HARDWARE/f0/10_0", NULL, D3D_DRIVER_TYPE_HARDWARE, 0, fl100, 1, false, false);
    TryD3D11("null/HARDWARE/BGRA/10_0", NULL, D3D_DRIVER_TYPE_HARDWARE, D3D11_CREATE_DEVICE_BGRA_SUPPORT, fl100, 1, false, false);
    TryD3D11("null/HARDWARE/BGRA+VIDEO/10_0", NULL, D3D_DRIVER_TYPE_HARDWARE,
             D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_VIDEO_SUPPORT, fl100, 1, false, true);
    OutFmt("-- WARP reference --\n");
    TryD3D11("null/WARP/f0/full", NULL, D3D_DRIVER_TYPE_WARP, 0, flFull, 4, true, false);
}

// ---------------------------------------------------------------- D3D9
static void TestD3D9() {
    OutFmt("== d3d9 ==\n");
    HMODULE h = LoadLibraryA("d3d9.dll");
    OutFmt("LoadLibrary d3d9.dll -> %p err=%lu\n", h, (unsigned long)GetLastError());
    if (!h) return;
    typedef HRESULT (WINAPI *PFN_Direct3DCreate9Ex)(UINT, IDirect3D9Ex**);
    typedef IDirect3D9* (WINAPI *PFN_Direct3DCreate9)(UINT);
    PFN_Direct3DCreate9Ex pEx = (PFN_Direct3DCreate9Ex)GetProcAddress(h, "Direct3DCreate9Ex");
    PFN_Direct3DCreate9 p9 = (PFN_Direct3DCreate9)GetProcAddress(h, "Direct3DCreate9");
    OutFmt("Direct3DCreate9Ex=%p Direct3DCreate9=%p\n", (void*)pEx, (void*)p9);
    D3DPRESENT_PARAMETERS pp;
    memset(&pp, 0, sizeof(pp));
    pp.BackBufferWidth = 64; pp.BackBufferHeight = 64;
    pp.BackBufferFormat = D3DFMT_A8R8G8B8;
    pp.BackBufferCount = 1;
    pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
    pp.hDeviceWindow = g_hwnd;
    pp.Windowed = TRUE;
    pp.PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;

    if (pEx) {
        IDirect3D9Ex* ex = NULL;
        HRESULT hr = pEx(D3D_SDK_VERSION, &ex);
        OutFmt("Direct3DCreate9Ex hr=%08lx ex=%p\n", (unsigned long)hr, ex);
        if (SUCCEEDED(hr) && ex) {
            UINT n = ex->GetAdapterCount();
            OutFmt("  GetAdapterCount=%u\n", n);
            if (n > 0) {
                D3DADAPTER_IDENTIFIER9 id;
                memset(&id, 0, sizeof(id));
                hr = ex->GetAdapterIdentifier(0, 0, &id);
                OutFmt("  AdapterIdentifier hr=%08lx Driver=%s Desc=%s vendor=%04x device=%04x\n",
                       (unsigned long)hr, id.Driver, id.Description, (unsigned)id.VendorId, (unsigned)id.DeviceId);
                D3DCAPS9 caps;
                memset(&caps, 0, sizeof(caps));
                hr = ex->GetDeviceCaps(0, D3DDEVTYPE_HAL, &caps);
                OutFmt("  GetDeviceCaps(HAL) hr=%08lx DeviceCaps=%08lx Caps2=%08lx VS=%08lx PS=%08lx\n",
                       (unsigned long)hr, (unsigned long)caps.Caps, (unsigned long)caps.Caps2,
                       (unsigned long)caps.VertexShaderVersion, (unsigned long)caps.PixelShaderVersion);
            }
            IDirect3DDevice9Ex* dev = NULL;
            hr = ex->CreateDeviceEx(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, g_hwnd,
                                    D3DCREATE_HARDWARE_VERTEXPROCESSING | D3DCREATE_FPU_PRESERVE,
                                    &pp, NULL, &dev);
            OutFmt("  CreateDeviceEx(HAL, HWVP) hr=%08lx dev=%p\n", (unsigned long)hr, dev);
            if (FAILED(hr)) {
                D3DPRESENT_PARAMETERS pp2 = pp;
                pp2.BackBufferFormat = D3DFMT_X8R8G8B8;
                hr = ex->CreateDeviceEx(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, g_hwnd,
                                        D3DCREATE_SOFTWARE_VERTEXPROCESSING | D3DCREATE_FPU_PRESERVE,
                                        &pp2, NULL, &dev);
                OutFmt("  CreateDeviceEx(HAL, SWVP, X8R8G8B8) hr=%08lx dev=%p\n", (unsigned long)hr, dev);
            }
            if (dev) {
                HRESULT hrp = dev->Present(NULL, NULL, NULL, NULL);
                OutFmt("  D3D9 Present hr=%08lx\n", (unsigned long)hrp);
                dev->Release();
            }
            ex->Release();
        }
    }
    if (p9) {
        IDirect3D9* d = p9(D3D_SDK_VERSION);
        OutFmt("Direct3DCreate9 -> %p\n", d);
        if (d) {
            IDirect3DDevice9* dev = NULL;
            HRESULT hr = d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, g_hwnd,
                                         D3DCREATE_HARDWARE_VERTEXPROCESSING | D3DCREATE_FPU_PRESERVE,
                                         &pp, &dev);
            OutFmt("  CreateDevice(HAL, HWVP) hr=%08lx dev=%p\n", (unsigned long)hr, dev);
            if (dev) dev->Release();
            d->Release();
        }
    }
}

// ---------------------------------------------------------------- OpenGL
static void TestGL() {
    OutFmt("== opengl32 ==\n");
    HMODULE h = LoadLibraryA("opengl32.dll");
    OutFmt("LoadLibrary opengl32.dll -> %p err=%lu\n", h, (unsigned long)GetLastError());
    if (!h) return;
    HMODULE hg = LoadLibraryA("gdi32.dll");
    typedef BOOL (WINAPI *PFN_SetPixelFormat)(HDC, int, const PIXELFORMATDESCRIPTOR*);
    typedef int (WINAPI *PFN_ChoosePixelFormat)(HDC, const PIXELFORMATDESCRIPTOR*);
    PFN_ChoosePixelFormat pChoose = (PFN_ChoosePixelFormat)GetProcAddress(hg, "ChoosePixelFormat");
    PFN_SetPixelFormat pSet = (PFN_SetPixelFormat)GetProcAddress(hg, "SetPixelFormat");
    HDC dc = GetDC(g_hwnd);
    PIXELFORMATDESCRIPTOR pfd;
    memset(&pfd, 0, sizeof(pfd));
    pfd.nSize = sizeof(pfd); pfd.nVersion = 1;
    pfd.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
    pfd.iPixelType = PFD_TYPE_RGBA; pfd.cColorBits = 32; pfd.cAlphaBits = 8; pfd.cDepthBits = 24;
    int pf = pChoose ? pChoose(dc, &pfd) : 0;
    BOOL sp = (pSet && pf) ? pSet(dc, pf, &pfd) : FALSE;
    OutFmt("ChoosePixelFormat=%d SetPixelFormat=%d\n", pf, sp);
    typedef HGLRC (WINAPI *PFN_wglCreateContext)(HDC);
    typedef BOOL (WINAPI *PFN_wglMakeCurrent)(HDC, HGLRC);
    typedef const unsigned char* (WINAPI *PFN_glGetString)(unsigned);
    PFN_wglCreateContext pCreate = (PFN_wglCreateContext)GetProcAddress(h, "wglCreateContext");
    PFN_wglMakeCurrent pMake = (PFN_wglMakeCurrent)GetProcAddress(h, "wglMakeCurrent");
    PFN_glGetString pGetString = (PFN_glGetString)GetProcAddress(h, "glGetString");
    HGLRC rc = pCreate ? pCreate(dc) : NULL;
    BOOL mc = (rc && pMake) ? pMake(dc, rc) : FALSE;
    OutFmt("wglCreateContext=%p wglMakeCurrent=%d\n", rc, mc);
    if (mc && pGetString) {
        OutFmt("  GL_VENDOR=%s\n", (const char*)pGetString(0x1F00));
        OutFmt("  GL_RENDERER=%s\n", (const char*)pGetString(0x1F01));
        OutFmt("  GL_VERSION=%s\n", (const char*)pGetString(0x1F02));
    }
    if (rc) {
        typedef BOOL (WINAPI *PFN_wglDeleteContext)(HGLRC);
        PFN_wglDeleteContext pDel = (PFN_wglDeleteContext)GetProcAddress(h, "wglDeleteContext");
        if (pDel) pDel(rc);
    }
    ReleaseDC(g_hwnd, dc);
}

// ---------------------------------------------------------------- MF
static void TestMF() {
    OutFmt("== media foundation ==\n");
    HMODULE hm = LoadLibraryA("mfplat.dll");
    OutFmt("LoadLibrary mfplat.dll -> %p err=%lu\n", hm, (unsigned long)GetLastError());
    if (!hm) return;
    typedef HRESULT (WINAPI *PFN_MFStartup)(ULONG, DWORD);
    typedef HRESULT (WINAPI *PFN_MFTEnumEx)(REFGUID, UINT32, const MFT_REGISTER_TYPE_INFO*, const MFT_REGISTER_TYPE_INFO*,
                                            IMFActivate***, UINT32*);
    PFN_MFStartup pStart = (PFN_MFStartup)GetProcAddress(hm, "MFStartup");
    PFN_MFTEnumEx pEnum = (PFN_MFTEnumEx)GetProcAddress(hm, "MFTEnumEx");
    OutFmt("MFStartup=%p MFTEnumEx=%p\n", (void*)pStart, (void*)pEnum);
    HRESULT hr = pStart ? pStart(0x00020070, 0) : E_FAIL;
    OutFmt("MFStartup hr=%08lx\n", (unsigned long)hr);
    if (!pEnum) return;
    static const GUID catDec = { 0xd6c02d4b, 0x6833, 0x45b4, { 0x97, 0x1a, 0x05, 0xa4, 0xb0, 0x4b, 0xab, 0x91 } };
    static const GUID catEnc = { 0xf79eac7d, 0xe545, 0x4387, { 0xbd, 0xee, 0xd6, 0x47, 0xd7, 0xbd, 0xe4, 0x2a } };
    static const GUID friendly = { 0x314ffbae, 0x5b41, 0x4c95, { 0x9c, 0x19, 0x4e, 0x7d, 0x58, 0x6f, 0xac, 0xe3 } };
    struct { const char* name; const GUID* cat; UINT32 flags; } cases[] = {
        { "decoder HW(0x4)", &catDec, 0x4 },
        { "decoder HW|sync(0x6)", &catDec, 0x6 },
        { "decoder ALL(0x3f)", &catDec, 0x3f },
        { "encoder HW(0x4)", &catEnc, 0x4 },
        { "encoder ALL(0x3f)", &catEnc, 0x3f },
    };
    for (int i = 0; i < 5; i++) {
        IMFActivate** acts = NULL;
        UINT32 count = 0;
        hr = pEnum(*cases[i].cat, cases[i].flags, NULL, NULL, &acts, &count);
        OutFmt("MFTEnumEx(%s) hr=%08lx count=%u\n", cases[i].name, (unsigned long)hr, count);
        if (SUCCEEDED(hr) && acts) {
            for (UINT32 j = 0; j < count && j < 16; j++) {
                wchar_t wname[256];
                memset(wname, 0, sizeof(wname));
                UINT32 cch = 0;
                HRESULT hrn = acts[j]->GetString(friendly, wname, 256, &cch);
                char aname[256];
                WideToAscii(wname, aname, sizeof(aname));
                OutFmt("    [%u] GetString hr=%08lx name=%s\n", j, (unsigned long)hrn, aname);
                acts[j]->Release();
            }
            typedef void (WINAPI *PFN_CoTaskMemFree)(void*);
            HMODULE ho = LoadLibraryA("ole32.dll");
            PFN_CoTaskMemFree pFree = ho ? (PFN_CoTaskMemFree)GetProcAddress(ho, "CoTaskMemFree") : NULL;
            if (pFree) pFree(acts);
        }
    }
    typedef HRESULT (WINAPI *PFN_MFShutdown)();
    PFN_MFShutdown pShut = (PFN_MFShutdown)GetProcAddress(hm, "MFShutdown");
    if (pShut) pShut();
}

// ---------------------------------------------------------------- ANGLE
// Minimal EGL types/constants (values verified against ANGLE include/EGL/eglext_angle.h)
typedef void* EGLDisplay; typedef void* EGLConfig; typedef void* EGLSurface; typedef void* EGLContext;
typedef unsigned int EGLBoolean; typedef int EGLint; typedef unsigned int EGLenum;
static const int kEGL_NONE = 0x3038;
static const int kEGL_VENDOR = 0x3053;
static const int kEGL_VERSION = 0x3054;
static const int kEGL_EXTENSIONS = 0x3055;
static const int kEGL_RENDERABLE_TYPE = 0x3040;
static const int kEGL_OPENGL_ES2_BIT = 0x0004;
static const int kEGL_OPENGL_ES3_BIT = 0x0040;
static const int kEGL_SURFACE_TYPE = 0x3033;
static const int kEGL_PBUFFER_BIT = 0x0001;
static const int kEGL_RED_SIZE = 0x3024;
static const int kEGL_GREEN_SIZE = 0x3023;
static const int kEGL_BLUE_SIZE = 0x3022;
static const int kEGL_ALPHA_SIZE = 0x3021;
static const int kEGL_WIDTH = 0x3057;
static const int kEGL_HEIGHT = 0x3056;
static const int kEGL_CONTEXT_CLIENT_VERSION = 0x3098;
static const int kEGL_PLATFORM_ANGLE_ANGLE = 0x3202;
static const int kEGL_PLATFORM_ANGLE_TYPE_ANGLE = 0x3203;
static const int kEGL_PLATFORM_ANGLE_TYPE_D3D9_ANGLE = 0x3207;
static const int kEGL_PLATFORM_ANGLE_TYPE_D3D11_ANGLE = 0x3208;
static const int kEGL_PLATFORM_ANGLE_DEVICE_TYPE_ANGLE = 0x3209;
static const int kEGL_PLATFORM_ANGLE_DEVICE_TYPE_HARDWARE_ANGLE = 0x320A;
static const int kEGL_PLATFORM_ANGLE_DEVICE_TYPE_D3D_WARP_ANGLE = 0x320B;
static const int kEGL_PLATFORM_ANGLE_DEVICE_TYPE_D3D_REFERENCE_ANGLE = 0x320C;

struct EglFns {
    HMODULE mod;
    void* (*eglGetDisplay)(void*);
    EGLBoolean (*eglInitialize)(EGLDisplay, EGLint*, EGLint*);
    EGLint (*eglGetError)();
    const char* (*eglQueryString)(EGLDisplay, EGLint);
    void* (*eglGetProcAddress)(const char*);
    EGLBoolean (*eglChooseConfig)(EGLDisplay, const EGLint*, EGLConfig*, EGLint, EGLint*);
    EGLSurface (*eglCreatePbufferSurface)(EGLDisplay, EGLConfig, const EGLint*);
    EGLContext (*eglCreateContext)(EGLDisplay, EGLConfig, EGLContext, const EGLint*);
    EGLBoolean (*eglMakeCurrent)(EGLDisplay, EGLSurface, EGLSurface, EGLContext);
    EGLBoolean (*eglTerminate)(EGLDisplay);
    EGLDisplay (*eglGetPlatformDisplayEXT)(EGLenum, void*, const EGLint*);
};

static bool LoadEglFns(const char* dllpath, EglFns* f) {
    memset(f, 0, sizeof(*f));
    f->mod = LoadLibraryExA(dllpath, NULL, 0x8 /*LOAD_WITH_ALTERED_SEARCH_PATH*/);
    DWORD err = GetLastError();
    OutFmt("  LoadLibraryEx(%s) -> %p err=%lu\n", dllpath, f->mod, (unsigned long)err);
    if (!f->mod) return false;
    #define GF(field, name) *(void**)&f->field = (void*)GetProcAddress(f->mod, name)
    GF(eglGetDisplay, "eglGetDisplay");
    GF(eglInitialize, "eglInitialize");
    GF(eglGetError, "eglGetError");
    GF(eglQueryString, "eglQueryString");
    GF(eglGetProcAddress, "eglGetProcAddress");
    GF(eglChooseConfig, "eglChooseConfig");
    GF(eglCreatePbufferSurface, "eglCreatePbufferSurface");
    GF(eglCreateContext, "eglCreateContext");
    GF(eglMakeCurrent, "eglMakeCurrent");
    GF(eglTerminate, "eglTerminate");
    GF(eglGetPlatformDisplayEXT, "eglGetPlatformDisplayEXT");
    #undef GF
    if (f->eglGetProcAddress) {
        if (!f->eglGetPlatformDisplayEXT) {
            f->eglGetPlatformDisplayEXT = (EGLDisplay (*)(EGLenum, void*, const EGLint*))f->eglGetProcAddress("eglGetPlatformDisplayEXT");
        }
    }
    OutFmt("  fns: getDisp=%p init=%p getErr=%p qs=%p gpa=%p getPlat=%p\n",
           (void*)f->eglGetDisplay, (void*)f->eglInitialize, (void*)f->eglGetError,
           (void*)f->eglQueryString, (void*)f->eglGetProcAddress, (void*)f->eglGetPlatformDisplayEXT);
    return f->eglGetDisplay && f->eglInitialize;
}

static bool EglTryConfig(EglFns* f, const char* label, EGLDisplay dpy,
                         int rtype, int ctxver, const char* cfgtag) {
    if (!f->eglChooseConfig) return false;
    EGLConfig cfg = NULL; EGLint ncfg = 0;
    EGLint attribs[] = { kEGL_RENDERABLE_TYPE, rtype, kEGL_SURFACE_TYPE, kEGL_PBUFFER_BIT,
                         kEGL_RED_SIZE, 8, kEGL_GREEN_SIZE, 8, kEGL_BLUE_SIZE, 8, kEGL_ALPHA_SIZE, 8, kEGL_NONE };
    if (f->eglGetError) (void)f->eglGetError();
    EGLBoolean ok = f->eglChooseConfig(dpy, attribs, &cfg, 1, &ncfg);
    EGLint err = f->eglGetError ? f->eglGetError() : 0;
    OutFmt("  [%s] chooseConfig(%s)=%d n=%d cfg=%p err=0x%x\n", label, cfgtag, ok, ncfg, cfg, err);
    if (!ok || ncfg <= 0) return false;
    if (!(f->eglCreatePbufferSurface && f->eglCreateContext && f->eglMakeCurrent)) return true;
    EGLint pb[] = { kEGL_WIDTH, 16, kEGL_HEIGHT, 16, kEGL_NONE };
    EGLSurface surf = f->eglCreatePbufferSurface(dpy, cfg, pb);
    EGLint ca[] = { kEGL_CONTEXT_CLIENT_VERSION, ctxver, kEGL_NONE };
    EGLContext ctx = f->eglCreateContext(dpy, cfg, NULL, ca);
    EGLBoolean mc = (surf && ctx) ? f->eglMakeCurrent(dpy, surf, surf, ctx) : 0;
    EGLint cerr = f->eglGetError ? f->eglGetError() : 0;
    OutFmt("  [%s] (%s) pbuffer=%p context=%p makeCurrent=%d err=0x%x\n", label, cfgtag, surf, ctx, mc, cerr);
    if (mc && f->eglGetProcAddress) {
        typedef const unsigned char* (*PFN_glGetString)(unsigned);
        PFN_glGetString pgs = (PFN_glGetString)f->eglGetProcAddress("glGetString");
        if (pgs) {
            OutFmt("  [%s] (%s) GL_VENDOR=%s\n", label, cfgtag, (const char*)pgs(0x1F00));
            OutFmt("  [%s] (%s) GL_RENDERER=%s\n", label, cfgtag, (const char*)pgs(0x1F01));
            OutFmt("  [%s] (%s) GL_VERSION=%s\n", label, cfgtag, (const char*)pgs(0x1F02));
        } else {
            OutFmt("  [%s] (%s) glGetString not found\n", label, cfgtag);
        }
        typedef void (*PFN_glViewport)(int, int, int, int);
        typedef void (*PFN_glClearColor)(float, float, float, float);
        typedef void (*PFN_glClear)(unsigned);
        typedef void (*PFN_glFinish)(void);
        typedef void (*PFN_glReadPixels)(int, int, int, int, unsigned, unsigned, void*);
        typedef unsigned (*PFN_glGetError)(void);
        PFN_glViewport pvp = (PFN_glViewport)f->eglGetProcAddress("glViewport");
        PFN_glClearColor pcc = (PFN_glClearColor)f->eglGetProcAddress("glClearColor");
        PFN_glClear pcl = (PFN_glClear)f->eglGetProcAddress("glClear");
        PFN_glFinish pfin = (PFN_glFinish)f->eglGetProcAddress("glFinish");
        PFN_glReadPixels prp = (PFN_glReadPixels)f->eglGetProcAddress("glReadPixels");
        PFN_glGetError pge = (PFN_glGetError)f->eglGetProcAddress("glGetError");
        if (pvp && pcc && pcl && pfin && prp) {
            unsigned char px[4] = { 0, 0, 0, 0 };
            pvp(0, 0, 16, 16);
            pcc(0.25f, 0.5f, 0.75f, 1.0f);
            pcl(0x00004000 /*GL_COLOR_BUFFER_BIT*/);
            pfin();
            prp(0, 0, 1, 1, 0x1908 /*GL_RGBA*/, 0x1401 /*GL_UNSIGNED_BYTE*/, px);
            pfin();
            OutFmt("  [%s] (%s) clear+readback px=%u,%u,%u,%u glErr=0x%x\n",
                   label, cfgtag, px[0], px[1], px[2], px[3], pge ? pge() : 0);
        } else {
            OutFmt("  [%s] (%s) gl entrypoints missing vp=%p cc=%p cl=%p fin=%p rp=%p\n",
                   label, cfgtag, (void*)pvp, (void*)pcc, (void*)pcl, (void*)pfin, (void*)prp);
        }
    }
    return true;
}

static void EglTryInit(EglFns* f, const char* label, EGLDisplay dpy) {
    if (!dpy) { OutFmt("  [%s] display=NULL\n", label); return; }
    if (f->eglGetError) (void)f->eglGetError();
    EGLint maj = 0, min = 0;
    EGLBoolean ok = f->eglInitialize(dpy, &maj, &min);
    EGLint err = f->eglGetError ? f->eglGetError() : -1;
    OutFmt("  [%s] eglInitialize=%d maj=%d min=%d eglGetError=0x%x\n", label, ok, maj, min, err);
    if (!ok) return;
    if (f->eglQueryString) {
        OutFmt("  [%s] vendor=%s\n", label, f->eglQueryString(dpy, kEGL_VENDOR));
        OutFmt("  [%s] version=%s\n", label, f->eglQueryString(dpy, kEGL_VERSION));
        const char* ex = f->eglQueryString(dpy, kEGL_EXTENSIONS);
        char exbuf[512]; int n = 0;
        if (ex) { for (; ex[n] && n < 500; n++) exbuf[n] = ex[n]; }
        exbuf[n] = 0;
        OutFmt("  [%s] extensions(%.400s)\n", label, exbuf);
    }
    // config + pbuffer + context + GL strings: try ES3 first (FL10.1+),
    // fall back to ES2 (FL10.0 exposes ES2 configs only unless allowES3OnFL100).
    if (f->eglChooseConfig) {
        bool got = EglTryConfig(f, label, dpy, kEGL_OPENGL_ES3_BIT, 3, "es3");
        if (!got) got = EglTryConfig(f, label, dpy, kEGL_OPENGL_ES2_BIT, 2, "es2");
        if (!got) OutFmt("  [%s] no configs for es3 or es2\n", label);
    }
    if (f->eglTerminate) f->eglTerminate(dpy);
}

static void TestAnglePath(const char* dllpath, const char* tag) {
    OutFmt("== ANGLE %s (%s) ==\n", tag, dllpath);
    EglFns f;
    if (!LoadEglFns(dllpath, &f)) return;
    // client extensions before display
    if (f.eglQueryString) {
        const char* cex = f.eglQueryString(NULL, kEGL_EXTENSIONS);
        OutFmt("  client extensions: %.300s\n", cex ? cex : "(null)");
    }
    // default display (what Chromium/CEF does first)
    EGLDisplay d0 = f.eglGetDisplay(NULL);
    OutFmt("  eglGetDisplay(0)=%p err=0x%x\n", d0, f.eglGetError ? f.eglGetError() : 0);
    if (d0) EglTryInit(&f, "default", d0);

    if (!f.eglGetPlatformDisplayEXT) { OutFmt("  no eglGetPlatformDisplayEXT\n"); return; }
    if (f.eglGetError) (void)f.eglGetError();
    EGLint a11[] = { kEGL_PLATFORM_ANGLE_TYPE_ANGLE, kEGL_PLATFORM_ANGLE_TYPE_D3D11_ANGLE,
                     kEGL_PLATFORM_ANGLE_DEVICE_TYPE_ANGLE, kEGL_PLATFORM_ANGLE_DEVICE_TYPE_HARDWARE_ANGLE, kEGL_NONE };
    EGLDisplay d11 = f.eglGetPlatformDisplayEXT(kEGL_PLATFORM_ANGLE_ANGLE, NULL, a11);
    OutFmt("  getPlatformDisplayEXT(D3D11/HW)=%p err=0x%x\n", d11, f.eglGetError ? f.eglGetError() : 0);
    if (d11) EglTryInit(&f, "D3D11-HW", d11);

    if (f.eglGetError) (void)f.eglGetError();
    EGLint a9[] = { kEGL_PLATFORM_ANGLE_TYPE_ANGLE, kEGL_PLATFORM_ANGLE_TYPE_D3D9_ANGLE,
                    kEGL_PLATFORM_ANGLE_DEVICE_TYPE_ANGLE, kEGL_PLATFORM_ANGLE_DEVICE_TYPE_HARDWARE_ANGLE, kEGL_NONE };
    EGLDisplay d9 = f.eglGetPlatformDisplayEXT(kEGL_PLATFORM_ANGLE_ANGLE, NULL, a9);
    OutFmt("  getPlatformDisplayEXT(D3D9/HW)=%p err=0x%x\n", d9, f.eglGetError ? f.eglGetError() : 0);
    if (d9) EglTryInit(&f, "D3D9-HW", d9);

    if (f.eglGetError) (void)f.eglGetError();
    EGLint aw[] = { kEGL_PLATFORM_ANGLE_TYPE_ANGLE, kEGL_PLATFORM_ANGLE_TYPE_D3D11_ANGLE,
                    kEGL_PLATFORM_ANGLE_DEVICE_TYPE_ANGLE, kEGL_PLATFORM_ANGLE_DEVICE_TYPE_D3D_WARP_ANGLE, kEGL_NONE };
    EGLDisplay dw = f.eglGetPlatformDisplayEXT(kEGL_PLATFORM_ANGLE_ANGLE, NULL, aw);
    OutFmt("  getPlatformDisplayEXT(D3D11/WARP)=%p err=0x%x\n", dw, f.eglGetError ? f.eglGetError() : 0);
    if (dw) EglTryInit(&f, "D3D11-WARP", dw);

    if (f.eglGetError) (void)f.eglGetError();
    EGLint ar[] = { kEGL_PLATFORM_ANGLE_TYPE_ANGLE, kEGL_PLATFORM_ANGLE_TYPE_D3D11_ANGLE,
                    kEGL_PLATFORM_ANGLE_DEVICE_TYPE_ANGLE, kEGL_PLATFORM_ANGLE_DEVICE_TYPE_D3D_REFERENCE_ANGLE, kEGL_NONE };
    EGLDisplay dr = f.eglGetPlatformDisplayEXT(kEGL_PLATFORM_ANGLE_ANGLE, NULL, ar);
    OutFmt("  getPlatformDisplayEXT(D3D11/REF)=%p err=0x%x\n", dr, f.eglGetError ? f.eglGetError() : 0);
    if (dr) EglTryInit(&f, "D3D11-REF", dr);
}

// ---------------------------------------------------------------- entry
extern "C" void __cdecl probe_entry(void) {
    g_out = GetStdHandle(STD_OUTPUT_HANDLE);
    OutFmt("==== gpuprobe start ====\n");
    TestIdentity();
    MakeHiddenWindow();
    OutFmt("hidden hwnd=%p\n", g_hwnd);
    TestDXGI();
    TestD3D11();
    TestD3D9();
    TestGL();
    TestMF();
    // ANGLE x64 DLLs only load in x64 process
    TestAnglePath("C:\\Program Files\\miHoYo Launcher\\1.20.1.392\\libEGL.dll", "mhy");
    TestAnglePath("C:\\Program Files\\Tencent\\QQNT\\versions\\9.9.38-55723\\libEGL.dll", "qq");
    OutFmt("==== gpuprobe done ====\n");
    ExitProcess(0);
}
