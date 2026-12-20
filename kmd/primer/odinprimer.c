/*
 * odinprimer -- boot-start "power primer" for the vendor Adreno 660 miniport.
 *
 * Why: qcdxkm8350's DxgkDdiStartDevice fails with STATUS_NO_MEMORY (0xC0000017,
 * DxgKrnl event 549).  Every platform-data hypothesis so far ends at the same
 * place, and one explanation fits all the evidence: the GPU is never powered, so
 * the register reads it does to size its structures return 0/garbage and one of
 * the resulting allocations is absurd.  (Ledger 54: GPU0 has no _PS0/_PR0, and
 * neither ACPI nor Windows ever powers the block.)
 *
 * This driver therefore runs *before* PnP starts the GPU and does exactly the
 * register work proven on real hardware in ladder 8/11/13:
 *     CX GDSC (0x106C) on -> GX GDSC (0x100C) on -> GX reset (0x1008) released
 *     -> gx_gmu (0x1064), mnd1x gfx3d (0x802C/0x8030), ahb (0x1078) enabled
 * then polls RBBM every 2 s and records the first moment it answers.  That poll
 * is the experiment: if qcdx powers the GPU itself, RBBM flips while we watch;
 * if it never flips, qcdx really did start from an unpowered GPU.
 *
 * Everything is written FILE_WRITE_THROUGH to \SystemRoot\odinprimer.log, and a
 * bugcheck timer guarantees the box comes back to TWRP on its own.
 */
#include <ntddk.h>

static const WCHAR kLogPath[] = L"\\SystemRoot\\odinprimer.log";
static const WCHAR kLogPath2[] = L"\\??\\C:\\odinprimer.log";

/* Force one absolute fixup so the linker emits .reloc. */
PVOID g_RelocAnchor = (PVOID)&g_RelocAnchor;

/* r22: the question is whether the VENDOR stack powers the GPU.  A zero RBBM is
 * only meaningful if qcdx actually loaded, so probe the driver object itself.
 * (ntifs.h is not in this trimmed WDK, so the two objects are declared here; both
 * are exported by ntoskrnl.lib.) */
extern POBJECT_TYPE IoDriverObjectType;
NTKERNELAPI NTSTATUS ObReferenceObjectByName(_In_ PUNICODE_STRING ObjectName,
                                             _In_ ULONG Attributes,
                                             _In_opt_ POBJECT_TYPE ObjectType,
                                             _In_ ULONG ObjectTypeRefCount,
                                             _In_ POBJECT_TYPE LookupObjectType,
                                             _In_ KPROCESSOR_MODE AccessMode,
                                             _In_opt_ PVOID ParseContext,
                                             _Out_ PVOID* Object);

/* 0 = \Driver\<name> exists (i.e. the image was loaded), otherwise the NTSTATUS
 * of the lookup (0xC0000034 = object name not found). */
static LONG
DrvSt(_In_z_ PCWSTR name)
{
    UNICODE_STRING n;
    NTSTATUS st;
    PVOID obj = NULL;

    RtlInitUnicodeString(&n, name);
    st = ObReferenceObjectByName(&n, OBJ_CASE_INSENSITIVE, NULL, 0, IoDriverObjectType,
                                 KernelMode, NULL, &obj);
    if (NT_SUCCESS(st))
    {
        ObDereferenceObject(obj);
        return 0;
    }
    return st;
}

#define GPUCC_PHYS 0x03D90000ULL
#define GPUCC_SIZE 0x9000
#define GFX_PHYS   0x03D00000ULL
#define GFX_SIZE   0x1000

static BOOLEAN
g_LogStarted;
static ULONG
g_LogWritten;

static char
g_LogBuf[16384];
static ULONG
g_LogLen;

static NTSTATUS
g_StA;
static NTSTATUS
g_StB;
static ULONG
g_TryA;
static ULONG
g_TryB;

static NTSTATUS
OpenLogTry(_In_ PCWSTR name, _Out_ PHANDLE ph)
{
    OBJECT_ATTRIBUTES a;
    UNICODE_STRING p;
    IO_STATUS_BLOCK iosb;
    NTSTATUS st;

    *ph = NULL;
    RtlInitUnicodeString(&p, name);
    InitializeObjectAttributes(&a, &p, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    st = ZwCreateFile(ph,
                      FILE_APPEND_DATA | SYNCHRONIZE,
                      &a,
                      &iosb,
                      NULL,
                      FILE_ATTRIBUTE_NORMAL,
                      FILE_SHARE_READ | FILE_SHARE_WRITE,
                      FILE_OPEN_IF,
                      FILE_SYNCHRONOUS_IO_NONALERT |
                          FILE_NON_DIRECTORY_FILE | FILE_WRITE_THROUGH,
                      NULL,
                      0);
    return st;
}

/* At SERVICE_SYSTEM_START the volume is not mounted yet, so a per-line
 * ZwCreateFile fails silently and the whole round is lost.  Buffer every
 * sample in RAM and retry the flush on every loop beat.  Two path spellings
 * are tried because the failure mode differs between boot phases; the last
 * status of each is kept for the bugcheck parameters. */
static VOID
Flush(VOID)
{
    HANDLE h = NULL;
    IO_STATUS_BLOCK iosb;
    NTSTATUS st;

    if (g_LogLen == 0)
    {
        return;
    }
    if (!g_LogStarted)
    {
        st = OpenLogTry(kLogPath, &h);
        g_StA = st;
        g_TryA++;
        if (!NT_SUCCESS(st))
        {
            st = OpenLogTry(kLogPath2, &h);
            g_StB = st;
            g_TryB++;
        }
        if (!NT_SUCCESS(st))
        {
            return;
        }
        ZwWriteFile(h, NULL, NULL, NULL, &iosb, g_LogBuf, g_LogLen, NULL, NULL);
        ZwClose(h);
        g_LogStarted = TRUE;
        g_LogWritten = g_LogLen;
        return;
    }
    if (g_LogLen == g_LogWritten)
    {
        return;
    }
    h = NULL;
    if (!NT_SUCCESS(OpenLogTry(kLogPath, &h)) && !NT_SUCCESS(OpenLogTry(kLogPath2, &h)))
    {
        return;
    }
    ZwWriteFile(h, NULL, NULL, NULL, &iosb,
                g_LogBuf + g_LogWritten, g_LogLen - g_LogWritten, NULL, NULL);
    ZwClose(h);
    g_LogWritten = g_LogLen;
}

static VOID
P(_In_z_ const char* tag, _In_ ULONG v)
{
    char b[96];
    int n = 0;

    for (const char* s = tag; *s && n < 56; ++s)
    {
        b[n++] = *s;
    }
    b[n++] = '=';
    b[n++] = '0';
    b[n++] = 'x';
    for (int sh = 28; sh >= 0; sh -= 4)
    {
        ULONG nib = (v >> sh) & 0xF;
        b[n++] = (char)(nib < 10 ? '0' + nib : 'A' + nib - 10);
    }
    b[n++] = '\r';
    b[n++] = '\n';
    if ((ULONG)n < sizeof(g_LogBuf) && g_LogLen + (ULONG)n <= sizeof(g_LogBuf))
    {
        for (int i = 0; i < n; ++i)
        {
            g_LogBuf[g_LogLen++] = b[i];
        }
    }
#if ODIN_FLUSH
    Flush();
#endif
}

/* Seconds since boot.  KeQueryInterruptTime is valid long before the file
 * system is, so every sample can be timestamped -- that is what tells us which
 * boot phase the driver actually runs in. */
static ULONG
UpSec(VOID)
{
    return (ULONG)(KeQueryInterruptTime() / 10000000ULL);
}

/* r19: a boot-start driver (Start=1) runs before the scheduler and the timers are
 * fully usable, and KeDelayExecutionThread was observed to come back at once.
 * KeStallExecutionProcessor(1000) is a plain 1 ms busy stall: no scheduler, no
 * timer object.  Worst case (stall uncalibrated) it returns immediately and the
 * round simply ends early -- it can never hang the boot. */
static VOID
SpinMs(_In_ ULONG ms)
{
    ULONG i;

    for (i = 0; i < ms; ++i)
    {
        KeStallExecutionProcessor(1000);
    }
}

static ULONG
Rd(_In_ PVOID base, _In_ ULONG off)
{
    return *(volatile ULONG*)((PUCHAR)base + off);
}

/* g39: ODIN_POKES=0 turns every write into a no-op so we can measure the
 * *boot stability* of this configuration without our register pokes.  The
 * recent early-exit rounds (g35/g38) all did pokes; g33/g34 (no retry block)
 * survived.  Reads stay enabled. */
#ifndef ODIN_POLL
#define ODIN_POLL 0
#endif
#ifndef ODIN_SWEEP
#define ODIN_SWEEP 0
#endif
#ifndef ODIN_POKES
#define ODIN_POKES 1
#endif
/* g41: the 60 s "retry the VOTED branches" block is the only thing that touches
 * registers that ignore writes.  g35/g38 (with it) died; g33/g34/g36 (without)
 * survived to logon.  Keep the power pokes, drop the retry block. */
#ifndef ODIN_RETRY
#define ODIN_RETRY 0
#endif
/* Build-time auto-return delay (seconds).  105 s is the automation default;
 * longer values are for boots where the box must stay up for inspection. */
#ifndef ODIN_RETURN_SECS
#define ODIN_RETURN_SECS 105
#endif
/* r21: one RBBM read at a chosen beat (0 = off).  Polling every beat is what
 * killed r2; a single read after the pokes is what decides whether the block
 * answers at all once GX leaves reset. */
#ifndef ODIN_RBBM_BEAT
#define ODIN_RBBM_BEAT 0
#endif
/* Load self-test: if set, DriverEntry bugchecks immediately.  Proves whether the
 * image is loaded at all, without needing any file/registry logging. */
#ifndef ODIN_SELFTEST
#define ODIN_SELFTEST 0
#endif
/* r12: file logging from a Start=1 driver never succeeds here, so the sample
 * buffer is kept in non-paged RAM and recovered from the kernel dump instead.
 * One flush is still attempted at return time (volume is up by then). */
#ifndef ODIN_FLUSH
#define ODIN_FLUSH 0
#endif

static VOID
Wr(_In_ PVOID base, _In_ ULONG off, _In_ ULONG v)
{
#if ODIN_POKES
    *(volatile ULONG*)((PUCHAR)base + off) = v;
#else
    UNREFERENCED_PARAMETER(base);
    UNREFERENCED_PARAMETER(off);
    UNREFERENCED_PARAMETER(v);
#endif
}

/* r22/r23: one RBBM sample.  Tag carries the beat so repeated samples stay
 * distinguishable after the log is collected (P_rb06hw ... P_rb45hw). */
static VOID
SampleRbbm(_In_ ULONG beat)
{
    PHYSICAL_ADDRESS pg;
    PVOID gfx;
    char t[12];
    int n = 0;

    pg.QuadPart = GFX_PHYS;
    gfx = MmMapIoSpace(pg, GFX_SIZE, MmNonCached);
    t[n++] = 'P'; t[n++] = '_'; t[n++] = 'r'; t[n++] = 'b';
    t[n++] = (char)('0' + (beat / 10) % 10);
    t[n++] = (char)('0' + beat % 10);
    t[n++] = 'h';
    t[n] = 0;
    P(t, gfx ? Rd(gfx, 0x0000) : 0xFFFFFFFFu);
    t[n - 1] = 'i';
    P(t, gfx ? Rd(gfx, 0x0004) : 0xFFFFFFFFu);
    if (gfx)
    {
        MmUnmapIoSpace(gfx, GFX_SIZE);
    }
    P("P_drv_qcdx", (ULONG)DrvSt(L"\\Driver\\QCDX"));
    P("P_drv_qcpep", (ULONG)DrvSt(L"\\Driver\\qcpep"));
}

static VOID
PrimerThread(_In_ PVOID ctx)
{
    LARGE_INTEGER d;
    PHYSICAL_ADDRESS pa;
    PVOID cc = NULL;
    ULONG beat;

    UNREFERENCED_PARAMETER(ctx);

    /* r19: busy stall instead of KeDelayExecutionThread */
    SpinMs(5000);

    P("P_start", 1);
    P("P_upstart", UpSec());

    pa.QuadPart = GPUCC_PHYS;
    cc = MmMapIoSpace(pa, GPUCC_SIZE, MmNonCached);
    P("P_map", cc ? 1 : 0);
    if (!cc)
    {
        return;
    }

    /* R1 (route C): which GPU windows answer at all?  READ-ONLY sweep of the
     * windows ACPI hands the device.  GPUCC answers, so any window reading 0
     * means the block is gated, not that the bus is dead. */
    /* r2: sweep OFF.  r1 proved that touching 0x03D30000 hard-resets the SoC
     * (silent reset right after the 4 RBBM reads), so only RBBM may be touched. */
    if (ODIN_SWEEP)
    {
        static const ULONG64 wins[] = {
            0x03D00000ULL,  /* RBBM */
            0x03D30000ULL,
            0x03D60000ULL,  /* GMU wrapper */
            0x03D90000ULL,  /* GPUCC (known good) */
            0x03DE0000ULL,
            0x0AE00000ULL,  /* MDSS */
            0x0AE01000ULL,
            0x088E0000ULL   /* GMU/MMU window from ACPI */
        };
        ULONG wi;
        for (wi = 0; wi < sizeof(wins) / sizeof(wins[0]); ++wi)
        {
            PHYSICAL_ADDRESS w;
            PVOID pw;
            char t[16];
            int n = 0;

            w.QuadPart = wins[wi];
            pw = MmMapIoSpace(w, 0x1000, MmNonCached);
            t[n++] = 'P'; t[n++] = '_'; t[n++] = 'w';
            t[n++] = (char)('0' + (wi / 10));
            t[n++] = (char)('0' + (wi % 10));
            t[n++] = 'a'; t[n] = 0;
            P(t, pw ? Rd(pw, 0x000) : 0xFFFFFFFFu);
            if (pw)
            {
                t[n - 1] = 'b'; P(t, Rd(pw, 0x004));
                t[n - 1] = 'c'; P(t, Rd(pw, 0x100));
                t[n - 1] = 'd'; P(t, Rd(pw, 0xFFC));
                MmUnmapIoSpace(pw, 0x1000);
            }
        }
    }

    P("P_cx_before", Rd(cc, 0x106C));
    if (Rd(cc, 0x106C) & 1u)
    {
        ULONG v = Rd(cc, 0x106C) & ~1u;
        Wr(cc, 0x106C, v & ~(0xFu << 12));
        KeStallExecutionProcessor(500);
    }
    P("P_cx_after", Rd(cc, 0x106C));

    P("P_gx_before", Rd(cc, 0x100C));
    if (Rd(cc, 0x100C) & 1u)
    {
        ULONG v = Rd(cc, 0x100C) & ~1u;
        Wr(cc, 0x100C, v & ~(0xFu << 12));
        KeStallExecutionProcessor(500);
    }
    P("P_gx_after", Rd(cc, 0x100C));

    P("P_bcr_before", Rd(cc, 0x1008));
    Wr(cc, 0x1008, Rd(cc, 0x1008) & ~1u);
    KeStallExecutionProcessor(200);
    P("P_bcr_after", Rd(cc, 0x1008));

    Wr(cc, 0x1064, Rd(cc, 0x1064) | 1u);
    Wr(cc, 0x802C, Rd(cc, 0x802C) | 1u);
    Wr(cc, 0x8030, Rd(cc, 0x8030) | 1u);
    Wr(cc, 0x1078, Rd(cc, 0x1078) | 1u);
    KeStallExecutionProcessor(200);
    P("P_clk_1064", Rd(cc, 0x1064));
    P("P_clk_802C", Rd(cc, 0x802C));
    P("P_clk_8030", Rd(cc, 0x8030));
    P("P_clk_1078", Rd(cc, 0x1078));

    /* r2: the one clock block we never tried.  RBBM's AHB may be fed from the
     * "control block" branch (0x1170, BRANCH_HALT = software-enableable) and/or
     * hub_cx_int (0x1204, also BRANCH_HALT).  0x1078/0x107C/0x1088/0x108C are
     * HALT_VOTED and ignore software, but these two are not. */
    P("P_cb_1170_b", Rd(cc, 0x1170));
    P("P_hub_1204_b", Rd(cc, 0x1204));
    Wr(cc, 0x1170, Rd(cc, 0x1170) | 1u);
    Wr(cc, 0x1204, Rd(cc, 0x1204) | 1u);
    KeStallExecutionProcessor(2000);
    P("P_cb_1170_a", Rd(cc, 0x1170));
    P("P_hub_1204_a", Rd(cc, 0x1204));

    /* Watch RBBM.  A zero read is "not there yet"; anything else is the GPU
     * answering, which is the whole point of the round. */
    for (beat = 1; beat <= 50; beat++)
    {
        PHYSICAL_ADDRESS pg;
        PVOID gfx;
        ULONG hw;

        P("P_beat", beat);          /* r23: death-time marker, flushed every 2 s */

        /* r3: polling RBBM is OFF (ODIN_POLL=0).  r2 died at 90-100 s with no
         * qcdx involved and no bugcheck -- the only thing happening then was
         * our own RBBM read every 2 s.  r1 already showed one GPU window can
         * hard-reset the SoC on a single read, so test whether RBBM does the
         * same once the display stack has claimed the device. */
        /* g34: the interesting window is *after* PnP StartDevice (~55 s), where
         * PEP's device power transition would vote CX.  Sample the domains
         * again at 60 s and 90 s instead of only at 5 s. */
        if (beat == 30)
        {
            P("P_cx_60", Rd(cc, 0x106C));
            P("P_hw_60", Rd(cc, 0x1540));
            P("P_gx_60", Rd(cc, 0x100C));
            P("P_ahb_60", Rd(cc, 0x1078));
            /* g38: is the GPU core held in RESET while qcdx starts?  0x1008 bit0=1
             * asserts GX reset; a driver normally asserts it, loads ucode, then
             * deasserts.  We logged it only at 5 s so far. */
            P("P_bcr1008_60", Rd(cc, 0x1008));
            P("P_bcr1000_60", Rd(cc, 0x1000));
            P("P_bcr1068_60", Rd(cc, 0x1068));
            P("P_bcr10A0_60", Rd(cc, 0x10A0));
            P("P_cfgGX_60", Rd(cc, 0x1010));
            P("P_clk1098_60", Rd(cc, 0x1098));

#if ODIN_RETRY

            /* g35: CX is now genuinely ON (0x1540 bit31=1), so retry the AHB
             * chain.  0x1078's parent is gpu_cc_hub_ahb_div_clk_src <- 0x11C0 <-
             * gpu_cc_hub_clk_src <- 0x117C <- gpu_cc_hub_aon_clk 0x1178.  The
             * early (5 s) writes were dropped because CX was still collapsed. */
            P("P_hub_1178_0", Rd(cc, 0x1178));
            P("P_hub_117C", Rd(cc, 0x117C));
            P("P_div_11C0", Rd(cc, 0x11C0));
            Wr(cc, 0x1178, Rd(cc, 0x1178) | 1u);
            KeStallExecutionProcessor(2000);
            P("P_hub_1178_1", Rd(cc, 0x1178));
            Wr(cc, 0x1078, Rd(cc, 0x1078) | 1u);
            KeStallExecutionProcessor(2000);
            P("P_ahb_retry", Rd(cc, 0x1078));
            Wr(cc, 0x107C, Rd(cc, 0x107C) | 1u);
            Wr(cc, 0x1088, Rd(cc, 0x1088) | 1u);
            Wr(cc, 0x108C, Rd(cc, 0x108C) | 1u);
            KeStallExecutionProcessor(2000);
            P("P_crc_retry", Rd(cc, 0x107C));
            P("P_apb_retry", Rd(cc, 0x1088));
            P("P_snoc_retry", Rd(cc, 0x108C));
#endif
        }
        if (beat == 45)
        {
            P("P_cx_90", Rd(cc, 0x106C));
            P("P_hw_90", Rd(cc, 0x1540));
            P("P_gx_90", Rd(cc, 0x100C));
            P("P_ahb_90", Rd(cc, 0x1078));
            P("P_bcr1008_90", Rd(cc, 0x1008));
            P("P_bcr1000_90", Rd(cc, 0x1000));
            P("P_bcr1068_90", Rd(cc, 0x1068));
            P("P_bcr10A0_90", Rd(cc, 0x10A0));
            P("P_cfgGX_90", Rd(cc, 0x1010));
        }
#if ODIN_RBBM_BEAT
        /* r23: fine-grained sampling.  r22 showed the vendor stack bugchecks the
         * box before the 20 s sample, so the same register is read at 12/16/18/
         * 30/40/60/90 s and the beat itself is logged every 2 s: the last P_beat
         * is the crash second (the log is flushed on every beat). */
        if (beat == 6 || beat == 8 || beat == 9 || beat == 10 || beat == 15 ||
            beat == 20 || beat == 30 || beat == 45)
        {
            SampleRbbm(beat);
        }
#endif
        if (ODIN_POLL)
        {
        pg.QuadPart = GFX_PHYS;
        gfx = MmMapIoSpace(pg, GFX_SIZE, MmNonCached);
        if (gfx)
        {
            hw = Rd(gfx, 0x0000);
            if (beat == 3)
            {
                P("P_rbbm_p4", Rd(gfx, 0x0004));
                P("P_rbbm_p100", Rd(gfx, 0x0100));
                P("P_rbbm_p800", Rd(gfx, 0x0800));
            }
            if (hw != 0)
            {
                P("P_rbbm_at_s", beat * 2);
                P("P_rbbm_hw", hw);
                P("P_rbbm_id", Rd(gfx, 0x0004));
                P("P_rbbm_st", Rd(gfx, 0x0008));
            }
            MmUnmapIoSpace(gfx, GFX_SIZE);
        }
        }

        if (beat == 50 && ODIN_POLL)
        {
            P("P_rbbm_never", 1);
        }
        Flush();                        /* incremental: survives a hard reset */
        d.QuadPart = -20000000LL;       /* 2 s */
        SpinMs(2000);                   /* r19: 2 s, no scheduler needed */
    }

    MmUnmapIoSpace(cc, GPUCC_SIZE);
    P("P_done", 1);
#if ODIN_FLUSH
    Flush();
#endif
    PsTerminateSystemThread(STATUS_SUCCESS);
}

static VOID
ReturnThread(_In_ PVOID ctx)
{
    LARGE_INTEGER d;
    ULONG secs = (ULONG)(ULONG_PTR)ctx;
    ULONGLONG t0, dt;

    t0 = KeQueryInterruptTime();
    SpinMs(secs * 1000);
    dt = KeQueryInterruptTime() - t0;
    P("P_upret", UpSec());
    /* did the delay really sleep?  KeDelayExecutionThread is not reliable in the
     * early boot phase; a waitms far below secs*1000 means it returned at once
     * and every earlier "no log" round did all its work before the volume was up. */
    P("P_waitms", (ULONG)(dt / 10000ULL));
    P("P_stA", (ULONG)g_StA);
    P("P_stB", (ULONG)g_StB);
    P("P_tryA", g_TryA);
    P("P_tryB", g_TryB);
    P("P_loglen", g_LogLen);
    P("P_logstarted", g_LogStarted ? 1 : 0);
    P("P_return", secs);
    Flush();
    /* Dump channel: the same values also ride in the bugcheck parameters so a
     * minidump alone is enough if the file write failed again. */
    KeBugCheckEx(0xDEAD0002, secs, (ULONG_PTR)(ULONG)g_StA, (ULONG_PTR)(ULONG)g_StB,
                 (ULONG_PTR)g_LogLen);
}

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    HANDLE th = NULL;
    NTSTATUS st;

    UNREFERENCED_PARAMETER(DriverObject);
    UNREFERENCED_PARAMETER(RegistryPath);

#if ODIN_SELFTEST
    KeBugCheckEx(0xDEAD0005, 0x5E1F, 0, 0, 0);
#endif

    /* g34: 105 s.  100 s poll loop (samples at 60/90 s), so this only fires
     * if we are still alive; keeps a round under ~3 min. */
    if (NT_SUCCESS(PsCreateSystemThread(&th, THREAD_ALL_ACCESS, NULL, NULL, NULL,
                                        ReturnThread, (PVOID)(ULONG_PTR)ODIN_RETURN_SECS)))
    {
        ZwClose(th);
    }
    st = PsCreateSystemThread(&th, THREAD_ALL_ACCESS, NULL, NULL, NULL, PrimerThread, NULL);
    P("P_entry", (ULONG)st);
    P("P_upentry", UpSec());
    if (NT_SUCCESS(st))
    {
        ZwClose(th);
    }
    return STATUS_SUCCESS;
}
