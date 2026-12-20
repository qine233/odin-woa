// gpudiag - CRT-free minimal D3D11 x64/arm64 heap-corruption isolator
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d11.h>
#include <d3d11_1.h>
#include <dxgi1_2.h>

extern "C" {
void* __cdecl memset(void* d, int c, size_t n) { unsigned char* p = (unsigned char*)d; while (n--) *p++ = (unsigned char)c; return d; }
void* __cdecl memcpy(void* d, const void* s, size_t n) { unsigned char* p = (unsigned char*)d; const unsigned char* q = (const unsigned char*)s; while (n--) *p++ = *q++; return d; }
int _fltused = 1;
}

static HANDLE g_out = INVALID_HANDLE_VALUE;
static SIZE_T SLen(const char* s) { SIZE_T n = 0; while (s[n]) n++; return n; }
static void W(const char* s) { DWORD l = 0, w = 0; while (s[l]) l++; if (g_out != INVALID_HANDLE_VALUE && l) WriteFile(g_out, s, l, &w, 0); }
static void WH(unsigned long long v) { char t[24]; int n = 0; if (!v) t[n++] = '0'; while (v) { unsigned d = (unsigned)(v & 15); t[n++] = (char)(d < 10 ? '0' + d : 'a' + d - 10); v >>= 4; } char o[24]; int k = 0; o[k++] = '0'; o[k++] = 'x'; while (n) o[k++] = t[--n]; o[k] = 0; W(o); }
static void WD(unsigned long long v) { char t[24]; int n = 0; if (!v) t[n++] = '0'; while (v) { t[n++] = (char)('0' + (v % 10)); v /= 10; } char o[24]; int k = 0; while (n) o[k++] = t[--n]; o[k] = 0; W(o); }
static void Check(const char* tag) { BOOL ok = HeapValidate(GetProcessHeap(), 0, NULL); W("["); W(tag); W("] HeapValidate="); W(ok ? "OK" : "FAIL"); W(" err="); WD(GetLastError()); W("\n"); }

typedef HRESULT (WINAPI *PFN_CreateDXGIFactory1)(REFIID, void**);
typedef HRESULT (WINAPI *PFN_D3D11CreateDevice)(IUnknown*, D3D_DRIVER_TYPE, HMODULE, UINT, const D3D_FEATURE_LEVEL*, UINT, UINT, ID3D11Device**, D3D_FEATURE_LEVEL*, ID3D11DeviceContext**);
typedef HRESULT (WINAPI *PFN_D3DCompile)(LPCVOID, SIZE_T, LPCSTR, const D3D_SHADER_MACRO*, void*, LPCSTR, LPCSTR, UINT, UINT, ID3DBlob**, ID3DBlob**);

extern "C" void __cdecl probe_entry(void) {
    g_out = GetStdHandle(STD_OUTPUT_HANDLE);
    W("==== gpudiag start ====\n");
    Check("startup");
    HMODULE hD3D = LoadLibraryA("d3d11.dll");
    HMODULE hCmp = LoadLibraryA("d3dcompiler_47.dll");
    W("d3d11="); WH((unsigned long long)hD3D); W(" compiler="); WH((unsigned long long)hCmp); W("\n");
    if (!hD3D || !hCmp) { ExitProcess(2); }
    PFN_D3D11CreateDevice pCreate = (PFN_D3D11CreateDevice)GetProcAddress(hD3D, "D3D11CreateDevice");
    PFN_D3DCompile pCompile = (PFN_D3DCompile)GetProcAddress(hCmp, "D3DCompile");
    W("pCreate="); WH((unsigned long long)pCreate); W(" pCompile="); WH((unsigned long long)pCompile); W("\n");
    D3D_FEATURE_LEVEL fls[3] = { D3D_FEATURE_LEVEL_10_0, D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_11_0 };
    ID3D11Device* dev = NULL; ID3D11DeviceContext* ctx = NULL; D3D_FEATURE_LEVEL got = (D3D_FEATURE_LEVEL)0;
    HRESULT hr = pCreate(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, fls, 3, D3D11_SDK_VERSION, &dev, &got, &ctx);
    W("D3D11CreateDevice hr="); WH((unsigned long long)hr); W(" fl="); WH((unsigned long long)got); W(" dev="); WH((unsigned long long)dev); W("\n");
    if (FAILED(hr) || !dev) { W("no device\n"); ExitProcess(3); }
    Check("after CreateDevice");

    const char* vsSrc = "cbuffer C : register(b0) { float4 o; }; struct V { float4 p : POSITION; }; float4 main(V i) : SV_POSITION { return i.p + o; }";
    const char* psSrc = "float4 main() : SV_TARGET { return float4(1,0,0,1); }";
    ID3DBlob* b = NULL; ID3DBlob* err = NULL;
    hr = pCompile(vsSrc, SLen(vsSrc), "vs", NULL, NULL, "main", "vs_4_0", 0, 0, &b, &err);
    W("D3DCompile(vs_4_0) hr="); WH((unsigned long long)hr); W(" blob="); WH((unsigned long long)b); W("\n");
    Check("after D3DCompile vs");
    if (err) { err->Release(); err = NULL; }
    if (b) {
        ID3D11VertexShader* s = NULL;
        hr = dev->CreateVertexShader(b->GetBufferPointer(), b->GetBufferSize(), NULL, &s);
        W("CreateVertexShader hr="); WH((unsigned long long)hr); W(" s="); WH((unsigned long long)s); W("\n");
        Check("after CreateVertexShader");
        if (s) { W("before shader Release\n"); s->Release(); W("after shader Release\n"); Check("after shader Release"); }
        W("before vs blob Release\n"); b->Release(); b = NULL; W("after vs blob Release\n"); Check("after vs blob Release");
    }
    err = NULL;
    hr = pCompile(psSrc, SLen(psSrc), "ps", NULL, NULL, "main", "ps_4_0", 0, 0, &b, &err);
    W("D3DCompile(ps_4_0) hr="); WH((unsigned long long)hr); W(" blob="); WH((unsigned long long)b); W("\n");
    Check("after D3DCompile ps");
    if (err) { err->Release(); err = NULL; }
    if (b) {
        ID3D11PixelShader* s = NULL;
        hr = dev->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), NULL, &s);
        W("CreatePixelShader hr="); WH((unsigned long long)hr); W(" s="); WH((unsigned long long)s); W("\n");
        Check("after CreatePixelShader");
        if (s) { s->Release(); Check("after ps shader Release"); }
        b->Release(); b = NULL; Check("after ps blob Release");
    }
    W("before ctx Release\n"); ctx->Release(); Check("after ctx Release");
    W("before dev Release\n"); dev->Release(); W("after dev Release\n"); Check("after dev Release");
    W("==== gpudiag done ====\n");
    ExitProcess(0);
}
