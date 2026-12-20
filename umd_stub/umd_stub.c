/*
 * q2qa660umd helper stub (odin-only, diagnostic).
 *
 * Purpose: prove dxgkrnl actually loads the user-mode driver named by the display
 * class key (UserModeDriverName) before we invest in a real Mesa build.
 *
 * DllMain writes an append-only marker to C:\Users\Public\q2qumd.txt naming the
 * process that loaded us. OpenAdapter10_2 returns E_FAIL so WDDM stays on the
 * miniport's CPU-copy present path (no behaviour change for the desktop).
 *
 * Build (macOS, Homebrew LLVM 23):
 *   /opt/homebrew/opt/llvm/bin/llvm-dlltool -m arm64 -d kernel32.def -l kernel32.lib
 *   /opt/homebrew/opt/llvm/bin/clang-cl --target=aarch64-pc-windows-msvc /c /O1 /GS- \
 *       /D_ARM64_ /DUNDNAME umd_stub.c
 *   /opt/homebrew/opt/llvm/bin/lld-link /dll /noentry:0 /machine:arm64 \
 *       /out:q2qa660umd.dll umd_stub.obj kernel32.lib
 */

typedef void *HANDLE;
typedef unsigned int DWORD;
typedef int BOOL;
typedef unsigned short WCHAR;
typedef void *LPVOID;

#define DLL_PROCESS_ATTACH 1
#define GENERIC_WRITE  0x40000000u
#define FILE_APPEND_DATA 0x00000004u
#define FILE_SHARE_READ  0x00000001u
#define FILE_SHARE_WRITE 0x00000002u
#define OPEN_ALWAYS 4u
#define FILE_ATTRIBUTE_NORMAL 0x00000080u
#define INVALID_HANDLE_VALUE ((HANDLE)(long long)-1)
#define MAX_PATH 260

__declspec(dllimport) HANDLE __stdcall CreateFileW(const WCHAR *name, DWORD access, DWORD share,
    LPVOID sa, DWORD disposition, DWORD flags, HANDLE templ);
__declspec(dllimport) BOOL __stdcall WriteFile(HANDLE f, const void *buf, DWORD len, DWORD *written, LPVOID ov);
__declspec(dllimport) BOOL __stdcall CloseHandle(HANDLE h);
__declspec(dllimport) DWORD __stdcall GetModuleFileNameW(HANDLE module, WCHAR *name, DWORD size);

static WCHAR q2q_umd_path[] = L"C:\\Users\\Public\\q2qumd.txt";
static WCHAR q2q_umd_path2[] = L"C:\\Windows\\Temp\\q2qumd.txt";

static void q2q_marker(void);

/* Exported data pointer: forces lld to emit a .reloc section.  Without it a DLL that
 * also has DYNAMIC_BASE cannot be mapped and the loader refuses the image (no DllMain). */
__declspec(dllexport) const void *q2q_anchor = (const void *)&q2q_marker;

static DWORD q2q_strlenw(const WCHAR *s)
{
    DWORD n = 0;
    while (s[n]) ++n;
    return n;
}

static void q2q_append(const WCHAR *s, DWORD len, char *out, DWORD cap, DWORD *pos)
{
    DWORD i;
    for (i = 0; i < len && *pos + 1 < cap; ++i) out[(*pos)++] = (char)(s[i] & 0x7f);
}

static void q2q_write(const WCHAR *path, const char *line, DWORD pos)
{
    DWORD written = 0;
    HANDLE f;

    f = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
        (LPVOID)0, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, (HANDLE)0);
    if (f == INVALID_HANDLE_VALUE) {
        f = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
            (LPVOID)0, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, (HANDLE)0);
    }
    if (f != INVALID_HANDLE_VALUE) {
        WriteFile(f, line, pos, &written, (LPVOID)0);
        CloseHandle(f);
    }
}

static void q2q_marker(void)
{
    WCHAR image[MAX_PATH];
    char line[600];
    DWORD pos = 0, len;

    len = GetModuleFileNameW((HANDLE)0, image, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) len = 0;

    q2q_append(L"umd loaded by ", 14, line, sizeof(line), &pos);
    q2q_append(image, len, line, sizeof(line), &pos);
    q2q_append(L"\r\n", 2, line, sizeof(line), &pos);

    q2q_write(q2q_umd_path, line, pos);
    q2q_write(q2q_umd_path2, line, pos);
}

BOOL __stdcall DllMain(HANDLE module, DWORD reason, LPVOID reserved)
{
    (void)module; (void)reserved;
    if (reason == DLL_PROCESS_ATTACH) q2q_marker();
    return 1;
}

/* dxgkrnl looks these up by name; returning E_FAIL keeps WDDM on the KMD CPU-copy path. */
long __stdcall OpenAdapter10_2(void *arg)
{
    (void)arg;
    q2q_marker();
    return (long)0x80004005; /* E_FAIL */
}

long __stdcall OpenAdapter10(void *arg)
{
    (void)arg;
    q2q_marker();
    return (long)0x80004005;
}

/* optional WDDM 2.x export, same shape as the Qualcomm UMD's */
long __stdcall PresentMetadata(void *arg)
{
    (void)arg;
    return (long)0x80004005;
}
