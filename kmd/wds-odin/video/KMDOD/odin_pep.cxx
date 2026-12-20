// Odin GPU bring-up, step C2a: *read-only* introspection of the Qualcomm PEP.
//
// Why: qcdxkm8350!0x2e5228 opens \Device\QCOM_PEPDriver, asks for interface
// {09195DAE-...} (size 0x30, version 2) and then calls the function at +0x28
// with the two firmware blobs' GPMD arrays.  pepprobe already proved that on
// this machine the device object is reachable and the interface query succeeds
// (QI_s30_v2 = 0), so the PEP path exists -- but the exact arguments of that
// call were reconstructed from a disassembly without knowing the module base,
// and calling it wrong already took the box down once (g15).
//
// This file therefore only *looks*: it records the PEP module base
// (DriverObject->DriverStart) and the two interface function pointers, so the
// exact RVAs become known and the real function can be disassembled offline
// before anyone calls it.  Nothing is written, nothing is invoked.
#include "BDD.hxx"

extern VOID OdinTrack(_In_z_ const WCHAR* Name, _In_ ULONG Value);

typedef struct _ODIN_IFACE30
{
    USHORT Size;
    USHORT Version;
    PVOID  Context;
    PVOID  InterfaceReference;
    PVOID  InterfaceDereference;
    PVOID  Fn5;   // +0x20
    PVOID  Fn6;   // +0x28 -- the pointer qcdx uses at 0x2e5228
} ODIN_IFACE30;

static const GUID kOdinPepGfxGuid =
    {0x09195dae, 0x6bd7, 0x4a9c, {0x8f, 0x3b, 0xc8, 0x35, 0x87, 0x3d, 0x4d, 0xae}};

static NTSTATUS
OdinQiComplete(PDEVICE_OBJECT DevObj, PIRP Irp, PVOID Ctx)
{
    UNREFERENCED_PARAMETER(DevObj);
    UNREFERENCED_PARAMETER(Irp);
    KeSetEvent((PKEVENT)Ctx, IO_NO_INCREMENT, FALSE);
    return STATUS_MORE_PROCESSING_REQUIRED;
}

static NTSTATUS
OdinQueryIface(PDEVICE_OBJECT DevObj, USHORT Size, USHORT Version, ODIN_IFACE30* Iface)
{
    PIRP Irp;
    PIO_STACK_LOCATION Sl;
    KEVENT Ev;
    NTSTATUS St;

    RtlZeroMemory(Iface, sizeof(*Iface));
    KeInitializeEvent(&Ev, NotificationEvent, FALSE);
    Irp = IoAllocateIrp(DevObj->StackSize, FALSE);
    if (Irp == NULL)
    {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    Sl = IoGetNextIrpStackLocation(Irp);
    Sl->MajorFunction = IRP_MJ_PNP;
    Sl->MinorFunction = IRP_MN_QUERY_INTERFACE;
    Sl->Parameters.QueryInterface.InterfaceType = (PGUID)&kOdinPepGfxGuid;
    Sl->Parameters.QueryInterface.Size = Size;
    Sl->Parameters.QueryInterface.Version = Version;
    Sl->Parameters.QueryInterface.Interface = (PINTERFACE)Iface;
    Sl->Parameters.QueryInterface.InterfaceSpecificData = NULL;

    IoSetCompletionRoutine(Irp, OdinQiComplete, &Ev, TRUE, TRUE, TRUE);
    Irp->IoStatus.Status = STATUS_NOT_SUPPORTED;
    St = IoCallDriver(DevObj, Irp);
    if (St == STATUS_PENDING)
    {
        KeWaitForSingleObject(&Ev, Executive, KernelMode, FALSE, NULL);
    }
    St = Irp->IoStatus.Status;
    IoFreeIrp(Irp);
    return St;
}

static NTSTATUS
OdinReadAll(_In_z_ PCWSTR Path, _Out_ PVOID* Buf, _Out_ PULONG Size)
{
    HANDLE hFile = NULL;
    OBJECT_ATTRIBUTES Attr;
    UNICODE_STRING FilePath;
    IO_STATUS_BLOCK Iosb;
    FILE_STANDARD_INFORMATION Fsi;
    NTSTATUS St;
    LARGE_INTEGER Off;
    PVOID Pool;

    *Buf = NULL;
    *Size = 0;

    RtlInitUnicodeString(&FilePath, Path);
    InitializeObjectAttributes(&Attr, &FilePath, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    St = ZwCreateFile(&hFile,
                      FILE_READ_DATA | SYNCHRONIZE,
                      &Attr,
                      &Iosb,
                      NULL,
                      FILE_ATTRIBUTE_NORMAL,
                      FILE_SHARE_READ | FILE_SHARE_WRITE,
                      FILE_OPEN,
                      FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE,
                      NULL,
                      0);
    if (!NT_SUCCESS(St))
    {
        return St;
    }
    if (!NT_SUCCESS(ZwQueryInformationFile(hFile, &Iosb, &Fsi, sizeof(Fsi), FileStandardInformation)) ||
        Fsi.EndOfFile.QuadPart <= 0 || Fsi.EndOfFile.QuadPart > 0x400000)
    {
        ZwClose(hFile);
        return STATUS_INVALID_PARAMETER;
    }
    Pool = ExAllocatePoolWithTag(NonPagedPool, (SIZE_T)Fsi.EndOfFile.QuadPart, 'dpmG');
    if (Pool == NULL)
    {
        ZwClose(hFile);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    Off.QuadPart = 0;
    St = ZwReadFile(hFile, NULL, NULL, NULL, &Iosb, Pool, (ULONG)Fsi.EndOfFile.QuadPart, &Off, NULL);
    ZwClose(hFile);
    if (!NT_SUCCESS(St) && St != STATUS_END_OF_FILE)
    {
        ExFreePoolWithTag(Pool, 'dpmG');
        return St;
    }
    *Buf = Pool;
    *Size = (ULONG)Iosb.Information;
    return STATUS_SUCCESS;
}

// Blob header (validated by the qcdx loader): +0 = table offset, +4 = 0x80807070,
// +8 = version 1, +0xC = entry count, +0x10 = entry stride.
// Each entry is { tag[4], offset, length }, and only the GPMD entries are what
// qcdx hands to the PEP.
static ULONG
OdinBlobGpmd(
    _In_z_ PCWSTR Path,
    _In_z_ const WCHAR* TagMagic,
    _In_z_ const WCHAR* TagCount,
    _Out_ ULONG* FirstOff,
    _Out_ ULONG* FirstLen)
{
    PVOID Buf = NULL;
    ULONG Size = 0;
    ULONG Count = 0;

    *FirstOff = 0;
    *FirstLen = 0;

    if (!NT_SUCCESS(OdinReadAll(Path, &Buf, &Size)) || Buf == NULL || Size < 0x20)
    {
        OdinTrack(TagMagic, 0xE1);
        return 0;
    }

    const UCHAR* B = (const UCHAR*)Buf;
    ULONG Off = *(const ULONG*)(B + 0x0);
    ULONG Magic = *(const ULONG*)(B + 0x4);
    ULONG Ver = *(const ULONG*)(B + 0x8);
    ULONG Entries = *(const ULONG*)(B + 0xC);
    ULONG Stride = *(const ULONG*)(B + 0x10);

    OdinTrack(TagMagic, Magic);

    if (Magic != 0x80807070 || Ver != 1 || Entries == 0 || Stride == 0 ||
        (ULONGLONG)Off + (ULONGLONG)Entries * Stride > Size)
    {
        OdinTrack(TagCount, 0xBAD00000u | (Entries & 0xFFFF));
        ExFreePoolWithTag(Buf, 'dpmG');
        return 0;
    }

    for (ULONG k = 0; k < Entries; k++)
    {
        const UCHAR* E = B + Off + k * Stride;
        if (E[0] == 'G' && E[1] == 'P' && E[2] == 'M' && E[3] == 'D')
        {
            Count++;
            if (Count == 1)
            {
                *FirstOff = *(const ULONG*)(E + 4);
                *FirstLen = *(const ULONG*)(E + 8);
            }
        }
    }
    OdinTrack(TagCount, Count);

    ExFreePoolWithTag(Buf, 'dpmG');
    return Count;
}

// Ladder step 8 -- look at the PEP, do not touch it.
VOID
OdinPepProbe(VOID)
{
    UNICODE_STRING Name;
    PFILE_OBJECT FileObj = NULL;
    PDEVICE_OBJECT DevObj = NULL;
    ODIN_IFACE30 Iface;
    NTSTATUS St;
    ULONG GpmdBase = 0, GpmdExt = 0, OffB = 0, LenB = 0, OffE = 0, LenE = 0;

    RtlInitUnicodeString(&Name, L"\\Device\\QCOM_PEPDriver");
    St = STATUS_UNSUCCESSFUL;
    for (ULONG Try = 0; Try < 8 && !NT_SUCCESS(St); Try++)
    {
        LARGE_INTEGER D;
        St = IoGetDeviceObjectPointer(&Name, FILE_READ_DATA, &FileObj, &DevObj);
        if (!NT_SUCCESS(St))
        {
            FileObj = NULL;
            DevObj = NULL;
            D.QuadPart = -2000000;   // 200 ms
            KeDelayExecutionThread(KernelMode, FALSE, &D);
        }
    }
    OdinTrack(L"PE_DevObj", (ULONG)St);
    if (!NT_SUCCESS(St))
    {
        return;
    }

    ULONG_PTR Base = (DevObj->DriverObject != NULL)
                         ? (ULONG_PTR)DevObj->DriverObject->DriverStart
                         : 0;
    OdinTrack(L"PE_Base", (ULONG)Base);
    if (DevObj->DriverObject != NULL)
    {
        OdinTrack(L"PE_DrvSize", DevObj->DriverObject->DriverSize);
    }

    St = OdinQueryIface(DevObj, sizeof(ODIN_IFACE30), 2, &Iface);
    OdinTrack(L"PE_Qi", (ULONG)St);
    if (NT_SUCCESS(St))
    {
        OdinTrack(L"PE_IfSize", Iface.Size);
        OdinTrack(L"PE_IfVer", Iface.Version);
        OdinTrack(L"PE_Ctx", (ULONG)(ULONG_PTR)Iface.Context);
        OdinTrack(L"PE_Ref", (ULONG)(ULONG_PTR)Iface.InterfaceReference);
        OdinTrack(L"PE_Deref", (ULONG)(ULONG_PTR)Iface.InterfaceDereference);
        OdinTrack(L"PE_Fn5", (ULONG)(ULONG_PTR)Iface.Fn5);
        OdinTrack(L"PE_Fn6", (ULONG)(ULONG_PTR)Iface.Fn6);
        if (Base != 0)
        {
            // The two RVAs are what make the offline disassembly exact.
            OdinTrack(L"PE_Rva5", (ULONG)((ULONG_PTR)Iface.Fn5 - Base));
            OdinTrack(L"PE_Rva6", (ULONG)((ULONG_PTR)Iface.Fn6 - Base));
        }
    }

    GpmdBase = OdinBlobGpmd(L"\\SystemRoot\\System32\\drivers\\qcdxkmbase8350.bin",
                            L"PE_B_Magic", L"PE_B_Num", &OffB, &LenB);
    GpmdExt = OdinBlobGpmd(L"\\SystemRoot\\System32\\drivers\\qcdxkmext8350_AND.bin",
                           L"PE_E_Magic", L"PE_E_Num", &OffE, &LenE);
    OdinTrack(L"PE_B_Off", OffB);
    OdinTrack(L"PE_B_Len", LenB);
    OdinTrack(L"PE_E_Off", OffE);
    OdinTrack(L"PE_E_Len", LenE);
    OdinTrack(L"PE_Gpmd", GpmdBase + GpmdExt);

    ObDereferenceObject(FileObj);
    OdinTrack(L"PE_Done", 1);
}

// ---------------------------------------------------------------------------
// Ladder 9: the actual PEP experiment.
//
// What the disassembly of qcpep!0x20A10 showed (Fn6, the pointer qcdx keeps at
// interface+0x28):
//     x8 = [x0]            ; arr[0] = count
//     loop i in 0..count-1 :
//         item = *(x0 + 8 + i*8)
//         if item == 0 -> skip
//         builder(item, 0x140222528, 1, i == count-1, 0, x1)   ; x1 = 2nd arg
// So the shape is exactly (arr, out) with arr[0] = element count.  The builder
// (qcpep!0x2448D0) first asks the item for a field and compares it against the
// 7-byte string "DEVICE" -- i.e. every element must be a LIF blob whose device
// section is named DEVICE, and a wrong element is rejected with an error code
// instead of being consumed blindly.
//
// That is what rules out pepprobe's old guess of feeding the two GPMD blocks:
// GPMD only carries a METHOD_LIST ("DM1G" = the byte-reversed name of G1MD).
// The real payload is the 13 DEVICE blobs that the METHOD_LISTs enumerate:
//   base: G1MD G2MD G3MD G4MD G5MD G6MD
//   ext : G0MD G7MD G8MD G9MD GKMD GLMD GMMD
// every one of them naming \_SB.GPU0.
static ULONG
OdinCollectDevices(
    const UCHAR* Blob,
    ULONG Size,
    PVOID* Arr,
    ULONG Cap,
    ULONG Start)
{
    if (Size < 0x20)
    {
        return Start;
    }
    ULONG Off = *(const ULONG*)(Blob + 0x0);
    ULONG Magic = *(const ULONG*)(Blob + 0x4);
    ULONG Ver = *(const ULONG*)(Blob + 0x8);
    ULONG Entries = *(const ULONG*)(Blob + 0xC);
    ULONG Stride = *(const ULONG*)(Blob + 0x10);

    if (Magic != 0x80807070 || Ver != 1 || Entries == 0 || Stride == 0 ||
        (ULONGLONG)Off + (ULONGLONG)Entries * Stride > Size)
    {
        return Start;
    }

    ULONG n = Start;
    for (ULONG k = 0; k < Entries && n + 1 < Cap; k++)
    {
        const UCHAR* E = Blob + Off + k * Stride;
        ULONG Payload = *(const ULONG*)(E + 4);
        ULONG Len = *(const ULONG*)(E + 8);

        // Tag ends with "MD" (G1MD..GMMD) but is not GPMD, and the payload is a
        // LIF container ('AeoB') fully inside the blob.
        if (E[2] != 'M' || E[3] != 'D')
        {
            continue;
        }
        if (E[0] == 'G' && E[1] == 'P')
        {
            continue;
        }
        if ((ULONGLONG)Payload + Len > Size || Len < 0x10)
        {
            continue;
        }
        if (Blob[Payload] != 'A' || Blob[Payload + 1] != 'e' ||
            Blob[Payload + 2] != 'o' || Blob[Payload + 3] != 'B')
        {
            continue;
        }
        Arr[++n] = (PVOID)(Blob + Payload);
    }
    return n;
}

VOID
OdinPepCall(VOID)
{
    UNICODE_STRING Name;
    PFILE_OBJECT FileObj = NULL;
    PDEVICE_OBJECT DevObj = NULL;
    ODIN_IFACE30 Iface;
    NTSTATUS St;
    PVOID BlobBase = NULL, BlobExt = NULL, Arr = NULL;
    ULONG SizeBase = 0, SizeExt = 0, N = 0;

    RtlInitUnicodeString(&Name, L"\\Device\\QCOM_PEPDriver");
    St = IoGetDeviceObjectPointer(&Name, FILE_READ_DATA, &FileObj, &DevObj);
    OdinTrack(L"PC_DevObj", (ULONG)St);
    if (!NT_SUCCESS(St))
    {
        return;
    }

    St = OdinQueryIface(DevObj, sizeof(ODIN_IFACE30), 2, &Iface);
    OdinTrack(L"PC_Qi", (ULONG)St);
    if (!NT_SUCCESS(St) || Iface.Fn6 == NULL)
    {
        ObDereferenceObject(FileObj);
        return;
    }

    if (!NT_SUCCESS(OdinReadAll(L"\\SystemRoot\\System32\\drivers\\qcdxkmbase8350.bin",
                                &BlobBase, &SizeBase)) ||
        !NT_SUCCESS(OdinReadAll(L"\\SystemRoot\\System32\\drivers\\qcdxkmext8350_AND.bin",
                                &BlobExt, &SizeExt)) ||
        BlobBase == NULL || BlobExt == NULL)
    {
        OdinTrack(L"PC_Blobs", 0xE2);
        goto done;
    }

    Arr = ExAllocatePoolWithTag(NonPagedPool, 32 * sizeof(PVOID), 'dpmG');
    if (Arr == NULL)
    {
        OdinTrack(L"PC_Alloc", 0xE3);
        goto done;
    }
    RtlZeroMemory(Arr, 32 * sizeof(PVOID));

    N = OdinCollectDevices((const UCHAR*)BlobBase, SizeBase, (PVOID*)Arr, 32, 0);
    N = OdinCollectDevices((const UCHAR*)BlobExt, SizeExt, (PVOID*)Arr, 32, N);
    OdinTrack(L"PC_Count", N);
    if (N == 0)
    {
        goto done;
    }
    ((PVOID*)Arr)[0] = (PVOID)(ULONG_PTR)N;

    {
        UCHAR out[0x328];
        RtlZeroMemory(out, sizeof(out));
        St = ((NTSTATUS(*)(PVOID*, PVOID))Iface.Fn6)((PVOID*)Arr, out);
        OdinTrack(L"PC_Call", (ULONG)St);
        OdinTrack(L"PC_O0", *(const ULONG*)(out + 0));
        OdinTrack(L"PC_O4", *(const ULONG*)(out + 4));
        OdinTrack(L"PC_O8", *(const ULONG*)(out + 8));
        OdinTrack(L"PC_OC", *(const ULONG*)(out + 0xC));
    }

done:
    if (Arr)
    {
        ExFreePoolWithTag(Arr, 'dpmG');
    }
    if (BlobBase)
    {
        ExFreePoolWithTag(BlobBase, 'dpmG');
    }
    if (BlobExt)
    {
        ExFreePoolWithTag(BlobExt, 'dpmG');
    }
    ObDereferenceObject(FileObj);
}
