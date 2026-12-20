/* SPDX-License-Identifier: GPL-2.0-only
 * Bounded cold-only GMU FW_INIT experiment. Not a rendering miniport.
 * No RSC/PDC votes, IRQ handler, HFI command or GPU submission.
 */
#include <ntifs.h>
#include <dispmprt.h>
#include <ntstrsafe.h>
#include "q2q_a660_gmu_memory.h"
#include "q2q_a660_gmu_power.h"
#include "q2q_a660_tcm_load.h"
#include "q2q_a660_gmu_start_guard.h"
#include "q2q_gmu_cold_trial.h"

static NTSTATUS trace_val(const char *stage, NTSTATUS status, ULONGLONG value);
static NTSTATUS cold_start(VOID);
static PUCHAR RunCont, RunGpucc, RunRsc;
static BOOLEAN RunUnsafe, RunBackingPinned, RunReleased, RunConfigured;
static Q2Q_GMU_MEMORY *MemoryOwner;
static uint32_t *TcmBackup, *TcmExpected, *TcmReadback;
static struct q2q_hfi_memory_plan HfiPlan;
static ULONG LastGmuIrq, LastAoIrq;
static ULONG LoadedCoreVersion, LoadedHfiVersion;
static const GUID GfxGuid = {0x9833c712,0x3292,0x4ffb,{0xb0,0xf4,0x2b,0xd2,0x0e,0x1f,0x7f,0x66}};

static BOOLEAN live_power(VOID)
{
    ULONG cx, ahb, gmu;
    if (RunUnsafe || !RunCont || !RunGpucc || !RunRsc) goto reject;
    cx = READ_REGISTER_ULONG((volatile ULONG *)(RunGpucc + 0x106c));
    ahb = READ_REGISTER_ULONG((volatile ULONG *)(RunGpucc + 0x1078));
    gmu = READ_REGISTER_ULONG((volatile ULONG *)(RunGpucc + 0x1098));
    if ((cx & 0x80000000U) && !(ahb & 0x80000000U) && !(gmu & 0x80000000U)) return TRUE;
reject:
    RunUnsafe = TRUE;
    return FALSE;
}

static BOOLEAN reset_power_gate(PVOID context)
{
    UNREFERENCED_PARAMETER(context);
    if (!live_power() || RunReleased) return FALSE;
    if (READ_REGISTER_ULONG((volatile ULONG *)(RunCont + 0x1e000)) == 1 &&
        READ_REGISTER_ULONG((volatile ULONG *)(RunCont + 0x1e070)) == 0 &&
        READ_REGISTER_ULONG((volatile ULONG *)(RunCont + 0x1e600)) == 0 &&
        READ_REGISTER_ULONG((volatile ULONG *)(RunCont + 0x2ec40)) == 0) return TRUE;
    RunUnsafe = TRUE;
    return FALSE;
}

#include "q2q_gmu_cold_pnp.c.inc"

/* Enumerated writes only, all in the owned GMU CX/AO range. These are the
 * Samsung cold register_config/power_config contract, NOT donor rail votes.
 * IRQs remain fully masked because no own async ISR/worker is installed. */
static NTSTATUS write_config(ULONG offset, ULONG value)
{
    static const ULONG offsets[] = {
        0x1e3c4,0x1e3c0,0x1e730,0x1e004,0x1e614,0x1e610,
        0x2ec44,0x1e0b4,0x1e404,0x1e608,0x1e400,
        0x1d03c,0x1d000,0x1d004,0x1e300,0x1e3a0,
        0x1e64c,0x2ec18,0x1e070
    };
    ULONG i;
    for (i = 0; i < RTL_NUMBER_OF(offsets); ++i)
        if (offset == offsets[i]) break;
    if (i == RTL_NUMBER_OF(offsets) || !reset_power_gate(NULL)) return STATUS_DEVICE_NOT_READY;
    WRITE_REGISTER_ULONG((volatile ULONG *)(RunCont + offset), value);
    _DataSynchronizationBarrier();
    return STATUS_SUCCESS;
}

static int tcm_gate(void *context) { return reset_power_gate(context) ? 1 : 0; }
static int read_bank(void *context, uint32_t bank, uint32_t *data)
{
    UNREFERENCED_PARAMETER(context);
    if (bank > 1 || !reset_power_gate(NULL)) return 0;
    READ_REGISTER_BUFFER_ULONG((volatile ULONG *)(RunCont + (bank ? 0x11000 : 0xd000)),
        (PULONG)data, 4096);
    return 1;
}
static int write_words(void *context, uint32_t bank, uint32_t offset, const uint32_t *data, uint32_t count)
{
    UNREFERENCED_PARAMETER(context);
    if (bank > 1 || offset > 4096 || count > 4096 - offset || !reset_power_gate(NULL)) return 0;
    WRITE_REGISTER_BUFFER_ULONG((volatile ULONG *)(RunCont + (bank ? 0x11000 : 0xd000) + offset * 4U),
        (PULONG)data, count);
    _DataSynchronizationBarrier();
    return 1;
}
static int verify_external(void *context, uint32_t address, const uint8_t *data, uint32_t bytes)
{
    PVOID cpu = NULL;
    ULONGLONG iova = 0;
    SIZE_T size = 0;
    ULONG slot;
    UNREFERENCED_PARAMETER(context);
    for (slot = 0; slot < 6; ++slot) {
        if (!NT_SUCCESS(Q2qGmuMemoryView(MemoryOwner, slot, &cpu, &iova, &size))) return 0;
        if ((ULONGLONG)address >= iova && (ULONGLONG)address + bytes <= iova + size)
            return RtlCompareMemory((PUCHAR)cpu + (address - iova), data, bytes) == bytes;
    }
    return 0;
}

static int qualify_memory(void *context)
{
    ULONG active_count = 0;
    NTSTATUS status;
    UNREFERENCED_PARAMETER(context);
    if (!RunBackingPinned || !MemoryOwner || !TcmBackup || !TcmExpected || !TcmReadback) return -101;
    status = Q2qGmuMemoryPowerCheck(MemoryOwner, &active_count);
    trace_val("cold_native_mmui_power_requalified", status, active_count);
    if (!NT_SUCCESS(status)) return -108;
    status = Q2qGmuMemoryAssociationCheck(MemoryOwner);
    trace_val("cold_native_mmui_association_requalified", status, NT_SUCCESS(status) ? 1 : 0);
    return NT_SUCCESS(status) ? 0 : -109;
}
static int qualify_power(void *context)
{
    ULONG busy, request, ack, gmu_mask, ao_mask;
    UNREFERENCED_PARAMETER(context);
    if (!RunConfigured || !reset_power_gate(NULL)) return -102;
    busy = READ_REGISTER_ULONG((volatile ULONG *)(RunRsc + 0x404));
    request = READ_REGISTER_ULONG((volatile ULONG *)(RunCont + 0x2ec1c));
    ack = READ_REGISTER_ULONG((volatile ULONG *)(RunCont + 0x2ec20));
    gmu_mask = READ_REGISTER_ULONG((volatile ULONG *)(RunCont + 0x1e64c));
    ao_mask = READ_REGISTER_ULONG((volatile ULONG *)(RunCont + 0x2ec18));
    trace_val("cold_qualify_rscc_busy_raw", STATUS_SUCCESS, busy);
    trace_val("cold_qualify_rscc_req_raw", STATUS_SUCCESS, request);
    trace_val("cold_qualify_rscc_ack_raw", STATUS_SUCCESS, ack);
    trace_val("cold_qualify_gmu_irq_mask_raw", STATUS_SUCCESS, gmu_mask);
    trace_val("cold_qualify_ao_irq_mask_raw", STATUS_SUCCESS, ao_mask);
    /* q2q AO implements six event bits (XML bits0..5). The actual all-ones
     * write reads back0x3f; reserved high bits are not masking controls.
     * Still require EVERY implemented event masked and no unexpected bits. */
    if (busy != 0 || request != 0 || ack != 0 ||
        gmu_mask != 0xffffffffU || ao_mask != 0x3fU) return -103;
    return 0;
}
static int clear_init(void *context)
{ UNREFERENCED_PARAMETER(context);return NT_SUCCESS(write_config(0x1e070, 0)) ? 0 : -104; }
static int sample(void *context, struct q2q_gmu_start_sample *state)
{
    UNREFERENCED_PARAMETER(context);
    if (!live_power()) return -105;
    state->fw_init = READ_REGISTER_ULONG((volatile ULONG *)(RunCont + 0x1e070));
    /* These identify the VERIFIED LOADED image, not a runtime version query.
     * Native startup polls FW_INIT, without touching TCM while CM3 runs. */
    state->core_version = LoadedCoreVersion;
    state->hfi_version = LoadedHfiVersion;
    if (!RunReleased || (state->fw_init & 0x1ffU) == 0x100U)
        LastGmuIrq = READ_REGISTER_ULONG((volatile ULONG *)(RunCont + 0x1e648));
    LastAoIrq = READ_REGISTER_ULONG((volatile ULONG *)(RunCont + 0x2ec14));
    /* Any pending GMU event is conservatively unexpected before HFI_CTRL_INIT;
     * log the raw value and do not falsely attribute every bit to CM3 fault. */
    state->faults = (LastGmuIrq ? 0x10000U : 0U) | (LastAoIrq & 0x29U);
    return 0;
}
static int release_reset(void *context)
{
    UNREFERENCED_PARAMETER(context);
    if (qualify_power(NULL) != 0) return -106;
#ifdef Q2Q_GMU_PRE_RELEASE
    if (Q2Q_GMU_PRE_RELEASE() != 0) return -111;
#endif
    RunReleased = TRUE;
    trace_val("cold_cm3_release_attempted", STATUS_SUCCESS, 1);
    WRITE_REGISTER_ULONG((volatile ULONG *)(RunCont + 0x1e000), 0);
    /* The register DDI orders the release. The original BSP proceeds to
     * FW_INIT polling without an additional global completion barrier.
     * Returning from this write does not itself prove firmware execution. */
    trace_val("cold_cm3_reset_write_issued", STATUS_SUCCESS, 1);
    return 0;
}
static int delay_one_ms(void *context)
{
    LARGE_INTEGER interval;
    UNREFERENCED_PARAMETER(context);
    interval.QuadPart = -10000;
    return NT_SUCCESS(KeDelayExecutionThread(KernelMode, FALSE, &interval)) ? 0 : -107;
}
static uint64_t now_us(void *context)
{
    ULONGLONG stamp;
    UNREFERENCED_PARAMETER(context);
    return KeQueryInterruptTimePrecise(&stamp) / 10U;
}

static NTSTATUS configure_cold(VOID)
{
    static const ULONG offsets[] = {
        0x1e3c4,0x1e3c0,0x1e730,0x1e004,0x1e614,0x1e610,
        0x2ec44,0x1e0b4,0x1e404,0x1e608,0x1e400,
        0x1d03c,0x1d000,0x1d004,0x1e300,0x1e3a0,0x1e64c,0x2ec18
    };
    ULONG values[] = {1,1,1,2,HfiPlan.hfi_address,1,0x80a008a0,0x4052,0,0x06060100,
        HfiPlan.log_register,1,1,1,0x09c40400,0,0xffffffff,0xffffffff};
    ULONG i;
    NTSTATUS status;
    if (!reset_power_gate(NULL)) return STATUS_DEVICE_NOT_READY;
    values[15] = READ_REGISTER_ULONG((volatile ULONG *)(RunCont + 0x1e3a0)) | 0x0f11U;
    for (i = 0; i < RTL_NUMBER_OF(offsets); ++i) {
        status = write_config(offsets[i], values[i]);
        if (!NT_SUCCESS(status)) return status;
    }
    RunConfigured = TRUE;
    return STATUS_SUCCESS;
}

static NTSTATUS cold_start(VOID)
{
    PWSTR list = NULL, entry;
    UNICODE_STRING link;
    PFILE_OBJECT file = NULL;
    PDEVICE_OBJECT device = NULL;
    struct q2q_tcm_io io = {NULL,tcm_gate,read_bank,write_words,verify_external};
    struct q2q_tcm_load_result loaded = {0};
    struct q2q_gmu_start_ops ops = {
        NULL,qualify_memory,qualify_power,clear_init,sample,release_reset,delay_one_ms,now_us
    };
    struct q2q_gmu_start_result started = {0};
    NTSTATUS status, cleanup;
    ULONG count = 0, active_count = 0;
    ULONG initial[9], index;
    static const ULONG initial_offsets[] = {0x10,0x404,0x1e730,0x2ec1c,0x2ec20,0x1e3a0,0x1e3b0,0x1e0b4,0x1e004};
    static const ULONG initial_expected[] = {0,0,0,0,0,0,15,0x4052,0};
    static const PCSTR initial_names[] = {"rsc_status0","rsc_busy","general7","rsc_req","rsc_ack",
        "rpmh_ctrl","rpmh_power","cm3_config","cm3_boot"};
    char label[80];
    int code;
    PAGED_CODE();
    if (MemoryOwner || !reset_power_gate(NULL)) return STATUS_DEVICE_NOT_READY;
    /* Cold-only policy from the new actual readiness capture, requalified on
     * THIS boot. No warm wake, RSC/PDC programming or guessed vote is attempted.
     * Samsung first_boot reaches FW_INIT before first PDC/RSC loading. */
    for (index = 0; index < RTL_NUMBER_OF(initial); ++index) {
        if (!reset_power_gate(NULL)) return STATUS_DEVICE_NOT_READY;
        initial[index] = READ_REGISTER_ULONG((volatile ULONG *)(
            (index < 2 ? RunRsc : RunCont) + initial_offsets[index]));
    }
    for (index = 0; index < RTL_NUMBER_OF(initial); ++index) {
        RtlStringCbPrintfA(label, sizeof(label), "cold_initial_%s_raw", initial_names[index]);
        trace_val(label, STATUS_SUCCESS, initial[index]);
    }
    for (index = 0; index < RTL_NUMBER_OF(initial); ++index) {
        if (initial[index] != initial_expected[index]) {
            trace_val("cold_exact_initial_state_rejected", STATUS_DEVICE_NOT_READY, index);
            return STATUS_DEVICE_NOT_READY;
        }
    }
    trace_val("cold_exact_initial_state_verified", STATUS_SUCCESS, 1);
    status = IoGetDeviceInterfaces(&GfxGuid, NULL, 0, &list);
    if (!NT_SUCCESS(status)) goto done;
    for (entry = list; *entry; entry += wcslen(entry) + 1)
        if (++count > 4) { status = STATUS_BUFFER_OVERFLOW; goto done; }
    if (count != 1) { status = STATUS_OBJECT_NAME_COLLISION; goto done; }
    RtlInitUnicodeString(&link, list);
    status = IoGetDeviceObjectPointer(&link, FILE_READ_DATA, &file, &device);
    if (!NT_SUCCESS(status)) goto done;
    status = Q2qGmuMemoryOpen(device, file, reset_power_gate, NULL, &MemoryOwner);
    trace_val("cold_open_cb4_owner", status, 0);
    if (!NT_SUCCESS(status)) goto done;
    status = Q2qGmuMemoryPowerCheck(MemoryOwner, &active_count);
    trace_val("cold_native_mmui_power_hold", status, active_count);
    if (!NT_SUCCESS(status)) goto done;
    status = Q2qGmuMemoryPrepare(MemoryOwner);
    trace_val("cold_eight_children_prepared", status, 233472);
    if (!NT_SUCCESS(status)) goto done;
    status = Q2qGmuMemoryPlan(MemoryOwner, &HfiPlan);
    if (!NT_SUCCESS(status)) goto done;
    status = Q2qGmuMemoryPublish(MemoryOwner);
    trace_val("cold_initial_memory_published", status, 8);
    if (!NT_SUCCESS(status)) goto done;
    trace_val("cold_native_mmui_association_activation_attempted", STATUS_SUCCESS, 1);
    status = Q2qGmuMemoryActivate(MemoryOwner);
    trace_val("cold_native_mmui_association_activated", status, 1);
    if (!NT_SUCCESS(status)) goto done;
    TcmBackup = ExAllocatePool2(POOL_FLAG_NON_PAGED, 32768, 'lc2Q');
    TcmExpected = ExAllocatePool2(POOL_FLAG_NON_PAGED, 32768, 'lc2Q');
    TcmReadback = ExAllocatePool2(POOL_FLAG_NON_PAGED, 32768, 'lc2Q');
    if (!TcmBackup || !TcmExpected || !TcmReadback) { status = STATUS_INSUFFICIENT_RESOURCES; goto done; }
    /* Arm backing retention EARLY, before TCM writes. This software pin is NOT
     * evidence of a reset write; cold_cm3_release_attempted records that
     * distinct later operation. Nothing below can reclaim these children. */
    status = Q2qGmuMemoryMarkRelease(MemoryOwner);
    if (!NT_SUCCESS(status)) goto done;
    RunBackingPinned = TRUE;
    trace_val("cold_backing_retention_armed_not_reset_release", STATUS_SUCCESS, 1);
    code = q2q_tcm_load_retained(&io, Q2Q_GMU_FIRMWARE, sizeof(Q2Q_GMU_FIRMWARE),
        Q2Q_FW_REGIONS, RTL_NUMBER_OF(Q2Q_FW_REGIONS), TcmBackup, TcmExpected, TcmReadback, &loaded);
    status = code == 0 ? STATUS_SUCCESS : STATUS_DEVICE_NOT_READY;
    trace_val("cold_tcm_load_retained_result", status, (ULONGLONG)(LONG64)code);
    trace_val("cold_tcm_stage_verified", status, loaded.stage.stage_verified);
    trace_val("cold_tcm_core_version", status, loaded.stage.core_version_from_loaded_tcm);
    trace_val("cold_tcm_hfi_version", status, loaded.hfi_version);
    if (!NT_SUCCESS(status)) goto done;
    LoadedCoreVersion = loaded.stage.core_version_from_loaded_tcm;
    LoadedHfiVersion = loaded.hfi_version;
    trace_val("cold_version_origin_pre_release_tcm_not_runtime_query", STATUS_SUCCESS, 1);
    status = configure_cold();
    trace_val("cold_register_config_completed", status, 1);
    if (!NT_SUCCESS(status)) goto done;
    status=timed_log_begin();
    if (!NT_SUCCESS(status)) goto done;
    code = q2q_gmu_start_once(&ops, &started);
    {
        NTSTATUS flushed=timed_log_end();
        NTSTATUS reported=trace_val("cold_timed_flush_result",flushed,TimedFlushed);
        if (NT_SUCCESS(reported)) reported=trace_val("cold_timed_deferred_rows",STATUS_SUCCESS,TimedCount);
        if (NT_SUCCESS(reported)) reported=trace_val("cold_guard_sample_count",STATUS_SUCCESS,started.samples);
        if (!NT_SUCCESS(flushed) || !NT_SUCCESS(reported)) {
            status=NT_SUCCESS(flushed)?reported:flushed;
            goto done;
        }
    }
    status = code == 0 ? STATUS_SUCCESS : STATUS_DEVICE_NOT_READY;
    trace_val("cold_start_guard_result", status, (ULONGLONG)(LONG64)code);
    trace_val("cold_callback_status", status, (ULONGLONG)(LONG64)started.callback_status);
    trace_val("cold_fresh_fw_init_verified", status, started.fresh_fw_init);
    trace_val("cold_fw_init_result", status, started.last.fw_init);
    trace_val("cold_fw_init_elapsed_us", status, started.elapsed_us);
    trace_val("cold_gmu_pending_irq_raw", status, LastGmuIrq);
    trace_val("cold_ao_pending_irq_raw", status, LastAoIrq);
#ifdef Q2Q_GMU_POST_INIT
    if (code == 0 && started.fresh_fw_init) status = Q2Q_GMU_POST_INIT();
#endif
done:
    if (MemoryOwner && !RunBackingPinned) {
        cleanup = Q2qGmuMemoryClose(&MemoryOwner);
        trace_val("cold_prewrite_memory_cleanup", cleanup, 0);
        if (!NT_SUCCESS(cleanup)) status = cleanup;
    }
    if (MemoryOwner && Q2qGmuMemoryRetained(MemoryOwner)) {
        cleanup = Q2qGmuMemorySealRetention(MemoryOwner);
        trace_val("cold_terminal_gate_callback_sealed", cleanup, 1);
        if (!NT_SUCCESS(cleanup)) status = cleanup;
        if (!RunBackingPinned) RunUnsafe = TRUE;
    }
    if (!RunBackingPinned && !RunUnsafe) {
        if (TcmBackup) { ExFreePoolWithTag(TcmBackup, 'lc2Q'); TcmBackup = NULL; }
        if (TcmExpected) { ExFreePoolWithTag(TcmExpected, 'lc2Q'); TcmExpected = NULL; }
        if (TcmReadback) { ExFreePoolWithTag(TcmReadback, 'lc2Q'); TcmReadback = NULL; }
    }
    trace_val("cold_all_backing_retained_until_reboot", status, MemoryOwner != NULL);
    trace_val("cold_actual_reset_release_attempted", status, RunReleased);
    if (file) ObDereferenceObject(file);
    if (list) ExFreePool(list);
    return status;
}
