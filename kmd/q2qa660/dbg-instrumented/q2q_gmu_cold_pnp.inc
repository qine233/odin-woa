/* SPDX-License-Identifier: GPL-2.0-only
 * Owned PnP GPU_CC + PEP G1MD F0 + GMU CX/AO MMIO diagnostic.
 */
#define Q2Q_PNP_TAG 'p66Q'
typedef struct _Q2Q_PNP_CONTEXT {
    ULONG Magic;
    PDEVICE_OBJECT Pdo;
} Q2Q_PNP_CONTEXT;
static volatile LONG ActiveContexts;
static PFILE_OBJECT RetainedPepFile;
static INTERFACE RetainedPepInterface;

typedef NTSTATUS (*PEP_SINGLE_TEMPLATE)(PVOID aeob_blob, PVOID out_buf);
typedef NTSTATUS (*PEP_BATCH_TEMPLATE)(PVOID aeob_list, PVOID out_buf);
typedef struct _Q2Q_PEP_INTERFACE {
    INTERFACE Header;
    PEP_SINGLE_TEMPLATE Callback20;
    PEP_BATCH_TEMPLATE Callback28;
} Q2Q_PEP_INTERFACE;
C_ASSERT(sizeof(INTERFACE) == 32);
C_ASSERT(sizeof(Q2Q_PEP_INTERFACE) == 48);

static const GUID PepGuid = {0x09195dae, 0x6bd7, 0x4a9c, {0x8f, 0x3b, 0xc8, 0x35, 0x87, 0x3d, 0x4d, 0xae}};

static NTSTATUS copy_virtual(PVOID source, PVOID target, SIZE_T size)
{
    MM_COPY_ADDRESS address;
    SIZE_T copied = 0;
    NTSTATUS status;
    address.VirtualAddress = source;
    status = MmCopyMemory(target, address, size, MM_COPY_MEMORY_VIRTUAL, &copied);
    if (!NT_SUCCESS(status)) return status;
    return copied == size ? STATUS_SUCCESS : STATUS_PARTIAL_COPY;
}

static NTSTATUS pep_completion(PDEVICE_OBJECT device, PIRP irp, PVOID context)
{
    UNREFERENCED_PARAMETER(device);
    UNREFERENCED_PARAMETER(irp);
    KeSetEvent((PKEVENT)context, IO_NO_INCREMENT, FALSE);
    return STATUS_MORE_PROCESSING_REQUIRED;
}

static NTSTATUS query_pep_interface(PDEVICE_OBJECT device, Q2Q_PEP_INTERFACE *output)
{
    PIRP irp;
    PIO_STACK_LOCATION stack;
    KEVENT event;
    NTSTATUS status;
    RtlZeroMemory(output, sizeof(*output));
    irp = IoAllocateIrp(device->StackSize, FALSE);
    if (!irp) return STATUS_INSUFFICIENT_RESOURCES;
    KeInitializeEvent(&event, NotificationEvent, FALSE);
    IoSetCompletionRoutine(irp, pep_completion, &event, TRUE, TRUE, TRUE);
    irp->IoStatus.Status = STATUS_NOT_SUPPORTED;
    stack = IoGetNextIrpStackLocation(irp);
    stack->MajorFunction = IRP_MJ_PNP;
    stack->MinorFunction = IRP_MN_QUERY_INTERFACE;
    stack->Parameters.QueryInterface.InterfaceType = &PepGuid;
    stack->Parameters.QueryInterface.Interface = &output->Header;
    stack->Parameters.QueryInterface.Size = sizeof(*output);
    stack->Parameters.QueryInterface.Version = 2;
    stack->Parameters.QueryInterface.InterfaceSpecificData = NULL;
    status = IoCallDriver(device, irp);
    if (status == STATUS_PENDING)
        KeWaitForSingleObject(&event, Executive, KernelMode, FALSE, NULL);
    status = irp->IoStatus.Status;
    IoFreeIrp(irp);
    return status;
}

static NTSTATUS validate_pep_provider(Q2Q_PEP_INTERFACE *iface)
{
    static const UCHAR code_ref[16] = {0xff, 0x43, 0x00, 0xd1, 0xe0, 0x03, 0x00, 0xf9, 0xff, 0x43, 0x00, 0x91, 0xc0, 0x03, 0x5f, 0xd6};
    static const UCHAR code_cb20[16] = {0x7f, 0x23, 0x03, 0xd5, 0xfd, 0x7b, 0xbc, 0xa9, 0xfd, 0x03, 0x00, 0x91, 0xff, 0x43, 0x00, 0xd1};
    static const UCHAR code_cb28[16] = {0x7f, 0x23, 0x03, 0xd5, 0xfd, 0x7b, 0xba, 0xa9, 0xfd, 0x03, 0x00, 0x91, 0xff, 0x43, 0x00, 0xd1};
    UCHAR bytes[16];
    UCHAR header[96];
    ULONG pe_offset;
    PUCHAR module;
    NTSTATUS status;
    if (iface->Header.Size != sizeof(*iface) || iface->Header.Version != 2 ||
        !iface->Header.InterfaceReference || !iface->Header.InterfaceDereference ||
        !iface->Callback20 || !iface->Callback28)
        return STATUS_REVISION_MISMATCH;
    /* r98: everything below pins the *Fold3* qcpep8350.sys build: Callback20 at module+0x205E0,
     * Callback28 at +0x20A10, PE timestamp 0x2CB000 and exact instruction bytes.  The image on
     * this phone is the Surface Duo 2 build of the same SM8350 PEP, so those anchors cannot
     * match.  With Parameters\PepLoose=1 accept the interface from the driver itself (the
     * function pointers we call are the ones the driver handed us) and let the G1MD F0
     * callback decide whether this PEP understands the request. */
    if (q2q_param_ulong(L"PepLoose", 0) >= 1) {
        q2q_rawlog("pep_loose", STATUS_SUCCESS);
        return STATUS_SUCCESS;
    }
    if ((ULONG_PTR)iface->Callback20 < 0xffff0000000205e0ULL)
        return STATUS_INVALID_IMAGE_FORMAT;
    module = (PUCHAR)(ULONG_PTR)iface->Callback20 - 0x205e0;
    status = copy_virtual(module, header, 64);
    if (!NT_SUCCESS(status)) return status;
    pe_offset = *(UNALIGNED ULONG *)(header + 60);
    if (header[0] != 'M' || header[1] != 'Z' || pe_offset != 0x110)
        return STATUS_INVALID_IMAGE_FORMAT;
    status = copy_virtual(module + pe_offset, header, 84);
    if (!NT_SUCCESS(status)) return status;
    if (*(UNALIGNED ULONG *)header != 0x4550 || *(UNALIGNED USHORT *)(header + 4) != 0xaa64 ||
        *(UNALIGNED ULONG *)(header + 80) != 0x2cb000)
        return STATUS_INVALID_IMAGE_FORMAT;
    if ((PUCHAR)(ULONG_PTR)iface->Header.InterfaceReference != module + 0x45290 ||
        (PUCHAR)(ULONG_PTR)iface->Header.InterfaceDereference != module + 0x45290 ||
        (PUCHAR)(ULONG_PTR)iface->Callback28 != module + 0x20a10)
        return STATUS_REVISION_MISMATCH;
    status = copy_virtual(module + 0x45290, bytes, sizeof(bytes));
    if (!NT_SUCCESS(status) || RtlCompareMemory(bytes, code_ref, sizeof(bytes)) != sizeof(bytes))
        return STATUS_REVISION_MISMATCH;
    status = copy_virtual(module + 0x205e0, bytes, sizeof(bytes));
    if (!NT_SUCCESS(status) || RtlCompareMemory(bytes, code_cb20, sizeof(bytes)) != sizeof(bytes))
        return STATUS_REVISION_MISMATCH;
    status = copy_virtual(module + 0x20a10, bytes, sizeof(bytes));
    if (!NT_SUCCESS(status) || RtlCompareMemory(bytes, code_cb28, sizeof(bytes)) != sizeof(bytes))
        return STATUS_REVISION_MISMATCH;
    return STATUS_SUCCESS;
}

static NTSTATUS scoped_pdo(PDEVICE_OBJECT pdo)
{
    ULONG bytes = 0, capacity, offset;
    NTSTATUS status;
    PWCHAR ids;
    BOOLEAN found = FALSE;
    UNICODE_STRING wanted = RTL_CONSTANT_STRING(L"ACPI\\QCOM1A36");
    if (!pdo || KeGetCurrentIrql() != PASSIVE_LEVEL) return STATUS_INVALID_PARAMETER;
    status = IoGetDeviceProperty(pdo, DevicePropertyHardwareID, 0, NULL, &bytes);
    if (status != STATUS_BUFFER_TOO_SMALL || bytes < 4 || bytes > 4096 || bytes % sizeof(WCHAR))
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    capacity = bytes;
    ids = ExAllocatePool2(POOL_FLAG_PAGED, capacity, Q2Q_PNP_TAG);
    if (!ids) return STATUS_INSUFFICIENT_RESOURCES;
    status = IoGetDeviceProperty(pdo, DevicePropertyHardwareID, capacity, ids, &bytes);
    if (!NT_SUCCESS(status)) goto done;
    if (bytes < 4 || bytes > capacity || bytes % sizeof(WCHAR)) {
        status = STATUS_DEVICE_CONFIGURATION_ERROR; goto done;
    }
    if (ids[bytes / sizeof(WCHAR) - 1] || ids[bytes / sizeof(WCHAR) - 2]) {
        status = STATUS_DEVICE_CONFIGURATION_ERROR; goto done;
    }
    for (offset = 0; offset < bytes / sizeof(WCHAR) && ids[offset];) {
        ULONG end = offset;
        UNICODE_STRING actual;
        while (end < bytes / sizeof(WCHAR) && ids[end]) ++end;
        if (end == bytes / sizeof(WCHAR)) { status = STATUS_DEVICE_CONFIGURATION_ERROR; goto done; }
        actual.Buffer = ids + offset;
        actual.Length = (USHORT)((end - offset) * sizeof(WCHAR));
        actual.MaximumLength = actual.Length;
        if (RtlEqualUnicodeString(&actual, &wanted, TRUE)) found = TRUE;
        offset = end + 1;
    }
    status = found ? STATUS_SUCCESS : STATUS_NO_SUCH_DEVICE;
done:
    ExFreePoolWithTag(ids, Q2Q_PNP_TAG);
    return status;
}

typedef struct _Q2Q_OWNED_MMIO {
    PHYSICAL_ADDRESS GfxStart;
    ULONG GfxLength;
    BOOLEAN GfxFound;
    PHYSICAL_ADDRESS ContStart;
    ULONG ContLength;
    BOOLEAN ContFound;
    PHYSICAL_ADDRESS GpuccStart;
    ULONG GpuccLength;
    BOOLEAN GpuccFound;
    PHYSICAL_ADDRESS RscStart;
    ULONG RscLength;
    BOOLEAN RscFound;
} Q2Q_OWNED_MMIO;

static NTSTATUS pnp_resource_record(ULONG full, ULONG ordinal, PCM_PARTIAL_RESOURCE_DESCRIPTOR item)
{
    char line[384];
    IO_STATUS_BLOCK iosb;
    LARGE_INTEGER offset;
    SIZE_T bytes;
    ULONGLONG start = 0;
    ULONG length = 0, vector = 0, level = 0;
    NTSTATUS status;
    if (item->Type == CmResourceTypeMemory) {
        start = (ULONGLONG)item->u.Memory.Start.QuadPart;
        length = item->u.Memory.Length;
    } else if (item->Type == CmResourceTypeInterrupt) {
        vector = item->u.Interrupt.Vector;
        level = item->u.Interrupt.Level;
    }
    status = RtlStringCbPrintfA(line, sizeof(line),
        "{\"stage\":\"translated_resource\",\"full\":%lu,\"ordinal\":%lu,\"type\":%u,\"share\":%u,\"flags\":%u,\"start\":%llu,\"length\":%lu,\"vector\":%lu,\"level\":%lu,\"gpu_work\":false}\r\n",
        full, ordinal, (ULONG)item->Type, (ULONG)item->ShareDisposition, (ULONG)item->Flags,
        start, length, vector, level);
    if (!NT_SUCCESS(status)) return status;
    status = RtlStringCbLengthA(line, sizeof(line), &bytes);
    if (!NT_SUCCESS(status)) return status;
    offset.QuadPart = -1;
    status = ZwWriteFile(Journal, NULL, NULL, NULL, &iosb, line, (ULONG)bytes, &offset, NULL);
    if (NT_SUCCESS(status)) status = ZwFlushBuffersFile(Journal, &iosb);
    return status;
}

/* The GFX interrupt exactly as dxgkrnl translated it (resource ordinal 4, DSDT 0x14C). */
static CM_PARTIAL_RESOURCE_DESCRIPTOR Q2qGfxIrq;
static BOOLEAN Q2qGfxIrqFound;
static PDEVICE_OBJECT Q2qGfxIrqPdo;
static volatile LONG Q2qIsrArmed, Q2qIsrUnarmedCalls;
static volatile ULONG Q2qIsrMessage;
static BOOLEAN q2q_gfx_isr_body(VOID);
/* Watchdog: if an unserviced level interrupt starves the stream thread on one
 * processor, a timer DPC on another one masks every GPU interrupt. Two targets, so
 * at least one is not the starved processor. Cancelled as soon as the stream ends. */
static KTIMER Q2qIrqTimer[2];
static KDPC Q2qIrqDpc[2];
static volatile LONG Q2qIrqWatchdog;
static VOID q2q_irq_watchdog_dpc(PKDPC dpc, PVOID context, PVOID first, PVOID second)
{
    UNREFERENCED_PARAMETER(dpc);
    UNREFERENCED_PARAMETER(context);
    UNREFERENCED_PARAMETER(first);
    UNREFERENCED_PARAMETER(second);
    if (!Q2qIsrArmed || !RunGfx) return;
    WRITE_REGISTER_ULONG((volatile ULONG *)(RunGfx + 0x38 * 4), 0);
    InterlockedIncrement(&Q2qIrqWatchdog);
}
/* The port driver owns the connection; arming only lets its routine reach the body. */
static NTSTATUS q2q_irq_connect(ULONG *info)
{
    if (!Q2qGfxIrqFound || !Q2qGfxIrqPdo || Q2qIsrArmed) return STATUS_INVALID_DEVICE_STATE;
    info[0] = Q2qGfxIrq.u.Interrupt.Vector;
    info[1] = Q2qGfxIrq.u.Interrupt.Level;
    info[2] = (ULONG)Q2qGfxIrq.Flags | ((ULONG)Q2qGfxIrq.ShareDisposition << 16);
    info[3] = (ULONG)Q2qGfxIrq.u.Interrupt.Affinity;
    Q2qIsrMessage = 0xffffffffU;
    Q2qIrqWatchdog = 0;
    InterlockedExchange(&Q2qIsrArmed, 1);
    {
        static const CCHAR targets[2] = {2, 5};
        LARGE_INTEGER due;
        ULONG n;
        due.QuadPart = -2000000LL; /* 200 ms */
        for (n = 0; n < 2; ++n) {
            KeInitializeTimer(&Q2qIrqTimer[n]);
            KeInitializeDpc(&Q2qIrqDpc[n], q2q_irq_watchdog_dpc, NULL);
            KeSetTargetProcessorDpc(&Q2qIrqDpc[n], targets[n]);
            KeSetTimer(&Q2qIrqTimer[n], due, &Q2qIrqDpc[n]);
        }
    }
    return STATUS_SUCCESS;
}
static VOID q2q_irq_disconnect(VOID)
{
    KeCancelTimer(&Q2qIrqTimer[0]);
    KeCancelTimer(&Q2qIrqTimer[1]);
    KeFlushQueuedDpcs();
    InterlockedExchange(&Q2qIsrArmed, 0);
}
static ULONG q2q_irq_message(VOID) { return Q2qIsrMessage; }
static ULONG q2q_irq_unarmed(VOID) { return (ULONG)Q2qIsrUnarmedCalls; }
static ULONG q2q_irq_watchdog(VOID) { return (ULONG)Q2qIrqWatchdog; }
static NTSTATUS pnp_resources(PCM_RESOURCE_LIST resources, Q2Q_OWNED_MMIO *mmio)
{
    PCM_FULL_RESOURCE_DESCRIPTOR full;
    PCM_PARTIAL_RESOURCE_LIST partial;
    ULONG ordinal, ndesc;
    RtlZeroMemory(mmio, sizeof(*mmio));
    if (!resources || resources->Count != 1) return STATUS_DEVICE_CONFIGURATION_ERROR;
    full = resources->List;
    partial = &full->PartialResourceList;
    /* r97: the ordinal/length checks below were the Fold3's DSDT layout (exactly 11
     * descriptors, Gfx 0x03D00000/0x40000 ...).  odin's GPU0 _CRS has 17 descriptors and
     * other lengths (Gfx 0x03D00000/0x3F010), which is why every mirror of this driver
     * returned STATUS_DEVICE_CONFIGURATION_ERROR (0xC0000182, r96) on the PnP start.
     * Match by address and take the real Start/Length; report what was seen. */
    ndesc = partial->Count;
    for (ordinal = 0; ordinal < partial->Count; ++ordinal) {
        PCM_PARTIAL_RESOURCE_DESCRIPTOR item = partial->PartialDescriptors + ordinal;
        ULONGLONG start;
        if (item->Type == CmResourceTypeDeviceSpecific) continue;
        if (item->Type == CmResourceTypeInterrupt) {
            if (!Q2qGfxIrqFound) { Q2qGfxIrq = *item; Q2qGfxIrqFound = TRUE; }
            continue;
        }
        if (item->Type != CmResourceTypeMemory) continue;
        start = (ULONGLONG)item->u.Memory.Start.QuadPart;
        if (!mmio->GfxFound && start <= 0x03D00000ULL &&
            start + item->u.Memory.Length > 0x03D00000ULL) {
            mmio->GfxStart = item->u.Memory.Start;
            mmio->GfxLength = item->u.Memory.Length;
            mmio->GfxFound = TRUE;
        } else if (!mmio->ContFound && start == 0x03D60000ULL) {
            mmio->ContStart = item->u.Memory.Start;
            mmio->ContLength = item->u.Memory.Length;
            mmio->ContFound = TRUE;
        } else if (!mmio->GpuccFound && start == 0x03D90000ULL) {
            mmio->GpuccStart = item->u.Memory.Start;
            mmio->GpuccLength = item->u.Memory.Length;
            mmio->GpuccFound = TRUE;
        } else if (!mmio->RscFound && start == 0x03DE0000ULL) {
            mmio->RscStart = item->u.Memory.Start;
            mmio->RscLength = item->u.Memory.Length;
            mmio->RscFound = TRUE;
        }
    }
    q2q_rawlog("res_ndesc", (NTSTATUS)ndesc);
    q2q_rawlog("res_flags", (NTSTATUS)((mmio->GfxFound ? 1u : 0u) | (mmio->ContFound ? 2u : 0u) |
                                       (mmio->GpuccFound ? 4u : 0u) | (mmio->RscFound ? 8u : 0u) |
                                       (Q2qGfxIrqFound ? 16u : 0u)));
    q2q_rawlog("res_gfxlen", (NTSTATUS)mmio->GfxLength);
    q2q_rawlog("res_cclen", (NTSTATUS)mmio->GpuccLength);
    return (mmio->GfxFound && mmio->ContFound && mmio->GpuccFound && mmio->RscFound)
        ? STATUS_SUCCESS : STATUS_DEVICE_CONFIGURATION_ERROR;
}

static NTSTATUS exercise_pep_and_mmio(PDXGKRNL_INTERFACE interface, const Q2Q_OWNED_MMIO *mmio)
{
    UNICODE_STRING pep_name = RTL_CONSTANT_STRING(L"\\Device\\QCOM_PEPDriver");
    PFILE_OBJECT pep_file = NULL;
    PDEVICE_OBJECT pep_dev = NULL;
    Q2Q_PEP_INTERFACE pep_iface;
    PUCHAR g1md_buf = NULL;
    PULONG pep_out = NULL;
    PVOID gpucc_va = NULL, cont_va = NULL, rsc_va = NULL, gfx_va = NULL;
    ULONG cx_gdsc = 0, gx_gdsc = 0, ahb_clk = 0, gmu_clk = 0, apb_clk = 0, snoc_clk = 0;
    NTSTATUS status;

    status = IoGetDeviceObjectPointer(&pep_name, FILE_READ_DATA, &pep_file, &pep_dev);
    trace("open_pep_provider", status);
    if (!NT_SUCCESS(status)) return status;

    status = query_pep_interface(pep_dev, &pep_iface);
    trace_val("query_pep_interface_v2", status, pep_iface.Header.Size);
    if (!NT_SUCCESS(status)) {
        ObDereferenceObject(pep_file);
        return status;
    }

    status = validate_pep_provider(&pep_iface);
    trace("pep_provider_original_anchors", status);
    if (!NT_SUCCESS(status)) {
        RetainedPepFile = pep_file;
        RetainedPepInterface = pep_iface.Header;
        return status;
    }

    g1md_buf = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(Q2Q_G1MD_F0_DATA), Q2Q_PNP_TAG);
    pep_out = ExAllocatePool2(POOL_FLAG_NON_PAGED, 0x328, Q2Q_PNP_TAG);
    if (!g1md_buf || !pep_out) {
        status = STATUS_INSUFFICIENT_RESOURCES;
        goto done;
    }
    RtlCopyMemory(g1md_buf, Q2Q_G1MD_F0_DATA, sizeof(Q2Q_G1MD_F0_DATA));
    RtlZeroMemory(pep_out, 0x328);

    status = pep_iface.Callback20(g1md_buf, pep_out);
    trace_val("pep_g1md_f0_callback", status, ((ULONGLONG)pep_out[1] << 32) | pep_out[0]);
    if (!NT_SUCCESS(status)) goto done;

    status = interface->DxgkCbMapMemory(interface->DeviceHandle, mmio->GpuccStart, mmio->GpuccLength,
        FALSE, FALSE, MmNonCached, &gpucc_va);
    trace_val("map_owned_gpucc_mmio", status, mmio->GpuccLength);
    if (!NT_SUCCESS(status) || !gpucc_va) {
        gpucc_va = NULL;
        goto done;
    }

    cx_gdsc = READ_REGISTER_ULONG((volatile ULONG *)((PUCHAR)gpucc_va + 0x106c));
    gx_gdsc = READ_REGISTER_ULONG((volatile ULONG *)((PUCHAR)gpucc_va + 0x100c));
    ahb_clk = READ_REGISTER_ULONG((volatile ULONG *)((PUCHAR)gpucc_va + 0x1078));
    gmu_clk = READ_REGISTER_ULONG((volatile ULONG *)((PUCHAR)gpucc_va + 0x1098));
    apb_clk = READ_REGISTER_ULONG((volatile ULONG *)((PUCHAR)gpucc_va + 0x1088));
    snoc_clk = READ_REGISTER_ULONG((volatile ULONG *)((PUCHAR)gpucc_va + 0x108c));

    trace_val("gpucc_cx_gdsc", STATUS_SUCCESS, cx_gdsc);
    trace_val("gpucc_gx_gdsc", STATUS_SUCCESS, gx_gdsc);
    trace_val("gpucc_ahb_clk", STATUS_SUCCESS, ahb_clk);
    trace_val("gpucc_cx_gmu_clk", STATUS_SUCCESS, gmu_clk);
    trace_val("gpucc_cx_apb_clk", STATUS_SUCCESS, apb_clk);
    trace_val("gpucc_cx_snoc_dvm_clk", STATUS_SUCCESS, snoc_clk);

    if ((cx_gdsc & 0x80000000U) != 0 && (gmu_clk & 0x80000000U) == 0 && (ahb_clk & 0x80000000U) == 0) {
        status = interface->DxgkCbMapMemory(interface->DeviceHandle, mmio->ContStart, mmio->ContLength,
            FALSE, FALSE, MmNonCached, &cont_va);
        trace_val("map_owned_gfx_reg_cont_mmio", status, mmio->ContLength);
        if (NT_SUCCESS(status) && cont_va) {
            status = interface->DxgkCbMapMemory(interface->DeviceHandle, mmio->RscStart, mmio->RscLength,
                FALSE, FALSE, MmNonCached, &rsc_va);
            trace_val("map_owned_rscc_mmio", status, mmio->RscLength);
            if (NT_SUCCESS(status) && rsc_va) {
                status = interface->DxgkCbMapMemory(interface->DeviceHandle, mmio->GfxStart, mmio->GfxLength,
                    FALSE, FALSE, MmNonCached, &gfx_va);
                trace_val("map_owned_gx_readonly_aperture",status,mmio->GfxLength);
                if (NT_SUCCESS(status) && gfx_va) {
                    RunCont = cont_va; RunGpucc = gpucc_va; RunRsc = rsc_va; RunGfx = gfx_va;
                    status = cold_start();
                    if (NT_SUCCESS(status)) {
                        /* wddm4: the engine stays mapped for submissions after StartDevice. */
                        Q2qEngineKept = TRUE;
                        q2q_engine_init();
                        trace("wddm4_engine_mappings_kept", STATUS_SUCCESS);
                        goto done;
                    }
                    RunGfx = NULL; RunCont = NULL; RunGpucc = NULL; RunRsc = NULL;
                    interface->DxgkCbUnmapMemory(interface->DeviceHandle,gfx_va);
                } else if (NT_SUCCESS(status)) status = STATUS_DEVICE_CONFIGURATION_ERROR;
                interface->DxgkCbUnmapMemory(interface->DeviceHandle, rsc_va);
            }
            interface->DxgkCbUnmapMemory(interface->DeviceHandle, cont_va);
        }
    } else {
        status = STATUS_DEVICE_NOT_READY;
        trace("owned_power_gate_rejected_without_clock_writes", status);
    }

    interface->DxgkCbUnmapMemory(interface->DeviceHandle, gpucc_va);
    trace("unmap_owned_mmio_complete", STATUS_SUCCESS);

done:
    if (pep_out) ExFreePoolWithTag(pep_out, Q2Q_PNP_TAG);
    if (g1md_buf) ExFreePoolWithTag(g1md_buf, Q2Q_PNP_TAG);
    if (RunUnsafe || RunBackingPinned) {
        RetainedPepFile = pep_file;
        RetainedPepInterface = pep_iface.Header;
    } else {
        pep_iface.Header.InterfaceDereference(pep_iface.Header.Context);
        ObDereferenceObject(pep_file);
    }
    return status;
}

static NTSTATUS add_device_body(const PDEVICE_OBJECT pdo, PVOID *pointer)
{
    Q2Q_PNP_CONTEXT *context;
    NTSTATUS status;
    q2q_early_note(L"add_enter", STATUS_SUCCESS);
    q2q_rawlog("add_enter", STATUS_SUCCESS);
    if (!pointer) return STATUS_INVALID_PARAMETER;
    *pointer = NULL;
    /* r118: SkipHwId bisects the one PnP query that runs inside dxgkrnl's AddDevice */
    if (q2q_param_ulong(L"SkipHwId", 0) >= 1) {
        status = STATUS_SUCCESS;
        q2q_rawlog("add_hwid_skipped", STATUS_SUCCESS);
    } else {
        status = scoped_pdo(pdo);
        q2q_rawval("add_scoped", status, 0);
    }
    trace("pnp_exact_gpu_hardware_id", status);
    if (!NT_SUCCESS(status)) return status;
    context = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*context), Q2Q_PNP_TAG);
    if (!context) return STATUS_INSUFFICIENT_RESOURCES;
    context->Magic = 0x6633504e;
    context->Pdo = pdo;
    InterlockedIncrement(&ActiveContexts);
    *pointer = context;
    trace("pnp_owned_context_created", STATUS_SUCCESS);
    q2q_rawlog("add_exit", STATUS_SUCCESS);
    return STATUS_SUCCESS;
}

/* r119: every DDI here runs inside dxgkrnl's PnP path -> no I/O inside, only notes. */
static NTSTATUS add_device(const PDEVICE_OBJECT pdo, PVOID *pointer)
{
    NTSTATUS status;
    InterlockedExchange(&Q2qInPnp, 1);
    status = add_device_body(pdo, pointer);
    InterlockedExchange(&Q2qInPnp, 0);
    q2q_early_note(L"add_exit", status);       /* buffered, replayed by the init thread */
    return status;
}

/* r45 staircase: Parameters\Stage decides how far StartDevice may go.
 *   0 = stop immediately (proves the PnP path itself is safe)
 *   1 = + DxgkCbGetDeviceInformation + resource translation
 *   2 = + PEP open / GDSC / clock votes (exercise_pep_and_mmio)
 *   3 = + full GMU bring-up (q2q_wddm_started)  [default]  */
static ULONG q2q_stage(VOID)
{
    UNICODE_STRING key = RTL_CONSTANT_STRING(L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\Q2qA660Pnp\\Parameters");
    UNICODE_STRING value = RTL_CONSTANT_STRING(L"Stage");
    OBJECT_ATTRIBUTES attributes;
    HANDLE handle = NULL;
    UCHAR buffer[sizeof(KEY_VALUE_PARTIAL_INFORMATION) + sizeof(ULONG)];
    PKEY_VALUE_PARTIAL_INFORMATION info = (PKEY_VALUE_PARTIAL_INFORMATION)buffer;
    ULONG got = 0, stage = 3;
    InitializeObjectAttributes(&attributes, &key, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (!NT_SUCCESS(ZwOpenKey(&handle, KEY_QUERY_VALUE, &attributes))) return stage;
    if (NT_SUCCESS(ZwQueryValueKey(handle, &value, KeyValuePartialInformation, info, sizeof(buffer), &got))
            && info->Type == REG_DWORD && info->DataLength == sizeof(ULONG))
        RtlCopyMemory(&stage, info->Data, sizeof(stage));
    ZwClose(handle);
    return stage;
}

static NTSTATUS start_device_body(const PVOID pointer, PDXGK_START_INFO info,
    PDXGKRNL_INTERFACE interface, PULONG sources, PULONG children)
{
    Q2Q_PNP_CONTEXT *context = pointer;
    DXGK_DEVICE_INFO device = {0};
    Q2Q_OWNED_MMIO mmio;
    NTSTATUS status;
    ULONG stage;
    UNREFERENCED_PARAMETER(info);
    PAGED_CODE();
    q2q_early_note(L"st_enter", STATUS_SUCCESS);
    q2q_note_flush();
    stage = q2q_stage();          /* Parameters\Stage: 0 = stop right here, 1 = +resources, ... */
    q2q_early_note(L"st_stage", (NTSTATUS)stage);
    q2q_note_flush();
    if (stage < 1) {
        if (sources) *sources = 0;
        if (children) *children = 0;
        q2q_early_note(L"st_stop0", STATUS_SUCCESS);
        q2q_note_flush();
        return STATUS_SUCCESS;
    }
    if (!context || context->Magic != 0x6633504e || !interface || !sources || !children ||
        interface->Size < FIELD_OFFSET(DXGKRNL_INTERFACE, DxgkCbGetDeviceInformation) + sizeof(interface->DxgkCbGetDeviceInformation) ||
        interface->Size < FIELD_OFFSET(DXGKRNL_INTERFACE, DxgkCbUnmapMemory) + sizeof(interface->DxgkCbUnmapMemory) ||
        !interface->DeviceHandle || !interface->DxgkCbGetDeviceInformation ||
        !interface->DxgkCbMapMemory || !interface->DxgkCbUnmapMemory)
        return STATUS_INVALID_PARAMETER;
    *sources = 0; *children = 0;
    status = interface->DxgkCbGetDeviceInformation(interface->DeviceHandle, &device);
    trace("pnp_get_device_information", status);
    q2q_early_note(L"st_devinfo", status);
    q2q_note_flush();
    if (!NT_SUCCESS(status)) return status;
    if (device.PhysicalDeviceObject != context->Pdo) return STATUS_DEVICE_CONFIGURATION_ERROR;
    Q2qGfxIrqPdo = context->Pdo;
    status = pnp_resources(device.TranslatedResourceList, &mmio);
    trace("pnp_translated_resources_verified", status);
    q2q_early_note(L"st_resources", status);
    q2q_note_flush();
    if (stage < 2) { q2q_early_note(L"st_stop1", STATUS_SUCCESS); q2q_note_flush(); return STATUS_SUCCESS; }
    if (!NT_SUCCESS(status)) return status;
    status = exercise_pep_and_mmio(interface, &mmio);
    q2q_early_note(L"pep_mmio", status);
    q2q_note_flush();
    if (stage < 3) { q2q_early_note(L"st_stop2", STATUS_SUCCESS); q2q_note_flush(); return STATUS_SUCCESS; }
    trace("pnp_owned_gmu_hfi_query_complete", status);
    if (!NT_SUCCESS(status)) return status;
    /* Same bring-up and stream as before; the adapter is now offered to the port driver. */
    status = q2q_wddm_started(interface);
    trace("wddm_start_device_result", status);
    if (NT_SUCCESS(status)) {
        /* wddm16: one source and one child when the firmware framebuffer was taken over. */
        NTSTATUS display = q2q_disp_start(sources, children);
        trace_val("wddm16_display_start_result", display, ((ULONGLONG)*sources << 32) | *children);
    }
    return status;
}

static NTSTATUS start_device(const PVOID pointer, PDXGK_START_INFO info,
    PDXGKRNL_INTERFACE interface, PULONG sources, PULONG children)
{
    NTSTATUS status;
    InterlockedExchange(&Q2qInPnp, 1);
    status = start_device_body(pointer, info, interface, sources, children);
    InterlockedExchange(&Q2qInPnp, 0);
    q2q_early_note(L"st_exit", status);
    return status;
}

static NTSTATUS stop_device(const PVOID pointer)
{
    UNREFERENCED_PARAMETER(pointer);
    q2q_engine_stop();
    q2q_wddm_stopped("wddm_stop_events_recorded");
    trace("pnp_stop", STATUS_SUCCESS);
    return STATUS_SUCCESS;
}

static NTSTATUS remove_device(const PVOID pointer)
{
    Q2Q_PNP_CONTEXT *context = pointer;
    if (!context || context->Magic != 0x6633504e) return STATUS_INVALID_PARAMETER;
    context->Magic = 0;
    context->Pdo = NULL;
    ExFreePoolWithTag(context, Q2Q_PNP_TAG);
    InterlockedDecrement(&ActiveContexts);
    trace("pnp_context_removed", STATUS_SUCCESS);
    return STATUS_SUCCESS;
}
