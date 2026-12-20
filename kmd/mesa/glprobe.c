/* glprobe.c - ARM64 user-mode EGL/GL capability probe (freestanding, no CRT).
 *
 * Loads libEGL.dll / opengl32.dll from its own directory (Mesa llvmpipe drop)
 * and reports what the software rasterizer exposes.  Result is appended to
 * C:\mesa\mesa-probe.txt (falls back to C:\Users\Public\woa-diag\mesa.txt).
 *
 * No graphics driver is needed: llvmpipe renders on the CPU.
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

void *memcpy(void *d, const void *s, u64 n) { u8 *p = d; const u8 *q = s; while (n--) *p++ = *q++; return d; }
void *memset(void *d, int c, u64 n) { u8 *p = d; while (n--) *p++ = (u8)c; return d; }

typedef void *EGLDisplay;
typedef void *EGLConfig;
typedef void *EGLContext;
typedef void *EGLSurface;
typedef unsigned int EGLint;
typedef unsigned int EGLBoolean;
typedef unsigned int EGLenum;

#define EGL_SUCCESS               0x3000
#define EGL_NOT_INITIALIZED       0x3001
#define EGL_BAD_ACCESS            0x3002
#define EGL_BAD_ALLOC             0x3003
#define EGL_BAD_ATTRIBUTE         0x3004
#define EGL_BAD_CONFIG            0x3005
#define EGL_BAD_CONTEXT           0x3006
#define EGL_BAD_CURRENT_SURFACE   0x3007
#define EGL_BAD_DISPLAY           0x3008
#define EGL_BAD_MATCH             0x3009
#define EGL_BAD_NATIVE_WINDOW     0x3008
#define EGL_BAD_PARAMETER         0x300C
#define EGL_BAD_SURFACE           0x300D
#define EGL_VENDOR                0x3053
#define EGL_VERSION               0x3054
#define EGL_EXTENSIONS            0x3055
#define EGL_CLIENT_APIS           0x308D
#define EGL_PLATFORM_SURFACELESS_MESA 0x31DD
#define EGL_PLATFORM_DEVICE_EXT   0x313F
#define EGL_OPENGL_API            0x30A2
#define EGL_OPENGL_BIT            0x0008
#define EGL_SURFACE_TYPE          0x3033
#define EGL_PBUFFER_BIT           0x0001
#define EGL_RENDERABLE_TYPE       0x3040
#define EGL_NONE                  0x3038

#define GL_VENDOR                 0x1F00
#define GL_RENDERER               0x1F01
#define GL_VERSION                0x1F02
#define GL_SHADING_LANGUAGE_VERSION 0x8B8C
#define GL_MAX_TEXTURE_SIZE       0x0D33
#define GL_NUM_EXTENSIONS         0x821D

typedef EGLDisplay  (__stdcall *P_getDisplay)(void *);
typedef EGLDisplay  (__stdcall *P_getPlatformDisplayEXT)(EGLenum, void *, const EGLint *);
typedef EGLBoolean  (__stdcall *P_initialize)(EGLDisplay, EGLint *, EGLint *);
typedef const char *(__stdcall *P_queryString)(EGLDisplay, EGLint);
typedef EGLint      (__stdcall *P_getError)(void);
typedef EGLBoolean  (__stdcall *P_bindAPI)(EGLenum);
typedef EGLBoolean  (__stdcall *P_chooseConfig)(EGLDisplay, const EGLint *, EGLConfig *, EGLint, EGLint *);
typedef EGLContext  (__stdcall *P_createContext)(EGLDisplay, EGLConfig, EGLContext, const EGLint *);
typedef EGLBoolean  (__stdcall *P_makeCurrent)(EGLDisplay, EGLSurface, EGLSurface, EGLContext);
typedef const unsigned char *(__stdcall *P_glGetString)(u32);
typedef void        (__stdcall *P_glGetIntegerv)(u32, int *);
typedef void *      (__stdcall *P_eglGetProcAddress)(const char *);

/* ---- tiny formatter ---------------------------------------------------- */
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
    static const char *const paths[] = {
        "C:\\mesa\\mesa-probe.txt",
        "C:\\Users\\Public\\woa-diag\\mesa.txt",
    };
    for (u32 i = 0; i < 2; i++) {
        /* FILE_APPEND_DATA = 4, OPEN_ALWAYS = 4, FILE_ATTRIBUTE_NORMAL = 0x80 */
        HANDLE h = CreateFileA(paths[i], 4, 3, 0, 4, 0x80, 0);
        if (h == (HANDLE)-1) continue;
        u32 w = 0;
        WriteFile(h, lbuf, (u32)(lp - lbuf), &w, 0);
        CloseHandle(h);
        break;
    }
    lp = lbuf;
}

/* ---- helpers ----------------------------------------------------------- */
static u16 wdir[512];

static u32 wlen(void) { u32 n = 0; while (wdir[n]) n++; return n; }
static void wcat(const char *s)
{
    u32 n = wlen();
    while (*s) wdir[n++] = (u16)(u8)*s++;
    wdir[n] = 0;
}

static void *syms[24];
static P_eglGetProcAddress gpa_egl;

static void *sym(void *h, const char *n)
{
    void *p = GetProcAddress(h, n);
    if (!p && gpa_egl) p = gpa_egl(n);
    return p;
}

void main(void)
{
    sa("===== mesa glprobe =====\r\n");

    u32 n = GetModuleFileNameW(0, wdir, 500);
    if (n == 0 || n >= 500) { sa("GetModuleFileNameW failed\r\n"); flush(); ExitProcess(1); }
    while (n && wdir[n] != '\\') n--;
    wdir[n] = 0;

    /* ---------------- EGL ---------------- */
    wcat("\\libEGL.dll");
    void *hegl = LoadLibraryW(wdir);
    sa("dir: ");
    for (u32 i = 0; wdir[i]; i++) { char c = (char)wdir[i]; if (c) *lp++ = c; }
    sa("\r\nlibEGL.dll: "); sa(hegl ? "loaded" : "LOAD FAILED"); sa("\r\n");
    if (!hegl) { shex("GetLastError", GetLastError()); flush(); ExitProcess(2); }
    flush();

    P_getDisplay            eglGetDisplay      = (P_getDisplay)sym(hegl, "eglGetDisplay");
    P_initialize            eglInitialize      = (P_initialize)sym(hegl, "eglInitialize");
    P_queryString           eglQueryString     = (P_queryString)sym(hegl, "eglQueryString");
    P_getError              eglGetError        = (P_getError)sym(hegl, "eglGetError");
    P_bindAPI               eglBindAPI         = (P_bindAPI)sym(hegl, "eglBindAPI");
    P_chooseConfig          eglChooseConfig    = (P_chooseConfig)sym(hegl, "eglChooseConfig");
    P_createContext         eglCreateContext   = (P_createContext)sym(hegl, "eglCreateContext");
    P_makeCurrent           eglMakeCurrent     = (P_makeCurrent)sym(hegl, "eglMakeCurrent");
    P_getPlatformDisplayEXT eglGetPlatformDisplayEXT =
        (P_getPlatformDisplayEXT)sym(hegl, "eglGetPlatformDisplayEXT");

    sa("entry points: getDisplay="); sh(eglGetDisplay ? 1 : 0);
    sa(" init="); sh(eglInitialize ? 1 : 0);
    sa(" queryString="); sh(eglQueryString ? 1 : 0);
    sa(" bindAPI="); sh(eglBindAPI ? 1 : 0);
    sa(" platformEXT="); sh(eglGetPlatformDisplayEXT ? 1 : 0);
    sa("\r\n");
    flush();
    if (!eglGetDisplay || !eglInitialize || !eglQueryString || !eglGetError) {
        sa("core egl entry points missing\r\n"); flush(); ExitProcess(3);
    }

    EGLint maj = 0, min = 0, err = 0;
    EGLDisplay dpy = 0;

    /* path A: surfaceless platform (no window, no DC) */
    if (eglGetPlatformDisplayEXT) {
        dpy = eglGetPlatformDisplayEXT(EGL_PLATFORM_SURFACELESS_MESA, 0, 0);
        sa("A surfaceless dpy: "); sh((u64)dpy); sa("\r\n");
        if (dpy) {
            if (!eglInitialize(dpy, &maj, &min)) {
                err = eglGetError();
                shex("A eglInitialize failed", err);
                dpy = 0;
            }
        }
    } else {
        sa("A eglGetPlatformDisplayEXT missing\r\n");
    }

    /* path B: default display (WGL/GDI backed) */
    if (!dpy) {
        dpy = eglGetDisplay(0);
        sa("B default dpy: "); sh((u64)dpy); sa("\r\n");
        if (!dpy || !eglInitialize(dpy, &maj, &min)) {
            shex("B eglInitialize failed", eglGetError());
            flush(); ExitProcess(4);
        }
    }

    sa("EGL version: "); sd(maj); sa("."); sd(min); sa("\r\n");
    sname("EGL_VENDOR", eglQueryString(dpy, EGL_VENDOR));
    sname("EGL_VERSION", eglQueryString(dpy, EGL_VERSION));
    sname("EGL_CLIENT_APIS", eglQueryString(dpy, EGL_CLIENT_APIS));
    {
        const char *e = eglQueryString(dpy, EGL_EXTENSIONS);
        sa("EGL_EXTENSIONS: "); sa(e ? "present(" : "null");
        if (e) { int c = 0; for (const char *p = e; *p; p++) if (*p == ' ') c++; sd(c + 1); sa(" entries"); }
        sa(")\r\n");
    }
    flush();

    if (!eglBindAPI || !eglBindAPI(EGL_OPENGL_API)) {
        shex("eglBindAPI(OPENGL) failed", eglGetError());
        flush(); ExitProcess(5);
    }

    EGLint cfgattr[9];
    cfgattr[0] = EGL_SURFACE_TYPE;  cfgattr[1] = EGL_PBUFFER_BIT;
    cfgattr[2] = EGL_RENDERABLE_TYPE; cfgattr[3] = EGL_OPENGL_BIT;
    cfgattr[4] = EGL_NONE;
    EGLConfig cfg = 0; EGLint ncfg = 0;
    if (!eglChooseConfig(dpy, cfgattr, &cfg, 1, &ncfg) || ncfg < 1) {
        shex("eglChooseConfig failed", eglGetError());
        flush(); ExitProcess(6);
    }
    sa("configs: "); sd(ncfg); sa("\r\n");

    EGLContext ctx = eglCreateContext(dpy, cfg, 0, 0);
    if (!ctx) { shex("eglCreateContext failed", eglGetError()); flush(); ExitProcess(7); }

    if (!eglMakeCurrent(dpy, 0, 0, ctx)) {
        shex("eglMakeCurrent failed", eglGetError());
        flush(); ExitProcess(8);
    }
    sa("context: current\r\n");
    flush();

    /* ---------------- GL ---------------- */
    P_glGetString    glGetString    = (P_glGetString)sym(hegl, "glGetString");
    P_glGetIntegerv  glGetIntegerv  = (P_glGetIntegerv)sym(hegl, "glGetIntegerv");
    if (!glGetString) {
        sa("glGetString missing\r\n"); flush(); ExitProcess(9);
    }
    sname("GL_VENDOR", (const char *)glGetString(GL_VENDOR));
    sname("GL_RENDERER", (const char *)glGetString(GL_RENDERER));
    sname("GL_VERSION", (const char *)glGetString(GL_VERSION));
    sname("GL_SHADING_LANGUAGE_VERSION", (const char *)glGetString(GL_SHADING_LANGUAGE_VERSION));

    if (glGetIntegerv) {
        int v = 0;
        glGetIntegerv(GL_MAX_TEXTURE_SIZE, &v);
        sa("GL_MAX_TEXTURE_SIZE: "); sd(v); sa("\r\n");
        glGetIntegerv(GL_NUM_EXTENSIONS, &v);
        sa("GL_NUM_EXTENSIONS: "); sd(v); sa("\r\n");
    }
    sa("===== done =====\r\n");
    flush();
    ExitProcess(0);
}
