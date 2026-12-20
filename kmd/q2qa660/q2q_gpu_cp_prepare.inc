/* SPDX-License-Identifier: GPL-2.0-only
 * Owned typed CP buffers and source-derived GBIF unhalt, without CP start.
 */
static Q2Q_MMUI_BO *CpBos[3];
static PVOID CpCpus[3];
static ULONGLONG CpIovas[3];
static BOOLEAN CpBuffersAttempted, CpUnhaltAttempted;
NTSTATUS Q2qGpuBoCreateRing(Q2Q_MMUI_MEMORY *,Q2Q_MMUI_BO **);

static NTSTATUS gpu_cp_buffers_before_activation(VOID)
{
    static const SIZE_T sizes[3]={32768,4096,4096};
    SIZE_T bytes;
    ULONGLONG mair;
    ULONG i,j;
    NTSTATUS status;
    if (CpBuffersAttempted || !GpuBoOwner || !gpu_bo_gate()) return STATUS_INVALID_DEVICE_STATE;
    status=trace_val("cp_buffers_attempted",STATUS_SUCCESS,3);
    if (!NT_SUCCESS(status)) return status;
    CpBuffersAttempted=TRUE;
    for (i=0;i<3;++i) {
        if (!gpu_bo_gate()) return STATUS_DEVICE_NOT_READY;
        status=i==0?Q2qGpuBoCreateRing(GpuBoOwner,&CpBos[i]):
            Q2qMmuiBoCreate(GpuBoOwner,sizes[i],&CpBos[i]);
        if (!NT_SUCCESS(status)) return status;
        bytes=0;
        status=Q2qMmuiBoView(GpuBoOwner,CpBos[i],&CpCpus[i],&CpIovas[i],&bytes);
        if (!NT_SUCCESS(status)) return status;
        if (!CpCpus[i] || bytes!=sizes[i] || (CpIovas[i]&4095U) ||
                CpIovas[i]<0x100000000ULL || CpIovas[i]>0x100200000ULL-bytes)
            return STATUS_DEVICE_PROTOCOL_ERROR;
        for (j=0;j<i;++j)
            if (CpCpus[i]==CpCpus[j] || (CpIovas[i]<CpIovas[j]+sizes[j] &&
                    CpIovas[j]<CpIovas[i]+sizes[i])) return STATUS_DEVICE_PROTOCOL_ERROR;
        if (CpIovas[i]<GpuSqeIova+Q2Q_SQE_BO_BYTES &&
                GpuSqeIova<CpIovas[i]+bytes) return STATUS_DEVICE_PROTOCOL_ERROR;
        status=Q2qGpuBoMemoryContract(GpuBoOwner,CpBos[i],&mair);
        if (!NT_SUCCESS(status)) return status;
        RtlFillMemory(CpCpus[i],bytes,i==0?0xaa:i==1?0xa5:0);
        _DataSynchronizationBarrier();
        status=trace_val(i==0?"cp_ring_ro_nx_iova":i==1?"cp_result_rw_nx_iova":"cp_reglist_rw_nx_iova",
            STATUS_SUCCESS,CpIovas[i]);
        if (!NT_SUCCESS(status)) return status;
    }
    return trace_val("cp_buffers_staged_cpu_only",STATUS_SUCCESS,3);
}

static NTSTATUS gpu_cp_buffers_after_activation(VOID)
{
    static const ULONG sizes[3]={32768,4096,4096};
    ULONG i,j;
    ULONGLONG mair;
    NTSTATUS status;
    if (!CpBuffersAttempted || !gpu_gx_live_gate()) return STATUS_DEVICE_NOT_READY;
    for (i=0;i<3;++i) {
        if (!CpBos[i] || !CpCpus[i]) return STATUS_INVALID_DEVICE_STATE;
        status=Q2qGpuBoMemoryContract(GpuBoOwner,CpBos[i],&mair);
        if (!NT_SUCCESS(status)) return status;
        _DataSynchronizationBarrier();
        for (j=0;j<sizes[i];++j)
            if (((volatile UCHAR *)CpCpus[i])[j]!=(i==0?0xaa:i==1?0xa5:0))
                return STATUS_DEVICE_PROTOCOL_ERROR;
        if (!gpu_gx_live_gate()) return STATUS_DEVICE_NOT_READY;
    }
    return trace_val("cp_buffers_retained_cpu_verified",STATUS_SUCCESS,3);
}


#include "q2q_gpu_cp_bootstrap.inc"
