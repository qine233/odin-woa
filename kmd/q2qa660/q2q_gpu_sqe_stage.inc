/* SPDX-License-Identifier: GPL-2.0-only
 * CPU-only measured SQE staging in its typed RO/execute BO.
 * No SQE register programming, ring kick or secure-mode operation.
 */
#include "q2q_measured_sqe.h"
static Q2Q_MMUI_BO *GpuSqeBo;
static PVOID GpuSqeCpu;
static ULONGLONG GpuSqeIova;
static BOOLEAN SqeAttempted, SqeStaged;
NTSTATUS Q2qGpuBoCreateSqe(Q2Q_MMUI_MEMORY *,Q2Q_MMUI_BO **);

static NTSTATUS gpu_sqe_content_check(VOID)
{
    ULONG i;
    volatile UCHAR *cpu=GpuSqeCpu;
    if (!SqeStaged || !cpu) return STATUS_INVALID_DEVICE_STATE;
    _DataSynchronizationBarrier();
    for (i=0;i<Q2Q_SQE_BO_BYTES;++i)
        if (cpu[i]!=(i<Q2Q_SQE_PAYLOAD_BYTES?Q2qSqePayload[i]:0)) return STATUS_DEVICE_PROTOCOL_ERROR;
    return STATUS_SUCCESS;
}

static NTSTATUS gpu_sqe_stage_before_activation(VOID)
{
    SIZE_T bytes=0;
    ULONGLONG mair=0;
    ULONG count=0;
    NTSTATUS status;
    if (SqeAttempted || !GpuBoOwner || !gpu_bo_gate()) return STATUS_INVALID_DEVICE_STATE;
    status=Q2qGpuBoPowerCheck(GpuBoOwner,&count);
    trace_val("sqe_cb0_power_before_stage",status,count);
    if (!NT_SUCCESS(status)) return status;
    if (!count) return STATUS_DEVICE_NOT_READY;
    status=trace_val("sqe_cpu_stage_attempted",STATUS_SUCCESS,Q2Q_SQE_PAYLOAD_BYTES);
    if (!NT_SUCCESS(status)) return status;
    SqeAttempted=TRUE;
    status=Q2qGpuBoCreateSqe(GpuBoOwner,&GpuSqeBo);
    trace_val("sqe_native_ro_exec_bo_create",status,Q2Q_SQE_BO_BYTES);
    if (!NT_SUCCESS(status)) return status;
    status=Q2qMmuiBoView(GpuBoOwner,GpuSqeBo,&GpuSqeCpu,&GpuSqeIova,&bytes);
    if (!NT_SUCCESS(status)) return status;
    if (!GpuSqeCpu || bytes!=Q2Q_SQE_BO_BYTES || (GpuSqeIova&4095U) ||
            GpuSqeIova<0x100000000ULL || GpuSqeIova>0x100200000ULL-bytes)
        return STATUS_DEVICE_PROTOCOL_ERROR;
    status=Q2qGpuBoMemoryContract(GpuBoOwner,GpuSqeBo,&mair);
    trace_val("sqe_native_ro_exec_contract",status,0x2e1);
    if (!NT_SUCCESS(status)) return status;
    if (!gpu_bo_gate()) return STATUS_DEVICE_NOT_READY;
    RtlCopyMemory(GpuSqeCpu,Q2qSqePayload,Q2Q_SQE_PAYLOAD_BYTES);
    RtlZeroMemory((PUCHAR)GpuSqeCpu+Q2Q_SQE_PAYLOAD_BYTES,Q2Q_SQE_BO_BYTES-Q2Q_SQE_PAYLOAD_BYTES);
    _DataSynchronizationBarrier();
    SqeStaged=TRUE;
    status=gpu_sqe_content_check();
    trace_val("sqe_cpu_payload_and_padding_verified",status,Q2Q_SQE_PAYLOAD_BYTES);
    trace_val("sqe_cpu_owned_code_iova",status,GpuSqeIova);
    return status;
}

static NTSTATUS gpu_sqe_verify_after_activation(VOID)
{
    ULONGLONG mair=0;
    NTSTATUS status, logged;
    if (!gpu_bo_gate() || !NT_SUCCESS(Q2qGpuBoAssociationCheck(GpuBoOwner)))
        return STATUS_DEVICE_NOT_READY;
    status=Q2qGpuBoMemoryContract(GpuBoOwner,GpuSqeBo,&mair);
    trace_val("sqe_native_ro_exec_contract_after_activation",status,0x2e1);
    if (!NT_SUCCESS(status)) return status;
    status=gpu_sqe_content_check();
    if (NT_SUCCESS(status) && !gpu_bo_gate()) status=STATUS_DEVICE_NOT_READY;
    logged=trace_val("sqe_cpu_content_retained_after_activation",status,Q2Q_SQE_PAYLOAD_BYTES);
    return NT_SUCCESS(status)?logged:status;
}
