/*
 * dxpatch -- runtime literal-pool tagger for dxgkrnl.sys (odin GPU bring-up, m13).
 *
 * Purpose: make every candidate failure exit inside dxgkrnl.sys return a
 * DISTINCT NTSTATUS, so the single value the PnP manager reports as
 * CM_PROB_FAILED_ADD ProblemStatus identifies the exact exit taken.
 *
 * Only DATA is touched (the `ldr wN,[pc,#off]` literal pools), never code:
 *   - no I-cache maintenance needed on ARMv8 (D-cache is coherent)
 *   - reboot restores the pristine image (RAM-boot, nothing on disk changes)
 *
 * Mapping table (verified against out/dxgkrnl.sys, sha256 837d8faf...):
 *   0x1f10e8  0xC0000182  the version/capability gate (fn 0x1f0b98)
 *   0x1f10f8  0xC0000225  second failure exit inside the same gate
 *   0xfacb0   0xC0000182  fn 0xf9580 (8 readers)
 *   0x1c20a0  0xC0000182  fn 0x1c1da0
 *   0x31afc8  0xC0000182  fn 0x31ac00
 *   0x6d7b8   0xC0000001  .text pool, fn 0x6d6f0
 *   0x6d828   0xC0000001  .text pool, fn 0x6d6f0
 *
 * Write technique: MDL alias.  MmProbeAndLockPages(IoReadAccess) works on
 * read-only image pages, then MmProtectMdlSystemAddress(PAGE_READWRITE)
 * upgrades the alias so the store goes through.  Every store is wrapped in
 * SEH, so one non-writable site cannot take the box down.
 *
 * Log: \SystemRoot\dxpatch.log (append, flushed after every line).
 */
#include <ntddk.h>

/* zwapi prototypes are not pulled in by this freestanding build. */
NTSTATUS ZwQuerySystemInformation(ULONG SystemInformationClass, PVOID Buffer, ULONG Length,
                                  PULONG ReturnLength);
NTSTATUS ZwFlushBuffersFile(HANDLE FileHandle, PIO_STATUS_BLOCK IoStatusBlock);

#define kLogPath L"\\SystemRoot\\dxpatch.log"

/* Keep at least one absolute fixup so the linker emits .reloc (else 487). */
PVOID g_RelocAnchor = (PVOID)&g_RelocAnchor;

/* ---------------------------------------------------------------- logging */

static HANDLE
OpenLog(VOID)
{
    HANDLE h = NULL;
    OBJECT_ATTRIBUTES a;
    UNICODE_STRING p;
    IO_STATUS_BLOCK iosb;
    static const WCHAR *const paths[] = {
        kLogPath,
        L"\\??\\C:\\dxpatch.log",
        L"\\SystemRoot\\System32\\dxpatch.log",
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

/* "tag=hex" */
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
    ZwFlushBuffersFile(h, &iosb);
    ZwClose(h);
}

/* "tag=hex old=hex new=hex" */
static VOID
Pr3(_In_z_ const char *tag, _In_ ULONG a, _In_ ULONG b, _In_ ULONG c)
{
    char buf[200];
    int n = 0;
    IO_STATUS_BLOCK iosb;
    HANDLE h = OpenLog();

    if (!h)
    {
        return;
    }
    while (*tag && n < 60)
    {
        buf[n++] = *tag++;
    }
    buf[n++] = '=';
    PutU32(buf, &n, a);
    buf[n++] = ' ';
    buf[n++] = 'o';
    buf[n++] = 'l';
    buf[n++] = 'd';
    buf[n++] = '=';
    PutU32(buf, &n, b);
    buf[n++] = ' ';
    buf[n++] = 'n';
    buf[n++] = 'e';
    buf[n++] = 'w';
    buf[n++] = '=';
    PutU32(buf, &n, c);
    buf[n++] = '\r';
    buf[n++] = '\n';
    ZwWriteFile(h, NULL, NULL, NULL, &iosb, buf, (ULONG)n, NULL, NULL);
    ZwFlushBuffersFile(h, &iosb);
    ZwClose(h);
}

/* --------------------------------------------------------- registry logging */

/* The system hive is writable long before any volume is mounted, so registry
 * values are the only log that survives a boot-start driver's DriverEntry
 * (m14 proved \SystemRoot file creation fails here: service RUNNING, no file). */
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
    ZwSetValueKey(g_regKey, &n, 0, REG_DWORD, &v, sizeof(v));
}

/* status/old/new triple for slot idx (0 = sanity_rw, 1 = sanity_ro, 2.. = patches) */
static VOID
Rec(_In_ ULONG idx, _In_ ULONG st, _In_ ULONG oldv, _In_ ULONG newv)
{
    char nm[4];

    nm[0] = 'S';
    nm[1] = (char)('0' + (idx % 10));
    nm[2] = 0;
    RegPut(nm, st);
    nm[0] = 'O';
    RegPut(nm, oldv);
    nm[0] = 'N';
    RegPut(nm, newv);
}

/* ------------------------------------------------------------ write helper */

/* Writes one ULONG into a possibly read-only image page.  Returns the SEH
 * status (STATUS_SUCCESS on success) and reports the value seen before. */
static NTSTATUS
WriteU32(_In_ PVOID va, _In_ ULONG newv, _Out_ PULONG oldv)
{
    PMDL mdl;
    PVOID map;
    volatile ULONG *p;
    NTSTATUS st = STATUS_SUCCESS;

    *oldv = 0;
    mdl = IoAllocateMdl(va, sizeof(ULONG), FALSE, FALSE, NULL);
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
        st = GetExceptionCode();
        IoFreeMdl(mdl);
        return st;
    }

    /* MmCached keeps the alias attribute-identical to the image mapping
     * (Normal WB inner-shareable) -- mismatched attributes alias badly on
     * ARMv8 even though the caches are coherent. */
    map = MmMapLockedPagesSpecifyCache(mdl, KernelMode, MmCached, NULL, FALSE, NormalPagePriority);
    if (!map)
    {
        MmUnlockPages(mdl);
        IoFreeMdl(mdl);
        return STATUS_UNSUCCESSFUL;
    }

    /* The alias inherits the read-only protection of an image page; upgrade it.
     * Must be done after the mapping exists (needs MDL_MAPPED_TO_SYSTEM_VA). */
    st = MmProtectMdlSystemAddress(mdl, PAGE_READWRITE);
    if (!NT_SUCCESS(st))
    {
        Pr3("protsys_fail", (ULONG)st, (ULONG)(ULONG_PTR)va, 0);
        MmUnmapLockedPages(map, mdl);
        MmUnlockPages(mdl);
        IoFreeMdl(mdl);
        return st;
    }

    p = (volatile ULONG *)map;
    __try
    {
        *oldv = *p;
        *p = newv;
        /* read back: proves the store really landed on the shared page */
        if (*p != newv)
        {
            st = STATUS_UNSUCCESSFUL;
        }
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

/* --------------------------------------------------------------- patching */

typedef struct _PATCH
{
    ULONG Rva;
    ULONG Old;
    ULONG New;
    const char *Tag;
} PATCH;

#define MARK(n) (0xC0000F00UL | (n))

static const PATCH kPatches[] = {
    {0x1f10e8, 0xC0000182, MARK(0x01), "p1_gate0182"},
    {0x1f10f8, 0xC0000225, MARK(0x02), "p2_gate0225"},
    {0xfacb0, 0xC0000182, MARK(0x03), "p3_facb0"},
    {0x1c20a0, 0xC0000182, MARK(0x04), "p4_1c20a0"},
    {0x31afc8, 0xC0000182, MARK(0x05), "p5_31afc8"},
    {0x6d7b8, 0xC0000001, MARK(0x06), "p6_txt6d7b8"},
    {0x6d828, 0xC0000001, MARK(0x07), "p7_txt6d828"},
};

/* RTL_PROCESS_MODULES (SystemModuleInformation == 11) */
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
            UCHAR d = (UCHAR)needle[j];
            if (c >= 'A' && c <= 'Z')
            {
                c = (UCHAR)(c - 'A' + 'a');
            }
            if (c != d)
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

/* Returns TRUE once dxgkrnl is in the loaded-module list.  Logs every module
 * whose name mentions qcdx/dxgkrnl on the first successful pass. */
static BOOLEAN
FindDxgkrnl(_Out_ PVOID *base, _Out_ PULONG size, _In_ BOOLEAN verbose)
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
    Pr("mod_count", mods->NumberOfModules);

    for (ULONG i = 0; i < mods->NumberOfModules; ++i)
    {
        MY_MODULE_ENTRY *e = &mods->Modules[i];
        if (NameContains(e->FullPathName, "dxgkrnl"))
        {
            Pr("mod_dxgkrnl_base_lo", (ULONG)(ULONG_PTR)e->ImageBase);
            Pr("mod_dxgkrnl_base_hi", (ULONG)((ULONG_PTR)e->ImageBase >> 32));
            Pr("mod_dxgkrnl_size", e->ImageSize);
            Pr("mod_dxgkrnl_idx", i);
            if (!*base)
            {
                *base = e->ImageBase;
                *size = e->ImageSize;
                found = TRUE;
            }
        }
        else if (NameContains(e->FullPathName, "qcdx"))
        {
            Pr("mod_qcdx_base", (ULONG)(ULONG_PTR)e->ImageBase);
            Pr("mod_qcdx_size", e->ImageSize);
        }
        else if (NameContains(e->FullPathName, "odin"))
        {
            Pr("mod_odin_base", (ULONG)(ULONG_PTR)e->ImageBase);
            Pr("mod_odin_size", e->ImageSize);
        }
    }
    UNREFERENCED_PARAMETER(verbose);
    ExFreePoolWithTag(mods, 'xpdD');
    return found;
}

static VOID
PatchAll(_In_ PVOID base, _In_ ULONG imageSize)
{
    /* 1. plumbing self-test: first on our own writable .data, then on our own
     * read-only .rdata, then restore both.  Only if the read-only write works
     * do we touch dxgkrnl's image pages. */
    static volatile ULONG g_sanity = 0x11111111;
    static const volatile ULONG g_ro = 0xA5A5A5A5;
    ULONG got = 0;
    NTSTATUS st = WriteU32((PVOID)&g_sanity, 0x22222222, &got);
    Pr3("sanity_rw", (ULONG)st, got, g_sanity);
    Rec(0, (ULONG)st, got, g_sanity);
    if (!NT_SUCCESS(st) || g_sanity != 0x22222222)
    {
        Pr("sanity_failed_abort", 1);
        return;
    }

    st = WriteU32((PVOID)&g_ro, 0x5A5A5A5A, &got);
    Pr3("sanity_ro", (ULONG)st, got, g_ro);
    Rec(1, (ULONG)st, got, g_ro);
    if (!NT_SUCCESS(st))
    {
        Pr("sanity_ro_failed_abort", 1);
        g_sanity = 0x11111111;
        return;
    }
    WriteU32((PVOID)&g_ro, 0xA5A5A5A5, &got); /* best effort restore */
    g_sanity = 0x11111111;

    /* 2. tag every candidate exit */
    for (ULONG i = 0; i < RTL_NUMBER_OF(kPatches); ++i)
    {
        const PATCH *pt = &kPatches[i];
        PVOID target;
        ULONG old = 0;

        if (pt->Rva + 4 > imageSize)
        {
            Pr(pt->Tag, 0xBAD0BAD0);
            Rec(2 + i, 0xBAD0BAD0, 0, 0);
            continue;
        }
        target = (PVOID)((ULONG_PTR)base + pt->Rva);

        /* Old value must be the one we expect, else the image is not the build
         * we analysed -- skip that site instead of corrupting something else. */
        if (*(volatile ULONG *)target != pt->Old)
        {
            Pr3(pt->Tag, 0xBAD1BAD1, *(volatile ULONG *)target, pt->Old);
            Rec(2 + i, 0xBAD1BAD1, *(volatile ULONG *)target, pt->Old);
            continue;
        }

        st = WriteU32(target, pt->New, &old);
        Pr3(pt->Tag, (ULONG)st, old, *(volatile ULONG *)target);
        Rec(2 + i, (ULONG)st, old, *(volatile ULONG *)target);
    }
    Pr("patch_done", 1);
    RegPut("DONE", 1);
    if (g_regKey)
    {
        ZwFlushKey(g_regKey);
    }
}

/* ----------------------------------------------------------------- thread */

static VOID
PatchThread(_In_ PVOID Context)
{
    PVOID base = NULL;
    ULONG size = 0;
    LARGE_INTEGER d;
    BOOLEAN loggedAbsent = FALSE;

    UNREFERENCED_PARAMETER(Context);
    Pr("t_start", 1);
    RegPut("V", 0x000D); /* m15 build marker */

    /* dxgkrnl is a Video-Init boot driver; it is normally already loaded here.
     * Poll for up to 60 s in case our service started first. */
    for (ULONG i = 0; i < 240; ++i)
    {
        if (FindDxgkrnl(&base, &size, i == 0))
        {
            break;
        }
        if (!loggedAbsent)
        {
            Pr("dxgkrnl_absent_poll", i);
            RegPut("POLL", i);
            loggedAbsent = TRUE;
        }
        d.QuadPart = -2500000; /* 250 ms */
        KeDelayExecutionThread(KernelMode, FALSE, &d);
    }

    if (!base)
    {
        Pr("dxgkrnl_never_loaded", 1);
        RegPut("NOLOAD", 1);
        PsTerminateSystemThread(STATUS_SUCCESS);
    }

    RegPut("B0", (ULONG)(ULONG_PTR)base);
    RegPut("B1", (ULONG)((ULONG_PTR)base >> 32));
    RegPut("IS", size);
    PatchAll(base, size);
    Pr("t_end", 1);
    PsTerminateSystemThread(STATUS_SUCCESS);
}

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    HANDLE th = NULL;
    NTSTATUS st;

    UNREFERENCED_PARAMETER(DriverObject);
    UNREFERENCED_PARAMETER(RegistryPath);

    Pr("m13_driver_entry", 1);
    st = PsCreateSystemThread(&th, THREAD_ALL_ACCESS, NULL, NULL, NULL, PatchThread, NULL);
    Pr("spawn_thread", (ULONG)st);
    if (NT_SUCCESS(st) && th)
    {
        ZwClose(th);
    }
    return STATUS_SUCCESS; /* stay resident; nothing to unload */
}
