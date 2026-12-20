// glprobe - CRT-free OpenGL/WGL hardware probe (ARM64 / x64/ARM64EC)
// Loads app-local opengl32.dll and exercises context creation, GL info,
// clear + immediate-mode triangle + ReadPixels + SwapBuffers.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdarg.h>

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
            unsigned long long v = (unsigned long long)(size_t)va_arg(ap, void*);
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

static HWND g_hwnd = NULL;

static LRESULT CALLBACK WndProcA(HWND h, UINT m, WPARAM w, LPARAM l) {
    return DefWindowProcA(h, m, w, l);
}

static BOOL MakeWindow() {
    WNDCLASSA wc;
    memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc = WndProcA;
    wc.hInstance = GetModuleHandleA(NULL);
    wc.lpszClassName = "OdinGlProbeWnd";
    RegisterClassA(&wc);
    g_hwnd = CreateWindowExA(0, "OdinGlProbeWnd", "GL Probe", WS_OVERLAPPEDWINDOW,
                             40, 40, 360, 300, NULL, NULL, wc.hInstance, NULL);
    if (g_hwnd) ShowWindow(g_hwnd, SW_SHOW);
    return g_hwnd != NULL;
}

static void PumpMessages() {
    MSG msg;
    while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE)) {
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }
}

typedef int (WINAPI *PFN_wglChoosePixelFormat)(HDC, const PIXELFORMATDESCRIPTOR*);
typedef BOOL (WINAPI *PFN_wglSetPixelFormat)(HDC, int, const PIXELFORMATDESCRIPTOR*);
typedef HGLRC (WINAPI *PFN_wglCreateContext)(HDC);
typedef BOOL (WINAPI *PFN_wglMakeCurrent)(HDC, HGLRC);
typedef BOOL (WINAPI *PFN_wglDeleteContext)(HGLRC);
typedef BOOL (WINAPI *PFN_wglSwapBuffers)(HDC);
typedef PROC (WINAPI *PFN_wglGetProcAddress)(LPCSTR);
typedef const unsigned char* (WINAPI *PFN_glGetString)(unsigned);
typedef void (WINAPI *PFN_glClearColor)(float, float, float, float);
typedef void (WINAPI *PFN_glClear)(unsigned);
typedef void (WINAPI *PFN_glReadPixels)(int, int, int, int, unsigned, unsigned, void*);
typedef void (WINAPI *PFN_glViewport)(int, int, int, int);
typedef unsigned (WINAPI *PFN_glGetError)(void);
typedef void (WINAPI *PFN_glFinish)(void);
typedef void (WINAPI *PFN_glFlush)(void);
typedef void (WINAPI *PFN_glBegin)(unsigned);
typedef void (WINAPI *PFN_glEnd)(void);
typedef void (WINAPI *PFN_glVertex2f)(float, float);
typedef void (WINAPI *PFN_glColor3f)(float, float, float);
typedef void (WINAPI *PFN_glOrtho)(double, double, double, double, double, double);
typedef void (WINAPI *PFN_glMatrixMode)(unsigned);

static void PrintGLString(PFN_glGetString pGetString, const char* name, unsigned e) {
    const char* v = pGetString ? (const char*)pGetString(e) : NULL;
    OutFmt("  %s=%s\n", name, v ? v : "(null)");
}

extern "C" void __cdecl probe_entry(void) {
    g_out = GetStdHandle(STD_OUTPUT_HANDLE);
    OutFmt("==== glprobe start ====\n");

    HMODULE k32 = GetModuleHandleA("kernel32.dll");
    typedef BOOL (WINAPI *PFN_IsWow64Process2)(HANDLE, USHORT*, USHORT*);
    PFN_IsWow64Process2 p72 = (PFN_IsWow64Process2)GetProcAddress(k32, "IsWow64Process2");
    if (p72) {
        USHORT pm = 0, nm = 0;
        BOOL ok = p72(GetCurrentProcess(), &pm, &nm);
        OutFmt("IsWow64Process2 ok=%d proc_machine=0x%04x native_machine=0x%04x\n", ok, pm, nm);
    }
    {
        char path[MAX_PATH];
        DWORD n = GetModuleFileNameA(NULL, path, sizeof(path));
        OutFmt("exe path (%lu): %s\n", (unsigned long)n, path);
    }

    MakeWindow();
    OutFmt("hwnd=%p\n", g_hwnd);
    if (!g_hwnd) { OutFmt("no window\n"); ExitProcess(2); }
    HDC dc = GetDC(g_hwnd);

    HMODULE h = LoadLibraryA("opengl32.dll");
    OutFmt("LoadLibrary opengl32.dll -> %p err=%lu\n", h, (unsigned long)GetLastError());
    if (!h) { OutFmt("opengl32 load failed\n"); ExitProcess(3); }
    {
        char path[MAX_PATH];
        DWORD n = GetModuleFileNameA(h, path, sizeof(path));
        OutFmt("opengl32 module (%lu): %s\n", (unsigned long)n, path);
    }

    PFN_wglChoosePixelFormat pChoose = (PFN_wglChoosePixelFormat)GetProcAddress(h, "wglChoosePixelFormat");
    PFN_wglSetPixelFormat pSet = (PFN_wglSetPixelFormat)GetProcAddress(h, "wglSetPixelFormat");
    PFN_wglCreateContext pCreate = (PFN_wglCreateContext)GetProcAddress(h, "wglCreateContext");
    PFN_wglMakeCurrent pMake = (PFN_wglMakeCurrent)GetProcAddress(h, "wglMakeCurrent");
    PFN_wglDeleteContext pDel = (PFN_wglDeleteContext)GetProcAddress(h, "wglDeleteContext");
    PFN_wglSwapBuffers pSwap = (PFN_wglSwapBuffers)GetProcAddress(h, "wglSwapBuffers");
    PFN_wglGetProcAddress pGPA = (PFN_wglGetProcAddress)GetProcAddress(h, "wglGetProcAddress");
    PFN_glGetString pGetString = (PFN_glGetString)GetProcAddress(h, "glGetString");
    PFN_glClearColor pClearColor = (PFN_glClearColor)GetProcAddress(h, "glClearColor");
    PFN_glClear pClear = (PFN_glClear)GetProcAddress(h, "glClear");
    PFN_glReadPixels pReadPixels = (PFN_glReadPixels)GetProcAddress(h, "glReadPixels");
    PFN_glViewport pViewport = (PFN_glViewport)GetProcAddress(h, "glViewport");
    PFN_glGetError pGetError = (PFN_glGetError)GetProcAddress(h, "glGetError");
    PFN_glFinish pFinish = (PFN_glFinish)GetProcAddress(h, "glFinish");
    PFN_glFlush pFlush = (PFN_glFlush)GetProcAddress(h, "glFlush");
    PFN_glBegin pBegin = (PFN_glBegin)GetProcAddress(h, "glBegin");
    PFN_glEnd pEnd = (PFN_glEnd)GetProcAddress(h, "glEnd");
    PFN_glVertex2f pVertex2f = (PFN_glVertex2f)GetProcAddress(h, "glVertex2f");
    PFN_glColor3f pColor3f = (PFN_glColor3f)GetProcAddress(h, "glColor3f");
    PFN_glOrtho pOrtho = (PFN_glOrtho)GetProcAddress(h, "glOrtho");
    PFN_glMatrixMode pMatrixMode = (PFN_glMatrixMode)GetProcAddress(h, "glMatrixMode");

    OutFmt("procs choose=%p set=%p create=%p make=%p del=%p swap=%p gpa=%p getstr=%p clear=%p readpx=%p err=%p\n",
           (void*)pChoose, (void*)pSet, (void*)pCreate, (void*)pMake, (void*)pDel,
           (void*)pSwap, (void*)pGPA, (void*)pGetString, (void*)pClear, (void*)pReadPixels, (void*)pGetError);
    if (!pChoose || !pSet || !pCreate || !pMake || !pSwap) {
        OutFmt("missing wgl entrypoints\n"); ExitProcess(4);
    }

    PIXELFORMATDESCRIPTOR pfd;
    memset(&pfd, 0, sizeof(pfd));
    pfd.nSize = sizeof(pfd); pfd.nVersion = 1;
    pfd.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
    pfd.iPixelType = PFD_TYPE_RGBA;
    pfd.cColorBits = 32;
    pfd.cAlphaBits = 8;
    pfd.cDepthBits = 24;
    pfd.cStencilBits = 8;
    int pf = pChoose ? pChoose(dc, &pfd) : 0;
    OutFmt("wglChoosePixelFormat=%d err=%lu\n", pf, (unsigned long)GetLastError());
    BOOL sp = (pf > 0) ? pSet(dc, pf, &pfd) : FALSE;
    OutFmt("wglSetPixelFormat=%d err=%lu\n", sp, (unsigned long)GetLastError());
    if (!pf || !sp) { OutFmt("pixel format failed\n"); ExitProcess(5); }

    OutFmt("calling wglCreateContext...\n");
    HGLRC rc = pCreate(dc);
    OutFmt("wglCreateContext=%p err=%lu\n", rc, (unsigned long)GetLastError());
    if (!rc) { OutFmt("create context failed\n"); ExitProcess(6); }
    BOOL mc = pMake(dc, rc);
    OutFmt("wglMakeCurrent=%d err=%lu\n", mc, (unsigned long)GetLastError());
    if (!mc) { OutFmt("make current failed\n"); ExitProcess(7); }

    if (pGetString) {
        PrintGLString(pGetString, "GL_VENDOR", 0x1F00);
        PrintGLString(pGetString, "GL_RENDERER", 0x1F01);
        PrintGLString(pGetString, "GL_VERSION", 0x1F02);
        PrintGLString(pGetString, "GL_SL_VERSION", 0x8B8C);
        const char* ext = (const char*)pGetString(0x1F03);
        OutFmt("  GL_EXTENSIONS=%s\n", ext ? "(present)" : "(null)");
    }

    if (pViewport && pClearColor && pClear && pGetError) {
        pViewport(0, 0, 320, 240);
        pClearColor(0.25f, 0.5f, 0.75f, 1.0f);
        pClear(0x4000);
        if (pFinish) pFinish();
        unsigned char px[4] = {0,0,0,0};
        if (pReadPixels) pReadPixels(10, 10, 1, 1, 0x1908, 0x1401, px);
        unsigned e = pGetError();
        OutFmt("clear+readback(corner 10,10) px=%u,%u,%u,%u glErr=0x%x\n", px[0], px[1], px[2], px[3], e);

        if (pMatrixMode && pOrtho && pBegin && pEnd && pVertex2f && pColor3f) {
            pMatrixMode(0x1701); /* GL_PROJECTION */
            pOrtho(0.0, 320.0, 0.0, 240.0, -1.0, 1.0);
            pMatrixMode(0x1700); /* GL_MODELVIEW */
            pBegin(0x0004); /* GL_TRIANGLES */
            pColor3f(1.0f, 0.0f, 0.0f);
            pVertex2f(20.0f, 20.0f);
            pVertex2f(300.0f, 20.0f);
            pVertex2f(160.0f, 220.0f);
            pEnd();
            if (pFinish) pFinish();
            unsigned char c[4] = {0,0,0,0}, k[4] = {0,0,0,0};
            if (pReadPixels) {
                pReadPixels(160, 60, 1, 1, 0x1908, 0x1401, c);
                pReadPixels(4, 4, 1, 1, 0x1908, 0x1401, k);
            }
            OutFmt("triangle readback(center 160,60) px=%u,%u,%u,%u corner(4,4) px=%u,%u,%u,%u glErr=0x%x\n",
                   c[0], c[1], c[2], c[3], k[0], k[1], k[2], k[3], pGetError());
        }
    }

    if (pFlush) pFlush();
    BOOL sw = pSwap(dc);
    OutFmt("wglSwapBuffers=%d err=%lu\n", sw, (unsigned long)GetLastError());
    /* second frame for the screenshot */
    if (pClearColor && pClear) {
        pClearColor(0.1f, 0.7f, 0.2f, 1.0f);
        pClear(0x4000);
    }
    if (pFinish) pFinish();
    if (pSwap) sw = pSwap(dc);
    OutFmt("wglSwapBuffers#2=%d\n", sw);

    /* keep the window visible for a moment so a screenshot catches it */
    for (int i = 0; i < 100; i++) {
        PumpMessages();
        Sleep(100);
    }

    if (pDel) pDel(rc);
    ReleaseDC(g_hwnd, dc);
    OutFmt("==== glprobe done ====\n");
    ExitProcess(0);
}
