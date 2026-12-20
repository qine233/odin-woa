// Odin KMDOD black box.
//
// The DSI experiments can hard-reset the SoC within milliseconds of the write,
// so *nothing* may sit in a cache. Every trace line is therefore written with
// FILE_WRITE_THROUGH and flushed explicitly, and every registry value is
// flushed with ZwFlushKey right after it is set. Without this, a hang leaves no
// evidence at all on disk (which is exactly what happened for five rounds).
#include "BDD.hxx"

static const WCHAR kOdinLogPath[] = L"\\SystemRoot\\odinkmdod.log";
static const WCHAR kOdinKey[] =
    L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\QCDX\\Parameters";

static VOID
OdinAppendLog(
    _In_z_ const char* Tag,
    _In_ ULONG Value)
{
    HANDLE hFile = NULL;
    OBJECT_ATTRIBUTES Attr;
    UNICODE_STRING FilePath;
    IO_STATUS_BLOCK Iosb;

    RtlInitUnicodeString(&FilePath, kOdinLogPath);
    InitializeObjectAttributes(&Attr,
                               &FilePath,
                               OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE,
                               NULL,
                               NULL);

    NTSTATUS st = ZwCreateFile(&hFile,
                               FILE_APPEND_DATA | SYNCHRONIZE,
                               &Attr,
                               &Iosb,
                               NULL,
                               FILE_ATTRIBUTE_NORMAL,
                               FILE_SHARE_READ | FILE_SHARE_WRITE,
                               FILE_OPEN_IF,
                               FILE_SYNCHRONOUS_IO_NONALERT |
                                   FILE_NON_DIRECTORY_FILE |
                                   FILE_WRITE_THROUGH,
                               NULL,
                               0);
    if (!NT_SUCCESS(st))
    {
        return;
    }

    char buf[96];
    int  n = 0;
    for (const char* p = Tag; *p != 0 && n < 60; ++p)
    {
        buf[n++] = *p;
    }
    buf[n++] = '=';
    buf[n++] = '0';
    buf[n++] = 'x';
    for (int shift = 28; shift >= 0; shift -= 4)
    {
        ULONG nib = (Value >> shift) & 0xF;
        buf[n++] = (char)(nib < 10 ? '0' + nib : 'A' + nib - 10);
    }
    buf[n++] = '\r';
    buf[n++] = '\n';

    // FILE_WRITE_THROUGH already forced this to disk before the call returns.
    ZwWriteFile(hFile, NULL, NULL, NULL, &Iosb, buf, (ULONG)n, NULL, NULL);
    ZwClose(hFile);
}

VOID
OdinTrack(
    _In_z_ const WCHAR* Name,
    _In_ ULONG Value)
{
    UNICODE_STRING KeyName;
    RtlInitUnicodeString(&KeyName, kOdinKey);

    OBJECT_ATTRIBUTES Attr;
    InitializeObjectAttributes(&Attr,
                               &KeyName,
                               OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE,
                               NULL,
                               NULL);

    HANDLE hKey = NULL;
    if (NT_SUCCESS(ZwOpenKey(&hKey, KEY_SET_VALUE, &Attr)))
    {
        UNICODE_STRING ValueName;
        RtlInitUnicodeString(&ValueName, Name);
        ZwSetValueKey(hKey, &ValueName, 0, REG_DWORD, (PVOID)&Value, sizeof(Value));
        ZwFlushKey(hKey);   // push the hive log to disk now, not "later"
        ZwClose(hKey);
    }

    char tag[64];
    int  n = 0;
    for (int i = 0; Name[i] != 0 && n < 60; ++i)
    {
        WCHAR c = Name[i];
        tag[n++] = (c < 128) ? (char)c : '?';
    }
    tag[n] = 0;

    OdinAppendLog(tag, Value);
}

// Plain ascii convenience entry for call-site markers.
//
// The file channel needs \SystemRoot, which does not exist yet while the
// driver is still a boot-start driver, so every call-site marker is also
// mirrored into the registry as "M_<Tag>" = 1.
VOID
OdinMark(
    _In_z_ const char* Tag)
{
    OdinAppendLog(Tag, 0);

    WCHAR name[64];
    int n = 0;
    name[n++] = L'M';
    name[n++] = L'_';
    for (int i = 0; Tag[i] != 0 && n < 60; ++i)
    {
        name[n++] = (WCHAR)(unsigned char)Tag[i];
    }
    name[n] = 0;

    UNICODE_STRING KeyName;
    RtlInitUnicodeString(&KeyName, kOdinKey);

    OBJECT_ATTRIBUTES Attr;
    InitializeObjectAttributes(&Attr,
                               &KeyName,
                               OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE,
                               NULL,
                               NULL);

    HANDLE hKey = NULL;
    if (NT_SUCCESS(ZwOpenKey(&hKey, KEY_SET_VALUE, &Attr)))
    {
        UNICODE_STRING ValueName;
        ULONG One = 1;
        RtlInitUnicodeString(&ValueName, name);
        ZwSetValueKey(hKey, &ValueName, 0, REG_DWORD, &One, sizeof(One));
        ZwFlushKey(hKey);
        ZwClose(hKey);
    }
}
