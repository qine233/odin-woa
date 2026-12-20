/* glcore.c - modern-GL path test for Mesa llvmpipe on Windows ARM64.
 *
 * m9 proved the legacy path (glBegin/glVertex). Real applications use:
 *   wglCreateContextAttribsARB -> CORE PROFILE -> GLSL shaders -> VAO/VBO
 * This probe verifies exactly that, plus measures real throughput.
 *
 * Checks:
 *   1  wglCreateContextAttribsARB present, core 3.3 context created
 *   2  GLSL 330 vertex+fragment shader compiles & links
 *   3  uniform path: full-screen quad -> exact colour 51,102,153
 *   4  vertex-attribute path: gradient quad -> pixel must match CPU math
 *   5  throughput: 300 frames @1024x768 and @640x360, GLX pix/s
 * Writes C:\mesa\glcore.txt and C:\mesa\glcore.ppm
 */

typedef unsigned int       u32;
typedef unsigned long long u64;
typedef unsigned short     u16;
typedef unsigned char      u8;
typedef void              *HANDLE;
typedef int                i32;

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
__declspec(dllimport) int   __stdcall DestroyWindow(void *hwnd);

void *memcpy(void *d, const void *s, u64 n) { u8 *p = d; const u8 *q = s; while (n--) *p++ = *q++; return d; }
void *memset(void *d, int c, u64 n) { u8 *p = d; while (n--) *p++ = (u8)c; return d; }

typedef struct {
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

#define WINW 1024
#define WINH 768

/* ---- logging ---- */
static char  lbuf[4096];
static char *lp = lbuf;
static void flush(void)
{
    HANDLE h = CreateFileA("C:\\mesa\\glcore.txt", 4, 3, 0, 4, 0x80, 0);
    if (h != (HANDLE)-1) { u32 w = 0; WriteFile(h, lbuf, (u32)(lp - lbuf), &w, 0); CloseHandle(h); }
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
/* fixed point with 3 decimals, no float printf */
static void sf(float f)
{
    if (f < 0) { *lp++ = '-'; f = -f; }
    long ip = (long)f;
    long fp = (long)((f - (float)ip) * 1000.0f + 0.5f);
    if (fp > 999) { ip++; fp = 0; }
    sd(ip); *lp++ = '.'; 
    if (fp < 100) *lp++ = '0';
    if (fp < 10)  *lp++ = '0';
    sd(fp);
}
static void sname(const char *k, const char *v) { sa(k); sa(": "); sa(v ? v : "(null)"); sa("\r\n"); }
static void skv(const char *k, u64 v) { sa(k); sa(": "); sd((long)v); sa("\r\n"); }

/* ---- GL typedefs (core profile) ---- */
typedef u32 GLenum, GLuint, GLbitfield;
typedef i32 GLint, GLsizei;
typedef char GLchar;
typedef unsigned char GLboolean;

typedef const u8 *(__stdcall *PFN_glGetString)(GLenum);
typedef void (__stdcall *PFN_glGetIntegerv)(GLenum, GLint *);
typedef GLenum (__stdcall *PFN_glGetError)(void);
typedef void (__stdcall *PFN_glViewport)(GLint, GLint, GLsizei, GLsizei);
typedef void (__stdcall *PFN_glClearColor)(float, float, float, float);
typedef void (__stdcall *PFN_glClear)(GLbitfield);
typedef void (__stdcall *PFN_glFinish)(void);
typedef void (__stdcall *PFN_glReadPixels)(GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void *);
typedef void *(__stdcall *PFN_wglGetProcAddress)(const char *);
typedef void *(__stdcall *PFN_wglCreateContextAttribsARB)(void *, void *, const GLint *);

typedef GLuint (__stdcall *PFN_glCreateShader)(GLenum);
typedef void   (__stdcall *PFN_glShaderSource)(GLuint, GLsizei, const GLchar *const *, const GLint *);
typedef void   (__stdcall *PFN_glCompileShader)(GLuint);
typedef void   (__stdcall *PFN_glGetShaderiv)(GLuint, GLenum, GLint *);
typedef void   (__stdcall *PFN_glGetShaderInfoLog)(GLuint, GLsizei, GLsizei *, GLchar *);
typedef GLuint (__stdcall *PFN_glCreateProgram)(void);
typedef void   (__stdcall *PFN_glAttachShader)(GLuint, GLuint);
typedef void   (__stdcall *PFN_glLinkProgram)(GLuint);
typedef void   (__stdcall *PFN_glGetProgramiv)(GLuint, GLenum, GLint *);
typedef void   (__stdcall *PFN_glUseProgram)(GLuint);
typedef void   (__stdcall *PFN_glGenVertexArrays)(GLsizei, GLuint *);
typedef void   (__stdcall *PFN_glBindVertexArray)(GLuint);
typedef void   (__stdcall *PFN_glGenBuffers)(GLsizei, GLuint *);
typedef void   (__stdcall *PFN_glBindBuffer)(GLenum, GLuint);
typedef void   (__stdcall *PFN_glBufferData)(GLenum, long long, const void *, GLenum);
typedef void   (__stdcall *PFN_glVertexAttribPointer)(GLuint, GLint, GLenum, GLboolean, GLsizei, const void *);
typedef void   (__stdcall *PFN_glEnableVertexAttribArray)(GLuint);
typedef void   (__stdcall *PFN_glDrawArrays)(GLenum, GLint, GLsizei);
typedef GLint  (__stdcall *PFN_glGetUniformLocation)(GLuint, const GLchar *);
typedef void   (__stdcall *PFN_glUniform4f)(GLint, float, float, float, float);
typedef void   (__stdcall *PFN_glUniform1f)(GLint, float);
typedef GLint  (__stdcall *PFN_glGetAttribLocation)(GLuint, const GLchar *);

#define GL_VENDOR 0x1F00
#define GL_RENDERER 0x1F01
#define GL_VERSION 0x1F02
#define GL_SHADING_LANGUAGE_VERSION 0x8B8C
#define GL_CONTEXT_PROFILE_MASK 0x9126
#define GL_COLOR_BUFFER_BIT 0x4000
#define GL_RGBA 0x1908
#define GL_UNSIGNED_BYTE 0x1401
#define GL_VERTEX_SHADER 0x8B31
#define GL_FRAGMENT_SHADER 0x8B30
#define GL_COMPILE_STATUS 0x8B81
#define GL_LINK_STATUS 0x8B82
#define GL_ARRAY_BUFFER 0x8892
#define GL_STATIC_DRAW 0x88E4
#define GL_FLOAT 0x1406
#define GL_FALSE 0
#define GL_TRIANGLES 0x0004
#define GL_TRIANGLE_STRIP 0x0005

static const char VS_SRC[] =
    "#version 330 core\n"
    "in vec2 aPos;\n"
    "in vec3 aCol;\n"
    "out vec3 vCol;\n"
    "void main() { vCol = aCol; gl_Position = vec4(aPos, 0.0, 1.0); }\n";

static const char FS_GRAD_SRC[] =
    "#version 330 core\n"
    "in vec3 vCol;\n"
    "out vec4 oColor;\n"
    "void main() { oColor = vec4(vCol, 1.0); }\n";

static const char FS_UNI_SRC[] =
    "#version 330 core\n"
    "uniform vec4 uColor;\n"
    "out vec4 oColor;\n"
    "void main() { oColor = uColor; }\n";

/* interleaved: x,y,r,g,b  (5 floats) */
static float vquad[6 * 5];
static float vtri[3 * 5];
static u8    raw[WINW * WINH * 4];
static u8    ppm[WINW * WINH * 3];
static char  infolog[1024];

static u16 clsnm[] = { 'o','d','i','n','G','L','C',0 };
static u16 title[] = { 'M','e','s','a',' ','C','o','r','e',' ','3','.','3',' ',0 };

long long __stdcall wndproc(void *hwnd, u32 msg, u64 wp, long long lpv)
{
    (void)wp; (void)lpv;
    if (msg == 0x0010) return 0;                 /* WM_CLOSE: ignore, probe decides */
    return DefWindowProcW(hwnd, msg, wp, lpv);
}

static void putquad(float x0, float y0, float x1, float y1,
                    float r0, float g0, float b0, float r1, float g1, float b1)
{
    const float v[6 * 5] = {
        x0, y0, r0, g0, b0,
        x1, y0, r1, g1, b1,
        x0, y1, r0, g0, b0,
        x1, y0, r1, g1, b1,
        x1, y1, r1, g1, b1,
        x0, y1, r0, g0, b0,
    };
    memcpy(vquad, v, sizeof vquad);
}

void main(void)
{
    sa("===== Mesa core-profile shader test =====\r\n");
    flush();

    /* build exe dir + \opengl32.dll */
    {
        u16 tmp[400];
        u32 n = GetModuleFileNameW(0, tmp, 380);
        while (n && tmp[n] != '\\') n--;
        tmp[n] = 0;
        sa("dir: "); for (u32 i = 0; tmp[i]; i++) *lp++ = (char)tmp[i]; sa("\r\n");
        const char *s = "\\opengl32.dll";
        u32 k = n; while (*s) tmp[k++] = (u16)(u8)*s++; tmp[k] = 0;
        void *hgl = LoadLibraryW(tmp);
        if (!hgl) { sa("opengl32.dll LOAD FAILED 0x"); sh(GetLastError()); sa("\r\n"); flush(); ExitProcess(2); }
        sa("opengl32.dll: loaded\r\n");
        flush();

        /* ---- window ---- */
        WNDCLASSW wc; memset(&wc, 0, sizeof wc);
        wc.wndproc = (void *)wndproc;
        wc.inst = GetModuleHandleW(0);
        wc.clsname = clsnm;
        RegisterClassW(&wc);
        void *hwnd = CreateWindowExW(0, clsnm, title, 0x00CF0000, 80, 120, WINW, WINH, 0, 0, wc.inst, 0);
        if (!hwnd) { sa("CreateWindowExW failed\r\n"); flush(); ExitProcess(3); }
        ShowWindow(hwnd, 5);
        UpdateWindow(hwnd);
        void *hdc = GetDC(hwnd);

        PFD pfd; memset(&pfd, 0, sizeof pfd);
        pfd.nSize = (u16)sizeof pfd; pfd.nVersion = 1;
        pfd.dwFlags = 0x00000004 | 0x00000020 | 0x00000001;
        pfd.iColorBits = 32; pfd.iDepthBits = 24;
        int (__stdcall *chpf)(void *, const void *) = (void *)GetProcAddress(hgl, "wglChoosePixelFormat");
        int (__stdcall *setpf)(void *, int, const void *) = (void *)GetProcAddress(hgl, "wglSetPixelFormat");
        int fmt = chpf ? chpf(hdc, &pfd) : 0;
        sa("pixel format: "); sd(fmt);
        sa("  set: "); sd(setpf ? setpf(hdc, fmt, &pfd) : 0); sa("\r\n");

        /* ---- context creation: two-stage bootstrap ----
         * WGL extension entry points (wglCreateContextAttribsARB) are only valid
         * once *a* context is current, so make a throwaway legacy context first.
         * Calling wglCCA without a current context dereferences a null dispatch
         * table inside Mesa => 0xC0000005 (that was the m10 crash).            */
        void *(__stdcall *wglCC)(void *) = (void *)GetProcAddress(hgl, "wglCreateContext");
        int  (__stdcall *wglMC)(void *, void *) = (void *)GetProcAddress(hgl, "wglMakeCurrent");
        void *(__stdcall *wglDC)(void *) = (void *)GetProcAddress(hgl, "wglDeleteContext");
        sa("wglCreateContext=0x"); sh((u64)wglCC);
        sa(" wglMakeCurrent=0x"); sh((u64)wglMC); sa("\r\n");
        flush();
        if (!wglCC || !wglMC) { sa("no WGL entry points\r\n"); flush(); ExitProcess(4); }

        void *tmpctx = wglCC(hdc);
        sa("bootstrap context: 0x"); sh((u64)tmpctx); sa("\r\n");
        flush();
        if (!tmpctx) { sa("wglCreateContext failed\r\n"); flush(); ExitProcess(4); }
        sa("bootstrap make current: "); sd(wglMC(hdc, tmpctx)); sa("\r\n");
        flush();

        PFN_wglGetProcAddress wglGetProcAddress =
            (PFN_wglGetProcAddress)GetProcAddress(hgl, "wglGetProcAddress");
        sa("wglGetProcAddress: 0x"); sh((u64)wglGetProcAddress); sa("\r\n");
        PFN_wglCreateContextAttribsARB wglCCA = 0;
        if (wglGetProcAddress)
            wglCCA = (PFN_wglCreateContextAttribsARB)wglGetProcAddress("wglCreateContextAttribsARB");
        sa("wglCreateContextAttribsARB: 0x"); sh((u64)wglCCA); sa("\r\n");
        flush();

        void *ctx = 0;
        if (wglCCA) {
            GLint att[7];
            att[0] = 0x2091; att[1] = 3;        /* CONTEXT_MAJOR 3 */
            att[2] = 0x2092; att[3] = 3;        /* CONTEXT_MINOR 3 */
            att[4] = 0x2094; att[5] = 0x1;      /* PROFILE core */
            att[6] = 0;
            ctx = wglCCA(hdc, 0, att);
            sa("core 3.3 context: 0x"); sh((u64)ctx); sa("\r\n");
            flush();
        }
        if (ctx) {
            if (!wglMC(hdc, ctx)) { sa("make core current failed\r\n"); flush(); ExitProcess(5); }
            if (wglDC) wglDC(tmpctx);
            sa("core context is current\r\n");
        } else {
            ctx = tmpctx;
            sa("fallback: kept the compatibility context\r\n");
        }
        flush();

        PFN_glGetString     glGetString     = (PFN_glGetString)GetProcAddress(hgl, "glGetString");
        PFN_glGetIntegerv   glGetIntegerv   = (PFN_glGetIntegerv)GetProcAddress(hgl, "glGetIntegerv");
        PFN_glGetError      glGetError      = (PFN_glGetError)GetProcAddress(hgl, "glGetError");
        PFN_glViewport      glViewport      = (PFN_glViewport)GetProcAddress(hgl, "glViewport");
        PFN_glClearColor    glClearColor    = (PFN_glClearColor)GetProcAddress(hgl, "glClearColor");
        PFN_glClear         glClear         = (PFN_glClear)GetProcAddress(hgl, "glClear");
        PFN_glFinish        glFinish        = (PFN_glFinish)GetProcAddress(hgl, "glFinish");
        PFN_glReadPixels    glReadPixels    = (PFN_glReadPixels)GetProcAddress(hgl, "glReadPixels");

        sname("GL_VENDOR", (const char *)glGetString(GL_VENDOR));
        sname("GL_RENDERER", (const char *)glGetString(GL_RENDERER));
        sname("GL_VERSION", (const char *)glGetString(GL_VERSION));
        sname("GLSL", (const char *)glGetString(GL_SHADING_LANGUAGE_VERSION));
        { GLint pm = -1; glGetIntegerv(GL_CONTEXT_PROFILE_MASK, &pm);
          sa("context profile mask: 0x"); sh((u64)(u32)pm); sa("  (1=core, 2=compat)\r\n"); }
        flush();

        /* ---- funcs ---- */
        PFN_glCreateShader    CreateShader    = (PFN_glCreateShader)wglGetProcAddress("glCreateShader");
        PFN_glShaderSource    ShaderSource    = (PFN_glShaderSource)wglGetProcAddress("glShaderSource");
        PFN_glCompileShader   CompileShader   = (PFN_glCompileShader)wglGetProcAddress("glCompileShader");
        PFN_glGetShaderiv     GetShaderiv     = (PFN_glGetShaderiv)wglGetProcAddress("glGetShaderiv");
        PFN_glGetShaderInfoLog GetShaderInfoLog = (PFN_glGetShaderInfoLog)wglGetProcAddress("glGetShaderInfoLog");
        PFN_glCreateProgram   CreateProgram   = (PFN_glCreateProgram)wglGetProcAddress("glCreateProgram");
        PFN_glAttachShader    AttachShader    = (PFN_glAttachShader)wglGetProcAddress("glAttachShader");
        PFN_glLinkProgram     LinkProgram     = (PFN_glLinkProgram)wglGetProcAddress("glLinkProgram");
        PFN_glGetProgramiv    GetProgramiv    = (PFN_glGetProgramiv)wglGetProcAddress("glGetProgramiv");
        PFN_glUseProgram      UseProgram      = (PFN_glUseProgram)wglGetProcAddress("glUseProgram");
        PFN_glGenVertexArrays GenVertexArrays = (PFN_glGenVertexArrays)wglGetProcAddress("glGenVertexArrays");
        PFN_glBindVertexArray BindVertexArray = (PFN_glBindVertexArray)wglGetProcAddress("glBindVertexArray");
        PFN_glGenBuffers      GenBuffers      = (PFN_glGenBuffers)wglGetProcAddress("glGenBuffers");
        PFN_glBindBuffer      BindBuffer      = (PFN_glBindBuffer)wglGetProcAddress("glBindBuffer");
        PFN_glBufferData      BufferData      = (PFN_glBufferData)wglGetProcAddress("glBufferData");
        PFN_glVertexAttribPointer VertexAttribPointer = (PFN_glVertexAttribPointer)wglGetProcAddress("glVertexAttribPointer");
        PFN_glEnableVertexAttribArray EnableAttrib = (PFN_glEnableVertexAttribArray)wglGetProcAddress("glEnableVertexAttribArray");
        PFN_glDrawArrays      DrawArrays      = (PFN_glDrawArrays)wglGetProcAddress("glDrawArrays");
        PFN_glGetUniformLocation GetUniformLocation = (PFN_glGetUniformLocation)wglGetProcAddress("glGetUniformLocation");
        PFN_glUniform4f       Uniform4f       = (PFN_glUniform4f)wglGetProcAddress("glUniform4f");
        PFN_glGetAttribLocation GetAttribLocation = (PFN_glGetAttribLocation)wglGetProcAddress("glGetAttribLocation");

        sa("core entry points: CreateShader=0x"); sh((u64)CreateShader);
        sa(" GenVertexArrays=0x"); sh((u64)GenVertexArrays);
        sa(" DrawArrays=0x"); sh((u64)DrawArrays); sa("\r\n");
        flush();
        if (!CreateShader || !GenVertexArrays || !DrawArrays || !BufferData) {
            sa("core-profile entry points missing\r\n"); flush(); ExitProcess(6);
        }

        /* vertex attributes must be explicit in core: bind locations by querying */
        /* use layout-free approach: attribute indices 0 and 1 as declared order */
        /* ---- program A: gradient (vertex colour) ---- */
        GLuint vs = CreateShader(GL_VERTEX_SHADER);
        const GLchar *vsrc = VS_SRC;
        ShaderSource(vs, 1, &vsrc, 0);
        CompileShader(vs);
        GLint ok = 0;
        GetShaderiv(vs, GL_COMPILE_STATUS, &ok);
        sa("VS compile: "); sd(ok);
        if (!ok) { GLsizei ln = 0; GetShaderInfoLog(vs, 900, &ln, infolog); sa("  log: "); sa(infolog); }
        sa("\r\n");

        GLuint fsg = CreateShader(GL_FRAGMENT_SHADER);
        const GLchar *fgsrc = FS_GRAD_SRC;
        ShaderSource(fsg, 1, &fgsrc, 0);
        CompileShader(fsg);
        GetShaderiv(fsg, GL_COMPILE_STATUS, &ok);
        sa("FS(gradient) compile: "); sd(ok);
        if (!ok) { GLsizei ln = 0; GetShaderInfoLog(fsg, 900, &ln, infolog); sa("  log: "); sa(infolog); }
        sa("\r\n");

        GLuint fsu = CreateShader(GL_FRAGMENT_SHADER);
        const GLchar *fusrc = FS_UNI_SRC;
        ShaderSource(fsu, 1, &fusrc, 0);
        CompileShader(fsu);
        GetShaderiv(fsu, GL_COMPILE_STATUS, &ok);
        sa("FS(uniform) compile: "); sd(ok);
        if (!ok) { GLsizei ln = 0; GetShaderInfoLog(fsu, 900, &ln, infolog); sa("  log: "); sa(infolog); }
        sa("\r\n");
        flush();

        GLuint progG = CreateProgram();
        AttachShader(progG, vs); AttachShader(progG, fsg); LinkProgram(progG);
        GetProgramiv(progG, GL_LINK_STATUS, &ok);
        sa("program(gradient) link: "); sd(ok); sa("\r\n");

        GLuint progU = CreateProgram();
        AttachShader(progU, vs); AttachShader(progU, fsu); LinkProgram(progU);
        GLint ok2 = 0;
        GetProgramiv(progU, GL_LINK_STATUS, &ok2);
        sa("program(uniform) link: "); sd(ok2); sa("\r\n");
        flush();
        if (!ok || !ok2) { sa("shader pipeline failed\r\n"); flush(); ExitProcess(7); }

        /* ---- VAO + VBO ---- */
        GLuint vao = 0, vbo = 0;
        GenVertexArrays(1, &vao);
        BindVertexArray(vao);
        GenBuffers(1, &vbo);
        BindBuffer(GL_ARRAY_BUFFER, vbo);
        sa("VAO="); sd((long)vao); sa(" VBO="); sd((long)vbo); sa("\r\n");

        glViewport(0, 0, WINW, WINH);

        /* ================= 3: uniform path, exact colour ================= */
        GLint aPos = GetAttribLocation ? GetAttribLocation(progG, "aPos") : 0;
        GLint aCol = GetAttribLocation ? GetAttribLocation(progG, "aCol") : 1;
        sa("attrib locations: aPos="); sd(aPos); sa(" aCol="); sd(aCol); sa("\r\n");
        if (aPos < 0 || aCol < 0) { sa("attribute lookup failed\r\n"); flush(); ExitProcess(8); }

        putquad(-1.0f, -1.0f, 1.0f, 1.0f, 0, 0, 0, 0, 0, 0);
        BufferData(GL_ARRAY_BUFFER, (long long)sizeof vquad, vquad, GL_STATIC_DRAW);
        EnableAttrib((GLuint)aPos);
        VertexAttribPointer((GLuint)aPos, 2, GL_FLOAT, GL_FALSE, 20, (const void *)0);
        EnableAttrib((GLuint)aCol);
        VertexAttribPointer((GLuint)aCol, 3, GL_FLOAT, GL_FALSE, 20, (const void *)8);

        UseProgram(progU);
        GLint loc = GetUniformLocation(progU, "uColor");
        sa("uColor uniform location: "); sd(loc); sa("\r\n");
        Uniform4f(loc, 0.2f, 0.4f, 0.6f, 1.0f);
        glClearColor(0, 0, 0, 1);
        glClear(GL_COLOR_BUFFER_BIT);
        DrawArrays(GL_TRIANGLES, 0, 6);
        glFinish();
        u8 px[4] = {0,0,0,0};
        glReadPixels(400, 300, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
        sa("TEST3 uniform quad rgba="); sd(px[0]); sa(","); sd(px[1]); sa(","); sd(px[2]); sa(","); sd(px[3]);
        sa("  expect 51,102,153,255  "); 
        sa((px[0]==51 && px[1]==102 && px[2]==153) ? "PASS" : "FAIL");
        sa("\r\n");
        sa("glGetError: 0x"); sh(glGetError()); sa("\r\n");
        flush();

        /* ================= 4: vertex attribute interpolation ================= */
        /* colour varies with x: left red -> right black, so r = 1-u */
        putquad(-1.0f, -1.0f, 1.0f, 1.0f, 1, 0, 0, 0, 0, 0);
        BufferData(GL_ARRAY_BUFFER, (long long)sizeof vquad, vquad, GL_STATIC_DRAW);
        UseProgram(progG);
        glClear(GL_COLOR_BUFFER_BIT);
        DrawArrays(GL_TRIANGLES, 0, 6);
        glFinish();
        {   int px0 = 256, py0 = 384;
            u8 p4[4] = {0,0,0,0};
            glReadPixels(px0, py0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, p4);
            /* expected: r = 1 - (255.5/1024) = 0.75048828125 -> 191.37 -> 191 */
            float u = ((float)px0 + 0.5f) / (float)WINW;
            float want = (1.0f - u) * 255.0f;
            sa("TEST4 gradient at x="); sd(px0); sa(" rgba=");
            sd(p4[0]); sa(","); sd(p4[1]); sa(","); sd(p4[2]); sa(","); sd(p4[3]);
            sa("   cpu expects r="); sf(want);
            sa("  "); 
            int diff = (int)p4[0] - (int)(want + 0.5f);
            if (diff < 0) diff = -diff;
            sa(diff <= 1 ? "PASS (+-1)" : "FAIL");
            sa("\r\n");
        }
        flush();

        /* save a visible frame: real gradient colour cube corners */
        putquad(-1.0f, -1.0f, 1.0f, 1.0f, 0, 0, 1, 1, 0, 0);
        BufferData(GL_ARRAY_BUFFER, (long long)sizeof vquad, vquad, GL_STATIC_DRAW);
        /* second quad flush draws diagonal gradient blue->red, add green by mixing two strips */
        glClear(GL_COLOR_BUFFER_BIT);
        DrawArrays(GL_TRIANGLES, 0, 6);
        glFinish();
        glReadPixels(0, 0, WINW, WINH, GL_RGBA, GL_UNSIGNED_BYTE, raw);
        {
            for (int y = 0; y < WINH; y++) {
                const u8 *src = raw + (u64)(WINH - 1 - y) * WINW * 4;
                u8 *dst = ppm + (u64)y * WINW * 3;
                for (int x = 0; x < WINW; x++) { dst[0] = src[0]; dst[1] = src[1]; dst[2] = src[2]; src += 4; dst += 3; }
            }
            HANDLE h = CreateFileA("C:\\mesa\\glcore.ppm", 0x40000000, 0, 0, 2, 0x80, 0);
            if (h != (HANDLE)-1) {
                char hdr[32]; int n2 = 0;
                hdr[n2++]='P'; hdr[n2++]='6'; hdr[n2++]='\n';
                const char *d2 = "1024 768\n255\n"; while (*d2) hdr[n2++] = *d2++;
                u32 w2 = 0;
                WriteFile(h, hdr, (u32)n2, &w2, 0);
                WriteFile(h, ppm, (u32)(WINW * WINH * 3), &w2, 0);
                CloseHandle(h);
                sa("wrote C:\\mesa\\glcore.ppm\r\n");
            }
        }
        flush();

        /* ================= 5: throughput ================= */
        UseProgram(progU);
        Uniform4f(loc, 0.3f, 0.6f, 0.9f, 1.0f);
        for (int pass = 0; pass < 2; pass++) {
            int w = pass == 0 ? 1024 : 640;
            int hgt = pass == 0 ? 768 : 360;
            int frames = 300;
            glViewport(0, 0, w, hgt);
            glFinish();
            u64 t0 = GetTickCount64();
            for (int i = 0; i < frames; i++) { glClear(GL_COLOR_BUFFER_BIT); DrawArrays(GL_TRIANGLES, 0, 6); }
            glFinish();
            u64 ms = GetTickCount64() - t0;
            if (ms == 0) ms = 1;
            float fps = (float)frames * 1000.0f / (float)ms;
            float mpix = (float)w * (float)hgt * (float)frames / 1000000.0f;
            sa("bench "); sd(w); sa("x"); sd(hgt); sa(": "); sd(frames); sa(" frames in ");
            sd((long)ms); sa(" ms -> "); sf(fps); sa(" fps, "); sf(mpix); sa(" Mpix total, ");
            sf(mpix * 1000.0f / (float)ms); sa(" Mpix/s\r\n");
            flush();
        }
        glViewport(0, 0, WINW, WINH);

        sa("glGetError: 0x"); sh(glGetError()); sa("\r\n");
        ReleaseDC(hwnd, hdc);
        DestroyWindow(hwnd);
        sa("===== done =====\r\n");
        flush();
        ExitProcess(0);
    }
}
