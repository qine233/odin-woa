/* glprobe2.c - ARM64 Mesa capability probe, two paths:
 *   WGL  : exactly what a normal OpenGL app does (opengl32.dll + screen DC)
 *   EGL  : pbuffer + real rasterisation test (clear + readpixels)
 * Freestanding (no CRT); writes to C:\mesa\mesa-probe.txt.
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
__declspec(dllimport) void *__stdcall GetDC(void *hwnd);
__declspec(dllimport) int   __stdcall ChoosePixelFormat(void *hdc, const void *pfd);
__declspec(dllimport) int   __stdcall SetPixelFormat(void *hdc, int fmt, const void *pfd);
__declspec(dllimport) int   __stdcall ReleaseDC(void *hwnd, void *hdc);

void *memcpy(void *d, const void *s, u64 n) { u8 *p = d; const u8 *q = s; while (n--) *p++ = *q++; return d; }
void *memset(void *d, int c, u64 n) { u8 *p = d; while (n--) *p++ = (u8)c; return d; }

typedef struct {                    /* PIXELFORMATDESCRIPTOR, 40 bytes */
    u16 nSize, nVersion; u32 dwFlags;
    u8 iPixelType, iColorBits, iRedBits, iRedShift, iGreenBits, iGreenShift,
       iBlueBits, iBlueShift, iAlphaBits, iAlphaShift, iAccumBits, iAccumRedBits,
       iAccumGreenBits, iAccumBlueBits, iAccumAlphaBits, iDepthBits, iStencilBits,
       iAuxBuffers, iLayerType, iReserved;
    u32 dwLayerMask, dwVisibleMask, dwDamageMask;
} PFD;

typedef void *EGLDisplay; typedef void *EGLConfig; typedef void *EGLContext; typedef void *EGLSurface;
typedef unsigned int EGLint; typedef unsigned int EGLBoolean; typedef unsigned int EGLenum;

#define EGL_VENDOR 0x3053
#define EGL_VERSION 0x3054
#define EGL_EXTENSIONS 0x3055
#define EGL_CLIENT_APIS 0x308D
#define EGL_OPENGL_API 0x30A2
#define EGL_OPENGL_BIT 0x0008
#define EGL_SURFACE_TYPE 0x3033
#define EGL_PBUFFER_BIT 0x0001
#define EGL_RENDERABLE_TYPE 0x3040
#define EGL_WIDTH 0x3057
#define EGL_HEIGHT 0x3056
#define EGL_NONE 0x3038
#define GL_VENDOR 0x1F00
#define GL_RENDERER 0x1F01
#define GL_VERSION 0x1F02
#define GL_SHADING_LANGUAGE_VERSION 0x8B8C
#define GL_MAX_TEXTURE_SIZE 0x0D33
#define GL_NUM_EXTENSIONS 0x821D
#define GL_COLOR_BUFFER_BIT 0x4000
#define GL_RGBA 0x1908
#define GL_UNSIGNED_BYTE 0x1401

typedef const unsigned char *(__stdcall *P_glGetString)(u32);
typedef void (__stdcall *P_glGetIntegerv)(u32, int *);
typedef u32  (__stdcall *P_glGetError_)(void);
typedef void (__stdcall *P_glClearColor)(float, float, float, float);
typedef void (__stdcall *P_glClear)(u32);
typedef void (__stdcall *P_glReadPixels)(int, int, int, int, u32, u32, void *);
typedef void (__stdcall *P_glFinish)(void);
typedef void *(__stdcall *P_wglCreateContext)(void *);
typedef int  (__stdcall *P_wglMakeCurrent)(void *, void *);
typedef int  (__stdcall *P_wglChoosePixelFormat)(void *, const void *);
typedef int  (__stdcall *P_wglSetPixelFormat)(void *, int, const void *);
typedef void *(__stdcall *P_eglGetProcAddress)(const char *);
typedef EGLDisplay (__stdcall *P_eglGetDisplay)(void *);
typedef EGLBoolean (__stdcall *P_eglInitialize)(EGLDisplay, EGLint *, EGLint *);
typedef const char *(__stdcall *P_eglQueryString)(EGLDisplay, EGLint);
typedef EGLint (__stdcall *P_eglGetError)(void);
typedef EGLBoolean (__stdcall *P_eglBindAPI)(EGLenum);
typedef EGLBoolean (__stdcall *P_eglChooseConfig)(EGLDisplay, const EGLint *, EGLConfig *, EGLint, EGLint *);
typedef EGLContext (__stdcall *P_eglCreateContext)(EGLDisplay, EGLConfig, EGLContext, const EGLint *);
typedef EGLSurface (__stdcall *P_eglCreatePbufferSurface)(EGLDisplay, EGLConfig, const EGLint *);
typedef EGLBoolean (__stdcall *P_eglMakeCurrent)(EGLDisplay, EGLSurface, EGLSurface, EGLContext);

static char  lbuf[4096];
static char *lp = lbuf;
static void flush(void);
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
static void shex(const char *k, u64 v) { sa(k); sa(": 0x"); sh(v); sa("\r\n"); }

static void flush(void)
{
    static const char *const paths[] = { "C:\\mesa\\mesa-probe.txt", "C:\\Users\\Public\\woa-diag\\mesa.txt" };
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

static u16 wdir[512];
static u32 wlen(void) { u32 n = 0; while (wdir[n]) n++; return n; }
static void wtrunc(void) { u32 n = wlen(); while (n && wdir[n] != '\\') n--; wdir[n] = 0; }
static void wcat(const char *s) { u32 n = wlen(); while (*s) wdir[n++] = (u16)(u8)*s++; wdir[n] = 0; }

static P_eglGetProcAddress gpa_egl;
static void *glyph(void *hgl, const char *n)
{
    void *p = hgl ? GetProcAddress(hgl, n) : 0;
    if (!p && gpa_egl) p = gpa_egl(n);
    return p;
}

void main(void)
{
    u32 n = GetModuleFileNameW(0, wdir, 500);
    while (n && wdir[n] != '\\') n--;
    wdir[n] = 0;

    sa("===== mesa glprobe2 =====\r\n");
    sa("dir: "); for (u32 i = 0; wdir[i]; i++) *lp++ = (char)wdir[i]; sa("\r\n");
    flush();

    /* ---------------- WGL: what a normal app does ---------------- */
    sa("--- WGL ---\r\n");
    u32 base = wlen();
    wcat("\\opengl32.dll");
    void *hgl = LoadLibraryW(wdir);
    wdir[base] = 0;
    sa("opengl32.dll: "); sa(hgl ? "loaded" : "LOAD FAILED"); sa("\r\n");
    if (!hgl) shex("  GetLastError", GetLastError());
    flush();

    if (hgl) {
        P_wglCreateContext wglCreateContext = (P_wglCreateContext)GetProcAddress(hgl, "wglCreateContext");
        P_wglMakeCurrent  wglMakeCurrent  = (P_wglMakeCurrent)GetProcAddress(hgl, "wglMakeCurrent");
        P_glGetString     glGetString     = (P_glGetString)GetProcAddress(hgl, "glGetString");
        P_glGetIntegerv   glGetIntegerv   = (P_glGetIntegerv)GetProcAddress(hgl, "glGetIntegerv");
        sa("wgl/gl exports: ctx=");  sh(wglCreateContext ? 1 : 0);
        sa(" make="); sh(wglMakeCurrent ? 1 : 0);
        sa(" getString="); sh(glGetString ? 1 : 0); sa("\r\n");

        /* prefer Mesa's own wgl* entry points, fall back to gdi32 */
        P_wglChoosePixelFormat choosePF = (P_wglChoosePixelFormat)GetProcAddress(hgl, "wglChoosePixelFormat");
        P_wglSetPixelFormat    setPF    = (P_wglSetPixelFormat)GetProcAddress(hgl, "wglSetPixelFormat");
        sa("choosePF=" ); sh((u64)choosePF); sa(" setPF="); sh((u64)setPF); sa("\r\n");

        void *hdc = GetDC(0);
        sa("GetDC: "); sh((u64)hdc); sa("\r\n");
        PFD pfd; memset(&pfd, 0, sizeof pfd);
        pfd.nSize = (u16)sizeof pfd; pfd.nVersion = 1;
        pfd.dwFlags = 0x00000004 | 0x00000020 | 0x00000001;   /* DRAW_TO_WINDOW|SUPPORT_OPENGL|DOUBLEBUFFER */
        pfd.iPixelType = 0; pfd.iColorBits = 32; pfd.iDepthBits = 24;
        int fmt = choosePF ? choosePF(hdc, &pfd) : ChoosePixelFormat(hdc, &pfd);
        sa("ChoosePixelFormat: "); sd(fmt); sa("\r\n");
        if (fmt <= 0) {
            pfd.dwFlags = 0x00000004 | 0x00000020;   /* no double buffer */
            pfd.iDepthBits = 0;
            fmt = choosePF ? choosePF(hdc, &pfd) : ChoosePixelFormat(hdc, &pfd);
            sa("ChoosePixelFormat(no db/depth): "); sd(fmt); sa("\r\n");
        }
        if (fmt > 0) {
            int sp = setPF ? setPF(hdc, fmt, &pfd) : SetPixelFormat(hdc, fmt, &pfd);
            sa("SetPixelFormat: "); sd(sp); sa("\r\n");
            void *ctx = wglCreateContext(hdc);
            sa("wglCreateContext: "); sh((u64)ctx); sa("\r\n");
            if (ctx) {
                sa("wglMakeCurrent: "); sd(wglMakeCurrent(hdc, ctx)); sa("\r\n");
                if (glGetString) {
                    sname("GL_VENDOR", (const char *)glGetString(GL_VENDOR));
                    sname("GL_RENDERER", (const char *)glGetString(GL_RENDERER));
                    sname("GL_VERSION", (const char *)glGetString(GL_VERSION));
                    sname("GLSL", (const char *)glGetString(GL_SHADING_LANGUAGE_VERSION));
                    if (glGetIntegerv) {
                        int v = 0;
                        glGetIntegerv(GL_MAX_TEXTURE_SIZE, &v);
                        sa("GL_MAX_TEXTURE_SIZE: "); sd(v); sa("\r\n");
                        glGetIntegerv(GL_NUM_EXTENSIONS, &v);
                        sa("GL_NUM_EXTENSIONS: "); sd(v); sa("\r\n");
                    }
                }
            }
        }
        ReleaseDC(0, hdc);
        flush();
    }

    /* ---------------- EGL pbuffer + raster test ---------------- */
    sa("--- EGL ---\r\n");
    base = wlen();
    wcat("\\libEGL.dll");
    void *hegl = LoadLibraryW(wdir);
    wdir[base] = 0;
    sa("libEGL.dll: "); sa(hegl ? "loaded" : "LOAD FAILED"); sa("\r\n");
    if (!hegl) { shex("  GetLastError", GetLastError()); flush(); ExitProcess(2); }
    gpa_egl = (P_eglGetProcAddress)GetProcAddress(hegl, "eglGetProcAddress");
    sa("eglGetProcAddress: "); sh((u64)gpa_egl); sa("\r\n");
    flush();

    P_eglGetDisplay          eglGetDisplay          = (P_eglGetDisplay)glyph(hegl, "eglGetDisplay");
    P_eglInitialize          eglInitialize          = (P_eglInitialize)glyph(hegl, "eglInitialize");
    P_eglQueryString         eglQueryString         = (P_eglQueryString)glyph(hegl, "eglQueryString");
    P_eglGetError            eglGetError            = (P_eglGetError)glyph(hegl, "eglGetError");
    P_eglBindAPI             eglBindAPI             = (P_eglBindAPI)glyph(hegl, "eglBindAPI");
    P_eglChooseConfig        eglChooseConfig        = (P_eglChooseConfig)glyph(hegl, "eglChooseConfig");
    P_eglCreateContext       eglCreateContext       = (P_eglCreateContext)glyph(hegl, "eglCreateContext");
    P_eglCreatePbufferSurface eglCreatePbufferSurface = (P_eglCreatePbufferSurface)glyph(hegl, "eglCreatePbufferSurface");
    P_eglMakeCurrent         eglMakeCurrent         = (P_eglMakeCurrent)glyph(hegl, "eglMakeCurrent");

    EGLDisplay dpy = eglGetDisplay(0);
    EGLint maj = 0, min = 0;
    if (!dpy || !eglInitialize(dpy, &maj, &min)) {
        shex("eglInitialize failed", eglGetError()); flush(); ExitProcess(4);
    }
    sa("EGL "); sd(maj); sa("."); sd(min);
    sname("  vendor", eglQueryString(dpy, EGL_VENDOR));
    sname("  apis", eglQueryString(dpy, EGL_CLIENT_APIS));
    flush();

    if (!eglBindAPI(EGL_OPENGL_API)) { shex("eglBindAPI failed", eglGetError()); flush(); ExitProcess(5); }

    EGLint ca[9] = { EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_BIT, EGL_NONE };
    EGLConfig cfg = 0; EGLint ncfg = 0;
    if (!eglChooseConfig(dpy, ca, &cfg, 1, &ncfg) || ncfg < 1) {
        shex("eglChooseConfig failed", eglGetError()); flush(); ExitProcess(6);
    }
    EGLContext ctx = eglCreateContext(dpy, cfg, 0, 0);
    if (!ctx) { shex("eglCreateContext failed", eglGetError()); flush(); ExitProcess(7); }

    EGLint pa[7] = { EGL_WIDTH, 64, EGL_HEIGHT, 64, EGL_NONE };
    EGLSurface surf = eglCreatePbufferSurface(dpy, cfg, pa);
    sa("pbuffer: "); sh((u64)surf); sa("\r\n");
    if (!surf) { shex("eglCreatePbufferSurface failed", eglGetError()); flush(); ExitProcess(8); }

    if (!eglMakeCurrent(dpy, surf, surf, ctx)) {
        shex("eglMakeCurrent failed", eglGetError()); flush(); ExitProcess(9);
    }
    sa("context: current\r\n");
    flush();

    P_glGetString   glGetString2  = (P_glGetString)glyph(hgl, "glGetString");
    P_glGetIntegerv glGetIntegerv2 = (P_glGetIntegerv)glyph(hgl, "glGetIntegerv");
    P_glGetError_   glGetError2   = (P_glGetError_)glyph(hgl, "glGetError");
    P_glClearColor  glClearColor  = (P_glClearColor)glyph(hgl, "glClearColor");
    P_glClear       glClear       = (P_glClear)glyph(hgl, "glClear");
    P_glReadPixels  glReadPixels  = (P_glReadPixels)glyph(hgl, "glReadPixels");
    P_glFinish      glFinish      = (P_glFinish)glyph(hgl, "glFinish");
    sa("gl entry points: getString="); sh(glGetString2 ? 1 : 0);
    sa(" clear="); sh(glClear ? 1 : 0);
    sa(" readPixels="); sh(glReadPixels ? 1 : 0); sa("\r\n");
    if (!glGetString2) { sa("no GL entry points\r\n"); flush(); ExitProcess(10); }

    sname("EGL-GL_VENDOR", (const char *)glGetString2(GL_VENDOR));
    sname("EGL-GL_RENDERER", (const char *)glGetString2(GL_RENDERER));
    sname("EGL-GL_VERSION", (const char *)glGetString2(GL_VERSION));
    sname("EGL-GLSL", (const char *)glGetString2(GL_SHADING_LANGUAGE_VERSION));
    flush();

    if (glClearColor && glClear && glReadPixels) {
        glClearColor(0.2f, 0.4f, 0.6f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        u8 px[4] = { 0, 0, 0, 0 };
        glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
        if (glFinish) glFinish();
        sa("render: cleared rgba=");
        sh(px[0]); sa(","); sh(px[1]); sa(","); sh(px[2]); sa(","); sh(px[3]);
        sa("  (want 33,66,99,ff)\r\n");
        if (glGetError2) shex("glGetError", glGetError2());
    } else {
        sa("render: skippped, missing entry points\r\n");
    }
    sa("===== done =====\r\n");
    flush();
    ExitProcess(0);
}
