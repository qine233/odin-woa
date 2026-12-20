#include <windows.h>
#include <stdio.h>
#include <stdlib.h>

extern "C" __declspec(dllimport) LONG WINAPI CallNtPowerInformation(
    int InformationClass, PVOID InputBuffer, ULONG InputBufferLength,
    PVOID OutputBuffer, ULONG OutputBufferLength);

typedef struct {
    ULONG Number;
    ULONG MaxMhz;
    ULONG CurrentMhz;
    ULONG MhzLimit;
    ULONG MaxIdleState;
    ULONG CurrentIdleState;
} MY_PPI;

#define INFO_PROCESSOR 11
#define IOCTL_ODINPEP_EPSS 0x80002004u

typedef struct {
    ULONG Domain;
    ULONG Op;
    ULONG Off;
    ULONG Val;
} EPSS_REQ;

typedef struct {
    ULONG Status;
    ULONG Enable;
    ULONG Dcvs;
    ULONG Perf;
    ULONG Perf1;
    ULONG Perf2;
    ULONG Perf3;
    ULONG DomState;
    ULONG Target;
    ULONG FixCnt;
    ULONG WatchLogs;
    ULONG Valid;
} EPSS_RESP;

static volatile LONG g_stop = 0;
static DWORD WINAPI BurnThread(LPVOID p) {
    volatile unsigned long long x = (unsigned long long)(ULONG_PTR)p + 1;
    while (!g_stop) {
        for (int i = 0; i < 100000; i++) x = x * 6364136223846793005ULL + 1442695040888963407ULL;
    }
    return (DWORD)(x & 0xffffffff);
}

static void DumpPPI(const char *tag) {
    SYSTEM_INFO si; GetSystemInfo(&si);
    ULONG n = si.dwNumberOfProcessors;
    if (n > 64) n = 64;
    MY_PPI ppi[64];
    ZeroMemory(ppi, sizeof(ppi));
    LONG st = CallNtPowerInformation(INFO_PROCESSOR, NULL, 0, ppi, (ULONG)(sizeof(MY_PPI) * n));
    printf("[%s] CallNtPowerInformation st=0x%08lx ncpu=%lu\n", tag, (unsigned long)st, (unsigned long)n);
    for (ULONG i = 0; i < n; i++) {
        printf("  cpu%lu: MaxMhz=%lu CurrentMhz=%lu MhzLimit=%lu MaxIdle=%lu CurIdle=%lu\n",
               (unsigned long)ppi[i].Number, (unsigned long)ppi[i].MaxMhz,
               (unsigned long)ppi[i].CurrentMhz, (unsigned long)ppi[i].MhzLimit,
               (unsigned long)ppi[i].MaxIdleState, (unsigned long)ppi[i].CurrentIdleState);
    }
}

static void QueryReg(const char *sub, const char *name) {
    HKEY h; char buf[512]; DWORD sz = sizeof(buf), type = 0;
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, sub, 0, KEY_READ, &h) == ERROR_SUCCESS) {
        if (RegQueryValueExA(h, name, NULL, &type, (LPBYTE)buf, &sz) == ERROR_SUCCESS) {
            if (type == REG_SZ) printf("  %s = %s\n", name, buf);
            else if (type == REG_DWORD) printf("  %s = 0x%lx (%lu)\n", name, *(DWORD *)buf, *(DWORD *)buf);
        }
        RegCloseKey(h);
    }
}

static HANDLE g_ep = INVALID_HANDLE_VALUE;
static unsigned long long g_sink = 0;

static BOOL EpssIoctl(ULONG dom, ULONG op, ULONG val, EPSS_RESP *r) {
    if (g_ep == INVALID_HANDLE_VALUE || !r) return FALSE;
    EPSS_REQ req; req.Domain = dom; req.Op = op; req.Off = 0x320; req.Val = val;
    DWORD ret = 0;
    ZeroMemory(r, sizeof(*r));
    return DeviceIoControl(g_ep, IOCTL_ODINPEP_EPSS, &req, sizeof(req), r, sizeof(*r), &ret, NULL);
}

static void DumpEpss(const char *tag) {
    if (g_ep == INVALID_HANDLE_VALUE) { printf("[epss:%s] no device\n", tag); return; }
    printf("[epss:%s]\n", tag);
    for (ULONG d = 0; d < 3; d++) {
        EPSS_RESP r;
        if (!EpssIoctl(d, 0, 0, &r)) { printf("  dom%lu: ioctl fail err=%lu\n", (unsigned long)d, (unsigned long)GetLastError()); continue; }
        unsigned long lval = r.DomState & 0xff;
        printf("  dom%lu: st=%lu en=%lu dcvs=%lu perf=%lu target=%lu domstate=0x%08lx lval=%lu ~%luMHz fix=%lu wlog=%lu\n",
               (unsigned long)d, (unsigned long)r.Status, (unsigned long)(r.Enable & 1), (unsigned long)(r.Dcvs & 1),
               (unsigned long)r.Perf, (unsigned long)r.Target, (unsigned long)r.DomState,
               lval, lval * 192UL / 10UL, (unsigned long)r.FixCnt, (unsigned long)r.WatchLogs);
    }
}

static double BenchChain(unsigned int iters) {
    LARGE_INTEGER f, t0, t1;
    QueryPerformanceFrequency(&f);
    unsigned long long x = 0x9E3779B97F4A7C15ULL ^ (unsigned long long)GetTickCount64();
    QueryPerformanceCounter(&t0);
    for (unsigned int i = 0; i < iters; i++) x = x * 6364136223846793005ULL + 1442695040888963407ULL;
    QueryPerformanceCounter(&t1);
    g_sink ^= x;
    return (double)(t1.QuadPart - t0.QuadPart) * 1000.0 / (double)f.QuadPart;
}

static double BenchVol(unsigned int iters) {
    LARGE_INTEGER f, t0, t1;
    QueryPerformanceFrequency(&f);
    volatile unsigned long long s = 0;
    QueryPerformanceCounter(&t0);
    for (unsigned int i = 0; i < iters; i++) s += (unsigned long long)i * 3ULL;
    QueryPerformanceCounter(&t1);
    g_sink ^= (unsigned long long)(s & 0xffff);
    return (double)(t1.QuadPart - t0.QuadPart) * 1000.0 / (double)f.QuadPart;
}

static double PinnedBench(DWORD cpu, int kind, unsigned int iters, DWORD *outCpu) {
    DWORD_PTR prev = SetThreadAffinityMask(GetCurrentThread(), (DWORD_PTR)1 << cpu);
    if (!prev) {
        if (outCpu) *outCpu = 0xffffffff;
        return -1.0;
    }
    Sleep(15);
    if (outCpu) *outCpu = GetCurrentProcessorNumber();
    double ms = (kind == 0) ? BenchChain(iters) : BenchVol(iters);
    SetThreadAffinityMask(GetCurrentThread(), prev);
    return ms;
}

int main() {
    setvbuf(stdout, NULL, _IONBF, 0);
    SYSTEM_INFO si; GetSystemInfo(&si);
    printf("=== pwrdiag v4 start ncpu=%lu page=%lu\n", (unsigned long)si.dwNumberOfProcessors, (unsigned long)si.dwPageSize);
    printf("--- registry CentralProcessor\\0\n");
    QueryReg("HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", "Identifier");
    QueryReg("HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", "ProcessorNameString");
    QueryReg("HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", "~MHz");
    QueryReg("HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", "VendorIdentifier");
    QueryReg("HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\1", "~MHz");
    QueryReg("HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\7", "~MHz");

    DumpPPI("idle");

    g_ep = CreateFileA("\\\\.\\QCOM_PEPDriver", GENERIC_READ | GENERIC_WRITE,
                       FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    printf("epss handle=%s err=%lu\n", g_ep == INVALID_HANDLE_VALUE ? "INVALID" : "OK", (unsigned long)GetLastError());
    DumpEpss("start");

    /* exact original benchmark from PWR2 (unpinned) */
    {
        LARGE_INTEGER f, t0, t1;
        QueryPerformanceFrequency(&f);
        QueryPerformanceCounter(&t0);
        volatile unsigned long long s = 0;
        for (int i = 0; i < 30000000; i++) s += (unsigned long long)i * 3ULL;
        QueryPerformanceCounter(&t1);
        double ms = (double)(t1.QuadPart - t0.QuadPart) * 1000.0 / (double)f.QuadPart;
        printf("--- single-thread 30M mul-add (unpinned): %.2f ms (s=%llu)\n", ms, (unsigned long long)(s & 0xffff));
    }

    printf("--- pinned 20M chain (mul-add) per cpu BEFORE force:\n");
    for (DWORD c = 0; c < si.dwNumberOfProcessors && c < 8; c++) {
        DWORD ac = 0xffffffff;
        double ms = PinnedBench(c, 0, 20000000, &ac);
        printf("  cpu%lu (ran=%ld): %.2f ms\n", (unsigned long)c, (long)ac, ms);
    }
    printf("--- pinned 30M volatile mul-add BEFORE force:\n");
    for (int k = 0; k < 3; k++) {
        DWORD c = (k == 0) ? 0 : (k == 1 ? 4 : 7);
        DWORD ac = 0xffffffff;
        double ms = PinnedBench(c, 1, 30000000, &ac);
        printf("  cpu%lu (ran=%ld): %.2f ms\n", (unsigned long)c, (long)ac, ms);
    }
    DumpEpss("before-force");
    Sleep(1200);
    DumpEpss("after-1.2s");

    printf("--- force-write EPSS target via IOCTL:\n");
    for (ULONG d = 0; d < 3; d++) {
        EPSS_RESP r;
        if (!EpssIoctl(d, 0, 0, &r) || !r.Valid) { printf("  dom%lu: query invalid\n", (unsigned long)d); continue; }
        ULONG want = r.Target;
        if (!want) { printf("  dom%lu: no target\n", (unsigned long)d); continue; }
        BOOL ok = EpssIoctl(d, 1, want, &r);
        printf("  dom%lu: write idx=%lu ok=%d -> perf=%lu domstate=0x%08lx lval=%lu fix=%lu\n",
               (unsigned long)d, (unsigned long)want, ok ? 1 : 0,
               (unsigned long)r.Perf, (unsigned long)r.DomState,
               (unsigned long)(r.DomState & 0xff), (unsigned long)r.FixCnt);
    }
    printf("--- pinned 20M chain per cpu AFTER force:\n");
    for (DWORD c = 0; c < si.dwNumberOfProcessors && c < 8; c++) {
        DWORD ac = 0xffffffff;
        double ms = PinnedBench(c, 0, 20000000, &ac);
        printf("  cpu%lu (ran=%ld): %.2f ms\n", (unsigned long)c, (long)ac, ms);
    }
    printf("--- pinned 30M volatile mul-add AFTER force:\n");
    for (int k = 0; k < 3; k++) {
        DWORD c = (k == 0) ? 0 : (k == 1 ? 4 : 7);
        DWORD ac = 0xffffffff;
        double ms = PinnedBench(c, 1, 30000000, &ac);
        printf("  cpu%lu (ran=%ld): %.2f ms\n", (unsigned long)c, (long)ac, ms);
    }

    int nt = (int)si.dwNumberOfProcessors; if (nt > 8) nt = 8;
    HANDLE th[8];
    g_stop = 0;
    for (int i = 0; i < nt; i++) th[i] = CreateThread(NULL, 0, BurnThread, (LPVOID)(ULONG_PTR)i, 0, NULL);
    Sleep(1500);
    DumpPPI("load-1.5s");
    Sleep(2500);
    DumpPPI("load-4s");
    g_stop = 1;
    WaitForMultipleObjects(nt, th, TRUE, 2000);
    Sleep(500);
    DumpPPI("after-idle");
    DumpEpss("end");
    if (g_ep != INVALID_HANDLE_VALUE) CloseHandle(g_ep);
    printf("=== pwrdiag v4 done sink=%llx\n", g_sink & 0xffff);
    return 0;
}
