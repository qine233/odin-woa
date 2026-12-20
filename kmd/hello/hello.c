#include <ntddk.h>

/*
 * odinhello -- boot watchdog.
 *
 * Purpose: any risky experiment (e.g. handing ACPI\VEN_QCOM&DEV_1A36 to the
 * vendor Adreno KMD, which can wedge the SoC during GPU bring-up) must be able
 * to recover itself without a human long-pressing power. This driver does not
 * touch the display at all, so it stays alive when the display pipeline dies.
 *
 * Contract:
 *   HKLM\SYSTEM\CurrentControlSet\Services\odinhello\Parameters
 *       BootDeadmanSec  REG_DWORD   seconds to wait before bugchecking
 *
 *   The value is CONSUMED (set to 0) before the timer is armed, so a single
 *   TWRP-side write arms exactly one boot. A bugcheck with CrashDumpEnabled=0
 *   and AutoReboot=1 resets the phone, and boot_a is TWRP -> we land back in
 *   recovery on our own.
 *
 *   Bugcheck code 0x0D1D0002 identifies "odin boot watchdog" so it cannot be
 *   confused with the KMDOD deadman (0x0D1D0001).
 */

/*
 * Force at least one absolute (64-bit) fixup so the linker emits a .reloc
 * section.  A kernel image whose preferred base is 0x140000000 (a user-mode
 * address) must be relocatable, otherwise NtLoadDriver fails and the SCM
 * reports error 487 (ERROR_INVALID_ADDRESS).
 */
PVOID g_RelocAnchor = (PVOID)&g_RelocAnchor;

static ULONG g_WatchdogSec = 0;

#define ODIN_WD_BUGCHECK 0x0D1D0002

static VOID OdinWatchdogThread(_In_ PVOID Context)
{
    LARGE_INTEGER delay;

    UNREFERENCED_PARAMETER(Context);

    delay.QuadPart = -((LONGLONG)g_WatchdogSec * 10 * 1000 * 1000);
    KeDelayExecutionThread(KernelMode, FALSE, &delay);

    KeBugCheckEx(ODIN_WD_BUGCHECK, (ULONG_PTR)g_WatchdogSec, 0, 0, 0);
}

static VOID OdinReadAndConsumeWatchdog(VOID)
{
    UNICODE_STRING keyName;
    OBJECT_ATTRIBUTES oa;
    HANDLE hKey = NULL;
    UCHAR buf[sizeof(KEY_VALUE_PARTIAL_INFORMATION) + sizeof(ULONG)];
    UNICODE_STRING valName;
    ULONG len = 0;

    RtlInitUnicodeString(&keyName,
        L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\odinhello");
    InitializeObjectAttributes(&oa, &keyName,
        OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);

    if (!NT_SUCCESS(ZwOpenKey(&hKey, KEY_READ | KEY_SET_VALUE, &oa)))
    {
        return;
    }

    RtlZeroMemory(buf, sizeof(buf));
    RtlInitUnicodeString(&valName, L"BootDeadmanSec");
    if (NT_SUCCESS(ZwQueryValueKey(hKey, &valName, KeyValuePartialInformation,
                                   buf, sizeof(buf), &len)))
    {
        KEY_VALUE_PARTIAL_INFORMATION* info = (KEY_VALUE_PARTIAL_INFORMATION*)buf;
        if (info->Type == REG_DWORD && info->DataLength >= sizeof(ULONG))
        {
            g_WatchdogSec = *(ULONG*)info->Data;

            if (g_WatchdogSec != 0)
            {
                ULONG zero = 0;

                /* Consume first: even if we die mid-flight, the next boot is clean. */
                ZwSetValueKey(hKey, &valName, 0, REG_DWORD, &zero, sizeof(zero));
            }
        }
    }

    ZwClose(hKey);
}

NTSTATUS
DriverEntry(
    _In_ PDRIVER_OBJECT  DriverObject,
    _In_ PUNICODE_STRING RegistryPath)
{
    UNREFERENCED_PARAMETER(RegistryPath);

    /* Keep the anchor reachable so /OPT:REF does not drop it. */
    g_RelocAnchor = (PVOID)&g_RelocAnchor;

    DriverObject->DriverUnload = NULL;

    OdinReadAndConsumeWatchdog();

    if (g_WatchdogSec != 0)
    {
        HANDLE hThread = NULL;

        if (NT_SUCCESS(PsCreateSystemThread(&hThread, THREAD_ALL_ACCESS, NULL, NULL, NULL,
                                            OdinWatchdogThread, NULL)))
        {
            ZwClose(hThread);
        }
    }

    return STATUS_SUCCESS;
}
