/*
 * odinlab -- boot-start script runner for GPU bring-up experiments.  (r68 rebuild 2)
 *
 * Reads a plain-text script from  \SystemRoot\woa-diag\lab.txt, executes it and
 * appends every result to \SystemRoot\woa-diag\lab.out one line at a time
 * (FILE_WRITE_THROUGH + Flush after each command), so a hard reset still leaves
 * behind the exact command that killed the SoC.
 *
 * A dead-man timer reboots the box after ODIN_RETURN_SECS with ZwShutdownSystem,
 * so every round returns to TWRP without a manual power cycle.
 *
 * Commands:  l <text> | t | s <ms> | diag | drvreal | loaddrv | loadd | bye
 */
#include <ntifs.h>
#include <ntstrsafe.h>

#ifndef ODIN_RETURN_SECS
#define ODIN_RETURN_SECS 150
#endif

NTSYSAPI NTSTATUS NTAPI ObReferenceObjectByName(PUNICODE_STRING ObjectName, ULONG Attributes,
    PACCESS_STATE AccessState, ACCESS_MASK DesiredAccess, POBJECT_TYPE ObjectType,
    KPROCESSOR_MODE AccessMode, PVOID ParseContext, PVOID *Object);

typedef NTSTATUS (NTAPI *PODIN_SHUTDOWN)(ULONG);
static PODIN_SHUTDOWN OdinShutdownFn(VOID)
{
    UNICODE_STRING n;
    RtlInitUnicodeString(&n, L"ZwShutdownSystem");
    return (PODIN_SHUTDOWN)MmGetSystemRoutineAddress(&n);
}

static const WCHAR kInPath[]  = L"\\SystemRoot\\woa-diag\\lab.txt";
static const WCHAR kOutPath[] = L"\\SystemRoot\\woa-diag\\lab.out";
static const WCHAR kDrvName[] = L"\\Driver\\Q2qA660Pnp";

static HANDLE  g_Out;
static char    g_OutBuf[8192];
static ULONG   g_OutLen, g_OutFlushed;
static char    g_Script[16384];
static ULONG   g_ScriptLen, g_ScriptPos;
static BOOLEAN g_Bye;

/* ------------------------------------------------------------------ output */

static VOID Flush(VOID)
{
    IO_STATUS_BLOCK iosb;
    if (!g_Out || g_OutFlushed >= g_OutLen) { g_OutFlushed = g_OutLen = 0; return; }
    ZwWriteFile(g_Out, NULL, NULL, NULL, &iosb, g_OutBuf + g_OutFlushed,
                g_OutLen - g_OutFlushed, NULL, NULL);
    ZwFlushBuffersFile(g_Out, &iosb);
    g_OutFlushed = g_OutLen = 0;
}

static VOID Ch(char c)
{
    if (g_OutLen + 1 < sizeof(g_OutBuf)) g_OutBuf[g_OutLen++] = c;
}

static VOID Str(const char *s)
{
    while (s && *s) Ch(*s++);
}

static VOID Hex8(ULONG v)
{
    static const char h[] = "0123456789ABCDEF";
    int i;
    Ch('0'); Ch('x');
    for (i = 28; i >= 0; i -= 4) Ch(h[(v >> i) & 0xF]);
}

static VOID Eol(VOID) { Ch('\r'); Ch('\n'); }

static ULONG ParseDec(const char **pp)
{
    const char *p = *pp;
    ULONG v = 0;
    while (*p >= '0' && *p <= '9') { v = v * 10 + (ULONG)(*p - '0'); ++p; }
    *pp = p;
    return v;
}

/* -------------------------------------------------------------- open files */

static NTSTATUS OpenFile(PHANDLE ph, PCWSTR path, ACCESS_MASK access, ULONG disp, ULONG options)
{
    UNICODE_STRING name;
    OBJECT_ATTRIBUTES oa;
    IO_STATUS_BLOCK iosb;
    RtlInitUnicodeString(&name, path);
    InitializeObjectAttributes(&oa, &name, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    return ZwCreateFile(ph, access | SYNCHRONIZE, &oa, &iosb, NULL, FILE_ATTRIBUTE_NORMAL,
                        FILE_SHARE_READ | FILE_SHARE_WRITE, disp,
                        FILE_NON_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT | options, NULL, 0);
}

/* --------------------------------------------------------------- commands */

extern POBJECT_TYPE IoDriverObjectType;   /* r69 fix: the symbol IS the object type pointer */

static VOID ProbeDriver(VOID)
{
    UNICODE_STRING name;
    PVOID obj = NULL;
    NTSTATUS st;
    RtlInitUnicodeString(&name, kDrvName);
    st = ObReferenceObjectByName(&name, OBJ_CASE_INSENSITIVE, NULL, 0, IoDriverObjectType,
                                 KernelMode, NULL, &obj);
    Str("  drv st="); Hex8((ULONG)st);
    if (NT_SUCCESS(st)) {
        PDRIVER_OBJECT d = (PDRIVER_OBJECT)obj;
        Str(" start="); Hex8((ULONG)(((ULONGLONG)d->DriverStart >> 32) & 0xFFFFFFFF));
        Str("_"); Hex8((ULONG)((ULONGLONG)d->DriverStart & 0xFFFFFFFF));
        Str(" size="); Hex8(d->DriverSize);
        ObDereferenceObject(d);
    }
    Eol();
}

static VOID LoadSvc(PCWSTR svc)
{
    WCHAR path[160];
    UNICODE_STRING s;
    NTSTATUS st;
    RtlStringCbPrintfW(path, sizeof(path), L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\%ws", svc);
    RtlInitUnicodeString(&s, path);
    st = ZwLoadDriver(&s);
    Str("  ZwLoadDriver(svc) = "); Hex8((ULONG)st); Eol();
}

/* the miniport keeps its whole note trail in one REG_BINARY value "log" */
static VOID DumpDiag(VOID)
{
    UNICODE_STRING kp, vn;
    OBJECT_ATTRIBUTES oa;
    HANDLE hk = NULL;
    NTSTATUS st;
    UCHAR buf[3200];
    ULONG got = 0;

    RtlInitUnicodeString(&kp, L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\Q2qA660Pnp\\EarlyDiag");
    InitializeObjectAttributes(&oa, &kp, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    st = ZwOpenKey(&hk, KEY_READ, &oa);
    if (!NT_SUCCESS(st)) { Str("  diag no key "); Hex8((ULONG)st); Eol(); Flush(); return; }
    RtlInitUnicodeString(&vn, L"log");
    st = ZwQueryValueKey(hk, &vn, KeyValuePartialInformation, buf, sizeof(buf), &got);
    Str("  diag "); Hex8((ULONG)st); Eol();
    Flush();
    if (NT_SUCCESS(st)) {
        ULONG len = *(ULONG *)(buf + 8);
        PUCHAR d = buf + 12;
        ULONG k;
        if (len > 2900) len = 2900;
        for (k = 0; k < len; ++k) Ch((char)d[k]);
    }
    Flush();
    ZwClose(hk);
}

static VOID RunLine(char *line)
{
    const char *p = line;
    while (*p == ' ' || *p == '\t') ++p;
    if (!*p) return;
    if (p[0] == 'l' && (p[1] == 0 || p[1] == ' ')) {
        Str(" "); Str(p + 1); Eol();
    } else if (p[0] == 't' && (p[1] == 0 || p[1] == ' ')) {
        Str("  t uptime_s="); Hex8((ULONG)(KeQueryInterruptTime() / 10000000ULL)); Eol();
    } else if (p[0] == 's' && p[1] == ' ') {
        LARGE_INTEGER delay;
        p += 2;
        delay.QuadPart = -(LONGLONG)ParseDec((const char **)&p) * 10000LL;
        Str("  s-enter "); Hex8((ULONG)(-delay.QuadPart / 10000)); Eol(); Flush();
        KeDelayExecutionThread(KernelMode, FALSE, &delay);
        Str("  s-done"); Eol();
    } else if (!_stricmp(p, "diag")) {
        DumpDiag();
    } else if (!_stricmp(p, "drvreal")) {
        ProbeDriver();
    } else if (!_stricmp(p, "loaddrv")) {
        LoadSvc(L"Q2qA660Pnp");
    } else if (!_stricmp(p, "loadd")) {
        LoadSvc(L"OdinMinD");
    } else if (!_stricmp(p, "bye")) {
        Str("  bye"); Eol(); g_Bye = TRUE;
    } else {
        Str("  ?unknown "); Str(p); Eol();
    }
}

/* ------------------------------------------------------------ script + wd */

static VOID LabThread(PVOID ctx)
{
    LARGE_INTEGER delay, t0, now;
    ULONGLONG start_us;
    ULONG i, echo = 0;
    NTSTATUS st;

    UNREFERENCED_PARAMETER(ctx);
    start_us = KeQueryInterruptTime() / 10ULL;   /* monotonic, µs */
    KeQuerySystemTime(&t0);

    /* the volume may still be settling: retry the script for ~10 s */
    for (i = 0; i < 20; ++i) {
        IO_STATUS_BLOCK iosb;
        HANDLE in = NULL;
        st = OpenFile(&in, kInPath, GENERIC_READ, FILE_OPEN,
                      FILE_SEQUENTIAL_ONLY | FILE_SYNCHRONOUS_IO_NONALERT);
        if (NT_SUCCESS(st)) {
            st = ZwReadFile(in, NULL, NULL, NULL, &iosb, g_Script, sizeof(g_Script) - 1, NULL, NULL);
            if (NT_SUCCESS(st)) g_ScriptLen = (ULONG)iosb.Information;
            ZwClose(in);
            break;
        }
        delay.QuadPart = -5000000LL;   /* 0.5 s */
        KeDelayExecutionThread(KernelMode, FALSE, &delay);
    }
    g_ScriptPos = 0;

    if (NT_SUCCESS(OpenFile(&g_Out, kOutPath, FILE_APPEND_DATA, FILE_OPEN_IF, FILE_WRITE_THROUGH))) {
        Str("=== odinlab start, uptime_s=");
        Hex8((ULONG)(KeQueryInterruptTime() / 10000000ULL)); Eol();
        if (g_ScriptLen == 0) { Str("!! no script"); Eol(); }
        else { Str("=== script bytes="); Hex8(g_ScriptLen); Eol(); }
        Flush();
    } else {
        g_Out = NULL;
    }

    while (g_ScriptPos < g_ScriptLen && !g_Bye) {
        char line[512];
        ULONG k = 0;
        while (g_ScriptPos < g_ScriptLen && g_Script[g_ScriptPos] != '\n' && k + 1 < sizeof(line))
            line[k++] = g_Script[g_ScriptPos++];
        if (g_ScriptPos < g_ScriptLen) ++g_ScriptPos;   /* eat '\n' */
        line[k] = 0;
        if (k && line[k - 1] == '\r') line[k - 1] = 0;
        if (line[0] == '#' || line[0] == 0) continue;
        Str("> ");
        for (echo = 0; line[echo] && echo < 40; ++echo) Ch(line[echo]);
        Eol();
        Flush();
        RunLine(line);
        Flush();
        KeQuerySystemTime(&now);
    }

    Str("=== done uptime_s="); Hex8((ULONG)(KeQueryInterruptTime() / 10000000ULL)); Eol();
    Flush();

    if (g_Bye) {                                   /* script asked to leave: ordered reboot now */
        PODIN_SHUTDOWN f = OdinShutdownFn();
        Str("=== bye reboot"); Eol(); Flush();
        delay.QuadPart = -5000000LL;
        KeDelayExecutionThread(KernelMode, FALSE, &delay);
        if (g_Out) ZwClose(g_Out);
        if (f) f(1);
        PsTerminateSystemThread(STATUS_SUCCESS);
    }

    /* dead-man: ordered reboot so NTFS stays clean and the box returns to TWRP */
    for (;;) {
        delay.QuadPart = -10000000LL;
        KeDelayExecutionThread(KernelMode, FALSE, &delay);
        if ((KeQueryInterruptTime() / 10ULL - start_us) / 1000000ULL >= ODIN_RETURN_SECS) {
            PODIN_SHUTDOWN f = OdinShutdownFn();
            Str("=== deadman reboot"); Eol(); Flush();
            if (f) f(1);
            break;
        }
    }
    if (g_Out) ZwClose(g_Out);
    PsTerminateSystemThread(STATUS_SUCCESS);
}

NTSTATUS DriverEntry(PDRIVER_OBJECT obj, PUNICODE_STRING path)
{
    HANDLE thread = NULL;
    NTSTATUS st;
    UNREFERENCED_PARAMETER(obj);
    UNREFERENCED_PARAMETER(path);
    g_Out = NULL; g_OutLen = 0; g_OutFlushed = 0;
    g_ScriptLen = 0; g_ScriptPos = 0; g_Bye = FALSE;
    st = PsCreateSystemThread(&thread, THREAD_ALL_ACCESS, NULL, NULL, NULL, LabThread, NULL);
    if (NT_SUCCESS(st)) ZwClose(thread);
    return STATUS_SUCCESS;
}
