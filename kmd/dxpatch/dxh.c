/*
 * dxpatch (hook build) -- qcdx memory-API IAT tracer for odin GPU bring-up (m24).
 *
 * Why: DxgkKrnl-Admin 549 says qcdx's DxgkDdiStartDevice returns 0xC0000017
 * (STATUS_NO_MEMORY) ~10 s into every boot, but neither dxgkrnl nor qcdx
 * contains that literal, so the value comes out of an API call.  This build
 * replaces qcdx's IMPORT TABLE SLOTS (pure data, no code patching, no I-cache
 * work) with C wrappers that record:
 *      calls, failures, three interesting arguments, the caller's RVA in qcdx
 *      (LR of the `bl __imp_xxx`) and the returned status,
 * straight into \Registry\Machine\System\CurrentControlSet\Services\dxpatch,
 * which is readable offline from TWRP.
 *
 * Slot map (idx: import -> recorded args):
 *   0 MmAddPhysicalMemory        always  a0=range.Base(lo) a1=range.Bytes a2=status
 *   1 ExAllocatePool2            on fail a0=bytes a1=tag a2=flags
 *   2 ExAllocatePoolWithTag      on fail a0=bytes a1=tag a2=pooltype
 *   3 ExAllocatePoolWithQuotaTag on fail a0=bytes a1=tag a2=pooltype
 *   4 MmAllocatePagesForMdlEx    on fail a0=total a1=cache a2=flags
 *   5 MmMapIoSpaceEx             on fail a0=phys a1=bytes a2=protect
 *   6 MmAllocateMdlForIoSpace    on fail a0=count a1=0 a2=0
 *   7 IoAllocateMdl              on fail a0=length a1=va a2=0
 *
 * Registry values (per idx i, REG_DWORD):
 *   C<i>=calls F<i>=fails A<i> B<i> D<i>=args L<i>=caller RVA S<i>=status
 *   P<i>=1 if that slot was swapped, INS=total swapped, QB<lo>/QB<hi>=qcdx base,
 *   QS=image size, STG=stage marker, DMP=dump counter.
 */
#include <ntddk.h>

NTSTATUS ZwQuerySystemInformation(ULONG SystemInformationClass, PVOID Buffer, ULONG Length,
                                  PULONG ReturnLength);

#define kLogPath L"\\SystemRoot\\dxpatch.log"
#define NH 8

PVOID g_RelocAnchor = (PVOID)&g_RelocAnchor;

/* ---------------------------------------------------------------- logging */

static HANDLE
OpenLog(VOID)
{
    HANDLE h = NULL;
    OBJECT_ATTRIBUTES a;
    UNICODE_STRING p;
    IO_STATUS_BLOCK iosb;
    static const WCHAR *const paths[] = {kLogPath, L"\\??\\C:\\dxpatch.log"};

    for (ULONG i = 0; i < 2 && !h; ++i)
    {
        RtlInitUnicodeString(&p, paths[i]);
        InitializeObjectAttributes(&a, &p, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
        if (!NT_SUCCESS(ZwCreateFile(&h, FILE_APPEND_DATA | SYNCHRONIZE, &a, &iosb, NULL,
                                     FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                     FILE_OPEN_IF,
                                     FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE |
                                         FILE_WRITE_THROUGH,
                                     NULL, 0)))
        {
            h = NULL;
        }
    }
    return h;
}

static VOID
PutU32(char *buf, int *n, ULONG v)
{
    buf[(*n)++] = '0';
    buf[(*n)++] = 'x';
    for (int sh = 28; sh >= 0; sh -= 4)
    {
        ULONG nib = (v >> sh) & 0xF;
        buf[(*n)++] = (char)(nib < 10 ? '0' + nib : 'A' + nib - 10);
    }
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
    PutU32(buf, &n, v);
    buf[n++] = '\r';
    buf[n++] = '\n';
    ZwWriteFile(h, NULL, NULL, NULL, &iosb, buf, (ULONG)n, NULL, NULL);
    ZwClose(h);
}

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
    if (!NT_SUCCESS(st))
    {
        MmUnmapLockedPages(map, mdl);
        MmUnlockPages(mdl);
        IoFreeMdl(mdl);
        return st;
    }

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
    MmUnmapLockedPages(map, mdl);
    MmUnlockPages(mdl);
    IoFreeMdl(mdl);
    return st;
}

/* ------------------------------------------------------------- hook state */

static volatile ULONG g_calls[NH];
static volatile ULONG g_fails[NH];
static volatile ULONG_PTR g_a0[NH], g_a1[NH], g_a2[NH], g_lr[NH];
static volatile ULONG g_st[NH];
static volatile ULONG g_pslot[NH];   /* 1 = IAT slot swapped, else 0/status */
static volatile LONG g_seen;
static volatile ULONG g_ierr;    /* InstallHooks early-exit reason */         /* qcdx load-notify fired */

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

static PFN_AddPhys g_real0;
static PFN_Alloc2 g_real1;
static PFN_AllocTag g_real2;
static PFN_AllocTag g_real3;
static PFN_AllocMdlPages g_real4;
static PFN_MapIo g_real5;
static PFN_MdlForIo g_real6;
static PFN_IoAllocMdl g_real7;

static const char *const kNames[NH] = {
    "MmAddPhysicalMemory", "ExAllocatePool2", "ExAllocatePoolWithTag",
    "ExAllocatePoolWithQuotaTag", "MmAllocatePagesForMdlEx", "MmMapIoSpaceEx",
    "MmAllocateMdlForIoSpace", "IoAllocateMdl"};

static PVOID const *const kRealSlots[NH] = {
    (PVOID const *)&g_real0, (PVOID const *)&g_real1, (PVOID const *)&g_real2,
    (PVOID const *)&g_real3, (PVOID const *)&g_real4, (PVOID const *)&g_real5,
    (PVOID const *)&g_real6, (PVOID const *)&g_real7};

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
    st = g_real0(range, added);
    Rec(0, 3, b, n, (ULONG_PTR)st, lr, (ULONG)st);
    return st;
}

__declspec(noinline) static PVOID
Hook1(_In_ ULONG64 flags, _In_ SIZE_T bytes, _In_ ULONG tag)
{
    ULONG_PTR lr = (ULONG_PTR)__builtin_return_address(0);
    PVOID p = g_real1(flags, bytes, tag);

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
    PVOID p = g_real2(type, bytes, tag);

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
    PVOID p = g_real3(type, bytes, tag);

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
    PMDL m = g_real4(lo, hi, skip, total, cache, flags);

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
    PVOID p = g_real5(phys, bytes, protect);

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
    NTSTATUS st = g_real6(list, count, out);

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
    PMDL m = g_real7(va, len, secondary, charge, irp);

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

static PVOID const kHooks[NH] = {(PVOID)Hook0, (PVOID)Hook1, (PVOID)Hook2, (PVOID)Hook3,
                                 (PVOID)Hook4, (PVOID)Hook5, (PVOID)Hook6, (PVOID)Hook7};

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
        Pr("qsi_status", (ULONG)st);
        ExFreePoolWithTag(mods, 'xpdD');
        return FALSE;
    }
    for (ULONG i = 0; i < mods->NumberOfModules; ++i)
    {
        MY_MODULE_ENTRY *e = &mods->Modules[i];
        if (NameContains(e->FullPathName, needle))
        {
            if (!*base)
            {
                *base = e->ImageBase;
                *size = e->ImageSize;
                found = TRUE;
            }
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

/* --------------------------------------------------------------- IAT patch */

typedef struct _IMP
{
    ULONG OriginalFirstThunk;
    ULONG TimeDateStamp;
    ULONG ForwarderChain;
    ULONG Name;
    ULONG FirstThunk;
} IMP;

/* PE32+ layout walked by hand: ntddk.h only forward-declares the image
 * headers, so all offsets below are computed explicitly. */
static ULONG
InstallHooks(_In_ PVOID base, _In_ ULONG size, _In_ BOOLEAN publish)
{
    PUCHAR img = (PUCHAR)base;
    LONG lfanew;
    ULONG magic, ddRva;
    IMP *desc;
    ULONG patched = 0;

    if (size < 0x400)
    {
        return 0;
    }
    if (*(USHORT *)img != 0x5A4D) /* 'MZ' */
    {
        g_ierr = 0xB001; UNREFERENCED_PARAMETER((PVOID)(*(USHORT *)img));
        return 0;
    }
    lfanew = *(LONG *)(img + 0x3C);
    if (lfanew <= 0 || (ULONG)lfanew + 0x108 > size)
    {
        g_ierr = 0xB002; UNREFERENCED_PARAMETER((PVOID)((ULONG)lfanew));
        return 0;
    }
    if (*(ULONG *)(img + lfanew) != 0x00004550) /* 'PE\0\0' */
    {
        g_ierr = 0xB003; UNREFERENCED_PARAMETER((PVOID)(*(ULONG *)(img + lfanew)));
        return 0;
    }
    magic = *(USHORT *)(img + lfanew + 4 + 20);
    if (magic != 0x20B)
    {
        g_ierr = 0xB004; UNREFERENCED_PARAMETER((PVOID)(magic));
        return 0;
    }
    /* DataDirectory[1] (import) = optional header + 112 + 8 */
    ddRva = *(ULONG *)(img + lfanew + 4 + 20 + 112 + 8);
    if (!ddRva || ddRva >= size)
    {
        g_ierr = 0xB005; UNREFERENCED_PARAMETER((PVOID)(ddRva));
        return 0;
    }
    desc = (IMP *)(img + ddRva);
    for (; desc->Name; ++desc)
    {
        ULONG64 *iat;

        if (!desc->FirstThunk || desc->FirstThunk >= size)
        {
            continue;
        }
        iat = (ULONG64 *)(img + desc->FirstThunk);
        for (ULONG k = 0; iat[k]; ++k)
        {
            ULONG64 v = iat[k];
            for (ULONG h = 0; h < NH; ++h)
            {
                PVOID real = *(PVOID const *)kRealSlots[h];
                if (real && v == (ULONG64)(ULONG_PTR)real)
                {
                    ULONG64 old = 0;
                    NTSTATUS st = WriteU64(&iat[k], (ULONG64)(ULONG_PTR)kHooks[h], &old);
                    char nm[4];
                    nm[0] = 'P';
                    nm[1] = (char)('0' + h);
                    nm[2] = 0;
                    g_pslot[h] = NT_SUCCESS(st) ? 1 : (ULONG)st;
                    if (publish)
                    {
                        RegPut(nm, g_pslot[h]);
                    }
                    if (NT_SUCCESS(st))
                    {
                        ++patched;
                    }
                    break;
                }
            }
        }
    }
    return patched;
}

static PVOID g_qcdxBase = NULL;
static ULONG g_qcdxSize = 0;
static ULONG g_patched = 0;

/* ------------------------------------------------------------------ dumper */

static VOID
Dump(_In_ BOOLEAN force)
{
    static ULONG lastCalls[NH], lastFails[NH];

    for (ULONG i = 0; i < NH; ++i)
    {
        if (!force && g_calls[i] == lastCalls[i] && g_fails[i] == lastFails[i])
        {
            continue;
        }
        lastCalls[i] = g_calls[i];
        lastFails[i] = g_fails[i];
        {
            char nm[4];
            nm[0] = 'C';
            nm[1] = (char)('0' + i);
            nm[2] = 0;
            RegPut(nm, g_calls[i]);
            nm[0] = 'F';
            RegPut(nm, g_fails[i]);
            nm[0] = 'L';
            RegPut(nm, (ULONG)(g_lr[i] - (ULONG_PTR)g_qcdxBase));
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
    }
    if (force && g_regKey)
    {
        ZwFlushKey(g_regKey);
    }
}

/* ------------------------------------------------------- load notification */

/* Runs in the loader on image-map, i.e. AFTER imports are resolved and BEFORE
 * DriverEntry, so the IAT we swap is always the one qcdx will call from.
 * Only data + MDL work here: no registry I/O under the loader lock; the worker
 * thread publishes the result. */
static VOID
Notify(_In_ PUNICODE_STRING FullImageName, _In_ HANDLE ProcessId, _In_ PIMAGE_INFO ImageInfo)
{
    static const char needle[] = "qcdx";
    PVOID base;
    ULONG size;
    BOOLEAN match = FALSE;
    PVOID info = (PVOID)ImageInfo;

    UNREFERENCED_PARAMETER(ProcessId);
    if (!FullImageName || !FullImageName->Buffer || !ImageInfo)
    {
        return;
    }
    for (ULONG i = 0; i + 4 <= FullImageName->Length / sizeof(WCHAR); ++i)
    {
        WCHAR c0 = FullImageName->Buffer[i];
        WCHAR c1 = FullImageName->Buffer[i + 1];
        WCHAR c2 = FullImageName->Buffer[i + 2];
        WCHAR c3 = FullImageName->Buffer[i + 3];
        if (c0 >= 'A' && c0 <= 'Z') c0 = (WCHAR)(c0 - 'A' + 'a');
        if (c1 >= 'A' && c1 <= 'Z') c1 = (WCHAR)(c1 - 'A' + 'a');
        if (c2 >= 'A' && c2 <= 'Z') c2 = (WCHAR)(c2 - 'A' + 'a');
        if (c3 >= 'A' && c3 <= 'Z') c3 = (WCHAR)(c3 - 'A' + 'a');
        if (c0 == (WCHAR)needle[0] && c1 == (WCHAR)needle[1] && c2 == (WCHAR)needle[2] &&
            c3 == (WCHAR)needle[3])
        {
            match = TRUE;
            break;
        }
    }
    if (!match)
    {
        return;
    }
    base = *(PVOID *)((PUCHAR)info + 8);
    size = *(ULONG *)((PUCHAR)info + 20);
    if (!base || g_seen)
    {
        return;
    }
    g_qcdxBase = base;
    g_qcdxSize = size;
    g_patched = InstallHooks(base, size, FALSE);
    g_seen = 1;
}

/* ------------------------------------------------------------------ thread */

static VOID
Main(_In_ PVOID Context)
{
    LARGE_INTEGER d;
    ULONG stage = 0;

    UNREFERENCED_PARAMETER(Context);
    Pr("m24_hook_entry", 1);
    RegPut("V", 0x0024);

    for (ULONG i = 0; i < NH; ++i)
    {
        PVOID p = GetRoutine(kNames[i]);
        *(PVOID *)kRealSlots[i] = p;
        Pr(kNames[i], (ULONG)(ULONG_PTR)p);
    }

    /* qcdx is only mapped once PnP starts the adapter; poll for 90 s. */
    for (ULONG i = 0; i < 360; ++i)
    {
        if (FindImage(&g_qcdxBase, &g_qcdxSize, "qcdx"))
        {
            break;
        }
        g_qcdxBase = NULL;
        d.QuadPart = -2500000;
        KeDelayExecutionThread(KernelMode, FALSE, &d);
    }
    if (!g_qcdxBase)
    {
        Pr("qcdx_never_loaded", 1);
        RegPut("NOLOAD", 1);
        PsTerminateSystemThread(STATUS_SUCCESS);
    }

    RegPut("QB", (ULONG)(ULONG_PTR)g_qcdxBase);
    RegPut("QH", (ULONG)((ULONG_PTR)g_qcdxBase >> 32));
    RegPut("QS", g_qcdxSize);
    stage = 1;
    RegPut("STG", stage);

    if (g_seen)
    {
        g_patched = InstallHooks(g_qcdxBase, g_qcdxSize, TRUE);
    }
    RegPut("INS", g_patched);
    RegPut("IERR", g_ierr);
    for (ULONG i = 0; i < NH; ++i)
    {
        char nm[4];
        nm[0] = 'P';
        nm[1] = (char)('0' + i);
        nm[2] = 0;
        RegPut(nm, g_pslot[i]);
    }
    stage = 2;
    RegPut("STG", stage);
    Dump(TRUE);

    /* Keep dumping while the adapter start attempt happens (a few seconds). */
    for (ULONG i = 0; i < 120; ++i)
    {
        d.QuadPart = -10000000; /* 1 s */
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

    Pr("m24_driver_entry", 1);
    st = PsSetLoadImageNotifyRoutine(Notify);
    Pr("img_notify", (ULONG)st);
    st = PsCreateSystemThread(&th, THREAD_ALL_ACCESS, NULL, NULL, NULL, Main, NULL);
    Pr("spawn_thread", (ULONG)st);
    if (NT_SUCCESS(st) && th)
    {
        ZwClose(th);
    }
    return STATUS_SUCCESS;
}
