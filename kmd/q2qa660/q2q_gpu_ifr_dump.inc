/* SPDX-License-Identifier: GPL-2.0-only
 * Bounded recorder evidence through the existing synchronous journal writer.
 * Caller must run AFTER the CP guard. No provider/log-control writes.
 */
static PUCHAR NativeIfrBuffer;
static BOOLEAN NativeIfrAttempted;
NTSTATUS Q2qGpuBoReadNativeIfr(Q2Q_MMUI_MEMORY *,PVOID,SIZE_T,ULONGLONG *);

static NTSTATUS gpu_native_ifr_dump(VOID)
{
    ULONGLONG address=0;
    ULONG i;
    NTSTATUS read_status,logged;
    if (NativeIfrAttempted || !GpuBoOwner) return STATUS_INVALID_DEVICE_STATE;
    NativeIfrAttempted=TRUE;
    NativeIfrBuffer=ExAllocatePool2(POOL_FLAG_NON_PAGED,4096,'fi2Q');
    if (!NativeIfrBuffer) return STATUS_INSUFFICIENT_RESOURCES;
    RtlZeroMemory(NativeIfrBuffer,4096);
    read_status=Q2qGpuBoReadNativeIfr(GpuBoOwner,NativeIfrBuffer,4096,&address);
    logged=trace_val("gpu_ifr_snapshot_read_result",read_status,4096);
    if (NT_SUCCESS(logged)) logged=trace_val("gpu_ifr_current_log_va",read_status,address);
    /* Serialize the attempt buffer even on a failed exact-size copy. Its
     * unknown partial length/zero padding is NOT a complete recorder.
     * Every value retains the read status; no consumer may drop that gate. */
    for (i=0;i<512 && NT_SUCCESS(logged);++i)
        logged=trace_val("gpu_ifr_attempt_qword",read_status,
            *(UNALIGNED ULONGLONG *)(NativeIfrBuffer+i*8));
    if (NT_SUCCESS(logged)) logged=trace_val("gpu_ifr_serialized_buffer_bytes",STATUS_SUCCESS,4096);
    return NT_SUCCESS(read_status)?logged:read_status;
}
