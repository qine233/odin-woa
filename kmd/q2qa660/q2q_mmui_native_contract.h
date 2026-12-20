/* SPDX-License-Identifier: GPL-2.0-only
 * Verbatim helpers from captured map-v2; see manifest provenance. */
static const ULONG Q2Q_MMUI_RVAS[11] = {0x7820,0x78c0,0x35f80,0x36160,0x362a0,0x36f00,0x37040,0x363d0,0x367b0,0x36b50,0x36dd0};
static const UCHAR Q2Q_MMUI_CODE[11][16] = {
    {0x7f,0x23,0x03,0xd5,0xfd,0x7b,0xbe,0xa9,0xfd,0x03,0x00,0x91,0xe0,0x0f,0x00,0xf9},
    {0x7f,0x23,0x03,0xd5,0xfd,0x7b,0xbe,0xa9,0xfd,0x03,0x00,0x91,0xe0,0x0f,0x00,0xf9},
    {0x7f,0x23,0x03,0xd5,0xfd,0x7b,0xbd,0xa9,0xfd,0x03,0x00,0x91,0xe0,0x17,0x00,0xf9},
    {0x7f,0x23,0x03,0xd5,0xfd,0x7b,0xbc,0xa9,0xfd,0x03,0x00,0x91,0xe0,0x1b,0x00,0xf9},
    {0x7f,0x23,0x03,0xd5,0xfd,0x7b,0xbd,0xa9,0xfd,0x03,0x00,0x91,0xe0,0x13,0x00,0xf9},
    {0x7f,0x23,0x03,0xd5,0xfd,0x7b,0xbc,0xa9,0xfd,0x03,0x00,0x91,0xe0,0x1b,0x00,0xf9},
    {0x7f,0x23,0x03,0xd5,0xfd,0x7b,0xbd,0xa9,0xfd,0x03,0x00,0x91,0xe0,0x13,0x00,0xf9},
    {0x7f,0x23,0x03,0xd5,0xfd,0x7b,0xbc,0xa9,0xfd,0x03,0x00,0x91,0xe0,0x1b,0x00,0xf9},
    {0x7f,0x23,0x03,0xd5,0xfd,0x7b,0xbd,0xa9,0xfd,0x03,0x00,0x91,0xe0,0x13,0x00,0xf9},
    {0x7f,0x23,0x03,0xd5,0xfd,0x7b,0xbd,0xa9,0xfd,0x03,0x00,0x91,0xe0,0x17,0x00,0xf9},
    {0x7f,0x23,0x03,0xd5,0xfd,0x7b,0xbd,0xa9,0xfd,0x03,0x00,0x91,0xe0,0x13,0x00,0xf9}
};

typedef NTSTATUS (*MMUI_GET_INFO)(PVOID context, ULONG client, PVOID output);
typedef PVOID (*MMUI_CREATE_RANGE)(ULONGLONG start, ULONGLONG bytes, ULONG flags);
typedef NTSTATUS (*MMUI_FREE_RANGE)(PVOID range);
typedef PVOID (*MMUI_ASSOCIATE)(PVOID range, PVOID descriptor, ULONG flags);
typedef NTSTATUS (*MMUI_DISASSOCIATE)(PVOID association);
typedef PVOID (*MMUI_SUBALLOCATE)(PVOID range, ULONGLONG bytes, ULONG flags);
typedef NTSTATUS (*MMUI_FREE_SUBALLOCATION)(PVOID allocation);
typedef NTSTATUS (*MMUI_MAP_MDL)(PVOID allocation, PMDL mdl);
typedef NTSTATUS (*MMUI_UNMAP)(PVOID allocation);
typedef struct _MMUI_INTERFACE {
    INTERFACE Header;
    PVOID Callbacks[(416 - sizeof(INTERFACE)) / sizeof(PVOID)];
} MMUI_INTERFACE;
typedef struct _MMUI_INFO_RECORD {
    UCHAR Ordinal;
    UCHAR Reserved0[7];
    PVOID Descriptor;
    ULONG Metadata;
    ULONG Reserved1;
} MMUI_INFO_RECORD;
typedef struct _MMUI_INFO {
    ULONGLONG Count;
    MMUI_INFO_RECORD Records[64];
} MMUI_INFO;
C_ASSERT(sizeof(INTERFACE) == 32);
C_ASSERT(sizeof(MMUI_INTERFACE) == 416);
C_ASSERT(sizeof(MMUI_INFO_RECORD) == 24);
C_ASSERT(sizeof(MDL) == 0x30);
C_ASSERT(FIELD_OFFSET(MDL, StartVa) == 0x20);
C_ASSERT(FIELD_OFFSET(MDL, ByteCount) == 0x28);
C_ASSERT(FIELD_OFFSET(MDL, ByteOffset) == 0x2c);

static const GUID GfxGuid = {0x9833c712, 0x3292, 0x4ffb, {0xb0,0xf4,0x2b,0xd2,0x0e,0x1f,0x7f,0x66}};
static const GUID MmuiGuid = {0xc178bd17, 0x15dc, 0x4145, {0xa9,0x07,0x61,0x32,0x7e,0xc6,0x28,0x4d}};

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

static NTSTATUS completion(PDEVICE_OBJECT device, PIRP irp, PVOID context)
{
    UNREFERENCED_PARAMETER(device);
    UNREFERENCED_PARAMETER(irp);
    KeSetEvent((PKEVENT)context, IO_NO_INCREMENT, FALSE);
    return STATUS_MORE_PROCESSING_REQUIRED;
}

static NTSTATUS query_interface(PDEVICE_OBJECT device, MMUI_INTERFACE *output)
{
    PIRP irp;
    PIO_STACK_LOCATION stack;
    KEVENT event;
    NTSTATUS status;
    RtlZeroMemory(output, sizeof(*output));
    irp = IoAllocateIrp(device->StackSize, FALSE);
    if (!irp) return STATUS_INSUFFICIENT_RESOURCES;
    KeInitializeEvent(&event, NotificationEvent, FALSE);
    IoSetCompletionRoutine(irp, completion, &event, TRUE, TRUE, TRUE);
    irp->IoStatus.Status = STATUS_NOT_SUPPORTED;
    stack = IoGetNextIrpStackLocation(irp);
    stack->MajorFunction = IRP_MJ_PNP;
    stack->MinorFunction = IRP_MN_QUERY_INTERFACE;
    stack->Parameters.QueryInterface.InterfaceType = &MmuiGuid;
    stack->Parameters.QueryInterface.Interface = &output->Header;
    stack->Parameters.QueryInterface.Size = sizeof(*output);
    stack->Parameters.QueryInterface.Version = 2;
    stack->Parameters.QueryInterface.InterfaceSpecificData = NULL;
    /* Standard synchronous QUERY_INTERFACE ownership: completion retains the
     * allocated IRP. Never free its stack/event or unload while it is pending.
     * Microsoft Windows-driver-samples avscamera Device.cpp QueryForInterface. */
    status = IoCallDriver(device, irp);
    if (status == STATUS_PENDING)
        KeWaitForSingleObject(&event, Executive, KernelMode, FALSE, NULL);
    status = irp->IoStatus.Status;
    IoFreeIrp(irp);
    return status;
}

static NTSTATUS validate_provider(MMUI_INTERFACE *iface, PUCHAR *base_out)
{
    static const ULONG offsets[11] = {0x10, 0x18, 0x30, 0x50, 0x58, 0xa0, 0xa8, 0x60, 0x78, 0x90, 0x98};
    UCHAR bytes[16];
    UCHAR header[96];
    ULONG pe_offset;
    PVOID module = NULL;
    ULONG i;
    NTSTATUS status;
    PVOID *table = (PVOID *)iface;
    if (iface->Header.Size != sizeof(*iface) || iface->Header.Version != 2 ||
        !iface->Header.Context || !iface->Header.InterfaceReference || !iface->Header.InterfaceDereference)
        return STATUS_REVISION_MISMATCH;
    if ((ULONG_PTR)table[0x30 / 8] < 0xffff000000035f80ULL)
        return STATUS_INVALID_IMAGE_FORMAT;
    module = (PUCHAR)table[0x30 / 8] - 0x35f80;
    status = copy_virtual(module, header, 64);
    if (!NT_SUCCESS(status)) return status;
    pe_offset = *(UNALIGNED ULONG *)(header + 60);
    if (header[0] != 'M' || header[1] != 'Z' || pe_offset > 0x1000)
        return STATUS_INVALID_IMAGE_FORMAT;
    status = copy_virtual((PUCHAR)module + pe_offset, header, 84);
    if (!NT_SUCCESS(status)) return status;
    if (*(UNALIGNED ULONG *)header != 0x4550 || *(UNALIGNED USHORT *)(header + 4) != 0xaa64 ||
        *(UNALIGNED ULONG *)(header + 80) != 0x80000)
        return STATUS_INVALID_IMAGE_FORMAT;
    for (i = 0; i < RTL_NUMBER_OF(offsets); ++i) {
        PVOID callback = table[offsets[i] / 8];
        if (callback != (PUCHAR)module + Q2Q_MMUI_RVAS[i]) return STATUS_REVISION_MISMATCH;
        status = copy_virtual(callback, bytes, sizeof(bytes));
        if (!NT_SUCCESS(status)) return status;
        if (RtlCompareMemory(bytes, Q2Q_MMUI_CODE[i], sizeof(bytes)) != sizeof(bytes))
            return STATUS_REVISION_MISMATCH;
    }
    *base_out = module;
    return STATUS_SUCCESS;
}


/* SPDX-License-Identifier: GPL-2.0-only
 * Kernel provider validation; the host fixture supplies an injected provider.
 */
NTSTATUS Q2qGpuValidateAssociationCallback(PVOID interface, ULONG offset, ULONG rva, PVOID *function)
{
    static const UCHAR anchor[16] = {
        0x7f,0x23,0x03,0xd5,0xfd,0x7b,0xbd,0xa9,
        0xfd,0x03,0x00,0x91,0xe0,0x13,0x00,0xf9
    };
    PVOID *table = interface;
    PUCHAR module = (PUCHAR)table[0x30 / 8] - 0x35f80;
    UCHAR actual[16];
    ULONG i;
    NTSTATUS status;
    if (!((offset == 0xb0 && rva == 0x37170) || (offset == 0xb8 && rva == 0x372a0)) ||
        table[offset / 8] != module + rva) return STATUS_DEVICE_PROTOCOL_ERROR;
    status = copy_virtual(table[offset / 8], actual, sizeof(actual));
    if (!NT_SUCCESS(status)) return status;
    for (i = 0; i < sizeof(anchor); ++i)
        if (actual[i] != anchor[i]) return STATUS_DEVICE_PROTOCOL_ERROR;
    *function = table[offset / 8];
    return STATUS_SUCCESS;
}
