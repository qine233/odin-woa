/*
 * odingpu -- boot-start kernel lab for the odin GPU bring-up.
 *
 * History:
 *   rev 2/3  every ZwLoadDriver() -> 0xC000003A
 *   rev 4    named it: \SystemRoot is not usable at DriverEntry time
 *   rev 5    deferred to IoRegisterBootDriverReinitialization:
 *              R_f_img = 0            (\SystemRoot fine there)
 *              R_ld_hello = 0xC0000018 (STATUS_CONFLICTING_ADDRESSES)
 *              R_ld_wdf135 / R_ld_qcdx = 0xC0000034 (NAME_NOT_FOUND)
 *            and 0xC0000034 is also the PnP ProblemStatus we see for QCDX.
 *
 * Rev 6 therefore inspects, for each candidate service, exactly the things
 * IopLoadDriver touches, using the *raw* ImagePath bytes straight out of the
 * registry as the file name:
 *      <tag>_K  ZwOpenKey  Services\<svc>
 *      <tag>_Q  ZwQueryValueKey "ImagePath"
 *      <tag>_T  its type      <tag>_L  its byte length
 *      <tag>_F  ZwOpenFile on those exact bytes
 *      <tag>_D  ZwLoadDriver
 *
 * If <tag>_F is 0xC0000034 while the file demonstrably exists, the stored
 * string is malformed (hivex-written value) and that is the whole bug.
 */
#include <ntddk.h>

PVOID g_RelocAnchor = (PVOID)&g_RelocAnchor;

static const WCHAR kParamKey[] =
    L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\odingpu\\Parameters";

static HANDLE OdinOpenParams(VOID)
{
    UNICODE_STRING    name;
    OBJECT_ATTRIBUTES oa;
    HANDLE            hKey = NULL;

    RtlInitUnicodeString(&name, kParamKey);
    InitializeObjectAttributes(&oa, &name,
                               OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE,
                               NULL, NULL);
    if (!NT_SUCCESS(ZwOpenKey(&hKey, KEY_SET_VALUE, &oa)))
    {
        return NULL;
    }
    return hKey;
}

static VOID OdinPut(HANDLE hKey, _In_z_ const WCHAR* Name, ULONG Value)
{
    UNICODE_STRING valName;

    if (hKey == NULL)
    {
        return;
    }
    RtlInitUnicodeString(&valName, Name);
    ZwSetValueKey(hKey, &valName, 0, REG_DWORD, &Value, sizeof(Value));
}

static VOID OdinPutSuffix(HANDLE hKey, _In_z_ const WCHAR* Prefix, _In_z_ const WCHAR* Suffix,
                          ULONG Value)
{
    WCHAR name[64];
    int i = 0, j = 0;

    while (Prefix[i] != 0 && j < 48) { name[j++] = Prefix[i++]; }
    i = 0;
    while (Suffix[i] != 0 && j < 60) { name[j++] = Suffix[i++]; }
    name[j] = 0;
    OdinPut(hKey, name, Value);
}

static VOID OdinProbeService(HANDLE hKey, _In_z_ const WCHAR* Svc, _In_z_ const WCHAR* Tag)
{
    static const WCHAR prefix[] =
        L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\";
    WCHAR             path[160];
    UNICODE_STRING    keyName;
    OBJECT_ATTRIBUTES oa;
    HANDLE            hSvc = NULL;
    NTSTATUS          st;
    int i = 0, j = 0;

    while (prefix[i] != 0 && j < 120) { path[j++] = prefix[i++]; }
    i = 0;
    while (Svc[i] != 0 && j < 150) { path[j++] = Svc[i++]; }
    path[j] = 0;

    RtlInitUnicodeString(&keyName, path);
    InitializeObjectAttributes(&oa, &keyName,
                               OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    st = ZwOpenKey(&hSvc, KEY_READ, &oa);
    OdinPutSuffix(hKey, Tag, L"_K", (ULONG)st);
    if (!NT_SUCCESS(st))
    {
        return;
    }

    {
        UCHAR             buf[sizeof(KEY_VALUE_PARTIAL_INFORMATION) + 700];
        UNICODE_STRING    valueName;
        ULONG             need = 0;
        UNICODE_STRING    imagePath;

        RtlZeroMemory(buf, sizeof(buf));
        RtlInitUnicodeString(&valueName, L"ImagePath");
        st = ZwQueryValueKey(hSvc, &valueName, KeyValuePartialInformation,
                             buf, sizeof(buf), &need);
        OdinPutSuffix(hKey, Tag, L"_Q", (ULONG)st);
        OdinPutSuffix(hKey, Tag, L"_N", need);
        if (!NT_SUCCESS(st))
        {
            ZwClose(hSvc);
            return;
        }

        {
            KEY_VALUE_PARTIAL_INFORMATION* info = (KEY_VALUE_PARTIAL_INFORMATION*)buf;

            OdinPutSuffix(hKey, Tag, L"_T", info->Type);
            OdinPutSuffix(hKey, Tag, L"_L", info->DataLength);

            if ((info->Type == REG_SZ || info->Type == REG_EXPAND_SZ) && info->DataLength >= 2)
            {
                IO_STATUS_BLOCK iosb;
                OBJECT_ATTRIBUTES foa;
                HANDLE            hFile = NULL;

                imagePath.Buffer = (WCHAR*)info->Data;
                imagePath.Length = (USHORT)(info->DataLength - sizeof(WCHAR));
                imagePath.MaximumLength = (USHORT)info->DataLength;

                InitializeObjectAttributes(&foa, &imagePath,
                                           OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE,
                                           NULL, NULL);
                st = ZwOpenFile(&hFile, FILE_READ_DATA | SYNCHRONIZE, &foa, &iosb,
                                FILE_SHARE_READ | FILE_SHARE_WRITE,
                                FILE_SYNCHRONOUS_IO_NONALERT);
                OdinPutSuffix(hKey, Tag, L"_F", (ULONG)st);
                if (NT_SUCCESS(st))
                {
                    ZwClose(hFile);
                }
            }
        }
    }

    ZwClose(hSvc);

    {
        UNICODE_STRING svcPath;
        RtlInitUnicodeString(&svcPath, path);
        st = ZwLoadDriver(&svcPath);
        OdinPutSuffix(hKey, Tag, L"_D", (ULONG)st);
        if (NT_SUCCESS(st))
        {
            ZwUnloadDriver(&svcPath);
        }
    }
}

static VOID OdinReinit(_In_ PDRIVER_OBJECT DriverObject, _In_opt_ PVOID Context, _In_ ULONG Count)
{
    HANDLE hKey;

    UNREFERENCED_PARAMETER(DriverObject);
    UNREFERENCED_PARAMETER(Context);
    UNREFERENCED_PARAMETER(Count);

    hKey = OdinOpenParams();
    OdinPut(hKey, L"Reinit", 1);

    OdinProbeService(hKey, L"odinhello",  L"S_hello");
    OdinProbeService(hKey, L"odinwdf135", L"S_wdf135");
    OdinProbeService(hKey, L"QCDXTEST",   L"S_qcdx");

    if (hKey != NULL)
    {
        ZwFlushKey(hKey);
        ZwClose(hKey);
    }
}

NTSTATUS
DriverEntry(
    _In_ PDRIVER_OBJECT  DriverObject,
    _In_ PUNICODE_STRING RegistryPath)
{
    HANDLE hKey;

    UNREFERENCED_PARAMETER(RegistryPath);

    g_RelocAnchor = (PVOID)&g_RelocAnchor;
    DriverObject->DriverUnload = NULL;

    hKey = OdinOpenParams();
    OdinPut(hKey, L"Run", 1);
    OdinPut(hKey, L"Rev", 6);
    if (hKey != NULL)
    {
        ZwFlushKey(hKey);
        ZwClose(hKey);
    }

    IoRegisterBootDriverReinitialization(DriverObject, OdinReinit, NULL);
    return STATUS_SUCCESS;
}
