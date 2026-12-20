/* SPDX-License-Identifier: GPL-2.0-only
 * wddm79: READ-ONLY monitor of the three EPSS CPU frequency domains (no register is written).
 *
 * Why: wddm77 and wddm78 (q2q_wddm_cpuperf.inc / cpuperf2.inc) ended in 0x133 (LMH interrupt storm on GSIV 51 in
 * qcpep) when the prime domain was raised. wddm78's first read at the display start showed that the boot-time MHz
 * Windows reports (CallNtPowerInformation 1498/710/845) is not the live state: PERF_STATE silver 15 (1804.8 MHz), gold
 * 14 (2342.4) with DOMAIN_STATE 2112.0, prime 0 (844.8) with DOMAIN_STATE 2496.0; INTR_EN 0x4 in all three, and a write
 * of INTR_EN read back unchanged. Before any further write: who moves PERF_STATE and when, what DOMAIN_STATE is, whether
 * the GT status rises, and what the cores really run at (q2q_fluid_test v7 measures it from user mode).
 *
 * Reads: FREQ_LUT rows (checked against the table Linux read), ENABLE 0x0, DOMAIN_STATE 0x20, INTR_EN 0x304,
 * INTR_STATUS 0x30C, PERF_STATE 0x320 and the eight dwords from CYCLE_CNTR 0x3c4 (Samsung q2q kernel
 * qcom-cpufreq-hw.c, accumulative counter at 0x3c4 + 4 * (core + 1)) sampled twice 1 ms apart: an estimate of the
 * cycles each counter advanced per microsecond, per domain, at the display start and in each 10 s journal row.
 */
#define Q2Q_EPSS_BASE 0x18591000ULL
#define Q2Q_EPSS_DOMAINS 3
#define Q2Q_EPSS_MAXROWS 19
#define Q2Q_EPSS_GT 0x4U
static const ULONG Q2qEpssRows[Q2Q_EPSS_DOMAINS] = { 16, 16, 19 };
static const ULONG Q2qEpssKhz[Q2Q_EPSS_DOMAINS][Q2Q_EPSS_MAXROWS] = {
    { 300000, 403200, 499200, 595200, 691200, 806400, 902400, 998400, 1094400, 1209600, 1305600, 1401600, 1497600,
      1612800, 1708800, 1804800 },
    { 710400, 844800, 960000, 1075200, 1209600, 1324800, 1440000, 1555200, 1670400, 1766400, 1881600, 1996800,
      2112000, 2227200, 2342400, 2419200 },
    { 844800, 960000, 1075200, 1190400, 1305600, 1420800, 1555200, 1670400, 1785600, 1900800, 2035200, 2150400,
      2265600, 2380800, 2496000, 2592000, 2688000, 2764800, 2841600 } };
static volatile ULONG *Q2qEpss[Q2Q_EPSS_DOMAINS];
static volatile LONG Q2qEpssRowsLogged;

static ULONG q2q_epss_khz(ULONG row)
{
    return (row >> 30) ? 19200U * (row & 0xffU) : 300000U;
}

static ULONGLONG q2q_epss_regs(ULONG d)
{
    return ((ULONGLONG)d << 56) | ((ULONGLONG)(READ_REGISTER_ULONG(Q2qEpss[d] + 0x000 / 4) & 0xff) << 48) |
           ((ULONGLONG)(READ_REGISTER_ULONG(Q2qEpss[d] + 0x320 / 4) & 0xff) << 40) |
           ((ULONGLONG)(READ_REGISTER_ULONG(Q2qEpss[d] + 0x020 / 4) & 0xff) << 32) |
           ((ULONGLONG)(READ_REGISTER_ULONG(Q2qEpss[d] + 0x304 / 4) & 0xffff) << 16) |
           (READ_REGISTER_ULONG(Q2qEpss[d] + 0x30C / 4) & 0xffff);
}

/* Any IRQL (stalls 1 ms). Two events per domain: counters 0-3 and 4-7, each the cycles per microsecond (= MHz if the
 * counter counts core clocks while the core runs) in 16 bits. */
static VOID q2q_epss_cycles(const char *stage0, const char *stage1)
{
    ULONG a[Q2Q_EPSS_DOMAINS][8], b[Q2Q_EPSS_DOMAINS][8], d, k;
    LARGE_INTEGER f, t0, t1;
    ULONGLONG us, v0, v1;
    t0 = KeQueryPerformanceCounter(&f);
    for (d = 0; d < Q2Q_EPSS_DOMAINS; ++d)
        for (k = 0; k < 8; ++k) a[d][k] = Q2qEpss[d] ? READ_REGISTER_ULONG(Q2qEpss[d] + (0x3c4 + 4 * k) / 4) : 0;
    KeStallExecutionProcessor(1000);
    t1 = KeQueryPerformanceCounter(NULL);
    for (d = 0; d < Q2Q_EPSS_DOMAINS; ++d)
        for (k = 0; k < 8; ++k) b[d][k] = Q2qEpss[d] ? READ_REGISTER_ULONG(Q2qEpss[d] + (0x3c4 + 4 * k) / 4) : 0;
    us = f.QuadPart ? (ULONGLONG)(t1.QuadPart - t0.QuadPart) * 1000000ULL / (ULONGLONG)f.QuadPart : 0;
    if (!us) return;
    for (d = 0; d < Q2Q_EPSS_DOMAINS; ++d) {
        if (!Q2qEpss[d]) continue;
        v0 = (ULONGLONG)d << 56;
        v1 = (ULONGLONG)d << 56;
        for (k = 0; k < 4; ++k) {
            ULONGLONG m0 = ((ULONGLONG)(ULONG)(b[d][k] - a[d][k]) / us) & 0x3fff;
            ULONGLONG m1 = ((ULONGLONG)(ULONG)(b[d][k + 4] - a[d][k + 4]) / us) & 0x3fff;
            v0 |= m0 << (14 * k);
            v1 |= m1 << (14 * k);
        }
        q2q_wddm_event(stage0, STATUS_SUCCESS, v0);
        q2q_wddm_event(stage1, STATUS_SUCCESS, v1);
    }
}

/* PASSIVE_LEVEL, display start. */
static VOID q2q_cpuperf_start(VOID)
{
    ULONG d, i, row, prev, rows, bad;
    PHYSICAL_ADDRESS pa;
    for (d = 0; d < Q2Q_EPSS_DOMAINS; ++d) {
        if (!Q2qEpss[d]) {
            pa.QuadPart = (LONGLONG)(Q2Q_EPSS_BASE + 0x1000ULL * d);
            Q2qEpss[d] = MmMapIoSpaceEx(pa, 0x1000, PAGE_READWRITE | PAGE_NOCACHE);
            if (!Q2qEpss[d]) {
                q2q_wddm_event("wddm77_epss_map_failed_domain", STATUS_INSUFFICIENT_RESOURCES, d);
                continue;
            }
            bad = 0;
            rows = 0;
            prev = 0;
            for (i = 0; i < 40; ++i) {
                row = READ_REGISTER_ULONG(Q2qEpss[d] + (0x100 + 4 * i) / 4);
                if (i > 0 && row == prev) break;
                prev = row;
                if (i >= Q2qEpssRows[d] || q2q_epss_khz(row) != Q2qEpssKhz[d][i]) bad |= 1;
                ++rows;
            }
            if (rows != Q2qEpssRows[d]) bad |= 2;
            q2q_wddm_event("wddm78_epss_domain_rows_bad", bad ? STATUS_UNSUCCESSFUL : STATUS_SUCCESS,
                ((ULONGLONG)d << 56) | ((ULONGLONG)(rows & 0xff) << 8) | (bad & 0xff));
        }
        if (Q2qEpss[d])
            q2q_wddm_event("wddm78_epss_d_enable_perf_state_intren_intrstatus", STATUS_SUCCESS, q2q_epss_regs(d));
    }
    q2q_epss_cycles("wddm79_epss_start_cycles_per_us_c0_c3", "wddm79_epss_start_cycles_per_us_c4_c7");
}

/* Any IRQL, 10 s journal rows: the same packing as cpuperf2 (per domain 16 bits: DOMAIN_STATE L value, PERF_STATE
 * row at bit 8, INTR_STATUS GT at bit 15), plus the cycle samples of the first 12 rows. */
static ULONGLONG q2q_cpuperf_row(VOID)
{
    ULONGLONG value = 0;
    ULONG d;
    for (d = 0; d < Q2Q_EPSS_DOMAINS; ++d) {
        if (!Q2qEpss[d]) continue;
        value |= ((ULONGLONG)(READ_REGISTER_ULONG(Q2qEpss[d] + 0x320 / 4) & 0x1f) << (d * 16 + 8)) |
                 ((ULONGLONG)(READ_REGISTER_ULONG(Q2qEpss[d] + 0x020 / 4) & 0xff) << (d * 16)) |
                 ((ULONGLONG)((READ_REGISTER_ULONG(Q2qEpss[d] + 0x30C / 4) & Q2Q_EPSS_GT) ? 1 : 0) << (d * 16 + 15));
    }
    if (InterlockedIncrement(&Q2qEpssRowsLogged) <= 12)
        q2q_epss_cycles("wddm79_epss_row_cycles_per_us_c0_c3", "wddm79_epss_row_cycles_per_us_c4_c7");
    return value;
}

/* Display stop: nothing was changed; the maps are kept for a restart. */
static VOID q2q_cpuperf_stop(VOID)
{
}
