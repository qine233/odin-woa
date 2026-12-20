// Xiaomi MIX 4 (odin / SM8350) MIPI DSI0 Backlight Control via TPG DMA FIFO
// Panel: qcom,mdss_dsi_k8_42_02_0a_dsc_cmd (AMOLED command mode, DSC)
//   - DSI0 controller: 0x0AE94000 (DSI 6G v2.5)
//   - Control type:    bl_ctrl_dcs (MIPI DCS 0x51 Set Display Brightness)
//   - Range:           0x0002 .. 0x0FFF (12-bit), big-endian (bl-inverted-dbv)
//   - Transport:       TPG DMA FIFO (pure MMIO, no DMA/SMMU required)
#include "BDD.hxx"

extern VOID OdinTrack(_In_z_ const WCHAR* Name, _In_ ULONG Value);
extern "C" ULONG OdinCfgDword(_In_z_ const char* Name, _In_ ULONG Def);
extern VOID OdinMark(_In_z_ const char* Tag);

#define ODIN_DSI0_PHYS_BASE                     0x0AE94000ULL
#define ODIN_DSI0_MMIO_SIZE                     0x1000U

#define DSI_HW_VERSION                          0x0000U
#define DSI_CTRL                                0x0004U
#define DSI_STATUS                              0x0008U
#define DSI_COMMAND_MODE_DMA_CTRL               0x003CU
#define DSI_DMA_CMD_LENGTH                      0x004CU
#define DSI_DMA_CMD_OFFSET                      0x0048U
#define DSI_DMA_FIFO_CTRL                       0x0050U
#define DSI_ACK_ERR_STATUS                       0x0068U
#define DSI_CMD_MODE_DMA_SW_TRIGGER             0x0090U
#define DSI_TEST_PATTERN_GEN_CTRL               0x015CU
#define DSI_TEST_PATTERN_GEN_CMD_DMA_INIT_VAL   0x017CU
#define DSI_TPG_DMA_FIFO_RESET                  0x01ECU
#define DSI_FIFO_STATUS                         0x000CU
#define DSI_INT_CTRL                            0x0110U
#define DSI_COMMAND_MODE_MDP_IDLE_CTRL          0x0194U
#define DSI_COMMAND_MODE_MDP_CTRL2              0x01B8U
#define DSI_TRIG_CTRL                           0x0084U
#define DSI_DMA_SCHEDULE_CTRL                   0x0100U
#define DSI_DMA_SCHEDULE_CTRL2                  0x0104U
#define ODIN_V_ACTIVE                           2400U
#define ODIN_TE_WINDOW_SIZE                     5U      /* TEARCHECK_WINDOW_SIZE */

/* SDE/DPU (SM8350, from live.dtb + sde_hw_intf.c / sde_hw_ctl.c)
 *   mdss_mdp  0x0AE00000  (len 0x84000)
 *   sde-off   0x1000            -> MDP_TOP
 *   ctl-off   0x16000           -> CTL_0  (CTL_TOP = +0x014)
 *   intf-off  0x35000           -> INTF_0
 */
#define ODIN_MDP_PHYS_BASE                      0x0AE00000ULL
#define ODIN_MDP_MMIO_SIZE                      0x84000U
#define ODIN_MDP_CTL0_OFF                       0x16000U
#define ODIN_MDP_INTF0_OFF                      0x35000U

#define INTF_TIMING_ENGINE_EN                   0x000U
#define INTF_CONFIG                             0x004U
#define INTF_FRAME_COUNT                        0x0ACU
#define INTF_LINE_COUNT                         0x0B0U
#define INTF_STATUS                             0x26CU
#define INTF_TEAR_TEAR_CHECK_EN                 0x284U
#define INTF_TEAR_OUT_LINE_COUNT                0x2ACU
#define INTF_TEAR_LINE_COUNT                    0x2B0U
#define CTL_TOP                                 0x014U

/* APSS watchdog (live.dtb: qcom,wdt@17c10000) */
#define ODIN_WDT_PHYS_BASE                      0x17C10000ULL
#define ODIN_WDT_MMIO_SIZE                      0x1000U
#define WDT_STATUS                              0x000U
#define WDT_RST                                 0x004U
#define WDT_EN                                  0x008U
#define WDT_BARK_TIME                           0x010U
#define WDT_BITE_TIME                           0x014U

#define ODIN_BL_SELFTEST                        0   /* 1 = single brightness write at driver start */
#define ODIN_BL_MIN_HW                          0x0018U
#define ODIN_BL_MAX_HW                          0x0FFFU

static volatile UCHAR* g_DsiBase = NULL;
static FAST_MUTEX      g_BlLock;
static BOOLEAN         g_BlLockInit = FALSE;
static UCHAR           g_CurrentBrightness = 50;
static LONG            g_SetLogCount = 0;
static LONG            g_SendLogCount = 0;
static ULONG           g_BlTest = 0;
static BOOLEAN         g_BlAuditReads = FALSE;   /* DSI reads can wedge the NoC - opt-in only */
static ULONG           g_DeadmanSec = 0;
static PVOID           g_DeadmanThread = NULL;   /* 0 = off, 1 = one test write at first present, 2 = expose to OS */
static KEVENT          g_LevelEvent;
static volatile LONG   g_PendingLevel = -1;   /* -1 = nothing pending */
static volatile LONG   g_WorkerUp = 0;
static PVOID           g_LevelThread = NULL;
static PVOID           g_CmdBuf = NULL;      // contiguous, non-cached DSI command buffer
static PHYSICAL_ADDRESS g_CmdBufPa = {0};

static __forceinline ULONG DsiRead(_In_ ULONG Offset)
{
    return READ_REGISTER_ULONG((volatile ULONG*)(g_DsiBase + Offset));
}

static __forceinline VOID DsiWrite(_In_ ULONG Offset, _In_ ULONG Value)
{
    WRITE_REGISTER_ULONG((volatile ULONG*)(g_DsiBase + Offset), Value);
}

static NTSTATUS OdinBacklightSendDcs51(_In_ ULONG Level12);
static VOID OdinMdpAudit(VOID);
static VOID OdinConsumeDeadmanReg(VOID);
static VOID OdinLateProbeStart(VOID);
static VOID OdinProbe6Init(VOID);
static VOID OdinProbe6Late(VOID);
static VOID OdinProbe7Dump(VOID);
static VOID OdinBacklightTxFromThread(_In_ ULONG Level12);
static VOID OdinProbe9Thread(_In_ PVOID Context);
static VOID OdinBacklightTxWindow(_In_ ULONG Level12);
static VOID OdinProbe10Thread(_In_ PVOID Context);
static VOID OdinBacklightTxAfterReset(_In_ ULONG Level12);
static VOID OdinProbe11Thread(_In_ PVOID Context);
static VOID OdinProbe12Thread(_In_ PVOID Context);
static VOID OdinProbe13Thread(_In_ PVOID Context);
static VOID OdinProbe14Thread(_In_ PVOID Context);
static VOID OdinProbe15Thread(_In_ PVOID Context);
static VOID OdinMdpIdleEnable(VOID);
static VOID OdinLevelWorkerStart(VOID);
static VOID OdinRequestLevel(_In_ ULONG Level12);
static VOID OdinSendDcs(_In_ UCHAR Dt, _In_ ULONG Wc, _In_ ULONG Data0, _In_ ULONG Data1);
static VOID OdinDeadmanStart(VOID);

VOID OdinBacklightInit(VOID)
{
    if (!g_BlLockInit)
    {
        ExInitializeFastMutex(&g_BlLock);
        g_BlLockInit = TRUE;
    }

    //
    // Arm the deadman BEFORE any MMIO access. Evidence from the field: a single
    // read of the DSI block can wedge the AXI/NoC hard enough that Init never
    // returns, so the escape route has to exist first.
    //
    OdinDeadmanStart();
    OdinMark("BL_InitEnter");

    if (g_DsiBase != NULL)
    {
        return;
    }

    PHYSICAL_ADDRESS pa;
    pa.QuadPart = (LONGLONG)ODIN_DSI0_PHYS_BASE;

    PVOID mapped = MmMapIoSpaceEx(pa, ODIN_DSI0_MMIO_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
    if (mapped == NULL)
    {
        OdinTrack(L"BL_MapFail", 1);
        return;
    }

    g_DsiBase = (volatile UCHAR*)mapped;
    OdinMark("BL_MapOK");

    //
    // Diagnostic-only register dump. Every one of these is a READ, and reads are
    // exactly what has been killing the machine, so they are gated behind
    // BlTest == 3 and never run on a normal boot.
    //
    if (g_BlAuditReads)
    {
        ULONG ver  = DsiRead(DSI_HW_VERSION);
        ULONG ctrl = DsiRead(DSI_CTRL);
        OdinTrack(L"BL_Ver", ver);
        OdinTrack(L"BL_Ctrl", ctrl);
        OdinTrack(L"BL_Stat0", DsiRead(DSI_STATUS));
        OdinTrack(L"BL_Clk", DsiRead(0x011CU));
        OdinTrack(L"BL_DmaCtl", DsiRead(DSI_COMMAND_MODE_DMA_CTRL));
        OdinTrack(L"BL_DmaOff", DsiRead(DSI_DMA_CMD_OFFSET));
        OdinTrack(L"BL_IntCtl", DsiRead(DSI_INT_CTRL));
        OdinTrack(L"BL_MdpIdle", DsiRead(DSI_COMMAND_MODE_MDP_IDLE_CTRL));
        OdinTrack(L"BL_MdpCtl2", DsiRead(DSI_COMMAND_MODE_MDP_CTRL2));
        OdinTrack(L"BL_FifoSt", DsiRead(DSI_FIFO_STATUS));
        OdinTrack(L"BL_DmaFifo", DsiRead(DSI_DMA_FIFO_CTRL));
        OdinMark("BL_AuditDone");
    }

    PHYSICAL_ADDRESS low, high, bound;
    low.QuadPart = 0;
    high.QuadPart = 0xFFFFFFFFULL;
    bound.QuadPart = 0;
    g_CmdBuf = MmAllocateContiguousMemorySpecifyCache(4096, low, high, bound, MmNonCached);
    if (g_CmdBuf == NULL)
    {
        OdinTrack(L"BL_BufFail", 1);
        MmUnmapIoSpace(mapped, ODIN_DSI0_MMIO_SIZE);
        g_DsiBase = NULL;
        return;
    }
    RtlZeroMemory(g_CmdBuf, 4096);
    g_CmdBufPa = MmGetPhysicalAddress(g_CmdBuf);
    OdinTrack(L"BL_CmdPa", (ULONG)g_CmdBufPa.QuadPart);

    if (g_BlAuditReads)
    {
        OdinMdpAudit();
    }

    OdinMark("BL_InitOK");

    if (g_BlTest == 5 || g_BlTest == 6 || g_BlTest == 7)
    {
        OdinLateProbeStart();
    }
    if (g_BlTest == 6)
    {
        OdinProbe6Init();
    }
    if (g_BlTest == 2)
    {
        OdinLevelWorkerStart();
    }
    if (g_BlTest == 15)
    {
        HANDLE hQ = NULL;
        if (NT_SUCCESS(PsCreateSystemThread(&hQ, THREAD_ALL_ACCESS, NULL, NULL, NULL,
                                            OdinProbe15Thread, NULL)))
        {
            ZwClose(hQ);
            OdinMark("P15_Armed");
        }
    }
    if (g_BlTest == 14)
    {
        HANDLE hM = NULL;
        if (NT_SUCCESS(PsCreateSystemThread(&hM, THREAD_ALL_ACCESS, NULL, NULL, NULL,
                                            OdinProbe14Thread, NULL)))
        {
            ZwClose(hM);
            OdinMark("P14_Armed");
        }
    }
    if (g_BlTest == 13)
    {
        HANDLE hL = NULL;
        if (NT_SUCCESS(PsCreateSystemThread(&hL, THREAD_ALL_ACCESS, NULL, NULL, NULL,
                                            OdinProbe13Thread, NULL)))
        {
            ZwClose(hL);
            OdinMark("P13_Armed");
        }
    }
    if (g_BlTest == 12)
    {
        HANDLE hV = NULL;
        if (NT_SUCCESS(PsCreateSystemThread(&hV, THREAD_ALL_ACCESS, NULL, NULL, NULL,
                                            OdinProbe12Thread, NULL)))
        {
            ZwClose(hV);
            OdinMark("P12_Armed");
        }
    }
    if (g_BlTest == 11)
    {
        HANDLE hR = NULL;
        if (NT_SUCCESS(PsCreateSystemThread(&hR, THREAD_ALL_ACCESS, NULL, NULL, NULL,
                                            OdinProbe11Thread, NULL)))
        {
            ZwClose(hR);
            OdinMark("P11_Armed");
        }
    }
    if (g_BlTest == 10)
    {
        HANDLE hW = NULL;
        if (NT_SUCCESS(PsCreateSystemThread(&hW, THREAD_ALL_ACCESS, NULL, NULL, NULL,
                                            OdinProbe10Thread, NULL)))
        {
            ZwClose(hW);
            OdinMark("P10_Armed");
        }
    }
    if (g_BlTest == 9)
    {
        HANDLE hT = NULL;
        if (NT_SUCCESS(PsCreateSystemThread(&hT, THREAD_ALL_ACCESS, NULL, NULL, NULL,
                                            OdinProbe9Thread, NULL)))
        {
            ZwClose(hT);
            OdinMark("P9_Armed");
        }
    }
}


//
// Late probe (BlTest == 5): is the DSI register block still answering N seconds
// after boot, with no Present and no trigger involved? A hang here proves the
// block (power/clock domain) dies on its own, which would explain why both
// transmit paths wedge on their first unretirable write.
//
#define ODIN_PROBE_DELAY_SEC 60

static VOID OdinLateProbeThread(_In_ PVOID Context)
{
    LARGE_INTEGER delay;
    UNREFERENCED_PARAMETER(Context);

    delay.QuadPart = -((LONGLONG)ODIN_PROBE_DELAY_SEC * 10 * 1000 * 1000);
    KeDelayExecutionThread(KernelMode, FALSE, &delay);

    OdinMark("BL_T60");
    if (g_BlTest == 6)
    {
        OdinProbe6Late();
        return;
    }
    if (g_BlTest == 7)
    {
        OdinProbe7Dump();
        return;
    }
    if (g_DsiBase == NULL)
    {
        OdinMark("BL_T60_NoMap");
        return;
    }

    OdinTrack(L"BL_T60_Ver",  DsiRead(DSI_HW_VERSION));
    OdinTrack(L"BL_T60_Ctrl", DsiRead(DSI_CTRL));
    OdinTrack(L"BL_T60_Stat", DsiRead(DSI_STATUS));
    OdinMark("BL_T60_Done");
}

static VOID OdinLateProbeStart(VOID)
{
    HANDLE hThread = NULL;
    if (NT_SUCCESS(PsCreateSystemThread(&hThread, THREAD_ALL_ACCESS, NULL, NULL, NULL,
                                        OdinLateProbeThread, NULL)))
    {
        ZwClose(hThread);
        OdinMark("BL_T60_Armed");
    }
}


//
// BlTest == 6: write-read-back probe. Separates "the whole DSI block is gone"
// from "only the command/DMA sub-block (0x3C / 0x50 / 0x90) is dead".
// Scratch register 0x1F0 is a plain RW register in the always-on top domain.
//
#define ODIN_SCRATCH 0x01F0U

static VOID OdinProbe6Init(VOID)
{
    OdinMark("P6_Init");
    DsiWrite(ODIN_SCRATCH, 0xA5A50001UL);
    OdinTrack(L"P6_Scr1", DsiRead(ODIN_SCRATCH));
    OdinTrack(L"P6_Ctl3C", DsiRead(DSI_COMMAND_MODE_DMA_CTRL));
    OdinMark("P6_InitDone");
}

static VOID OdinProbe6Late(VOID)
{
    OdinMark("P6_T60");

    DsiWrite(ODIN_SCRATCH, 0xA5A50002UL);
    OdinTrack(L"P6_Scr2", DsiRead(ODIN_SCRATCH));

    OdinTrack(L"P6_Ctl3Cb", DsiRead(DSI_COMMAND_MODE_DMA_CTRL));

    DsiWrite(DSI_COMMAND_MODE_DMA_CTRL, 0x14000000UL);
    OdinTrack(L"P6_Ctl3Cc", DsiRead(DSI_COMMAND_MODE_DMA_CTRL));

    OdinMark("P6_T60Done");

    /* last: this read is the one that wedged the machine in the BlTest=0 run */
    OdinTrack(L"P6_Fifo50", DsiRead(DSI_DMA_FIFO_CTRL));
    OdinMark("P6_AllDone");
}


//
// BlTest == 7: full read-only snapshot of the DSI register space taken while
// Windows is already displaying. No writes, no trigger - purely "what does the
// hardware look like right now". A hang at a specific offset is itself data.
//
static VOID OdinProbe7Dump(VOID)
{
    WCHAR name[16];
    ULONG off;

    OdinMark("P7_Begin");

    for (off = 0; off < 0x200U; off += 4)
    {
        ULONG v = DsiRead(off);

        name[0] = L'D'; name[1] = L'S'; name[2] = L'_';
        name[3] = (WCHAR)((off >> 8) & 0xFU) < 10 ? (WCHAR)(L'0' + ((off >> 8) & 0xFU))
                                                  : (WCHAR)(L'A' + ((off >> 8) & 0xFU) - 10);
        name[4] = (WCHAR)((off >> 4) & 0xFU) < 10 ? (WCHAR)(L'0' + ((off >> 4) & 0xFU))
                                                  : (WCHAR)(L'A' + ((off >> 4) & 0xFU) - 10);
        name[5] = (WCHAR)(off & 0xFU) < 10 ? (WCHAR)(L'0' + (off & 0xFU))
                                           : (WCHAR)(L'A' + (off & 0xFU) - 10);
        name[6] = 0;

        OdinTrack(name, v);
    }

    OdinMark("P7_DsiDone");
}


//
// BlTest == 8: the trigger-select fix.
//
// Snapshot (BlTest 7) showed:
//   TRIG_CTRL (0x84) = 4  -> DMA_TRIGGER_SEL = TE+SW. A software trigger is
//                            therefore never consumed unless a TE edge arrives,
//                            and the SW_TRIGGER write never retires -> wedge.
//   SW_TRIGGER (0x90) = 1 -> a previous trigger is still pending.
//   DMA_CTRL (0x3C) = 0x14000000 -> bit 26 (LPM) set; brightness should go HS.
//
// So: select plain software trigger (1), clear the stale trigger, drop LPM,
// then transmit one 0x0060 through the register FIFO (no memory fetch).
//
static NTSTATUS OdinBacklightSendDcs51Trig(_In_ ULONG Level12)
{
    if (g_DsiBase == NULL)
    {
        return STATUS_DEVICE_NOT_READY;
    }

    if (Level12 < 0x0002U) Level12 = 0x0002U;
    if (Level12 > ODIN_BL_MAX_HW) Level12 = ODIN_BL_MAX_HW;

    ExAcquireFastMutex(&g_BlLock);

    OdinTrack(L"BL_T8_Trig0", DsiRead(DSI_TRIG_CTRL));
    OdinTrack(L"BL_T8_Dma0",  DsiRead(DSI_COMMAND_MODE_DMA_CTRL));
    OdinTrack(L"BL_T8_Sw0",   DsiRead(DSI_CMD_MODE_DMA_SW_TRIGGER));
    OdinTrack(L"BL_T8_St0",   DsiRead(DSI_STATUS));

    ULONG d0 = 0x00000003UL | (0x39UL << 16) | (0xC0UL << 24);
    ULONG d1 = 0x51UL | (((Level12 >> 8) & 0xFFUL) << 8) |
               ((Level12 & 0xFFUL) << 16) | 0xFF000000UL;

    DsiWrite(DSI_TEST_PATTERN_GEN_CTRL, 0U);
    DsiWrite(DSI_TPG_DMA_FIFO_RESET, 1U);
    KeStallExecutionProcessor(10);
    DsiWrite(DSI_TPG_DMA_FIFO_RESET, 0U);
    DsiWrite(DSI_TEST_PATTERN_GEN_CTRL, (1U << 1) | (1U << 2) | (3U << 16));
    DsiWrite(DSI_TEST_PATTERN_GEN_CMD_DMA_INIT_VAL, d0);
    DsiWrite(DSI_TEST_PATTERN_GEN_CMD_DMA_INIT_VAL, d1);

    /* DMA_TRIGGER_SEL = 1 (software only); keep every other TRIG_CTRL bit */
    ULONG trig = DsiRead(DSI_TRIG_CTRL);
    DsiWrite(DSI_TRIG_CTRL, (trig & ~0xFUL) | 0x1UL);

    /* embedded mode, no broadcast, HS (LPM bit 26 cleared) */
    DsiWrite(DSI_COMMAND_MODE_DMA_CTRL, 0x10000000UL);
    DsiWrite(DSI_DMA_CMD_LENGTH, 8U);
    DsiWrite(DSI_CMD_MODE_DMA_SW_TRIGGER, 0U);   /* drop the stale trigger */
    KeMemoryBarrier();

    OdinMark("BL_T8_Pre");
    DsiWrite(DSI_CMD_MODE_DMA_SW_TRIGGER, 1U);
    KeStallExecutionProcessor(30000);
    OdinMark("BL_T8_Post");

    OdinTrack(L"BL_T8_Sw1",  DsiRead(DSI_CMD_MODE_DMA_SW_TRIGGER));
    OdinTrack(L"BL_T8_Ack",  DsiRead(DSI_ACK_ERR_STATUS));
    OdinTrack(L"BL_T8_Fifo", DsiRead(DSI_FIFO_STATUS));
    OdinMark("BL_T8_Done");

    ExReleaseFastMutex(&g_BlLock);
    return STATUS_SUCCESS;
}


//
// BlTest == 9: do the whole transmit from a deferred system thread instead of
// from Present. Proof for the context hypothesis:
//   BlTest=7  (system thread, T+60s) read all 128 DSI registers - fine.
//   BlTest=8  (inside Present, frame in flight) read 0x84        - hard hang.
// Each step is logged on its own, so a hang pinpoints the exact access.
//
static VOID OdinBacklightTxFromThread(_In_ ULONG Level12)
{
    WCHAR name[24];
    ULONG i;

    if (g_DsiBase == NULL)
    {
        OdinMark("P9_NoMap");
        return;
    }

    OdinMark("P9_Begin");

    /* step 1: reads first (known-good in this context) */
    OdinTrack(L"P9_Trig",  DsiRead(DSI_TRIG_CTRL));
    OdinTrack(L"P9_Dma",   DsiRead(DSI_COMMAND_MODE_DMA_CTRL));
    OdinTrack(L"P9_Sw",    DsiRead(DSI_CMD_MODE_DMA_SW_TRIGGER));
    OdinTrack(L"P9_Stat",  DsiRead(DSI_STATUS));
    OdinMark("P9_ReadsOK");

    /* step 2: force software trigger, drop LPM */
    DsiWrite(DSI_TRIG_CTRL, (DsiRead(DSI_TRIG_CTRL) & ~0xFUL) | 0x1UL);
    OdinMark("P9_TrigSet");

    DsiWrite(DSI_COMMAND_MODE_DMA_CTRL, 0x10000000UL);
    OdinMark("P9_DmaSet");

    /* step 3: load the packet into the register FIFO (no memory fetch) */
    {
        ULONG d0 = 0x00000003UL | (0x39UL << 16) | (0xC0UL << 24);
        ULONG d1 = 0x51UL | (((Level12 >> 8) & 0xFFUL) << 8) |
                   ((Level12 & 0xFFUL) << 16) | 0xFF000000UL;

        DsiWrite(DSI_TEST_PATTERN_GEN_CTRL, 0U);
        DsiWrite(DSI_TPG_DMA_FIFO_RESET, 1U);
        KeStallExecutionProcessor(10);
        DsiWrite(DSI_TPG_DMA_FIFO_RESET, 0U);
        DsiWrite(DSI_TEST_PATTERN_GEN_CTRL, (1U << 1) | (1U << 2) | (3U << 16));
        DsiWrite(DSI_TEST_PATTERN_GEN_CMD_DMA_INIT_VAL, d0);
        DsiWrite(DSI_TEST_PATTERN_GEN_CMD_DMA_INIT_VAL, d1);
        DsiWrite(DSI_DMA_CMD_LENGTH, 8U);
    }
    OdinMark("P9_FifoLoaded");

    /* step 4: clear the stale trigger, then fire */
    DsiWrite(DSI_CMD_MODE_DMA_SW_TRIGGER, 0U);
    KeMemoryBarrier();
    OdinMark("P9_PreFire");
    DsiWrite(DSI_CMD_MODE_DMA_SW_TRIGGER, 1U);
    KeStallExecutionProcessor(30000);
    OdinMark("P9_PostFire");

    /* step 5: verdict */
    OdinTrack(L"P9_SwAfter", DsiRead(DSI_CMD_MODE_DMA_SW_TRIGGER));
    OdinTrack(L"P9_Ack",     DsiRead(DSI_ACK_ERR_STATUS));
    OdinTrack(L"P9_Fifo",    DsiRead(DSI_FIFO_STATUS));
    OdinMark("P9_Done");

    for (i = 0; i < 1; ++i) { name[0] = 0; }
    UNREFERENCED_PARAMETER(name);
}

static VOID OdinProbe9Thread(_In_ PVOID Context)
{
    LARGE_INTEGER delay;
    UNREFERENCED_PARAMETER(Context);

    delay.QuadPart = -((LONGLONG)20 * 10 * 1000 * 1000);   /* T+20 s */
    KeDelayExecutionThread(KernelMode, FALSE, &delay);

    OdinMark("P9_Wake");
    OdinBacklightTxFromThread(0x0060);
}


//
// BlTest == 10: the combination that has never been tried cleanly.
//   - deferred system thread (proven safe: BlTest 9 ran end to end)
//   - command-mode DMA *window* scheduling, which is what the vendor driver uses
//     for DSI_OP_CMD_MODE panels (TRIGGER_SEL = 0xC, window = v_active), instead
//     of a plain software trigger that a command-mode stream never consumes
//   - memory DMA kickoff (embedded mode), the same path as kickoff_command()
//
static VOID OdinBacklightTxWindow(_In_ ULONG Level12)
{
    if (g_DsiBase == NULL || g_CmdBuf == NULL)
    {
        OdinMark("P10_NoMap");
        return;
    }

    OdinMark("P10_Begin");

    OdinTrack(L"P10_Trig", DsiRead(DSI_TRIG_CTRL));
    OdinTrack(L"P10_Sch2", DsiRead(DSI_DMA_SCHEDULE_CTRL2));
    OdinTrack(L"P10_Sch",  DsiRead(DSI_DMA_SCHEDULE_CTRL));
    OdinTrack(L"P10_Sw",   DsiRead(DSI_CMD_MODE_DMA_SW_TRIGGER));

    /* build packet in memory: header + 0x51 hi lo pad */
    {
        PUCHAR p = (PUCHAR)g_CmdBuf;
        p[0] = 0x03;
        p[1] = 0x00;
        p[2] = 0x39;
        p[3] = 0xC0;
        p[4] = 0x51;
        p[5] = (UCHAR)((Level12 >> 8) & 0xFFU);
        p[6] = (UCHAR)(Level12 & 0xFFU);
        p[7] = 0xFF;
        KeMemoryBarrier();
    }

    /* trigger source: window (0xC) instead of TE+SW (0x4) */
    {
        ULONG trig = DsiRead(DSI_TRIG_CTRL);
        DsiWrite(DSI_TRIG_CTRL, (trig & ~0xFUL) | 0xCUL);
    }
    OdinTrack(L"P10_TrigSet", DsiRead(DSI_TRIG_CTRL));

    /* window opens at line (v_active + 5), width v_active - exactly like
       dsi_configure_command_scheduling() for cmd mode */
    DsiWrite(DSI_DMA_SCHEDULE_CTRL2,
             (ODIN_TE_WINDOW_SIZE + ODIN_V_ACTIVE) | (ODIN_V_ACTIVE << 16));
    OdinTrack(L"P10_Sch2Set", DsiRead(DSI_DMA_SCHEDULE_CTRL2));

    /* memory DMA, embedded mode, high speed */
    DsiWrite(DSI_COMMAND_MODE_DMA_CTRL, 0x10000000UL);
    DsiWrite(DSI_DMA_CMD_OFFSET, (ULONG)g_CmdBufPa.QuadPart);
    DsiWrite(DSI_DMA_CMD_LENGTH, 8U);
    KeMemoryBarrier();
    OdinMark("P10_Kickoff");

    DsiWrite(DSI_CMD_MODE_DMA_SW_TRIGGER, 1U);
    KeStallExecutionProcessor(50000);
    OdinMark("P10_Fired");

    OdinTrack(L"P10_SwAfter", DsiRead(DSI_CMD_MODE_DMA_SW_TRIGGER));
    OdinTrack(L"P10_Ack",     DsiRead(DSI_ACK_ERR_STATUS));
    OdinTrack(L"P10_Fifo",    DsiRead(DSI_FIFO_STATUS));
    OdinTrack(L"P10_Stat",    DsiRead(DSI_STATUS));
    OdinMark("P10_Done");
}

static VOID OdinProbe10Thread(_In_ PVOID Context)
{
    LARGE_INTEGER delay;
    UNREFERENCED_PARAMETER(Context);

    delay.QuadPart = -((LONGLONG)20 * 10 * 1000 * 1000);
    KeDelayExecutionThread(KernelMode, FALSE, &delay);

    OdinMark("P10_Wake");
    OdinBacklightTxWindow(0x0060);
}


//
// BlTest == 11: clear the stuck command engine with the documented controller
// soft reset, then transmit.
//
// Rationale: SW_TRIGGER (0x90) already read 1 in the very first snapshot, i.e.
// before this driver ever wrote it, and it stays 1 through every attempt. The
// command engine has been stuck since firmware handed the display over, so the
// pending bit can never be consumed and every later trigger is a no-op.
// dsi_ctrl_hw_cmn_phy_sw_reset() is the vendor's own way out of that state.
//
#define ODIN_CLK_FORCE_ON 0x00200B3FUL

static VOID OdinBacklightTxAfterReset(_In_ ULONG Level12)
{
    ULONG ctrl0, clk0;

    if (g_DsiBase == NULL)
    {
        OdinMark("P11_NoMap");
        return;
    }

    OdinMark("P11_Begin");
    ctrl0 = DsiRead(DSI_CTRL);
    clk0  = DsiRead(0x011CU);
    OdinTrack(L"P11_Ctrl0", ctrl0);
    OdinTrack(L"P11_Clk0",  clk0);
    OdinTrack(L"P11_Sw0",   DsiRead(DSI_CMD_MODE_DMA_SW_TRIGGER));
    OdinTrack(L"P11_St0",   DsiRead(DSI_STATUS));

    /* --- controller soft reset (dsi_ctrl_hw_cmn_phy_sw_reset) --- */
    DsiWrite(DSI_CTRL, ctrl0 & ~0x7UL);
    KeMemoryBarrier();
    DsiWrite(0x011CU, clk0 | ODIN_CLK_FORCE_ON);
    KeMemoryBarrier();
    DsiWrite(0x0118U, 0x1U);            /* DSI_SOFT_RESET */
    KeMemoryBarrier();
    KeStallExecutionProcessor(20);
    DsiWrite(0x0118U, 0x0U);
    KeMemoryBarrier();
    DsiWrite(0x011CU, clk0);
    KeMemoryBarrier();
    DsiWrite(DSI_CTRL, ctrl0);
    KeMemoryBarrier();
    OdinMark("P11_ResetDone");

    OdinTrack(L"P11_Sw1",  DsiRead(DSI_CMD_MODE_DMA_SW_TRIGGER));
    OdinTrack(L"P11_St1",  DsiRead(DSI_STATUS));
    OdinTrack(L"P11_Trig1", DsiRead(DSI_TRIG_CTRL));

    /* --- now try a plain software trigger, which is legal once idle --- */
    DsiWrite(DSI_TRIG_CTRL, (DsiRead(DSI_TRIG_CTRL) & ~0xFUL) | 0x1UL);

    {
        ULONG d0 = 0x00000003UL | (0x39UL << 16) | (0xC0UL << 24);
        ULONG d1 = 0x51UL | (((Level12 >> 8) & 0xFFUL) << 8) |
                   ((Level12 & 0xFFUL) << 16) | 0xFF000000UL;

        DsiWrite(DSI_TEST_PATTERN_GEN_CTRL, 0U);
        DsiWrite(DSI_TPG_DMA_FIFO_RESET, 1U);
        KeStallExecutionProcessor(10);
        DsiWrite(DSI_TPG_DMA_FIFO_RESET, 0U);
        DsiWrite(DSI_TEST_PATTERN_GEN_CTRL, (1U << 1) | (1U << 2) | (3U << 16));
        DsiWrite(DSI_TEST_PATTERN_GEN_CMD_DMA_INIT_VAL, d0);
        DsiWrite(DSI_TEST_PATTERN_GEN_CMD_DMA_INIT_VAL, d1);
        DsiWrite(DSI_DMA_CMD_LENGTH, 8U);
    }
    DsiWrite(DSI_COMMAND_MODE_DMA_CTRL, 0x10000000UL);
    DsiWrite(DSI_CMD_MODE_DMA_SW_TRIGGER, 0U);
    KeMemoryBarrier();
    OdinMark("P11_PreFire");

    DsiWrite(DSI_CMD_MODE_DMA_SW_TRIGGER, 1U);
    KeStallExecutionProcessor(50000);
    OdinMark("P11_Fired");

    OdinTrack(L"P11_SwAfter", DsiRead(DSI_CMD_MODE_DMA_SW_TRIGGER));
    OdinTrack(L"P11_Ack",     DsiRead(DSI_ACK_ERR_STATUS));
    OdinTrack(L"P11_Fifo",    DsiRead(DSI_FIFO_STATUS));
    OdinTrack(L"P11_St2",     DsiRead(DSI_STATUS));
    OdinMark("P11_Done");
}

static VOID OdinProbe11Thread(_In_ PVOID Context)
{
    LARGE_INTEGER delay;
    UNREFERENCED_PARAMETER(Context);

    delay.QuadPart = -((LONGLONG)20 * 10 * 1000 * 1000);
    KeDelayExecutionThread(KernelMode, FALSE, &delay);

    OdinMark("P11_Wake");
    OdinBacklightTxAfterReset(0x0060);
}


//
// BlTest == 12: three transmit variants in one boot, each instrumented with
// DSI_INT_CTRL so we can tell "the engine finished" from "the engine ignored it".
// Safe to batch because this runs in a system thread at T+20 s (BlTest 9/10/11
// all completed there without hanging).
//
static ULONG OdinFireAndReport(_In_z_ const WCHAR* Tag, _In_ ULONG TrigSel)
{
    ULONG d0 = 0x00000003UL | (0x39UL << 16) | (0xC0UL << 24);
    ULONG d1 = 0x51UL | ((0x00UL) << 8) | ((0x60UL) << 16) | 0xFF000000UL;
    ULONG intc;

    OdinTrack(Tag, 0);

    /* clear every latched interrupt bit */
    DsiWrite(DSI_INT_CTRL, 0xFFFFFFFFUL);
    KeMemoryBarrier();
    intc = DsiRead(DSI_INT_CTRL);
    OdinTrack(L"P12_IntClr", intc);

    /* enable DMA_DONE (bit0) on top of the frame-done bits */
    DsiWrite(DSI_INT_CTRL, 0x00000501UL);
    KeMemoryBarrier();

    /* trigger source */
    DsiWrite(DSI_TRIG_CTRL, (DsiRead(DSI_TRIG_CTRL) & ~0xFUL) | (TrigSel & 0xFUL));

    if (TrigSel == 0xCUL)
    {
        DsiWrite(DSI_DMA_SCHEDULE_CTRL2,
                 (ODIN_TE_WINDOW_SIZE + ODIN_V_ACTIVE) | (ODIN_V_ACTIVE << 16));
    }

    /* packet into the register FIFO */
    DsiWrite(DSI_TEST_PATTERN_GEN_CTRL, 0U);
    DsiWrite(DSI_TPG_DMA_FIFO_RESET, 1U);
    KeStallExecutionProcessor(10);
    DsiWrite(DSI_TPG_DMA_FIFO_RESET, 0U);
    DsiWrite(DSI_TEST_PATTERN_GEN_CTRL, (1U << 1) | (1U << 2) | (3U << 16));
    DsiWrite(DSI_TEST_PATTERN_GEN_CMD_DMA_INIT_VAL, d0);
    DsiWrite(DSI_TEST_PATTERN_GEN_CMD_DMA_INIT_VAL, d1);
    DsiWrite(DSI_DMA_CMD_LENGTH, 8U);
    DsiWrite(DSI_COMMAND_MODE_DMA_CTRL, 0x10000000UL);
    DsiWrite(DSI_CMD_MODE_DMA_SW_TRIGGER, 0U);
    KeMemoryBarrier();

    DsiWrite(DSI_CMD_MODE_DMA_SW_TRIGGER, 1U);
    KeStallExecutionProcessor(60000);

    intc = DsiRead(DSI_INT_CTRL);
    OdinTrack(L"P12_IntAfter", intc);
    OdinTrack(L"P12_Ack",      DsiRead(DSI_ACK_ERR_STATUS));
    OdinTrack(L"P12_Fifo",     DsiRead(DSI_FIFO_STATUS));
    OdinTrack(L"P12_Stat",     DsiRead(DSI_STATUS));

    return (intc & 0x1UL) ? 1UL : 0UL;   /* did DMA_DONE latch? */
}

static VOID OdinProbe12Thread(_In_ PVOID Context)
{
    LARGE_INTEGER delay;
    ULONG r;
    UNREFERENCED_PARAMETER(Context);

    delay.QuadPart = -((LONGLONG)20 * 10 * 1000 * 1000);
    KeDelayExecutionThread(KernelMode, FALSE, &delay);

    OdinMark("P12_Wake");
    OdinTrack(L"P12_Int0", DsiRead(DSI_INT_CTRL));
    OdinTrack(L"P12_Mask0", DsiRead(0x010CU));
    OdinTrack(L"P12_Idle", DsiRead(DSI_COMMAND_MODE_MDP_IDLE_CTRL));
    OdinTrack(L"P12_MdpCtl2", DsiRead(DSI_COMMAND_MODE_MDP_CTRL2));
    OdinTrack(L"P12_DcsCmd", DsiRead(0x0044U));

    /* variant A: software trigger */
    r = OdinFireAndReport(L"P12_VarA_SW", 0x1UL);
    OdinTrack(L"P12_A_Done", r);

    /* variant B: window trigger */
    r = OdinFireAndReport(L"P12_VarB_Win", 0xCUL);
    OdinTrack(L"P12_B_Done", r);

    /* variant C: software trigger again, to see if A left state behind */
    r = OdinFireAndReport(L"P12_VarC_SW", 0x1UL);
    OdinTrack(L"P12_C_Done", r);

    OdinMark("P12_AllDone");
}


//
// BlTest == 13: the LPM variable, never tested.
// The firmware left COMMAND_MODE_DMA_CTRL = 0x14000000 (BIT(26) = LPM), and every
// attempt so far replaced it with 0x10000000, i.e. switched the command path to
// high-speed signalling. DCS writes normally go out in low-power mode; if the
// engine waits for an HS clock that only exists while video data flows, the
// trigger would never retire - exactly what we see.
//
// Four combinations, each sending an almost-black level (0x0060) so a working
// path is unmistakable on screen.
//
static VOID OdinTryVariant(_In_z_ const WCHAR* Tag, _In_ ULONG DmaCtrl, _In_ ULONG TrigSel)
{
    ULONG d0 = 0x00000003UL | (0x39UL << 16) | (0xC0UL << 24);
    ULONG d1 = 0x51UL | ((0x00UL) << 8) | ((0x60UL) << 16) | 0xFF000000UL;

    DsiWrite(DSI_TEST_PATTERN_GEN_CTRL, 0U);
    DsiWrite(DSI_TPG_DMA_FIFO_RESET, 1U);
    KeStallExecutionProcessor(10);
    DsiWrite(DSI_TPG_DMA_FIFO_RESET, 0U);
    DsiWrite(DSI_TEST_PATTERN_GEN_CTRL, (1U << 1) | (1U << 2) | (3U << 16));
    DsiWrite(DSI_TEST_PATTERN_GEN_CMD_DMA_INIT_VAL, d0);
    DsiWrite(DSI_TEST_PATTERN_GEN_CMD_DMA_INIT_VAL, d1);
    DsiWrite(DSI_DMA_CMD_LENGTH, 8U);

    DsiWrite(DSI_TRIG_CTRL, (DsiRead(DSI_TRIG_CTRL) & ~0xFUL) | (TrigSel & 0xFUL));
    DsiWrite(DSI_COMMAND_MODE_DMA_CTRL, DmaCtrl);
    DsiWrite(DSI_CMD_MODE_DMA_SW_TRIGGER, 0U);
    KeMemoryBarrier();

    DsiWrite(DSI_CMD_MODE_DMA_SW_TRIGGER, 1U);
    KeStallExecutionProcessor(40000);

    OdinTrack(Tag,                 DsiRead(DSI_STATUS));
    OdinTrack(L"P13_Ack",          DsiRead(DSI_ACK_ERR_STATUS));
    OdinTrack(L"P13_Sw",           DsiRead(DSI_CMD_MODE_DMA_SW_TRIGGER));
    OdinTrack(L"P13_Fifo",         DsiRead(DSI_FIFO_STATUS));
}

static VOID OdinProbe13Thread(_In_ PVOID Context)
{
    LARGE_INTEGER delay;
    UNREFERENCED_PARAMETER(Context);

    delay.QuadPart = -((LONGLONG)20 * 10 * 1000 * 1000);
    KeDelayExecutionThread(KernelMode, FALSE, &delay);

    OdinMark("P13_Wake");
    OdinTrack(L"P13_Ctrl",  DsiRead(DSI_CTRL));
    OdinTrack(L"P13_Dma0",  DsiRead(DSI_COMMAND_MODE_DMA_CTRL));
    OdinTrack(L"P13_Trig0", DsiRead(DSI_TRIG_CTRL));

    OdinMark("P13_V1");
    OdinTryVariant(L"P13_V1_St", 0x14000000UL, 0x4UL);   /* LPM + TE/SW (as fw) */

    OdinMark("P13_V2");
    OdinTryVariant(L"P13_V2_St", 0x14000000UL, 0x1UL);   /* LPM + SW only */

    OdinMark("P13_V3");
    OdinTryVariant(L"P13_V3_St", 0x10000000UL, 0x4UL);   /* HS  + TE/SW */

    OdinMark("P13_V4");
    OdinTryVariant(L"P13_V4_St", 0x10000000UL, 0x1UL);   /* HS  + SW only */

    OdinMark("P13_VariantsDone");

    /* leave the panel at full brightness if anything worked */
    DsiWrite(DSI_TEST_PATTERN_GEN_CTRL, 0U);
    DsiWrite(DSI_TPG_DMA_FIFO_RESET, 1U);
    KeStallExecutionProcessor(10);
    DsiWrite(DSI_TPG_DMA_FIFO_RESET, 0U);
    DsiWrite(DSI_TEST_PATTERN_GEN_CTRL, (1U << 1) | (1U << 2) | (3U << 16));
    DsiWrite(DSI_TEST_PATTERN_GEN_CMD_DMA_INIT_VAL,
             0x00000003UL | (0x39UL << 16) | (0xC0UL << 24));
    DsiWrite(DSI_TEST_PATTERN_GEN_CMD_DMA_INIT_VAL,
             0x51UL | (0x00UL << 8) | (0xFFUL << 16) | 0xFF000000UL);
    DsiWrite(DSI_DMA_CMD_LENGTH, 8U);
    DsiWrite(DSI_COMMAND_MODE_DMA_CTRL, 0x14000000UL);
    DsiWrite(DSI_CMD_MODE_DMA_SW_TRIGGER, 0U);
    KeMemoryBarrier();
    DsiWrite(DSI_CMD_MODE_DMA_SW_TRIGGER, 1U);
    KeStallExecutionProcessor(40000);
    OdinMark("P13_Restored");
    OdinMark("P13_Done");
}


//
// BlTest == 14: give the command DMA engine a turn.
//
// COMMAND_MODE_MDP_CTRL2 (0x1B8) reads 0x00110008, and BIT(16) means - straight
// from dsi_ctrl_hw_cmn_cmd_engine_setup() - that MDP idle control is DISABLED:
// the MDP command-mode stream never yields the bus, so a DMA command can never
// be interleaved and its trigger never retires. Every symptom we have
// (pending trigger from firmware onward, no error, no ack failure, nothing
// transmitted) follows from that single bit.
//
static VOID OdinFire(_In_z_ const WCHAR* Tag, _In_ ULONG DmaCtrl, _In_ ULONG TrigSel,
                     _In_ UCHAR Dt, _In_ ULONG Wc, _In_ ULONG Data0, _In_ ULONG Data1)
{
    DsiWrite(DSI_TEST_PATTERN_GEN_CTRL, 0U);
    DsiWrite(DSI_TPG_DMA_FIFO_RESET, 1U);
    KeStallExecutionProcessor(10);
    DsiWrite(DSI_TPG_DMA_FIFO_RESET, 0U);
    DsiWrite(DSI_TEST_PATTERN_GEN_CTRL, (1U << 1) | (1U << 2) | (3U << 16));
    DsiWrite(DSI_TEST_PATTERN_GEN_CMD_DMA_INIT_VAL,
             (Wc & 0xFFFFUL) | ((Dt & 0x3FUL) << 16) | (0xC0UL << 24));
    DsiWrite(DSI_TEST_PATTERN_GEN_CMD_DMA_INIT_VAL, Data0);
    DsiWrite(DSI_TEST_PATTERN_GEN_CMD_DMA_INIT_VAL, Data1);
    DsiWrite(DSI_DMA_CMD_LENGTH, 8U);

    DsiWrite(DSI_TRIG_CTRL, (DsiRead(DSI_TRIG_CTRL) & ~0xFUL) | (TrigSel & 0xFUL));
    DsiWrite(DSI_COMMAND_MODE_DMA_CTRL, DmaCtrl);
    DsiWrite(DSI_CMD_MODE_DMA_SW_TRIGGER, 0U);
    KeMemoryBarrier();
    DsiWrite(DSI_CMD_MODE_DMA_SW_TRIGGER, 1U);
    KeStallExecutionProcessor(40000);

    OdinTrack(Tag, DsiRead(DSI_STATUS));
}

static VOID OdinProbe14Thread(_In_ PVOID Context)
{
    LARGE_INTEGER delay;
    ULONG ctrl2;
    UNREFERENCED_PARAMETER(Context);

    delay.QuadPart = -((LONGLONG)20 * 10 * 1000 * 1000);
    KeDelayExecutionThread(KernelMode, FALSE, &delay);

    OdinMark("P14_Wake");
    ctrl2 = DsiRead(DSI_COMMAND_MODE_MDP_CTRL2);
    OdinTrack(L"P14_Ctrl2_0", ctrl2);
    OdinTrack(L"P14_Idle_0",  DsiRead(DSI_COMMAND_MODE_MDP_IDLE_CTRL));

    /* enable MDP idle handshake: clear BIT(16), program the idle window length */
    DsiWrite(DSI_COMMAND_MODE_MDP_CTRL2, ctrl2 & ~0x00010000UL);
    DsiWrite(DSI_COMMAND_MODE_MDP_IDLE_CTRL, 0x00000020UL | (1UL << 12));
    KeMemoryBarrier();
    OdinMark("P14_IdleOn");
    OdinTrack(L"P14_Ctrl2_1", DsiRead(DSI_COMMAND_MODE_MDP_CTRL2));
    OdinTrack(L"P14_Idle_1",  DsiRead(DSI_COMMAND_MODE_MDP_IDLE_CTRL));

    /* brightness, long write 0x39, WC=3, level 0x0060 = almost black */
    OdinMark("P14_BL_Dim");
    OdinFire(L"P14_BL_LPM_T4", 0x14000000UL, 0x4UL, 0x39UL, 3UL,
             0x00006051UL, 0xFF000000UL);
    OdinTrack(L"P14_Sw1", DsiRead(DSI_CMD_MODE_DMA_SW_TRIGGER));
    OdinTrack(L"P14_Ack1", DsiRead(DSI_ACK_ERR_STATUS));

    /* unmistakable check: DCS 0x10 = enter sleep, 1-byte short write 0x05 */
    OdinMark("P14_Sleep");
    OdinFire(L"P14_SleepSt", 0x14000000UL, 0x4UL, 0x05UL, 1UL,
             0x00000010UL, 0x00000000UL);
    OdinTrack(L"P14_Sw2", DsiRead(DSI_CMD_MODE_DMA_SW_TRIGGER));

    OdinMark("P14_Done");
}


//
// Working transmit primitive. Verified on hardware (BlTest 14): with MDP idle
// control enabled the command engine finally gets the bus, and the panel obeyed
// a DCS 0x10 (all the way to a black screen).
//
//   - COMMAND_MODE_MDP_CTRL2.BIT(16) cleared  -> MDP yields the bus periodically
//   - COMMAND_MODE_MDP_IDLE_CTRL = BIT(12)|len -> idle window length
//   - COMMAND_MODE_DMA_CTRL = 0x14000000       -> embedded mode + LPM (as firmware)
//   - TRIG_CTRL left at the firmware's TE+SW value
//
static VOID OdinMdpIdleEnable(VOID)
{
    ULONG ctrl2 = DsiRead(DSI_COMMAND_MODE_MDP_CTRL2);
    if (ctrl2 & 0x00010000UL)
    {
        DsiWrite(DSI_COMMAND_MODE_MDP_CTRL2, ctrl2 & ~0x00010000UL);
    }
    DsiWrite(DSI_COMMAND_MODE_MDP_IDLE_CTRL, 0x00000020UL | (1UL << 12));
    KeMemoryBarrier();
}

static VOID OdinSendDcs(_In_ UCHAR Dt, _In_ ULONG Wc,
                        _In_ ULONG Data0, _In_ ULONG Data1)
{
    DsiWrite(DSI_TEST_PATTERN_GEN_CTRL, 0U);
    DsiWrite(DSI_TPG_DMA_FIFO_RESET, 1U);
    KeStallExecutionProcessor(10);
    DsiWrite(DSI_TPG_DMA_FIFO_RESET, 0U);
    DsiWrite(DSI_TEST_PATTERN_GEN_CTRL, (1U << 1) | (1U << 2) | (3U << 16));
    DsiWrite(DSI_TEST_PATTERN_GEN_CMD_DMA_INIT_VAL,
             (Wc & 0xFFFFUL) | ((ULONG)(Dt & 0x3FUL) << 16) | (0xC0UL << 24));
    DsiWrite(DSI_TEST_PATTERN_GEN_CMD_DMA_INIT_VAL, Data0);
    DsiWrite(DSI_TEST_PATTERN_GEN_CMD_DMA_INIT_VAL, Data1);
    DsiWrite(DSI_DMA_CMD_LENGTH, 8U);

    DsiWrite(DSI_TRIG_CTRL, (DsiRead(DSI_TRIG_CTRL) & ~0xFUL) | 0x4UL);
    DsiWrite(DSI_COMMAND_MODE_DMA_CTRL, 0x14000000UL);
    DsiWrite(DSI_CMD_MODE_DMA_SW_TRIGGER, 0U);
    KeMemoryBarrier();
    DsiWrite(DSI_CMD_MODE_DMA_SW_TRIGGER, 1U);
    KeStallExecutionProcessor(15000);
}

/* DCS 0x51 Set Display Brightness, 12-bit, payload [hi, lo] (bl-inverted-dbv) */
static VOID OdinSetLevel(_In_ ULONG Level12)
{
    if (Level12 > 0x0FFFU) Level12 = 0x0FFFU;
    OdinSendDcs(0x39U, 3UL,
                (0x51UL) | (((Level12 >> 8) & 0xFFUL) << 8) |
                    (((Level12 & 0xFFUL)) << 16) | 0xFF000000UL,
                0x00000000UL);
    OdinTrack(L"P15_Level", Level12);
}

static VOID OdinProbe15Thread(_In_ PVOID Context)
{
    LARGE_INTEGER delay, hold;
    UNREFERENCED_PARAMETER(Context);

    delay.QuadPart = -((LONGLONG)20 * 10 * 1000 * 1000);
    KeDelayExecutionThread(KernelMode, FALSE, &delay);

    OdinMark("P15_Wake");
    OdinMdpIdleEnable();
    OdinMark("P15_IdleOn");

    hold.QuadPart = -((LONGLONG)2 * 10 * 1000 * 1000);   /* 2 s per step */

    OdinSetLevel(0x0FFFU);  KeDelayExecutionThread(KernelMode, FALSE, &hold);
    OdinSetLevel(0x0600U);  KeDelayExecutionThread(KernelMode, FALSE, &hold);
    OdinSetLevel(0x0200U);  KeDelayExecutionThread(KernelMode, FALSE, &hold);
    OdinSetLevel(0x00C0U);  KeDelayExecutionThread(KernelMode, FALSE, &hold);
    OdinSetLevel(0x0002U);  KeDelayExecutionThread(KernelMode, FALSE, &hold);
    OdinSetLevel(0x0FFFU);

    OdinMark("P15_LadderDone");
}

VOID OdinBacklightUninit(VOID)
{
    if (g_CmdBuf != NULL)
    {
        MmFreeContiguousMemory(g_CmdBuf);
        g_CmdBuf = NULL;
    }

    if (g_DsiBase != NULL)
    {
        MmUnmapIoSpace((PVOID)g_DsiBase, ODIN_DSI0_MMIO_SIZE);
        g_DsiBase = NULL;
    }
}

static NTSTATUS OdinBacklightSendDcs51(_In_ ULONG Level12)
{
    if (g_DsiBase == NULL || g_CmdBuf == NULL)
    {
        return STATUS_DEVICE_NOT_READY;
    }

    if (Level12 < 0x0002U) Level12 = 0x0002U;
    if (Level12 > ODIN_BL_MAX_HW) Level12 = ODIN_BL_MAX_HW;

    ExAcquireFastMutex(&g_BlLock);

    //
    // Build the DCS 0x51 long write in the MSM memory command format (8 bytes):
    //   [0]=WC_L [1]=WC_H [2]=data type [3]=flags(Last|Long)
    //   [4..]=payload, padded with 0xFF up to a DWORD boundary
    // Panel is bl_ctrl_dcs + bl-inverted-dbv, so payload is [hi, lo].
    //
    PUCHAR p = (PUCHAR)g_CmdBuf;
    p[0] = 0x03;                                    // word count = 3
    p[1] = 0x00;
    p[2] = 0x39;                                    // MIPI_DCS_SET_DISPLAY_BRIGHTNESS (long)
    p[3] = 0xC0;                                    // BIT(7) last packet | BIT(6) long packet
    p[4] = 0x51;                                    // DCS 0x51
    p[5] = (UCHAR)((Level12 >> 8) & 0xFFU);
    p[6] = (UCHAR)(Level12 & 0xFFU);
    p[7] = 0xFF;
    KeMemoryBarrier();

    //
    // WRITE-ONLY FROM HERE ON. Not a single DSI register is read: a read of
    // DMA_FIFO_CTRL (0x50) has been observed to wedge the SoC with BlTest == 0,
    // i.e. with no command issued at all. The values Linux already programmed
    // (DMA_CTRL = 0x14000000 embedded mode, FIFO_CTRL = 0) are what we want, so
    // they are left untouched.
    //
    // Trigger select 0 => software trigger only, which is what the SW_TRIGGER
    // register below delivers, and no line-window scheduling is installed.
    //
    DsiWrite(DSI_DMA_SCHEDULE_CTRL,  0U);
    DsiWrite(DSI_DMA_SCHEDULE_CTRL2, 0U);
    DsiWrite(DSI_TRIG_CTRL,          0U);

    DsiWrite(DSI_DMA_CMD_OFFSET, (ULONG)g_CmdBufPa.QuadPart);
    DsiWrite(DSI_DMA_CMD_LENGTH, 8U);
    KeMemoryBarrier();

    OdinMark("BL_PRE_TRIG");
    DsiWrite(DSI_CMD_MODE_DMA_SW_TRIGGER, 1U);

    //
    // Give the command engine time to fetch and transmit (a full frame is
    // ~16.7 ms at 60 Hz).
    //
    KeStallExecutionProcessor(20000);
    DsiWrite(DSI_CMD_MODE_DMA_SW_TRIGGER, 0U);
    OdinMark("BL_POST_TRIG");

    if (InterlockedIncrement(&g_SendLogCount) <= 6)
    {
        OdinTrack(L"BL_SendDma", Level12);
    }

    ExReleaseFastMutex(&g_BlLock);
    return STATUS_SUCCESS;
}


//
// Register-FIFO transmit path (dsi_ctrl_hw_cmn_kickoff_fifo_command):
// the whole packet, header included, is pushed into DSI_TPG_DMA_FIFO through
// the TEST_PATTERN_GEN_CMD_DMA_INIT_VAL register. The command engine never
// fetches from memory, so nothing depends on the SMMU mapping of our buffer -
// which is the prime suspect for the wedge seen on the DMA path.
//
static NTSTATUS OdinBacklightSendDcs51Fifo(_In_ ULONG Level12)
{
    if (g_DsiBase == NULL)
    {
        return STATUS_DEVICE_NOT_READY;
    }

    if (Level12 < 0x0002U) Level12 = 0x0002U;
    if (Level12 > ODIN_BL_MAX_HW) Level12 = ODIN_BL_MAX_HW;

    ExAcquireFastMutex(&g_BlLock);

    //
    // 8-byte embedded packet: dword0 = header (WC = 3, DT = 0x39, flags = Last|Long)
    //                          dword1 = 0x51, DBV_hi, DBV_lo, 0xFF pad
    //
    ULONG d0 = 0x00000003UL | (0x39UL << 16) | (0xC0UL << 24);
    ULONG d1 = 0x51UL | (((Level12 >> 8) & 0xFFUL) << 8) |
               ((Level12 & 0xFFUL) << 16) | 0xFF000000UL;

    DsiWrite(DSI_TEST_PATTERN_GEN_CTRL, 0U);
    DsiWrite(DSI_TPG_DMA_FIFO_RESET, 1U);
    KeStallExecutionProcessor(10);
    DsiWrite(DSI_TPG_DMA_FIFO_RESET, 0U);

    DsiWrite(DSI_TEST_PATTERN_GEN_CTRL, (1U << 1) | (1U << 2) | (3U << 16));
    DsiWrite(DSI_TEST_PATTERN_GEN_CMD_DMA_INIT_VAL, d0);
    DsiWrite(DSI_TEST_PATTERN_GEN_CMD_DMA_INIT_VAL, d1);

    DsiWrite(DSI_COMMAND_MODE_DMA_CTRL, 0x14000000UL);  // embedded mode, no broadcast
    DsiWrite(DSI_DMA_CMD_LENGTH, 8U);
    KeMemoryBarrier();

    OdinMark("BL_PRE_TRIG_F");
    DsiWrite(DSI_CMD_MODE_DMA_SW_TRIGGER, 1U);
    KeStallExecutionProcessor(20000);
    DsiWrite(DSI_CMD_MODE_DMA_SW_TRIGGER, 0U);
    OdinMark("BL_POST_TRIG_F");

    if (InterlockedIncrement(&g_SendLogCount) <= 6)
    {
        OdinTrack(L"BL_SendFifo", Level12);
    }

    ExReleaseFastMutex(&g_BlLock);
    return STATUS_SUCCESS;
}

// =========================================================================
// Stage 2B-1: read-only audit of the live MDP/SDE pipeline.
// Everything here is a read. It tells us whether firmware's MDP is still
// scanning out (frame counter advancing, line counter live) and how the
// command-mode interface / TE path is configured, which is the prerequisite
// for ever taking the pipeline over from the driver.
// =========================================================================

static VOID OdinMdpAudit(VOID)
{
    PHYSICAL_ADDRESS pa;
    pa.QuadPart = (LONGLONG)ODIN_MDP_PHYS_BASE;

    PVOID base = MmMapIoSpaceEx(pa, ODIN_MDP_MMIO_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
    if (base == NULL)
    {
        OdinTrack(L"MDP_MapFail", 1);
        return;
    }

    volatile UCHAR* mdp  = (volatile UCHAR*)base;
    volatile UCHAR* ctl0 = mdp + ODIN_MDP_CTL0_OFF;
    volatile UCHAR* intf = mdp + ODIN_MDP_INTF0_OFF;

    OdinTrack(L"MDP_CtlTop",  READ_REGISTER_ULONG((volatile ULONG*)(ctl0 + CTL_TOP)));
    OdinTrack(L"MDP_IntfEn",  READ_REGISTER_ULONG((volatile ULONG*)(intf + INTF_TIMING_ENGINE_EN)));
    OdinTrack(L"MDP_IntfCfg", READ_REGISTER_ULONG((volatile ULONG*)(intf + INTF_CONFIG)));
    OdinTrack(L"MDP_IntfSt",  READ_REGISTER_ULONG((volatile ULONG*)(intf + INTF_STATUS)));
    OdinTrack(L"MDP_TearEn",  READ_REGISTER_ULONG((volatile ULONG*)(intf + INTF_TEAR_TEAR_CHECK_EN)));

    ULONG frame0 = READ_REGISTER_ULONG((volatile ULONG*)(intf + INTF_FRAME_COUNT));
    ULONG line0  = READ_REGISTER_ULONG((volatile ULONG*)(intf + INTF_LINE_COUNT));
    ULONG tline0 = READ_REGISTER_ULONG((volatile ULONG*)(intf + INTF_TEAR_LINE_COUNT));
    ULONG tout0  = READ_REGISTER_ULONG((volatile ULONG*)(intf + INTF_TEAR_OUT_LINE_COUNT));

    KeStallExecutionProcessor(20 * 1000);

    ULONG frame1 = READ_REGISTER_ULONG((volatile ULONG*)(intf + INTF_FRAME_COUNT));
    ULONG line1  = READ_REGISTER_ULONG((volatile ULONG*)(intf + INTF_LINE_COUNT));
    ULONG tline1 = READ_REGISTER_ULONG((volatile ULONG*)(intf + INTF_TEAR_LINE_COUNT));

    OdinTrack(L"MDP_Frm0",  frame0);
    OdinTrack(L"MDP_Frm1",  frame1);
    OdinTrack(L"MDP_Line0", line0);
    OdinTrack(L"MDP_Line1", line1);
    OdinTrack(L"MDP_TLine0", tline0);
    OdinTrack(L"MDP_TLine1", tline1);
    OdinTrack(L"MDP_TOut0", tout0);

    MmUnmapIoSpace(base, ODIN_MDP_MMIO_SIZE);

    //
    // APSS watchdog: is firmware's dog still armed? If so a hung SoC would reset
    // by itself and the whole test loop could be unattended.
    //
    PHYSICAL_ADDRESS wpa;
    wpa.QuadPart = (LONGLONG)ODIN_WDT_PHYS_BASE;
    PVOID wbase = MmMapIoSpaceEx(wpa, ODIN_WDT_MMIO_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
    if (wbase != NULL)
    {
        volatile UCHAR* wdt = (volatile UCHAR*)wbase;
        OdinTrack(L"WDT_Status", READ_REGISTER_ULONG((volatile ULONG*)(wdt + WDT_STATUS)));
        OdinTrack(L"WDT_En",     READ_REGISTER_ULONG((volatile ULONG*)(wdt + WDT_EN)));
        OdinTrack(L"WDT_Bite",   READ_REGISTER_ULONG((volatile ULONG*)(wdt + WDT_BITE_TIME)));
        OdinTrack(L"WDT_Bark",   READ_REGISTER_ULONG((volatile ULONG*)(wdt + WDT_BARK_TIME)));
        MmUnmapIoSpace(wbase, ODIN_WDT_MMIO_SIZE);
    }
}

// =========================================================================
// Configuration: HKLM\SYSTEM\CurrentControlSet\Services\QCDX\Parameters\BlTest
//   <absent>    = 2, i.e. the production behaviour below (native panel brightness
//                 driven by Windows through DXGK_BRIGHTNESS_INTERFACE_2)
//   2           = same thing, stated explicitly
//   1           = one single DCS 0x51 write at the first present (manual experiment)
//   0           = never touch the panel; the adapter stays exactly as stable as Stage 1
//   >2          = diagnostic probes (3,4,5,6,7,8,9,10,11,12,13,14,15)
// =================================================================================================================================

VOID OdinBacklightLoadConfig(VOID)
{
    UNICODE_STRING keyName;
    OBJECT_ATTRIBUTES oa;
    HANDLE hKey = NULL;
    ULONG value = 2;    // default: brightness is on, no registry tuning needed

    RtlInitUnicodeString(&keyName,
        L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\QCDX\\Parameters");
    InitializeObjectAttributes(&oa, &keyName,
        OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);

    if (NT_SUCCESS(ZwOpenKey(&hKey, KEY_READ, &oa)))
    {
        UCHAR buf[sizeof(KEY_VALUE_PARTIAL_INFORMATION) + sizeof(ULONG)];
        UNICODE_STRING valName;
        ULONG len = 0;

        RtlZeroMemory(buf, sizeof(buf));
        RtlInitUnicodeString(&valName, L"BlTest");
        if (NT_SUCCESS(ZwQueryValueKey(hKey, &valName, KeyValuePartialInformation,
                                       buf, sizeof(buf), &len)))
        {
            KEY_VALUE_PARTIAL_INFORMATION* info = (KEY_VALUE_PARTIAL_INFORMATION*)buf;
            if (info->Type == REG_DWORD && info->DataLength >= sizeof(ULONG))
            {
                value = *(ULONG*)info->Data;
            }
        }

        RtlZeroMemory(buf, sizeof(buf));
        RtlInitUnicodeString(&valName, L"BlDeadmanSec");
        if (NT_SUCCESS(ZwQueryValueKey(hKey, &valName, KeyValuePartialInformation,
                                       buf, sizeof(buf), &len)))
        {
            KEY_VALUE_PARTIAL_INFORMATION* info = (KEY_VALUE_PARTIAL_INFORMATION*)buf;
            if (info->Type == REG_DWORD && info->DataLength >= sizeof(ULONG))
            {
                g_DeadmanSec = *(ULONG*)info->Data;
            }
        }
        ZwClose(hKey);
    }

    g_BlTest = value;
    g_BlAuditReads = (value == 3);

    // The probe test flag can be overridden from C:\Windows\mesa\odincfg.txt so
    // that a round never needs a registry edit (a hivexsh-rewritten SYSTEM hive
    // is rejected at boot on this build).
    {
        ULONG ov = OdinCfgDword("bltest", 0xFFFFFFFFu);
        if (ov != 0xFFFFFFFFu)
        {
            value = ov;
            g_BlTest = ov;
            g_BlAuditReads = (ov == 3);
            OdinTrack(L"BL_Ovr", ov);
        }
    }

    OdinTrack(L"BL_Test", g_BlTest);
    OdinTrack(L"BL_DeadmanSec", g_DeadmanSec);

    if (g_DeadmanSec != 0)
    {
        OdinConsumeDeadmanReg();
    }
}

// ---------------------------------------------------------------------------
// Deadman switch.
//
// The DSI experiments can deadlock the display pipeline. Two very different
// things can then be true: (a) only the display pipeline is wedged and the
// rest of the kernel (8 cores) is still alive, or (b) the whole SoC is gone.
// If (a) holds, this thread still runs on another core and can force a reboot,
// which turns every risky test boot into a self-terminating one. Either way the
// thread's log line tells us which case we are in.
// ---------------------------------------------------------------------------
static VOID OdinDeadmanThread(_In_ PVOID Context)
{
    LARGE_INTEGER delay;

    UNREFERENCED_PARAMETER(Context);

    delay.QuadPart = -((LONGLONG)g_DeadmanSec * 10 * 1000 * 1000);
    KeDelayExecutionThread(KernelMode, FALSE, &delay);

    OdinTrack(L"BL_DeadmanFired", g_DeadmanSec);

    //
    // Bugcheck: resets the SoC without writing a crash dump to the (dirty)
    // Windows volume. The code 0x0D1D0001 is ours so the dump, if any, is
    // trivially identifiable.
    //
    KeBugCheckEx(0x0D1D0001, (ULONG_PTR)g_BlTest, (ULONG_PTR)g_DeadmanSec, 0, 0);
}

//
// Consume the deadman request: zero it in the registry immediately so that a
// reboot landing back in Windows cannot start an endless bugcheck/reset loop.
//
static VOID OdinConsumeDeadmanReg(VOID)
{
    UNICODE_STRING keyName, valName;
    OBJECT_ATTRIBUTES oa;
    HANDLE hKey = NULL;
    ULONG zero = 0;

    RtlInitUnicodeString(&keyName,
        L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\QCDX\\Parameters");
    InitializeObjectAttributes(&oa, &keyName,
        OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);

    if (!NT_SUCCESS(ZwOpenKey(&hKey, KEY_SET_VALUE, &oa)))
    {
        return;
    }

    RtlInitUnicodeString(&valName, L"BlDeadmanSec");
    ZwSetValueKey(hKey, &valName, 0, REG_DWORD, &zero, sizeof(zero));
    ZwFlushKey(hKey);   // must be on disk: otherwise the next boot re-arms it
    ZwClose(hKey);
}

static VOID OdinDeadmanStart(VOID)
{
    HANDLE hThread = NULL;

    if (g_DeadmanSec == 0)
    {
        return;
    }
    if (g_DeadmanThread != NULL)
    {
        return;
    }

    if (NT_SUCCESS(PsCreateSystemThread(&hThread, THREAD_ALL_ACCESS, NULL, NULL, NULL,
                                        OdinDeadmanThread, NULL)))
    {
        ObReferenceObjectByHandle(hThread, THREAD_ALL_ACCESS, NULL, KernelMode,
                                  &g_DeadmanThread, NULL);
        ZwClose(hThread);
        OdinTrack(L"BL_DeadmanArmed", g_DeadmanSec);
    }
    else
    {
        OdinTrack(L"BL_DeadmanFail", 1);
    }
}

VOID OdinBacklightTestOnce(VOID)
{
    static volatile LONG s_Done = 0;

    if (g_BlTest != 1 && g_BlTest != 4)
    {
        return;
    }
    if (InterlockedExchange(&s_Done, 1) != 0)
    {
        return;
    }

    //
    // Deliberately very dim (0x0060 ~ 2%): if the panel follows the value the
    // screen goes almost black, if the screen instead jumps to maximum the panel
    // is being reset by our write rather than obeying it.
    //
    OdinMark("BL_TEST_ENTER");
    NTSTATUS st;
    if (g_BlTest == 8)
    {
        st = OdinBacklightSendDcs51Trig(0x0060);
    }
    else if (g_BlTest == 4)
    {
        st = OdinBacklightSendDcs51Fifo(0x0060);
    }
    else
    {
        st = OdinBacklightSendDcs51(0x0060);
    }
    OdinTrack(L"BL_TestSend", (ULONG)st);
}


//
// Brightness requests are queued, never executed inline.
//
// Earlier experiments proved that touching the DSI while a frame is being
// presented wedges the whole SoC, so SetBrightness (which WDDM may call from any
// context, including inside a present) only records the target level and signals
// this worker. The worker owns the very first twenty seconds of boot settling and
// then performs one DSI write per request, in a plain system thread - the only
// context that has ever been safe.
//
static VOID OdinLevelWorker(_In_ PVOID Context)
{
    LARGE_INTEGER settle;
    UNREFERENCED_PARAMETER(Context);

    settle.QuadPart = -((LONGLONG)20 * 10 * 1000 * 1000);
    KeDelayExecutionThread(KernelMode, FALSE, &settle);

    OdinMark("BL_WorkerUp");

    for (;;)
    {
        KeWaitForSingleObject(&g_LevelEvent, Executive, KernelMode, FALSE, NULL);
        KeClearEvent(&g_LevelEvent);

        for (;;)
        {
            LONG pending = (LONG)InterlockedExchange(&g_PendingLevel, -1);
            if (pending < 0)
            {
                break;
            }
            OdinMdpIdleEnable();
            OdinSetLevel((ULONG)pending);
        }
    }
}

static VOID OdinLevelWorkerStart(VOID)
{
    HANDLE hThread = NULL;

    if (InterlockedCompareExchange(&g_WorkerUp, 1, 0) != 0)
    {
        return;
    }

    KeInitializeEvent(&g_LevelEvent, NotificationEvent, FALSE);

    if (NT_SUCCESS(PsCreateSystemThread(&hThread, THREAD_ALL_ACCESS, NULL, NULL, NULL,
                                        OdinLevelWorker, NULL)))
    {
        ObReferenceObjectByHandle(hThread, THREAD_ALL_ACCESS, NULL, KernelMode,
                                  &g_LevelThread, NULL);
        ZwClose(hThread);
        OdinMark("BL_WorkerArmed");
    }
    else
    {
        OdinMark("BL_WorkerFail");
    }
}

static VOID OdinRequestLevel(_In_ ULONG Level12)
{
    InterlockedExchange(&g_PendingLevel, (LONG)Level12);
    KeSetEvent(&g_LevelEvent, 0, FALSE);
}

// =========================================================================
// WDDM DXGK_BRIGHTNESS_INTERFACE / DXGK_BRIGHTNESS_INTERFACE_2 callbacks
// =========================================================================

static VOID OdinBlRef(_In_ PVOID Context)
{
    UNREFERENCED_PARAMETER(Context);
}

static VOID OdinBlDeref(_In_ PVOID Context)
{
    UNREFERENCED_PARAMETER(Context);
}

static NTSTATUS OdinBlGetPossible(
    _In_  PVOID  Context,
    _In_  ULONG  BufferSize,
    _Out_ PUCHAR LevelCount,
    _Out_writes_bytes_to_(BufferSize, *LevelCount) PUCHAR BrightnessLevels)
{
    UNREFERENCED_PARAMETER(Context);

    if (LevelCount == NULL || BrightnessLevels == NULL)
    {
        return STATUS_INVALID_PARAMETER;
    }

    const UCHAR kLevels = 101; // 0..100 inclusive
    if (BufferSize < kLevels)
    {
        *LevelCount = kLevels;
        return STATUS_BUFFER_TOO_SMALL;
    }

    for (UCHAR i = 0; i < kLevels; ++i)
    {
        BrightnessLevels[i] = i;
    }
    *LevelCount = kLevels;
    return STATUS_SUCCESS;
}

static NTSTATUS OdinBlSet(
    _In_ PVOID Context,
    _In_ UCHAR Brightness)
{
    UNREFERENCED_PARAMETER(Context);

    if (Brightness > 100)
    {
        Brightness = 100;
    }

    // Perceptual (quadratic) curve for OLED: 0% -> 0x0018, 50% -> ~0x0410, 100% -> 0x0FFF
    ULONG b = (ULONG)Brightness;
    ULONG hwLevel = ODIN_BL_MIN_HW + ((b * b * (ODIN_BL_MAX_HW - ODIN_BL_MIN_HW)) / 10000U);

    g_CurrentBrightness = Brightness;
    OdinRequestLevel(hwLevel);

    {
        LONG n = InterlockedIncrement(&g_SetLogCount);
        OdinTrack(L"BL_SetCount", (ULONG)n);      /* last line = total calls */
        if (n <= 8)
        {
            OdinTrack(L"BL_SetPct", b);
            OdinTrack(L"BL_SetHw", hwLevel);
        }
    }

    return STATUS_SUCCESS;
}

static NTSTATUS OdinBlGet(
    _In_  PVOID  Context,
    _Out_ PUCHAR Brightness)
{
    UNREFERENCED_PARAMETER(Context);
    if (Brightness == NULL)
    {
        return STATUS_INVALID_PARAMETER;
    }
    *Brightness = g_CurrentBrightness;
    return STATUS_SUCCESS;
}

static NTSTATUS OdinBlGetCaps(
    _In_  PVOID                 Context,
    _Out_ DXGK_BRIGHTNESS_CAPS* BrightnessCaps)
{
    UNREFERENCED_PARAMETER(Context);
    if (BrightnessCaps == NULL)
    {
        return STATUS_INVALID_PARAMETER;
    }
    RtlZeroMemory(BrightnessCaps, sizeof(*BrightnessCaps));
    return STATUS_SUCCESS;
}

static NTSTATUS OdinBlSetState(
    _In_ PVOID                  Context,
    _In_ DXGK_BRIGHTNESS_STATE* BrightnessState)
{
    UNREFERENCED_PARAMETER(Context);
    UNREFERENCED_PARAMETER(BrightnessState);
    return STATUS_SUCCESS;
}

static NTSTATUS OdinBlSetOptimization(
    _In_ PVOID                             Context,
    _In_ DXGK_BACKLIGHT_OPTIMIZATION_LEVEL OptimizationLevel)
{
    UNREFERENCED_PARAMETER(Context);
    UNREFERENCED_PARAMETER(OptimizationLevel);
    return STATUS_SUCCESS;
}

static NTSTATUS OdinBlGetReduction(
    _In_  PVOID                Context,
    _Out_ DXGK_BACKLIGHT_INFO* BacklightInfo)
{
    UNREFERENCED_PARAMETER(Context);
    if (BacklightInfo == NULL)
    {
        return STATUS_INVALID_PARAMETER;
    }
    RtlZeroMemory(BacklightInfo, sizeof(*BacklightInfo));
    return STATUS_SUCCESS;
}

static __forceinline BOOLEAN OdinGuidEq(_In_ const GUID* A, _In_ const GUID* B)
{
    return (BOOLEAN)(RtlCompareMemory(A, B, sizeof(GUID)) == sizeof(GUID));
}

NTSTATUS OdinQueryBrightnessInterface(
    _In_    VOID*            pDeviceContext,
    _Inout_ PQUERY_INTERFACE QueryInterface)
{
    if (QueryInterface == NULL || QueryInterface->InterfaceType == NULL || QueryInterface->Interface == NULL)
    {
        return STATUS_INVALID_PARAMETER;
    }

    if (g_BlTest < 2)
    {
        //
        // Not enabled: Windows must not drive the panel yet (any DCS write while
        // the MDP command-mode stream is owned by firmware deadlocks the SoC).
        //
        OdinMark("BL_QI_Denied");
        return STATUS_NOT_SUPPORTED;
    }

    if (OdinGuidEq(QueryInterface->InterfaceType, &GUID_DEVINTERFACE_BRIGHTNESS_2) &&
        QueryInterface->Size >= sizeof(DXGK_BRIGHTNESS_INTERFACE_2) &&
        QueryInterface->Version >= DXGK_BRIGHTNESS_INTERFACE_VERSION_2)
    {
        DXGK_BRIGHTNESS_INTERFACE_2* iface = (DXGK_BRIGHTNESS_INTERFACE_2*)QueryInterface->Interface;
        iface->Size                     = sizeof(DXGK_BRIGHTNESS_INTERFACE_2);
        iface->Version                  = DXGK_BRIGHTNESS_INTERFACE_VERSION_2;
        iface->Context                  = pDeviceContext;
        iface->InterfaceReference       = OdinBlRef;
        iface->InterfaceDereference     = OdinBlDeref;
        iface->GetPossibleBrightness    = OdinBlGetPossible;
        iface->SetBrightness            = OdinBlSet;
        iface->GetBrightness            = OdinBlGet;
        iface->GetBrightnessCaps        = OdinBlGetCaps;
        iface->SetBrightnessState       = OdinBlSetState;
        iface->SetBacklightOptimization = OdinBlSetOptimization;
        iface->GetBacklightReduction    = OdinBlGetReduction;
        OdinMark("BL_QI_V2");
        return STATUS_SUCCESS;
    }

    if (OdinGuidEq(QueryInterface->InterfaceType, &GUID_DEVINTERFACE_BRIGHTNESS) &&
        QueryInterface->Size >= sizeof(DXGK_BRIGHTNESS_INTERFACE) &&
        QueryInterface->Version >= DXGK_BRIGHTNESS_INTERFACE_VERSION_1)
    {
        DXGK_BRIGHTNESS_INTERFACE* iface = (DXGK_BRIGHTNESS_INTERFACE*)QueryInterface->Interface;
        iface->Size                  = sizeof(DXGK_BRIGHTNESS_INTERFACE);
        iface->Version               = DXGK_BRIGHTNESS_INTERFACE_VERSION_1;
        iface->Context               = pDeviceContext;
        iface->InterfaceReference    = OdinBlRef;
        iface->InterfaceDereference  = OdinBlDeref;
        iface->GetPossibleBrightness = OdinBlGetPossible;
        iface->SetBrightness         = OdinBlSet;
        iface->GetBrightness         = OdinBlGet;
        OdinMark("BL_QI_V1");
        return STATUS_SUCCESS;
    }

    return STATUS_NOT_SUPPORTED;
}
