/* SPDX-License-Identifier: GPL-2.0-only
 * wddm5: buffer objects created AFTER the native CB0 association is active.
 *
 * The verified BO owner (build/q2q-gpu-bo-nc-20261113T062100167132Z/q2q_gpu_bo_nc.c, compiled
 * here unchanged, in this translation unit) refuses every creation once the association is
 * active and retained: its buffers were all made before activation. A user-mode driver needs
 * buffers while the GPU runs, so this file adds the same creation sequence for the active
 * state - MMUI suballocation in the same 2 MiB range, own non-cached pages, kernel view,
 * MMUI map - and the inverse, plus access to the MDL for a user-mode view. The range, the
 * flags (0x161), the layout checks and the provider callbacks are the owner's own.
 * Whether the provider maps into an active association is what the wddm5 trial measures.
 */
#include "q2q_gpu_bo_nc_range.c.inc"

static NTSTATUS live_release(Q2Q_MMUI_MEMORY *owner, Q2Q_MMUI_BO *bo)
{
    NTSTATUS status;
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
    return STATUS_SUCCESS;
}

/* The owner's gpu_bo_create for the active, retained association; flags 0x161 only. */
/* wddm96: the thread creating an MSM_BO_CACHED buffer (q2q_msm_gem_new, engine lock held); every other
 * creation stays write-combined. */
PETHREAD volatile Q2qLiveCachedThread;

NTSTATUS Q2qGpuBoCreateLive(Q2Q_MMUI_MEMORY *owner, SIZE_T bytes, Q2Q_MMUI_BO **pointer)
{
    Q2Q_MMUI_BO *bo;
    PHYSICAL_ADDRESS low, high, skip;
    UCHAR allocation[0x48];
    NTSTATUS status;
    PLIST_ENTRY entry;
    if (!owner || !pointer || *pointer || KeGetCurrentIrql() != PASSIVE_LEVEL ||
        bytes == 0 || bytes > Q2Q_RANGE_BYTES || (bytes & (PAGE_SIZE - 1))) return STATUS_INVALID_PARAMETER;
    if (owner->Poisoned || !owner->Released || !owner->NativeAssociationActive || !owner->Referenced ||
        !owner->Range || !owner->Association) return STATUS_INVALID_DEVICE_STATE;
    bo = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*bo), Q2Q_MEMORY_TAG);
    if (!bo) return STATUS_INSUFFICIENT_RESOURCES;
    bo->Bytes = bytes;
    bo->NativeFlags = Q2Q_BO_FLAGS;
    InsertTailList(&owner->Bos, &bo->Link);
    bo->Allocation = ((MMUI_SUBALLOCATE)callback(owner, 0x60))(owner->Range, bytes, Q2Q_BO_FLAGS);
    if (!bo->Allocation) { status = STATUS_INSUFFICIENT_RESOURCES; goto undo; }
    status = copy_virtual(bo->Allocation, allocation, sizeof(allocation));
    if (!NT_SUCCESS(status) || *(UNALIGNED PVOID *)allocation != owner->Range ||
        *(UNALIGNED ULONG *)(allocation + 0x38) != 0x04030201 ||
        *(UNALIGNED ULONGLONG *)(allocation + 0x30) != bytes) {
        if (NT_SUCCESS(status)) status = STATUS_DEVICE_PROTOCOL_ERROR;
        goto undo;
    }
    bo->Iova = *(UNALIGNED ULONGLONG *)(allocation + 0x10);
    if ((bo->Iova & (PAGE_SIZE - 1)) || bo->Iova < Q2Q_RANGE_START ||
        bo->Iova > Q2Q_RANGE_START + Q2Q_RANGE_BYTES - bytes) { status = STATUS_DEVICE_PROTOCOL_ERROR; goto undo; }
    for (entry = owner->Bos.Flink; entry != &owner->Bos; entry = entry->Flink) {
        Q2Q_MMUI_BO *other = CONTAINING_RECORD(entry, Q2Q_MMUI_BO, Link);
        if (other != bo && bo->Iova < other->Iova + other->Bytes && other->Iova < bo->Iova + bytes) {
            status = STATUS_DEVICE_PROTOCOL_ERROR;
            goto undo;
        }
    }
    low.QuadPart = 0; high.QuadPart = MAXLONGLONG; skip.QuadPart = 0;
    {   /* wddm96 */
    MEMORY_CACHING_TYPE cache = Q2qLiveCachedThread == PsGetCurrentThread() ? MmCached : MmWriteCombined;
    bo->Mdl = MmAllocatePagesForMdlEx(low, high, skip, bytes, cache, MM_ALLOCATE_FULLY_REQUIRED);
    if (!bo->Mdl) { status = STATUS_INSUFFICIENT_RESOURCES; goto undo; }
    if (MmGetMdlByteCount(bo->Mdl) != bytes || MmGetMdlByteOffset(bo->Mdl) != 0) {
        status = STATUS_DEVICE_PROTOCOL_ERROR; goto undo;
    }
    bo->Cpu = MmMapLockedPagesSpecifyCache(bo->Mdl, KernelMode, cache, NULL, FALSE,
        NormalPagePriority | MdlMappingNoExecute);
    if (!bo->Cpu) { status = STATUS_INSUFFICIENT_RESOURCES; goto undo; }
    RtlZeroMemory(bo->Cpu, bytes);
    if (cache == MmCached) KeFlushIoBuffers(bo->Mdl, FALSE, TRUE); /* the zeros reach memory first */
    }
    KeMemoryBarrier();
    status = ((MMUI_MAP_MDL)callback(owner, 0x90))(bo->Allocation, bo->Mdl);
    if (!NT_SUCCESS(status)) goto undo;
    bo->Mapped = TRUE;
    *pointer = bo;
    return STATUS_SUCCESS;
undo:
    {
        /* Nothing of this buffer was published to the GPU: release what exists. */
        NTSTATUS cleanup = live_release(owner, bo);
        return NT_SUCCESS(cleanup) ? status : cleanup;
    }
}

/* Unmap from the active association and free. The caller guarantees the GPU is idle and
 * that no command stream still names the buffer. */
NTSTATUS Q2qGpuBoDestroyLive(Q2Q_MMUI_MEMORY *owner, Q2Q_MMUI_BO **pointer)
{
    NTSTATUS status;
    if (!owner || !pointer || KeGetCurrentIrql() != PASSIVE_LEVEL) return STATUS_INVALID_PARAMETER;
    if (!*pointer) return STATUS_SUCCESS;
    if (owner->Poisoned || !owner->Released) return STATUS_INVALID_DEVICE_STATE;
    if (!contains_bo(owner, *pointer)) return STATUS_INVALID_HANDLE;
    status = live_release(owner, *pointer);
    if (NT_SUCCESS(status)) *pointer = NULL;
    return status;
}

/* View of a live buffer that does not depend on the pre-activation state flag. */
NTSTATUS Q2qGpuBoLiveView(Q2Q_MMUI_MEMORY *owner, Q2Q_MMUI_BO *bo, PVOID *cpu, ULONGLONG *iova,
    SIZE_T *bytes, PMDL *mdl)
{
    if (!owner || !cpu || !iova || !bytes || !mdl || KeGetCurrentIrql() != PASSIVE_LEVEL)
        return STATUS_INVALID_PARAMETER;
    *cpu = NULL; *iova = 0; *bytes = 0; *mdl = NULL;
    if (owner->Poisoned) return STATUS_INVALID_DEVICE_STATE;
    if (!contains_bo(owner, bo)) return STATUS_INVALID_HANDLE;
    if (!bo->Mapped || !bo->Cpu || !bo->Mdl) return STATUS_INVALID_DEVICE_STATE;
    *cpu = bo->Cpu; *iova = bo->Iova; *bytes = bo->Bytes; *mdl = bo->Mdl;
    return STATUS_SUCCESS;
}

/* wddm39: GPU view of pages this owner does not own (the VidMm aperture pages of a standard allocation).
 * The same suballocation in the same range, flags 0x161, layout checks and provider callbacks (0x60 suballocate,
 * 0x90 map MDL, 0x98 unmap, 0x78 free) as Q2qGpuBoCreateLive, but no page is allocated, viewed or zeroed here: the
 * caller's locked MDL is mapped as it is and stays the caller's. The inverse unmaps and frees the suballocation
 * only. The caller keeps the MDL locked until the unmap returns and guarantees that no command stream still names
 * the range (synchronous submissions under the engine lock). */
NTSTATUS Q2qGpuForeignMap(Q2Q_MMUI_MEMORY *owner, PMDL mdl, PVOID *handle, ULONGLONG *iovaOut)
{
    UCHAR allocation[0x48];
    PVOID suballocation;
    SIZE_T bytes;
    ULONGLONG iova;
    NTSTATUS status;
    PLIST_ENTRY entry;
    if (!owner || !mdl || !handle || !iovaOut || KeGetCurrentIrql() != PASSIVE_LEVEL) return STATUS_INVALID_PARAMETER;
    *handle = NULL;
    *iovaOut = 0;
    bytes = MmGetMdlByteCount(mdl);
    if (!bytes || (bytes & (PAGE_SIZE - 1)) || MmGetMdlByteOffset(mdl) || bytes > Q2Q_RANGE_BYTES ||
        !(mdl->MdlFlags & MDL_PAGES_LOCKED)) return STATUS_INVALID_PARAMETER;
    if (owner->Poisoned || !owner->Released || !owner->NativeAssociationActive || !owner->Referenced ||
        !owner->Range || !owner->Association) return STATUS_INVALID_DEVICE_STATE;
    suballocation = ((MMUI_SUBALLOCATE)callback(owner, 0x60))(owner->Range, bytes, Q2Q_BO_FLAGS);
    if (!suballocation) return STATUS_INSUFFICIENT_RESOURCES;
    status = copy_virtual(suballocation, allocation, sizeof(allocation));
    if (!NT_SUCCESS(status) || *(UNALIGNED PVOID *)allocation != owner->Range ||
        *(UNALIGNED ULONG *)(allocation + 0x38) != 0x04030201 ||
        *(UNALIGNED ULONGLONG *)(allocation + 0x30) != bytes) {
        if (NT_SUCCESS(status)) status = STATUS_DEVICE_PROTOCOL_ERROR;
        goto undo;
    }
    iova = *(UNALIGNED ULONGLONG *)(allocation + 0x10);
    if ((iova & (PAGE_SIZE - 1)) || iova < Q2Q_RANGE_START || iova > Q2Q_RANGE_START + Q2Q_RANGE_BYTES - bytes) {
        status = STATUS_DEVICE_PROTOCOL_ERROR;
        goto undo;
    }
    for (entry = owner->Bos.Flink; entry != &owner->Bos; entry = entry->Flink) {
        Q2Q_MMUI_BO *other = CONTAINING_RECORD(entry, Q2Q_MMUI_BO, Link);
        if (iova < other->Iova + other->Bytes && other->Iova < iova + bytes) {
            status = STATUS_DEVICE_PROTOCOL_ERROR;
            goto undo;
        }
    }
    KeMemoryBarrier();
    status = ((MMUI_MAP_MDL)callback(owner, 0x90))(suballocation, mdl);
    if (!NT_SUCCESS(status)) goto undo;
    *handle = suballocation;
    *iovaOut = iova;
    return STATUS_SUCCESS;
undo:
    {
        /* Nothing was mapped for the GPU: the suballocation alone is returned. */
        NTSTATUS cleanup = ((MMUI_FREE_SUBALLOCATION)callback(owner, 0x78))(suballocation);
        if (!NT_SUCCESS(cleanup)) { owner->Poisoned = TRUE; return cleanup; }
        return status;
    }
}

NTSTATUS Q2qGpuForeignUnmap(Q2Q_MMUI_MEMORY *owner, PVOID handle)
{
    NTSTATUS status;
    if (!owner || !handle || KeGetCurrentIrql() != PASSIVE_LEVEL) return STATUS_INVALID_PARAMETER;
    if (owner->Poisoned) return STATUS_INVALID_DEVICE_STATE;
    status = ((MMUI_UNMAP)callback(owner, 0x98))(handle);
    if (!NT_SUCCESS(status)) { owner->Poisoned = TRUE; return status; }
    status = ((MMUI_FREE_SUBALLOCATION)callback(owner, 0x78))(handle);
    if (!NT_SUCCESS(status)) owner->Poisoned = TRUE;
    return status;
}
/* wddm69 (appended to the live-range translation unit by the recipe, scripts/q2q_wddm_scan_contig.inc explains):
 * Q2qGpuBoCreateLive with physically contiguous pages below 4 GiB, for the display controller. */
static BOOLEAN q2q_scan_mdl_contiguous(PMDL mdl, SIZE_T bytes, ULONG *pa)
{
    PPFN_NUMBER pfn = MmGetMdlPfnArray(mdl);
    SIZE_T pages = bytes >> PAGE_SHIFT, i;
    if (!pages || MmGetMdlByteCount(mdl) < bytes) return FALSE;
    for (i = 1; i < pages; ++i) if (pfn[i] != pfn[0] + i) return FALSE;
    if (((ULONGLONG)(pfn[0] + pages) << PAGE_SHIFT) > 0x100000000ULL) return FALSE;
    if (pa) *pa = (ULONG)((ULONGLONG)pfn[0] << PAGE_SHIFT);
    return TRUE;
}

NTSTATUS Q2qGpuBoCreateLiveContig(Q2Q_MMUI_MEMORY *owner, SIZE_T bytes, Q2Q_MMUI_BO **pointer)
{
    Q2Q_MMUI_BO *bo;
    PHYSICAL_ADDRESS low, high, skip;
    UCHAR allocation[0x48];
    NTSTATUS status;
    PLIST_ENTRY entry;
    if (!owner || !pointer || *pointer || KeGetCurrentIrql() != PASSIVE_LEVEL ||
        bytes == 0 || bytes > Q2Q_RANGE_BYTES || (bytes & (PAGE_SIZE - 1))) return STATUS_INVALID_PARAMETER;
    if (owner->Poisoned || !owner->Released || !owner->NativeAssociationActive || !owner->Referenced ||
        !owner->Range || !owner->Association) return STATUS_INVALID_DEVICE_STATE;
    bo = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*bo), Q2Q_MEMORY_TAG);
    if (!bo) return STATUS_INSUFFICIENT_RESOURCES;
    bo->Bytes = bytes;
    bo->NativeFlags = Q2Q_BO_FLAGS;
    InsertTailList(&owner->Bos, &bo->Link);
    bo->Allocation = ((MMUI_SUBALLOCATE)callback(owner, 0x60))(owner->Range, bytes, Q2Q_BO_FLAGS);
    if (!bo->Allocation) { status = STATUS_INSUFFICIENT_RESOURCES; goto undo; }
    status = copy_virtual(bo->Allocation, allocation, sizeof(allocation));
    if (!NT_SUCCESS(status) || *(UNALIGNED PVOID *)allocation != owner->Range ||
        *(UNALIGNED ULONG *)(allocation + 0x38) != 0x04030201 ||
        *(UNALIGNED ULONGLONG *)(allocation + 0x30) != bytes) {
        if (NT_SUCCESS(status)) status = STATUS_DEVICE_PROTOCOL_ERROR;
        goto undo;
    }
    bo->Iova = *(UNALIGNED ULONGLONG *)(allocation + 0x10);
    if ((bo->Iova & (PAGE_SIZE - 1)) || bo->Iova < Q2Q_RANGE_START ||
        bo->Iova > Q2Q_RANGE_START + Q2Q_RANGE_BYTES - bytes) { status = STATUS_DEVICE_PROTOCOL_ERROR; goto undo; }
    for (entry = owner->Bos.Flink; entry != &owner->Bos; entry = entry->Flink) {
        Q2Q_MMUI_BO *other = CONTAINING_RECORD(entry, Q2Q_MMUI_BO, Link);
        if (other != bo && bo->Iova < other->Iova + other->Bytes && other->Iova < bo->Iova + bytes) {
            status = STATUS_DEVICE_PROTOCOL_ERROR;
            goto undo;
        }
    }
    low.QuadPart = 0; high.QuadPart = 0xFFFFFFFFLL; skip.QuadPart = 0;
    bo->Mdl = MmAllocatePagesForMdlEx(low, high, skip, bytes, MmWriteCombined,
        MM_ALLOCATE_FULLY_REQUIRED | MM_ALLOCATE_PREFER_CONTIGUOUS);
    if (!bo->Mdl) { status = STATUS_INSUFFICIENT_RESOURCES; goto undo; }
    if (MmGetMdlByteCount(bo->Mdl) != bytes || MmGetMdlByteOffset(bo->Mdl) != 0) {
        status = STATUS_DEVICE_PROTOCOL_ERROR; goto undo;
    }
    if (!q2q_scan_mdl_contiguous(bo->Mdl, bytes, NULL)) { status = STATUS_CONFLICTING_ADDRESSES; goto undo; }
    bo->Cpu = MmMapLockedPagesSpecifyCache(bo->Mdl, KernelMode, MmWriteCombined, NULL, FALSE,
        NormalPagePriority | MdlMappingNoExecute);
    if (!bo->Cpu) { status = STATUS_INSUFFICIENT_RESOURCES; goto undo; }
    RtlZeroMemory(bo->Cpu, bytes);
    KeMemoryBarrier();
    status = ((MMUI_MAP_MDL)callback(owner, 0x90))(bo->Allocation, bo->Mdl);
    if (!NT_SUCCESS(status)) goto undo;
    bo->Mapped = TRUE;
    *pointer = bo;
    return STATUS_SUCCESS;
undo:
    {
        NTSTATUS cleanup = live_release(owner, bo);
        return NT_SUCCESS(cleanup) ? status : cleanup;
    }
}

/* wddm72 (appended to the live-range translation unit by the recipe, after the wddm69 contiguous variant;
 * scripts/q2q_wddm_scan_adopt.inc explains): a live buffer that DWM flips gets one entry of the contiguous scanout
 * pool as its pages, at the SAME GPU address. The user-mode driver reads a buffer's GPU address once, at creation
 * (fd_bo_init_common -> MSM_INFO_GET_IOVA), so the suballocation is kept and only its page mapping changes: the MMUI
 * unmap (0x98) of the suballocation, then the MMUI map (0x90) of the caller's locked pool MDL. If that map fails the
 * original MDL is mapped back. The original pages and their kernel view are handed back to the caller, which keeps
 * them until the buffer is released (no page is freed while a stale GPU translation could still name it).
 * The caller holds the engine lock (no submission can be built), has checked that the buffer's last submission
 * retired and that no user view exists, and has copied the contents. */
NTSTATUS Q2qGpuBoAdoptPages(Q2Q_MMUI_MEMORY *owner, Q2Q_MMUI_BO *bo, PMDL mdl, PVOID cpu, PMDL *oldMdl, PVOID *oldCpu)
{
    NTSTATUS status, back;
    if (!owner || !bo || !mdl || !cpu || !oldMdl || !oldCpu || KeGetCurrentIrql() != PASSIVE_LEVEL)
        return STATUS_INVALID_PARAMETER;
    *oldMdl = NULL;
    *oldCpu = NULL;
    if (owner->Poisoned || !owner->Released || !owner->NativeAssociationActive) return STATUS_INVALID_DEVICE_STATE;
    if (!contains_bo(owner, bo)) return STATUS_INVALID_HANDLE;
    if (!bo->Mapped || !bo->Allocation || !bo->Mdl || !bo->Cpu || MmGetMdlByteCount(mdl) != bo->Bytes ||
        MmGetMdlByteOffset(mdl) || !(mdl->MdlFlags & MDL_PAGES_LOCKED)) return STATUS_INVALID_PARAMETER;
    status = ((MMUI_UNMAP)callback(owner, 0x98))(bo->Allocation);
    if (!NT_SUCCESS(status)) { owner->Poisoned = TRUE; return status; }
    bo->Mapped = FALSE;
    KeMemoryBarrier();
    status = ((MMUI_MAP_MDL)callback(owner, 0x90))(bo->Allocation, mdl);
    if (!NT_SUCCESS(status)) {
        back = ((MMUI_MAP_MDL)callback(owner, 0x90))(bo->Allocation, bo->Mdl);
        if (NT_SUCCESS(back)) bo->Mapped = TRUE;
        else owner->Poisoned = TRUE;
        return status;
    }
    bo->Mapped = TRUE;
    *oldMdl = bo->Mdl;
    *oldCpu = bo->Cpu;
    bo->Mdl = mdl;
    bo->Cpu = cpu;
    return STATUS_SUCCESS;
}

/* Release of an adopted buffer: unmap and free the suballocation, then free the ORIGINAL pages and their kernel view
 * (exactly what live_release frees for a normal live buffer); the pool MDL and pool memory stay the caller's.
 * The caller guarantees that no command stream still names the buffer (as for Q2qGpuBoDestroyLive). */
NTSTATUS Q2qGpuBoReleaseAdopted(Q2Q_MMUI_MEMORY *owner, Q2Q_MMUI_BO **pointer, PMDL oldMdl, PVOID oldCpu)
{
    Q2Q_MMUI_BO *bo;
    NTSTATUS status;
    if (!owner || !pointer || KeGetCurrentIrql() != PASSIVE_LEVEL) return STATUS_INVALID_PARAMETER;
    if (!*pointer) return STATUS_SUCCESS;
    if (owner->Poisoned || !owner->Released) return STATUS_INVALID_DEVICE_STATE;
    bo = *pointer;
    if (!contains_bo(owner, bo)) return STATUS_INVALID_HANDLE;
    if (bo->Mapped) {
        status = ((MMUI_UNMAP)callback(owner, 0x98))(bo->Allocation);
        if (!NT_SUCCESS(status)) { owner->Poisoned = TRUE; return status; }
        bo->Mapped = FALSE;
    }
    if (bo->Allocation) {
        status = ((MMUI_FREE_SUBALLOCATION)callback(owner, 0x78))(bo->Allocation);
        if (!NT_SUCCESS(status)) { owner->Poisoned = TRUE; return status; }
        bo->Allocation = NULL;
    }
    if (oldCpu && oldMdl) MmUnmapLockedPages(oldCpu, oldMdl);
    if (oldMdl) { MmFreePagesFromMdl(oldMdl); ExFreePool(oldMdl); }
    bo->Cpu = NULL;
    bo->Mdl = NULL;
    RemoveEntryList(&bo->Link);
    ExFreePoolWithTag(bo, Q2Q_MEMORY_TAG);
    *pointer = NULL;
    return STATUS_SUCCESS;
}
