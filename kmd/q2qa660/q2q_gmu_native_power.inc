/* SPDX-License-Identifier: GPL-2.0-only
 * Included only by the frozen cold-start memory owner.
 * Original MMUI+28 ->35d00 ->34770 ->1a718 holds native PoFx component0.
 */
typedef NTSTATUS (*MMUI_ACTIVE_REFERENCE)(PVOID context, BOOLEAN active);

static NTSTATUS native_power_read(Q2Q_GMU_MEMORY *owner, ULONG *count)
{
    UCHAR registered = 0;
    NTSTATUS status;
    status = copy_virtual((PUCHAR)owner->Interface.Header.Context + 0x2428, &registered, 1);
    if (!NT_SUCCESS(status)) return status;
    status = copy_virtual((PUCHAR)owner->Interface.Header.Context + 0x23f0, count, sizeof(*count));
    if (!NT_SUCCESS(status)) return status;
    return registered == 1 ? STATUS_SUCCESS : STATUS_DEVICE_NOT_READY;
}

static NTSTATUS native_power_acquire(Q2Q_GMU_MEMORY *owner, PUCHAR module)
{
    static const UCHAR anchor[16] = {
        0x7f,0x23,0x03,0xd5,0xfd,0x7b,0xbd,0xa9,
        0xfd,0x03,0x00,0x91,0xe0,0x13,0x00,0xf9
    };
    UCHAR code[16];
    ULONG before = 0, after = 0, i;
    PVOID handle = NULL;
    NTSTATUS status;
    PVOID function = callback(owner, 0x28);
    if (function != module + 0x35d00) return STATUS_DEVICE_PROTOCOL_ERROR;
    status = copy_virtual(function, code, sizeof(code));
    if (!NT_SUCCESS(status)) return status;
    for (i = 0; i < sizeof(anchor); ++i)
        if (code[i] != anchor[i]) return STATUS_DEVICE_PROTOCOL_ERROR;
    status = native_power_read(owner, &before);
    if (!NT_SUCCESS(status)) return status;
    status = copy_virtual((PUCHAR)owner->Interface.Header.Context + 0x2400, &handle, sizeof(handle));
    if (!NT_SUCCESS(status)) return status;
    if (!handle || before == 0xffffffffU) return STATUS_DEVICE_NOT_READY;
    /* A failing callback can already have changed its native reference count.
     * Retain ownership rather than guessing which side effects occurred. */
    owner->NativePowerHeld = TRUE;
    status = ((MMUI_ACTIVE_REFERENCE)function)(owner->Interface.Header.Context, TRUE);
    if (NT_SUCCESS(status)) status = native_power_read(owner, &after);
    if (!NT_SUCCESS(status) || after <= before) {
        owner->Poisoned = TRUE;
        return NT_SUCCESS(status) ? STATUS_DEVICE_PROTOCOL_ERROR : status;
    }
    return STATUS_SUCCESS;
}

NTSTATUS Q2qGmuMemoryPowerCheck(Q2Q_GMU_MEMORY *owner, ULONG *active_count)
{
    NTSTATUS status;
    if (!owner || !active_count || KeGetCurrentIrql() != PASSIVE_LEVEL)
        return STATUS_INVALID_PARAMETER;
    *active_count = 0;
    if (!owner->NativePowerHeld || owner->Poisoned) return STATUS_INVALID_DEVICE_STATE;
    status = native_power_read(owner, active_count);
    if (!NT_SUCCESS(status) || !*active_count) {
        owner->Poisoned = TRUE;
        return NT_SUCCESS(status) ? STATUS_DEVICE_NOT_READY : status;
    }
    return STATUS_SUCCESS;
}

static NTSTATUS native_power_release(Q2Q_GMU_MEMORY *owner)
{
    NTSTATUS status;
    if (!owner->NativePowerHeld) return STATUS_SUCCESS;
    if (owner->Released || owner->Poisoned) return STATUS_INVALID_DEVICE_STATE;
    status = ((MMUI_ACTIVE_REFERENCE)callback(owner, 0x28))(owner->Interface.Header.Context, FALSE);
    if (!NT_SUCCESS(status)) {
        owner->Poisoned = TRUE;
        return status;
    }
    owner->NativePowerHeld = FALSE;
    return STATUS_SUCCESS;
}
