/* SPDX-License-Identifier: GPL-2.0-only
 * Read-only GX state through the owned framework mapping, while OOB is held.
 * Register indices are from the pinned q2q a6xx_reg.h, converted to bytes.
 */
static BOOLEAN GxSnapshotAttempted;

static BOOLEAN gpu_gx_live_gate(VOID)
{
    return RunGfx && GpuBoOwner && gpu_bo_gate() &&
        NT_SUCCESS(Q2qGpuBoAssociationCheck(GpuBoOwner));
}

static NTSTATUS gpu_gx_snapshot(VOID)
{
    static const ULONG offsets[] = {0x840,0x84c,0x804,0x2020,0x2018,0x201c,0x2000,0x2084};
    static const char *names[] = {"gx_rbbm_status_raw","gx_rbbm_status3_raw","gx_irq_status_raw",
        "gx_cp_sqe_control_raw","gx_cp_rb_read_raw","gx_cp_rb_write_raw","gx_cp_rb_base_low_raw","gx_cp_hw_fault_raw"};
    ULONG i, value;
    NTSTATUS status;
    if (GxSnapshotAttempted || !gpu_gx_live_gate()) return STATUS_INVALID_DEVICE_STATE;
    status=trace_val("gx_readonly_snapshot_attempted",STATUS_SUCCESS,8);
    if (!NT_SUCCESS(status)) return status;
    GxSnapshotAttempted=TRUE;
    for (i=0;i<8;++i) {
        if (!gpu_gx_live_gate()) return STATUS_DEVICE_NOT_READY;
        value=READ_REGISTER_ULONG((volatile ULONG *)(RunGfx+offsets[i]));
        status=trace_val(names[i],STATUS_SUCCESS,value);
        if (!NT_SUCCESS(status)) return status;
        if (!gpu_gx_live_gate()) return STATUS_DEVICE_NOT_READY;
    }
    return trace_val("gx_readonly_snapshot_complete",STATUS_SUCCESS,8);
}
