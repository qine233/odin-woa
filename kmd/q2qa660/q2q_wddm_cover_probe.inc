/* SPDX-License-Identifier: GPL-2.0-only
 * wddm65: read-only probe of the cover-panel (S6E3FAB AMB623ZF01, 832x2268, DSC, command mode) display path the
 * bootloader/UEFI left, before any cover-panel bring-up is attempted.
 *
 * Evidence (firmware/dt/live-twrp-bitj.dts): qcom,dsi-display-secondary uses qcom,dsi-sec-ctrl-num/phy-num 1, TE
 * GPIO 83 (qcom,panel-te-source 1), reset GPIO 17; qcom,mdss_dsi_ctrl1@ae96000 lists INTF2 (0xae37000) as its MDP
 * interface; the inner panel (primary) is DSI0 / INTF1 / TE GPIO 82 / reset GPIO 14. The cover supplies come from
 * the S2MPB02 sub PMIC (i2c-gpio on GPIO 76/77, address 0x59: LDO6 panel_vddr_sub, LDO10 panel_vdd3_sub, LDO15
 * panel_vci_sub).
 *
 * Read here, nothing written: MDP blocks clocked with the MDP core like the INTF1/CTL0/PP0 of q2q_wddm_dsi_probe.inc
 * (offsets of qcom,sde-*-off): CTL1, INTF2, PP2, PP3 and the second DSC block (encoders 2/3), two passes 100 ms
 * apart; TLMM (0x0f100000 + 0x1000 * gpio, CTL at +0 and IO at +4) of GPIO 14, 17, 76, 77, 82 and 83; and the
 * level of the two TE inputs (82 inner, 83 cover) sampled every 25 us for 50 ms, counting edges. No DSI1, PHY,
 * clock-controller or PMIC register is touched. Output: C:\q2q-session\cover-probe.csv. Called once from
 * DxgkDdiStartDevice right after q2q_dsi_probe (PASSIVE_LEVEL, after the runner left TWRP staged in boot).
 */
static const Q2Q_DSI_BLOCK Q2qCoverBlocks[] = {
    { "ctl1", 0x0AE17000ULL, 0x1e8 },
    { "intf2", 0x0AE37000ULL, 0x2c4 },
    { "pp2", 0x0AE6C000ULL, 0xd4 },
    { "pp3", 0x0AE6D000ULL, 0xd4 },
    { "dsc1", 0x0AE82000ULL, 0x100 },
};
#define Q2Q_COVER_BLOCK_COUNT (sizeof(Q2qCoverBlocks) / sizeof(Q2qCoverBlocks[0]))
static const ULONG Q2qCoverGpios[] = { 14, 17, 76, 77, 82, 83 };
#define Q2Q_COVER_TLMM 0x0F100000ULL

static NTSTATUS q2q_cover_line(PCHAR text, SIZE_T cap, SIZE_T *used, const char *name, ULONG a, ULONG b, ULONG c)
{
    PCHAR end = NULL;
    size_t left = 0;
    NTSTATUS status = RtlStringCbPrintfExA(text + *used, cap - *used, &end, &left, 0, "%s,0x%03lx,0x%08lx,0x%08lx\r\n",
        name, a, b, c);
    if (NT_SUCCESS(status)) *used = (SIZE_T)(end - text);
    return status;
}

static VOID q2q_cover_probe(VOID)
{
    ULONG (*first)[Q2Q_DSI_MAX_DWORDS] = NULL, b, i, done = 0;
    PCHAR text = NULL;
    SIZE_T cap = 128 * 1024, used = 0;
    LARGE_INTEGER delay;
    NTSTATUS status = STATUS_SUCCESS;
    volatile ULONG *te[2] = { NULL, NULL };
    if (KeGetCurrentIrql() != PASSIVE_LEVEL) return;
    first = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*first) * Q2Q_COVER_BLOCK_COUNT, Q2Q_WDDM_TAG);
    text = ExAllocatePool2(POOL_FLAG_NON_PAGED, cap, Q2Q_WDDM_TAG);
    if (!first || !text) goto out;
    for (b = 0; b < Q2Q_COVER_BLOCK_COUNT; ++b) {
        PHYSICAL_ADDRESS pa;
        volatile ULONG *regs;
        pa.QuadPart = (LONGLONG)Q2qCoverBlocks[b].Pa;
        regs = MmMapIoSpaceEx(pa, Q2qCoverBlocks[b].Bytes, PAGE_READWRITE | PAGE_NOCACHE);
        if (!regs) continue;
        for (i = 0; i < Q2qCoverBlocks[b].Bytes / 4U; ++i) first[b][i] = READ_REGISTER_ULONG(regs + i);
        MmUnmapIoSpace((PVOID)regs, Q2qCoverBlocks[b].Bytes);
        done |= 1U << b;
    }
    q2q_wddm_event("wddm65_cover_probe_first_pass_blocks", STATUS_SUCCESS, done);
    /* TLMM: CTL and IO of each pin, then the TE levels */
    for (i = 0; i < sizeof(Q2qCoverGpios) / sizeof(Q2qCoverGpios[0]) && NT_SUCCESS(status); ++i) {
        PHYSICAL_ADDRESS pa;
        volatile ULONG *regs;
        pa.QuadPart = (LONGLONG)(Q2Q_COVER_TLMM + 0x1000ULL * Q2qCoverGpios[i]);
        regs = MmMapIoSpaceEx(pa, 0x10, PAGE_READWRITE | PAGE_NOCACHE);
        if (!regs) {
            status = q2q_cover_line(text, cap, &used, "gpio_unmapped", Q2qCoverGpios[i], 0, 0);
            continue;
        }
        status = q2q_cover_line(text, cap, &used, "gpio_ctl_io", Q2qCoverGpios[i], READ_REGISTER_ULONG(regs),
            READ_REGISTER_ULONG(regs + 1));
        if (Q2qCoverGpios[i] == 82 || Q2qCoverGpios[i] == 83) te[Q2qCoverGpios[i] - 82] = regs;
        else MmUnmapIoSpace((PVOID)regs, 0x10);
    }
    if (te[0] && te[1]) {
        ULONG edges[2] = { 0, 0 }, high[2] = { 0, 0 }, last[2], n;
        last[0] = READ_REGISTER_ULONG(te[0] + 1) & 1U;
        last[1] = READ_REGISTER_ULONG(te[1] + 1) & 1U;
        for (n = 0; n < 2000; ++n) {
            ULONG k;
            KeStallExecutionProcessor(25);
            for (k = 0; k < 2; ++k) {
                ULONG level = READ_REGISTER_ULONG(te[k] + 1) & 1U;
                if (level != last[k]) ++edges[k];
                high[k] += level;
                last[k] = level;
            }
        }
        if (NT_SUCCESS(status)) status = q2q_cover_line(text, cap, &used, "te_edges_high_2000x25us", 82, edges[0], high[0]);
        if (NT_SUCCESS(status)) status = q2q_cover_line(text, cap, &used, "te_edges_high_2000x25us", 83, edges[1], high[1]);
        q2q_wddm_event("wddm65_cover_te_edges_inner_cover", STATUS_SUCCESS, ((ULONGLONG)edges[0] << 32) | edges[1]);
    }
    if (te[0]) MmUnmapIoSpace((PVOID)te[0], 0x10);
    if (te[1]) MmUnmapIoSpace((PVOID)te[1], 0x10);
    delay.QuadPart = -1000000LL; /* 100 ms */
    KeDelayExecutionThread(KernelMode, FALSE, &delay);
    for (b = 0; b < Q2Q_COVER_BLOCK_COUNT && NT_SUCCESS(status); ++b) {
        PHYSICAL_ADDRESS pa;
        volatile ULONG *regs;
        if (!(done & (1U << b))) continue;
        pa.QuadPart = (LONGLONG)Q2qCoverBlocks[b].Pa;
        regs = MmMapIoSpaceEx(pa, Q2qCoverBlocks[b].Bytes, PAGE_READWRITE | PAGE_NOCACHE);
        if (!regs) continue;
        for (i = 0; i < Q2qCoverBlocks[b].Bytes / 4U && NT_SUCCESS(status); ++i)
            status = q2q_cover_line(text, cap, &used, Q2qCoverBlocks[b].Name, i * 4U, first[b][i], READ_REGISTER_ULONG(regs + i));
        MmUnmapIoSpace((PVOID)regs, Q2qCoverBlocks[b].Bytes);
    }
    q2q_wddm_event("wddm65_cover_probe_text_bytes", status, used);
    if (used) {
        UNICODE_STRING name;
        OBJECT_ATTRIBUTES attributes;
        IO_STATUS_BLOCK iosb;
        HANDLE file = NULL;
        RtlInitUnicodeString(&name, L"\\??\\C:\\q2q-session\\cover-probe.csv");
        InitializeObjectAttributes(&attributes, &name, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, NULL, NULL);
        status = ZwCreateFile(&file, GENERIC_WRITE | SYNCHRONIZE, &attributes, &iosb, NULL, FILE_ATTRIBUTE_NORMAL, 0,
            FILE_OVERWRITE_IF, FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE, NULL, 0);
        if (NT_SUCCESS(status)) {
            status = ZwWriteFile(file, NULL, NULL, NULL, &iosb, text, (ULONG)used, NULL, NULL);
            if (NT_SUCCESS(status)) status = ZwFlushBuffersFile(file, &iosb);
            ZwClose(file);
        }
        q2q_wddm_event("wddm65_cover_probe_file_written", status, used);
    }
out:
    if (first) ExFreePoolWithTag(first, Q2Q_WDDM_TAG);
    if (text) ExFreePoolWithTag(text, Q2Q_WDDM_TAG);
}
