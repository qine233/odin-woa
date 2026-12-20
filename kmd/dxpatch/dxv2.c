/*
 * dxpatch (hook build v2) -- qcdx memory-API IAT tracer, odin GPU bring-up (m25).
 *
 * m24 lesson: the import DESCRIPTORS of qcdxkm8350.sys live in its INIT
 * section (RVA 0x3d9038, SCN_MEM_DISCARDABLE), which the loader frees after
 * DriverEntry -- so a PE walk done afterwards sees nothing (m24: INS=0, all
 * P<i>=0, C<i>=0).  The IAT entries themselves live in .rdata and survive.
 * We therefore address the eight slots by fixed RVA, computed offline from the
 * vendor image, and patch them on image-load notification (before StartDevice).
 *
 * Pure data writes (no instruction patching, no I-cache work).  A reboot
 * restores the pristine image because Windows is RAM-booted.
 *
 *   idx  import                       IAT RVA     recorded args
 *   0    MmAddPhysicalMemory          0x16c2d0    a0=range.Base(lo) a1=range.Bytes
 *   1    ExAllocatePool2              0x16c280    a0=bytes a1=tag a2=flags
 *   2    ExAllocatePoolWithTag        0x16c3c0    a0=bytes a1=tag a2=pooltype
 *   3    ExAllocatePoolWithQuotaTag   0x16c4d0    a0=bytes a1=tag a2=pooltype
 *   4    MmAllocatePagesForMdlEx      0x16c0b0    a0=total a1=cache a2=flags
 *   5    MmMapIoSpaceEx               0x16c288    a0=phys  a1=bytes a2=protect
 *   6    MmAllocateMdlForIoSpace      0x16c4c0    a0=count
 *   7    IoAllocateMdl                0x16c300    a0=length a1=va
 *
 * Log (registry, offline-readable from TWRP):
 *   V=0x25 SEEN INS IERR ND STG QB QH QS
 *   per idx: C<i> calls F<i> fails A<i> B<i> D<i> H<i>(a0 hi) L<i>(caller RVA)
 *            S<i> last status P<i> 1=patched 0xE1=implausible old value
 *            R<i> low32 of MmGetSystemRoutineAddress
 */
#include <ntddk.h>

NTSTATUS ZwQuerySystemInformation(ULONG SystemInformationClass, PVOID Buffer, ULONG Length,
                                  PULONG ReturnLength);

#define NH 8
#define ACTIVE_MASK 0x01UL   /* m27: only slot 0 (MmAddPhysicalMemory) */

PVOID g_RelocAnchor = (PVOID)&g_RelocAnchor;

/* ------------------------------------------------------------ registry log */

static HANDLE g_regKey = NULL;

static VOID
RegOpen(VOID)
{
    OBJECT_ATTRIBUTES a;
    UNICODE_STRING p;
    static const WCHAR path[] = L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\dxpatch";

    if (g_regKey)
    {
        return;
    }
    RtlInitUnicodeString(&p, path);
    InitializeObjectAttributes(&a, &p, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (!NT_SUCCESS(ZwOpenKey(&g_regKey, KEY_SET_VALUE, &a)))
    {
        g_regKey = NULL;
    }
}

static VOID
RegPut(_In_z_ const char *ascii, _In_ ULONG v)
{
    WCHAR name[16];
    UNICODE_STRING n;
    int i = 0;

    RegOpen();
    if (!g_regKey)
    {
        return;
    }
    while (ascii[i] && i < 15)
    {
        name[i] = (WCHAR)(UCHAR)ascii[i];
        ++i;
    }
    name[i] = 0;
    RtlInitUnicodeString(&n, name);
    ZwSetValueKey(g_regKey, &n, 0, REG_DWORD, (PVOID)&v, sizeof(v));
}

/* ------------------------------------------------------------ write helper */

static NTSTATUS
WriteU64(_In_ PVOID va, _In_ ULONG64 newv, _Out_ PULONG64 oldv)
{
    PMDL mdl;
    PVOID map;
    volatile ULONG64 *p;
    NTSTATUS st = STATUS_SUCCESS;

    *oldv = 0;
    mdl = IoAllocateMdl(va, sizeof(ULONG64), FALSE, FALSE, NULL);
    if (!mdl)
    {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    __try
    {
        MmProbeAndLockPages(mdl, KernelMode, IoReadAccess);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        IoFreeMdl(mdl);
        return GetExceptionCode();
    }
    map = MmMapLockedPagesSpecifyCache(mdl, KernelMode, MmCached, NULL, FALSE, NormalPagePriority);
    if (!map)
    {
        MmUnlockPages(mdl);
        IoFreeMdl(mdl);
        return STATUS_UNSUCCESSFUL;
    }
    st = MmProtectMdlSystemAddress(mdl, PAGE_READWRITE);
    if (NT_SUCCESS(st))
    {
        p = (volatile ULONG64 *)map;
        __try
        {
            *oldv = *p;
            *p = newv;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            st = GetExceptionCode();
        }
    }
    MmUnmapLockedPages(map, mdl);
    MmUnlockPages(mdl);
    IoFreeMdl(mdl);
    return st;
}

/* ------------------------------------------------------------- hook state */

static PVOID g_real[NH]; /* resolved real entry points (plain, mutable) */
static volatile ULONG g_calls[NH];
static volatile ULONG g_fails[NH];
static volatile ULONG_PTR g_a0[NH], g_a1[NH], g_a2[NH], g_lr[NH];
static volatile ULONG g_st[NH];
static volatile ULONG g_pslot[NH];
static volatile ULONG g_pslot_old[NH];
static volatile LONG g_seen;
static volatile ULONG g_stage;
static volatile ULONG g_nsz;

static VOID
Rec(_In_ ULONG i, _In_ ULONG nargs, _In_ ULONG_PTR a0, _In_ ULONG_PTR a1, _In_ ULONG_PTR a2,
    _In_ ULONG_PTR lr, _In_ ULONG st)
{
    g_calls[i] = g_calls[i] + 1;
    if (!NT_SUCCESS((NTSTATUS)st))
    {
        g_fails[i] = g_fails[i] + 1;
    }
    if (nargs > 0)
    {
        g_a0[i] = a0;
    }
    if (nargs > 1)
    {
        g_a1[i] = a1;
    }
    if (nargs > 2)
    {
        g_a2[i] = a2;
    }
    g_lr[i] = lr;
    g_st[i] = st;
}

/* ------------------------------------------------------------ the wrappers */

typedef NTSTATUS (*PFN_AddPhys)(PHYSICAL_MEMORY_RANGE *, PULONG64);
typedef PVOID (*PFN_Alloc2)(ULONG64, SIZE_T, ULONG);
typedef PVOID (*PFN_AllocTag)(ULONG, SIZE_T, ULONG);
typedef PMDL (*PFN_AllocMdlPages)(PHYSICAL_ADDRESS, PHYSICAL_ADDRESS, PHYSICAL_ADDRESS, SIZE_T,
                                  ULONG, ULONG);
typedef PVOID (*PFN_MapIo)(PHYSICAL_ADDRESS, SIZE_T, ULONG);
typedef NTSTATUS (*PFN_MdlForIo)(PVOID, SIZE_T, PMDL *);
typedef PMDL (*PFN_IoAllocMdl)(PVOID, ULONG, BOOLEAN, BOOLEAN, PIRP);

__declspec(noinline) static NTSTATUS
Hook0(_In_ PHYSICAL_MEMORY_RANGE *range, _Out_ PULONG64 added)
{
    ULONG_PTR lr = (ULONG_PTR)__builtin_return_address(0);
    ULONG_PTR b = 0, n = 0;
    NTSTATUS st;

    __try
    {
        b = (ULONG_PTR)range[0].BaseAddress.QuadPart;
        n = (ULONG_PTR)range[0].NumberOfBytes.QuadPart;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
    }
    st = ((PFN_AddPhys)g_real[0])(range, added);
    Rec(0, 3, b, n, (ULONG_PTR)st, lr, (ULONG)st);
    return st;
}

__declspec(noinline) static PVOID
Hook1(_In_ ULONG64 flags, _In_ SIZE_T bytes, _In_ ULONG tag)
{
    ULONG_PTR lr = (ULONG_PTR)__builtin_return_address(0);
    PVOID p = ((PFN_Alloc2)g_real[1])(flags, bytes, tag);

    if (!p)
    {
        Rec(1, 3, (ULONG_PTR)bytes, (ULONG_PTR)tag, (ULONG_PTR)flags, lr, 0xC0000017);
    }
    else
    {
        Rec(1, 0, 0, 0, 0, lr, 0);
    }
    return p;
}

__declspec(noinline) static PVOID
Hook2(_In_ ULONG type, _In_ SIZE_T bytes, _In_ ULONG tag)
{
    ULONG_PTR lr = (ULONG_PTR)__builtin_return_address(0);
    PVOID p = ((PFN_AllocTag)g_real[2])(type, bytes, tag);

    if (!p)
    {
        Rec(2, 3, (ULONG_PTR)bytes, (ULONG_PTR)tag, (ULONG_PTR)type, lr, 0xC0000017);
    }
    else
    {
        Rec(2, 0, 0, 0, 0, lr, 0);
    }
    return p;
}

__declspec(noinline) static PVOID
Hook3(_In_ ULONG type, _In_ SIZE_T bytes, _In_ ULONG tag)
{
    ULONG_PTR lr = (ULONG_PTR)__builtin_return_address(0);
    PVOID p = ((PFN_AllocTag)g_real[3])(type, bytes, tag);

    if (!p)
    {
        Rec(3, 3, (ULONG_PTR)bytes, (ULONG_PTR)tag, (ULONG_PTR)type, lr, 0xC0000017);
    }
    else
    {
        Rec(3, 0, 0, 0, 0, lr, 0);
    }
    return p;
}

__declspec(noinline) static PMDL
Hook4(_In_ PHYSICAL_ADDRESS lo, _In_ PHYSICAL_ADDRESS hi, _In_ PHYSICAL_ADDRESS skip,
      _In_ SIZE_T total, _In_ ULONG cache, _In_ ULONG flags)
{
    ULONG_PTR lr = (ULONG_PTR)__builtin_return_address(0);
    PMDL m = ((PFN_AllocMdlPages)g_real[4])(lo, hi, skip, total, cache, flags);

    if (!m)
    {
        Rec(4, 3, (ULONG_PTR)total, (ULONG_PTR)cache, (ULONG_PTR)flags, lr, 0xC0000017);
    }
    else
    {
        Rec(4, 0, 0, 0, 0, lr, 0);
    }
    return m;
}

__declspec(noinline) static PVOID
Hook5(_In_ PHYSICAL_ADDRESS phys, _In_ SIZE_T bytes, _In_ ULONG protect)
{
    ULONG_PTR lr = (ULONG_PTR)__builtin_return_address(0);
    PVOID p = ((PFN_MapIo)g_real[5])(phys, bytes, protect);

    if (!p)
    {
        Rec(5, 3, (ULONG_PTR)phys.QuadPart, (ULONG_PTR)bytes, (ULONG_PTR)protect, lr, 0xC0000017);
    }
    else
    {
        Rec(5, 0, 0, 0, 0, lr, 0);
    }
    return p;
}

__declspec(noinline) static NTSTATUS
Hook6(_In_ PVOID list, _In_ SIZE_T count, _Out_ PMDL *out)
{
    ULONG_PTR lr = (ULONG_PTR)__builtin_return_address(0);
    NTSTATUS st = ((PFN_MdlForIo)g_real[6])(list, count, out);

    if (!NT_SUCCESS(st))
    {
        Rec(6, 3, (ULONG_PTR)count, 0, 0, lr, (ULONG)st);
    }
    else
    {
        Rec(6, 0, 0, 0, 0, lr, 0);
    }
    return st;
}

__declspec(noinline) static PMDL
Hook7(_In_ PVOID va, _In_ ULONG len, _In_ BOOLEAN secondary, _In_ BOOLEAN charge, _In_ PIRP irp)
{
    ULONG_PTR lr = (ULONG_PTR)__builtin_return_address(0);
    PMDL m = ((PFN_IoAllocMdl)g_real[7])(va, len, secondary, charge, irp);

    if (!m)
    {
        Rec(7, 3, (ULONG_PTR)len, (ULONG_PTR)va, 0, lr, 0xC0000017);
    }
    else
    {
        Rec(7, 0, 0, 0, 0, lr, 0);
    }
    return m;
}

/* -------------------------------------------------------- fixed IAT slots */

typedef struct _SLOT
{
    ULONG Rva;
    const char *Name;
    PVOID Hook;
} SLOT;

static const SLOT kSlots[NH] = {
    {0x16c2d0, "MmAddPhysicalMemory", (PVOID)Hook0},
    {0x16c280, "ExAllocatePool2", (PVOID)Hook1},
    {0x16c3c0, "ExAllocatePoolWithTag", (PVOID)Hook2},
    {0x16c4d0, "ExAllocatePoolWithQuotaTag", (PVOID)Hook3},
    {0x16c0b0, "MmAllocatePagesForMdlEx", (PVOID)Hook4},
    {0x16c288, "MmMapIoSpaceEx", (PVOID)Hook5},
    {0x16c4c0, "MmAllocateMdlForIoSpace", (PVOID)Hook6},
    {0x16c300, "IoAllocateMdl", (PVOID)Hook7},
};

static PVOID g_base;
static ULONG g_size;

static ULONG
Install(_In_ PVOID base, _In_ ULONG size)
{
    ULONG patched = 0;

    if (!base || size < 0x16c308)
    {
        g_stage = 0xAA;
        return 0;
    }
    g_base = base;
    g_size = size;
    for (ULONG i = 0; i < NH; ++i)
    {
        PVOID slot;

        if (!(ACTIVE_MASK & (1UL << i)))
        {
            continue;
        }
        slot = (PVOID)((PUCHAR)base + kSlots[i].Rva);
        ULONG64 old = 0;
        NTSTATUS st = WriteU64(slot, (ULONG64)(ULONG_PTR)kSlots[i].Hook, &old);

        g_pslot_old[i] = (ULONG)old;
        /* A resolved kernel import must live in the 0xFFFF.... range; anything
         * else means the image is not the build we analysed -> do not patch. */
        if (!NT_SUCCESS(st) || (old >> 48) != 0xFFFF)
        {
            g_pslot[i] = NT_SUCCESS(st) ? 0xE1 : (ULONG)st;
            continue;
        }
        g_pslot[i] = 1;
        ++patched;
    }
    /* Publish + flush right away: if the next few seconds hang the box, the
     * only record of what we did is what already reached the hive file. */
    for (ULONG i = 0; i < NH; ++i)
    {
        char nm[4];
        nm[0] = 'P';
        nm[1] = (char)('0' + i);
        nm[2] = 0;
        RegPut(nm, g_pslot[i]);
        nm[0] = 'O';
        RegPut(nm, g_pslot_old[i]);
        nm[0] = 'R';
        RegPut(nm, (ULONG)(ULONG_PTR)g_real[i]);
    }
    RegPut("QB", (ULONG)(ULONG_PTR)base);
    RegPut("QH", (ULONG)((ULONG_PTR)base >> 32));
    RegPut("QS", size);
    RegPut("INS", patched);
    RegPut("STG", g_stage);
    RegPut("V", 0x0027);
    if (g_regKey)
    {
        ZwFlushKey(g_regKey);
    }
    return patched;
}

/* ------------------------------------------------------- load notification */

static VOID
Notify(_In_ PUNICODE_STRING FullImageName, _In_ HANDLE ProcessId, _In_ PIMAGE_INFO ImageInfo)
{
    static const char needle[] = "qcdxkm";
    PVOID info = (PVOID)ImageInfo;
    BOOLEAN match = FALSE;
    ULONG n;

    UNREFERENCED_PARAMETER(ProcessId);
    if (!FullImageName || !FullImageName->Buffer || !ImageInfo || g_seen)
    {
        return;
    }
    n = FullImageName->Length / sizeof(WCHAR);
    for (ULONG i = 0; i + 6 <= n; ++i)
    {
        ULONG j = 0;
        for (; j < 6; ++j)
        {
            WCHAR c = FullImageName->Buffer[i + j];
            if (c >= 'A' && c <= 'Z')
            {
                c = (WCHAR)(c - 'A' + 'a');
            }
            if (c != (WCHAR)needle[j])
            {
                break;
            }
        }
        if (j == 6)
        {
            match = TRUE;
            break;
        }
    }
    if (!match)
    {
        return;
    }
    g_stage = 1;
    g_nsz = (ULONG)*(volatile ULONG64 *)((PUCHAR)info + 24);
    Install(*(PVOID *)((PUCHAR)info + 8), g_nsz);
    g_seen = 1;
}

/* ------------------------------------------------------------ module lookup */

typedef struct _MY_MODULE_ENTRY
{
    HANDLE Section;
    PVOID MappedBase;
    PVOID ImageBase;
    ULONG ImageSize;
    ULONG Flags;
    USHORT LoadOrderIndex;
    USHORT InitOrderIndex;
    USHORT LoadCount;
    USHORT OffsetToFileName;
    UCHAR FullPathName[256];
} MY_MODULE_ENTRY;

typedef struct _MY_MODULES
{
    ULONG NumberOfModules;
    MY_MODULE_ENTRY Modules[1];
} MY_MODULES;

static BOOLEAN
NameContains(_In_reads_(256) const UCHAR *full, _In_z_ const char *needle)
{
    ULONG i, j;

    for (i = 0; full[i]; ++i)
    {
        for (j = 0; needle[j]; ++j)
        {
            UCHAR c = full[i + j];
            if (c >= 'A' && c <= 'Z')
            {
                c = (UCHAR)(c - 'A' + 'a');
            }
            if (c != (UCHAR)needle[j])
            {
                break;
            }
        }
        if (!needle[j])
        {
            return TRUE;
        }
    }
    return FALSE;
}

static BOOLEAN
FindImage(_Out_ PVOID *base, _Out_ PULONG size, _In_z_ const char *needle)
{
    MY_MODULES *mods;
    NTSTATUS st;
    ULONG len = 0;
    BOOLEAN found = FALSE;

    *base = NULL;
    *size = 0;
    mods = (MY_MODULES *)ExAllocatePoolWithTag(NonPagedPool, 0x60000, 'xpdD');
    if (!mods)
    {
        return FALSE;
    }
    st = ZwQuerySystemInformation(11, mods, 0x60000, &len);
    if (!NT_SUCCESS(st))
    {
        ExFreePoolWithTag(mods, 'xpdD');
        return FALSE;
    }
    for (ULONG i = 0; i < mods->NumberOfModules; ++i)
    {
        if (NameContains(mods->Modules[i].FullPathName, needle))
        {
            *base = mods->Modules[i].ImageBase;
            *size = mods->Modules[i].ImageSize;
            found = TRUE;
            break;
        }
    }
    ExFreePoolWithTag(mods, 'xpdD');
    return found;
}

static PVOID
GetRoutine(_In_z_ const char *ascii)
{
    CHAR buf[64];
    ANSI_STRING a;
    UNICODE_STRING u;
    PVOID p = NULL;
    int i = 0;

    while (ascii[i] && i < 63)
    {
        buf[i] = ascii[i];
        ++i;
    }
    buf[i] = 0;
    RtlInitAnsiString(&a, buf);
    if (NT_SUCCESS(RtlAnsiStringToUnicodeString(&u, &a, TRUE)))
    {
        p = MmGetSystemRoutineAddress(&u);
        RtlFreeUnicodeString(&u);
    }
    return p;
}

/* ------------------------------------------------------------------ dumper */

static VOID
Dump(_In_ BOOLEAN force)
{
    static ULONG lastCalls[NH], lastFails[NH];

    for (ULONG i = 0; i < NH; ++i)
    {
        char nm[4];

        if (force || g_calls[i] != lastCalls[i] || g_fails[i] != lastFails[i])
        {
            lastCalls[i] = g_calls[i];
            lastFails[i] = g_fails[i];
            nm[0] = 'C';
            nm[1] = (char)('0' + i);
            nm[2] = 0;
            RegPut(nm, g_calls[i]);
            nm[0] = 'F';
            RegPut(nm, g_fails[i]);
            nm[0] = 'L';
            RegPut(nm, g_base ? (ULONG)(g_lr[i] - (ULONG_PTR)g_base) : (ULONG)g_lr[i]);
            nm[0] = 'S';
            RegPut(nm, g_st[i]);
            nm[0] = 'A';
            RegPut(nm, (ULONG)g_a0[i]);
            nm[0] = 'B';
            RegPut(nm, (ULONG)g_a1[i]);
            nm[0] = 'D';
            RegPut(nm, (ULONG)g_a2[i]);
            nm[0] = 'H';
            RegPut(nm, (ULONG)(g_a0[i] >> 32));
        }
        if (force)
        {
            nm[0] = 'P';
            nm[1] = (char)('0' + i);
            nm[2] = 0;
            RegPut(nm, g_pslot[i]);
            nm[0] = 'O';
            RegPut(nm, g_pslot_old[i]);
            nm[0] = 'R';
            RegPut(nm, (ULONG)(ULONG_PTR)g_real[i]);
        }
    }
    if (force && g_regKey)
    {
        ZwFlushKey(g_regKey);
    }
}

/* ------------------------------------------------------------------ thread */

static VOID
Main(_In_ PVOID Context)
{
    LARGE_INTEGER d;

    UNREFERENCED_PARAMETER(Context);
    RegPut("V", 0x0026);  /* thread-side marker; Install writes 0x27 */

    for (ULONG i = 0; i < NH; ++i)
    {
        g_real[i] = GetRoutine(kSlots[i].Name);
    }

    /* Fallback path: if the load notification never matched, patch once the
     * image shows up in the module list (IAT slots are RVA-addressed, so the
     * discarded INIT section does not matter). */
    for (ULONG i = 0; i < 360; ++i)
    {
        PVOID b = NULL;
        ULONG s = 0;
        ULONG ok = 0;

        for (ULONG k = 0; k < NH; ++k)
        {
            if (g_pslot[k] == 1)
            {
                ++ok;
            }
        }
        if (ok)
        {
            break; /* already installed by the load notification */
        }
        if (FindImage(&b, &s, "qcdxkm"))
        {
            g_stage = 2;
            Install(b, s);
            g_seen = 2;
            break;
        }
        d.QuadPart = -2500000;
        KeDelayExecutionThread(KernelMode, FALSE, &d);
    }

    RegPut("SEEN", (ULONG)g_seen);
    RegPut("NSZ", g_nsz);
    RegPut("STG", g_stage);
    if (g_base)
    {
        RegPut("QB", (ULONG)(ULONG_PTR)g_base);
        RegPut("QH", (ULONG)((ULONG_PTR)g_base >> 32));
        RegPut("QS", g_size);
    }
    {
        ULONG n = 0;
        for (ULONG i = 0; i < NH; ++i)
        {
            if (g_pslot[i] == 1)
            {
                ++n;
            }
        }
        RegPut("INS", n);
    }
    Dump(TRUE);

    for (ULONG i = 0; i < 150; ++i)
    {
        d.QuadPart = -10000000;
        KeDelayExecutionThread(KernelMode, FALSE, &d);
        Dump(FALSE);
    }
    Dump(TRUE);
    RegPut("STG", 3);
    PsTerminateSystemThread(STATUS_SUCCESS);
}

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    HANDLE th = NULL;
    NTSTATUS st;

    UNREFERENCED_PARAMETER(DriverObject);
    UNREFERENCED_PARAMETER(RegistryPath);

    st = PsSetLoadImageNotifyRoutine(Notify);
    RegPut("NOTIFY", (ULONG)st);
    st = PsCreateSystemThread(&th, THREAD_ALL_ACCESS, NULL, NULL, NULL, Main, NULL);
    if (NT_SUCCESS(st) && th)
    {
        ZwClose(th);
    }
    RegPut("SPAWN", (ULONG)st);
    return STATUS_SUCCESS;
}
