/*
 * odinpepprobe -- one-shot diagnostic driver (odin GPU bring-up).
 *
 * qcdxkm8350.sys DxgkDdiAddDevice (VA 0x317a30) calls exactly three helpers:
 *   0x2e4a28(ctx,0) -> load AcpiBaseFile   (base firmware blob)
 *   0x2e4a28(ctx,1) -> load AcpiExtFile    (extension firmware blob)
 *   0x2e5228(ctx)   -> open \Device\QCOM_PEPDriver, QUERY_INTERFACE
 *                      {09195DAE-6BD7-4A9C-8F3B-C835873D4DAE} (Size 0x30, Ver 2),
 *                      then call interface+0x28
 * Each one collapses any failure to STATUS_UNSUCCESSFUL, which is exactly the
 * ProblemStatus (0xC0000001) PnP reports as CM_PROB_FAILED_ADD on odin.
 *
 * This probe replays those steps independently and logs real statuses to
 * \SystemRoot\pepprobe.log, then unloads itself.
 */
#include <ntddk.h>

/* ntifs.h is not available in this build; the prototype is stable. */
NTSTATUS ZwFlushBuffersFile(HANDLE FileHandle, PIO_STATUS_BLOCK IoStatusBlock);

static const WCHAR kLogPath[] = L"\\SystemRoot\\pepprobe.log";

/* Force at least one absolute (64-bit) fixup so the linker emits .reloc.
 * Preferred base 0x140000000 is a user-mode address; without .reloc,
 * NtLoadDriver fails with 487 (ERROR_INVALID_ADDRESS). */
PVOID g_RelocAnchor = (PVOID)&g_RelocAnchor;

static HANDLE
OpenLog(VOID)
{
    HANDLE h = NULL;
    OBJECT_ATTRIBUTES a;
    UNICODE_STRING p;
    IO_STATUS_BLOCK iosb;
    static const WCHAR *const paths[] = {
        L"\\SystemRoot\\pepprobe.log",
        L"\\??\\C:\\pepprobe.log",
        L"\\SystemRoot\\System32\\pepprobe.log",
    };

    for (ULONG i = 0; i < 3 && !h; ++i)
    {
        RtlInitUnicodeString(&p, paths[i]);
        InitializeObjectAttributes(&a, &p, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
        if (!NT_SUCCESS(ZwCreateFile(&h,
                                     FILE_APPEND_DATA | SYNCHRONIZE,
                                     &a,
                                     &iosb,
                                     NULL,
                                     FILE_ATTRIBUTE_NORMAL,
                                     FILE_SHARE_READ | FILE_SHARE_WRITE,
                                     FILE_OPEN_IF,
                                     FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE |
                                         FILE_WRITE_THROUGH,
                                     NULL,
                                     0)))
        {
            h = NULL;
        }
    }
    return h;
}

static VOID
Pr(_In_z_ const char *tag, _In_ ULONG v)
{
    char buf[160];
    int n = 0;
    IO_STATUS_BLOCK iosb;
    HANDLE h = OpenLog();

    if (!h)
    {
        return;
    }
    while (*tag && n < 100)
    {
        buf[n++] = *tag++;
    }
    buf[n++] = '=';
    buf[n++] = '0';
    buf[n++] = 'x';
    for (int sh = 28; sh >= 0; sh -= 4)
    {
        ULONG nib = (v >> sh) & 0xF;
        buf[n++] = (char)(nib < 10 ? '0' + nib : 'A' + nib - 10);
    }
    buf[n++] = '\r';
    buf[n++] = '\n';
    ZwWriteFile(h, NULL, NULL, NULL, &iosb, buf, (ULONG)n, NULL, NULL);
    ZwFlushBuffersFile(h, &iosb);
    ZwClose(h);
}

static VOID
Pstr(_In_z_ const char *tag, _In_reads_(chars) const WCHAR *s, _In_ ULONG chars)
{
    char buf[400];
    int n = 0;
    IO_STATUS_BLOCK iosb;
    HANDLE h = OpenLog();

    if (!h)
    {
        return;
    }
    while (*tag && n < 80)
    {
        buf[n++] = *tag++;
    }
    buf[n++] = '=';
    for (ULONG i = 0; i < chars && n < 340; ++i)
    {
        WCHAR c = s[i];
        buf[n++] = (c >= 0x20 && c < 0x7f) ? (char)c : '.';
    }
    buf[n++] = '\r';
    buf[n++] = '\n';
    ZwWriteFile(h, NULL, NULL, NULL, &iosb, buf, (ULONG)n, NULL, NULL);
    ZwFlushBuffersFile(h, &iosb);
    ZwClose(h);
}

static NTSTATUS
TryOpen(_In_z_ PCWSTR path, _Out_opt_ PULONG sizeOut)
{
    HANDLE h = NULL;
    OBJECT_ATTRIBUTES a;
    UNICODE_STRING p;
    IO_STATUS_BLOCK iosb;
    FILE_STANDARD_INFORMATION fsi;
    NTSTATUS st;

    if (sizeOut)
    {
        *sizeOut = 0;
    }
    RtlInitUnicodeString(&p, path);
    InitializeObjectAttributes(&a, &p, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    st = ZwCreateFile(&h,
                      FILE_READ_DATA | SYNCHRONIZE,
                      &a,
                      &iosb,
                      NULL,
                      FILE_ATTRIBUTE_NORMAL,
                      FILE_SHARE_READ | FILE_SHARE_WRITE,
                      FILE_OPEN,
                      FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE,
                      NULL,
                      0);
    if (!NT_SUCCESS(st))
    {
        return st;
    }
    if (sizeOut)
    {
        if (NT_SUCCESS(ZwQueryInformationFile(h, &iosb, &fsi, sizeof(fsi), FileStandardInformation)))
        {
            *sizeOut = (ULONG)fsi.EndOfFile.QuadPart;
        }
    }
    ZwClose(h);
    return STATUS_SUCCESS;
}

/* Reads a REG_SZ.  Returns char count, or 0xFFFFFFFF on any failure. */
static ULONG
ReadSz(_In_z_ PCWSTR keyPath, _In_z_ PCWSTR valueName, _Out_writes_(outChars) PWSTR out, ULONG outChars)
{
    HANDLE k = NULL;
    OBJECT_ATTRIBUTES a;
    UNICODE_STRING kp, vn;
    NTSTATUS st;
    UCHAR buf[2048];
    PKEY_VALUE_PARTIAL_INFORMATION kv = (PKEY_VALUE_PARTIAL_INFORMATION)buf;
    ULONG got = 0;
    ULONG chars;

    RtlInitUnicodeString(&kp, keyPath);
    InitializeObjectAttributes(&a, &kp, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (!NT_SUCCESS(ZwOpenKey(&k, KEY_READ, &a)))
    {
        return 0xFFFFFFFF;
    }
    RtlInitUnicodeString(&vn, valueName);
    st = ZwQueryValueKey(k, &vn, KeyValuePartialInformation, buf, sizeof(buf), &got);
    ZwClose(k);
    if (!NT_SUCCESS(st) || kv->Type != REG_SZ)
    {
        return 0xFFFFFFFF;
    }
    chars = kv->DataLength / sizeof(WCHAR);
    if (chars && ((WCHAR *)kv->Data)[chars - 1] == 0)
    {
        chars--;
    }
    if (chars >= outChars)
    {
        chars = outChars - 1;
    }
    for (ULONG i = 0; i < chars; ++i)
    {
        out[i] = ((WCHAR *)kv->Data)[i];
    }
    out[chars] = 0;
    return chars;
}

static ULONG
FindTag(_In_z_ PCWSTR path, _In_reads_(4) const char *tag)
{
    HANDLE h = NULL;
    OBJECT_ATTRIBUTES a;
    UNICODE_STRING p;
    IO_STATUS_BLOCK iosb;
    NTSTATUS st;
    LARGE_INTEGER off;
    static UCHAR buf[0x4000];
    ULONG len;

    RtlInitUnicodeString(&p, path);
    InitializeObjectAttributes(&a, &p, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    st = ZwCreateFile(&h,
                      FILE_READ_DATA | SYNCHRONIZE,
                      &a,
                      &iosb,
                      NULL,
                      FILE_ATTRIBUTE_NORMAL,
                      FILE_SHARE_READ | FILE_SHARE_WRITE,
                      FILE_OPEN,
                      FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE,
                      NULL,
                      0);
    if (!NT_SUCCESS(st))
    {
        return 0xFFFFFFFF;
    }
    off.QuadPart = 0;
    st = ZwReadFile(h, NULL, NULL, NULL, &iosb, buf, sizeof(buf), &off, NULL);
    ZwClose(h);
    if (!NT_SUCCESS(st) && st != STATUS_END_OF_FILE)
    {
        return 0xFFFFFFFE;
    }
    len = (ULONG)iosb.Information;
    for (ULONG i = 0; i + 4 <= len; ++i)
    {
        if (buf[i] == (UCHAR)tag[0] && buf[i + 1] == (UCHAR)tag[1] &&
            buf[i + 2] == (UCHAR)tag[2] && buf[i + 3] == (UCHAR)tag[3])
        {
            return i;
        }
    }
    return 0xFFFFFFFD;
}

static VOID
Cat(_Out_writes_(cap) PWSTR dst, ULONG cap, _In_z_ PCWSTR a, _In_z_ PCWSTR b, ULONG bMax)
{
    ULONG n = 0;
    while (*a && n + 1 < cap)
    {
        dst[n++] = *a++;
    }
    for (ULONG i = 0; i < bMax && b[i] && n + 1 < cap; ++i)
    {
        dst[n++] = b[i];
    }
    dst[n] = 0;
}

typedef struct _IFACE30
{
    USHORT Size;
    USHORT Version;
    PVOID Context;
    PVOID InterfaceReference;
    PVOID InterfaceDereference;
    PVOID Fn5; /* +0x28 -- the one qcdxkm8350 calls */
    PVOID Fn6; /* +0x30 */
} IFACE30;

static const GUID kPepGfxGuid = {
    0x09195dae, 0x6bd7, 0x4a9c, {0x8f, 0x3b, 0xc8, 0x35, 0x87, 0x3d, 0x4d, 0xae}};

static NTSTATUS
QiComplete(PDEVICE_OBJECT DevObj, PIRP Irp, PVOID Ctx)
{
    UNREFERENCED_PARAMETER(DevObj);
    UNREFERENCED_PARAMETER(Irp);
    KeSetEvent((PKEVENT)Ctx, IO_NO_INCREMENT, FALSE);
    return STATUS_MORE_PROCESSING_REQUIRED;
}

static NTSTATUS
QueryIface(PDEVICE_OBJECT devObj, USHORT size, USHORT version, IFACE30 *iface)
{
    PIRP irp;
    PIO_STACK_LOCATION sl;
    KEVENT ev;
    NTSTATUS st;

    RtlZeroMemory(iface, sizeof(*iface));
    KeInitializeEvent(&ev, NotificationEvent, FALSE);
    irp = IoAllocateIrp(devObj->StackSize, FALSE);
    if (!irp)
    {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    sl = IoGetNextIrpStackLocation(irp);
    sl->MajorFunction = IRP_MJ_PNP;
    sl->MinorFunction = IRP_MN_QUERY_INTERFACE;
    sl->Parameters.QueryInterface.InterfaceType = (PGUID)&kPepGfxGuid;
    sl->Parameters.QueryInterface.Size = size;
    sl->Parameters.QueryInterface.Version = version;
    sl->Parameters.QueryInterface.Interface = (PINTERFACE)iface;
    sl->Parameters.QueryInterface.InterfaceSpecificData = NULL;

    IoSetCompletionRoutine(irp, QiComplete, &ev, TRUE, TRUE, TRUE);
    irp->IoStatus.Status = STATUS_NOT_SUPPORTED;
    st = IoCallDriver(devObj, irp);
    if (st == STATUS_PENDING)
    {
        KeWaitForSingleObject(&ev, Executive, KernelMode, FALSE, NULL);
    }
    st = irp->IoStatus.Status;
    IoFreeIrp(irp);
    return st;
}

static NTSTATUS
LoadSvc(_In_z_ PCWSTR regPath)
{
    UNICODE_STRING p;

    RtlInitUnicodeString(&p, regPath);
    return ZwLoadDriver(&p);
}

static NTSTATUS ReadAll(_In_z_ PCWSTR path, _Out_ PVOID *buf, _Out_ PULONG size);

static VOID
ProbeRun(_In_z_ const char *phase)
{
    UNICODE_STRING name;
    PFILE_OBJECT fileObj = NULL;
    PDEVICE_OBJECT devObj = NULL;
    NTSTATUS st;
    ULONG n, sz;
    static WCHAR baseVal[260];
    static WCHAR extVal[260];
    static WCHAR path[600];
    static IFACE30 iface;
    const WCHAR *bn;
    BOOLEAN ok = FALSE;

    Pr(phase, 1);
    Pr("enter", 1);

    /* ---- A: is the Qualcomm PEP reachable at all ---- */
    Pr("open_dev_QCOM_PEPDriver", (ULONG)TryOpen(L"\\Device\\QCOM_PEPDriver", NULL));
    Pr("open_dos_QCOM_PEPDriver", (ULONG)TryOpen(L"\\DosDevices\\QCOM_PEPDriver", NULL));
    Pr("open_dev_IPCC", (ULONG)TryOpen(L"\\Device\\IPCC", NULL));

    RtlInitUnicodeString(&name, L"\\Device\\QCOM_PEPDriver");
    st = STATUS_UNSUCCESSFUL;
    for (int tryNo = 0; tryNo < 12 && !NT_SUCCESS(st); ++tryNo)
    {
        LARGE_INTEGER d;
        st = IoGetDeviceObjectPointer(&name, FILE_READ_DATA, &fileObj, &devObj);
        if (!NT_SUCCESS(st))
        {
            fileObj = NULL;
            devObj = NULL;
            d.QuadPart = -3000000; /* 300 ms, relative */
            KeDelayExecutionThread(KernelMode, FALSE, &d);
        }
    }
    Pr("IoGetDeviceObjectPointer", (ULONG)st);
    if (NT_SUCCESS(st))
    {
        ok = TRUE;
        Pr("pep_devobj", (ULONG)(ULONG_PTR)devObj);
        Pr("pep_drvsize", devObj->DriverObject ? devObj->DriverObject->DriverSize : 0);
        Pr("pep_stacksize", devObj->StackSize);

        /* ---- C: the gfx interface ---- */
        st = QueryIface(devObj, sizeof(IFACE30), 2, &iface);
        Pr("QI_s30_v2", (ULONG)st);
        if (NT_SUCCESS(st))
        {
            Pr("  size", iface.Size);
            Pr("  ver", iface.Version);
            Pr("  ctx", (ULONG)(ULONG_PTR)iface.Context);
            Pr("  fn28", (ULONG)(ULONG_PTR)iface.Fn5);
            Pr("  fn30", (ULONG)(ULONG_PTR)iface.Fn6);
        }
        else
        {
            st = QueryIface(devObj, sizeof(IFACE30), 1, &iface);
            Pr("QI_s30_v1", (ULONG)st);
            if (NT_SUCCESS(st))
            {
                Pr("  v1_size", iface.Size);
                Pr("  v1_ver", iface.Version);
                Pr("  v1_fn28", (ULONG)(ULONG_PTR)iface.Fn5);
            }
            st = QueryIface(devObj, sizeof(IFACE30), 3, &iface);
            Pr("QI_s30_v3", (ULONG)st);
        }
    }

    /* ---- B: the two firmware blobs ---- */
    n = ReadSz(L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\Class\\"
               L"{4d36e968-e325-11ce-bfc1-08002be10318}\\0000",
               L"AcpiBaseFile", baseVal, 260);
    Pr("cls_base_len", n);
    if (n != 0xFFFFFFFF)
    {
        Pstr("cls_base", baseVal, n);
    }
    n = ReadSz(L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\Class\\"
               L"{4d36e968-e325-11ce-bfc1-08002be10318}\\0000",
               L"AcpiExtFile", extVal, 260);
    Pr("cls_ext_len", n);
    if (n != 0xFFFFFFFF)
    {
        Pstr("cls_ext", extVal, n);
    }

    bn = extVal;
    for (const WCHAR *q = extVal; *q; ++q)
    {
        if (*q == L'\\')
        {
            bn = q + 1;
        }
    }

    for (int i = 0; i < 2; ++i)
    {
        const WCHAR *dir = (i == 0) ? L"\\SystemRoot\\System32\\DriverStore\\FileRepository\\"
                                      L"surfaceduo2_dx.inf_arm64_0e3a23bb9db59a5a\\"
                                    : L"\\SystemRoot\\System32\\drivers\\";

        Cat(path, 600, dir, baseVal, 260);
        st = TryOpen(path, &sz);
        Pr(i == 0 ? "base_dirstore" : "base_sysdrv", (ULONG)st);
        if (NT_SUCCESS(st))
        {
            Pr("  base_size", sz);
            Pr("  base_gpmd", FindTag(path, "GPMD"));
        }

        Cat(path, 600, dir, bn, 260);
        st = TryOpen(path, &sz);
        Pr(i == 0 ? "ext_dirstore" : "ext_sysdrv", (ULONG)st);
        if (NT_SUCCESS(st))
        {
            Pr("  ext_size", sz);
            Pr("  ext_gpmd", FindTag(path, "GPMD"));
        }
    }
    /* m16: header fields of both blobs -- magic 0x80807070 / version 1 is what
     * the loader helper validates, so a stale blob shows up here. */
    {
        static const WCHAR *const blobPaths[2] = {
            L"\\SystemRoot\\System32\\drivers\\qcdxkmbase8350.bin",
            L"\\SystemRoot\\System32\\drivers\\qcdxkmext8350_AND.bin",
        };
        for (ULONG bi = 0; bi < 2; ++bi)
        {
            PVOID bb = NULL;
            ULONG bs = 0;
            if (NT_SUCCESS(ReadAll(blobPaths[bi], &bb, &bs)) && bb && bs >= 0x14)
            {
                Pr(bi ? "  eh0" : "  bh0", *(const ULONG *)((const UCHAR *)bb + 0));
                Pr(bi ? "  eh4" : "  bh4", *(const ULONG *)((const UCHAR *)bb + 4));
                Pr(bi ? "  eh8" : "  bh8", *(const ULONG *)((const UCHAR *)bb + 8));
                Pr(bi ? "  ehC" : "  bhC", *(const ULONG *)((const UCHAR *)bb + 0xc));
                Pr(bi ? "  eh10" : "  bh10", *(const ULONG *)((const UCHAR *)bb + 0x10));
            }
            else
            {
                Pr(bi ? "  e_hdr_fail" : "  b_hdr_fail", bs);
            }
            if (bb)
            {
                ExFreePoolWithTag(bb, 'dpmG');
            }
        }
    }

    Pr("ext_abs", (ULONG)TryOpen(extVal, &sz));

    Pr("exit", ok ? 1 : 0);
    if (fileObj)
    {
        ObDereferenceObject(fileObj);
    }
}

/* Read a whole file into a pool buffer. */
static NTSTATUS
ReadAll(_In_z_ PCWSTR path, _Out_ PVOID *buf, _Out_ PULONG size)
{
    HANDLE h = NULL;
    OBJECT_ATTRIBUTES a;
    UNICODE_STRING p;
    IO_STATUS_BLOCK iosb;
    FILE_STANDARD_INFORMATION fsi;
    NTSTATUS st;
    LARGE_INTEGER off;
    PVOID b;

    *buf = NULL;
    *size = 0;
    RtlInitUnicodeString(&p, path);
    InitializeObjectAttributes(&a, &p, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    st = ZwCreateFile(&h, FILE_READ_DATA | SYNCHRONIZE, &a, &iosb, NULL, FILE_ATTRIBUTE_NORMAL,
                      FILE_SHARE_READ | FILE_SHARE_WRITE, FILE_OPEN,
                      FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE, NULL, 0);
    if (!NT_SUCCESS(st))
    {
        return st;
    }
    if (!NT_SUCCESS(ZwQueryInformationFile(h, &iosb, &fsi, sizeof(fsi), FileStandardInformation)) ||
        fsi.EndOfFile.QuadPart <= 0 || fsi.EndOfFile.QuadPart > 0x400000)
    {
        ZwClose(h);
        return STATUS_INVALID_PARAMETER;
    }
    b = ExAllocatePoolWithTag(NonPagedPool, (SIZE_T)fsi.EndOfFile.QuadPart, 'dpmG');
    if (!b)
    {
        ZwClose(h);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    off.QuadPart = 0;
    st = ZwReadFile(h, NULL, NULL, NULL, &iosb, b, (ULONG)fsi.EndOfFile.QuadPart, &off, NULL);
    ZwClose(h);
    if (!NT_SUCCESS(st) && st != STATUS_END_OF_FILE)
    {
        ExFreePoolWithTag(b, 'dpmG');
        return st;
    }
    *buf = b;
    *size = (ULONG)iosb.Information;
    return STATUS_SUCCESS;
}

/* Replay the tail of qcdxkm8350!0x2e5228: build the GPMD array out of both
 * firmware blobs exactly as the driver does, then call interface+0x28. */
static VOID
GpmdTest(VOID)
{
    static IFACE30 iface;
    static UCHAR out[0x328];
    UNICODE_STRING name;
    PFILE_OBJECT fo = NULL;
    PDEVICE_OBJECT dobj = NULL;
    PVOID b0 = NULL, b1 = NULL, *arr = NULL;
    ULONG s0 = 0, s1 = 0, cnt = 0, i, stride, entries, off;
    NTSTATUS st;
    const UCHAR *blobs[2];
    ULONG sizes[2];

    RtlInitUnicodeString(&name, L"\\Device\\QCOM_PEPDriver");
    st = IoGetDeviceObjectPointer(&name, FILE_READ_DATA, &fo, &dobj);
    Pr("g_devobj", (ULONG)st);
    if (!NT_SUCCESS(st))
    {
        return;
    }
    Pr("g_start_of_drv", dobj->DriverObject ? (ULONG)(ULONG_PTR)dobj->DriverObject->DriverStart : 0);
    st = QueryIface(dobj, sizeof(IFACE30), 2, &iface);
    Pr("g_qi", (ULONG)st);
    Pr("g_fn20", (ULONG)(ULONG_PTR)iface.Fn5);
    Pr("g_fn28", (ULONG)(ULONG_PTR)iface.Fn6);
    if (!NT_SUCCESS(st) || !iface.Fn6)
    {
        ObDereferenceObject(fo);
        return;
    }

    Pr("g_read_base", (ULONG)ReadAll(L"\\SystemRoot\\System32\\drivers\\qcdxkmbase8350.bin", &b0, &s0));
    Pr("g_read_ext", (ULONG)ReadAll(L"\\SystemRoot\\System32\\drivers\\qcdxkmext8350_AND.bin", &b1, &s1));
    if (!b0 || !b1 || s0 < 0x20 || s1 < 0x20)
    {
        goto done;
    }
    blobs[0] = b0;
    blobs[1] = b1;
    sizes[0] = s0;
    sizes[1] = s1;

    /* counting pass */
    for (i = 0; i < 2; ++i)
    {
        const UCHAR *b = blobs[i];
        off = *(const ULONG *)(b + 0);
        entries = *(const ULONG *)(b + 0xC);
        stride = *(const ULONG *)(b + 0x10);
        Pr(i ? "g_hdr_ext" : "g_hdr_base", off);
        Pr(i ? "g_magic_ext" : "g_magic_base", *(const ULONG *)(b + 4));
        Pr(i ? "g_cnt_ext" : "g_cnt_base", entries);
        Pr(i ? "g_stride_ext" : "g_stride_base", stride);
        if (*(const ULONG *)(b + 4) != 0x80807070 || *(const ULONG *)(b + 8) != 1 || !entries ||
            !stride || off + (ULONGLONG)entries * stride > sizes[i])
        {
            Pr(i ? "g_hdrbad_ext" : "g_hdrbad_base", 1);
            continue;
        }
        for (ULONG k = 0; k < entries; ++k)
        {
            const UCHAR *e = b + off + k * stride;
            if (e[0] == 'G' && e[1] == 'P' && e[2] == 'M' && e[3] == 'D')
            {
                ++cnt;
            }
        }
    }
    Pr("g_gpmd_count", cnt);
    if (!cnt)
    {
        goto done;
    }

    arr = ExAllocatePoolWithTag(NonPagedPool, (SIZE_T)(cnt + 1) * sizeof(PVOID), 'dpmG');
    if (!arr)
    {
        goto done;
    }
    cnt = 0;
    for (i = 0; i < 2; ++i)
    {
        const UCHAR *b = blobs[i];
        off = *(const ULONG *)(b + 0);
        entries = *(const ULONG *)(b + 0xC);
        stride = *(const ULONG *)(b + 0x10);
        if (*(const ULONG *)(b + 4) != 0x80807070 || *(const ULONG *)(b + 8) != 1 || !entries || !stride)
        {
            continue;
        }
        for (ULONG k = 0; k < entries; ++k)
        {
            const UCHAR *e = b + off + k * stride;
            if (e[0] == 'G' && e[1] == 'P' && e[2] == 'M' && e[3] == 'D')
            {
                arr[++cnt] = (PVOID)(b + *(const ULONG *)(e + 4));
            }
        }
    }
    arr[0] = (PVOID)(ULONG_PTR)cnt;
    Pr("g_arr0", cnt);
    RtlZeroMemory(out, sizeof(out));
    st = ((NTSTATUS(*)(PVOID *, PVOID))iface.Fn6)(arr, out);
    Pr("g_call_fn28", (ULONG)st);
    Pr("g_out0", *(const ULONG *)(out + 0));
    Pr("g_out4", *(const ULONG *)(out + 4));
    Pr("g_out8", *(const ULONG *)(out + 8));

done:
    if (arr)
    {
        ExFreePoolWithTag(arr, 'dpmG');
    }
    if (b0)
    {
        ExFreePoolWithTag(b0, 'dpmG');
    }
    if (b1)
    {
        ExFreePoolWithTag(b1, 'dpmG');
    }
    ObDereferenceObject(fo);
}

/* Second pass, 30 s after boot: the GPU PnP attempt happens later than
 * DriverEntry of a system-start driver, so probe again to avoid a false
 * "PEP not ready yet" conclusion. */
static VOID
LoadTest(VOID)
{
    ULONG sz = 0;

    /* Replay the service start and log the exact DriverEntry status.  PnP only
     * surfaces CM_PROB_FAILED_ADD + 0xC0000001 for the whole load+add path. */
    Pr("lt_qcdx_sys", (ULONG)TryOpen(L"\\SystemRoot\\System32\\DriverStore\\FileRepository\\"
                                    L"surfaceduo2_dx.inf_arm64_0e3a23bb9db59a5a\\qcdxkm8350.sys", &sz));
    Pr("lt_qcdx_sys_size", sz);
    Pr("lt_dxgkrnl_dev_before", (ULONG)TryOpen(L"\\Device\\DxgKrnl", NULL));
    Pr("lt_load_DXGKRNL", (ULONG)LoadSvc(L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\DXGKRNL"));
    Pr("lt_dxgkrnl_dev_after", (ULONG)TryOpen(L"\\Device\\DxgKrnl", NULL));
    Pr("lt_load_QCDX", (ULONG)LoadSvc(L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\QCDX"));
}
static VOID
ProbeThread(_In_ PVOID Context)
{
    LARGE_INTEGER d;
    UNREFERENCED_PARAMETER(Context);
    d.QuadPart = -400000000; /* 40 s, relative */
    KeDelayExecutionThread(KernelMode, FALSE, &d);
    ProbeRun("m17");
    PsTerminateSystemThread(STATUS_SUCCESS);
    return;
    /* g18: LoadTest() disabled (A/B: does ZwLoadDriver(QCDX) crash the box?) */
    ProbeRun("t30");

    /* fn28 is the one step that may bugcheck the box; run it 20 s later so the
     * t30 results are already on disk (each Pr() flushes). */
    d.QuadPart = -200000000; /* 20 s */
    KeDelayExecutionThread(KernelMode, FALSE, &d);
    Pr("t50", 1);
    GpmdTest();
    Pr("t50_done", 1);
    PsTerminateSystemThread(STATUS_SUCCESS);
}

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    HANDLE th = NULL;
    NTSTATUS st;

    UNREFERENCED_PARAMETER(DriverObject);
    UNREFERENCED_PARAMETER(RegistryPath);

    /* m17: boot-start driver (Start=0) -- the file system and the display
     * stack are not up at DriverEntry, so probe from a thread after 40 s.
     * GpmdTest stays disabled: it calls into the PEP with firmware arrays and
     * can take the box down. */
    st = PsCreateSystemThread(&th, THREAD_ALL_ACCESS, NULL, NULL, NULL, ProbeThread, NULL);
    Pr("spawn_thread", (ULONG)st);
    if (NT_SUCCESS(st) && th)
    {
        ZwClose(th);
    }
    return STATUS_SUCCESS;
}
