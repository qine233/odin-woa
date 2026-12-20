/* SPDX-License-Identifier: GPL-2.0-only
 * Original MMUI B0/B8 activate/deactivate this owner's association.
 * The provider alone programs its existing context; no manual bank writes.
 */
typedef NTSTATUS (*MMUI_ASSOCIATION_STATE)(PVOID association);

static NTSTATUS association_state(Q2Q_GMU_MEMORY *owner, ULONG expected, BOOLEAN active)
{
    PVOID domain = NULL, descriptor = NULL, current[2] = {NULL, NULL};
    ULONG state = 0;
    NTSTATUS status;
    status = copy_virtual((PUCHAR)owner->Association + 0x14, &state, sizeof(state));
    if (!NT_SUCCESS(status)) return status;
    if (state != expected) return STATUS_DEVICE_PROTOCOL_ERROR;
    status = copy_virtual((PUCHAR)owner->Association + 8, &descriptor, sizeof(descriptor));
    if (!NT_SUCCESS(status)) return status;
    status = copy_virtual((PUCHAR)owner->Range + 0x18, &domain, sizeof(domain));
    if (!NT_SUCCESS(status)) return status;
    if (!descriptor || !domain) return STATUS_DEVICE_PROTOCOL_ERROR;
    status = copy_virtual((PUCHAR)descriptor + 0x18, current, sizeof(current));
    if (!NT_SUCCESS(status)) return status;
    if (active ? ((current[0] == domain) == (current[1] == domain)) :
                 (current[0] == domain || current[1] == domain))
        return STATUS_DEVICE_PROTOCOL_ERROR;
    return STATUS_SUCCESS;
}

static NTSTATUS association_callback(Q2Q_GMU_MEMORY *owner, ULONG offset, ULONG rva,
                                    MMUI_ASSOCIATION_STATE *function)
{
    PVOID address = NULL;
    NTSTATUS status;
    status = Q2qValidateAssociationCallback(&owner->Interface, offset, rva, &address);
    if (!NT_SUCCESS(status)) return status;
    *function = (MMUI_ASSOCIATION_STATE)address;
    return STATUS_SUCCESS;
}

NTSTATUS Q2qGmuMemoryActivate(Q2Q_GMU_MEMORY *owner)
{
    MMUI_ASSOCIATION_STATE activate = NULL;
    ULONG count = 0;
    NTSTATUS status;
    if (!owner || KeGetCurrentIrql() != PASSIVE_LEVEL) return STATUS_INVALID_PARAMETER;
    if (!owner->Published || owner->Released || owner->Poisoned || owner->NativeAssociationActive)
        return STATUS_INVALID_DEVICE_STATE;
    if (!gate_ok(owner)) return STATUS_DEVICE_NOT_READY;
    status = Q2qGmuMemoryPowerCheck(owner, &count);
    if (!NT_SUCCESS(status)) return status;
    status = association_state(owner, 1, FALSE);
    if (!NT_SUCCESS(status)) return status;
    status = association_callback(owner, 0xb0, 0x37170, &activate);
    if (!NT_SUCCESS(status)) return status;
    if (!gate_ok(owner)) return STATUS_DEVICE_NOT_READY;
    /* A callback failure can follow a partial hardware context update. */
    owner->NativeAssociationActive = TRUE;
    status = activate(owner->Association);
    if (NT_SUCCESS(status)) status = association_state(owner, 0, TRUE);
    if (!NT_SUCCESS(status)) owner->Poisoned = TRUE;
    return status;
}

static NTSTATUS native_association_deactivate(Q2Q_GMU_MEMORY *owner)
{
    MMUI_ASSOCIATION_STATE deactivate = NULL;
    NTSTATUS status;
    if (!owner->NativeAssociationActive) return STATUS_SUCCESS;
    if (owner->Released || owner->Poisoned) return STATUS_INVALID_DEVICE_STATE;
    status = association_callback(owner, 0xb8, 0x372a0, &deactivate);
    if (NT_SUCCESS(status)) status = deactivate(owner->Association);
    if (NT_SUCCESS(status)) status = association_state(owner, 1, FALSE);
    if (!NT_SUCCESS(status)) {
        owner->Poisoned = TRUE;
        return status;
    }
    owner->NativeAssociationActive = FALSE;
    return STATUS_SUCCESS;
}

NTSTATUS Q2qGmuMemoryAssociationCheck(Q2Q_GMU_MEMORY *owner)
{
    NTSTATUS status;
    if (!owner || KeGetCurrentIrql() != PASSIVE_LEVEL) return STATUS_INVALID_PARAMETER;
    if (!owner->NativeAssociationActive || owner->Poisoned) return STATUS_INVALID_DEVICE_STATE;
    status = association_state(owner, 0, TRUE);
    if (!NT_SUCCESS(status)) owner->Poisoned = TRUE;
    return status;
}
