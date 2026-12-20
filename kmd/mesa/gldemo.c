/* gldemo.c - real-window OpenGL test for Mesa llvmpipe on Windows ARM64.
 *
 * Unlike glprobe2 (which used the screen DC), this does exactly what an app does:
 *   RegisterClassW -> CreateWindowExW -> GetDC(hwnd) -> Choose/SetPixelFormat
 *   -> wglCreateContext/wglMakeCurrent -> draw a spinning triangle
 *   -> glReadPixels (evidence) -> SwapBuffers (presentation!) -> message pump
 * Runs for DEMO_MS, writes C:\mesa\gl-demo.ppm + gl-demo.txt, then exits.
 * Freestanding (no CRT).
 */

typedef unsigned int       u32;
typedef unsigned long long u64;
typedef unsigned short     u16;
typedef unsigned char      u8;
typedef void              *HANDLE;

__declspec(dllimport) void *__stdcall LoadLibraryW(const u16 *p);
__declspec(dllimport) void *__stdcall GetProcAddress(void *h, const char *n);
__declspec(dllimport) u32   __stdcall GetModuleFileNameW(void *h, u16 *buf, u32 n);
__declspec(dllimport) HANDLE __stdcall CreateFileA(const char *p, u32 acc, u32 share,
                                                   void *sa, u32 disp, u32 flags, HANDLE t);
__declspec(dllimport) int   __stdcall WriteFile(HANDLE h, const void *b, u32 n, u32 *w, void *ov);
__declspec(dllimport) int   __stdcall CloseHandle(HANDLE h);
__declspec(dllimport) u32   __stdcall GetLastError(void);
__declspec(dllimport) void  __stdcall ExitProcess(u32 code);
__declspec(dllimport) u64   __stdcall GetTickCount64(void);
__declspec(dllimport) void  __stdcall Sleep(u32 ms);
__declspec(dllimport) void *__stdcall GetModuleHandleW(const u16 *n);

__declspec(dllimport) void *__stdcall GetDC(void *hwnd);
__declspec(dllimport) int   __stdcall ReleaseDC(void *hwnd, void *hdc);
__declspec(dllimport) u16   __stdcall RegisterClassW(const void *wc);
__declspec(dllimport) void *__stdcall CreateWindowExW(u32 exs, const u16 *cls, const u16 *title,
                                                      u32 style, int x, int y, int w, int h,
                                                      void *parent, void *menu, void *inst, void *param);
__declspec(dllimport) long long __stdcall DefWindowProcW(void *hwnd, u32 msg, u64 wp, long long lpv);
__declspec(dllimport) int   __stdcall ShowWindow(void *hwnd, int cmd);
__declspec(dllimport) int   __stdcall UpdateWindow(void *hwnd);
__declspec(dllimport) int   __stdcall PeekMessageW(void *msg, void *hwnd, u32 min, u32 max, u32 remove);
__declspec(dllimport) int   __stdcall TranslateMessage(const void *msg);
__declspec(dllimport) long long __stdcall DispatchMessageW(const void *msg);
__declspec(dllimport) int   __stdcall DestroyWindow(void *hwnd);
__declspec(dllimport) void  __stdcall PostQuitMessage(int code);
__declspec(dllimport) void *__stdcall LoadCursorW(void *inst, const u16 *name);
__declspec(dllimport) int   __stdcall ChoosePixelFormat(void *hdc, const void *pfd);
__declspec(dllimport) int   __stdcall SetPixelFormat(void *hdc, int fmt, const void *pfd);

void *memcpy(void *d, const void *s, u64 n) { u8 *p = d; const u8 *q = s; while (n--) *p++ = *q++; return d; }
void *memset(void *d, int c, u64 n) { u8 *p = d; while (n--) *p++ = (u8)c; return d; }

#define W 640
#define H 480
#define DEMO_MS 60000
#define NPX (W * H)

typedef struct {                    /* PIXELFORMATDESCRIPTOR, 40 bytes */
    u16 nSize, nVersion; u32 dwFlags;
    u8 iPixelType, iColorBits, iRedBits, iRedShift, iGreenBits, iGreenShift,
       iBlueBits, iBlueShift, iAlphaBits, iAlphaShift, iAccumBits, iAccumRedBits,
       iAccumGreenBits, iAccumBlueBits, iAccumAlphaBits, iDepthBits, iStencilBits,
       iAuxBuffers, iLayerType, iReserved;
    u32 dwLayerMask, dwVisibleMask, dwDamageMask;
} PFD;

typedef struct {
    u32 style; void *wndproc; int cbCls, cbWnd; void *inst; void *icon, *cursor;
    void *brush; const u16 *menu; const u16 *clsname;
} WNDCLASSW;

typedef struct { void *hwnd; u32 msg; u64 wp; long long lp; u32 time; int x, y; u32 priv; } MSG;

static void *glfn(void *h, const char *n) { return GetProcAddress(h, n); }

/* ---- logging ---- */
static char  lbuf[4096];
static char *lp = lbuf;
static void flush(void)
{
    static const char *const paths[] = { "C:\\mesa\\gl-demo.txt", "C:\\Users\\Public\\woa-diag\\gl-demo.txt" };
    for (u32 i = 0; i < 2; i++) {
        HANDLE h = CreateFileA(paths[i], 4 /*append*/, 3, 0, 4 /*open_always*/, 0x80, 0);
        if (h == (HANDLE)-1) continue;
        u32 w = 0;
        WriteFile(h, lbuf, (u32)(lp - lbuf), &w, 0);
        CloseHandle(h);
        break;
    }
    lp = lbuf;
}
static void sa(const char *s) { while (*s) *lp++ = *s++; }
static void sh(u64 v)
{
    static const char hx[] = "0123456789abcdef";
    char t[20]; int i = 0;
    if (!v) { *lp++ = '0'; return; }
    while (v) { t[i++] = hx[v & 15]; v >>= 4; }
    while (i) *lp++ = t[--i];
}
static void sd(long v)
{
    char t[20]; int i = 0;
    if (v < 0) { *lp++ = '-'; v = -v; }
    if (!v) { *lp++ = '0'; return; }
    while (v) { t[i++] = (char)('0' + (v % 10)); v /= 10; }
    while (i) *lp++ = t[--i];
}
static void sname(const char *k, const char *v) { sa(k); sa(": "); sa(v ? v : "(null)"); sa("\r\n"); }

static u16 wdir[512];
static u16 title[] = { 'M','e','s','a',' ','l','l','v','m','p','i','p','e',' ','G','L',' ',0 };
static u16 clsnm[] = { 'o','d','i','n','G','L',0 };

static u8  raw[W * H * 4];
static u8  ppm[W * H * 3];

static void writeppm(const char *path, const u8 *rgb)
{
    HANDLE h = CreateFileA(path, 0x40000000 /*GENERIC_WRITE*/, 0, 0, 2 /*create_always*/, 0x80, 0);
    if (h == (HANDLE)-1) return;
    char hdr[32]; int n = 0;
    hdr[n++] = 'P'; hdr[n++] = '6'; hdr[n++] = '\n';
    const char *dim = "640 480\n255\n"; while (*dim) hdr[n++] = *dim++;
    u32 w = 0;
    WriteFile(h, hdr, (u32)n, &w, 0);
    WriteFile(h, rgb, (u32)(W * H * 3), &w, 0);
    CloseHandle(h);
}

long long __stdcall wndproc(void *hwnd, u32 msg, u64 wp, long long lpv)
{
    if (msg == 0x0010 /*WM_CLOSE*/) { PostQuitMessage(0); return 0; }
    return DefWindowProcW(hwnd, msg, wp, lpv);
}

void main(void)
{
    u32 n = GetModuleFileNameW(0, wdir, 500);
    while (n && wdir[n] != '\\') n--;
    wdir[n] = 0;

    sa("===== Mesa windowed GL demo =====\r\n");
    sa("dir: "); for (u32 i = 0; wdir[i]; i++) *lp++ = (char)wdir[i]; sa("\r\n");
    flush();

    u32 base = 0; while (wdir[base]) base++;
    { const char *s = "\\opengl32.dll"; u32 k = base; while (*s) wdir[k++] = (u16)(u8)*s++; wdir[k] = 0; }
    void *hgl = LoadLibraryW(wdir);
    wdir[base] = 0;
    sa("opengl32.dll: "); sa(hgl ? "loaded" : "LOAD FAILED");
    if (!hgl) { sa("  0x"); sh(GetLastError()); }
    sa("\r\n");
    flush();
    if (!hgl) ExitProcess(2);

    /* ---- window ---- */
    WNDCLASSW wc; memset(&wc, 0, sizeof wc);
    wc.wndproc = (void *)wndproc;
    wc.inst = GetModuleHandleW(0);
    wc.cursor = LoadCursorW(0, (const u16 *)32512 /*IDC_ARROW*/);
    wc.clsname = clsnm;
    sa("RegisterClassW: "); sd(RegisterClassW(&wc)); sa("\r\n");

    void *hwnd = CreateWindowExW(0, clsnm, title, 0x00CF0000 /*WS_OVERLAPPEDWINDOW*/,
                                 60, 160, W, H, 0, 0, wc.inst, 0);
    sa("CreateWindowExW: 0x"); sh((u64)hwnd); sa("\r\n");
    if (!hwnd) { flush(); ExitProcess(3); }
    ShowWindow(hwnd, 5 /*SW_SHOW*/);
    UpdateWindow(hwnd);

    void *hdc = GetDC(hwnd);
    PFD pfd; memset(&pfd, 0, sizeof pfd);
    pfd.nSize = (u16)sizeof pfd; pfd.nVersion = 1;
    pfd.dwFlags = 0x00000004 | 0x00000020 | 0x00000001;  /* DRAW_TO_WINDOW|SUPPORT_OPENGL|DOUBLEBUFFER */
    pfd.iPixelType = 0; pfd.iColorBits = 32; pfd.iDepthBits = 24;

    int (__stdcall *chpf)(void *, const void *) = (int (__stdcall *)(void *, const void *))glfn(hgl, "wglChoosePixelFormat");
    int (__stdcall *setpf)(void *, int, const void *) = (int (__stdcall *)(void *, int, const void *))glfn(hgl, "wglSetPixelFormat");
    int fmt = chpf ? chpf(hdc, &pfd) : ChoosePixelFormat(hdc, &pfd);
    sa("window ChoosePixelFormat: "); sd(fmt);
    sa("  SetPixelFormat: "); sd(setpf ? setpf(hdc, fmt, &pfd) : SetPixelFormat(hdc, fmt, &pfd));
    sa("\r\n");
    flush();

    void *(__stdcall *wglCC)(void *) = (void *(__stdcall *)(void *))glfn(hgl, "wglCreateContext");
    int  (__stdcall *wglMC)(void *, void *) = (int (__stdcall *)(void *, void *))glfn(hgl, "wglMakeCurrent");
    int  (__stdcall *wglSB)(void *) = (int (__stdcall *)(void *))glfn(hgl, "wglSwapBuffers");
    void *ctx = wglCC ? wglCC(hdc) : 0;
    sa("wglCreateContext: 0x"); sh((u64)ctx);
    sa("  wglMakeCurrent: "); sd(ctx ? wglMC(hdc, ctx) : 0);
    sa("\r\n");
    flush();
    if (!ctx) ExitProcess(4);

    const u8 *(__stdcall *glGetString)(u32)        = glfn(hgl, "glGetString");
    void (__stdcall *glViewport)(int, int, int, int) = glfn(hgl, "glViewport");
    void (__stdcall *glClearColor)(float, float, float, float) = glfn(hgl, "glClearColor");
    void (__stdcall *glClear)(u32)                 = glfn(hgl, "glClear");
    void (__stdcall *glBegin)(u32)                 = glfn(hgl, "glBegin");
    void (__stdcall *glEnd)(void)                  = glfn(hgl, "glEnd");
    void (__stdcall *glVertex2f)(float, float)     = glfn(hgl, "glVertex2f");
    void (__stdcall *glColor3f)(float, float, float) = glfn(hgl, "glColor3f");
    void (__stdcall *glRotatef)(float, float, float, float) = glfn(hgl, "glRotatef");
    void (__stdcall *glReadPixels)(int, int, int, int, u32, u32, void *) = glfn(hgl, "glReadPixels");
    void (__stdcall *glFinish)(void)               = glfn(hgl, "glFinish");
    u32  (__stdcall *glGetError)(void)             = glfn(hgl, "glGetError");

    sname("GL_RENDERER", (const char *)glGetString(0x1F01));
    sname("GL_VERSION",  (const char *)glGetString(0x1F02));
    sa("gl entry points: begin="); sh((u64)glBegin);
    sa(" rotate="); sh((u64)glRotatef);
    sa(" readPixels="); sh((u64)glReadPixels);
    sa(" swapBuffers="); sh((u64)wglSB); sa("\r\n");
    flush();

    glViewport(0, 0, W, H);
    u64 t0 = GetTickCount64();
    u32 frames = 0;
    int havePix = 0;

    for (;;) {
        u64 el = GetTickCount64() - t0;
        if (el > DEMO_MS) break;

        glClearColor(0.10f, 0.12f, 0.18f, 1.0f);
        glClear(0x4000 /*GL_COLOR_BUFFER_BIT*/);

        glRotatef((float)(el / 8), 0.0f, 0.0f, 1.0f);
        glBegin(0x0004 /*GL_TRIANGLES*/);
        glColor3f(1.0f, 0.25f, 0.25f); glVertex2f( 0.0f,  0.8f);
        glColor3f(0.25f, 1.0f, 0.35f); glVertex2f(-0.7f, -0.6f);
        glColor3f(0.35f, 0.45f, 1.0f); glVertex2f( 0.7f, -0.6f);
        glEnd();

        if (frames == 2) {           /* grab one frame as evidence, then keep animating */
            glFinish();
            glReadPixels(0, 0, W, H, 0x1908 /*GL_RGBA*/, 0x1401 /*GL_UNSIGNED_BYTE*/, raw);
            havePix = 1;
        }
        if (wglSB) wglSB(hdc);
        frames++;

        MSG m;
        while (PeekMessageW(&m, 0, 0, 0, 1)) { TranslateMessage(&m); DispatchMessageW(&m); }
        Sleep(16);
    }

    sa("frames presented: "); sd((long)frames); sa("\r\n");
    if (havePix) {
        /* RGBA -> RGB, flip vertically (GL is bottom-up) */
        for (int y = 0; y < H; y++) {
            const u8 *src = raw + (u64)(H - 1 - y) * W * 4;
            u8 *dst = ppm + (u64)y * W * 3;
            for (int x = 0; x < W; x++) {
                dst[0] = src[0]; dst[1] = src[1]; dst[2] = src[2];
                src += 4; dst += 3;
            }
        }
        /* pixels differing from the top-left background pixel => "it really drew" */
        const u8 *bg = ppm;
        u32 diff = 0;
        for (u32 i = 0; i < (u32)(W * H * 3); i += 3)
            if (ppm[i] != bg[0] || ppm[i + 1] != bg[1] || ppm[i + 2] != bg[2]) diff++;
        sa("bg rgb: "); sd(bg[0]); sa(","); sd(bg[1]); sa(","); sd(bg[2]); sa("\r\n");
        sa("non-bg pixels: "); sd((long)diff); sa(" / "); sd(NPX); sa("\r\n");
        writeppm("C:\\mesa\\gl-demo.ppm", ppm);
        sa("wrote C:\\mesa\\gl-demo.ppm\r\n");
    } else {
        sa("no frame captured\r\n");
    }
    if (glGetError) { sa("glGetError: 0x"); sh(glGetError()); sa("\r\n"); }

    ReleaseDC(hwnd, hdc);
    DestroyWindow(hwnd);
    sa("===== done =====\r\n");
    flush();
    ExitProcess(0);
}
