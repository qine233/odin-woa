/* SPDX-License-Identifier: GPL-2.0-only
 * Separate WDDM PnP GPU_CC + PEP G1MD + GMU CX/AO MMIO probe.
 */
#include <ntifs.h>
#include <dispmprt.h>
#include <ntstrsafe.h>

static HANDLE Journal;

#define Q2Q_NOTE_MAX 256
typedef struct _Q2Q_NOTE_LINE { char s[28]; LONG status; ULONGLONG up; } Q2Q_NOTE_LINE;
static Q2Q_NOTE_LINE Q2qNotes[Q2Q_NOTE_MAX];
static volatile LONG Q2qNoteCount, Q2qNoteFlushed, Q2qNoteThreadStarted;

static NTSTATUS open_journal(VOID);
static VOID q2q_early_note(PCWSTR step, NTSTATUS status);

/* r47: the miniport must register with dxgkrnl only AFTER dxgkrnl's own DriverEntry
 * (Start=1) has run, but only a Start=0 load of our image works on this box.  So
 * DriverEntry returns success immediately and a system thread calls DxgkInitialize
 * once dxgkrnl is up (and keeps the note log alive on the way). */
static DRIVER_INITIALIZATION_DATA Q2qInitData;
static PVOID Q2qDriverObject;
static WCHAR Q2qPathBuf[260];
static UNICODE_STRING Q2qRegistryPath;
static HANDLE Q2qInitThread;
static volatile LONG Q2qStopping, Q2qInitDone;
static BOOLEAN Q2qJournalDeferred;      /* wddm114: journal not openable in DriverEntry (early boot) */
/* r119: set while we are inside a dxgkrnl PnP callback (AddDevice/StartDevice/StopDevice).
 * Evidence r117/r118: the raw-file write inside add_device is the last line that ever lands
 * and the box dies 2-9 s later (bugcheck 0xCA P1=0xA = a notify callback left the APC/IRQL
 * state changed).  So no file I/O and no registry write from inside the PnP path: notes are
 * only buffered and the system thread replays them a second later. */
static volatile LONG Q2qInPnp;
static volatile LONG Q2qQuiet = -1;   /* r124: 1 = suppress the per-note raw write (bisect write-count vs time) */static volatile LONG Q2qJournalOpening, Q2qJournalDropped;

static NTSTATUS trace_val_direct(const char *stage, NTSTATUS status, ULONGLONG value)
{
    char line[256];
    IO_STATUS_BLOCK iosb;
    LARGE_INTEGER offset;
    SIZE_T bytes = 0;
    NTSTATUS result;
    if (!Journal && Q2qJournalDeferred) {  /* wddm114: open it at the first PASSIVE trace that can */
        if (KeGetCurrentIrql() != PASSIVE_LEVEL || InterlockedCompareExchange(&Q2qJournalOpening, 1, 0)) {
            InterlockedIncrement(&Q2qJournalDropped);
            return STATUS_SUCCESS;
        }
        if (!Journal && Q2qJournalDeferred) {
            if (NT_SUCCESS(open_journal())) {
                Q2qJournalDeferred = FALSE;
                q2q_early_note(L"journal_late", (NTSTATUS)Q2qJournalDropped);
            } else {
                InterlockedIncrement(&Q2qJournalDropped);
            }
        }
        InterlockedExchange(&Q2qJournalOpening, 0);
        if (!Journal) return STATUS_SUCCESS;
    }
    if (!Journal)
        return STATUS_INVALID_HANDLE;
    result = RtlStringCbPrintfA(line, sizeof(line),
        "{\"stage\":\"%s\",\"ntstatus\":%ld,\"value\":%llu,\"gpu_work_possible\":true}\r\n",
        stage, status, value);
    if (!NT_SUCCESS(result))
        return result;
    result = RtlStringCbLengthA(line, sizeof(line), &bytes);
    if (!NT_SUCCESS(result))
        return result;
    offset.HighPart = -1;
    offset.LowPart = FILE_WRITE_TO_END_OF_FILE;
    result = ZwWriteFile(Journal, NULL, NULL, NULL, &iosb, line, (ULONG)bytes, &offset, NULL);
    if (!NT_SUCCESS(result))
        return result;
    return ZwFlushBuffersFile(Journal, &iosb);
}

/* r98b: the crash-safe raw file mirrors every trace_val, so the death scene survives the
 * journal never being openable (open_journal = C0000022 in every PnP round). */
static VOID q2q_rawlog(const char *text, NTSTATUS st);
static VOID q2q_rawval(const char *text, NTSTATUS st, ULONGLONG v);

#include "q2q_gmu_timed_log.inc"
#include "q2q_wddm_render_core.inc"
/* wddm4: defined in q2q_wddm_engine.inc, after the CP stream code. */
static BOOLEAN Q2qEngineKept;
static volatile LONG Q2qEngineSubmitActive;
static VOID q2q_engine_init(VOID);
static VOID q2q_engine_stop(VOID);
static VOID q2q_engine_isr(VOID);
static VOID q2q_engine_dpc(VOID);
static NTSTATUS q2q_engine_escape(const DXGKARG_ESCAPE *request);
/* wddm5: defined in q2q_wddm_msm.inc. */
static BOOLEAN q2q_msm_escape(const DXGKARG_ESCAPE *request, NTSTATUS *result);

static NTSTATUS trace(const char *stage, NTSTATUS status)
{
    return trace_val(stage, status, 0);
}

static VOID close_journal(VOID)
{
    if (Journal) {
        ZwClose(Journal);
        Journal = NULL;
    }
}

#include "q2q_wddm_portpaths_w16port.inc"   /* wddm136port: journal / payload / qcpil locations from the service Parameters */
/* early start: folder created here, the previous boot's journal kept as entry-prev.jsonl (q2q_wddm_early_edits) */
static NTSTATUS open_journal(VOID)
{
    {
        /* r67: Parameters\NoJournal=1 keeps the driver completely away from the file system
         * (every driver write reset the box ~1-4 s later); notes go to the volatile
         * EarlyDiag key instead and odinlab's `diag` command dumps them. */
        UNICODE_STRING k = RTL_CONSTANT_STRING(L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\Q2qA660Pnp\\Parameters");
        UNICODE_STRING v = RTL_CONSTANT_STRING(L"NoJournal");
        OBJECT_ATTRIBUTES a;
        HANDLE h = NULL;
        UCHAR b[sizeof(KEY_VALUE_PARTIAL_INFORMATION) + sizeof(ULONG)];
        ULONG got = 0;
        InitializeObjectAttributes(&a, &k, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
        if (NT_SUCCESS(ZwOpenKey(&h, KEY_QUERY_VALUE, &a))) {
            if (NT_SUCCESS(ZwQueryValueKey(h, &v, KeyValuePartialInformation, b, sizeof(b), &got)))
                if (*(ULONG *)(b + 8) == sizeof(ULONG) && *(ULONG *)(b + 12) != 0) { ZwClose(h); return STATUS_ACCESS_DENIED; }
            ZwClose(h);
        }
    }
    UNICODE_STRING name, folder;
    OBJECT_ATTRIBUTES attributes;
    IO_STATUS_BLOCK iosb;
    HANDLE dir = NULL, old = NULL;
    NTSTATUS status;
    USHORT cut;
    UCHAR rename_buffer[sizeof(FILE_RENAME_INFORMATION) + 64];
    PFILE_RENAME_INFORMATION rename = (PFILE_RENAME_INFORMATION)rename_buffer;
    static const WCHAR prev[] = L"entry-prev.jsonl";
    static WCHAR early[300];
    static const WCHAR dos[] = L"\\??\\C:\\Windows\\";
    const WCHAR *src = q2q_port_journal();   /* wddm136port: default = Q2Q_WDDM_JOURNAL */
    if (q2q_port_prefix(src, L"\\SystemRoot\\")) {   /* wddm136port: a JournalFolder value is already in the early-boot form */
        status = RtlStringCbCopyW(early, sizeof(early), src);
    } else {
    if (RtlCompareMemory(src, dos, sizeof(dos) - sizeof(WCHAR)) != sizeof(dos) - sizeof(WCHAR)) return STATUS_OBJECT_PATH_INVALID;
    status = RtlStringCbPrintfW(early, sizeof(early), L"\\SystemRoot\\%ws", src + (sizeof(dos) / sizeof(WCHAR) - 1));
    }
    if (!NT_SUCCESS(status)) return status;
    RtlInitUnicodeString(&name, early);
    folder = name;
    for (cut = name.Length / sizeof(WCHAR); cut > 0 && name.Buffer[cut - 1] != L'\\'; --cut) {}
    if (cut < 2) return STATUS_OBJECT_PATH_INVALID;
    folder.Length = folder.MaximumLength = (USHORT)((cut - 1) * sizeof(WCHAR));
    InitializeObjectAttributes(&attributes, &folder, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    status = ZwCreateFile(&dir, FILE_LIST_DIRECTORY | FILE_TRAVERSE | SYNCHRONIZE, &attributes, &iosb, NULL,
        FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, FILE_OPEN_IF,
        FILE_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0);
    q2q_early_note(L"journal_dir", status);
    if (!NT_SUCCESS(status)) return status;
    InitializeObjectAttributes(&attributes, &name, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (NT_SUCCESS(ZwCreateFile(&old, DELETE | SYNCHRONIZE, &attributes, &iosb, NULL, FILE_ATTRIBUTE_NORMAL,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, FILE_OPEN,
            FILE_NON_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0))) {
        RtlZeroMemory(rename_buffer, sizeof(rename_buffer));
        rename->ReplaceIfExists = TRUE;
        rename->RootDirectory = dir;
        rename->FileNameLength = sizeof(prev) - sizeof(WCHAR);
        RtlCopyMemory(rename->FileName, prev, sizeof(prev) - sizeof(WCHAR));
        ZwSetInformationFile(old, &iosb, rename, sizeof(rename_buffer), FileRenameInformation);
        ZwClose(old);
    }
    ZwClose(dir);
    status = ZwCreateFile(&Journal, FILE_APPEND_DATA | SYNCHRONIZE, &attributes, &iosb, NULL,
        FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ, FILE_CREATE,
        FILE_NON_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT | FILE_WRITE_THROUGH, NULL, 0);
    if (status == STATUS_OBJECT_NAME_COLLISION)  /* rename refused: supersede the old journal */
        status = ZwCreateFile(&Journal, FILE_APPEND_DATA | SYNCHRONIZE, &attributes, &iosb, NULL,
            FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ, FILE_SUPERSEDE,
            FILE_NON_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT | FILE_WRITE_THROUGH, NULL, 0);
    return status;
}

/* wddm114 early diagnostics (q2q_wddm_early_diag): one line per step, appended to
 *     \SystemRoot\woa-diag\q2q-early.log
 * with FILE_WRITE_THROUGH, so a bugcheck or hard reset still leaves the exact step
 * behind.  ODIN: the old version used a VOLATILE registry value plus ZwFlushKey;
 * ZwFlushKey at boot-start deadlocked the loader thread (r33/r34: box bugchecked
 * ~40 s, no note ever reached disk), so the file is now the only channel. */
/* r67: the journal file is a fatal channel on this box (the box resets ~1-4 s after the
 * first driver write, r65/r66).  So every note also lands in a VOLATILE registry key
 * (memory only, no hive flush, no disk I/O) that odinlab dumps with its `diag` command. */
static HANDLE Q2qDiagKey;
static volatile LONG Q2qDiagSeq;
static char Q2qDiagBlob[3000];
static volatile LONG Q2qDiagUsed;
static KSPIN_LOCK Q2qDiagLock;
static BOOLEAN Q2qDiagLockInit;
static volatile LONG Q2qDiagFlushOk;   /* set by the note thread: ZwFlushKey is safe from then on */

static VOID q2q_diag_open(VOID)
{
    UNICODE_STRING key = RTL_CONSTANT_STRING(L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\Q2qA660Pnp\\EarlyDiag");
    OBJECT_ATTRIBUTES attributes;
    if (Q2qDiagKey) return;
    if (!Q2qDiagLockInit) { KeInitializeSpinLock(&Q2qDiagLock); Q2qDiagLockInit = TRUE; }
    InitializeObjectAttributes(&attributes, &key, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (!NT_SUCCESS(ZwCreateKey(&Q2qDiagKey, KEY_SET_VALUE, &attributes, 0, NULL, 0, NULL)))
        Q2qDiagKey = NULL;
}

/* one value "log" holding the whole trail as text: the lab reads it with a single
 * ZwQueryValueKey and copies it to lab.out (which survives on this box). */
static ULONG q2q_param_ulong(PCWSTR name, ULONG fallback)
{
    UNICODE_STRING key = RTL_CONSTANT_STRING(L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\Q2qA660Pnp\\Parameters");
    UNICODE_STRING value;
    OBJECT_ATTRIBUTES attributes;
    HANDLE handle = NULL;
    UCHAR buffer[sizeof(KEY_VALUE_PARTIAL_INFORMATION) + sizeof(ULONG)];
    PKEY_VALUE_PARTIAL_INFORMATION info = (PKEY_VALUE_PARTIAL_INFORMATION)buffer;
    ULONG got = 0, out = fallback;
    RtlInitUnicodeString(&value, name);
    InitializeObjectAttributes(&attributes, &key, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (!NT_SUCCESS(ZwOpenKey(&handle, KEY_QUERY_VALUE, &attributes))) return fallback;
    if (NT_SUCCESS(ZwQueryValueKey(handle, &value, KeyValuePartialInformation, info, sizeof(buffer), &got))
            && info->Type == REG_DWORD && info->DataLength == sizeof(ULONG))
        RtlCopyMemory(&out, info->Data, sizeof(out));
    ZwClose(handle);
    return out;
}

static volatile LONG Q2qDiagEnabled = -1;   /* Parameters\Diag, default 1 */
static volatile LONG Q2qTickEnabled = -1;   /* Parameters\Tick, default 1 */

/* r82: plain-file note channel.  The registry blob and the journal folder both
 * turned out to be unreadable in the boot-start config (r80/r81), so every note is
 * also appended to a file that rr.sh pre-creates on NTFS and pulls afterwards:
 *     \SystemRoot\woa-diag\q2q-notes.txt
 * FILE_WRITE_THROUGH + flush per line, so a hard reset still leaves the trail. */
static HANDLE Q2qFileLog;
static volatile LONG Q2qFileLogState = -1;   /* -1 unknown, 0 off, 1 on */

static volatile LONG Q2qRawOpen[2] = { -1, -1 };   /* r86: open status per path form */

/* r86: unconditional, parameter-free breadcrumb.  Two path forms are tried so the
 * result also tells us which alias works for a ZwLoadDriver-loaded image. */
/* r122: the NTFS volume on this box blocks after a handful of appends inside one boot
 * (r117 died on the 21st line, r121 on the 18th, both immediately after a write).  The
 * ESP is FAT32 (no journal, no log file) at /dev/block/sda34, 480 MB free, and TWRP can
 * read it without touching NTFS.  Resolve it once by opening a marker file that only
 * exists on the ESP, then send every raw line there first. */
static volatile LONG Q2qEspVol = -1;      /* -1 unknown, 0 none, else HarddiskVolumeN */
static ULONG q2q_esp_vol(VOID)
{
    LONG cached = Q2qEspVol;
    ULONG n;
    if (cached >= 0) return (ULONG)cached;
    for (n = 1; n <= 12; ++n) {
        WCHAR p[128];
        UNICODE_STRING nm;
        OBJECT_ATTRIBUTES oa;
        IO_STATUS_BLOCK iosb;
        HANDLE h = NULL;
        RtlStringCbPrintfW(p, sizeof(p),
            L"\\??\\GLOBALROOT\\Device\\HarddiskVolume%u\\woa-diag\\espok.txt", n);
        RtlInitUnicodeString(&nm, p);
        InitializeObjectAttributes(&oa, &nm, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
        if (NT_SUCCESS(ZwCreateFile(&h, FILE_READ_DATA | SYNCHRONIZE, &oa, &iosb, NULL, 0,
                FILE_SHARE_READ | FILE_SHARE_WRITE, FILE_OPEN,
                FILE_NON_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0))) {
            ZwClose(h);
            InterlockedExchange(&Q2qEspVol, (LONG)n);
            return n;
        }
    }
    InterlockedExchange(&Q2qEspVol, 0);
    return 0;
}

static VOID q2q_raw_line(const char *line, ULONG len)
{
    static const WCHAR *ntfs[2] = { L"\\SystemRoot\\woa-diag\\q2q-raw.txt",
                                    L"\\??\\C:\\woa-diag\\q2q-raw.txt" };
    WCHAR esp[128];
    ULONG vol = q2q_esp_vol();
    int pass;
    for (pass = 0; pass < 3; ++pass) {
        UNICODE_STRING name;
        OBJECT_ATTRIBUTES oa;
        IO_STATUS_BLOCK iosb;
        LARGE_INTEGER off;
        HANDLE h = NULL;
        PCWSTR path;
        if (pass == 0) {
            if (!vol) continue;
            RtlStringCbPrintfW(esp, sizeof(esp),
                L"\\??\\GLOBALROOT\\Device\\HarddiskVolume%u\\woa-diag\\q2q-raw.txt", vol);
            path = esp;
        } else path = ntfs[pass - 1];
        RtlInitUnicodeString(&name, path);
        InitializeObjectAttributes(&oa, &name, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
        if (!NT_SUCCESS(ZwCreateFile(&h, FILE_APPEND_DATA | SYNCHRONIZE, &oa, &iosb, NULL,
                FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ | FILE_SHARE_WRITE, FILE_OPEN_IF,
                FILE_NON_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0)))
            continue;
        off.HighPart = -1; off.LowPart = FILE_WRITE_TO_END_OF_FILE;
        if (NT_SUCCESS(ZwWriteFile(h, NULL, NULL, NULL, &iosb, (PVOID)line, len, &off, NULL)))
            ZwFlushBuffersFile(h, &iosb);
        ZwClose(h);
        if (pass == 0) return;      /* ESP took it: do not touch NTFS at all */
    }
}

static VOID q2q_rawlog(const char *text, NTSTATUS st)
{
    char line[96];
    RtlStringCbPrintfA(line, sizeof(line), "%s=%08X t=%u\r\n", text, (ULONG)st,
                       (ULONG)(KeQueryInterruptTime() / 10000ULL));
    q2q_raw_line(line, (ULONG)strlen(line));
}

/* r98b: same channel, keeps the 64-bit value (name, status and value all visible). */
static VOID q2q_rawval(const char *text, NTSTATUS st, ULONGLONG v)
{
    char line[128];
    RtlStringCbPrintfA(line, sizeof(line), "%s=S%08X V%08X_%08X t=%u\r\n", text,
                       (ULONG)st, (ULONG)(v >> 32), (ULONG)v,
                       (ULONG)(KeQueryInterruptTime() / 10000ULL));
    q2q_raw_line(line, (ULONG)strlen(line));
}

static VOID q2q_filelog(const char *line)
{
    IO_STATUS_BLOCK iosb;
    UNICODE_STRING name;
    OBJECT_ATTRIBUTES attributes;
    LARGE_INTEGER offset;
    size_t n = 0;
    if (Q2qFileLogState < 0)
        InterlockedExchange(&Q2qFileLogState, (LONG)q2q_param_ulong(L"FileLog", 0));
    if (!Q2qFileLogState) return;
    if (!Q2qFileLog) {
        RtlInitUnicodeString(&name, L"\\SystemRoot\\woa-diag\\q2q-notes.txt");
        InitializeObjectAttributes(&attributes, &name, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
        if (!NT_SUCCESS(ZwCreateFile(&Q2qFileLog, FILE_APPEND_DATA | SYNCHRONIZE, &attributes, &iosb, NULL,
                FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ | FILE_SHARE_WRITE, FILE_OPEN_IF,
                FILE_NON_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT | FILE_WRITE_THROUGH, NULL, 0))) {
            Q2qFileLog = NULL;
            return;
        }
    }
    if (!NT_SUCCESS(RtlStringCbLengthA(line, 256, &n)) || n == 0) return;
    offset.HighPart = -1;
    offset.LowPart = FILE_WRITE_TO_END_OF_FILE;
    if (NT_SUCCESS(ZwWriteFile(Q2qFileLog, NULL, NULL, NULL, &iosb, (PVOID)line, (ULONG)n, &offset, NULL)))
        ZwFlushBuffersFile(Q2qFileLog, &iosb);
}

static VOID q2q_diag_value(PCWSTR step, NTSTATUS status, ULONGLONG up)
{
    UNICODE_STRING val = RTL_CONSTANT_STRING(L"log");
    char name[40], line[96];
    KIRQL irql;
    LONG used;
    ULONG i;
    if (Q2qDiagEnabled < 0) InterlockedExchange(&Q2qDiagEnabled, (LONG)q2q_param_ulong(L"Diag", 1));
    if (!Q2qDiagEnabled) return;
    q2q_diag_open();
    if (!Q2qDiagKey || !Q2qDiagLockInit) return;
    for (i = 0; step && step[i] && i + 1 < sizeof(name); ++i) name[i] = (char)step[i];
    name[i] = 0;
    RtlStringCbPrintfA(line, sizeof(line), "%s=%08X t=%u\r\n", name, (ULONG)status, (ULONG)up);
    KeAcquireSpinLock(&Q2qDiagLock, &irql);
    used = Q2qDiagUsed;
    if (used < (LONG)sizeof(Q2qDiagBlob) - 100) {
        size_t n = 0;
        RtlStringCbLengthA(line, sizeof(line), &n);
        RtlCopyMemory(Q2qDiagBlob + used, line, n);
        InterlockedExchange(&Q2qDiagUsed, used + (LONG)n);
    }
    KeReleaseSpinLock(&Q2qDiagLock, irql);
    if (KeGetCurrentIrql() == PASSIVE_LEVEL && !Q2qInPnp) {
        ZwSetValueKey(Q2qDiagKey, &val, 0, REG_BINARY, Q2qDiagBlob, (ULONG)Q2qDiagUsed);
    }
}

static VOID q2q_early_note(PCWSTR step, NTSTATUS status)
{
    /* r42/r48: DriverEntry of a Start=0 driver runs before the volume is mounted, and
     * writing our own file from a thread wedged this box (r48).  Notes are therefore
     * buffered only, and the system thread replays them through the JOURNAL
     * (\SystemRoot\System32\LogFiles\Q2qGpu\entry.jsonl), which is the one channel
     * that has survived every crash so far. */
    char line[28];
    char fline[64];
    ULONG i;
    LONG slot;
    for (i = 0; step && step[i] && i < sizeof(line) - 1; ++i) line[i] = (char)step[i];
    line[i] = 0;
    if (KeGetCurrentIrql() == PASSIVE_LEVEL) {
        if (Q2qQuiet < 0) InterlockedExchange(&Q2qQuiet, (LONG)q2q_param_ulong(L"Quiet", 0));
        if (!Q2qInPnp && !Q2qQuiet) q2q_rawlog(line, status);   /* r119/r124: never from inside PnP, and not at all when Quiet */
    }
    slot = InterlockedIncrement(&Q2qNoteCount) - 1;
    if (slot >= 0 && slot < Q2Q_NOTE_MAX) {
        ULONG k;
        for (k = 0; k < sizeof(Q2qNotes[0].s); ++k) Q2qNotes[slot].s[k] = 0;
        for (k = 0; k + 1 < sizeof(Q2qNotes[0].s) && line[k]; ++k) Q2qNotes[slot].s[k] = line[k];
        Q2qNotes[slot].status = (LONG)status;
        Q2qNotes[slot].up = KeQueryInterruptTime() / 10000ULL;
        q2q_diag_value(step, status, Q2qNotes[slot].up);
    }
}

static VOID q2q_note_flush(VOID)
{
    LONG n, f, i;
    if (Q2qInPnp) return;                 /* r119: only from our own thread */
    if (!Journal) return;                 /* r123: no journal => keep buffering, do not hammer the FS */
    n = Q2qNoteCount; f = Q2qNoteFlushed;
    for (i = f; i < n && i < Q2Q_NOTE_MAX; ++i)
        trace_val(Q2qNotes[i].s, (NTSTATUS)Q2qNotes[i].status, Q2qNotes[i].up);
    if (i > f) InterlockedExchange(&Q2qNoteFlushed, i);
}

/* r80: BOOT-START hardware probe (see odin-bringup-log.md §80).
 * The PnP path (Start=3 + dxgkrnl registration) resets this SoC ~1 s after the
 * device is handed to us, so hardware work moves into the boot-start driver's own
 * thread: at t=20 s read only the *whitelisted* GPU_CC window (0x03D91000/0x1000,
 * i.e. GPU_CC +0x1000 upward).  0x03D90000 itself hard-resets the SoC (r28).
 * Every value is a note, so it lands in the EarlyDiag blob and wd.cmd dumps it. */
/* r95: power GX *before* the adapter start.
 * The Adreno driver we ported (q2q / Fold3 heritage) deliberately never writes a GDSCR
 * ("No CPU write of ... any GDSCR", q2q_a660_gpu_cp_wddm136port_h4r6cv2.c:179): on the Fold3
 * the UEFI leaves the GPU domain powered, so its first GPU register access is legal.  Here the
 * port does not, GX is collapsed (GDSCR 0x00222001, r87/r88) and whoever touches RBBM first
 * resets the SoC (r28/r29, and every PnP start since).  r92 proved the fix works from Windows:
 * clear SW_COLLAPSE (bit0) of GPU_GX_GDSCR, wait, PWR_ON (bit31) reads back 1.
 * Called from DriverEntry, i.e. before DxgkInitialize and before DxgkDdiStartDevice. */
static VOID q2q_gx_on_early(VOID)
{
    PHYSICAL_ADDRESS pa;
    PUCHAR va;
    ULONG gx, post;
    pa.QuadPart = 0x03D91000LL;                  /* GPU_CC + 0x1000 (whitelisted window) */
    va = (PUCHAR)MmMapIoSpaceEx(pa, 0x1000, PAGE_READWRITE | PAGE_NOCACHE);
    if (!va) { q2q_rawlog("gx_map_fail", STATUS_UNSUCCESSFUL); return; }
    gx = READ_REGISTER_ULONG((PULONG)(va + 0x0C));       /* GPU_GX_GDSCR */
    q2q_rawlog("gx_pre", (NTSTATUS)gx);
    if ((gx & 1UL) == 0 && (gx & 0x80000000UL) != 0) {
        q2q_rawlog("gx_already_on", (NTSTATUS)gx);
        MmUnmapIoSpace(va, 0x1000);
        return;
    }
    WRITE_REGISTER_ULONG((PULONG)(va + 0x0C), gx & ~1UL);
    {
        LARGE_INTEGER w; w.QuadPart = -20000LL;  /* 2 ms */
        KeDelayExecutionThread(KernelMode, FALSE, &w);
    }
    post = READ_REGISTER_ULONG((PULONG)(va + 0x0C));
    q2q_rawlog("gx_post", (NTSTATUS)post);
    MmUnmapIoSpace(va, 0x1000);
}

/* r100: bring the GPU CX domain up the way the SM8250 clock driver does it.
 * Offsets from drivers/clk/qcom/gcc-sm8250.c and gpucc-sm8250.c:
 *   GCC     0x71004 bit0  gcc_gpu_cfg_ahb_clk   (CBCR: bit0 enable, bit31 = CLK_OFF)
 *   GPU_CC  0x1078 bit0  gpu_cc_ahb_clk
 *   GPU_CC  0x1088 bit0  gpu_cc_cx_apb_clk
 *   GPU_CC  0x108c bit0  gpu_cc_cx_snoc_dvm_clk
 *   GPU_CC  0x1098 bit0  gpu_cc_cx_gmu_clk
 *   GPU_CC  0x106c       gpu_cx_gdsc (bit0 SW_COLLAPSE, bit31 PWR_ON, +0x1540 gds_hw_ctrl)
 * The Fold3 driver's live_power() gate wants CX PWR_ON=1, ahb CLK_OFF=0, cx_gmu CLK_OFF=0. */
/* r102: CX bring-up, step-gated, with the *correct* GPU_CC window.
 *
 * 笔误 fixed here: rounds up to r101 mapped 0x03D91000/0x1000 but used offsets
 * 0x106c/0x1078/0x1088/0x108c/0x1098/0x1540 relative to that base, i.e. touched
 * 0x03D9206C..0x03D92540 which lie OUTSIDE the 0x1000 mapping -> wild VA access ->
 * whole-kernel freeze exactly where r101 stopped (right after cx_gcc_ahb_post).
 * GPU_CC really is 0x03D90000/0x9000 (the ACPI _CRS window, and the same base the
 * real miniport matcher expects), so map the full 0x9000 and use absolute offsets.
 * Offsets < 0x1000 are never touched.
 *
 * Order follows Linux (gpucc-sm8250): GDSC on first, then its child CBCRs.
 * CxStep: 1 = GCC GPU_CFG_AHB only, 2 = +GDSCR/status reads,
 *         3 = +CX GDSC un-collapse, 4 (default) = +CX clock CBCRs.
 */
static VOID q2q_cx_on(VOID)
{
    PHYSICAL_ADDRESS pa;
    PUCHAR gcc, cc;
    ULONG v, i, step;
    LARGE_INTEGER w;
    step = q2q_param_ulong(L"CxStep", 4);
    pa.QuadPart = 0x00100000LL;
    gcc = (PUCHAR)MmMapIoSpaceEx(pa, 0x80000, PAGE_READWRITE | PAGE_NOCACHE);
    pa.QuadPart = 0x03D90000LL;                  /* full GPU_CC window from _CRS */
    cc = (PUCHAR)MmMapIoSpaceEx(pa, 0x9000, PAGE_READWRITE | PAGE_NOCACHE);
    if (!gcc || !cc) {
        q2q_rawlog("cx_map_fail", STATUS_UNSUCCESSFUL);
        if (gcc) MmUnmapIoSpace(gcc, 0x80000);
        if (cc) MmUnmapIoSpace(cc, 0x9000);
        return;
    }
    q2q_rawval("cx_step", 0, step);

    /* --- S1: GCC 0x71004 gcc_gpu_cfg_ahb_clk (always-on CBCR) --- */
    q2q_rawval("cx1_pre", 0x71004, READ_REGISTER_ULONG((PULONG)(gcc + 0x71004)));
    v = READ_REGISTER_ULONG((PULONG)(gcc + 0x71004));
    if (!(v & 1UL)) WRITE_REGISTER_ULONG((PULONG)(gcc + 0x71004), v | 1UL);
    w.QuadPart = -1000LL;
    for (i = 0; i < 20; ++i) {
        if ((READ_REGISTER_ULONG((PULONG)(gcc + 0x71004)) & 0x80000000UL) == 0) break;
        KeDelayExecutionThread(KernelMode, FALSE, &w);
    }
    q2q_rawval("cx1_post", 0x71004, READ_REGISTER_ULONG((PULONG)(gcc + 0x71004)));
    if (step < 2) goto cx_done;

    /* --- S2: GPU_CC GDSC status only (control regs live in page 1 of GPU_CC) --- */
    q2q_rawval("cx2_1000", 0x1000, READ_REGISTER_ULONG((PULONG)(cc + 0x1000)));
    q2q_rawval("cx2_1004", 0x1004, READ_REGISTER_ULONG((PULONG)(cc + 0x1004)));
    q2q_rawval("cx2_1008", 0x1008, READ_REGISTER_ULONG((PULONG)(cc + 0x1008)));
    q2q_rawval("cx2_100c", 0x100c, READ_REGISTER_ULONG((PULONG)(cc + 0x100c)));
    q2q_rawval("cx2_106c_pre", 0x106c, READ_REGISTER_ULONG((PULONG)(cc + 0x106c)));
    q2q_rawval("cx2_1508", 0x1508, READ_REGISTER_ULONG((PULONG)(cc + 0x1508)));
    q2q_rawval("cx2_1540", 0x1540, READ_REGISTER_ULONG((PULONG)(cc + 0x1540)));
    if (step < 3) goto cx_done;

    /* --- S3: CX GDSC un-collapse (0x106c bit0 SW_COLLAPSE, bit31 PWR_ON) --- */
    v = READ_REGISTER_ULONG((PULONG)(cc + 0x106c));
    if (v & 1UL) WRITE_REGISTER_ULONG((PULONG)(cc + 0x106c), v & ~1UL);
    q2q_rawval("cx3_wrote", 0x106c, READ_REGISTER_ULONG((PULONG)(cc + 0x106c)));
    w.QuadPart = -2000LL;
    for (i = 0; i < 10; ++i) {
        KeDelayExecutionThread(KernelMode, FALSE, &w);
        if (READ_REGISTER_ULONG((PULONG)(cc + 0x106c)) & 0x80000000UL) break;
    }
    q2q_rawval("cx3_106c_post", 0x106c, READ_REGISTER_ULONG((PULONG)(cc + 0x106c)));
    if (step < 4) goto cx_done;

    /* --- S4: CX clock CBCRs, only after the CX domain reports PWR_ON --- */
    for (i = 0; i < 4; ++i) {
        ULONG off = (i == 0) ? 0x1078UL : (i == 1) ? 0x1088UL : (i == 2) ? 0x108cUL : 0x1098UL;
        ULONG pre = READ_REGISTER_ULONG((PULONG)(cc + off));
        q2q_rawval((i == 0) ? "cx4_1078_pre" : (i == 1) ? "cx4_1088_pre" :
                   (i == 2) ? "cx4_108c_pre" : "cx4_1098_pre", off, pre);
        if (!(pre & 1UL)) WRITE_REGISTER_ULONG((PULONG)(cc + off), pre | 1UL);
        q2q_rawval((i == 0) ? "cx4_1078_post" : (i == 1) ? "cx4_1088_post" :
                   (i == 2) ? "cx4_108c_post" : "cx4_1098_post", off,
                   READ_REGISTER_ULONG((PULONG)(cc + off)));
    }
    if (step >= 5) {
        /* r105: the remaining GPU_CC branches the vendor ACPI blob names
         * (gpu_cc_gx_gmu 0x1064, gpu_cc_crc_ahb 0x107c, gpu_cc_cxo 0x109c,
         *  gpu_cc_hlos1_vote_gpu_smmu 0x5000, gpu_cc_cxo_aon 0x1004). */
        for (i = 0; i < 5; ++i) {
            ULONG off = (i == 0) ? 0x1064UL : (i == 1) ? 0x107cUL : (i == 2) ? 0x109cUL :
                        (i == 3) ? 0x5000UL : 0x1004UL;
            ULONG pre = READ_REGISTER_ULONG((PULONG)(cc + off));
            q2q_rawval((i == 0) ? "cx5_1064_pre" : (i == 1) ? "cx5_107c_pre" :
                       (i == 2) ? "cx5_109c_pre" : (i == 3) ? "cx5_5000_pre" : "cx5_1004_pre", off, pre);
            if (!(pre & 1UL)) WRITE_REGISTER_ULONG((PULONG)(cc + off), pre | 1UL);
            q2q_rawval((i == 0) ? "cx5_1064_post" : (i == 1) ? "cx5_107c_post" :
                       (i == 2) ? "cx5_109c_post" : (i == 3) ? "cx5_5000_post" : "cx5_1004_post", off,
                       READ_REGISTER_ULONG((PULONG)(cc + off)));
        }
    }
    q2q_rawval("cx4_100c_final", 0x100c, READ_REGISTER_ULONG((PULONG)(cc + 0x100c)));
    q2q_rawval("cx4_106c_final", 0x106c, READ_REGISTER_ULONG((PULONG)(cc + 0x106c)));

cx_done:
    MmUnmapIoSpace(cc, 0x9000);
    MmUnmapIoSpace(gcc, 0x80000);
    q2q_rawlog("cx_done", STATUS_SUCCESS);
}

static VOID q2q_probe_cc(VOID)
{
    PHYSICAL_ADDRESS pa;
    PUCHAR va;
    ULONG base, gx;
    ULONG probe = q2q_param_ulong(L"Probe", 0);
    pa.QuadPart = 0x03D91000LL;              /* GPU_CC + 0x1000 (whitelisted window) */
    va = (PUCHAR)MmMapIoSpaceEx(pa, 0x1000, PAGE_READWRITE | PAGE_NOCACHE);
    if (!va) { q2q_early_note(L"pr_map_fail", STATUS_UNSUCCESSFUL); return; }
    q2q_early_note(L"pr_map_ok", STATUS_SUCCESS);
    base = READ_REGISTER_ULONG((PULONG)(va + 0x00));
    q2q_early_note(L"pr_cc1000", (NTSTATUS)base);
    q2q_early_note(L"pr_cxgdscr", (NTSTATUS)READ_REGISTER_ULONG((PULONG)(va + 0x04)));
    q2q_early_note(L"pr_cc1008", (NTSTATUS)READ_REGISTER_ULONG((PULONG)(va + 0x08)));
    gx = READ_REGISTER_ULONG((PULONG)(va + 0x0C));
    q2q_early_note(L"pr_gxgdscr", (NTSTATUS)gx);
    q2q_early_note(L"pr_cc1010", (NTSTATUS)READ_REGISTER_ULONG((PULONG)(va + 0x10)));
    q2q_early_note(L"pr_clampio", (NTSTATUS)READ_REGISTER_ULONG((PULONG)(va + 0x14)));
    if (probe >= 3) {
        /* r88: try to un-collapse GX: clear SW_COLLAPSE (bit0) of GPU_GX_GDSCR. */
        q2q_early_note(L"pr_gx_on_pre", (NTSTATUS)gx);
        WRITE_REGISTER_ULONG((PULONG)(va + 0x0C), gx & ~1UL);
        {
            LARGE_INTEGER w; w.QuadPart = -10000LL;   /* 1 ms */
            KeDelayExecutionThread(KernelMode, FALSE, &w);
        }
        gx = READ_REGISTER_ULONG((PULONG)(va + 0x0C));
        q2q_early_note(L"pr_gx_on_post", (NTSTATUS)gx);
        /* r91: only touch the GPU core window if GX reports powered (bit31 PWR_ON).
         * Reading 0x03D00000 while GX is collapsed is what reset the SoC in r28/r29. */
        if (gx & 0x80000000UL) {
            PHYSICAL_ADDRESS rbbm_pa;
            PUCHAR rbbm;
            rbbm_pa.QuadPart = 0x03D00000LL;
            rbbm = (PUCHAR)MmMapIoSpaceEx(rbbm_pa, 0x1000, PAGE_READWRITE | PAGE_NOCACHE);
            if (rbbm) {
                q2q_early_note(L"pr_rbbm_id", (NTSTATUS)READ_REGISTER_ULONG((PULONG)(rbbm + 0x00)));
                q2q_early_note(L"pr_rbbm_04", (NTSTATUS)READ_REGISTER_ULONG((PULONG)(rbbm + 0x04)));
                q2q_early_note(L"pr_rbbm_08", (NTSTATUS)READ_REGISTER_ULONG((PULONG)(rbbm + 0x08)));
                MmUnmapIoSpace(rbbm, 0x1000);
            } else {
                q2q_early_note(L"pr_rbbm_mapfail", STATUS_UNSUCCESSFUL);
            }
        } else {
            q2q_early_note(L"pr_rbbm_skip", (NTSTATUS)gx);
        }
    }
    MmUnmapIoSpace(va, 0x1000);
    q2q_early_note(L"pr_unmap", STATUS_SUCCESS);
}

static volatile LONG Q2qRebooted;
static LONG Q2qPrimerOnly;

/* r111: module census from the primer.  Answers "did qcdxkm8350 load at all?" without
 * needing dxgkrnl, a service, or a debugger: ZwQuerySystemInformation(SystemModuleInformation)
 * -> one q2q_rawval line per module (name=size, value=image base). */
typedef struct {
    HANDLE Section; PVOID MappedBase; PVOID ImageBase; ULONG ImageSize; ULONG Flags;
    USHORT LoadOrderIndex; USHORT InitOrderIndex; USHORT LoadCount; USHORT OffsetToFileName;
    UCHAR FullPathName[256];
} Q2Q_MOD_ENTRY;
typedef struct { ULONG Count; Q2Q_MOD_ENTRY Modules[1]; } Q2Q_MODS;
NTSYSAPI NTSTATUS NTAPI ZwQuerySystemInformation(ULONG cls, PVOID buf, ULONG len, PULONG ret);
/* not in the linkable import set: resolve via MmGetSystemRoutineAddress */
typedef NTSTATUS (NTAPI *Q2Q_LOAD_IMAGE)(PUNICODE_STRING, PUNICODE_STRING, PUNICODE_STRING, ULONG, PVOID *, PVOID *);
typedef VOID (NTAPI *Q2Q_UNLOAD_IMAGE)(PVOID);

/* r113: does the vendor image even map?  MmLoadSystemImage maps + relocates but never runs
 * DriverEntry, so this is a side-effect-free answer to "why does qcdx never appear in the
 * module list": the NTSTATUS names the exact reason (0xC0000428 bad hash, 0xC0000139 missing
 * import, 0xC000007B bad image, 0xC0000365 image init failed, ...). */
static VOID q2q_image_probe(const char *tag, PCWSTR path)
{
    UNICODE_STRING nm, fn;
    PVOID base = NULL, handle = NULL;
    NTSTATUS st;
    Q2Q_LOAD_IMAGE load;
    Q2Q_UNLOAD_IMAGE unload;
    RtlInitUnicodeString(&fn, L"MmLoadSystemImage");
    load = (Q2Q_LOAD_IMAGE)MmGetSystemRoutineAddress(&fn);
    RtlInitUnicodeString(&fn, L"MmUnloadSystemImage");
    unload = (Q2Q_UNLOAD_IMAGE)MmGetSystemRoutineAddress(&fn);
    if (!load) { q2q_rawval(tag, STATUS_PROCEDURE_NOT_FOUND, 0); return; }
    RtlInitUnicodeString(&nm, path);
    st = load(&nm, NULL, NULL, 0, &base, &handle);
    q2q_rawval(tag, st, (ULONGLONG)(ULONG_PTR)base);
    if (NT_SUCCESS(st) && handle && unload) unload(handle);
}

static VOID q2q_module_dump(VOID)
{
    ULONG need = 0;
    Q2Q_MODS *mods;
    ULONG i;
    NTSTATUS status;
    status = ZwQuerySystemInformation(11 /*SystemModuleInformation*/, NULL, 0, &need);
    if (need == 0 || need > (64UL << 20)) {
        q2q_rawval("mod_dump_need", status, need);
        return;
    }
    mods = ExAllocatePool2(POOL_FLAG_NON_PAGED, need + 0x2000, 'p66Q');
    if (!mods) { q2q_rawval("mod_dump_nomem", STATUS_INSUFFICIENT_RESOURCES, need); return; }
    status = ZwQuerySystemInformation(11, mods, need + 0x2000, &need);
    q2q_rawval("mod_count", status, mods->Count);
    if (NT_SUCCESS(status)) {
        ULONG n = mods->Count;
        if (n > 400) n = 400;
        for (i = 0; i < n; ++i) {
            Q2Q_MOD_ENTRY *m = &mods->Modules[i];
            const char *nm = (const char *)&m->FullPathName[m->OffsetToFileName];
            if (m->OffsetToFileName < sizeof(m->FullPathName))
                trace_val(nm, (NTSTATUS)m->ImageSize, (ULONGLONG)(ULONG_PTR)m->ImageBase);
        }
    }
    ExFreePoolWithTag(mods, 'p66Q');
    q2q_rawval("mod_dump_done", status, i);
}

/* r106: own deadman.  The odinlab driver is our usual "return to TWRP" brake, but it
 * depends on the lab service + lab.txt being readable; when that fails a round leaves
 * the phone sitting in Windows with no way back.  The miniport is loaded in every
 * round, so it reboots the box itself after Parameters\RebootAtSec seconds. */
static VOID q2q_deadman_tick(ULONG k)
{
    typedef NTSTATUS (NTAPI *Q2Q_SHUTDOWN)(ULONG);
    UNICODE_STRING nm;
    Q2Q_SHUTDOWN f;
    ULONG at;
    if (Q2qRebooted) return;
    at = q2q_param_ulong(L"RebootAtSec", 0);
    if (!at || k < at) return;
    InterlockedExchange(&Q2qRebooted, 1);
    q2q_rawlog("deadman_reboot", STATUS_SUCCESS);
    RtlInitUnicodeString(&nm, L"ZwShutdownSystem");
    f = (Q2Q_SHUTDOWN)MmGetSystemRoutineAddress(&nm);
    if (f) f(1);
}

static VOID q2q_init_thread(PVOID context)
{
    LARGE_INTEGER delay;
    NTSTATUS status = STATUS_UNSUCCESSFUL;
    int k;
    ULONG mod_at, img_at;
    UNREFERENCED_PARAMETER(context);
    mod_at = q2q_param_ulong(L"ModDumpAt", 0);
    img_at = q2q_param_ulong(L"ImgLoadAt", 0);
    for (k = 1; k <= 120 && !Q2qStopping; ++k) {
        delay.QuadPart = -10000000LL;                 /* 1 s */
        KeDelayExecutionThread(KernelMode, FALSE, &delay);
        q2q_note_flush();                             /* r119: replay buffered PnP notes from here */
        if (Journal) {                                /* r66: PnP-loaded (Start=3) => FS is up, heartbeat every second */
            q2q_note_flush();
            trace("tick", k);
        } else if (k >= 1) {                           /* no journal => tick into the EarlyDiag blob */
            if (Q2qTickEnabled < 0) InterlockedExchange(&Q2qTickEnabled, (LONG)q2q_param_ulong(L"Tick", 1));
            if (Q2qTickEnabled) q2q_early_note(L"tick", (NTSTATUS)k);
        }
        if (!Journal && k >= 10) q2q_note_flush();     /* no file-system touch before t ~ 10 s (r48 wedged there) */
        if (k == 20 && q2q_param_ulong(L"Probe", 0) >= 1) {
            q2q_early_note(L"pr_start", STATUS_SUCCESS);
            q2q_probe_cc();
        }
        q2q_deadman_tick((ULONG)k);
        if (mod_at && (ULONG)k >= mod_at && (ULONG)k <= mod_at + 16)
            q2q_module_dump();
        if (img_at && (ULONG)k == img_at) {
            q2q_image_probe("img_qcdx_diag", L"\\SystemRoot\\System32\\drivers\\qcdxkm8350.diag.sys");
            q2q_image_probe("img_qcdx_orig", L"\\SystemRoot\\System32\\drivers\\qcdxkm8350.sys");
            q2q_image_probe("img_odinlab", L"\\SystemRoot\\System32\\drivers\\odinlab.sys");
        }
        if (Q2qPrimerOnly) continue;
        if (Q2qInitDone || Q2qStopping) continue;
        if (k == 10 || k == 20 || k == 40 || k == 70) {
            status = DxgkInitialize(Q2qDriverObject, &Q2qRegistryPath, &Q2qInitData);
            q2q_early_note(L"dxgk_late", status);
            q2q_note_flush();
            trace("dxgk_initialize_late", status);
            if (NT_SUCCESS(status)) InterlockedExchange(&Q2qInitDone, 1);
        }
    }
    PsTerminateSystemThread(STATUS_SUCCESS);
}

static VOID q2q_init_start(VOID)
{
    if (NT_SUCCESS(PsCreateSystemThread(&Q2qInitThread, THREAD_ALL_ACCESS, NULL, NULL, NULL,
            q2q_init_thread, NULL)))
        { /* handle kept for unload(); closed there */ }
    else Q2qInitThread = NULL;
}

/* early start crash guard (q2q_wddm_early_edits): every DriverEntry counts one attempt in
 * <service>\Parameters\EarlyAttempts; the Q2qGpuBaseline service resets it after the device ran stable.
 * ODIN diagnostic build: the threshold is 200 and nothing is flushed (ZwFlushKey at boot deadlocked). */
static NTSTATUS q2q_early_attempt_gate(PUNICODE_STRING path)
{
    OBJECT_ATTRIBUTES attributes;
    HANDLE service = NULL, key = NULL;
    NTSTATUS status;
    UNICODE_STRING sub = RTL_CONSTANT_STRING(L"Parameters"), value = RTL_CONSTANT_STRING(L"EarlyAttempts");
    UCHAR buffer[sizeof(KEY_VALUE_PARTIAL_INFORMATION) + sizeof(ULONG)];
    PKEY_VALUE_PARTIAL_INFORMATION info = (PKEY_VALUE_PARTIAL_INFORMATION)buffer;
    ULONG got = 0, n = 0;
    InitializeObjectAttributes(&attributes, path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    status = ZwOpenKey(&service, KEY_READ | KEY_CREATE_SUB_KEY, &attributes);
    q2q_early_note(L"gate_open", status);
    if (!NT_SUCCESS(status)) return status;
    InitializeObjectAttributes(&attributes, &sub, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, service, NULL);
    status = ZwCreateKey(&key, KEY_QUERY_VALUE | KEY_SET_VALUE, &attributes, 0, NULL, REG_OPTION_NON_VOLATILE, NULL);
    ZwClose(service);
    q2q_early_note(L"gate_params", status);
    if (!NT_SUCCESS(status)) return status;
    if (NT_SUCCESS(ZwQueryValueKey(key, &value, KeyValuePartialInformation, info, sizeof(buffer), &got))
            && info->Type == REG_DWORD && info->DataLength == sizeof(ULONG))
        RtlCopyMemory(&n, info->Data, sizeof(n));
    q2q_early_note(L"gate_count", (NTSTATUS)n);
    if (n >= 200) { ZwClose(key); return STATUS_DEVICE_CONFIGURATION_ERROR; }
    n++;
    status = ZwSetValueKey(key, &value, 0, REG_DWORD, &n, sizeof(n));
    q2q_early_note(L"gate_set", status);
    ZwClose(key);
    return status;
}

static DXGKDDI_ADD_DEVICE add_device;
static DXGKDDI_START_DEVICE start_device;
static DXGKDDI_STOP_DEVICE stop_device;
static DXGKDDI_REMOVE_DEVICE remove_device;
static DXGKDDI_INTERRUPT_ROUTINE interrupt_routine;
static DXGKDDI_DPC_ROUTINE dpc_routine;
static DXGKDDI_UNLOAD unload;
static DXGKDDI_QUERYADAPTERINFO query_adapter_info;
static DXGKDDI_ESCAPE escape;
static DXGKDDI_DISPATCH_IO_REQUEST dispatch_io_request;
static DXGKDDI_QUERY_CHILD_RELATIONS query_child_relations;
static DXGKDDI_QUERY_CHILD_STATUS query_child_status;
static DXGKDDI_QUERY_DEVICE_DESCRIPTOR query_device_descriptor;
static DXGKDDI_SET_POWER_STATE set_power_state;
static DXGKDDI_RESET_DEVICE reset_device;

C_ASSERT(FIELD_OFFSET(DRIVER_INITIALIZATION_DATA, DxgkDdiDispatchIoRequest) == 40);
C_ASSERT(FIELD_OFFSET(DRIVER_INITIALIZATION_DATA, DxgkDdiQueryChildRelations) == 64);
C_ASSERT(FIELD_OFFSET(DRIVER_INITIALIZATION_DATA, DxgkDdiQueryChildStatus) == 72);
C_ASSERT(FIELD_OFFSET(DRIVER_INITIALIZATION_DATA, DxgkDdiQueryDeviceDescriptor) == 80);
C_ASSERT(FIELD_OFFSET(DRIVER_INITIALIZATION_DATA, DxgkDdiSetPowerState) == 88);
C_ASSERT(FIELD_OFFSET(DRIVER_INITIALIZATION_DATA, DxgkDdiResetDevice) == 104);

DRIVER_INITIALIZE DriverEntry;

NTSTATUS DriverEntry(PDRIVER_OBJECT object, PUNICODE_STRING path)
{
    NTSTATUS status;
    q2q_rawlog("de_first", STATUS_SUCCESS);          /* r86: before anything else */
    if (!object || !path)
        return STATUS_INVALID_PARAMETER;
    q2q_rawlog("de_path_ok", STATUS_SUCCESS);
    /* r105: optional delay so the primer runs after the volume is mounted and every
     * log line lands on disk (boot-start loads at ~2 s lose the whole trail). */
    {
        ULONG pd = q2q_param_ulong(L"PrimeDelayMs", 0);
        if (pd) {
            LARGE_INTEGER w;
            q2q_rawlog("primer_delay", (NTSTATUS)pd);
            w.QuadPart = -(LONGLONG)pd * 10000LL;
            KeDelayExecutionThread(KernelMode, FALSE, &w);
            q2q_rawlog("primer_delay_done", STATUS_SUCCESS);
        }
    }
    q2q_early_note(L"de_enter", STATUS_SUCCESS);
    status = q2q_early_attempt_gate(path);  /* early start crash guard */
    q2q_early_note(L"gate", status);
    if (status == STATUS_DEVICE_CONFIGURATION_ERROR)  /* wddm114: only the guard's refusal blocks */
        return status;
    /* r95: bring GX up before anything (dxgkrnl, our own start_device, or a bus master) can
     * read a GPU register with the domain collapsed.  Gated so it stays a single variable. */
    if (q2q_param_ulong(L"GxOn", 0) >= 1) q2q_gx_on_early();
    if (q2q_param_ulong(L"CxOn", 0) >= 1) q2q_cx_on();
    /* r103: PrimerOnly = pure GPU power primer.  Load it as a boot-start service with
     * GxOn=1 and it powers the GX domain from Windows, then returns without ever
     * calling DxgkInitialize, so the *factory* QCDX keeps the display devnode. */
    if (q2q_param_ulong(L"PrimerOnly", 0) >= 1) {
        HANDLE h = NULL;
        InterlockedExchange(&Q2qPrimerOnly, 1);
        q2q_rawlog("primer_stop", STATUS_SUCCESS);
        if (NT_SUCCESS(PsCreateSystemThread(&h, THREAD_ALL_ACCESS, NULL, NULL, NULL,
                q2q_init_thread, NULL)))
            ZwClose(h);
        return STATUS_SUCCESS;
    }
    status = open_journal();
    q2q_early_note(L"journal", status);
    if (!NT_SUCCESS(status)) {  /* wddm114: continue, journal deferred to the first later trace */
        Q2qJournalDeferred = TRUE;
        status = STATUS_SUCCESS;
    }
    status = trace("driver_entry_pnp_gpu_bo_active", STATUS_SUCCESS);
    q2q_early_note(L"trace", status);
    if (!NT_SUCCESS(status)) {
        close_journal();
        return status;
    }
#ifdef ODIN_LOADTEST
    /* image/load-path test build: prove the module maps + DriverEntry runs, touch no hardware */
    q2q_early_note(L"loadtest_stop", STATUS_SUCCESS);
    close_journal();
    return STATUS_SUCCESS;
#endif
    Q2qInitData.Version = DXGKDDI_INTERFACE_VERSION_WDDM2_0;
    Q2qInitData.DxgkDdiAddDevice = add_device;
    Q2qInitData.DxgkDdiStartDevice = start_device;
    Q2qInitData.DxgkDdiStopDevice = stop_device;
    Q2qInitData.DxgkDdiRemoveDevice = remove_device;
    Q2qInitData.DxgkDdiInterruptRoutine = interrupt_routine;
    Q2qInitData.DxgkDdiDpcRoutine = dpc_routine;
    Q2qInitData.DxgkDdiUnload = unload;
    Q2qInitData.DxgkDdiQueryAdapterInfo = query_adapter_info;
    Q2qInitData.DxgkDdiEscape = escape;
    Q2qInitData.DxgkDdiDispatchIoRequest = dispatch_io_request;
    Q2qInitData.DxgkDdiQueryChildRelations = query_child_relations;
    Q2qInitData.DxgkDdiQueryChildStatus = query_child_status;
    Q2qInitData.DxgkDdiQueryDeviceDescriptor = query_device_descriptor;
    Q2qInitData.DxgkDdiSetPowerState = set_power_state;
    Q2qInitData.DxgkDdiResetDevice = reset_device;
    q2q_wddm_fill(&Q2qInitData);
    Q2qDriverObject = object;
    {
        USHORT bytes = path->Length;
        if (bytes > sizeof(Q2qPathBuf) - sizeof(WCHAR)) bytes = sizeof(Q2qPathBuf) - sizeof(WCHAR);
        RtlCopyMemory(Q2qPathBuf, path->Buffer, bytes);
        Q2qPathBuf[bytes / sizeof(WCHAR)] = 0;
        Q2qRegistryPath.Buffer = Q2qPathBuf;
        Q2qRegistryPath.Length = Q2qRegistryPath.MaximumLength = bytes;
    }
    /* PnP demand-start (Start=3) runs DriverEntry with dxgkrnl already initialised, so try
     * to register inline first; the system thread stays as the fallback for boot-phase
     * loads (Start=0, where dxgkrnl's port init has not run yet) and as the note flusher. */
    trace("dxgk_inline_pre", STATUS_SUCCESS);
    q2q_note_flush();
    q2q_rawlog("dxgk_call", STATUS_SUCCESS);   /* r117: raw-file marker, flush-safe */
    status = DxgkInitialize(object, &Q2qRegistryPath, &Q2qInitData);
    q2q_rawval("dxgk_ret", status, 0);
    q2q_early_note(L"dxgk_inline", status);
    trace("dxgk_inline_post", status);
    q2q_note_flush();
    if (NT_SUCCESS(status)) InterlockedExchange(&Q2qInitDone, 1);
    q2q_init_start();
    q2q_early_note(L"de_deferred", STATUS_SUCCESS);
    q2q_note_flush();
    q2q_rawlog("de_exit", STATUS_SUCCESS);
    return STATUS_SUCCESS;
}

static NTSTATUS dispatch_io_request(const PVOID context, ULONG source, PVIDEO_REQUEST_PACKET request)
{
    UNREFERENCED_PARAMETER(context);
    UNREFERENCED_PARAMETER(source);
    UNREFERENCED_PARAMETER(request);
    return STATUS_NOT_SUPPORTED;
}

static NTSTATUS query_child_relations(const PVOID context, PDXGK_CHILD_DESCRIPTOR relations, ULONG bytes)
{
    NTSTATUS status;
    UNREFERENCED_PARAMETER(context);
    q2q_early_note(L"qcr", STATUS_SUCCESS);          /* r66: PnP reached child enumeration */
    status = q2q_disp_child_relations(relations, bytes);
    q2q_early_note(L"qcr_done", status);
    return status;
}

static NTSTATUS query_child_status(const PVOID context, PDXGK_CHILD_STATUS status, BOOLEAN non_destructive)
{
    UNREFERENCED_PARAMETER(context);
    UNREFERENCED_PARAMETER(non_destructive);
    q2q_early_note(L"qcs", STATUS_SUCCESS);
    return q2q_disp_child_status(status);
}

static NTSTATUS query_device_descriptor(const PVOID context, ULONG child, PDXGK_DEVICE_DESCRIPTOR descriptor)
{
    UNREFERENCED_PARAMETER(context);
    q2q_early_note(L"qdd", (NTSTATUS)child);
    return q2q_disp_device_descriptor(child, descriptor);
}

static VOID q2q_panel_monitor_power(ULONG uid, DEVICE_POWER_STATE state);

static NTSTATUS set_power_state(const PVOID context, ULONG uid, DEVICE_POWER_STATE state, POWER_ACTION action)
{
    UNREFERENCED_PARAMETER(context);
    q2q_wddm_note(Q2Q_D_SETPOWER, STATUS_SUCCESS,
        ((ULONGLONG)uid << 40) | ((ULONGLONG)(ULONG)action << 32) | (ULONG)state);
    q2q_panel_monitor_power(uid, state);
    UNREFERENCED_PARAMETER(action);
    return STATUS_SUCCESS;
}

static VOID reset_device(const PVOID context)
{
    UNREFERENCED_PARAMETER(context);
}

#include "q2q_gmu_cold_pnp.inc"

static BOOLEAN interrupt_routine(const PVOID context, ULONG message)
{
    UNREFERENCED_PARAMETER(context);
    if (!Q2qIsrArmed) {
        InterlockedIncrement(&Q2qIsrUnarmedCalls);
        return FALSE;
    }
    Q2qIsrMessage = message;
    if (!q2q_gfx_isr_body()) return FALSE;
    q2q_engine_isr();
    return TRUE;
}

static VOID dpc_routine(const PVOID context)
{
    UNREFERENCED_PARAMETER(context);
    q2q_wddm_dpc();
    q2q_engine_dpc();
}

static VOID unload(VOID)
{
    LARGE_INTEGER timeout;
    InterlockedExchange(&Q2qStopping, 1);          /* r47: let the init/note thread leave first */
    if (Q2qInitThread) {
        timeout.QuadPart = -30000000LL;            /* 3 s */
        KeWaitForSingleObject((PVOID)Q2qInitThread, Executive, KernelMode, FALSE, &timeout);
        ZwClose(Q2qInitThread);
        Q2qInitThread = NULL;
    }
    q2q_wddm_stopped("wddm_unload_events_recorded");
    trace("dxgk_ddi_unload", STATUS_SUCCESS);
    close_journal();
}

static NTSTATUS APIENTRY query_adapter_info(const HANDLE context, const DXGKARG_QUERYADAPTERINFO *info)
{
    static volatile LONG seen;
    UNREFERENCED_PARAMETER(context);
    if (InterlockedIncrement(&seen) <= 12 && info)
        q2q_early_note(L"qai", (NTSTATUS)info->Type);  /* r66: first adapter queries, type in status field */
    return q2q_wddm_query_adapter_info(info);
}

static NTSTATUS APIENTRY escape(const HANDLE context, const DXGKARG_ESCAPE *request)
{
    NTSTATUS result = STATUS_SUCCESS;
    UNREFERENCED_PARAMETER(context);
    if (q2q_msm_escape(request, &result)) return result;
    return q2q_engine_escape(request);
}
