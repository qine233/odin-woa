/* SPDX-License-Identifier: GPL-2.0-only
 * One owned CPU-only BO and native CB0 activation, retained until reboot.
 * Matched Normal-NC/native RW data recipe; CPU-only, not DMA/readback proof.
 */
static Q2Q_MMUI_MEMORY *GpuBoOwner;
static Q2Q_MMUI_BO *GpuBo;
NTSTATUS Q2qGpuBoActivateAndRetain(Q2Q_MMUI_MEMORY *owner);
NTSTATUS Q2qGpuBoAssociationCheck(Q2Q_MMUI_MEMORY *owner);
NTSTATUS Q2qGpuBoPowerCheck(Q2Q_MMUI_MEMORY *owner, ULONG *count);
NTSTATUS Q2qGpuBoMemoryContract(Q2Q_MMUI_MEMORY *, Q2Q_MMUI_BO *, ULONGLONG *);

static BOOLEAN gpu_bo_gate(VOID)
{
    return GpuOobAttempted && postvote_live_gate() &&
        !(READ_REGISTER_ULONG((volatile ULONG *)(RunCont + 0x1e340)) & 0xc0U);
}

static NTSTATUS gpu_sqe_stage_before_activation(VOID);
static NTSTATUS gpu_sqe_verify_after_activation(VOID);

static NTSTATUS gpu_cp_buffers_before_activation(VOID);

static NTSTATUS gpu_bo_stage(VOID)
{
    PWSTR list=NULL, entry;
    UNICODE_STRING link;
    PFILE_OBJECT file=NULL;
    PDEVICE_OBJECT device=NULL;
    PVOID cpu=NULL;
    ULONGLONG iova=0, mair=0;
    SIZE_T bytes=0;
    ULONG count=0, active=0, index;
    NTSTATUS status;
    if (GpuBoOwner || GpuBo || !gpu_bo_gate()) return STATUS_INVALID_DEVICE_STATE;
    status=IoGetDeviceInterfaces(&GfxGuid,NULL,0,&list);
    trace_val("gpu_cb0_present_provider_query",status,0);
    if (!NT_SUCCESS(status)) goto done;
    for (entry=list;*entry;entry+=wcslen(entry)+1) if (++count>4) break;
    if (count!=1) { status=STATUS_OBJECT_NAME_COLLISION; goto done; }
    RtlInitUnicodeString(&link,list);
    status=IoGetDeviceObjectPointer(&link,FILE_READ_DATA,&file,&device);
    if (!NT_SUCCESS(status)) goto done;
    if (!gpu_bo_gate()) { status=STATUS_DEVICE_NOT_READY; goto done; }
    status=Q2qMmuiMemoryOpen(device,file,&GpuBoOwner);
    trace_val("gpu_cb0_open_own_inactive_association",status,0);
    if (!NT_SUCCESS(status)) goto done;
    status=Q2qGpuBoPowerCheck(GpuBoOwner,&active);
    trace_val("gpu_cb0_native_power_hold",status,active);
    if (!NT_SUCCESS(status) || !gpu_bo_gate()) {
        if (NT_SUCCESS(status)) status=STATUS_DEVICE_NOT_READY;
        goto done;
    }
    status=Q2qMmuiBoCreate(GpuBoOwner,4096,&GpuBo);
    trace_val("gpu_cb0_create_cpu_only_bo",status,4096);
    if (!NT_SUCCESS(status)) goto done;
    status=Q2qMmuiBoView(GpuBoOwner,GpuBo,&cpu,&iova,&bytes);
    if (!NT_SUCCESS(status)) goto done;
    if (!cpu || bytes!=4096 || iova<0x100000000ULL || iova>0x100200000ULL-bytes) {
        status=STATUS_DEVICE_PROTOCOL_ERROR; goto done;
    }
    status=Q2qGpuBoMemoryContract(GpuBoOwner,GpuBo,&mair);
    trace_val("gpu_cb0_nc_rw_contract_before_activation",status,0x161);
    trace_val("gpu_cb0_cpu_mair_raw",status,mair);
    if (!NT_SUCCESS(status)) goto done;
    for (index=0;index<1024;++index) ((ULONG *)cpu)[index]=0x660cb001;
    _DataSynchronizationBarrier();
    trace_val("gpu_cb0_cpu_bo_iova",STATUS_SUCCESS,iova);
    if (!gpu_bo_gate()) { status=STATUS_DEVICE_NOT_READY; goto done; }
    status=gpu_sqe_stage_before_activation();
    if (!NT_SUCCESS(status)) goto done;
    status=gpu_cp_buffers_before_activation();
    if (!NT_SUCCESS(status)) goto done;
    status=trace_val("gpu_cb0_native_activate_attempted",STATUS_SUCCESS,0);
    if (!NT_SUCCESS(status)) goto done;
    status=Q2qGpuBoActivateAndRetain(GpuBoOwner);
    trace_val("gpu_cb0_native_activate_result",status,0);
    if (!NT_SUCCESS(status)) goto done;
    status=Q2qGpuBoAssociationCheck(GpuBoOwner);
    trace_val("gpu_cb0_native_active_domain_verified",status,1);
    if (!NT_SUCCESS(status)) goto done;
    status=Q2qGpuBoPowerCheck(GpuBoOwner,&active);
    trace_val("gpu_cb0_native_power_requalified",status,active);
    if (!NT_SUCCESS(status)) goto done;
    status=Q2qGpuBoMemoryContract(GpuBoOwner,GpuBo,&mair);
    trace_val("gpu_cb0_nc_rw_contract_after_activation",status,0x161);
    if (!NT_SUCCESS(status)) goto done;
    _DataSynchronizationBarrier();
    for (index=0;index<1024;++index) if (((volatile ULONG *)cpu)[index]!=0x660cb001) break;
    if (index!=1024) status=STATUS_DEVICE_PROTOCOL_ERROR;
    trace_val("gpu_cb0_nc_cpu_words_unchanged",status,index);
    if (NT_SUCCESS(status) && !gpu_bo_gate()) status=STATUS_DEVICE_NOT_READY;
    if (NT_SUCCESS(status)) status=gpu_sqe_verify_after_activation();
done:
    /* Even an error can follow native state changes. Never detach/free this
     * owner or its BO while either GMU or GPU can still access a translation. */
    trace_val("gpu_cb0_owner_retained_until_reboot",status,GpuBoOwner!=NULL);
    if (file) ObDereferenceObject(file);
    if (list) ExFreePool(list);
    return status;
}
