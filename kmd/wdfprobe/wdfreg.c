/* odinwdfreg - KMDF probe that records how far it got, then loads other drivers
 * from kernel mode to capture exact NTSTATUS values, and dumps the loaded
 * module list so we can see which import targets actually exist at runtime.
 *
 * Markers under HKLM\SYSTEM\CurrentControlSet\Services\odinwdfreg:
 *   Entry     = 0x11111111  -> DriverEntry entered (KMDF stub bound)
 *   WdfCreate = <ntstatus>  -> WdfDriverCreate result
 *   LdHello   = <ntstatus>  -> ZwLoadDriver(odinhello)  (plain WDM reference)
 *   LdWdf135  = <ntstatus>  -> ZwLoadDriver(odinwdf135) (our stub, KMDF 1.35)
 *   LdQcdx    = <ntstatus>  -> ZwLoadDriver(QCDX)       (vendor KMDF miniport)
 *   ModsA/ModsB = REG_MULTI_SZ of loaded module file names, before/after loads
 */
#include <ntddk.h>
#include <wdf.h>

#define REG_MARK_ENTRY 0x11111111u
#define REG_KEY  L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Services\\odinwdfreg"
#define SVC(p)   L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Services\\" p

#define SystemModuleInformation 11

NTSTATUS NTAPI ZwQuerySystemInformation(ULONG Class, PVOID Buffer, ULONG Length, PULONG ReturnLength);

typedef struct _ODIN_MODULE_INFO {
    HANDLE Section;
    PVOID  MappedBase;
    PVOID  ImageBase;
    ULONG  ImageSize;
    ULONG  Flags;
    USHORT LoadOrderIndex;
    USHORT InitOrderIndex;
    USHORT LoadCount;
    USHORT OffsetToFileName;
    UCHAR  FullPathName[256];
} ODIN_MODULE_INFO;

typedef struct _ODIN_MODULES {
    ULONG NumberOfModules;
    ODIN_MODULE_INFO Modules[1];
} ODIN_MODULES;

static HANDLE OpenSelf(VOID)
{
    UNICODE_STRING keyName;
    OBJECT_ATTRIBUTES oa;
    HANDLE hKey = NULL;

    RtlInitUnicodeString(&keyName, REG_KEY);
    InitializeObjectAttributes(&oa, &keyName,
                               OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (!NT_SUCCESS(ZwOpenKey(&hKey, KEY_SET_VALUE, &oa))) {
        return NULL;
    }
    return hKey;
}

static VOID RegMark(PCWSTR ValueName, ULONG Value)
{
    HANDLE hKey = OpenSelf();
    UNICODE_STRING valName;

    if (!hKey) return;
    RtlInitUnicodeString(&valName, ValueName);
    ZwSetValueKey(hKey, &valName, 0, REG_DWORD, (PVOID)&Value, sizeof(Value));
    ZwClose(hKey);
}

static VOID DumpModules(PCWSTR ValueName)
{
    ODIN_MODULES *mods = NULL;
    ULONG len = 64 * 1024, needed = 0;
    NTSTATUS status;
    HANDLE hKey;
    UNICODE_STRING valName;

    mods = (ODIN_MODULES *)ExAllocatePoolWithTag(NonPagedPool, len, 'mOdi');
    if (!mods) return;

    status = ZwQuerySystemInformation(SystemModuleInformation, mods, len, &needed);
    if (!NT_SUCCESS(status)) {
        ExFreePoolWithTag(mods, 'mOdi');
        return;
    }

    {
        ULONG i, cap = 256 * 1024, off = 0;
        PWCHAR buf = (PWCHAR)ExAllocatePoolWithTag(NonPagedPool, cap, 'bOdi');
        if (!buf) { ExFreePoolWithTag(mods, 'mOdi'); return; }

        for (i = 0; i < mods->NumberOfModules; i++) {
            const char *name = (const char *)&mods->Modules[i].FullPathName[mods->Modules[i].OffsetToFileName];
            ULONG k = 0;
            if (off + 512 >= cap) break;
            while (name[k] && k < 200) { buf[off++] = (WCHAR)name[k]; k++; }
            buf[off++] = 0;
        }
        buf[off++] = 0;   /* MULTI_SZ double terminator */

        hKey = OpenSelf();
        if (hKey) {
            RtlInitUnicodeString(&valName, ValueName);
            ZwSetValueKey(hKey, &valName, 0, REG_MULTI_SZ, buf, off * sizeof(WCHAR));
            ZwClose(hKey);
        }
        ExFreePoolWithTag(buf, 'bOdi');
    }
    ExFreePoolWithTag(mods, 'mOdi');
}

static NTSTATUS TryLoad(PCWSTR ServicePath, BOOLEAN UnloadAfter)
{
    UNICODE_STRING svc;
    NTSTATUS status;

    RtlInitUnicodeString(&svc, ServicePath);
    status = ZwLoadDriver(&svc);
    if (NT_SUCCESS(status) && UnloadAfter) {
        ZwUnloadDriver(&svc);
    }
    return status;
}

NTSTATUS DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    WDF_DRIVER_CONFIG config;
    NTSTATUS status;

    RegMark(L"Entry", REG_MARK_ENTRY);

    WDF_DRIVER_CONFIG_INIT(&config, WDF_NO_EVENT_CALLBACK);
    status = WdfDriverCreate(DriverObject, RegistryPath, WDF_NO_OBJECT_ATTRIBUTES,
                             &config, WDF_NO_HANDLE);
    RegMark(L"WdfCreate", (ULONG)status);

    if (NT_SUCCESS(status)) {
        DumpModules(L"ModsA");
        RegMark(L"LdHello", (ULONG)TryLoad(SVC(L"odinhello"), TRUE));
        RegMark(L"LdWdf135", (ULONG)TryLoad(SVC(L"odinwdf135"), TRUE));
        RegMark(L"LdQcdx", (ULONG)TryLoad(SVC(L"QCDX"), TRUE));
        DumpModules(L"ModsB");
    }

    return status;
}
