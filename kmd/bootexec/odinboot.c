/*
 * odinboot.exe -- native (smss BootExecute) loader lab for the odin WoA bringup.
 *
 * Runs as SYSTEM at boot, before Win32, with nothing but ntdll available.
 * Purpose: call NtLoadDriver on a list of service names and record the exact
 * NTSTATUS of each attempt in the registry, so a single reboot yields many
 * data points (no admin token needed, no SCM, no PnP).
 *
 * Results:
 *   HKLM\SYSTEM\CurrentControlSet\Services\odinboot\Parameters
 *       Run          = 1                  (proof the exe ran)
 *       Ld_<service> = NTSTATUS (DWORD)
 *
 * Entry point is NtProcessStartup / NtProcessStartupW (native subsystem).
 */

typedef unsigned long       ULONG;
typedef long                LONG;
typedef long                NTSTATUS;
typedef unsigned char       UCHAR;
typedef void                VOID;
typedef unsigned short      USHORT;
typedef unsigned short      WCHAR;
typedef unsigned long long  ULONG_PTR;
typedef void*               PVOID;
typedef void*               HANDLE;

typedef struct _UNICODE_STRING {
    USHORT Length;
    USHORT MaximumLength;
    WCHAR* Buffer;
} UNICODE_STRING, *PUNICODE_STRING;

typedef struct _OBJECT_ATTRIBUTES {
    ULONG           Length;
    HANDLE          RootDirectory;
    PUNICODE_STRING ObjectName;
    ULONG           Attributes;
    PVOID           SecurityDescriptor;
    PVOID           SecurityQualityOfService;
} OBJECT_ATTRIBUTES, *POBJECT_ATTRIBUTES;

typedef struct _KEY_VALUE_PARTIAL_INFORMATION {
    ULONG  TitleIndex;
    ULONG  Type;
    ULONG  DataLength;
    UCHAR  Data[1];
} KEY_VALUE_PARTIAL_INFORMATION;

#define OBJ_CASE_INSENSITIVE 0x00000040
#define KEY_SET_VALUE        0x0002
#define REG_DWORD            4
#define STATUS_SUCCESS       0

__declspec(dllimport) NTSTATUS NtLoadDriver(PUNICODE_STRING);
__declspec(dllimport) NTSTATUS NtUnloadDriver(PUNICODE_STRING);
__declspec(dllimport) NTSTATUS NtCreateKey(HANDLE*, ULONG, POBJECT_ATTRIBUTES,
                                           ULONG, PUNICODE_STRING, ULONG, ULONG*);
__declspec(dllimport) NTSTATUS NtSetValueKey(HANDLE, PUNICODE_STRING, ULONG,
                                             ULONG, PVOID, ULONG);
__declspec(dllimport) NTSTATUS NtClose(HANDLE);
__declspec(dllimport) VOID     NtTerminateProcess(HANDLE, NTSTATUS);
__declspec(dllimport) NTSTATUS RtlInitUnicodeString(PUNICODE_STRING, const WCHAR*);
__declspec(dllimport) NTSTATUS NtFlushKey(HANDLE);

/* Free-standing replacements: clang may emit calls to these even with
   -fno-builtin (struct copies, loops). */
void* memcpy(void* dst, const void* src, unsigned long long n)
{
    unsigned char* d = (unsigned char*)dst;
    const unsigned char* s = (const unsigned char*)src;
    while (n) { *d++ = *s++; n--; }
    return dst;
}

void* memset(void* dst, int c, unsigned long long n)
{
    unsigned char* d = (unsigned char*)dst;
    while (n) { *d++ = (unsigned char)c; n--; }
    return dst;
}

static void OdinSetStr(PUNICODE_STRING s, const WCHAR* str)
{
    unsigned n = 0;
    while (str[n] != 0) { n++; }
    s->Buffer = (WCHAR*)str;
    s->Length = (USHORT)(n * 2);
    s->MaximumLength = (USHORT)(n * 2 + 2);
}

static HANDLE g_Key = 0;

static void PutDword(const WCHAR* name, ULONG value)
{
    if (!g_Key) { return; }
    UNICODE_STRING vn;
    OdinSetStr(&vn, name);
    NtSetValueKey(g_Key, &vn, 0, REG_DWORD, &value, sizeof(value));
}

/* "QCDX" -> "\Registry\Machine\System\CurrentControlSet\Services\QCDX" */
static WCHAR       g_PathBuf[260];
static void BuildServicePath(const WCHAR* svc, PUNICODE_STRING out)
{
    const WCHAR prefix[] =
        L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\";
    unsigned i = 0, j = 0;
    while (prefix[i] != 0) { g_PathBuf[j++] = prefix[i++]; }
    i = 0;
    while (svc[i] != 0 && j < 250) { g_PathBuf[j++] = svc[i++]; }
    g_PathBuf[j] = 0;
    OdinSetStr(out, g_PathBuf);
}

static void TryLoad(const WCHAR* svc, const WCHAR* tag)
{
    UNICODE_STRING path;
    BuildServicePath(svc, &path);

    NTSTATUS st = NtLoadDriver(&path);
    PutDword(tag, (ULONG)st);
    if (st == STATUS_SUCCESS)
    {
        /* Give the driver a moment, then unload so we can retry variants. */
        NtUnloadDriver(&path);
    }
}

void NtProcessStartup(void* peb)
{
    (void)peb;

    /* Results go to Services\QCDX\Parameters (a key that already exists, whose
       security lets SYSTEM write; the driver itself writes there at boot). */
    static WCHAR keyPath[] =
        L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\QCDX\\Parameters";
    UNICODE_STRING keyName;
    OBJECT_ATTRIBUTES oa;

    OdinSetStr(&keyName, keyPath);
    oa.Length = sizeof(oa);
    oa.RootDirectory = 0;
    oa.ObjectName = &keyName;
    oa.Attributes = OBJ_CASE_INSENSITIVE;
    oa.SecurityDescriptor = 0;
    oa.SecurityQualityOfService = 0;

    ULONG disposition = 0;
    NTSTATUS st = NtCreateKey(&g_Key, KEY_SET_VALUE, &oa, 0, 0, 0, &disposition);
    PutDword(L"B_Rev", 4);
    PutDword(L"B_KeyOpen", (ULONG)st);
    PutDword(L"B_Run", 1);
    if (g_Key) { NtFlushKey(g_Key); }

    /* Step marker first: if B_Ld never appears, NtLoadDriver itself hung. */
    PutDword(L"B_Pre", 1);
    if (g_Key) { NtFlushKey(g_Key); }

    UNICODE_STRING svcPath;
    BuildServicePath(L"QCDXTEST", &svcPath);
    NTSTATUS ld = NtLoadDriver(&svcPath);
    PutDword(L"B_Ld", (ULONG)ld);
    PutDword(L"B_Post", 1);
    if (g_Key) { NtFlushKey(g_Key); }

    if (g_Key) { NtClose(g_Key); }
    NtTerminateProcess(0, 0);
}
