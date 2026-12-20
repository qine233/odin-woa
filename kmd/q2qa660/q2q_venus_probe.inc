/* SPDX-License-Identifier: GPL-2.0-only
 * Venus video core (SM8350 iris / VPU2, PAS 9) bring-up probe.
 *
 * Runs once at the end of gpu_bo_after_fw_init() in PASSIVE context.
 * Step 1: verify the Venus firmware file and ask qcpil (\??\PIL) to load
 *         PAS 9 (GUID a5fa4c42-185d-48e8-bf69-50ceaa8e0d82) and auth+reset it.
 *         The PIL handle is retained until reboot (same rule as the zap load).
 * Step 2: program the SM8350 video clock/power tree as Linux iris_vpu2 does:
 *         MVS0C_GDSC (videocc 0xbf8), bus/core resets, video_pll0 (0x42c),
 *         mvs0_clk_src RCG (0xb94), GCC_VIDEO_AXI0_CLK (gcc 0x28010),
 *         VIDEO_CC_MVS0C_CLK (0xc34), MVS0_GDSC (0xd18), VIDEO_CC_MVS0_CLK (0xd34).
 *         Every read/write step is journalled before/after with bounded polls.
 * Step 3: read back wrapper/CPU/TZ/AON registers into the journal.
 * Nothing here is fatal to the GPU bring-up: failures are only journalled.
 */
#ifndef Q2Q_VENUS_PROBE_INC
#define Q2Q_VENUS_PROBE_INC

#define Q2Q_VENUS_PA            0x0AA00000ULL
#define Q2Q_VENUS_LEN           0x00100000UL
#define Q2Q_VIDEOCC_PA          0x0ABF0000ULL
#define Q2Q_VIDEOCC_LEN         0x00010000UL
#define Q2Q_GCC_VIDEO_PA        0x00128000ULL
#define Q2Q_GCC_VIDEO_LEN       0x00001000UL

/* GCC video branch/reset (linux gcc-sm8350.c): reg 0x28010, bit0 enable, bit2 ARES */
#define Q2Q_GCC_VIDEO_AXI0_OFF  0x010UL
/* videocc registers (linux videocc-sm8350.c) */
#define Q2Q_VCC_MVS0C_GDSC      0x0BF8UL
#define Q2Q_VCC_MVS0_GDSC       0x0D18UL
#define Q2Q_VCC_MVS0C_CLK       0x0C34UL   /* bit0 enable, bit2 ARES, bit31 CLK_OFF */
#define Q2Q_VCC_MVS0_CLK        0x0D34UL
#define Q2Q_VCC_MVS0_SRC_CMD    0x0B94UL   /* CMD_RCGR */
#define Q2Q_VCC_MVS0_SRC_CFG    0x0B98UL   /* CFG_RCGR = +0x04 */
#define Q2Q_VCC_MVS0_DIV        0x0D54UL
#define Q2Q_VCC_MVS0C_DIV2      0x0C54UL
#define Q2Q_VCC_PLL0            0x042CUL

/* Lucid/Trion alpha PLL register offsets (clk-alpha-pll.c) */
#define Q2Q_PLL_MODE            0x00UL     /* bit0 OUTCTRL, bit2 RESET_N, bit11 PCAL_DONE, bit31 LOCK_DET */
#define Q2Q_PLL_L_VAL           0x04UL
#define Q2Q_PLL_CAL_L_VAL       0x08UL
#define Q2Q_PLL_USER_CTL        0x0CUL     /* bits0..2 OUT mask */
#define Q2Q_PLL_USER_CTL_U      0x10UL
#define Q2Q_PLL_CONFIG_CTL      0x18UL
#define Q2Q_PLL_CONFIG_CTL_U    0x1CUL
#define Q2Q_PLL_CONFIG_CTL_U1   0x20UL
#define Q2Q_PLL_TEST_CTL_U1     0x2CUL
#define Q2Q_PLL_OPMODE          0x38UL
#define Q2Q_PLL_ALPHA_VAL       0x40UL

/* Venus wrapper/CPU blocks inside the 1 MiB region */
#define Q2Q_VEN_CPU_CS_BASE     0x000A0000UL
#define Q2Q_VEN_CPU_CTRL_STATUS (Q2Q_VEN_CPU_CS_BASE + 0x4CUL)
#define Q2Q_VEN_WRAPPER_BASE    0x000B0000UL
#define Q2Q_VEN_TZ_BASE         0x000C0000UL
#define Q2Q_VEN_AON_BASE        0x000E0000UL

typedef struct {
    HANDLE PilFile;
    IO_STATUS_BLOCK Iosb;
    Q2Q_PIL_LOAD Request;
    ULONGLONG Output;
    ULONG AuthWord;
    BOOLEAN Attempted;
} Q2Q_VENUS_PIL;

static Q2Q_VENUS_PIL *VenusPil;
static BOOLEAN VenusProbeDone;
static const GUID VenusPasGuid = {
    0xa5fa4c42, 0x185d, 0x48e8,
    { 0xbf, 0x69, 0x50, 0xce, 0xaa, 0x8e, 0x0d, 0x82 }
};
static const WCHAR VenusFwPath[] =
    L"\\??\\C:\\Windows\\System32\\drivers\\qcvss8350.mbn";

static ULONG venus_rd(volatile ULONG *base, ULONG off)
{
    return READ_REGISTER_ULONG((volatile ULONG *)((PUCHAR)base + off));
}

static VOID venus_wr(volatile ULONG *base, ULONG off, ULONG value)
{
    WRITE_REGISTER_ULONG((volatile ULONG *)((PUCHAR)base + off), value);
}

static BOOLEAN venus_poll_set(volatile ULONG *base, ULONG off, ULONG mask, ULONG tries)
{
    ULONG i;
    for (i = 0; i < tries; ++i) {
        if (venus_rd(base, off) & mask) return TRUE;
        KeStallExecutionProcessor(1);
    }
    return (venus_rd(base, off) & mask) != 0;
}

static BOOLEAN venus_poll_clear(volatile ULONG *base, ULONG off, ULONG mask, ULONG tries)
{
    ULONG i;
    for (i = 0; i < tries; ++i) {
        if (!(venus_rd(base, off) & mask)) return TRUE;
        KeStallExecutionProcessor(1);
    }
    return (venus_rd(base, off) & mask) == 0;
}

static NTSTATUS venus_wait_io(HANDLE handle, NTSTATUS submitted, IO_STATUS_BLOCK *iosb)
{
    LARGE_INTEGER timeout;
    NTSTATUS status;
    if (submitted == STATUS_PENDING ||
        (NT_SUCCESS(submitted) && iosb->Status == STATUS_PENDING)) {
        timeout.QuadPart = -10LL * 1000 * 1000 * 10;   /* 10 seconds */
        status = ZwWaitForSingleObject(handle, FALSE, &timeout);
        if (!NT_SUCCESS(status)) return status;
    } else if (!NT_SUCCESS(submitted)) {
        return submitted;
    }
    if (iosb->Status == STATUS_PENDING) return STATUS_TIMEOUT;
    return iosb->Status;
}

static NTSTATUS venus_file_open(PCWSTR name, ACCESS_MASK access, ULONG share,
                                HANDLE *handle, IO_STATUS_BLOCK *iosb, ULONG create_options)
{
    UNICODE_STRING path;
    OBJECT_ATTRIBUTES attributes;
    RtlInitUnicodeString(&path, name);
    InitializeObjectAttributes(&attributes, &path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    *handle = NULL;
    iosb->Status = STATUS_PENDING;
    iosb->Information = 0;
    return ZwCreateFile(handle, access | SYNCHRONIZE, &attributes, iosb, NULL,
        FILE_ATTRIBUTE_NORMAL, share, FILE_OPEN, create_options, NULL, 0);
}

static VOID venus_pil_load_authreset(VOID)
{
    HANDLE file = NULL;
    IO_STATUS_BLOCK iosb;
    FILE_STANDARD_INFORMATION fsi;
    UCHAR header[16];
    LARGE_INTEGER offset;
    NTSTATUS status, submitted;
    ULONG bytes;

    RtlZeroMemory(&fsi, sizeof(fsi));
    RtlZeroMemory(header, sizeof(header));
    status = venus_file_open(VenusFwPath, FILE_READ_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
                             &file, &iosb, FILE_NON_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT);
    trace_val("venus_fw_open", status, 0);
    if (!NT_SUCCESS(status)) return;

    status = venus_wait_io(file, status, &iosb);
    trace_val("venus_fw_open_done", status, iosb.Information);
    if (!NT_SUCCESS(status)) goto close_file;

    status = ZwQueryInformationFile(file, &iosb, &fsi, sizeof(fsi), FileStandardInformation);
    trace_val("venus_fw_size_api", status, (ULONGLONG)fsi.EndOfFile.QuadPart);
    status = venus_wait_io(file, status, &iosb);
    trace_val("venus_fw_size", status, (ULONGLONG)fsi.EndOfFile.QuadPart);

    offset.QuadPart = 0;
    status = ZwReadFile(file, NULL, NULL, NULL, &iosb, header, sizeof(header), &offset, NULL);
    status = venus_wait_io(file, status, &iosb);
    trace_val("venus_fw_header", status,
        ((ULONGLONG)header[3] << 24) | ((ULONGLONG)header[2] << 16) |
        ((ULONGLONG)header[1] << 8) | header[0]);

    VenusPil = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*VenusPil), 'sneV');
    if (!VenusPil) { trace_val("venus_pil_alloc", STATUS_INSUFFICIENT_RESOURCES, 0); goto close_file; }
    status = venus_file_open(L"\\??\\PIL", FILE_READ_DATA | FILE_WRITE_DATA,
                             FILE_SHARE_READ | FILE_SHARE_WRITE, &VenusPil->PilFile,
                             &VenusPil->Iosb, FILE_NON_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT);
    trace_val("venus_pil_open", status, 0);
    if (!NT_SUCCESS(status)) { VenusPil->PilFile = NULL; goto close_file; }
    status = venus_wait_io(VenusPil->PilFile, status, &VenusPil->Iosb);
    trace_val("venus_pil_open_done", status, VenusPil->Iosb.Information);
    if (!NT_SUCCESS(status)) goto close_file;

    VenusPil->Request.Subsystem = VenusPasGuid;
    VenusPil->Request.PasId = 9;
    bytes = (ULONG)sizeof(VenusFwPath);
    if (bytes > sizeof(VenusPil->Request.Path)) bytes = sizeof(VenusPil->Request.Path);
    RtlCopyMemory(VenusPil->Request.Path, VenusFwPath, bytes);
    VenusPil->Request.Path[ARRAYSIZE(VenusPil->Request.Path) - 1] = L'\0';

    trace_val("venus_pil_load_attempted_pas", STATUS_SUCCESS, VenusPil->Request.PasId);
    VenusPil->Attempted = TRUE;
    VenusPil->Output = 0;
    VenusPil->Iosb.Status = STATUS_PENDING;
    VenusPil->Iosb.Information = 0;
    submitted = ZwDeviceIoControlFile(VenusPil->PilFile, NULL, NULL, NULL, &VenusPil->Iosb,
        0x9c41241cU, &VenusPil->Request, sizeof(VenusPil->Request),
        &VenusPil->Output, sizeof(VenusPil->Output));
    trace_val("venus_pil_load_submitted", submitted, 0);
    status = venus_wait_io(VenusPil->PilFile, submitted, &VenusPil->Iosb);
    trace_val("venus_pil_load_done", status, VenusPil->Iosb.Information);
    trace_val("venus_pil_load_output", status, VenusPil->Output);
    if (!NT_SUCCESS(status) || VenusPil->Output == 0) {
        trace_val("venus_pil_load_rejected", status, VenusPil->Output);
        goto close_file;
    }

    VenusPil->AuthWord = 0;
    VenusPil->Iosb.Status = STATUS_PENDING;
    VenusPil->Iosb.Information = 0;
    submitted = ZwDeviceIoControlFile(VenusPil->PilFile, NULL, NULL, NULL, &VenusPil->Iosb,
        0x9c412410U, &VenusPil->AuthWord, sizeof(VenusPil->AuthWord),
        &VenusPil->AuthWord, sizeof(VenusPil->AuthWord));
    trace_val("venus_pil_auth_submitted", submitted, 0);
    status = venus_wait_io(VenusPil->PilFile, submitted, &VenusPil->Iosb);
    trace_val("venus_pil_auth_done", status, VenusPil->Iosb.Information);
    trace_val("venus_pil_auth_word", status, VenusPil->AuthWord);
    trace_val("venus_pil_handles_retained", status, 1);
    if (file) ZwClose(file);
    return;

close_file:
    if (file) ZwClose(file);
}

static NTSTATUS venus_pll0_enable(volatile ULONG *vid)
{
    ULONG mode = venus_rd(vid, Q2Q_VCC_PLL0 + Q2Q_PLL_MODE);
    ULONG opmode = venus_rd(vid, Q2Q_VCC_PLL0 + Q2Q_PLL_OPMODE);
    ULONG uctl;
    trace_val("venus_pll0_before_mode", STATUS_SUCCESS, mode);
    trace_val("venus_pll0_before_opmode", STATUS_SUCCESS, opmode);
    if ((mode & 1U) && (opmode & 1U)) {
        trace_val("venus_pll0_already_enabled", STATUS_SUCCESS, mode);
        return STATUS_SUCCESS;
    }
    /* mainline video_pll0_config: 19.2 MHz * 37.5 = 720 MHz, Lucid 5LPE */
    venus_wr(vid, Q2Q_VCC_PLL0 + Q2Q_PLL_L_VAL, 0x25U);
    venus_wr(vid, Q2Q_VCC_PLL0 + Q2Q_PLL_CAL_L_VAL, 0x44U);
    venus_wr(vid, Q2Q_VCC_PLL0 + Q2Q_PLL_ALPHA_VAL, 0x8000U);
    venus_wr(vid, Q2Q_VCC_PLL0 + Q2Q_PLL_CONFIG_CTL, 0x20485699U);
    venus_wr(vid, Q2Q_VCC_PLL0 + Q2Q_PLL_CONFIG_CTL_U, 0x00002261U);
    venus_wr(vid, Q2Q_VCC_PLL0 + Q2Q_PLL_CONFIG_CTL_U1, 0x2a9a699cU);
    venus_wr(vid, Q2Q_VCC_PLL0 + Q2Q_PLL_USER_CTL_U, 0x00000805U);
    venus_wr(vid, Q2Q_VCC_PLL0 + Q2Q_PLL_TEST_CTL_U1, 0x01800000U);
    mode = venus_rd(vid, Q2Q_VCC_PLL0 + Q2Q_PLL_MODE);
    mode |= (1U << 23);                                            /* PLL_UPDATE_BYPASS */
    venus_wr(vid, Q2Q_VCC_PLL0 + Q2Q_PLL_MODE, mode & ~1U);        /* OUTCTRL off */
    venus_wr(vid, Q2Q_VCC_PLL0 + Q2Q_PLL_OPMODE, 0U);              /* STANDBY */
    mode = venus_rd(vid, Q2Q_VCC_PLL0 + Q2Q_PLL_MODE);
    venus_wr(vid, Q2Q_VCC_PLL0 + Q2Q_PLL_MODE, mode | 4U);         /* RESET_N */
    mode = venus_rd(vid, Q2Q_VCC_PLL0 + Q2Q_PLL_MODE);
    venus_wr(vid, Q2Q_VCC_PLL0 + Q2Q_PLL_MODE, mode | 4U);
    venus_wr(vid, Q2Q_VCC_PLL0 + Q2Q_PLL_OPMODE, 1U);              /* RUN */
    _DataSynchronizationBarrier();
    if (!venus_poll_set(vid, Q2Q_VCC_PLL0 + Q2Q_PLL_MODE, 0x80000000U, 2000)) {
        trace_val("venus_pll0_lock_timeout", STATUS_TIMEOUT,
                  venus_rd(vid, Q2Q_VCC_PLL0 + Q2Q_PLL_MODE));
        return STATUS_TIMEOUT;
    }
    uctl = venus_rd(vid, Q2Q_VCC_PLL0 + Q2Q_PLL_USER_CTL);
    venus_wr(vid, Q2Q_VCC_PLL0 + Q2Q_PLL_USER_CTL, uctl | 0x7U);   /* PLL_OUT_MASK */
    mode = venus_rd(vid, Q2Q_VCC_PLL0 + Q2Q_PLL_MODE);
    venus_wr(vid, Q2Q_VCC_PLL0 + Q2Q_PLL_MODE, mode | 1U);         /* OUTCTRL */
    _DataSynchronizationBarrier();
    mode = venus_rd(vid, Q2Q_VCC_PLL0 + Q2Q_PLL_MODE);
    opmode = venus_rd(vid, Q2Q_VCC_PLL0 + Q2Q_PLL_OPMODE);
    trace_val("venus_pll0_after_mode", STATUS_SUCCESS, mode);
    trace_val("venus_pll0_after_opmode", STATUS_SUCCESS, opmode);
    trace_val("venus_pll0_after_userctl", STATUS_SUCCESS,
              venus_rd(vid, Q2Q_VCC_PLL0 + Q2Q_PLL_USER_CTL));
    return STATUS_SUCCESS;
}

static NTSTATUS venus_rcg0_enable(volatile ULONG *vid)
{
    ULONG cmd0 = venus_rd(vid, Q2Q_VCC_MVS0_SRC_CMD);
    ULONG cfg0 = venus_rd(vid, Q2Q_VCC_MVS0_SRC_CFG);
    ULONG cfg, cmd, i;
    trace_val("venus_rcg0_before_cmd", STATUS_SUCCESS, cmd0);
    trace_val("venus_rcg0_before_cfg", STATUS_SUCCESS, cfg0);

    cmd = venus_rd(vid, Q2Q_VCC_MVS0_SRC_CMD);
    venus_wr(vid, Q2Q_VCC_MVS0_SRC_CMD, cmd | 2U);                 /* CMD_ROOT_EN */
    for (i = 0; i < 500; ++i) {
        if (!(venus_rd(vid, Q2Q_VCC_MVS0_SRC_CMD) & 0x80000000U)) break;
        KeStallExecutionProcessor(1);
    }
    /* CFG: src_sel=1 (video_pll0), div=1 (bypass), mode=0, hw_clk_ctrl clear */
    cfg = venus_rd(vid, Q2Q_VCC_MVS0_SRC_CFG);
    cfg &= ~0x0010301fU;
    cfg |= 0x00000101U;
    venus_wr(vid, Q2Q_VCC_MVS0_SRC_CFG, cfg);
    cmd = venus_rd(vid, Q2Q_VCC_MVS0_SRC_CMD);
    venus_wr(vid, Q2Q_VCC_MVS0_SRC_CMD, cmd | 1U);                 /* CMD_UPDATE */
    if (!venus_poll_clear(vid, Q2Q_VCC_MVS0_SRC_CMD, 1U, 500)) {
        trace_val("venus_rcg0_update_timeout", STATUS_TIMEOUT,
                  venus_rd(vid, Q2Q_VCC_MVS0_SRC_CMD));
        return STATUS_TIMEOUT;
    }
    cmd = venus_rd(vid, Q2Q_VCC_MVS0_SRC_CMD);
    venus_wr(vid, Q2Q_VCC_MVS0_SRC_CMD, cmd & ~2U);                /* clear ROOT_EN */
    _DataSynchronizationBarrier();
    trace_val("venus_rcg0_after_cmd", STATUS_SUCCESS, venus_rd(vid, Q2Q_VCC_MVS0_SRC_CMD));
    trace_val("venus_rcg0_after_cfg", STATUS_SUCCESS, venus_rd(vid, Q2Q_VCC_MVS0_SRC_CFG));
    return STATUS_SUCCESS;
}

static NTSTATUS venus_gdsc_power_on(volatile ULONG *vid, ULONG off)
{
    ULONG v;
    v = venus_rd(vid, off);
    if (!(v & 0x80000000U)) {
        venus_wr(vid, off, v & ~1U);                               /* SW_COLLAPSE=0 */
        _DataSynchronizationBarrier();
        venus_poll_set(vid, off, 0x80000000U, 2000);               /* PWR_ON */
    }
    KeStallExecutionProcessor(1);
    v = venus_rd(vid, off);
    venus_wr(vid, off, v | (1U << 11));                            /* RETAIN_FF_ENABLE */
    _DataSynchronizationBarrier();
    return (venus_rd(vid, off) & 0x80000000U) ? STATUS_SUCCESS : STATUS_TIMEOUT;
}

static NTSTATUS venus_probe_once(VOID)
{
    volatile ULONG *gcc = NULL, *vid = NULL, *ven = NULL;
    PHYSICAL_ADDRESS pa;
    NTSTATUS status = STATUS_SUCCESS;
    ULONG v, i;

    if (VenusProbeDone) return STATUS_SUCCESS;
    VenusProbeDone = TRUE;
    trace_val("venus_probe_begin", STATUS_SUCCESS, 1);

    /* ---------------- Step 1: PAS 9 firmware load + auth/reset ---------------- */
    venus_pil_load_authreset();

    /* ---------------- Step 2: map GCC video / videocc / Venus ---------------- */
    pa.QuadPart = 0x00128000LL;
    gcc = (volatile ULONG *)MmMapIoSpaceEx(pa, Q2Q_GCC_VIDEO_LEN,
                                           PAGE_READWRITE | PAGE_NOCACHE);
    trace_val("venus_map_gcc", gcc ? STATUS_SUCCESS : STATUS_INSUFFICIENT_RESOURCES,
              (ULONGLONG)(ULONG_PTR)gcc);
    pa.QuadPart = 0x0ABF0000LL;
    vid = (volatile ULONG *)MmMapIoSpaceEx(pa, Q2Q_VIDEOCC_LEN,
                                           PAGE_READWRITE | PAGE_NOCACHE);
    trace_val("venus_map_videocc", vid ? STATUS_SUCCESS : STATUS_INSUFFICIENT_RESOURCES,
              (ULONGLONG)(ULONG_PTR)vid);
    pa.QuadPart = 0x0AA00000LL;
    ven = (volatile ULONG *)MmMapIoSpaceEx(pa, Q2Q_VENUS_LEN,
                                           PAGE_READWRITE | PAGE_NOCACHE);
    trace_val("venus_map_venus", ven ? STATUS_SUCCESS : STATUS_INSUFFICIENT_RESOURCES,
              (ULONGLONG)(ULONG_PTR)ven);
    if (!gcc || !vid || !ven) { status = STATUS_INSUFFICIENT_RESOURCES; goto done; }

    /* raw clock/power state before any write */
    trace_val("venus_raw_gcc_axi0", STATUS_SUCCESS, venus_rd(gcc, Q2Q_GCC_VIDEO_AXI0_OFF));
    trace_val("venus_raw_mvs0c_gdsc", STATUS_SUCCESS, venus_rd(vid, Q2Q_VCC_MVS0C_GDSC));
    trace_val("venus_raw_mvs0_gdsc", STATUS_SUCCESS, venus_rd(vid, Q2Q_VCC_MVS0_GDSC));
    trace_val("venus_raw_mvs0c_clk", STATUS_SUCCESS, venus_rd(vid, Q2Q_VCC_MVS0C_CLK));
    trace_val("venus_raw_mvs0_clk", STATUS_SUCCESS, venus_rd(vid, Q2Q_VCC_MVS0_CLK));
    trace_val("venus_raw_mvs0_src_cmd", STATUS_SUCCESS, venus_rd(vid, Q2Q_VCC_MVS0_SRC_CMD));
    trace_val("venus_raw_mvs0_src_cfg", STATUS_SUCCESS, venus_rd(vid, Q2Q_VCC_MVS0_SRC_CFG));
    trace_val("venus_raw_mvs0_div", STATUS_SUCCESS, venus_rd(vid, Q2Q_VCC_MVS0_DIV));
    trace_val("venus_raw_mvs0c_div2", STATUS_SUCCESS, venus_rd(vid, Q2Q_VCC_MVS0C_DIV2));

    /* controller power domain (venus = MVS0C_GDSC) */
    status = venus_gdsc_power_on(vid, Q2Q_VCC_MVS0C_GDSC);
    trace_val("venus_mvs0c_gdsc_on", status, venus_rd(vid, Q2Q_VCC_MVS0C_GDSC));
    if (!NT_SUCCESS(status)) { trace_val("venus_abort_venus_mmio_gdsc", status, 0); goto done; }

    /* bus reset: GCC_VIDEO_AXI0_CLK_ARES bit2 (0x28010) */
    v = venus_rd(gcc, Q2Q_GCC_VIDEO_AXI0_OFF);
    venus_wr(gcc, Q2Q_GCC_VIDEO_AXI0_OFF, v | 4U);
    KeStallExecutionProcessor(400);
    v = venus_rd(gcc, Q2Q_GCC_VIDEO_AXI0_OFF);
    venus_wr(gcc, Q2Q_GCC_VIDEO_AXI0_OFF, v & ~4U);
    KeStallExecutionProcessor(400);
    trace_val("venus_gcc_axi0_reset", STATUS_SUCCESS, venus_rd(gcc, Q2Q_GCC_VIDEO_AXI0_OFF));

    /* core reset: VIDEO_CC_MVS0C_CLK_ARES bit2 (0xc34) */
    v = venus_rd(vid, Q2Q_VCC_MVS0C_CLK);
    venus_wr(vid, Q2Q_VCC_MVS0C_CLK, v | 4U);
    KeStallExecutionProcessor(400);
    v = venus_rd(vid, Q2Q_VCC_MVS0C_CLK);
    venus_wr(vid, Q2Q_VCC_MVS0C_CLK, v & ~4U);
    KeStallExecutionProcessor(400);
    trace_val("venus_mvs0c_reset", STATUS_SUCCESS, venus_rd(vid, Q2Q_VCC_MVS0C_CLK));

    /* PLL0 + mvs0_clk_src RCG (720 MHz), then controller branches.
     * Safety gate: do not touch the Venus wrapper/MMIO unless MVS0C_GDSC,
     * PLL0 lock and the RCG switch all succeeded (an unclocked access can
     * hang the SoC interconnect during early boot). */
    status = venus_pll0_enable(vid);
    trace_val("venus_pll0_result", status, venus_rd(vid, Q2Q_VCC_PLL0 + Q2Q_PLL_MODE));
    if (!NT_SUCCESS(status)) { trace_val("venus_abort_venus_mmio_pll0", status, 0); goto done; }
    status = venus_rcg0_enable(vid);
    trace_val("venus_rcg0_result", status, venus_rd(vid, Q2Q_VCC_MVS0_SRC_CFG));
    if (!NT_SUCCESS(status)) { trace_val("venus_abort_venus_mmio_rcg0", status, 0); goto done; }

    /* iface clock GCC_VIDEO_AXI0_CLK enable bit0 */
    v = venus_rd(gcc, Q2Q_GCC_VIDEO_AXI0_OFF);
    venus_wr(gcc, Q2Q_GCC_VIDEO_AXI0_OFF, v | 1U);
    _DataSynchronizationBarrier();
    KeStallExecutionProcessor(10);
    trace_val("venus_gcc_axi0_enabled", STATUS_SUCCESS, venus_rd(gcc, Q2Q_GCC_VIDEO_AXI0_OFF));

    /* controller clock VIDEO_CC_MVS0C_CLK enable bit0 */
    v = venus_rd(vid, Q2Q_VCC_MVS0C_CLK);
    venus_wr(vid, Q2Q_VCC_MVS0C_CLK, v | 1U);
    _DataSynchronizationBarrier();
    for (i = 0; i < 1000; ++i) {
        v = venus_rd(vid, Q2Q_VCC_MVS0C_CLK);
        if (!(v & 0x80000000U) || ((v >> 28) & 7U) == 2U) break;
        KeStallExecutionProcessor(1);
    }
    trace_val("venus_mvs0c_clk_enabled", STATUS_SUCCESS, v);
    trace_val("venus_mvs0c_clk_spin", STATUS_SUCCESS, i);
    if (v & 0x80000000U) {                       /* CLK_OFF still set: keep away from Venus MMIO */
        trace_val("venus_abort_venus_mmio_clkoff", STATUS_TIMEOUT, v);
        goto done;
    }

    /* vcodec0 power domain (HW = MVS0_GDSC) and clock */
    status = venus_gdsc_power_on(vid, Q2Q_VCC_MVS0_GDSC);
    trace_val("venus_mvs0_gdsc_on", status, venus_rd(vid, Q2Q_VCC_MVS0_GDSC));
    v = venus_rd(vid, Q2Q_VCC_MVS0_CLK);
    venus_wr(vid, Q2Q_VCC_MVS0_CLK, v | 1U);
    _DataSynchronizationBarrier();
    KeStallExecutionProcessor(10);
    trace_val("venus_mvs0_clk_enabled", STATUS_SUCCESS, venus_rd(vid, Q2Q_VCC_MVS0_CLK));

    /* preset + unmask wrapper interrupts (iris_vpu_set_preset_registers / interrupt_init) */
    venus_wr(ven, Q2Q_VEN_WRAPPER_BASE + 0x88U, 0U);
    v = venus_rd(ven, Q2Q_VEN_WRAPPER_BASE + 0x10U);
    trace_val("venus_wrapper_intr_mask_before", STATUS_SUCCESS, v);
    venus_wr(ven, Q2Q_VEN_WRAPPER_BASE + 0x10U, v & ~0xCU);
    _DataSynchronizationBarrier();
    trace_val("venus_wrapper_intr_mask_after", STATUS_SUCCESS,
              venus_rd(ven, Q2Q_VEN_WRAPPER_BASE + 0x10U));

    /* ---------------- Step 3: readback Venus wrapper / CPU / TZ / AON ---------------- */
    trace_val("venus_rd_wrapper_000", STATUS_SUCCESS, venus_rd(ven, Q2Q_VEN_WRAPPER_BASE + 0x00U));
    trace_val("venus_rd_wrapper_004", STATUS_SUCCESS, venus_rd(ven, Q2Q_VEN_WRAPPER_BASE + 0x04U));
    trace_val("venus_rd_wrapper_008", STATUS_SUCCESS, venus_rd(ven, Q2Q_VEN_WRAPPER_BASE + 0x08U));
    trace_val("venus_rd_wrapper_intr_status", STATUS_SUCCESS,
              venus_rd(ven, Q2Q_VEN_WRAPPER_BASE + 0x0CU));
    trace_val("venus_rd_wrapper_core_power", STATUS_SUCCESS,
              venus_rd(ven, Q2Q_VEN_WRAPPER_BASE + 0x80U));
    trace_val("venus_rd_wrapper_core_clkcfg", STATUS_SUCCESS,
              venus_rd(ven, Q2Q_VEN_WRAPPER_BASE + 0x88U));
    trace_val("venus_rd_wrapper_spare0", STATUS_SUCCESS,
              venus_rd(ven, Q2Q_VEN_WRAPPER_BASE + 0x78U));
    trace_val("venus_rd_cpu_ctrl_status", STATUS_SUCCESS,
              venus_rd(ven, Q2Q_VEN_CPU_CTRL_STATUS));
    trace_val("venus_rd_cpu_h2xsoft", STATUS_SUCCESS,
              venus_rd(ven, Q2Q_VEN_CPU_CS_BASE + 0x148U));
    trace_val("venus_rd_cpu_ic_softint", STATUS_SUCCESS,
              venus_rd(ven, Q2Q_VEN_CPU_CS_BASE + 0x150U));
    trace_val("venus_rd_tz_cpu_status", STATUS_SUCCESS,
              venus_rd(ven, Q2Q_VEN_TZ_BASE + 0x10U));
    trace_val("venus_rd_tz_axi_clkcfg", STATUS_SUCCESS,
              venus_rd(ven, Q2Q_VEN_TZ_BASE + 0x14U));
    trace_val("venus_rd_aon_noc_lpi_ctrl", STATUS_SUCCESS,
              venus_rd(ven, Q2Q_VEN_AON_BASE + 0x00U));
    trace_val("venus_rd_aon_noc_lpi_status", STATUS_SUCCESS,
              venus_rd(ven, Q2Q_VEN_AON_BASE + 0x04U));
    trace_val("venus_rd_aon_video_lpi_ctrl", STATUS_SUCCESS,
              venus_rd(ven, Q2Q_VEN_AON_BASE + 0x2CU));
    trace_val("venus_rd_aon_video_lpi_status", STATUS_SUCCESS,
              venus_rd(ven, Q2Q_VEN_AON_BASE + 0x30U));

    trace_val("venus_probe_end", STATUS_SUCCESS, 1);

done:
    /* Keep mappings: Venus core stays initialized for the following rounds. */
    return status;
}

#endif /* Q2Q_VENUS_PROBE_INC */
