/* SPDX-License-Identifier: GPL-2.0-only
 * wddm56: read-only probe of the display controller state the bootloader left for the inner panel.
 *
 * Only blocks that are clocked while the inner panel is being refreshed are read (the firmware framebuffer is
 * scanned out through MDP -> PP0/PP1 -> INTF1 -> DSI0 in command mode): MDSS/MDP top, CTL0, INTF1, PP0, PP1,
 * DSC0 and DSI0 (addresses and sizes from the q2q device tree, qcom,mdss_mdp@ae00000 and
 * qcom,mdss_dsi_ctrl0@ae94000). No DSI1, PHY or clock-controller register is read and nothing is written.
 * Two passes 100 ms apart (counters that move show which blocks run). The values go to
 * C:\q2q-session\dsi-probe.csv (block,offset,first,second), written once at PASSIVE_LEVEL from DxgkDdiStartDevice,
 * after the runner left TWRP staged in boot (a synchronous abort here still returns to TWRP).
 */
#include <ntstrsafe.h>

typedef struct { const char *Name; ULONGLONG Pa; ULONG Bytes; } Q2Q_DSI_BLOCK;
static const Q2Q_DSI_BLOCK Q2qDsiBlocks[] = {
    { "mdss_top", 0x0AE00000ULL, 0x100 },
    { "mdp_top", 0x0AE01000ULL, 0x494 },
    { "ctl0", 0x0AE16000ULL, 0x1e8 },
    { "intf1", 0x0AE36000ULL, 0x2c4 },
    { "pp0", 0x0AE6A000ULL, 0xd4 },
    { "pp1", 0x0AE6B000ULL, 0xd4 },
    { "dsc0", 0x0AE81000ULL, 0x100 },
    { "dsi0", 0x0AE94000ULL, 0x400 },
};
#define Q2Q_DSI_BLOCK_COUNT (sizeof(Q2qDsiBlocks) / sizeof(Q2qDsiBlocks[0]))
#define Q2Q_DSI_MAX_DWORDS 0x200U

static VOID q2q_dsi_probe(VOID)
{
    ULONG (*first)[Q2Q_DSI_MAX_DWORDS] = NULL, b, i, done = 0;
    PCHAR text = NULL;
    SIZE_T cap = 256 * 1024, used = 0;
    LARGE_INTEGER delay;
    NTSTATUS status = STATUS_SUCCESS;
    if (KeGetCurrentIrql() != PASSIVE_LEVEL) return;
    first = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*first) * Q2Q_DSI_BLOCK_COUNT, Q2Q_WDDM_TAG);
    text = ExAllocatePool2(POOL_FLAG_NON_PAGED, cap, Q2Q_WDDM_TAG);
    if (!first || !text) goto out;
    for (b = 0; b < Q2Q_DSI_BLOCK_COUNT; ++b) {
        PHYSICAL_ADDRESS pa;
        volatile ULONG *regs;
        pa.QuadPart = (LONGLONG)Q2qDsiBlocks[b].Pa;
        regs = MmMapIoSpaceEx(pa, Q2qDsiBlocks[b].Bytes, PAGE_READWRITE | PAGE_NOCACHE);
        if (!regs) continue;
        for (i = 0; i < Q2qDsiBlocks[b].Bytes / 4U; ++i) first[b][i] = READ_REGISTER_ULONG(regs + i);
        MmUnmapIoSpace((PVOID)regs, Q2qDsiBlocks[b].Bytes);
        done |= 1U << b;
    }
    q2q_wddm_event("wddm56_dsi_probe_first_pass_blocks", STATUS_SUCCESS, done);
    delay.QuadPart = -1000000LL; /* 100 ms */
    KeDelayExecutionThread(KernelMode, FALSE, &delay);
    for (b = 0; b < Q2Q_DSI_BLOCK_COUNT && NT_SUCCESS(status); ++b) {
        PHYSICAL_ADDRESS pa;
        volatile ULONG *regs;
        if (!(done & (1U << b))) continue;
        pa.QuadPart = (LONGLONG)Q2qDsiBlocks[b].Pa;
        regs = MmMapIoSpaceEx(pa, Q2qDsiBlocks[b].Bytes, PAGE_READWRITE | PAGE_NOCACHE);
        if (!regs) continue;
        for (i = 0; i < Q2qDsiBlocks[b].Bytes / 4U && NT_SUCCESS(status); ++i) {
            PCHAR end = NULL;
            size_t left = 0;
            ULONG second = READ_REGISTER_ULONG(regs + i);
            status = RtlStringCbPrintfExA(text + used, cap - used, &end, &left, 0, "%s,0x%03lx,0x%08lx,0x%08lx\r\n",
                Q2qDsiBlocks[b].Name, i * 4U, first[b][i], second);
            if (NT_SUCCESS(status)) used = (SIZE_T)(end - text);
        }
        MmUnmapIoSpace((PVOID)regs, Q2qDsiBlocks[b].Bytes);
    }
    q2q_wddm_event("wddm56_dsi_probe_text_bytes", status, used);
    if (used) {
        UNICODE_STRING name;
        OBJECT_ATTRIBUTES attributes;
        IO_STATUS_BLOCK iosb;
        HANDLE file = NULL;
        RtlInitUnicodeString(&name, L"\\??\\C:\\q2q-session\\dsi-probe.csv");
        InitializeObjectAttributes(&attributes, &name, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, NULL, NULL);
        status = ZwCreateFile(&file, GENERIC_WRITE | SYNCHRONIZE, &attributes, &iosb, NULL, FILE_ATTRIBUTE_NORMAL, 0,
            FILE_OVERWRITE_IF, FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE, NULL, 0);
        if (NT_SUCCESS(status)) {
            status = ZwWriteFile(file, NULL, NULL, NULL, &iosb, text, (ULONG)used, NULL, NULL);
            if (NT_SUCCESS(status)) status = ZwFlushBuffersFile(file, &iosb);
            ZwClose(file);
        }
        q2q_wddm_event("wddm56_dsi_probe_file_written", status, used);
    }
out:
    if (first) ExFreePoolWithTag(first, Q2Q_WDDM_TAG);
    if (text) ExFreePoolWithTag(text, Q2Q_WDDM_TAG);
}
