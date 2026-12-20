// Odin GPU bring-up, step C1: the "power ladder" probe.
//
// Why this exists: `\_SB.GPU0` has _HID/_CRS/RESI but *no* _PS0/_PR0/_PR3/_DSM,
// so neither ACPI nor Windows ever powers the GPU. Reading 0x03D00000 (GFX_REGS)
// while the GX domain is collapsed is a bus error -> whole-SoC hard reset
// (that is what killed the two P1 boots).  The ladder therefore walks outward
// from blocks that are known to be alive:
//
//   (0) MDSS 0x0AE00000 is already proven: OdinBacklightInit() maps it and the
//       panel lights up, so the "our mapping works" step is already answered.
//   (1) GPU_CC 0x03D90000 -- clock/GDSC controller in the CX domain.  Reading
//       GDSCR tells us whether CX / GX are on *without* touching the GPU core.
//   (2) only when GDSCR says GX is powered do we touch GFX_REGS 0x03D00000.
//
// Every step is logged with OdinTrack (FILE_WRITE_THROUGH), and the one-shot
// registry switch is cleared *before* the probe runs, so a hard reset leaves
// exactly the last step that executed and cannot loop.
//
// AutoReturn: the startup-folder watchdog never runs (nobody logs on), which is
// why p0/p1/p3 needed a manual power cycle.  A driver-side thread that bugchecks
// after N seconds is the only reliable "come back to TWRP by yourself" switch:
// CrashControl\AutoReboot is already 1 and CrashDumpEnabled is 0.
#include "BDD.hxx"

extern VOID OdinTrack(_In_z_ const WCHAR* Name, _In_ ULONG Value);
extern VOID OdinPepProbe(VOID);   // odin_pep.cxx -- read-only PEP look
extern VOID OdinPepCall(VOID);    // odin_pep.cxx -- register the GPU DEVICE blobs

#define ODIN_GPUCC_PHYS  0x03D90000ULL
#define ODIN_GPUCC_SIZE  0x9000
#define ODIN_GFX_PHYS    0x03D00000ULL
#define ODIN_GFX_SIZE    0x1000

// GDSCR layout (drivers/clk/qcom/gdsc.c): bit0 = SW_COLLAPSE (1 = request
// power down, 0 = request power up), bit31 = PWR_ON status, bits 12..23 are the
// CLK_DIS / EN_FEW / EN_REST wait counters.
#define ODIN_GPUCC_HWREV     0x0000
#define ODIN_GPUCC_CX_GDSCR  0x1004
#define ODIN_GPUCC_GX_GDSCR  0x100C
#define ODIN_GPUCC_GX_CLAMP  0x1014

// Read one DWORD out of Services\QCDX\Parameters (0 when missing).
static ULONG
OdinParamDword(_In_z_ const WCHAR* Name)
{
    UNICODE_STRING KeyName;
    OBJECT_ATTRIBUTES Attr;
    HANDLE hKey = NULL;
    UNICODE_STRING ValName;
    ULONG flag = 0;

    RtlInitUnicodeString(&KeyName,
        L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\QCDX\\Parameters");
    InitializeObjectAttributes(&Attr,
                               &KeyName,
                               OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE,
                               NULL,
                               NULL);

    if (!NT_SUCCESS(ZwOpenKey(&hKey, KEY_READ, &Attr)))
    {
        return 0;
    }

    UCHAR buf[sizeof(KEY_VALUE_PARTIAL_INFORMATION) + sizeof(ULONG)];
    ULONG len = 0;
    RtlZeroMemory(buf, sizeof(buf));
    RtlInitUnicodeString(&ValName, Name);
    if (NT_SUCCESS(ZwQueryValueKey(hKey, &ValName, KeyValuePartialInformation,
                                   buf, sizeof(buf), &len)))
    {
        KEY_VALUE_PARTIAL_INFORMATION* info = (KEY_VALUE_PARTIAL_INFORMATION*)buf;
        if (info->Type == REG_DWORD && info->DataLength >= sizeof(ULONG))
        {
            flag = *(ULONG*)info->Data;
        }
    }
    ZwClose(hKey);
    return flag;
}

// Read + clear a one-shot DWORD (so a reset cannot retry forever).
static ULONG
OdinTakeDword(_In_z_ const WCHAR* Name)
{
    UNICODE_STRING KeyName;
    OBJECT_ATTRIBUTES Attr;
    HANDLE hKey = NULL;
    UNICODE_STRING ValName;
    ULONG flag = 0;

    RtlInitUnicodeString(&KeyName,
        L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\QCDX\\Parameters");
    InitializeObjectAttributes(&Attr,
                               &KeyName,
                               OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE,
                               NULL,
                               NULL);

    if (!NT_SUCCESS(ZwOpenKey(&hKey, KEY_READ | KEY_SET_VALUE, &Attr)))
    {
        return 0;
    }

    UCHAR buf[sizeof(KEY_VALUE_PARTIAL_INFORMATION) + sizeof(ULONG)];
    ULONG len = 0;
    RtlZeroMemory(buf, sizeof(buf));
    RtlInitUnicodeString(&ValName, Name);
    if (NT_SUCCESS(ZwQueryValueKey(hKey, &ValName, KeyValuePartialInformation,
                                   buf, sizeof(buf), &len)))
    {
        KEY_VALUE_PARTIAL_INFORMATION* info = (KEY_VALUE_PARTIAL_INFORMATION*)buf;
        if (info->Type == REG_DWORD && info->DataLength >= sizeof(ULONG))
        {
            flag = *(ULONG*)info->Data;
        }
    }

    if (flag != 0)
    {
        ULONG zero = 0;
        ZwSetValueKey(hKey, &ValName, 0, REG_DWORD, &zero, sizeof(zero));
        ZwFlushKey(hKey);
    }
    ZwClose(hKey);
    return flag;
}

// The probe configuration lives in a plain file on the volume, NOT in the
// registry: pushing a hivexsh-rewritten SYSTEM hive kills the boot at registry
// load (both P1 rounds and C1a died at 45-50 s with the hive byte-identical
// afterwards, i.e. Windows never even opened it).  A file needs no hive edit.
static UCHAR  g_OdinCfg[2048];
static ULONG  g_OdinCfgLen = 0;
static BOOLEAN g_OdinCfgTried = FALSE;

static VOID
OdinCfgLoad(VOID)
{
    HANDLE hFile = NULL;
    OBJECT_ATTRIBUTES Attr;
    UNICODE_STRING FilePath;
    IO_STATUS_BLOCK Iosb;

    if (g_OdinCfgTried)
    {
        return;
    }
    g_OdinCfgTried = TRUE;

    RtlInitUnicodeString(&FilePath, L"\\SystemRoot\\mesa\\odincfg.txt");
    InitializeObjectAttributes(&Attr,
                               &FilePath,
                               OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE,
                               NULL,
                               NULL);
    if (!NT_SUCCESS(ZwCreateFile(&hFile,
                                 FILE_READ_DATA | SYNCHRONIZE,
                                 &Attr,
                                 &Iosb,
                                 NULL,
                                 FILE_ATTRIBUTE_NORMAL,
                                 FILE_SHARE_READ | FILE_SHARE_WRITE,
                                 FILE_OPEN,
                                 FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE,
                                 NULL,
                                 0)))
    {
        return;
    }
    RtlZeroMemory(g_OdinCfg, sizeof(g_OdinCfg));
    ULONG len = 0;
    if (NT_SUCCESS(ZwReadFile(hFile, NULL, NULL, NULL, &Iosb, g_OdinCfg,
                              sizeof(g_OdinCfg) - 1, NULL, NULL)))
    {
        len = (ULONG)Iosb.Information;
    }
    ZwClose(hFile);
    g_OdinCfgLen = (len < sizeof(g_OdinCfg)) ? len : (ULONG)sizeof(g_OdinCfg) - 1;
}

// "name=123" -> 123 (def when the key is absent).
extern "C" ULONG
OdinCfgDword(_In_z_ const char* Name, _In_ ULONG Def)
{
    OdinCfgLoad();
    ULONG nlen = 0;
    while (Name[nlen] != 0)
    {
        nlen++;
    }
    for (ULONG i = 0; i + nlen < g_OdinCfgLen; i++)
    {
        BOOLEAN hit = TRUE;
        for (ULONG k = 0; k < nlen; k++)
        {
            if (g_OdinCfg[i + k] != (UCHAR)Name[k])
            {
                hit = FALSE;
                break;
            }
        }
        if (!hit || g_OdinCfg[i + nlen] != '=')
        {
            continue;
        }
        ULONG v = 0;
        BOOLEAN any = FALSE;
        for (ULONG j = i + nlen + 1; j < g_OdinCfgLen; j++)
        {
            UCHAR c = g_OdinCfg[j];
            if (c < '0' || c > '9')
            {
                break;
            }
            v = v * 10 + (ULONG)(c - '0');
            any = TRUE;
        }
        if (any)
        {
            return v;
        }
    }
    return Def;
}

static VOID
OdinAutoReturnThread(_In_ PVOID Context)
{
    LARGE_INTEGER delay;
    ULONG secs = (ULONG)(ULONG_PTR)Context;

    delay.QuadPart = -((LONGLONG)secs * 10000000LL);
    KeDelayExecutionThread(KernelMode, FALSE, &delay);

    // Mark the log so a post-mortem can tell "our timer" from "something else".
    OdinTrack(L"AR_Fire", secs);

    // Bugcheck, not shutdown: AutoReboot=1 sends us straight back to TWRP
    // without touching the file system.
    KeBugCheckEx(0xDEAD0002, secs, 0, 0, 0);
}

// Heartbeat: one line every 30 s.  The log is the only reliable clock on this
// machine (the Windows RTC drifts), so this is how we find out *when* a hang or
// an unexplained reset happens.
static VOID
OdinHeartbeatThread(_In_ PVOID Context)
{
    LARGE_INTEGER delay;
    UNREFERENCED_PARAMETER(Context);

    for (ULONG beat = 1; beat <= 80; beat++)
    {
        delay.QuadPart = -150000000LL;   // 15 s
        KeDelayExecutionThread(KernelMode, FALSE, &delay);
        OdinTrack(L"HB", beat);
    }
    PsTerminateSystemThread(STATUS_SUCCESS);
}

// Fast return: once the probe has finished (and every line is already on
// disk), waiting the full safety window is pure dead time.  `postret` reboots a
// few seconds after the last read, so a round costs ~3 min of boot + ~10 s.
static VOID
OdinPostArm(VOID)
{
    ULONG secs = OdinCfgDword("postret", 0);
    if (secs != 0 && secs < 600)
    {
        HANDLE th = NULL;
        OdinTrack(L"GL_PostArm", secs);
        if (NT_SUCCESS(PsCreateSystemThread(&th, THREAD_ALL_ACCESS, NULL, NULL, NULL,
                                            OdinAutoReturnThread, (PVOID)(ULONG_PTR)secs)))
        {
            ZwClose(th);
        }
    }
}

static ULONG
OdinRd(_In_ PVOID Base, _In_ ULONG Offset)
{
    return *(volatile ULONG*)((PUCHAR)Base + Offset);
}

static VOID
OdinWr(_In_ PVOID Base, _In_ ULONG Offset, _In_ ULONG Value)
{
    *(volatile ULONG*)((PUCHAR)Base + Offset) = Value;
}

// Request power-on (clear SW_COLLAPSE) and read back the handshake result.
static VOID
OdinGdscOn(_In_ PVOID Cc, _In_ ULONG Off, _In_z_ const WCHAR* TagOn, _In_z_ const WCHAR* TagPoll)
{
    ULONG before = OdinRd(Cc, Off);
    OdinTrack(TagOn, before);

    if (before & 1u)          // only write when it is actually collapsed
    {
        ULONG v = before & ~1u;
        v &= ~(0xFu << 12);   // CLK_DIS_WAIT = 0 (fastest handshake)
        OdinWr(Cc, Off, v);
        KeStallExecutionProcessor(1000);
        OdinTrack(TagPoll, OdinRd(Cc, Off));
    }
}

extern "C" VOID
OdinGpuLadder(VOID)
{
    // Arm the return path first: it must survive whatever the ladder does.
    {
        ULONG secs = OdinCfgDword("autoreturn", OdinParamDword(L"AutoReturn"));
        OdinTrack(L"GL_AutoRet", secs);
        if (secs != 0 && secs < 3600)
        {
            HANDLE th = NULL;
            if (NT_SUCCESS(PsCreateSystemThread(&th, THREAD_ALL_ACCESS, NULL, NULL, NULL,
                                                OdinAutoReturnThread, (PVOID)(ULONG_PTR)secs)))
            {
                ZwClose(th);
            }
        }
    }

    {
        HANDLE th = NULL;
        if (NT_SUCCESS(PsCreateSystemThread(&th, THREAD_ALL_ACCESS, NULL, NULL, NULL,
                                            OdinHeartbeatThread, NULL)))
        {
            ZwClose(th);
        }
    }

    ULONG cfg = OdinCfgDword("ladder", OdinTakeDword(L"GpuLadder"));
    OdinTrack(L"GL_Cfg", cfg);
    if (cfg == 0)
    {
        return;
    }

    PHYSICAL_ADDRESS pa;
    pa.QuadPart = ODIN_GPUCC_PHYS;
    PVOID cc = MmMapIoSpaceEx(pa, ODIN_GPUCC_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
    if (cc == NULL)
    {
        OdinTrack(L"GL_MapCC", 0xE1);
        return;
    }
    OdinTrack(L"GL_MapCC", 1);

    // Each of these is a separate line on disk, so a reset names the culprit.
    OdinTrack(L"GL_CC_HWREV", OdinRd(cc, ODIN_GPUCC_HWREV));
    OdinTrack(L"GL_CX_GDSCR", OdinRd(cc, ODIN_GPUCC_CX_GDSCR));
    OdinTrack(L"GL_GX_GDSCR", OdinRd(cc, ODIN_GPUCC_GX_GDSCR));
    OdinTrack(L"GL_GX_CLAMP", OdinRd(cc, ODIN_GPUCC_GX_CLAMP));

    // ladder=7: the whole GPU_CC 0x1000 register group (64 dwords).  CX_GDSCR
    // reads 0 and RBBM reads 0 while the GX half answers, which points at a
    // missing CX clock/rail rather than a dead aperture; the survey is how the
    // clock branch (CBCR, bit0 CLK_ENABLE + ACK bit) gets identified without
    // guessing an offset.
    if (cfg == 7)
    {
        for (ULONG i = 0; i < 64; i++)
        {
            WCHAR tag[16];
            RtlStringCchPrintfW(tag, 16, L"GL_C%02u", i);
            OdinTrack(tag, OdinRd(cc, 0x1000 + i * 4));
        }
    }

    // ladder=6: register-file survey (read-only).  HWREV/CX_GDSCR came back 0
    // while GX_GDSCR/GX_CLAMP looked sane, so dump two windows to find out
    // whether the block answers at all or only part of it is clocked.
    if (cfg == 6)
    {
        for (ULONG i = 0; i < 8; i++)
        {
            WCHAR tag[16];
            RtlStringCchPrintfW(tag, 16, L"GL_R%02u", i);
            OdinTrack(tag, OdinRd(cc, i * 4));
        }
        for (ULONG i = 0; i < 8; i++)
        {
            WCHAR tag[16];
            RtlStringCchPrintfW(tag, 16, L"GL_W%02u", i);
            OdinTrack(tag, OdinRd(cc, 0x1000 + i * 4));
        }
    }

    MmUnmapIoSpace(cc, ODIN_GPUCC_SIZE);
    OdinTrack(L"GL_CC_Unmapped", 1);

    if (cfg < 2)
    {
        OdinTrack(L"GL_Done", 1);
        return;
    }

    // ladder=8: the 0x1000 survey (c2a) shows *two* GDSCR/clamp triplets, not
    // one: 0x100C + clamps 0x1010/0x1014 and 0x106C + clamps 0x1070/0x1074,
    // both reading the collapsed pattern 0x00222001.  So the earlier
    // "CX=0x1004 / GX=0x100C" table was a 笔误: c1c powered the *first*
    // domain only, which is why 0x03D00000 became readable while RBBM still
    // read 0.  This step powers 0x100C (proven safe in c1c) and then 0x106C,
    // and only touches the GFX window if a domain reports PWR_ON.
    if (cfg == 8)
    {
        PHYSICAL_ADDRESS p4;
        p4.QuadPart = ODIN_GPUCC_PHYS;
        PVOID c4 = MmMapIoSpaceEx(p4, ODIN_GPUCC_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
        if (c4 == NULL)
        {
            OdinTrack(L"GL_D_Map", 0xE1);
            OdinPostArm();
            return;
        }
        OdinTrack(L"GL_D_A0", OdinRd(c4, 0x100C));
        OdinTrack(L"GL_D_B0", OdinRd(c4, 0x106C));

        OdinGdscOn(c4, 0x100C, L"GL_D_A1", L"GL_D_A2");
        OdinTrack(L"GL_D_A3", OdinRd(c4, 0x100C));

        OdinGdscOn(c4, 0x106C, L"GL_D_B1", L"GL_D_B2");
        OdinTrack(L"GL_D_B3", OdinRd(c4, 0x106C));

        OdinTrack(L"GL_D_CL1", OdinRd(c4, 0x1010));
        OdinTrack(L"GL_D_CL2", OdinRd(c4, 0x1070));
        ULONG after = OdinRd(c4, 0x100C) | OdinRd(c4, 0x106C);
        MmUnmapIoSpace(c4, ODIN_GPUCC_SIZE);

        if (after & 0x80000000u)
        {
            PHYSICAL_ADDRESS p5;
            p5.QuadPart = ODIN_GFX_PHYS;
            PVOID g5 = MmMapIoSpaceEx(p5, ODIN_GFX_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
            if (g5 != NULL)
            {
                OdinTrack(L"GL_D_RBBM_HW", OdinRd(g5, 0x0000));
                OdinTrack(L"GL_D_RBBM_ID", OdinRd(g5, 0x0004));
                OdinTrack(L"GL_D_RBBM_ST", OdinRd(g5, 0x0008));
                MmUnmapIoSpace(g5, ODIN_GFX_SIZE);
            }
        }
        OdinTrack(L"GL_Done", 8);
        OdinPostArm();
        return;
    }

    // Power-up path (cfg 3..5 only).  Deliberately one domain per round: a
    // stale GDSC handshake is the classic way to wedge the interconnect.
    // NOTE: this used to be `cfg >= 3`, which silently made ladder=6 perform
    // the writes too -- that was a 笔误, and it is why c1c read RBBM without a
    // hard reset.  ladder=7 must stay write-free or its result is meaningless.
    if (cfg == 3 || cfg == 4 || cfg == 5)
    {
        PHYSICAL_ADDRESS p2;
        p2.QuadPart = ODIN_GPUCC_PHYS;
        PVOID cc2 = MmMapIoSpaceEx(p2, ODIN_GPUCC_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
        if (cc2 == NULL)
        {
            OdinTrack(L"GL_MapCC2", 0xE1);
            return;
        }
        OdinGdscOn(cc2, ODIN_GPUCC_CX_GDSCR, L"GL_CX_In", L"GL_CX_Out");
        if (cfg == 4 || cfg == 5)
        {
            OdinGdscOn(cc2, ODIN_GPUCC_GX_GDSCR, L"GL_GX_In", L"GL_GX_Out");
        }
        MmUnmapIoSpace(cc2, ODIN_GPUCC_SIZE);
    }

    // ladder=7: ask the PEP what it knows about the GPU.  Read-only: no
    // interface function is called, only its address is recorded so the exact
    // RVA can be disassembled offline (calling it with guessed arguments is
    // what took the box down in g15).
    if (cfg == 7)
    {
        OdinPepProbe();

        PHYSICAL_ADDRESS p3;
        p3.QuadPart = ODIN_GPUCC_PHYS;
        PVOID cc3 = MmMapIoSpaceEx(p3, ODIN_GPUCC_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
        if (cc3 != NULL)
        {
            OdinTrack(L"PE_GX_After", OdinRd(cc3, ODIN_GPUCC_GX_GDSCR));
            OdinTrack(L"PE_CX_After", OdinRd(cc3, ODIN_GPUCC_CX_GDSCR));
            MmUnmapIoSpace(cc3, ODIN_GPUCC_SIZE);
        }
        OdinTrack(L"GL_Done", 7);
        OdinPostArm();
        return;
    }

    // ladder=13: which clock branches actually accept an enable?
    //
    // c2e ruled out the two upstream suspects: gcc_gpu_cfg_ahb_clk (0x71004)
    // was already 1, and the gcc_gpu_gpll0_clk_src vote (0x52000 BIT15) we set
    // did stick.  0x1078 still refuses to latch.  Rather than burn a round per
    // guess, walk every *branch* (never a reset) listed in gpucc-sm8350.c and
    // log before/after for each -- the ones that latch and the one that does
    // not narrows the problem to a single sub-block in one pass.
    if (cfg == 13)
    {
        static const ULONG offs[17] = {
            0x1058, 0x105C, 0x1064, 0x1078, 0x107C, 0x1080, 0x1084, 0x1088,
            0x108C, 0x1090, 0x1094, 0x1098, 0x109C, 0x1170, 0x1204, 0x802C, 0x8030,
        };
        PHYSICAL_ADDRESS pF;
        pF.QuadPart = ODIN_GPUCC_PHYS;
        PVOID cF = MmMapIoSpaceEx(pF, ODIN_GPUCC_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
        if (cF == NULL)
        {
            OdinTrack(L"GL_I_Map", 0xE1);
            OdinPostArm();
            return;
        }

        OdinGdscOn(cF, 0x106C, L"GL_I_B1", L"GL_I_B2");
        OdinGdscOn(cF, 0x100C, L"GL_I_A1", L"GL_I_A2");
        OdinWr(cF, 0x1008, OdinRd(cF, 0x1008) & ~1u);
        OdinTrack(L"GL_I_BCR", OdinRd(cF, 0x1008));

        for (ULONG i = 0; i < 17; i++)
        {
            WCHAR tag[16];
            ULONG before = OdinRd(cF, offs[i]);
            OdinWr(cF, offs[i], before | 1u);
            KeStallExecutionProcessor(200);
            ULONG after = OdinRd(cF, offs[i]);
            RtlStringCchPrintfW(tag, 16, L"GL_I%03Xb", (offs[i] >> 4) & 0xFFF);
            OdinTrack(tag, before);
            RtlStringCchPrintfW(tag, 16, L"GL_I%03Xa", (offs[i] >> 4) & 0xFFF);
            OdinTrack(tag, after);
        }
        MmUnmapIoSpace(cF, ODIN_GPUCC_SIZE);

        PHYSICAL_ADDRESS pG;
        pG.QuadPart = ODIN_GFX_PHYS;
        PVOID gG = MmMapIoSpaceEx(pG, ODIN_GFX_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
        if (gG != NULL)
        {
            OdinTrack(L"GL_I_RBBM_HW", OdinRd(gG, 0x0000));
            OdinTrack(L"GL_I_RBBM_ID", OdinRd(gG, 0x0004));
            OdinTrack(L"GL_I_RBBM_ST", OdinRd(gG, 0x0008));
            MmUnmapIoSpace(gG, ODIN_GFX_SIZE);
        }
        OdinTrack(L"GL_Done", 13);
        OdinPostArm();
        return;
    }

    // ladder=12: upstream of GPUCC -- GCC.
    //
    // c2d2 proved the reset write takes effect (0x1008: 1 -> 0) while every
    // clock enable in GPUCC stayed 0.  A branch cannot run without its parent,
    // and gpu_cc_ahb_clk's parent is gcc_gpu_cfg_ahb_clk, a *GCC* branch
    // (gcc-sm8350.c, offset 0x71004 -- one of the "critical" CBCRs Linux never
    // gates).  Windows owns GCC, so that bit may well be off.  Also vote
    // gcc_gpu_gpll0_clk_src (0x52000, BIT(15)) which the GMU/gfx3d sources need.
    if (cfg == 12)
    {
        PHYSICAL_ADDRESS pB;
        pB.QuadPart = 0x00100000ULL + 0x71000ULL;
        PVOID gccA = MmMapIoSpaceEx(pB, 0x1000, PAGE_READWRITE | PAGE_NOCACHE);
        PHYSICAL_ADDRESS pC;
        pC.QuadPart = 0x00100000ULL + 0x52000ULL;
        PVOID gccB = MmMapIoSpaceEx(pC, 0x1000, PAGE_READWRITE | PAGE_NOCACHE);
        if (gccA == NULL || gccB == NULL)
        {
            OdinTrack(L"GL_G_MapGCC", 0xE1);
            if (gccA) MmUnmapIoSpace(gccA, 0x1000);
            if (gccB) MmUnmapIoSpace(gccB, 0x1000);
            OdinPostArm();
            return;
        }

        OdinTrack(L"GL_G_CFGAHB0", OdinRd(gccA, 0x004));      // 0x71004
        OdinWr(gccA, 0x004, OdinRd(gccA, 0x004) | 1u);
        KeStallExecutionProcessor(500);
        OdinTrack(L"GL_G_CFGAHB1", OdinRd(gccA, 0x004));

        OdinTrack(L"GL_G_GPLL0_0", OdinRd(gccB, 0x000));      // 0x52000
        OdinWr(gccB, 0x000, OdinRd(gccB, 0x000) | (1u << 15));
        KeStallExecutionProcessor(500);
        OdinTrack(L"GL_G_GPLL0_1", OdinRd(gccB, 0x000));

        MmUnmapIoSpace(gccA, 0x1000);
        MmUnmapIoSpace(gccB, 0x1000);

        PHYSICAL_ADDRESS pD;
        pD.QuadPart = ODIN_GPUCC_PHYS;
        PVOID cB = MmMapIoSpaceEx(pD, ODIN_GPUCC_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
        if (cB != NULL)
        {
            OdinGdscOn(cB, 0x106C, L"GL_G_B1", L"GL_G_B2");
            OdinGdscOn(cB, 0x100C, L"GL_G_A1", L"GL_G_A2");
            OdinWr(cB, 0x1008, OdinRd(cB, 0x1008) & ~1u);
            OdinTrack(L"GL_G_BCR1", OdinRd(cB, 0x1008));

            OdinTrack(L"GL_G_AHB0", OdinRd(cB, 0x1078));
            OdinWr(cB, 0x1078, OdinRd(cB, 0x1078) | 1u);
            KeStallExecutionProcessor(1000);
            OdinTrack(L"GL_G_AHB1", OdinRd(cB, 0x1078));
            MmUnmapIoSpace(cB, ODIN_GPUCC_SIZE);
        }

        PHYSICAL_ADDRESS pE;
        pE.QuadPart = ODIN_GFX_PHYS;
        PVOID gE = MmMapIoSpaceEx(pE, ODIN_GFX_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
        if (gE != NULL)
        {
            OdinTrack(L"GL_G_RBBM_HW", OdinRd(gE, 0x0000));
            OdinTrack(L"GL_G_RBBM_ID", OdinRd(gE, 0x0004));
            OdinTrack(L"GL_G_RBBM_ST", OdinRd(gE, 0x0008));
            MmUnmapIoSpace(gE, ODIN_GFX_SIZE);
        }
        OdinTrack(L"GL_Done", 12);
        OdinPostArm();
        return;
    }

    // ladder=11: the reset line.
    //
    // c2c powered both domains, but every clock-enable write in the CX block
    // (0x1078/0x107C/0x1088/0x108C) read back 0 -- the writes simply did not
    // stick.  The c2a survey has the reason: 0x1008 = GPU_CC_GX_BCR reads 1.
    // In qcom_reset_map semantics BIT(0)=1 *asserts* reset, so the GX block has
    // been held in reset the whole time; nothing inside it can be clocked or
    // read.  (XO_BCR 0x1000, CX_BCR 0x1068 and GFX3D_AON_BCR 0x10a0 all read 0,
    // i.e. already deasserted -- GX is the only one asserted.)
    //
    // So: power CX then GX, deassert 0x1008, then enable gpu_cc_ahb_clk again.
    if (cfg == 11)
    {
        PHYSICAL_ADDRESS p9;
        p9.QuadPart = ODIN_GPUCC_PHYS;
        PVOID c9 = MmMapIoSpaceEx(p9, ODIN_GPUCC_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
        if (c9 == NULL)
        {
            OdinTrack(L"GL_F_Map", 0xE1);
            OdinPostArm();
            return;
        }

        OdinGdscOn(c9, 0x106C, L"GL_F_B1", L"GL_F_B2");   // CX first
        OdinGdscOn(c9, 0x100C, L"GL_F_A1", L"GL_F_A2");   // then GX

        OdinTrack(L"GL_F_BCR0", OdinRd(c9, 0x1008));
        OdinWr(c9, 0x1008, OdinRd(c9, 0x1008) & ~1u);      // deassert GX reset
        KeStallExecutionProcessor(500);
        OdinTrack(L"GL_F_BCR1", OdinRd(c9, 0x1008));

        OdinTrack(L"GL_F_AHB0", OdinRd(c9, 0x1078));
        OdinWr(c9, 0x1078, OdinRd(c9, 0x1078) | 1u);
        KeStallExecutionProcessor(1000);
        OdinTrack(L"GL_F_AHB1", OdinRd(c9, 0x1078));

        OdinWr(c9, 0x107C, OdinRd(c9, 0x107C) | 1u);
        OdinTrack(L"GL_F_CRC1", OdinRd(c9, 0x107C));
        OdinWr(c9, 0x10A0, OdinRd(c9, 0x10A0) & ~1u);      // GFX3D_AON_BCR
        OdinTrack(L"GL_F_AON1", OdinRd(c9, 0x10A0));
        MmUnmapIoSpace(c9, ODIN_GPUCC_SIZE);

        PHYSICAL_ADDRESS pA;
        pA.QuadPart = ODIN_GFX_PHYS;
        PVOID gA = MmMapIoSpaceEx(pA, ODIN_GFX_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
        if (gA != NULL)
        {
            OdinTrack(L"GL_F_RBBM_HW", OdinRd(gA, 0x0000));
            OdinTrack(L"GL_F_RBBM_ID", OdinRd(gA, 0x0004));
            OdinTrack(L"GL_F_RBBM_ST", OdinRd(gA, 0x0008));
            OdinTrack(L"GL_F_RBBM_0C", OdinRd(gA, 0x000C));
            MmUnmapIoSpace(gA, ODIN_GFX_SIZE);
        }
        OdinTrack(L"GL_Done", 11);
        OdinPostArm();
        return;
    }

    // ladder=10: the last piece -- the register-interface clock.
    //
    // c2b powered both domains (0x100C = GX, 0x106C = CX; gpucc-sm8350.c is
    // explicit about which is which) and both read back PWR_ON, yet RBBM still
    // read 0.  The c2a survey explains it: 0x1078 (gpu_cc_ahb_clk, the clock the
    // GPU register file itself runs on) reads 0x00000000 -- the whole GFX
    // aperture is answering with an unclocked bus.  So: unclamp (gdsc.c writes 0
    // to clamp_io_ctrl = 0x1508, which we never did) and enable the AHB branch
    // plus the APB/SNOC ones, then look at RBBM again.
    if (cfg == 10)
    {
        PHYSICAL_ADDRESS p7;
        p7.QuadPart = ODIN_GPUCC_PHYS;
        PVOID c7 = MmMapIoSpaceEx(p7, ODIN_GPUCC_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
        if (c7 == NULL)
        {
            OdinTrack(L"GL_E_Map", 0xE1);
            OdinPostArm();
            return;
        }

        OdinGdscOn(c7, 0x100C, L"GL_E_A1", L"GL_E_A2");
        OdinGdscOn(c7, 0x106C, L"GL_E_B1", L"GL_E_B2");

        // Read-only look at the clamp/reset block before touching it.
        for (ULONG i = 0; i < 8; i++)
        {
            WCHAR tag[16];
            RtlStringCchPrintfW(tag, 16, L"GL_E_R%02u", i);
            OdinTrack(tag, OdinRd(c7, 0x1500 + i * 4));
        }

        OdinTrack(L"GL_E_CLP0", OdinRd(c7, 0x1508));
        OdinWr(c7, 0x1508, 0);          // gdsc_clamp(sc, false)
        KeStallExecutionProcessor(500);
        OdinTrack(L"GL_E_CLP1", OdinRd(c7, 0x1508));

        OdinTrack(L"GL_E_AHB0", OdinRd(c7, 0x1078));
        OdinWr(c7, 0x1078, OdinRd(c7, 0x1078) | 1u);
        KeStallExecutionProcessor(1000);
        OdinTrack(L"GL_E_AHB1", OdinRd(c7, 0x1078));

        OdinWr(c7, 0x107C, OdinRd(c7, 0x107C) | 1u);   // crc_ahb_clk
        OdinTrack(L"GL_E_CRC1", OdinRd(c7, 0x107C));
        OdinWr(c7, 0x1088, OdinRd(c7, 0x1088) | 1u);   // cx_apb_clk
        OdinTrack(L"GL_E_APB1", OdinRd(c7, 0x1088));
        OdinWr(c7, 0x108C, OdinRd(c7, 0x108C) | 1u);   // cx_snoc_dvm_clk
        OdinTrack(L"GL_E_SNOC1", OdinRd(c7, 0x108C));
        MmUnmapIoSpace(c7, ODIN_GPUCC_SIZE);

        PHYSICAL_ADDRESS p8;
        p8.QuadPart = ODIN_GFX_PHYS;
        PVOID g8 = MmMapIoSpaceEx(p8, ODIN_GFX_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
        if (g8 != NULL)
        {
            OdinTrack(L"GL_E_RBBM_HW", OdinRd(g8, 0x0000));
            OdinTrack(L"GL_E_RBBM_ID", OdinRd(g8, 0x0004));
            OdinTrack(L"GL_E_RBBM_ST", OdinRd(g8, 0x0008));
            OdinTrack(L"GL_E_RBBM_0C", OdinRd(g8, 0x000C));
            MmUnmapIoSpace(g8, ODIN_GFX_SIZE);
        }
        OdinTrack(L"GL_Done", 10);
        OdinPostArm();
        return;
    }

    // ladder=9: the PEP experiment -- register the 13 GPU DEVICE blobs.
    if (cfg == 9)
    {
        OdinPepCall();
        PHYSICAL_ADDRESS p6;
        p6.QuadPart = ODIN_GPUCC_PHYS;
        PVOID c6 = MmMapIoSpaceEx(p6, ODIN_GPUCC_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
        if (c6 != NULL)
        {
            OdinTrack(L"PE_GX_After", OdinRd(c6, 0x100C));
            OdinTrack(L"PE_GX2_After", OdinRd(c6, 0x106C));
            OdinTrack(L"PE_GDSHW", OdinRd(c6, 0x1540));
            OdinTrack(L"PE_CLAMP", OdinRd(c6, 0x1508));
            OdinTrack(L"PE_AHB", OdinRd(c6, 0x1078));
            MmUnmapIoSpace(c6, ODIN_GPUCC_SIZE);
        }
        OdinTrack(L"GL_Done", 9);
        OdinPostArm();
        return;
    }

    // GFX_REGS: only reachable once GX is powered (cfg >= 4).  Keeping the read
    // available at cfg == 2 is deliberate: it is the experiment that proves a
    // collapsed GX really is fatal on this machine.
    if (cfg >= 2 && cfg <= 6)
    {
        pa.QuadPart = ODIN_GFX_PHYS;
        PVOID gfx = MmMapIoSpaceEx(pa, ODIN_GFX_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
        if (gfx == NULL)
        {
            OdinTrack(L"GL_MapGFX", 0xE1);
            return;
        }
        OdinTrack(L"GL_MapGFX", 1);
        OdinTrack(L"GL_GFX_RBBM_HW", OdinRd(gfx, 0x0000));
        OdinTrack(L"GL_GFX_RBBM_ID", OdinRd(gfx, 0x0004));
        OdinTrack(L"GL_GFX_RBBM_ST", OdinRd(gfx, 0x0008));
        MmUnmapIoSpace(gfx, ODIN_GFX_SIZE);
    }

    OdinTrack(L"GL_Done", 2);
    OdinPostArm();
}
