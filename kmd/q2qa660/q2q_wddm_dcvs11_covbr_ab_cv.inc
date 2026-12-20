/* SPDX-License-Identifier: GPL-2.0-only
 * wddm136port_h4r6ab (2026-12-03 night): h4r6pf + an ANIMATION BOOST. The governor counts the flips of both panels
 *   (Q2qDispFlips + Q2qCovFlips) per ~32 ms window; >= 8 flips in the last 4 windows (~62 flips/s or more: a scroll, a drag,
 *   an animation) holds a minimum level for ~6 windows. Level = Parameters\Q2qDcvsAnim (1..4; 0 = off; absent = 4).
 *   Why (pf1 2026-12-03): folded, the cover's composition keeps the GPU at level 0 (315 MHz, busy 13-23 %, below the 45 % step)
 *   and the scroll misses one vsync in three; with a fixed floor the misses halve. Inner already reaches level 4 by itself.
 *   The thermal cap still wins. Display timer idle (ticks < 8): nothing changes.
 * wddm136port_h4r6pf (2026-12-03 night, performance trial): q2q_wddm_dcvs11_covbr.inc + a runtime GPU level floor. DWORD
 *   Q2qDcvsFloor in the miniport's Parameters key, read every ~512 ms by the governor thread (0..4, larger = 4; absent or 0 =
 *   the covbr governor unchanged). While the display timer runs, the governor target is never below the floor; the thermal
 *   cap still wins (target > cap -> cap). With the display timer idle (ticks < 8) nothing changes. Lines added only.
 * wddm136port_covbr: q2q_wddm_dcvs11_gate2.inc + the cover brightness request poll (q2q_covbr_poll, q2q_wddm_brightness3_covbr.inc),
 *   ~512 ms, from the same DCVS-thread tick counter as the touch gate.
 * wddm136port_gate2: q2q_wddm_dcvs11.inc with the touch gate also closed for a panel whose VidPN source has no path (panel
 *   reason 2 of q2q_wddm_disp_w34.inc, set by CommitVidPn): phone open with "inner only" leaves the cover connected but without a
 *   path, and its touch then reached the inner panel (user test 2026-11-29). Reasons 1 (monitor D-state) and 16 (path power) are
 *   not used, so a touch can still wake a dimmed screen. Nothing else differs from dcvs11.
 * wddm134: q2q_wddm_dcvs10.inc + fold / case state published to the touch drivers (scripts/derive/touch_gate_134.py).
 * wddm133: q2q_wddm_dcvs9.inc + simulated hall and q2q_hpd_poll (scripts/derive/lid_swap_133.py).
 * wddm129: q2q_wddm_dcvs8.inc with a step-wise GPU thermal governor (one level down per ~128 ms at 90 C or more, lowest at 100 C, one up after ~1 s below 84 C) and a DCVS summary every ~4 s (scripts/derive/thermal_step_129.py).
 * wddm128: q2q_wddm_dcvs7.inc with the cap on a decaying peak of the hottest GPU sensor (-0.5 C per evaluation; scripts/derive/thermal_peak_128.py).
 * wddm127: q2q_wddm_dcvs6.inc with the GPU thermal cap earlier: level 0 from 90.0 C, level 1 from 85.0 C, released below 80.0 C (scripts/derive/thermal_127.py).
 * wddm126: q2q_wddm_dcvs5.inc including q2q_wddm_fold2.inc (fold -> inner panel off).
 * wddm125: q2q_wddm_dcvs4.inc + the fold sensor read (q2q_wddm_fold.inc; scripts/derive/fold_akm_125.py).
 * wddm120: q2q_wddm_dcvs3.inc + the cover-case hall poll (TLMM gpio26, read only): closed -> cover panel off (panel reason 4; scripts/derive/cover_hall_119.py).
 * wddm116: q2q_wddm_dcvs.inc with a GPU thermal cap from tsens1 sensors 1/2/7 (88 C -> 540 MHz, 95 C -> 315 MHz, release below 83 C; scripts/derive/thermal_116.py).
 * wddm75: GPU frequency and DDR bandwidth follow the load (a small DCVS governor), instead of the fixed minimum vote
 * of the bring-up (hfi_lowgx_exchange: GX_BW_PERF_VOTE freq index 1 = 315 MHz, hfi_lowbw_exchange: bw index 2).
 *
 * Evidence: the perf table registered with the GMU is the one captured from the phone's own KGSL
 * (q2q_captured_hfi_tables.inc, CapturedTable4: 11 GX levels, index 1..10 = 315, 379, 443, 490, 540, 608, 676, 738,
 * 778, 840 MHz); firmware/dt/live-twrp-bitj.dts qcom,gpu-pwrlevels-0 gives the same frequencies (pwrlevel 9..0) and,
 * for LPDDR5 (ddr8), the bus level of each: 315 -> 2, 379 -> 6, 443..608 -> 7, 676 -> 10, 738..840 -> 11 (indices
 * into the 12-level bus table registered by hfi_bw_exchange, CapturedTable3). KGSL votes these pairs with the same
 * HFI message (H2F id 30, 4 dwords: header, ack type 1, freq index, bw index) the bring-up already sent twice with
 * an acknowledged response (sequences 6 and 7). Five governor levels are pairs taken from that table:
 * 315/2, 443/7, 540/7, 676/10, 840/11.
 *
 * Load: the display timer (1 ms) samples whether msm submissions are in flight (Q2qMsmFence != Q2qMsmCompleted).
 * A system thread looks at the samples every ~32 ms: >= 70 % busy -> two levels up, >= 45 % -> one up, < 15 % for
 * six windows (~0.2 s) -> one down. A vote that is not acknowledged (100 ms), a GMU fault bit or a queue that is not
 * idle stops the governor for good (the GPU keeps the last acknowledged vote); nothing is retried.
 *
 * HFI access: only the command queue (GMU memory view 6, the queue table the bring-up validated), its write index,
 * the message queue read index and the host-to-GMU doorbell (RunCont + 0x1e650); reads of the firmware status
 * (0x1e600), AO status (0x2ec14) and GMU interrupt status (0x1e648) as hfi_lowgx_exchange reads them.
 */
#define Q2Q_DCVS_LEVELS 5
static const ULONG Q2qDcvsFreq[Q2Q_DCVS_LEVELS] = { 1, 3, 5, 7, 10 };
static const ULONG Q2qDcvsBw[Q2Q_DCVS_LEVELS] = { 2, 7, 7, 10, 11 };
static volatile LONG Q2qDcvsBusyTicks, Q2qDcvsTicks, Q2qDcvsLevel, Q2qDcvsVotes, Q2qDcvsFails, Q2qDcvsEvents;
static volatile LONG Q2qDcvsOn, Q2qDcvsWindows[Q2Q_DCVS_LEVELS];
static ULONG Q2qDcvsSeq = 9; /* hfi_postzap_exchange used sequence 9 */
static volatile LONG Q2qDcvsFloor, Q2qDcvsFloorEvents; /* h4r6pf: Parameters Q2qDcvsFloor (0..4) */
static volatile LONG Q2qDispFlips, Q2qCovFlips; /* h4r6ab: tentative definitions, the same objects as in the display include */
static volatile LONG Q2qDcvsAnim = 4, Q2qDcvsAnimEvents; /* h4r6ab: Parameters Q2qDcvsAnim (0 off, 1..4), default 4 */
static volatile LONG Q2qItOff, Q2qItOffEvents; /* h4r6it2: Parameters Q2qItOff (1 = no idle tick), absent = 0 */
static volatile LONG Q2qFoldKeep, Q2qFoldKeepEvents; /* h4r6cv: Parameters Q2qFoldKeep (1 = inner child connected while folded) */
static volatile LONG Q2qHpdPending; /* h4r6cv: tentative definition, the same object as in the display include */
static VOID q2q_dcvs_floor_read(VOID) /* h4r6pf: governor thread, PASSIVE_LEVEL */
{
    UNICODE_STRING path = RTL_CONSTANT_STRING(L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Services\\Q2qA660Pnp\\Parameters");
    UNICODE_STRING name = RTL_CONSTANT_STRING(L"Q2qDcvsFloor");
    OBJECT_ATTRIBUTES oa;
    HANDLE key;
    ULONG raw[(sizeof(KEY_VALUE_PARTIAL_INFORMATION) + 16) / sizeof(ULONG)];
    PKEY_VALUE_PARTIAL_INFORMATION info = (PKEY_VALUE_PARTIAL_INFORMATION)raw;
    ULONG len = 0, v = 0;
    InitializeObjectAttributes(&oa, &path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (NT_SUCCESS(ZwOpenKey(&key, KEY_QUERY_VALUE, &oa))) {
        if (NT_SUCCESS(ZwQueryValueKey(key, &name, KeyValuePartialInformation, info, sizeof(raw), &len)) &&
                info->Type == REG_DWORD && info->DataLength == sizeof(ULONG))
            v = *(ULONG UNALIGNED *)info->Data;
        ZwClose(key);
    }
    {   /* h4r6ab: Q2qDcvsAnim, absent = the default */
        UNICODE_STRING an = RTL_CONSTANT_STRING(L"Q2qDcvsAnim");
        ULONG av = 4;
        if (NT_SUCCESS(ZwOpenKey(&key, KEY_QUERY_VALUE, &oa))) {
            if (NT_SUCCESS(ZwQueryValueKey(key, &an, KeyValuePartialInformation, info, sizeof(raw), &len)) &&
                    info->Type == REG_DWORD && info->DataLength == sizeof(ULONG))
                av = *(ULONG UNALIGNED *)info->Data;
            ZwClose(key);
        }
        if (av > Q2Q_DCVS_LEVELS - 1) av = Q2Q_DCVS_LEVELS - 1;
        if ((LONG)av != Q2qDcvsAnim) {
            InterlockedExchange(&Q2qDcvsAnim, (LONG)av);
            if (InterlockedIncrement(&Q2qDcvsAnimEvents) <= 32)
                q2q_wddm_event("h4r6ab_dcvs_anim_up_level", STATUS_SUCCESS, ((KeQueryInterruptTime() / 10000ULL) << 8) | av);
        }
    }
    {   /* h4r6it2: Q2qItOff, absent = 0 (the h4r6it idle tick) */
        UNICODE_STRING on = RTL_CONSTANT_STRING(L"Q2qItOff");
        ULONG ov = 0;
        if (NT_SUCCESS(ZwOpenKey(&key, KEY_QUERY_VALUE, &oa))) {
            if (NT_SUCCESS(ZwQueryValueKey(key, &on, KeyValuePartialInformation, info, sizeof(raw), &len)) &&
                    info->Type == REG_DWORD && info->DataLength == sizeof(ULONG))
                ov = *(ULONG UNALIGNED *)info->Data;
            ZwClose(key);
        }
        ov = ov ? 1 : 0;
        if ((LONG)ov != Q2qItOff) {
            InterlockedExchange(&Q2qItOff, (LONG)ov);
            if (InterlockedIncrement(&Q2qItOffEvents) <= 32)
                q2q_wddm_event("it2_off_up_value", STATUS_SUCCESS, ((KeQueryInterruptTime() / 10000ULL) << 8) | ov);
        }
    }
    {   /* h4r6cv: Q2qFoldKeep, absent = 0 (h4r6it2: the inner child is disconnected while folded) */
        UNICODE_STRING kn = RTL_CONSTANT_STRING(L"Q2qFoldKeep");
        ULONG kv = 0;
        if (NT_SUCCESS(ZwOpenKey(&key, KEY_QUERY_VALUE, &oa))) {
            if (NT_SUCCESS(ZwQueryValueKey(key, &kn, KeyValuePartialInformation, info, sizeof(raw), &len)) &&
                    info->Type == REG_DWORD && info->DataLength == sizeof(ULONG))
                kv = *(ULONG UNALIGNED *)info->Data;
            ZwClose(key);
        }
        kv = kv ? 1 : 0;
        if ((LONG)kv != Q2qFoldKeep) {
            InterlockedExchange(&Q2qFoldKeep, (LONG)kv);
            InterlockedExchange(&Q2qHpdPending, 1); /* the next q2q_hpd_poll (~128 ms) re-evaluates the children */
            if (InterlockedIncrement(&Q2qFoldKeepEvents) <= 32)
                q2q_wddm_event("cv_fold_keep_up_value", STATUS_SUCCESS, ((KeQueryInterruptTime() / 10000ULL) << 8) | kv);
        }
    }
    if (v > Q2Q_DCVS_LEVELS - 1) v = Q2Q_DCVS_LEVELS - 1;
    if ((LONG)v != Q2qDcvsFloor) {
        InterlockedExchange(&Q2qDcvsFloor, (LONG)v);
        if (InterlockedIncrement(&Q2qDcvsFloorEvents) <= 64)
            q2q_wddm_event("h4r6pf_dcvs_floor_up_level", STATUS_SUCCESS, ((KeQueryInterruptTime() / 10000ULL) << 8) | v);
    }
}
static PETHREAD Q2qDcvsThread;
static KEVENT Q2qDcvsStop;

static VOID q2q_dcvs_event(const char *stage, NTSTATUS status, ULONGLONG value)
{
    if (InterlockedIncrement(&Q2qDcvsEvents) <= 48) q2q_wddm_event(stage, status, value);
}

/* DISPATCH_LEVEL, the display timer: one load sample (busy: msm submissions in flight). */
static VOID q2q_dcvs_sample(BOOLEAN busy)
{
    if (!Q2qDcvsOn) return;
    InterlockedIncrement(&Q2qDcvsTicks);
    if (busy) InterlockedIncrement(&Q2qDcvsBusyTicks);
}

/* PASSIVE_LEVEL, governor thread only. One GX_BW_PERF_VOTE with its acknowledgement. */
static NTSTATUS q2q_dcvs_vote(ULONG freq, ULONG bw)
{
    PVOID cpu = NULL;
    ULONGLONG iova = 0;
    SIZE_T bytes = 0;
    volatile ULONG *table, *command, *message, *cmd_header, *msg_header;
    ULONG q, w, read, write, words, consumed, ao, irq, i;
    uint32_t header = 0, packet[19] = {0}, error = 0;
    static const ULONG types[3] = {0xa00, 0xa01, 0x2802};
    NTSTATUS status;
    if (!live_power() || !RunCont || !MemoryOwner) return STATUS_DEVICE_NOT_READY;
    if (!(READ_REGISTER_ULONG((volatile ULONG *)(RunCont + 0x1e600)) & 1U)) return STATUS_DEVICE_NOT_READY;
    status = Q2qGmuMemoryView(MemoryOwner, 6, &cpu, &iova, &bytes);
    if (!NT_SUCCESS(status)) return status;
    if (!cpu || ((ULONG_PTR)cpu & 3U) || bytes != 16384 || iova != HfiPlan.hfi_address ||
        HfiPlan.profile != Q2Q_HFI_MEMORY_SAMSUNG_V2 || HfiPlan.table_bytes != 840 || HfiPlan.queues_offset != 848)
        return STATUS_DEVICE_PROTOCOL_ERROR;
    table = cpu;
    if (table[0] != 0 || table[1] != 210 || table[2] != 6 || table[3] != 12 || table[4] != 3 || table[5] != 3)
        return STATUS_DEVICE_PROTOCOL_ERROR;
    for (q = 0; q < 3; ++q) {
        volatile ULONG *qh = table + 6 + 12 * q;
        if (qh[0] != 1 || qh[1] != (ULONG)iova + 848 + q * 4096 || qh[2] != types[q] || qh[3] != 1024 || qh[4] != 0 ||
            qh[10] >= 1024 || qh[11] >= 1024 || ((qh[10] | qh[11]) & 3U))
            return STATUS_DEVICE_PROTOCOL_ERROR;
    }
    cmd_header = table + 6;
    msg_header = table + 18;
    command = table + 848 / 4;
    message = command + 1024;
    /* the command queue must be fully consumed and every message read: nothing of anyone else is pending */
    if (cmd_header[10] != cmd_header[11] || msg_header[10] != msg_header[11]) return STATUS_DEVICE_BUSY;
    if (q2q_hfi_header(30, 4, 0, Q2qDcvsSeq + 1, &header) != Q2Q_HFI_OK) return STATUS_DEVICE_PROTOCOL_ERROR;
    ++Q2qDcvsSeq;
    w = cmd_header[11];
    command[w] = header;
    command[(w + 1) & 1023U] = 1U;
    command[(w + 2) & 1023U] = freq;
    command[(w + 3) & 1023U] = bw;
    _DataSynchronizationBarrier();
    cmd_header[11] = (w + 4) & 1023U;
    _DataSynchronizationBarrier();
    WRITE_REGISTER_ULONG((volatile ULONG *)(RunCont + 0x1e650), 1);
    _DataSynchronizationBarrier();
    for (i = 0; i < 2000; ++i) {   /* 2000 x 50 us = 100 ms */
        ao = READ_REGISTER_ULONG((volatile ULONG *)(RunCont + 0x2ec14));
        irq = READ_REGISTER_ULONG((volatile ULONG *)(RunCont + 0x1e648));
        if ((ao & 0x29U) || (irq & 0x8000U)) {
            q2q_dcvs_event("wddm75_dcvs_gmu_fault_ao_irq", STATUS_DEVICE_PROTOCOL_ERROR, ((ULONGLONG)ao << 32) | irq);
            return STATUS_DEVICE_PROTOCOL_ERROR;
        }
        read = msg_header[10];
        write = msg_header[11];
        _DataSynchronizationBarrier();
        if (write >= 1024 || (write & 3U)) return STATUS_DEVICE_PROTOCOL_ERROR;
        if (write != read) {
            words = (message[read] >> 8) & 255U;
            consumed = (words + 3U) & ~3U;
            if (!words || words > 19 || consumed > ((write - read) & 1023U)) return STATUS_DEVICE_PROTOCOL_ERROR;
            for (q = 0; q < words; ++q) packet[q] = message[(read + q) & 1023U];
            msg_header[10] = (read + consumed) & 1023U;
            _DataSynchronizationBarrier();
            if (q2q_hfi_v2_response(packet, words, header, &error) != Q2Q_HFI_OK || words != 3) {
                q2q_dcvs_event("wddm75_dcvs_bad_response_header_error", STATUS_DEVICE_PROTOCOL_ERROR,
                    ((ULONGLONG)packet[0] << 32) | error);
                return STATUS_DEVICE_PROTOCOL_ERROR;
            }
            return STATUS_SUCCESS;
        }
        KeStallExecutionProcessor(50);
    }
    q2q_dcvs_event("wddm75_dcvs_vote_timeout_cmd_read", STATUS_IO_TIMEOUT, cmd_header[10]);
    return STATUS_IO_TIMEOUT;
}

/* wddm116 thermal cap: hottest of tsens1 sensors 1, 2 (gpuss-0/1) and 7 (ddr), deci-C, VALID bit 21. */
static volatile LONG Q2qDcvsCap = Q2Q_DCVS_LEVELS - 1, Q2qDcvsHot = -1000, Q2qDcvsCapEvents;
static LONG q2q_dcvs_hottest(volatile ULONG *tm)
{
    static const ULONG sensors[3] = { 1, 2, 7 };
    LONG hottest = -1000;
    ULONG i;
    for (i = 0; i < 3; ++i) {
        ULONG v = READ_REGISTER_ULONG((volatile ULONG *)((volatile UCHAR *)tm + 0xA0 + 4 * sensors[i]));
        LONG t = (LONG)(v & 0xfff);
        if (!(v & (1U << 21))) continue;
        if (t >= 0x800) t -= 0x1000;
        if (t > hottest) hottest = t;
    }
    return hottest;
}

static __inline LONG q2q_dcvs_cap_for(LONG hot, LONG cap) /* wddm129: unused (step-wise governor) */
{
    if (hot <= -1000) return Q2Q_DCVS_LEVELS - 1;
    if (hot >= 900) return 0;                     /* wddm127: was 95.0 C */
    if (hot >= 850) return cap < 1 ? cap : 1;     /* wddm127: was level 2 from 88.0 C */
    if (hot < 800) return Q2Q_DCVS_LEVELS - 1;    /* wddm127: was 83.0 C */
    return cap; /* 80.0-84.9 C: keep (hysteresis) */
}

/* wddm120 cover-case hall (gpio26, active low): defined in the display include that follows. */
static VOID q2q_panel_reason(ULONG target, LONG reason, BOOLEAN set);
static VOID q2q_hpd_poll(VOID); /* wddm133: display include */
static volatile LONG Q2qPanelWantOff[2]; /* gate2: tentative definition, the same object as in q2q_wddm_disp_w34.inc */
static VOID q2q_covbr_poll(VOID); /* covbr: q2q_wddm_brightness3_covbr.inc */
static volatile LONG Q2qHallEvents;
#include "q2q_wddm_fold4.inc" /* wddm125, wddm133; h4r6cv: ~128 ms poll + published fold state */
/* wddm134: fold / case state for the two touch drivers, see scripts/derive/touch_gate_134.py. DCVS thread, PASSIVE. */
static PCALLBACK_OBJECT Q2qTouchGate;
static ULONG Q2qTouchGateLast = 0xFFFFFFFFUL;
static BOOLEAN Q2qTouchGateFailed;
static volatile LONG Q2qTouchGateEvents;
static VOID q2q_touch_gate_publish(BOOLEAN innerOff, BOOLEAN coverOff)
{
    ULONG bits = (innerOff ? 1UL : 0UL) | (coverOff ? 2UL : 0UL);
    if (!Q2qTouchGate) {
        UNICODE_STRING name = RTL_CONSTANT_STRING(L"\\Callback\\Q2qTouchGate");
        OBJECT_ATTRIBUTES oa;
        NTSTATUS status;
        InitializeObjectAttributes(&oa, &name, OBJ_CASE_INSENSITIVE | OBJ_PERMANENT, NULL, NULL);
        status = ExCreateCallback(&Q2qTouchGate, &oa, TRUE, TRUE);
        if (!NT_SUCCESS(status)) {
            Q2qTouchGate = NULL;
            if (!Q2qTouchGateFailed) {
                Q2qTouchGateFailed = TRUE;
                q2q_dcvs_event("wddm134_touch_gate_create_failed", status, 0);
            }
            return;
        }
    }
    ExNotifyCallback(Q2qTouchGate, (PVOID)(ULONG_PTR)bits, NULL);
    if (bits != Q2qTouchGateLast) {
        Q2qTouchGateLast = bits;
        if (InterlockedIncrement(&Q2qTouchGateEvents) <= 64)
            q2q_dcvs_event("wddm134_touch_gate_bits", STATUS_SUCCESS, ((ULONGLONG)(KeQueryInterruptTime() / 10000000ULL) << 32) | bits);
    }
}

static VOID q2q_touch_gate_stop(VOID)
{
    if (!Q2qTouchGate) return;
    ExNotifyCallback(Q2qTouchGate, (PVOID)(ULONG_PTR)0, NULL);
    ObDereferenceObject(Q2qTouchGate);
    Q2qTouchGate = NULL;
    Q2qTouchGateLast = 0xFFFFFFFFUL;
}

static KSTART_ROUTINE q2q_dcvs_thread;
static VOID q2q_dcvs_thread(PVOID context)
{
    LARGE_INTEGER period;
    LONG low = 0, rnd = 0, lowLevel;
    LONG animLast = 0, animSum = 0, animHold = 0, animWin[4] = { 0, 0, 0, 0 }; /* h4r6ab */
    LONG cool = 0, lastDown = -1000; /* wddm129: step-wise thermal governor */
    LONG winLoops = 0, winHot = -1000, winTicks = 0, winBusy = 0, winVotes = 0, winSummaries = 0;
    ULONG winAt[Q2Q_DCVS_LEVELS] = {0};
    PHYSICAL_ADDRESS tmPa;
    volatile ULONG *tm;
    PHYSICAL_ADDRESS hallPa;
    volatile ULONG *hall;
    LONG hallState = -1, hallLast = -1, hallRetry = 0;
    UNREFERENCED_PARAMETER(context);
    tmPa.QuadPart = 0x0c265000LL; /* wddm116: tsens1 TM, read only */
    tm = (volatile ULONG *)MmMapIoSpaceEx(tmPa, 0x200, PAGE_READONLY | PAGE_NOCACHE);
    q2q_dcvs_event("wddm116_thermal_tm_mapped", tm ? STATUS_SUCCESS : STATUS_INSUFFICIENT_RESOURCES, tm ? q2q_dcvs_hottest(tm) : 0);
    hallPa.QuadPart = 0x0F11A000LL; /* wddm120: TLMM gpio26 CFG/IN_OUT, read only */
    hall = (volatile ULONG *)MmMapIoSpaceEx(hallPa, 0x10, PAGE_READONLY | PAGE_NOCACHE);
    q2q_dcvs_event("wddm120_cover_hall_mapped", hall ? STATUS_SUCCESS : STATUS_INSUFFICIENT_RESOURCES,
        hall ? (((ULONGLONG)READ_REGISTER_ULONG(hall) << 32) | (READ_REGISTER_ULONG(hall + 1) & 1U)) : 0);
    q2q_fold_init(); /* wddm125 */
    period.QuadPart = -320000LL; /* 32 ms */
    while (KeWaitForSingleObject(&Q2qDcvsStop, Executive, KernelMode, FALSE, &period) == STATUS_TIMEOUT) {
        LONG ticks = InterlockedExchange(&Q2qDcvsTicks, 0), busy = InterlockedExchange(&Q2qDcvsBusyTicks, 0);
        LONG level = Q2qDcvsLevel, target = level, pct;
        NTSTATUS status;
        ++rnd;
        winTicks += ticks; winBusy += busy; /* wddm129 summary */
        if (Q2qDcvsLevel >= 0 && Q2qDcvsLevel < Q2Q_DCVS_LEVELS) ++winAt[Q2qDcvsLevel];
        if (++winLoops >= 128) {
            if (++winSummaries <= 400) {
                ULONGLONG at = 0;
                ULONG li;
                for (li = 0; li < Q2Q_DCVS_LEVELS; ++li) at |= (ULONGLONG)(winAt[li] > 255 ? 255 : winAt[li]) << (8 * li);
                q2q_wddm_event("wddm129_dcvs_win_cap_level_hotmax_busy", STATUS_SUCCESS,
                    ((ULONGLONG)(ULONG)Q2qDcvsCap << 56) | ((ULONGLONG)(ULONG)Q2qDcvsLevel << 48) |
                    ((ULONGLONG)(USHORT)winHot << 32) | (ULONG)(winTicks ? winBusy * 100 / winTicks : 0));
                q2q_wddm_event("wddm129_dcvs_win_loops_per_level", STATUS_SUCCESS, at | ((ULONGLONG)(ULONG)winVotes << 40));
            }
            winLoops = 0; winHot = -1000; winTicks = 0; winBusy = 0; winVotes = 0;
            for (lowLevel = 0; lowLevel < Q2Q_DCVS_LEVELS; ++lowLevel) winAt[lowLevel] = 0;
        }
        if (tm) {
            LONG hot = q2q_dcvs_hottest(tm), cap = Q2qDcvsCap;
            if (hot > winHot) winHot = hot;
            if (hot >= 1000) { cap = 0; cool = 0; lastDown = rnd; }
            else if (hot >= 900) {
                cool = 0;
                if (rnd - lastDown >= 4 && cap > 0) { --cap; lastDown = rnd; }
            }
            else if (hot >= 840) cool = 0;
            else if (++cool >= 32) { if (cap < Q2Q_DCVS_LEVELS - 1) ++cap; cool = 0; }
            InterlockedExchange(&Q2qDcvsHot, hot);
            if (cap != Q2qDcvsCap) {
                InterlockedExchange(&Q2qDcvsCap, cap);
                if (InterlockedIncrement(&Q2qDcvsCapEvents) <= 64)
                    q2q_dcvs_event("wddm116_thermal_cap_level_decic", STATUS_SUCCESS, ((ULONGLONG)(ULONG)cap << 32) | (ULONG)hot);
            }
        }
        if ((rnd & 3) == 0) q2q_fold_poll((ULONG)rnd >> 2); /* h4r6cv: ~128 ms (wddm125: ~512 ms) */
        if (hall && (rnd & 3) == 0) { /* wddm120: ~128 ms */
            LONG hlv = Q2qSimOn ? (Q2qSimHallClosed ? 0 : 1) : (LONG)(READ_REGISTER_ULONG(hall + 1) & 1U); /* wddm133 */
            if (hlv == hallLast && hlv != hallState) {
                hallState = hlv;
                if (InterlockedIncrement(&Q2qHallEvents) <= 64)
                    q2q_dcvs_event("wddm120_cover_hall_state", STATUS_SUCCESS,
                        ((ULONGLONG)(KeQueryInterruptTime() / 10000000ULL) << 32) | (hlv ? 0U : 1U));
                q2q_panel_reason(1, 4, hlv == 0);
                hallRetry = 0;
            } else if (hallState == 0 && ++hallRetry >= 16) { /* closed: re-apply every ~2 s */
                hallRetry = 0;
                q2q_panel_reason(1, 4, TRUE);
            }
            hallLast = hlv;
        }
        if ((rnd & 3) == 0) q2q_touch_gate_publish(Q2qFoldState == 1 || (Q2qPanelWantOff[0] & 2) != 0, (hall != NULL && hallState == 0) || (Q2qPanelWantOff[1] & 2) != 0); /* wddm134; gate2: no path */
        if ((rnd & 3) == 2) q2q_covbr_poll(); /* covbr: cover brightness while folded */
        if ((rnd & 15) == 6) q2q_dcvs_floor_read(); /* h4r6pf: ~512 ms */
        {   /* h4r6ab: flips of both panels in the last 4 windows */
            LONG fl = Q2qDispFlips + Q2qCovFlips, fd;
            if (rnd == 1) animLast = fl;
            fd = fl - animLast;
            animLast = fl;
            animSum += (fd > 0 && fd < 1000 ? fd : 0) - animWin[rnd & 3];
            animWin[rnd & 3] = (fd > 0 && fd < 1000 ? fd : 0);
            if (animSum >= 8) {
                if (animHold == 0 && InterlockedIncrement(&Q2qDcvsAnimEvents) <= 32)
                    q2q_wddm_event("h4r6ab_dcvs_anim_on_ms_sum", STATUS_SUCCESS, ((KeQueryInterruptTime() / 10000ULL) << 8) | (ULONG)(animSum & 255));
                animHold = 6;
            } else if (animHold > 0) --animHold;
        }
        if ((rnd & 3) == 0) q2q_hpd_poll(); /* wddm133: pending make-before-break disconnect */
        if (!Q2qDcvsOn) continue;
        if (ticks < 8) {
            if (level <= Q2qDcvsCap) continue;
            pct = 0; /* wddm116: idle but above the thermal cap -> vote down below */
            target = Q2qDcvsCap;
            goto q2q_vote;
        }
        pct = busy * 100 / ticks;
        InterlockedIncrement(&Q2qDcvsWindows[level]);
        if (pct >= 70) { target = level + 2; low = 0; }
        else if (pct >= 45) { target = level + 1; low = 0; }
        else if (pct < 15) { if (++low >= 6) { target = level - 1; low = 0; } }
        else low = 0;
        if (target < Q2qDcvsFloor) { target = Q2qDcvsFloor; low = 0; } /* h4r6pf: runtime floor, the thermal cap below still wins */
        if (animHold > 0 && target < Q2qDcvsAnim) { target = Q2qDcvsAnim; low = 0; } /* h4r6ab: animation boost */
        if (target >= Q2Q_DCVS_LEVELS) target = Q2Q_DCVS_LEVELS - 1;
        if (target > Q2qDcvsCap) target = Q2qDcvsCap; /* wddm116 thermal cap */
        if (target < 0) target = 0;
q2q_vote:
        if (target == level) continue;
        status = q2q_dcvs_vote(Q2qDcvsFreq[target], Q2qDcvsBw[target]);
        if (NT_SUCCESS(status)) {
            InterlockedExchange(&Q2qDcvsLevel, target);
            ++winVotes; /* wddm129 */
            if (InterlockedIncrement(&Q2qDcvsVotes) <= 24)
                q2q_dcvs_event("wddm75_dcvs_level_busy_pct", STATUS_SUCCESS, ((ULONGLONG)target << 32) | (ULONG)pct);
        } else if (status != STATUS_DEVICE_BUSY) {
            InterlockedIncrement(&Q2qDcvsFails);
            InterlockedExchange(&Q2qDcvsOn, 0);
            q2q_dcvs_event("wddm75_dcvs_stopped_after_failed_vote", status, ((ULONGLONG)target << 32) | (ULONG)pct);
            break;
        } else {
            InterlockedIncrement(&Q2qDcvsFails);
        }
    }
    q2q_touch_gate_stop(); /* wddm134: touch drivers fail open */
    if (tm) MmUnmapIoSpace((PVOID)tm, 0x200);
    if (hall) MmUnmapIoSpace((PVOID)hall, 0x10);
    PsTerminateSystemThread(STATUS_SUCCESS);
}

/* PASSIVE_LEVEL, display start (the GPU bring-up and its minimum vote are done by then). */
static VOID q2q_dcvs_start(VOID)
{
    HANDLE handle = NULL;
    NTSTATUS status;
    if (Q2qDcvsThread) return;
    KeInitializeEvent(&Q2qDcvsStop, NotificationEvent, FALSE);
    InterlockedExchange(&Q2qDcvsLevel, 0);
    InterlockedExchange(&Q2qDcvsOn, 1);
    status = PsCreateSystemThread(&handle, THREAD_ALL_ACCESS, NULL, NULL, NULL, q2q_dcvs_thread, NULL);
    if (NT_SUCCESS(status)) {
        status = ObReferenceObjectByHandle(handle, THREAD_ALL_ACCESS, *PsThreadType, KernelMode, (PVOID *)&Q2qDcvsThread, NULL);
        ZwClose(handle);
    }
    if (!NT_SUCCESS(status)) InterlockedExchange(&Q2qDcvsOn, 0);
    q2q_dcvs_event("wddm75_dcvs_started", status, Q2Q_DCVS_LEVELS);
}

/* PASSIVE_LEVEL, display stop: the thread ends; the last acknowledged vote stays. */
static VOID q2q_dcvs_stop(VOID)
{
    InterlockedExchange(&Q2qDcvsOn, 0);
    if (!Q2qDcvsThread) return;
    KeSetEvent(&Q2qDcvsStop, IO_NO_INCREMENT, FALSE);
    KeWaitForSingleObject(Q2qDcvsThread, Executive, KernelMode, FALSE, NULL);
    ObDereferenceObject(Q2qDcvsThread);
    Q2qDcvsThread = NULL;
}
