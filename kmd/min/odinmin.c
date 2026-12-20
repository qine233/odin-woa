/*
 * odinmin -- the smallest possible probe driver.
 *
 * Purpose: separate "our miniport image is unloadable" from "our environment
 * cannot load drivers at this time".  It imports only ntoskrnl, writes three
 * NON-VOLATILE, flushed notes under its own service key and returns success.
 *
 *   HKLM\SYSTEM\CurrentControlSet\Services\OdinMin\Diag
 *       enter, params, done   = (NTSTATUS << 32) | uptime_ms
 *
 * If these appear, the loader + our signature + our toolchain work and any
 * failure of Q2qA660Pnp.sys is inside that image.
 */
#include <ntddk.h>

static VOID Note(PCWSTR name, NTSTATUS status)
{
    UNICODE_STRING path = RTL_CONSTANT_STRING(L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\OdinMin\\Diag");
    UNICODE_STRING value;
    OBJECT_ATTRIBUTES oa;
    HANDLE key = NULL;
    ULONG disposition = 0;
    ULONGLONG data;

    if (KeGetCurrentIrql() != PASSIVE_LEVEL)
        return;
    data = ((ULONGLONG)(ULONG)status << 32) | (ULONG)(KeQueryInterruptTime() / 10000ULL);
    InitializeObjectAttributes(&oa, &path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (!NT_SUCCESS(ZwCreateKey(&key, KEY_SET_VALUE, &oa, 0, NULL, REG_OPTION_NON_VOLATILE, &disposition)))
        return;
    RtlInitUnicodeString(&value, name);
    ZwSetValueKey(key, &value, 0, REG_QWORD, &data, sizeof(data));
    ZwFlushKey(key);
    ZwClose(key);
}

NTSTATUS DriverEntry(PDRIVER_OBJECT object, PUNICODE_STRING path)
{
    if (!object || !path)
        return STATUS_INVALID_PARAMETER;
    Note(L"enter", STATUS_SUCCESS);
    Note(L"path_len", (NTSTATUS)path->Length);
    Note(L"done", STATUS_SUCCESS);
    return STATUS_SUCCESS;
}
