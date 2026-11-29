#include <stdint.h>
typedef struct { uint16_t Length, MaximumLength; uint16_t *Buffer; } UNICODE_STRING;
__declspec(dllimport) void RtlInitUnicodeString(UNICODE_STRING *, const uint16_t *);
__declspec(dllimport) uint32_t RtlAdjustPrivilege(uint32_t, uint8_t, uint8_t, uint8_t *);
__declspec(dllimport) uint32_t NtLoadDriver(UNICODE_STRING *);
__declspec(dllimport) void *GetStdHandle(uint32_t);
__declspec(dllimport) int WriteFile(void *, const void *, uint32_t, uint32_t *, void *);
__declspec(dllimport) void ExitProcess(uint32_t);

static void put_str(const char *s) {
    uint32_t n = 0, w = 0;
    while (s[n]) n++;
    WriteFile(GetStdHandle((uint32_t)-11), s, n, &w, 0);
}
static void put_hex(uint32_t v) {
    char buf[11]; buf[0]='0'; buf[1]='x';
    for (int i = 0; i < 8; i++) {
        uint32_t nib = (v >> (28 - i*4)) & 0xF;
        buf[2+i] = (char)(nib < 10 ? '0'+nib : 'A'+nib-10);
    }
    buf[10] = 0;
    put_str(buf);
}
static void try_load(const char *label, const uint16_t *path) {
    UNICODE_STRING u;
    RtlInitUnicodeString(&u, path);
    uint32_t st = NtLoadDriver(&u);
    put_str(label); put_str(": "); put_hex(st); put_str("\r\n");
}
void mainCRTStartup(void) {
    uint8_t prev = 0;
    uint32_t pst = RtlAdjustPrivilege(10 /* SE_LOAD_DRIVER_PRIVILEGE */, 1, 0, &prev);
    put_str("Priv: "); put_hex(pst); put_str("\r\n");
    try_load("odintouch1", u"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\odintouch1");
    try_load("odintouch2", u"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\odintouch2");
    ExitProcess(0);
}
