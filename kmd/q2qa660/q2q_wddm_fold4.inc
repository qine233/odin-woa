/* SPDX-License-Identifier: GPL-2.0-only
 * h4r6cv (2026-12-06): q2q_wddm_fold3.inc polled every ~128 ms (sample every 40 rounds, folded re-apply every 16) and the fold
 * state published in the volatile key Services\Q2qA660Pnp\Live (scripts/derive/make_wddm136port_h4r6cv.py).
 * wddm133: q2q_wddm_fold2.inc + lid simulation for software tests (Q2qLidSim lease) (scripts/derive/lid_swap_133.py).
 * wddm126: q2q_wddm_fold.inc + folded (gpio80 = 1, two reads) -> inner panel off (reason 8), open -> on (scripts/derive/fold_lid_126.py).
 * wddm125: the fold sensor (AKM AK09973D digital hall, "digital_hall@10" of the q2q DT) read from the miniport's DCVS
 * thread. Diagnostic class: values and the SW pin are journalled, NOTHING is switched on a fold yet (the polarity and
 * the levels need a real fold by the user first).
 *
 * Evidence (2026-11-18, q2qdhall v3/v4 = src/q2qdhall, trials dh3 and prof1): the AKM sits on an i2c-gpio bus (SDA TLMM
 * gpio104, SCL gpio105, address 0x10, SW/INT output on gpio80) whose pull-ups and dvdd come from the main camera PMIC
 * s2mpb02 LDO8 (i2c-gpio SDA gpio78 / SCL gpio79, address 0x59; L8CTRL = 0x25, bit 7 = on, 0x30 = 1.8 V). Under Windows
 * every s2mpb02 LDO is off; with LDO8 on the AKM answers (ID 48 c1). The Samsung q2q kernel (drivers/input/misc/akm.c,
 * DT values) programs CNTL1 (0x20) = 02 24 (POL_Y, SW_Y enabled, ERR enabled), CNTL2 (0x21) = 2a (100 Hz continuous, SDR)
 * and THRESHOLD_Y (0x23) = 08 89 06 90 (BOP 0x0889, BRP 0x0690); hall_ic "flip" = gpio80 active high = SW_LID.
 *
 * Init (once, PASSIVE, DCVS thread): LDO8 on (only if it reads exactly 0x30), 20 ms, then the AKM registers as Linux
 * does; the s2mpb02 bus pins go back to their firmware state (driven high), the AKM bus pins stay released inputs
 * without pull (the DT's dhall_i2c_active). Poll (~512 ms): status + Z/Y/X words (0x17, 7 bytes) and the gpio80 level.
 * Journal: wddm125_fold_ldo8_before_after, wddm125_fold_akm_id, wddm125_fold_akm_cntl, wddm125_fold_sample_up_y_sw
 * (uptime s << 40 | status << 32 | Y (16 bit) << 16 | Z low byte << 8 | SW; every ~5 s, at most 96) and wddm125_fold_sw_change (every
 * gpio80 change, at most 64). Bit-banged I2C at ~50 kHz with KeStallExecutionProcessor (about 2 ms per poll).
 */
#define Q2Q_TLMM_PIN(n) (0x0F100000ULL + (ULONGLONG)(n) * 0x1000ULL)
static volatile ULONG *Q2qFoldSda, *Q2qFoldScl, *Q2qFoldSw, *Q2qPmicSda, *Q2qPmicScl;
static volatile ULONG *Q2qI2cSda, *Q2qI2cScl;
static BOOLEAN Q2qFoldReady;
static volatile LONG Q2qFoldEvents, Q2qFoldSwEvents;
static LONG Q2qFoldSwLast = -1;
static LONG Q2qFoldState = -1, Q2qFoldRetry; static volatile LONG Q2qFoldStateEvents; /* wddm126 */

static VOID q2q_i2c_delay(VOID) { KeStallExecutionProcessor(10); }
static VOID q2q_i2c_release(volatile ULONG *p) { WRITE_REGISTER_ULONG((PULONG)&p[0], READ_REGISTER_ULONG((PULONG)&p[0]) & ~(1UL << 9)); }
static VOID q2q_i2c_low(volatile ULONG *p)
{
    WRITE_REGISTER_ULONG((PULONG)&p[1], READ_REGISTER_ULONG((PULONG)&p[1]) & ~2UL);
    WRITE_REGISTER_ULONG((PULONG)&p[0], READ_REGISTER_ULONG((PULONG)&p[0]) | (1UL << 9));
}
static ULONG q2q_i2c_in(volatile ULONG *p) { return READ_REGISTER_ULONG((PULONG)&p[1]) & 1UL; }

static BOOLEAN q2q_i2c_scl_high(VOID)
{
    ULONG i;
    q2q_i2c_release(Q2qI2cScl);
    for (i = 0; i < 1000; ++i) {
        if (q2q_i2c_in(Q2qI2cScl)) { q2q_i2c_delay(); return TRUE; }
        KeStallExecutionProcessor(10);
    }
    return FALSE;
}

static BOOLEAN q2q_i2c_start(VOID)
{
    q2q_i2c_release(Q2qI2cSda);
    if (!q2q_i2c_scl_high() || !q2q_i2c_in(Q2qI2cSda)) return FALSE;
    q2q_i2c_low(Q2qI2cSda); q2q_i2c_delay();
    q2q_i2c_low(Q2qI2cScl); q2q_i2c_delay();
    return TRUE;
}

static VOID q2q_i2c_stop(VOID)
{
    q2q_i2c_low(Q2qI2cSda); q2q_i2c_delay();
    (void)q2q_i2c_scl_high();
    q2q_i2c_release(Q2qI2cSda); q2q_i2c_delay();
}

static BOOLEAN q2q_i2c_put(UCHAR b, BOOLEAN *ok)
{
    int i;
    ULONG ack;
    for (i = 7; i >= 0; --i) {
        if (b & (1 << i)) q2q_i2c_release(Q2qI2cSda); else q2q_i2c_low(Q2qI2cSda);
        q2q_i2c_delay();
        if (!q2q_i2c_scl_high()) { *ok = FALSE; return FALSE; }
        q2q_i2c_low(Q2qI2cScl); q2q_i2c_delay();
    }
    q2q_i2c_release(Q2qI2cSda); q2q_i2c_delay();
    if (!q2q_i2c_scl_high()) { *ok = FALSE; return FALSE; }
    ack = q2q_i2c_in(Q2qI2cSda);
    q2q_i2c_low(Q2qI2cScl); q2q_i2c_delay();
    return ack == 0;
}

static UCHAR q2q_i2c_get(BOOLEAN last, BOOLEAN *ok)
{
    int i;
    UCHAR b = 0;
    q2q_i2c_release(Q2qI2cSda);
    for (i = 7; i >= 0; --i) {
        q2q_i2c_delay();
        if (!q2q_i2c_scl_high()) { *ok = FALSE; return 0; }
        if (q2q_i2c_in(Q2qI2cSda)) b |= (UCHAR)(1 << i);
        q2q_i2c_low(Q2qI2cScl);
    }
    if (last) q2q_i2c_release(Q2qI2cSda); else q2q_i2c_low(Q2qI2cSda);
    q2q_i2c_delay();
    if (!q2q_i2c_scl_high()) *ok = FALSE;
    q2q_i2c_low(Q2qI2cScl); q2q_i2c_delay();
    q2q_i2c_release(Q2qI2cSda);
    return b;
}

/* TRUE when every byte was acknowledged */
static BOOLEAN q2q_i2c_read(UCHAR addr, UCHAR reg, UCHAR *data, ULONG len)
{
    BOOLEAN ok = TRUE, acked;
    ULONG i;
    if (!q2q_i2c_start()) return FALSE;
    acked = q2q_i2c_put((UCHAR)(addr << 1), &ok) && q2q_i2c_put(reg, &ok) && q2q_i2c_start() &&
        q2q_i2c_put((UCHAR)((addr << 1) | 1), &ok);
    if (acked)
        for (i = 0; i < len; ++i) data[i] = q2q_i2c_get(i + 1 == len, &ok);
    q2q_i2c_stop();
    return acked && ok;
}

static BOOLEAN q2q_i2c_write(UCHAR addr, UCHAR reg, const UCHAR *data, ULONG len)
{
    BOOLEAN ok = TRUE, acked;
    ULONG i;
    if (!q2q_i2c_start()) return FALSE;
    acked = q2q_i2c_put((UCHAR)(addr << 1), &ok) && q2q_i2c_put(reg, &ok);
    for (i = 0; acked && i < len; ++i) acked = q2q_i2c_put(data[i], &ok);
    q2q_i2c_stop();
    return acked && ok;
}

/* gpio function, OUT 0 preset, released (OE 0), no pull */
static VOID q2q_i2c_bus_release(volatile ULONG *sda, volatile ULONG *scl)
{
    WRITE_REGISTER_ULONG((PULONG)&sda[1], READ_REGISTER_ULONG((PULONG)&sda[1]) & ~2UL);
    WRITE_REGISTER_ULONG((PULONG)&scl[1], READ_REGISTER_ULONG((PULONG)&scl[1]) & ~2UL);
    WRITE_REGISTER_ULONG((PULONG)&sda[0], READ_REGISTER_ULONG((PULONG)&sda[0]) & ~(0xFUL << 2) & ~3UL & ~(1UL << 9));
    WRITE_REGISTER_ULONG((PULONG)&scl[0], READ_REGISTER_ULONG((PULONG)&scl[0]) & ~(0xFUL << 2) & ~3UL & ~(1UL << 9));
    Q2qI2cSda = sda; Q2qI2cScl = scl;
    KeStallExecutionProcessor(100);
}

static volatile ULONG *q2q_fold_map(ULONG gpio, ULONG protect)
{
    PHYSICAL_ADDRESS pa;
    pa.QuadPart = (LONGLONG)Q2Q_TLMM_PIN(gpio);
    return (volatile ULONG *)MmMapIoSpaceEx(pa, 0x10, protect | PAGE_NOCACHE);
}

/* DCVS thread, PASSIVE, once */
static VOID q2q_fold_init(VOID)
{
    UCHAR l8 = 0, l8after = 0, id[4] = { 0 }, c[2] = { 0 }, v[4];
    ULONG pmicCfg[2], pmicIo[2];
    LARGE_INTEGER wait;
    BOOLEAN pmicOk = FALSE;
    Q2qPmicSda = q2q_fold_map(78, PAGE_READWRITE);
    Q2qPmicScl = q2q_fold_map(79, PAGE_READWRITE);
    Q2qFoldSda = q2q_fold_map(104, PAGE_READWRITE);
    Q2qFoldScl = q2q_fold_map(105, PAGE_READWRITE);
    Q2qFoldSw = q2q_fold_map(80, PAGE_READONLY);
    if (!Q2qPmicSda || !Q2qPmicScl || !Q2qFoldSda || !Q2qFoldScl || !Q2qFoldSw) {
        q2q_wddm_event("wddm125_fold_map_failed", STATUS_INSUFFICIENT_RESOURCES, 0);
        return;
    }
    /* s2mpb02 LDO8 */
    pmicCfg[0] = READ_REGISTER_ULONG((PULONG)&Q2qPmicSda[0]); pmicIo[0] = READ_REGISTER_ULONG((PULONG)&Q2qPmicSda[1]);
    pmicCfg[1] = READ_REGISTER_ULONG((PULONG)&Q2qPmicScl[0]); pmicIo[1] = READ_REGISTER_ULONG((PULONG)&Q2qPmicScl[1]);
    q2q_i2c_bus_release(Q2qPmicSda, Q2qPmicScl);
    if (q2q_i2c_in(Q2qPmicSda) && q2q_i2c_in(Q2qPmicScl) && q2q_i2c_read(0x59, 0x25, &l8, 1)) {
        pmicOk = TRUE;
        if (l8 == 0x30) {
            UCHAR on = 0xb0;
            (void)q2q_i2c_write(0x59, 0x25, &on, 1);
        }
        (void)q2q_i2c_read(0x59, 0x25, &l8after, 1);
    }
    WRITE_REGISTER_ULONG((PULONG)&Q2qPmicSda[1], pmicIo[0]); WRITE_REGISTER_ULONG((PULONG)&Q2qPmicSda[0], pmicCfg[0]);
    WRITE_REGISTER_ULONG((PULONG)&Q2qPmicScl[1], pmicIo[1]); WRITE_REGISTER_ULONG((PULONG)&Q2qPmicScl[0], pmicCfg[1]);
    q2q_wddm_event("wddm125_fold_ldo8_before_after", pmicOk ? STATUS_SUCCESS : STATUS_IO_DEVICE_ERROR,
        ((ULONGLONG)l8 << 8) | l8after);
    if (!(l8after & 0x80)) return;
    wait.QuadPart = -200000LL; /* 20 ms */
    KeDelayExecutionThread(KernelMode, FALSE, &wait);
    /* AKM */
    q2q_i2c_bus_release(Q2qFoldSda, Q2qFoldScl);
    if (!q2q_i2c_in(Q2qFoldSda) || !q2q_i2c_in(Q2qFoldScl) || !q2q_i2c_read(0x10, 0x00, id, 4)) {
        q2q_wddm_event("wddm125_fold_akm_id", STATUS_IO_DEVICE_ERROR,
            ((ULONGLONG)q2q_i2c_in(Q2qFoldSda) << 33) | ((ULONGLONG)q2q_i2c_in(Q2qFoldScl) << 32));
        return;
    }
    q2q_wddm_event("wddm125_fold_akm_id", STATUS_SUCCESS, ((ULONG)id[0] << 24) | ((ULONG)id[1] << 16) | ((ULONG)id[2] << 8) | id[3]);
    v[0] = 0x02; v[1] = 0x24;
    (void)q2q_i2c_write(0x10, 0x20, v, 2);                 /* CNTL1: POL_Y, SW_Y, ERR */
    v[0] = 0x08; v[1] = 0x89; v[2] = 0x06; v[3] = 0x90;
    (void)q2q_i2c_write(0x10, 0x23, v, 4);                 /* THRESHOLD_Y: BOP 0x0889, BRP 0x0690 */
    v[0] = 0x2a;
    (void)q2q_i2c_write(0x10, 0x21, v, 1);                 /* CNTL2: 100 Hz continuous, SDR */
    (void)q2q_i2c_read(0x10, 0x20, c, 2);
    (void)q2q_i2c_read(0x10, 0x21, v, 1);
    q2q_wddm_event("wddm125_fold_akm_cntl", STATUS_SUCCESS, ((ULONG)c[0] << 16) | ((ULONG)c[1] << 8) | v[0]);
    Q2qFoldReady = TRUE;
}

/* wddm133: lid simulation (software tests of the fold / cover-case state machine). DWORD Q2qLidSim in the miniport's
 * Parameters key: bits 31:16 sequence, bit 8 enable, bit 0 folded, bit 1 case closed. The value seen at the first read is
 * only a baseline (a stale value of an earlier boot is never honoured); each NEW sequence holds the simulated state for at
 * most 60 s, then the real sensors are used again, so a test that dies cannot leave the screens simulated. DCVS thread. */
static volatile LONG Q2qSimOn, Q2qSimFolded, Q2qSimHallClosed;
static ULONG Q2qSimSeq;
static BOOLEAN Q2qSimBaseline;
static LONGLONG Q2qSimSince;
static volatile LONG Q2qSimEvents;
static VOID q2q_lidsim_read(VOID)
{
    UNICODE_STRING path = RTL_CONSTANT_STRING(L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Services\\Q2qA660Pnp\\Parameters");
    UNICODE_STRING name = RTL_CONSTANT_STRING(L"Q2qLidSim");
    OBJECT_ATTRIBUTES oa;
    HANDLE key;
    ULONG raw[(sizeof(KEY_VALUE_PARTIAL_INFORMATION) + 16) / sizeof(ULONG)];
    PKEY_VALUE_PARTIAL_INFORMATION info = (PKEY_VALUE_PARTIAL_INFORMATION)raw;
    ULONG len = 0, v = 0;
    LONG on = 0;
    LONGLONG now = (LONGLONG)KeQueryInterruptTime();
    InitializeObjectAttributes(&oa, &path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (NT_SUCCESS(ZwOpenKey(&key, KEY_QUERY_VALUE, &oa))) {
        if (NT_SUCCESS(ZwQueryValueKey(key, &name, KeyValuePartialInformation, info, sizeof(raw), &len)) &&
                info->Type == REG_DWORD && info->DataLength == sizeof(ULONG))
            v = *(ULONG UNALIGNED *)info->Data;
        ZwClose(key);
    }
    if (!Q2qSimBaseline) { /* first read: baseline only */
        Q2qSimBaseline = TRUE;
        Q2qSimSeq = v >> 16;
        return;
    }
    if (v & 0x100U) {
        if ((v >> 16) != Q2qSimSeq) {
            Q2qSimSeq = v >> 16;
            Q2qSimSince = now ? now : 1;
            if (InterlockedIncrement(&Q2qSimEvents) <= 64)
                q2q_wddm_event("wddm133_lidsim_seq_on_hall_fold", STATUS_SUCCESS,
                    ((ULONGLONG)(now / 10000000LL) << 32) | ((v >> 16) << 8) | 0x10U | (v & 3U));
        }
        on = Q2qSimSince && now - Q2qSimSince < 600000000LL; /* 60 s lease per sequence */
    }
    if (on) {
        InterlockedExchange(&Q2qSimFolded, (LONG)(v & 1U));
        InterlockedExchange(&Q2qSimHallClosed, (LONG)((v >> 1) & 1U));
    }
    if (on != Q2qSimOn) {
        InterlockedExchange(&Q2qSimOn, on);
        if (!on && InterlockedIncrement(&Q2qSimEvents) <= 64)
            q2q_wddm_event("wddm133_lidsim_seq_on_hall_fold", STATUS_SUCCESS,
                ((ULONGLONG)(now / 10000000LL) << 32) | (Q2qSimSeq << 8));
    }
}

/* h4r6cv: user-mode view of the fold. Q2qCvCommitMs / Q2qCvFlipMs are stamped by the display include. DCVS thread, PASSIVE. */
static volatile LONG Q2qCvCommitMs, Q2qCvFlipMs, Q2qCvFoldMs, Q2qCvFoldSeq, Q2qCvPubEvents;
static LONG Q2qCvPub[5] = { -1, -1, -1, -1, -1 };
static VOID q2q_cv_publish(VOID)
{
    static const WCHAR *names[5] = { L"Folded", L"FoldSeq", L"FoldMs", L"CoverCommitMs", L"CoverFlipMs" };
    UNICODE_STRING path = RTL_CONSTANT_STRING(L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Services\\Q2qA660Pnp\\Live");
    OBJECT_ATTRIBUTES oa;
    HANDLE key;
    LONG now[5];
    ULONG i, disp = 0;
    NTSTATUS status;
    now[0] = Q2qFoldState; now[1] = Q2qCvFoldSeq; now[2] = Q2qCvFoldMs; now[3] = Q2qCvCommitMs; now[4] = Q2qCvFlipMs;
    for (i = 0; i < 5; ++i) if (now[i] != Q2qCvPub[i]) break;
    if (i == 5 || now[0] < 0) return;
    InitializeObjectAttributes(&oa, &path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    status = ZwCreateKey(&key, KEY_SET_VALUE, &oa, 0, NULL, REG_OPTION_VOLATILE, &disp);
    if (NT_SUCCESS(status)) {
        for (i = 0; i < 5; ++i) {
            UNICODE_STRING n;
            ULONG v = (ULONG)now[i];
            RtlInitUnicodeString(&n, names[i]);
            if (now[i] != Q2qCvPub[i] && NT_SUCCESS(ZwSetValueKey(key, &n, 0, REG_DWORD, &v, sizeof(v)))) Q2qCvPub[i] = now[i];
        }
        ZwClose(key);
    }
    if (InterlockedIncrement(&Q2qCvPubEvents) <= 48)
        q2q_wddm_event("cv_publish_fold_seq_foldms", status, ((ULONGLONG)(ULONG)now[0] << 56) | ((ULONGLONG)((ULONG)now[1] & 0xffffff) << 32) | (ULONG)now[2]);
}

/* DCVS thread, ~128 ms (h4r6cv; ~512 ms before) */
static VOID q2q_fold_poll(ULONG round)
{
    UCHAR d[7];
    LONG sw;
    BOOLEAN ok;
    q2q_lidsim_read(); /* wddm133 */
    if (!Q2qFoldReady) return;
    sw = Q2qSimOn ? Q2qSimFolded : (LONG)(READ_REGISTER_ULONG((PULONG)&Q2qFoldSw[1]) & 1UL);
    if (sw == Q2qFoldSwLast && sw != Q2qFoldState) { /* wddm126: two equal reads */
        Q2qFoldState = sw;
        InterlockedExchange(&Q2qCvFoldMs, (LONG)(KeQueryInterruptTime() / 10000ULL)); /* h4r6cv */
        InterlockedIncrement(&Q2qCvFoldSeq);
        if (InterlockedIncrement(&Q2qFoldStateEvents) <= 64)
            q2q_wddm_event("wddm126_fold_state", STATUS_SUCCESS,
                ((KeQueryInterruptTime() / 10000000ULL) << 32) | (ULONG)sw);
        q2q_panel_reason(0, 8, sw == 1);
        Q2qFoldRetry = 0;
    } else if (Q2qFoldState == 1 && ++Q2qFoldRetry >= 16) { /* folded: re-apply every ~2 s (h4r6cv: 16 x 128 ms) */
        Q2qFoldRetry = 0;
        q2q_panel_reason(0, 8, TRUE);
    }
    if (sw != Q2qFoldSwLast) {
        if (InterlockedIncrement(&Q2qFoldSwEvents) <= 64)
            q2q_wddm_event("wddm125_fold_sw_change", STATUS_SUCCESS,
                ((KeQueryInterruptTime() / 10000000ULL) << 32) | (ULONG)sw);
        Q2qFoldSwLast = sw;
    }
    q2q_cv_publish(); /* h4r6cv */
    if ((round % 40) != 0) return; /* a sample every ~5 s (h4r6cv: 40 x 128 ms) */
    RtlZeroMemory(d, sizeof(d));
    Q2qI2cSda = Q2qFoldSda; Q2qI2cScl = Q2qFoldScl;
    ok = q2q_i2c_read(0x10, 0x17, d, 7);
    if (InterlockedIncrement(&Q2qFoldEvents) <= 96)
        q2q_wddm_event("wddm125_fold_sample_up_y_sw", ok ? STATUS_SUCCESS : STATUS_IO_DEVICE_ERROR,
            ((KeQueryInterruptTime() / 10000000ULL) << 40) | ((ULONGLONG)d[0] << 32) | ((ULONG)d[3] << 24) |
            ((ULONG)d[4] << 16) | ((ULONG)d[2] << 8) | (ULONG)sw);
}
