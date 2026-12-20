/* SPDX-License-Identifier: GPL-2.0-only
 * wddm69: q2q_wddm_sspp_probe2.inc with the cover experiment fetching an 832x2268 buffer (pitch 3328) through the same
 * rows (SRC0_ADDR = pa - y * pitch, YSTRIDE0 = pitch): the wddm68 sizing needed the whole 35 MB framebuffer layout.
 * wddm68: q2q_wddm_sspp_probe.inc with the pipe and mixer addresses of the device tree (qcom,sde-sspp-off VIG
 * 0x5000/0x7000/0x9000/0xb000, DMA 0x25000/0x27000/0x29000/0x2b000, qcom,sde-mixer-off 0x45000.., all relative to the
 * MDSS base 0xAE00000 like qcom,sde-ctl-off 0x16000 = CTL0 0xAE16000). wddm67 read 0xAE04000, a hole between the MDP
 * top and VIG0, and the boot reset right after the cover probe (no sspp row, no dump). The experiment buffer is sized
 * from SRC_SIZE/SRC_XY/YSTRIDE0 of both cover pipes (SSPP_SRC_SIZE 0x00, SRC_XY 0x08, SRC0_ADDR 0x14, YSTRIDE0 0x24,
 * FORMAT 0x30), not from a register this block may not have.
 * wddm67: which source pipe (SSPP) feeds each panel and whether the display controller can scan out of ordinary
 * HLOS memory (the step before a zero-copy scanout: flips by SSPP address instead of the CPU copy of every frame).
 *
 * Evidence: CTL0 LAYER(LM0) 0x01000005 / LAYER(LM1) 0x01000028 and FETCH_PIPE_ACTIVE 0x00030000 (wddm56 dsi-probe.csv:
 * VIG0 -> LM0, VIG1 -> LM1 for the inner panel); CTL1 LAYER(LM2) 0x01000140 / LAYER(LM3) 0x15000000 and
 * FETCH_PIPE_ACTIVE 0x000c0000 (wddm65 cover-probe.csv: VIG2 -> LM2, VIG3 -> LM3 for the cover panel). Pipe offsets
 * from qcom,sde-sspp-off of firmware/dt/live-twrp-bitj.dts (VIG 0x4000/0x6000/0x8000/0xa000, DMA 0x24000..0x2a000,
 * mixers 0x44000..0x47000). SSPP registers: SRC_SIZE 0x00, SRC_IMG_SIZE 0x04, SRC_XY 0x08, OUT_SIZE 0x0c, OUT_XY 0x10,
 * SRC0_ADDR 0x14 .. SRC3_ADDR 0x20, SRC_YSTRIDE0 0x24, SRC_FORMAT 0x30 (bpp-1 in bits 9-10), CTL_FLUSH 0x18 (VIG2
 * bit 2, VIG3 bit 18).
 *
 * 1. Read only (StartDevice): VIG0-3, DMA0-3, LM0-3 two passes -> C:\q2q-session\sspp-probe.csv; the inner pipe
 *    address compared with the framebuffer address dxgkrnl handed over (Q2qDispPost.PhysicAddress).
 * 2. One bounded experiment on the COVER panel only (the camera sees it; the inner panel is never touched): at 100 s of
 *    uptime a system thread allocates one physically contiguous write-combined buffer below 4 GiB of the size the
 *    cover pipes fetch (stride x image height, 32 bpp only), fills it with bands (white/black/green, a checker in the
 *    middle), points VIG2/VIG3 SRC0_ADDR at it keeping their relative offset, flushes CTL1 for those two pipes, waits
 *    12 s, reads the addresses back, restores the original addresses with the same flush, waits 1 s and frees the
 *    buffer. Every value is journaled. Nothing else is written; skipped if any precondition differs.
 */
static DXGK_DISPLAY_INFORMATION Q2qDispPost; /* tentative definition; defined in the display include (q2q_wddm_disp_w10.inc) */

static const Q2Q_DSI_BLOCK Q2qSsppBlocks[] = {
    { "vig0", 0x0AE05000ULL, 0x100 }, { "vig1", 0x0AE07000ULL, 0x100 },
    { "vig2", 0x0AE09000ULL, 0x100 }, { "vig3", 0x0AE0B000ULL, 0x100 },
    { "dma0", 0x0AE25000ULL, 0x100 }, { "dma1", 0x0AE27000ULL, 0x100 },
    { "dma2", 0x0AE29000ULL, 0x100 }, { "dma3", 0x0AE2B000ULL, 0x100 },
    { "lm0", 0x0AE45000ULL, 0x100 }, { "lm1", 0x0AE46000ULL, 0x100 },
    { "lm2", 0x0AE47000ULL, 0x100 }, { "lm3", 0x0AE48000ULL, 0x100 },
};
#define Q2Q_SSPP_BLOCK_COUNT (sizeof(Q2qSsppBlocks) / sizeof(Q2qSsppBlocks[0]))
#define Q2Q_SSPP_VIG2 0x0AE09000ULL
#define Q2Q_SSPP_VIG3 0x0AE0B000ULL
#define Q2Q_SSPP_CTL1 0x0AE17000ULL

static volatile ULONG *q2q_sspp_map(ULONGLONG address, SIZE_T bytes)
{
    PHYSICAL_ADDRESS pa;
    pa.QuadPart = (LONGLONG)address;
    return MmMapIoSpaceEx(pa, bytes, PAGE_READWRITE | PAGE_NOCACHE);
}

static KSTART_ROUTINE q2q_sspp_cover_thread;
static VOID q2q_sspp_cover_thread(PVOID context)
{
    /* wddm69: the cover pipes fetch 416x2268 each from the firmware framebuffer at row SRC_XY.y = 1768, columns 0 and
     * 416 (wddm68). A buffer of exactly the cover image (832 x 2268, pitch 3328) is fetched at the same rows by
     * pointing SRC0_ADDR at pa - y * 3328 with YSTRIDE0 = 3328: the pipes compute SRC0_ADDR + y * stride + x * 4, so
     * every fetched byte lies inside the buffer. Both registers are restored afterwards. */
    volatile ULONG *v2 = NULL, *v3 = NULL, *ctl = NULL;
    PUCHAR buffer = NULL;
    SIZE_T bytes = 0;
    ULONG s2, s3, xy2, xy3, st2, st3, f2, f3, a2, a3, y0, w, h, pitch, y, x;
    PHYSICAL_ADDRESS low, high, boundary, pa;
    LARGE_INTEGER delay;
    UNREFERENCED_PARAMETER(context);
    while (KeQueryInterruptTime() < 1000000000ULL) {   /* 100 s of uptime */
        delay.QuadPart = -5000000LL;
        KeDelayExecutionThread(KernelMode, FALSE, &delay);
    }
    v2 = q2q_sspp_map(Q2Q_SSPP_VIG2, 0x100);
    v3 = q2q_sspp_map(Q2Q_SSPP_VIG3, 0x100);
    ctl = q2q_sspp_map(Q2Q_SSPP_CTL1, 0x100);
    if (!v2 || !v3 || !ctl) { q2q_wddm_event("wddm69_cover_experiment_unmapped", STATUS_UNSUCCESSFUL, 0); goto out; }
    s2 = READ_REGISTER_ULONG(v2 + 0); s3 = READ_REGISTER_ULONG(v3 + 0);
    xy2 = READ_REGISTER_ULONG(v2 + 2); xy3 = READ_REGISTER_ULONG(v3 + 2);
    st2 = READ_REGISTER_ULONG(v2 + 9); st3 = READ_REGISTER_ULONG(v3 + 9);
    f2 = READ_REGISTER_ULONG(v2 + 12); f3 = READ_REGISTER_ULONG(v3 + 12);
    a2 = READ_REGISTER_ULONG(v2 + 5); a3 = READ_REGISTER_ULONG(v3 + 5);
    q2q_wddm_event("wddm69_cover_vig2_size_xy", STATUS_SUCCESS, ((ULONGLONG)s2 << 32) | xy2);
    q2q_wddm_event("wddm69_cover_vig3_size_xy", STATUS_SUCCESS, ((ULONGLONG)s3 << 32) | xy3);
    q2q_wddm_event("wddm69_cover_vig2_vig3_addr", STATUS_SUCCESS, ((ULONGLONG)a2 << 32) | a3);
    y0 = xy2 >> 16;
    h = s2 >> 16;
    w = (xy3 & 0xffffU) + (s3 & 0xffffU);
    pitch = w * 4U;
    if (((f2 >> 9) & 3U) != 3U || ((f3 >> 9) & 3U) != 3U || a2 != a3 || st2 != st3 || (xy3 >> 16) != y0 ||
            (s3 >> 16) != h || (xy2 & 0xffffU) != 0 || (xy3 & 0xffffU) != (s2 & 0xffffU) || !h || !w ||
            (pitch & 63U) || (ULONGLONG)pitch * h > 0x1000000ULL) {
        q2q_wddm_event("wddm69_cover_experiment_skipped_preconditions", STATUS_NOT_SUPPORTED, ((ULONGLONG)w << 32) | h);
        goto out;
    }
    bytes = (SIZE_T)pitch * h;
    low.QuadPart = (LONGLONG)y0 * pitch;   /* SRC0_ADDR = pa - y0 * pitch must not wrap below 0 */
    high.QuadPart = 0xFFFFFFFFLL;
    boundary.QuadPart = 0;
    buffer = MmAllocateContiguousMemorySpecifyCache(bytes, low, high, boundary, MmWriteCombined);
    if (!buffer) { q2q_wddm_event("wddm69_cover_buffer_alloc_failed", STATUS_NO_MEMORY, bytes); goto out; }
    pa = MmGetPhysicalAddress(buffer);
    q2q_wddm_event("wddm69_cover_buffer_pa_bytes", STATUS_SUCCESS, ((ULONGLONG)pa.LowPart << 32) | (ULONG)bytes);
    for (y = 0; y < h; ++y) {
        ULONG *row = (ULONG *)(buffer + (SIZE_T)y * pitch), band = (y / 96U) % 3U;
        for (x = 0; x < w; ++x) {
            ULONG value = band == 0 ? 0xFFFFFFFFU : band == 1 ? 0xFF000000U : 0xFF00FF00U;
            if (y >= h / 3U && y < h * 2U / 3U) value = (((x / 64U) ^ (y / 64U)) & 1U) ? 0xFFFFFFFFU : 0xFF000000U;
            row[x] = value;
        }
    }
    KeMemoryBarrier();
    _DataSynchronizationBarrier();
    WRITE_REGISTER_ULONG(v2 + 9, (st2 & 0xffff0000U) | pitch);
    WRITE_REGISTER_ULONG(v3 + 9, (st3 & 0xffff0000U) | pitch);
    WRITE_REGISTER_ULONG(v2 + 5, pa.LowPart - y0 * pitch);
    WRITE_REGISTER_ULONG(v3 + 5, pa.LowPart - y0 * pitch);
    WRITE_REGISTER_ULONG(ctl + 6, (1U << 2) | (1U << 18));   /* CTL_FLUSH: VIG2, VIG3 */
    q2q_wddm_event("wddm69_cover_pipes_pointed_at_hlos_buffer", STATUS_SUCCESS, KeQueryInterruptTime() / 10000ULL);
    delay.QuadPart = -150000000LL;                           /* 15 s, for the camera */
    KeDelayExecutionThread(KernelMode, FALSE, &delay);
    q2q_wddm_event("wddm69_cover_addr_stride_readback", STATUS_SUCCESS,
        ((ULONGLONG)READ_REGISTER_ULONG(v2 + 5) << 32) | READ_REGISTER_ULONG(v2 + 9));
    WRITE_REGISTER_ULONG(v2 + 9, st2);
    WRITE_REGISTER_ULONG(v3 + 9, st3);
    WRITE_REGISTER_ULONG(v2 + 5, a2);
    WRITE_REGISTER_ULONG(v3 + 5, a3);
    WRITE_REGISTER_ULONG(ctl + 6, (1U << 2) | (1U << 18));
    delay.QuadPart = -10000000LL;                            /* 1 s: the original image is fetched again */
    KeDelayExecutionThread(KernelMode, FALSE, &delay);
    q2q_wddm_event("wddm69_cover_pipes_restored", STATUS_SUCCESS,
        ((ULONGLONG)READ_REGISTER_ULONG(v2 + 5) << 32) | READ_REGISTER_ULONG(v3 + 5));
    MmFreeContiguousMemorySpecifyCache(buffer, bytes, MmWriteCombined);
out:
    if (v2) MmUnmapIoSpace((PVOID)v2, 0x100);
    if (v3) MmUnmapIoSpace((PVOID)v3, 0x100);
    if (ctl) MmUnmapIoSpace((PVOID)ctl, 0x100);
    PsTerminateSystemThread(STATUS_SUCCESS);
}

static VOID q2q_sspp_probe(VOID)
{
    ULONG (*first)[0x40] = NULL, b, i, done = 0;
    PCHAR text = NULL;
    SIZE_T cap = 96 * 1024, used = 0;
    LARGE_INTEGER delay;
    NTSTATUS status = STATUS_SUCCESS;
    HANDLE thread = NULL;
    if (KeGetCurrentIrql() != PASSIVE_LEVEL) return;
    first = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*first) * Q2Q_SSPP_BLOCK_COUNT, Q2Q_WDDM_TAG);
    text = ExAllocatePool2(POOL_FLAG_NON_PAGED, cap, Q2Q_WDDM_TAG);
    if (!first || !text) goto out;
    for (b = 0; b < Q2Q_SSPP_BLOCK_COUNT; ++b) {
        volatile ULONG *regs = q2q_sspp_map(Q2qSsppBlocks[b].Pa, Q2qSsppBlocks[b].Bytes);
        if (!regs) continue;
        for (i = 0; i < Q2qSsppBlocks[b].Bytes / 4U; ++i) first[b][i] = READ_REGISTER_ULONG(regs + i);
        MmUnmapIoSpace((PVOID)regs, Q2qSsppBlocks[b].Bytes);
        done |= 1U << b;
    }
    if (done & 1U)
        q2q_wddm_event("wddm69_inner_vig0_addr_vs_post_pa", STATUS_SUCCESS,
            ((ULONGLONG)first[0][5] << 32) | (ULONG)Q2qDispPost.PhysicAddress.LowPart);
    if (done & 2U)
        q2q_wddm_event("wddm69_inner_vig1_addr_xy", STATUS_SUCCESS, ((ULONGLONG)first[1][5] << 32) | first[1][2]);
    delay.QuadPart = -1000000LL;
    KeDelayExecutionThread(KernelMode, FALSE, &delay);
    for (b = 0; b < Q2Q_SSPP_BLOCK_COUNT && NT_SUCCESS(status); ++b) {
        volatile ULONG *regs;
        if (!(done & (1U << b))) continue;
        regs = q2q_sspp_map(Q2qSsppBlocks[b].Pa, Q2qSsppBlocks[b].Bytes);
        if (!regs) continue;
        for (i = 0; i < Q2qSsppBlocks[b].Bytes / 4U && NT_SUCCESS(status); ++i)
            status = q2q_cover_line(text, cap, &used, Q2qSsppBlocks[b].Name, i * 4U, first[b][i], READ_REGISTER_ULONG(regs + i));
        MmUnmapIoSpace((PVOID)regs, Q2qSsppBlocks[b].Bytes);
    }
    if (NT_SUCCESS(status))
        status = q2q_cover_line(text, cap, &used, "post_pa_pitch", Q2qDispPost.PhysicAddress.LowPart,
            (ULONG)(Q2qDispPost.PhysicAddress.QuadPart >> 32), Q2qDispPost.Pitch);
    q2q_wddm_event("wddm69_sspp_probe_text_bytes", status, used);
    if (used) {
        UNICODE_STRING name;
        OBJECT_ATTRIBUTES attributes;
        IO_STATUS_BLOCK iosb;
        HANDLE file = NULL;
        RtlInitUnicodeString(&name, L"\\??\\C:\\q2q-session\\sspp-probe.csv");
        InitializeObjectAttributes(&attributes, &name, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, NULL, NULL);
        status = ZwCreateFile(&file, GENERIC_WRITE | SYNCHRONIZE, &attributes, &iosb, NULL, FILE_ATTRIBUTE_NORMAL, 0,
            FILE_OVERWRITE_IF, FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE, NULL, 0);
        if (NT_SUCCESS(status)) {
            status = ZwWriteFile(file, NULL, NULL, NULL, &iosb, text, (ULONG)used, NULL, NULL);
            if (NT_SUCCESS(status)) status = ZwFlushBuffersFile(file, &iosb);
            ZwClose(file);
        }
        q2q_wddm_event("wddm69_sspp_probe_file_written", status, used);
    }
    status = PsCreateSystemThread(&thread, THREAD_ALL_ACCESS, NULL, NULL, NULL, q2q_sspp_cover_thread, NULL);
    q2q_wddm_event("wddm69_cover_experiment_thread", status, 0);
    if (thread) ZwClose(thread);
out:
    if (first) ExFreePoolWithTag(first, Q2Q_WDDM_TAG);
    if (text) ExFreePoolWithTag(text, Q2Q_WDDM_TAG);
}
