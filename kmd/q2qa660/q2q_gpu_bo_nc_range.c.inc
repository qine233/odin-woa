/* SPDX-License-Identifier: GPL-2.0-only
 * Native A660 BO memory backend, derived from the independently captured
 * MMUI mapping lifecycle. Host-compiled component, not a WDDM adapter yet.
 */
#include "q2q_a660_mmui_memory.h"
#include "q2q_mmui_native_contract.h"

#if defined(_M_ARM64)
#include <intrin.h>
static ULONGLONG gpu_bo_current_mair(VOID) { return _ReadStatusReg(ARM64_SYSREG(3,0,10,2,0)); }
#else
ULONGLONG Q2qGpuBoTestMair(VOID);
#define gpu_bo_current_mair Q2qGpuBoTestMair
#endif

#define Q2Q_MEMORY_TAG 'mb2Q'
#define Q2Q_RANGE_START 0x100000000ULL
#define Q2Q_RANGE_BYTES 0xC0000000ULL
#define Q2Q_BO_FLAGS 0x161U

struct _Q2Q_MMUI_MEMORY {
    MMUI_INTERFACE Interface;
    PFILE_OBJECT File;
    PVOID Range;
    PVOID Association;
    PVOID LpacAssociation;
    BOOLEAN LpacActive;
    LIST_ENTRY Bos;
    BOOLEAN Referenced;
    BOOLEAN Poisoned;
    BOOLEAN NativePowerHeld, NativeAssociationActive, Published, Released;
};
struct _Q2Q_MMUI_BO {
    LIST_ENTRY Link;
    PVOID Allocation;
    PMDL Mdl;
    PVOID Cpu;
    ULONGLONG Iova;
    SIZE_T Bytes;
    ULONG NativeFlags;
    BOOLEAN Mapped;
};

static PVOID callback(Q2Q_MMUI_MEMORY *owner, ULONG offset)
{
    return ((PVOID *)&owner->Interface)[offset / sizeof(PVOID)];
}

#define Q2Q_GMU_MEMORY Q2Q_MMUI_MEMORY
#define Q2qGmuMemoryPowerCheck Q2qGpuBoPowerCheck
#define Q2qGmuMemoryActivate Q2qGpuBoActivateNative
#define Q2qGmuMemoryAssociationCheck Q2qGpuBoPrimaryAssociationCheck
#define Q2qValidateAssociationCallback Q2qGpuValidateAssociationCallback
NTSTATUS Q2qGpuValidateAssociationCallback(PVOID, ULONG, ULONG, PVOID *);
static BOOLEAN gate_ok(Q2Q_MMUI_MEMORY *owner) { return !owner->Poisoned && !owner->Released; }
#include "q2q_gmu_native_power.inc"
#include "q2q_gmu_native_association.inc"
#undef Q2Q_GMU_MEMORY
#undef Q2qGmuMemoryPowerCheck
#undef Q2qGmuMemoryActivate
#undef Q2qGmuMemoryAssociationCheck
#undef Q2qValidateAssociationCallback

/* SPDX-License-Identifier: GPL-2.0-only
 * Share this owner's existing VM4 global domain with original LPAC descriptor2.
 * The original provider alone programs its CB; never retarget CB1 or CB4.
 */
static NTSTATUS lpac_association_state(Q2Q_MMUI_MEMORY *owner,ULONG expected,BOOLEAN active)
{
    UCHAR association[0x28];
    PVOID domain=NULL,current[2]={NULL,NULL},descriptor=NULL;
    NTSTATUS status;
    if (!owner->LpacAssociation || !owner->Range) return STATUS_INVALID_DEVICE_STATE;
    status=copy_virtual(owner->LpacAssociation,association,sizeof(association));
    if (!NT_SUCCESS(status)) return status;
    descriptor=*(UNALIGNED PVOID *)(association+8);
    if (*(UNALIGNED PVOID *)association!=owner->Range ||
            descriptor!=(PUCHAR)owner->Interface.Header.Context+0x10c8+56*2 ||
            *(UNALIGNED ULONG *)(association+0x10)!=0 ||
            *(UNALIGNED ULONG *)(association+0x14)!=expected ||
            *(UNALIGNED ULONG *)(association+0x18)!=0x05060708)
        return STATUS_DEVICE_PROTOCOL_ERROR;
    status=copy_virtual((PUCHAR)owner->Range+0x18,&domain,sizeof(domain));
    if (NT_SUCCESS(status)) status=copy_virtual((PUCHAR)descriptor+0x18,current,sizeof(current));
    if (!NT_SUCCESS(status)) return status;
    if (!domain || (active ? ((current[0]==domain)==(current[1]==domain)) :
                    (current[0]==domain || current[1]==domain)))
        return STATUS_DEVICE_PROTOCOL_ERROR;
    return STATUS_SUCCESS;
}

static NTSTATUS lpac_default_roots(PUCHAR module,PVOID descriptor)
{
    PVOID current[2]={NULL,NULL},singleton=NULL,native_default=NULL;
    NTSTATUS status;
    status=copy_virtual((PUCHAR)descriptor+0x18,current,sizeof(current));
    if (!NT_SUCCESS(status)) return status;
    if (!current[0] && !current[1]) return STATUS_SUCCESS;
    status=copy_virtual(module+0x60330,&singleton,sizeof(singleton));
    if (!NT_SUCCESS(status)) return status;
    if (!singleton) return STATUS_DEVICE_PROTOCOL_ERROR;
    status=copy_virtual((PUCHAR)singleton+8,&native_default,sizeof(native_default));
    if (!NT_SUCCESS(status)) return status;
    return native_default && current[0]==native_default && current[1]==native_default ?
        STATUS_SUCCESS:STATUS_DEVICE_BUSY;
}

static NTSTATUS lpac_prepare(Q2Q_MMUI_MEMORY *owner,PUCHAR module,PVOID descriptor)
{
    UCHAR raw[56];
    NTSTATUS status;
    if (owner->LpacAssociation || owner->Published || owner->Released || owner->Poisoned)
        return STATUS_INVALID_DEVICE_STATE;
    if (descriptor!=(PUCHAR)owner->Interface.Header.Context+0x10c8+56*2)
        return STATUS_DEVICE_PROTOCOL_ERROR;
    status=copy_virtual(descriptor,raw,sizeof(raw));
    if (!NT_SUCCESS(status)) return status;
    if (raw[0]!=2 || *(UNALIGNED ULONG *)(raw+4)!=4 ||
            *(UNALIGNED ULONG *)(raw+8)!=3 ||
            *(UNALIGNED PVOID *)(raw+16)!=owner->Interface.Header.Context)
        return STATUS_DEVICE_PROTOCOL_ERROR;
    status=lpac_default_roots(module,descriptor);
    if (!NT_SUCCESS(status)) return status;
    owner->LpacAssociation=((MMUI_ASSOCIATE)callback(owner,0xa0))(owner->Range,descriptor,0);
    if (!owner->LpacAssociation) {
        owner->Poisoned=TRUE;
        return STATUS_UNSUCCESSFUL;
    }
    status=lpac_association_state(owner,1,FALSE);
    if (!NT_SUCCESS(status)) owner->Poisoned=TRUE;
    return status;
}

static NTSTATUS lpac_activate(Q2Q_MMUI_MEMORY *owner)
{
    MMUI_ASSOCIATION_STATE activate=NULL;
    PUCHAR module=NULL;
    ULONG count=0;
    NTSTATUS status;
    if (!owner->Published || owner->Released || owner->Poisoned ||
            !owner->NativeAssociationActive || owner->LpacActive)
        return STATUS_INVALID_DEVICE_STATE;
    status=Q2qGpuBoPowerCheck(owner,&count);
    if (NT_SUCCESS(status)) status=validate_provider(&owner->Interface,&module);
    if (NT_SUCCESS(status)) status=lpac_default_roots(module,
        (PUCHAR)owner->Interface.Header.Context+0x10c8+56*2);
    if (NT_SUCCESS(status)) status=lpac_association_state(owner,1,FALSE);
    if (NT_SUCCESS(status)) status=association_callback(owner,0xb0,0x37170,&activate);
    if (!NT_SUCCESS(status)) return status;
    /* A failure can follow partial native hardware programming. */
    owner->LpacActive=TRUE;
    status=activate(owner->LpacAssociation);
    if (NT_SUCCESS(status)) status=lpac_association_state(owner,0,TRUE);
    if (NT_SUCCESS(status)) status=Q2qGpuBoPowerCheck(owner,&count);
    if (!NT_SUCCESS(status)) owner->Poisoned=TRUE;
    return status;
}

static NTSTATUS lpac_disassociate_before_publication(Q2Q_MMUI_MEMORY *owner)
{
    NTSTATUS status;
    if (!owner->LpacAssociation) return STATUS_SUCCESS;
    if (owner->Published || owner->LpacActive || owner->Released || owner->Poisoned)
        return STATUS_INVALID_DEVICE_STATE;
    status=((MMUI_DISASSOCIATE)callback(owner,0xa8))(owner->LpacAssociation);
    if (!NT_SUCCESS(status)) {
        owner->Poisoned=TRUE;
        return status;
    }
    owner->LpacAssociation=NULL;
    return STATUS_SUCCESS;
}

NTSTATUS Q2qGpuBoLpacAssociationCheck(Q2Q_MMUI_MEMORY *owner)
{
    NTSTATUS status;
    if (!owner || KeGetCurrentIrql()!=PASSIVE_LEVEL) return STATUS_INVALID_PARAMETER;
    if (!owner->LpacActive || owner->Poisoned) return STATUS_INVALID_DEVICE_STATE;
    status=lpac_association_state(owner,0,TRUE);
    if (!NT_SUCCESS(status)) owner->Poisoned=TRUE;
    return status;
}

NTSTATUS Q2qGpuBoAssociationCheck(Q2Q_MMUI_MEMORY *owner)
{
    NTSTATUS status=Q2qGpuBoPrimaryAssociationCheck(owner);
    return NT_SUCCESS(status)?Q2qGpuBoLpacAssociationCheck(owner):status;
}


NTSTATUS Q2qGpuBoActivateAndRetain(Q2Q_MMUI_MEMORY *owner)
{
    NTSTATUS status;
    if (!owner || KeGetCurrentIrql()!=PASSIVE_LEVEL) return STATUS_INVALID_PARAMETER;
    if (owner->Released || owner->Poisoned || IsListEmpty(&owner->Bos))
        return STATUS_INVALID_DEVICE_STATE;
    owner->Published=TRUE;
    status=Q2qGpuBoActivateNative(owner);
    if (NT_SUCCESS(status)) status=lpac_activate(owner);
    if (owner->NativeAssociationActive || owner->LpacActive) owner->Released=TRUE;
    return status;
}

BOOLEAN Q2qMmuiMemoryMustRetain(const Q2Q_MMUI_MEMORY *owner)
{
    return owner != NULL;
}

NTSTATUS Q2qMmuiMemoryClose(Q2Q_MMUI_MEMORY **pointer)
{
    Q2Q_MMUI_MEMORY *owner;
    NTSTATUS status;
    if (!pointer || KeGetCurrentIrql() != PASSIVE_LEVEL) return STATUS_INVALID_PARAMETER;
    owner = *pointer;
    if (!owner) return STATUS_SUCCESS;
    if (owner->Poisoned || owner->Released) return STATUS_INVALID_DEVICE_STATE;
    if (!IsListEmpty(&owner->Bos)) return STATUS_DEVICE_BUSY;
    status = lpac_disassociate_before_publication(owner);
    if (!NT_SUCCESS(status)) return status;
    status = native_association_deactivate(owner);
    if (!NT_SUCCESS(status)) return status;
    if (owner->Association) {
        status = ((MMUI_DISASSOCIATE)callback(owner, 0xa8))(owner->Association);
        if (!NT_SUCCESS(status)) { owner->Poisoned = TRUE; return status; }
        owner->Association = NULL;
    }
    if (owner->Range) {
        status = ((MMUI_FREE_RANGE)callback(owner, 0x58))(owner->Range);
        if (!NT_SUCCESS(status)) { owner->Poisoned = TRUE; return status; }
        owner->Range = NULL;
    }
    status = native_power_release(owner);
    if (!NT_SUCCESS(status)) return status;
    if (owner->Referenced)
        owner->Interface.Header.InterfaceDereference(owner->Interface.Header.Context);
    ObDereferenceObject(owner->File);
    ExFreePoolWithTag(owner, Q2Q_MEMORY_TAG);
    *pointer = NULL;
    return STATUS_SUCCESS;
}

NTSTATUS Q2qMmuiMemoryOpen(PDEVICE_OBJECT device, PFILE_OBJECT file, Q2Q_MMUI_MEMORY **pointer)
{
    Q2Q_MMUI_MEMORY *owner;
    MMUI_INFO *info = NULL;
    PUCHAR module;
    UCHAR descriptor[56], association[0x28];
    ULONG signature = 0, tail = 0, count = 0, index;
    NTSTATUS status, cleanup;
    if (!device || !file || !pointer || *pointer || KeGetCurrentIrql() != PASSIVE_LEVEL)
        return STATUS_INVALID_PARAMETER;
    if (((gpu_bo_current_mair() >> 16) & 255U) != 0x44U)
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    owner = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*owner), Q2Q_MEMORY_TAG);
    if (!owner) return STATUS_INSUFFICIENT_RESOURCES;
    InitializeListHead(&owner->Bos);
    owner->File = file;
    ObReferenceObject(file);
    *pointer = owner;
    status = query_interface(device, &owner->Interface);
    if (!NT_SUCCESS(status)) goto done;
    status = validate_provider(&owner->Interface, &module);
    if (!NT_SUCCESS(status)) {
        /* Query returned a reference but its dereference is untrusted. */
        owner->Poisoned = TRUE;
        goto done;
    }
    owner->Referenced = TRUE;
    status = copy_virtual(owner->Interface.Header.Context, &signature, sizeof(signature));
    if (NT_SUCCESS(status)) status = copy_virtual((PUCHAR)owner->Interface.Header.Context + 0x25b4, &tail, sizeof(tail));
    if (NT_SUCCESS(status)) status = copy_virtual((PUCHAR)owner->Interface.Header.Context + 0x10c4, &count, sizeof(count));
    if (!NT_SUCCESS(status)) goto done;
    if (signature != 0x1a2b3c4d || tail != 0xa1b2c3d4 || count != 5) {
        status = STATUS_DEVICE_PROTOCOL_ERROR; goto done;
    }
    info = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*info), Q2Q_MEMORY_TAG);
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
    status = copy_virtual(info->Records[0].Descriptor, descriptor, sizeof(descriptor));
    if (!NT_SUCCESS(status)) goto done;
    if (descriptor[0] != 0 || *(UNALIGNED ULONG *)(descriptor + 4) != 4 ||
        *(UNALIGNED ULONG *)(descriptor + 8) != 3 ||
        *(UNALIGNED PVOID *)(descriptor + 16) != owner->Interface.Header.Context) {
        status = STATUS_DEVICE_PROTOCOL_ERROR; goto done;
    }
    status = native_power_acquire(owner, module);
    if (!NT_SUCCESS(status)) goto done;
    owner->Range = ((MMUI_CREATE_RANGE)callback(owner, 0x50))(Q2Q_RANGE_START, Q2Q_RANGE_BYTES, 4);
    if (!owner->Range) { status = STATUS_INSUFFICIENT_RESOURCES; goto done; }
    {
        PVOID current[2]={NULL,NULL};
        status=copy_virtual((PUCHAR)info->Records[0].Descriptor+0x18,current,sizeof(current));
        if (!NT_SUCCESS(status)) goto done;
        if (current[0] || current[1]) {
            PVOID singleton=NULL, native_default=NULL;
            status=copy_virtual(module+0x60330,&singleton,sizeof(singleton));
            if (!NT_SUCCESS(status)) goto done;
            if (!singleton) { status=STATUS_DEVICE_PROTOCOL_ERROR; goto done; }
            status=copy_virtual((PUCHAR)singleton+8,&native_default,sizeof(native_default));
            if (!NT_SUCCESS(status)) goto done;
            /* The original B0 callback itself requires this exact native
             * default in the target slot; non-null is not foreign by itself. */
            if (!native_default || current[0]!=native_default || current[1]!=native_default) {
                status=STATUS_DEVICE_BUSY; goto done;
            }
        }
    }
    owner->Association = ((MMUI_ASSOCIATE)callback(owner, 0xa0))(owner->Range, info->Records[0].Descriptor, 0);
    if (!owner->Association) { status = STATUS_UNSUCCESSFUL; goto done; }
    status = copy_virtual(owner->Association, association, sizeof(association));
    if (!NT_SUCCESS(status) || *(UNALIGNED PVOID *)association != owner->Range ||
        *(UNALIGNED PVOID *)(association + 8) != info->Records[0].Descriptor ||
        *(UNALIGNED ULONG *)(association + 0x18) != 0x05060708 ||
        *(UNALIGNED ULONG *)(association + 0x14) != 1) {
        owner->Poisoned = TRUE;
        if (NT_SUCCESS(status)) status = STATUS_DEVICE_PROTOCOL_ERROR;
    }
    if (NT_SUCCESS(status)) status=lpac_prepare(owner,module,info->Records[2].Descriptor);
done:
    if (info) ExFreePoolWithTag(info, Q2Q_MEMORY_TAG);
    if (!NT_SUCCESS(status) && !owner->Poisoned) {
        cleanup = Q2qMmuiMemoryClose(pointer);
        if (!NT_SUCCESS(cleanup)) return cleanup;
    }
    return status;
}

/* Look up without dereferencing an unknown caller pointer. */
static BOOLEAN contains_bo(Q2Q_MMUI_MEMORY *owner, Q2Q_MMUI_BO *bo)
{
    PLIST_ENTRY entry;
    for (entry = owner->Bos.Flink; entry != &owner->Bos; entry = entry->Flink)
        if (CONTAINING_RECORD(entry, Q2Q_MMUI_BO, Link) == bo) return TRUE;
    return FALSE;
}

NTSTATUS Q2qMmuiBoDestroy(Q2Q_MMUI_MEMORY *owner, Q2Q_MMUI_BO **pointer)
{
    Q2Q_MMUI_BO *bo;
    NTSTATUS status;
    if (!owner || !pointer || KeGetCurrentIrql() != PASSIVE_LEVEL) return STATUS_INVALID_PARAMETER;
    bo = *pointer;
    if (!bo) return STATUS_SUCCESS;
    if (owner->Poisoned || owner->Released) return STATUS_INVALID_DEVICE_STATE;
    if (!contains_bo(owner, bo)) return STATUS_INVALID_HANDLE;
    if (bo->Mapped) {
        status = ((MMUI_UNMAP)callback(owner, 0x98))(bo->Allocation);
        if (!NT_SUCCESS(status)) { owner->Poisoned = TRUE; return status; }
        bo->Mapped = FALSE;
    }
    if (bo->Cpu) { MmUnmapLockedPages(bo->Cpu, bo->Mdl); bo->Cpu = NULL; }
    if (bo->Mdl) { MmFreePagesFromMdl(bo->Mdl); ExFreePool(bo->Mdl); bo->Mdl = NULL; }
    if (bo->Allocation) {
        status = ((MMUI_FREE_SUBALLOCATION)callback(owner, 0x78))(bo->Allocation);
        if (!NT_SUCCESS(status)) { owner->Poisoned = TRUE; return status; }
        bo->Allocation = NULL;
    }
    RemoveEntryList(&bo->Link);
    ExFreePoolWithTag(bo, Q2Q_MEMORY_TAG);
    *pointer = NULL;
    return STATUS_SUCCESS;
}

static NTSTATUS gpu_bo_create(Q2Q_MMUI_MEMORY *owner, SIZE_T bytes, ULONG flags, Q2Q_MMUI_BO **pointer)
{
    Q2Q_MMUI_BO *bo;
    PHYSICAL_ADDRESS low, high, skip;
    UCHAR allocation[0x48];
    NTSTATUS status, cleanup;
    PLIST_ENTRY entry;
    if (!owner || !pointer || *pointer || KeGetCurrentIrql() != PASSIVE_LEVEL ||
        bytes == 0 || bytes > Q2Q_RANGE_BYTES || (bytes & (PAGE_SIZE - 1))) return STATUS_INVALID_PARAMETER;
    if (flags!=0x161U && !(flags==0x2e1U && bytes==40960) &&
            !(flags==0x261U && bytes==32768)) return STATUS_INVALID_PARAMETER;
    if (owner->Poisoned || owner->Released || !owner->Referenced || !owner->Range || !owner->Association)
        return STATUS_INVALID_DEVICE_STATE;
    bo = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*bo), Q2Q_MEMORY_TAG);
    if (!bo) return STATUS_INSUFFICIENT_RESOURCES;
    bo->Bytes = bytes;
    bo->NativeFlags = flags;
    InsertTailList(&owner->Bos, &bo->Link);
    *pointer = bo;
    bo->Allocation = ((MMUI_SUBALLOCATE)callback(owner, 0x60))(owner->Range, bytes, flags);
    if (!bo->Allocation) { status = STATUS_INSUFFICIENT_RESOURCES; goto done; }
    status = copy_virtual(bo->Allocation, allocation, sizeof(allocation));
    if (!NT_SUCCESS(status) || *(UNALIGNED PVOID *)allocation != owner->Range ||
        *(UNALIGNED ULONG *)(allocation + 0x38) != 0x04030201 ||
        *(UNALIGNED ULONGLONG *)(allocation + 0x30) != bytes) goto invalid_layout;
    bo->Iova = *(UNALIGNED ULONGLONG *)(allocation + 0x10);
    if ((bo->Iova & (PAGE_SIZE - 1)) || bo->Iova < Q2Q_RANGE_START ||
        bo->Iova > Q2Q_RANGE_START + Q2Q_RANGE_BYTES - bytes) goto invalid_layout;
    for (entry = owner->Bos.Flink; entry != &owner->Bos; entry = entry->Flink) {
        Q2Q_MMUI_BO *other = CONTAINING_RECORD(entry, Q2Q_MMUI_BO, Link);
        if (other != bo && bo->Iova < other->Iova + other->Bytes && other->Iova < bo->Iova + bytes)
            goto invalid_layout;
    }
    low.QuadPart = 0; high.QuadPart = MAXLONGLONG; skip.QuadPart = 0;
    bo->Mdl = MmAllocatePagesForMdlEx(low, high, skip, bytes, MmNonCached, MM_ALLOCATE_FULLY_REQUIRED);
    if (!bo->Mdl) { status = STATUS_INSUFFICIENT_RESOURCES; goto done; }
    if (MmGetMdlByteCount(bo->Mdl) != bytes || MmGetMdlByteOffset(bo->Mdl) != 0) {
        status = STATUS_DEVICE_PROTOCOL_ERROR; goto done;
    }
    bo->Cpu = MmMapLockedPagesSpecifyCache(bo->Mdl, KernelMode, MmNonCached, NULL, FALSE,
        NormalPagePriority | MdlMappingNoExecute);
    if (!bo->Cpu) { status = STATUS_INSUFFICIENT_RESOURCES; goto done; }
    RtlZeroMemory(bo->Cpu, bytes);
    KeMemoryBarrier();
    status = ((MMUI_MAP_MDL)callback(owner, 0x90))(bo->Allocation, bo->Mdl);
    if (!NT_SUCCESS(status)) { owner->Poisoned = TRUE; return status; }
    bo->Mapped = TRUE;
    return STATUS_SUCCESS;
invalid_layout:
    owner->Poisoned = TRUE;
    return NT_SUCCESS(status) ? STATUS_DEVICE_PROTOCOL_ERROR : status;
done:
    cleanup = Q2qMmuiBoDestroy(owner, pointer);
    return NT_SUCCESS(cleanup) ? status : cleanup;
}

NTSTATUS Q2qMmuiBoView(Q2Q_MMUI_MEMORY *owner, Q2Q_MMUI_BO *bo,
                     PVOID *cpu, ULONGLONG *iova, SIZE_T *bytes)
{
    if (!owner || !cpu || !iova || !bytes || KeGetCurrentIrql() != PASSIVE_LEVEL)
        return STATUS_INVALID_PARAMETER;
    *cpu = NULL; *iova = 0; *bytes = 0;
    if (owner->Poisoned || owner->Released) return STATUS_INVALID_DEVICE_STATE;
    if (!contains_bo(owner, bo)) return STATUS_INVALID_HANDLE;
    if (!bo->Mapped || !bo->Cpu || !bo->Mdl) return STATUS_INVALID_DEVICE_STATE;
    *cpu = bo->Cpu; *iova = bo->Iova; *bytes = bo->Bytes;
    return STATUS_SUCCESS;
}

NTSTATUS Q2qGpuBoMemoryContract(Q2Q_MMUI_MEMORY *owner, Q2Q_MMUI_BO *bo, ULONGLONG *mair)
{
    ULONG flags=0;
    NTSTATUS status;
    if (!owner || !mair || KeGetCurrentIrql()!=PASSIVE_LEVEL) return STATUS_INVALID_PARAMETER;
    *mair=gpu_bo_current_mair();
    if (owner->Poisoned || !owner->NativePowerHeld || !contains_bo(owner,bo))
        return STATUS_INVALID_DEVICE_STATE;
    if (!bo->Mapped || !bo->Mdl || !bo->Cpu || MmGetMdlByteCount(bo->Mdl)!=bo->Bytes ||
            MmGetMdlByteOffset(bo->Mdl) || ((*mair>>16)&255U)!=0x44U)
        return STATUS_DEVICE_PROTOCOL_ERROR;
    status=copy_virtual((PUCHAR)bo->Allocation+0x28,&flags,sizeof(flags));
    if (!NT_SUCCESS(status)) return status;
    return flags==bo->NativeFlags && (flags==0x161U || (flags==0x2e1U && bo->Bytes==40960) ||
        (flags==0x261U && bo->Bytes==32768))
        ? STATUS_SUCCESS : STATUS_DEVICE_PROTOCOL_ERROR;
}

NTSTATUS Q2qMmuiBoCreate(Q2Q_MMUI_MEMORY *owner, SIZE_T bytes, Q2Q_MMUI_BO **pointer)
{
    return gpu_bo_create(owner,bytes,0x161U,pointer);
}
NTSTATUS Q2qGpuBoCreateSqe(Q2Q_MMUI_MEMORY *owner, Q2Q_MMUI_BO **pointer)
{
    return gpu_bo_create(owner,40960,0x2e1U,pointer);
}

NTSTATUS Q2qGpuBoCreateRing(Q2Q_MMUI_MEMORY *owner,Q2Q_MMUI_BO **pointer)
{
    return gpu_bo_create(owner,32768,0x261U,pointer);
}

/* SPDX-License-Identifier: GPL-2.0-only
 * Read-only native recorder snapshot through the retained original MMUI owner.
 * Slot/handle offsets are pinned to original qcsmmu instructions, not old VAs.
 */
NTSTATUS Q2qGpuBoReadNativeIfr(Q2Q_MMUI_MEMORY *owner,PVOID buffer,SIZE_T bytes,ULONGLONG *address)
{
    PUCHAR module=NULL;
    PVOID control=NULL,log=NULL,again=NULL;
    ULONG count=0,i;
    UCHAR cursors[4];
    PUCHAR data=buffer;
    NTSTATUS status;
    static const UCHAR name[10]={'D','r','i','v','e','r','L','o','g',0};
    if (!owner || !buffer || !address || bytes!=4096 || KeGetCurrentIrql()!=PASSIVE_LEVEL)
        return STATUS_INVALID_PARAMETER;
    *address=0;
    RtlZeroMemory(buffer,bytes);
    if (!owner->Referenced || !owner->File || !owner->NativeAssociationActive)
        return STATUS_INVALID_DEVICE_STATE;
    status=Q2qGpuBoPowerCheck(owner,&count);
    if (!NT_SUCCESS(status)) return status;
    status=Q2qGpuBoAssociationCheck(owner);
    if (!NT_SUCCESS(status)) return status;
    status=validate_provider(&owner->Interface,&module);
    if (!NT_SUCCESS(status)) return status;
    status=copy_virtual(module+0x5d278,&control,sizeof(control));
    if (!NT_SUCCESS(status)) return status;
    if (!control) return STATUS_DEVICE_NOT_READY;
    status=copy_virtual((PUCHAR)control+0x40,&log,sizeof(log));
    if (!NT_SUCCESS(status)) return status;
    if (!log || ((ULONG_PTR)log&7U) || (ULONGLONG)(ULONG_PTR)log>~0ULL-4096)
        return STATUS_DEVICE_PROTOCOL_ERROR;
    *address=(ULONGLONG)(ULONG_PTR)log;
    status=copy_virtual(log,buffer,bytes);
    if (!NT_SUCCESS(status)) return status;
    for (i=0;i<sizeof(name);++i) if (data[i]!=name[i]) return STATUS_DEVICE_PROTOCOL_ERROR;
    if (data[0x1c]!='W' || data[0x1d]!='P' || data[0x1e]!='L' || data[0x1f]!='g' ||
            *(UNALIGNED ULONGLONG *)(data+0x90)!=*address+0xa8 ||
            *(UNALIGNED ULONG *)(data+0x98)!=4096-0xa8 ||
            ((ULONG)data[0x9c]|((ULONG)data[0x9d]<<8))>4096-0xa8 ||
            ((ULONG)data[0x9e]|((ULONG)data[0x9f]<<8))>=4096-0xa8)
        return STATUS_DEVICE_PROTOCOL_ERROR;
    status=copy_virtual(module+0x5d278,&again,sizeof(again));
    if (!NT_SUCCESS(status)) return status;
    if (again!=control) return STATUS_DEVICE_BUSY;
    status=copy_virtual((PUCHAR)control+0x40,&again,sizeof(again));
    if (!NT_SUCCESS(status)) return status;
    if (again!=log) return STATUS_DEVICE_BUSY;
    status=copy_virtual((PUCHAR)log+0x9c,cursors,sizeof(cursors));
    if (!NT_SUCCESS(status)) return status;
    for (i=0;i<sizeof(cursors);++i)
        if (cursors[i]!=data[0x9c+i]) return STATUS_DEVICE_BUSY;
    return STATUS_SUCCESS;
}
