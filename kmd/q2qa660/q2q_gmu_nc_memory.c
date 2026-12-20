/* SPDX-License-Identifier: GPL-2.0-only
 * GMU runtime backing via the original Windows MMUI provider.
 * No MMIO, reset release, IRQ, worker, power vote or security operation.
 */
#include "q2q_a660_gmu_memory.h"
#include "q2q_a660_gmu_power.h"
#include "q2q_gmu_memory_native.h"

#define GMU_TAG 'mg2Q'
#define GMU_START 0x4000ULL
#define GMU_END 0x60007000ULL
#define GMU_CHILDREN 8U
#define GMU_MAIR_EL1 ARM64_SYSREG(3, 0, 10, 2, 0)
typedef PVOID (*MMUI_FIXED)(PVOID, ULONGLONG, ULONGLONG, ULONG);

typedef struct {
    PVOID Allocation;
    PMDL Mdl;
    PVOID Cpu;
    ULONGLONG Iova;
    SIZE_T Bytes;
    BOOLEAN Mapped;
} GMU_CHILD;
struct _Q2Q_GMU_MEMORY {
    MMUI_INTERFACE Interface;
    PFILE_OBJECT File;
    PVOID Range, Association;
    Q2Q_GMU_MEMORY_GATE Gate;
    PVOID GateContext;
    BOOLEAN Referenced, Poisoned, Attempted, Prepared, Published, Released, NativePowerHeld, NativeAssociationActive;
    GMU_CHILD Child[GMU_CHILDREN];
    struct q2q_hfi_memory_plan Plan;
};

static PVOID callback(Q2Q_GMU_MEMORY *owner, ULONG offset)
{
    return ((PVOID *)&owner->Interface)[offset / sizeof(PVOID)];
}

#include "q2q_gmu_native_power.inc"

static BOOLEAN gate_ok(Q2Q_GMU_MEMORY *owner)
{
    if (owner->Poisoned || owner->Released) return FALSE;
    if (!owner->Gate(owner->GateContext)) {
        owner->Poisoned = TRUE;
        return FALSE;
    }
    return TRUE;
}

#include "q2q_gmu_native_association.inc"

BOOLEAN Q2qGmuMemoryRetained(const Q2Q_GMU_MEMORY *owner)
{
    return owner && (owner->Poisoned || owner->Released);
}

NTSTATUS Q2qGmuMemoryClose(Q2Q_GMU_MEMORY **pointer)
{
    Q2Q_GMU_MEMORY *owner;
    NTSTATUS status;
    ULONG slot;
    if (!pointer || KeGetCurrentIrql() != PASSIVE_LEVEL) return STATUS_INVALID_PARAMETER;
    owner = *pointer;
    if (!owner) return STATUS_SUCCESS;
    if (!gate_ok(owner)) return STATUS_INVALID_DEVICE_STATE;
    status = native_association_deactivate(owner);
    if (!NT_SUCCESS(status)) return status;
    /* All device mappings must detach before freeing ANY backing pages. */
    for (slot = GMU_CHILDREN; slot-- > 0;) {
        GMU_CHILD *child = &owner->Child[slot];
        if (child->Mapped) {
            if (!gate_ok(owner)) return STATUS_INVALID_DEVICE_STATE;
            status = ((MMUI_UNMAP)callback(owner, 0x98))(child->Allocation);
            if (!NT_SUCCESS(status)) { owner->Poisoned = TRUE; return status; }
            child->Mapped = FALSE;
        }
    }
    for (slot = GMU_CHILDREN; slot-- > 0;) {
        GMU_CHILD *child = &owner->Child[slot];
        if (!gate_ok(owner)) return STATUS_INVALID_DEVICE_STATE;
        if (child->Cpu) { MmUnmapLockedPages(child->Cpu, child->Mdl); child->Cpu = NULL; }
        if (child->Mdl) { MmFreePagesFromMdl(child->Mdl); ExFreePool(child->Mdl); child->Mdl = NULL; }
        if (child->Allocation) {
            status = ((MMUI_FREE_SUBALLOCATION)callback(owner, 0x78))(child->Allocation);
            if (!NT_SUCCESS(status)) { owner->Poisoned = TRUE; return status; }
            child->Allocation = NULL;
        }
    }
    if (owner->Association) {
        if (!gate_ok(owner)) return STATUS_INVALID_DEVICE_STATE;
        status = ((MMUI_DISASSOCIATE)callback(owner, 0xa8))(owner->Association);
        if (!NT_SUCCESS(status)) { owner->Poisoned = TRUE; return status; }
        owner->Association = NULL;
    }
    if (owner->Range) {
        if (!gate_ok(owner)) return STATUS_INVALID_DEVICE_STATE;
        status = ((MMUI_FREE_RANGE)callback(owner, 0x58))(owner->Range);
        if (!NT_SUCCESS(status)) { owner->Poisoned = TRUE; return status; }
        owner->Range = NULL;
    }
    if (owner->NativePowerHeld) {
        if (!gate_ok(owner)) return STATUS_INVALID_DEVICE_STATE;
        status = native_power_release(owner);
        if (!NT_SUCCESS(status)) return status;
    }
    if (owner->Referenced) owner->Interface.Header.InterfaceDereference(owner->Interface.Header.Context);
    ObDereferenceObject(owner->File);
    ExFreePoolWithTag(owner, GMU_TAG);
    *pointer = NULL;
    return STATUS_SUCCESS;
}

NTSTATUS Q2qGmuMemoryOpen(PDEVICE_OBJECT device, PFILE_OBJECT file,
    Q2Q_GMU_MEMORY_GATE gate, PVOID context, Q2Q_GMU_MEMORY **pointer)
{
    Q2Q_GMU_MEMORY *owner;
    MMUI_INFO *info = NULL;
    PUCHAR module;
    UCHAR descriptor[56], association[0x28];
    ULONG signature = 0, tail = 0, count = 0, index;
    NTSTATUS status, cleanup;
    if (!device || !file || !gate || !pointer || *pointer || KeGetCurrentIrql() != PASSIVE_LEVEL)
        return STATUS_INVALID_PARAMETER;
    if (!gate(context)) return STATUS_DEVICE_NOT_READY;
    /* The offline kernel PTE contract maps MmNonCached to CPU AttrIdx2.
     * Validate its actual MAIR value on this CPU, not a loader assumption. */
    if (((_ReadStatusReg(GMU_MAIR_EL1) >> 16) & 255U) != 0x44U)
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    owner = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*owner), GMU_TAG);
    if (!owner) return STATUS_INSUFFICIENT_RESOURCES;
    owner->Gate = gate; owner->GateContext = context; owner->File = file;
    ObReferenceObject(file);
    *pointer = owner;
    status = query_interface(device, &owner->Interface);
    if (!NT_SUCCESS(status)) goto done;
    status = validate_provider(&owner->Interface, &module);
    if (!NT_SUCCESS(status)) {
        owner->Poisoned = TRUE;
        goto done;
    }
    owner->Referenced = TRUE;
    status = copy_virtual(owner->Interface.Header.Context, &signature, 4);
    if (NT_SUCCESS(status)) status = copy_virtual((PUCHAR)owner->Interface.Header.Context + 0x25b4, &tail, 4);
    if (NT_SUCCESS(status)) status = copy_virtual((PUCHAR)owner->Interface.Header.Context + 0x10c4, &count, 4);
    if (!NT_SUCCESS(status)) goto done;
    if (signature != 0x1a2b3c4d || tail != 0xa1b2c3d4 || count != 5) {
        status = STATUS_DEVICE_PROTOCOL_ERROR; goto done;
    }
    info = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*info), GMU_TAG);
    if (!info) { status = STATUS_INSUFFICIENT_RESOURCES; goto done; }
    status = ((MMUI_GET_INFO)callback(owner, 0x30))(owner->Interface.Header.Context, 3, info);
    if (!NT_SUCCESS(status)) goto done;
    if (info->Count != 5) { status = STATUS_DEVICE_PROTOCOL_ERROR; goto done; }
    for (index = 0; index < 5; ++index) {
        if (info->Records[index].Ordinal != index || info->Records[index].Metadata != (index == 1 ? 16U : 4U) ||
            info->Records[index].Descriptor != (PUCHAR)owner->Interface.Header.Context + 0x10c8 + 56 * index) {
            status = STATUS_DEVICE_PROTOCOL_ERROR; goto done;
        }
    }
    status = copy_virtual(info->Records[4].Descriptor, descriptor, sizeof(descriptor));
    if (!NT_SUCCESS(status)) goto done;
    if (descriptor[0] != 4 || *(UNALIGNED ULONG *)(descriptor + 4) != 4 ||
        *(UNALIGNED ULONG *)(descriptor + 8) != 3 ||
        *(UNALIGNED PVOID *)(descriptor + 16) != owner->Interface.Header.Context) {
        status = STATUS_DEVICE_PROTOCOL_ERROR; goto done;
    }
    if (!gate_ok(owner)) { status = STATUS_DEVICE_NOT_READY; goto done; }
    status = native_power_acquire(owner, module);
    if (!NT_SUCCESS(status)) goto done;
    if (!gate_ok(owner)) { status = STATUS_DEVICE_NOT_READY; goto done; }
    owner->Range = ((MMUI_CREATE_RANGE)callback(owner, 0x50))(GMU_START, GMU_END - GMU_START, 4);
    if (!owner->Range) { status = STATUS_INSUFFICIENT_RESOURCES; goto done; }
    if (!gate_ok(owner)) { status = STATUS_DEVICE_NOT_READY; goto done; }
    owner->Association = ((MMUI_ASSOCIATE)callback(owner, 0xa0))(owner->Range, info->Records[4].Descriptor, 0);
    if (!owner->Association) { status = STATUS_UNSUCCESSFUL; goto done; }
    status = copy_virtual(owner->Association, association, sizeof(association));
    if (!NT_SUCCESS(status) || *(UNALIGNED PVOID *)association != owner->Range ||
        *(UNALIGNED PVOID *)(association + 8) != info->Records[4].Descriptor ||
        *(UNALIGNED ULONG *)(association + 0x18) != 0x05060708 ||
        *(UNALIGNED ULONG *)(association + 0x14) != 1) {
        owner->Poisoned = TRUE;
        if (NT_SUCCESS(status)) status = STATUS_DEVICE_PROTOCOL_ERROR;
    }
done:
    if (info) ExFreePoolWithTag(info, GMU_TAG);
    if (!NT_SUCCESS(status) && !owner->Poisoned) {
        cleanup = Q2qGmuMemoryClose(pointer);
        if (!NT_SUCCESS(cleanup)) return cleanup;
    }
    return status;
}

static NTSTATUS create_child(Q2Q_GMU_MEMORY *owner, ULONG slot)
{
    GMU_CHILD *child = &owner->Child[slot];
    PHYSICAL_ADDRESS low, high, skip;
    UCHAR allocation[0x48];
    MEMORY_CACHING_TYPE cache = MmNonCached;
    ULONG flags = slot == 0 ? 0x2e1U : 0x161U;
    ULONG other;
    NTSTATUS status;
    if (!gate_ok(owner)) return STATUS_DEVICE_NOT_READY;
    child->Iova = slot < 6 ? Q2Q_SPARSE_VA[slot] : (slot == 6 ? 0x60002000ULL : 0x60006000ULL);
    child->Bytes = slot < 6 ? Q2Q_SPARSE_BYTES[slot] : (slot == 6 ? 16384U : 4096U);
    child->Allocation = ((MMUI_FIXED)callback(owner, 0x70))(
        owner->Range, child->Bytes, child->Iova, flags);
    if (!child->Allocation) return STATUS_INSUFFICIENT_RESOURCES;
    status = copy_virtual(child->Allocation, allocation, sizeof(allocation));
    if (!NT_SUCCESS(status) || *(UNALIGNED PVOID *)allocation != owner->Range ||
        *(UNALIGNED ULONG *)(allocation + 0x38) != 0x04030201 ||
        *(UNALIGNED ULONGLONG *)(allocation + 0x30) != child->Bytes ||
        *(UNALIGNED ULONGLONG *)(allocation + 0x10) != child->Iova ||
        child->Iova < GMU_START || child->Iova > GMU_END - child->Bytes) {
        owner->Poisoned = TRUE;
        return NT_SUCCESS(status) ? STATUS_DEVICE_PROTOCOL_ERROR : status;
    }
    for (other = 0; other < slot; ++other) {
        GMU_CHILD *prior = &owner->Child[other];
        if (child->Iova < prior->Iova + prior->Bytes && prior->Iova < child->Iova + child->Bytes) {
            owner->Poisoned = TRUE;
            return STATUS_DEVICE_PROTOCOL_ERROR;
        }
    }
    low.QuadPart = 0; high.QuadPart = MAXLONGLONG; skip.QuadPart = 0;
    child->Mdl = MmAllocatePagesForMdlEx(low, high, skip, child->Bytes, cache, MM_ALLOCATE_FULLY_REQUIRED);
    if (!child->Mdl) return STATUS_INSUFFICIENT_RESOURCES;
    if (MmGetMdlByteCount(child->Mdl) != child->Bytes || MmGetMdlByteOffset(child->Mdl))
        return STATUS_DEVICE_PROTOCOL_ERROR;
    child->Cpu = MmMapLockedPagesSpecifyCache(child->Mdl, KernelMode, cache, NULL, FALSE,
        NormalPagePriority | MdlMappingNoExecute);
    if (!child->Cpu) return STATUS_INSUFFICIENT_RESOURCES;
    RtlZeroMemory(child->Cpu, child->Bytes);
    if (!slot) RtlCopyMemory(child->Cpu, Q2Q_GMU_CODE_DATA, sizeof(Q2Q_GMU_CODE_DATA));
    if (!gate_ok(owner)) return STATUS_DEVICE_NOT_READY;
    /* A native failure may have installed a partial mapping. Never unwind it
     * speculatively or let later close reclaim backing on that error. */
    child->Mapped = TRUE;
    status = ((MMUI_MAP_MDL)callback(owner, 0x90))(child->Allocation, child->Mdl);
    if (!NT_SUCCESS(status)) owner->Poisoned = TRUE;
    return status;
}

NTSTATUS Q2qGmuMemoryPrepare(Q2Q_GMU_MEMORY *owner)
{
    struct q2q_gmu_va_span occupied[6], hfi, log;
    ULONG slot;
    NTSTATUS status;
    int code;
    if (!owner || KeGetCurrentIrql() != PASSIVE_LEVEL) return STATUS_INVALID_PARAMETER;
    if (owner->Attempted || !owner->Association || !gate_ok(owner)) return STATUS_INVALID_DEVICE_STATE;
    owner->Attempted = TRUE;
    for (slot = 0; slot < GMU_CHILDREN; ++slot) {
        status = create_child(owner, slot);
        if (!NT_SUCCESS(status)) return status;
        if (slot < 6) {
            occupied[slot].address = owner->Child[slot].Iova;
            occupied[slot].bytes = owner->Child[slot].Bytes;
        }
    }
    hfi.address = owner->Child[6].Iova; hfi.bytes = owner->Child[6].Bytes;
    log.address = owner->Child[7].Iova; log.bytes = owner->Child[7].Bytes;
    code = q2q_hfi_memory_plan(Q2Q_HFI_MEMORY_SAMSUNG_V2, 0x20010000, hfi, log, occupied, 6, &owner->Plan);
    if (code) return STATUS_DEVICE_PROTOCOL_ERROR;
    code = q2q_hfi_memory_image(&owner->Plan, owner->Child[6].Cpu, (uint32_t)owner->Child[6].Bytes);
    if (code) return STATUS_DEVICE_PROTOCOL_ERROR;
    owner->Prepared = TRUE;
    return STATUS_SUCCESS;
}

NTSTATUS Q2qGmuMemoryPublish(Q2Q_GMU_MEMORY *owner)
{
    if (!owner || KeGetCurrentIrql() != PASSIVE_LEVEL) return STATUS_INVALID_PARAMETER;
    if (!owner->Prepared || owner->Published || !gate_ok(owner)) return STATUS_INVALID_DEVICE_STATE;
    KeMemoryBarrier();
    /* All eight CPU/device mappings are Normal NC. Complete their
     * stores before publishing; no global DMA-snooping assumption. */
    _DataSynchronizationBarrier();
    if (!gate_ok(owner)) return STATUS_DEVICE_NOT_READY;
    owner->Published = TRUE;
    return STATUS_SUCCESS;
}

NTSTATUS Q2qGmuMemoryView(Q2Q_GMU_MEMORY *owner, ULONG slot,
    PVOID *cpu, ULONGLONG *iova, SIZE_T *bytes)
{
    if (!owner || !cpu || !iova || !bytes || slot >= GMU_CHILDREN ||
        KeGetCurrentIrql() != PASSIVE_LEVEL) return STATUS_INVALID_PARAMETER;
    *cpu = NULL; *iova = 0; *bytes = 0;
    if (!owner->Prepared || owner->Poisoned) return STATUS_INVALID_DEVICE_STATE;
    *cpu = owner->Child[slot].Cpu;
    *iova = owner->Child[slot].Iova;
    *bytes = owner->Child[slot].Bytes;
    return STATUS_SUCCESS;
}

NTSTATUS Q2qGmuMemoryPlan(Q2Q_GMU_MEMORY *owner, struct q2q_hfi_memory_plan *plan)
{
    if (!owner || !plan || KeGetCurrentIrql() != PASSIVE_LEVEL) return STATUS_INVALID_PARAMETER;
    if (!owner->Prepared || owner->Poisoned) return STATUS_INVALID_DEVICE_STATE;
    *plan = owner->Plan;
    return STATUS_SUCCESS;
}

NTSTATUS Q2qGmuMemoryMarkRelease(Q2Q_GMU_MEMORY *owner)
{
    if (!owner || KeGetCurrentIrql() != PASSIVE_LEVEL) return STATUS_INVALID_PARAMETER;
    if (!owner->Published || !gate_ok(owner)) return STATUS_INVALID_DEVICE_STATE;
    if (!NT_SUCCESS(Q2qGmuMemoryAssociationCheck(owner))) return STATUS_INVALID_DEVICE_STATE;
    owner->Released = TRUE;
    return STATUS_SUCCESS;
}

NTSTATUS Q2qGmuMemorySealRetention(Q2Q_GMU_MEMORY *owner)
{
    if (!owner || KeGetCurrentIrql() != PASSIVE_LEVEL) return STATUS_INVALID_PARAMETER;
    if (!Q2qGmuMemoryRetained(owner)) return STATUS_INVALID_DEVICE_STATE;
    owner->Gate = NULL;
    owner->GateContext = NULL;
    return STATUS_SUCCESS;
}
