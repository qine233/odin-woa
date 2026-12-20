// pwrdiag5.cpp - CPU frequency verification v5 (fresh boot, no force-write until end)
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>

extern "C" __declspec(dllimport) LONG WINAPI CallNtPowerInformation(
    int InformationClass, PVOID InputBuffer, ULONG InputBufferLength,
    PVOID OutputBuffer, ULONG OutputBufferLength);

typedef struct {
    ULONG Number, MaxMhz, CurrentMhz, MhzLimit, MaxIdleState, CurrentIdleState;
} MY_PPI;

#define INFO_PROCESSOR 11
#define IOCTL_ODINPEP_EPSS 0x80002004u

typedef struct { ULONG Domain, Op, Off, Val; } EPSS_REQ;
typedef struct {
    ULONG Status, Enable, Dcvs, Perf, Perf1, Perf2, Perf3;
    ULONG DomState, Target, FixCnt, WatchLogs, Valid;
} EPSS_RESP;

static HANDLE g_ep = INVALID_HANDLE_VALUE;
static unsigned long long g_sink = 0;

static void DumpPPI(const char *tag) {
    SYSTEM_INFO si; GetSystemInfo(&si);
    ULONG n = si.dwNumberOfProcessors; if (n > 48) n = 48;
    MY_PPI ppi[48]; ZeroMemory(ppi, sizeof(ppi));
    LONG st = CallNtPowerInformation(INFO_PROCESSOR, NULL, 0, ppi, (ULONG)(sizeof(MY_PPI) * n));
    printf("[ppi:%s] st=0x%08lx\n", tag, (unsigned long)st);
    for (ULONG i = 0; i < n; i++)
        printf("  cpu%lu: Max=%lu Cur=%lu Lim=%lu\n", (unsigned long)i,
               (unsigned long)ppi[i].MaxMhz, (unsigned long)ppi[i].CurrentMhz, (unsigned long)ppi[i].MhzLimit);
}

static BOOL EpssIoctl(ULONG dom, ULONG op, ULONG val, EPSS_RESP *r) {
    if (g_ep == INVALID_HANDLE_VALUE || !r) return FALSE;
    EPSS_REQ req; req.Domain = dom; req.Op = op; req.Off = 0x320; req.Val = val;
    DWORD ret = 0; ZeroMemory(r, sizeof(*r));
    return DeviceIoControl(g_ep, IOCTL_ODINPEP_EPSS, &req, sizeof(req), r, sizeof(*r), &ret, NULL);
}

static void DumpEpss(const char *tag) {
    if (g_ep == INVALID_HANDLE_VALUE) { printf("[epss:%s] no device\n", tag); return; }
    printf("[epss:%s]\n", tag);
    for (ULONG d = 0; d < 3; d++) {
        EPSS_RESP r;
        if (!EpssIoctl(d, 0, 0, &r)) { printf("  dom%lu: ioctl fail err=%lu\n", (unsigned long)d, (unsigned long)GetLastError()); continue; }
        unsigned long lval = r.DomState & 0xff;
        printf("  dom%lu: en=%lu dcvs=%lu perf=%lu target=%lu domstate=0x%08lx lval=%lu ~%luMHz\n",
               (unsigned long)d, (unsigned long)(r.Enable & 1), (unsigned long)(r.Dcvs & 1),
               (unsigned long)r.Perf, (unsigned long)r.Target, (unsigned long)r.DomState,
               lval, lval * 192UL / 10UL);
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

#define NI 30000000u

static double BestPinned(DWORD cpu, DWORD *outCpu) {
    DWORD_PTR prev = SetThreadAffinityMask(GetCurrentThread(), (DWORD_PTR)1 << cpu);
    if (!prev) { if (outCpu) *outCpu = 0xffffffff; return -1.0; }
    Sleep(100);
    if (outCpu) *outCpu = GetCurrentProcessorNumber();
    double best = 1e9;
    for (int k = 0; k < 3; k++) { double ms = BenchChain(NI); if (ms < best) best = ms; }
    SetThreadAffinityMask(GetCurrentThread(), prev);
    return best;
}

static double BestUnpinned(void) {
    double best = 1e9;
    for (int k = 0; k < 3; k++) { double ms = BenchChain(NI); if (ms < best) best = ms; }
    return best;
}

static void RunSet(const char *tag) {
    static const DWORD cpus[] = {0, 2, 4, 6, 7};
    printf("--- bench %s: unpinned best of 3: %.2f ms\n", tag, BestUnpinned());
    for (int i = 0; i < 5; i++) {
        DWORD ac = 0xffffffff;
        double ms = BestPinned(cpus[i], &ac);
        printf("  cpu%lu (ran=%ld) best of 3: %.2f ms\n", (unsigned long)cpus[i], (long)ac, ms);
    }
}

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    printf("=== pwrdiag v5 start (fresh boot, force-write only at end)\n");
    DumpPPI("start");
    g_ep = CreateFileA("\\\\.\\QCOM_PEPDriver", GENERIC_READ | GENERIC_WRITE,
                       FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    printf("epss handle=%s err=%lu\n", g_ep == INVALID_HANDLE_VALUE ? "INVALID" : "OK", (unsigned long)GetLastError());
    DumpEpss("start");
    RunSet("t0");
    DumpEpss("after-t0");

    Sleep(6000);
    DumpEpss("t+6s");
    RunSet("t6");
    DumpEpss("after-t6");

    printf("--- force-write targets:\n");
    for (ULONG d = 0; d < 3; d++) {
        EPSS_RESP r;
        if (!EpssIoctl(d, 0, 0, &r) || !r.Valid || !r.Target) { printf("  dom%lu: skip\n", (unsigned long)d); continue; }
        BOOL ok = EpssIoctl(d, 1, r.Target, &r);
        printf("  dom%lu: write idx=%lu ok=%d -> perf=%lu domstate=0x%08lx lval=%lu\n",
               (unsigned long)d, (unsigned long)r.Target, ok ? 1 : 0,
               (unsigned long)r.Perf, (unsigned long)r.DomState, (unsigned long)(r.DomState & 0xff));
    }
    Sleep(1000);
    DumpEpss("after-force");
    RunSet("forced");
    DumpEpss("end");
    DumpPPI("end");
    if (g_ep != INVALID_HANDLE_VALUE) CloseHandle(g_ep);
    printf("=== pwrdiag v5 done sink=%llx\n", g_sink & 0xffff);
    return 0;
}
