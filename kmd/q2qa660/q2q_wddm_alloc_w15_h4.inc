/* SPDX-License-Identifier: GPL-2.0-only
 * wddm135: q2q_wddm_alloc_w14.inc with the CPU view of a standard allocation removed only after the engine lock and the scan lock were held (scripts/derive/unmap_lock_135.py).
 * wddm130: q2q_wddm_alloc_w13.inc with DescribeAllocation of a cover (source 1) primary at the cover's committed rate (scripts/derive/describe_rate_130.py).
 * wddm64: q2q_wddm_alloc_w12.inc with DescribeAllocation at the refresh rate of the committed mode (scripts/derive/alloc_w13_64.py).
 * wddm62: q2q_wddm_alloc_w11.inc with DescribeAllocation at the refresh rate of the mode (scripts/derive/alloc_w12_62.py).
 * wddm61: q2q_wddm_alloc_w10.inc + GPU scanout copy into the firmware framebuffer (scripts/derive/alloc_w11_61.py).
 * wddm55: q2q_wddm_alloc_w9.inc with markers done at retirement and CPU copies after the GPU work (scripts/derive/alloc_w10_55.py).
 * wddm43: q2q_wddm_alloc_w8.inc with GRAS_2D_SRC_* coordinates << 8 (scripts/derive/alloc_w9_43.py).
 * wddm42: q2q_wddm_alloc_w7.inc + RB_DBG_ECO_CNTL / WFI around CP_BLIT, UCHE invalidate, sample diagnostics
 * (scripts/derive/alloc_w8_42.py).
 * wddm41: q2q_wddm_alloc_w6.inc + blt copies by the 2D engine (CP_BLIT, turnip r2d sequence) into GPU views of
 * aperture pages or buffer objects (scripts/derive/alloc_w7_41.py).
 * wddm40: q2q_wddm_alloc_w5.inc without aperture GPU copies (CP_MEMCPY ~45 MB/s) and with the CPU copy of large
 * blts split over 4 threads (scripts/derive/alloc_w6_40.py).
 * wddm39: q2q_wddm_alloc_w4.inc + GPU view of the aperture pages of standard allocations, so that blt presents
 * into dxgkrnl staging surfaces are copied by the GPU (scripts/derive/alloc_w5_39.py).
 * wddm36: q2q_wddm_alloc_w3.inc + GPU copy of blt presents with CP_MEMCPY (scripts/derive/alloc_w4_36.py).
 * wddm35: q2q_wddm_alloc_w2.inc + scheduler markers (scripts/derive/alloc_w3_35.py): a 16-byte marker rendered
 * by the user-mode driver before each msm submission keeps its DMA packet on the engine until that submission has
 * returned, so that the GPU scheduler (and Task Manager) accounts the engine time.
 * wddm29: q2q_wddm_alloc_diag.inc + the WDDM 2.0 allocation contract (scripts/derive/alloc_w2_29.py): allocations
 * are registered under an id stamped into their private data; OpenAllocation answers from it (DxgkCbGetHandleData
 * returns NULL on a WDDM 2.0 adapter); Present takes only registered operands from the layout it is given.
 * wddm26: q2q_wddm_alloc_ref.inc + records (scripts/derive/alloc_diag26.py).
 * wddm10: WDDM allocations and Present for the render-only adapter, in the model of the
 * reference miniport of the user-mode driver (build/q2q-topaz-render-source-bfe5c15/
 * drivers/TopazGpuW/ddi.c: TgCreateAllocation, TgDescribeAllocation,
 * TgGetStandardAllocationDriverData, TgOpenAllocation, TgPresent, TgBuildPagingBuffer and
 * the blt of eng.c). Private data of an allocation is struct topazgpu_alloc: an allocation of
 * the user-mode driver names the buffer object (msm layer) that holds its pixels; a standard
 * allocation of dxgkrnl (staging, shadow, GDI) has no buffer object and lives in the pages
 * VidMm maps into the aperture segment, which this file maps for the CPU at
 * MAP_APERTURE_SEGMENT. The aperture segment is VidMm accounting only: none of it is
 * programmed into the GPU. Present builds one command in the DMA private data; the copy is
 * done by the CPU in a system thread, in submission order, before the fence is reported.
 * No GPU register is read or written here.
 * wddm16 (q2q_wddm_alloc_disp.inc): the scanned-out primary is copied to the firmware framebuffer
 * (q2q_wddm_disp.inc); GDI texture surfaces get a buffer object so that the desktop compositor can
 * sample them through the user-mode driver (reference ddi.c v0.32); a preemption request empties
 * the copy queue in the copy thread before it is reported.
 */
#define Q2Q_WA_MAGIC 0x61773271U
#define Q2Q_WA_OP_NOP 0U
#define Q2Q_WA_OP_BLT 1U
#define Q2Q_WA_OP_FILL 2U
#define Q2Q_WA_OP_MARKER 3U /* wddm35 */
#define Q2Q_WA_QUEUE 64U
#define Q2Q_WA_ITEM_CMDS 4U
#define Q2Q_WA_DETAIL 40

typedef struct _Q2Q_WA_ALLOC {
    ULONG Magic;
    struct topazgpu_alloc Desc;
    SIZE_T Size;
    PVOID ApVa;
    PMDL ApMdl;
    PMDL ApPartial;
    SIZE_T ApBytes;
    ULONG KernelBo; /* wddm16: buffer object created here for a GDI texture surface */
    ULONG Id; /* wddm29: registry id, stamped into the private data */
    PVOID ApGpu; /* wddm39: GPU view of the aperture pages (owner suballocation), NULL if none */
    PMDL ApGpuMdl; /* wddm39: partial MDL of exactly ApBytes when the aperture MDL is longer */
    ULONGLONG ApIova;
} Q2Q_WA_ALLOC;

typedef struct _Q2Q_WA_CMD {
    ULONG Op;
    ULONG NumRects;
    Q2Q_WA_ALLOC *Src;
    Q2Q_WA_ALLOC *Dst;
    RECT SrcRect;
    RECT DstRect;
    ULONG Color;
    ULONG Reserved;
    RECT Rects[Q2Q_WA_MAX_RECTS];
} Q2Q_WA_CMD;
C_ASSERT(sizeof(Q2Q_WA_CMD) == Q2Q_WA_CMD_BYTES);

typedef struct _Q2Q_WA_ITEM {
    ULONG Fence;
    ULONG Count;
    Q2Q_WA_CMD Cmd[Q2Q_WA_ITEM_CMDS];
} Q2Q_WA_ITEM;

static Q2Q_WA_ITEM Q2qWaQueue[Q2Q_WA_QUEUE];
static ULONG Q2qWaHead, Q2qWaTail;
static KSPIN_LOCK Q2qWaLock;
static KEVENT Q2qWaKick, Q2qWaStop;
static PKTHREAD Q2qWaThread;
static volatile LONG Q2qWaDetail[20]; /* wddm26: kinds 12-14; wddm29: 15-16 */
static volatile LONG Q2qWaBlts, Q2qWaBltPixels, Q2qWaBltNoView, Q2qWaLive;
static volatile LONG Q2qWaPreemptRequest, Q2qWaPreempts, Q2qWaGdiBos;
static VOID q2q_disp_alloc_destroyed(Q2Q_WA_ALLOC *alloc);

/* wddm29: registry of live allocations. Slot = id % Q2Q_WA_IDS; an id is only issued for a free slot. */
#define Q2Q_WA_IDS 4096U
#define Q2Q_WA_ID_MAGIC 0x44493251U /* Q2ID */
static Q2Q_WA_ALLOC *Q2qWaById[Q2Q_WA_IDS];
static ULONG Q2qWaNextId = 1;
static KSPIN_LOCK Q2qWaIdLock; /* zero is the initialised state */
static volatile LONG Q2qWaOpenById, Q2qWaOpenByBo, Q2qWaOpenByHandleData, Q2qWaOpenNull, Q2qWaUnregistered;

static BOOLEAN q2q_wa_register(Q2Q_WA_ALLOC *alloc)
{
    KIRQL irql;
    ULONG tries;
    BOOLEAN done = FALSE;
    KeAcquireSpinLock(&Q2qWaIdLock, &irql);
    for (tries = 0; tries < Q2Q_WA_IDS && !done; ++tries) {
        ULONG id = Q2qWaNextId++;
        if (!id) id = Q2qWaNextId++;
        if (!Q2qWaById[id % Q2Q_WA_IDS]) {
            Q2qWaById[id % Q2Q_WA_IDS] = alloc;
            alloc->Id = id;
            done = TRUE;
        }
    }
    KeReleaseSpinLock(&Q2qWaIdLock, irql);
    return done;
}

static VOID q2q_wa_unregister(Q2Q_WA_ALLOC *alloc)
{
    KIRQL irql;
    if (!alloc->Id) return;
    KeAcquireSpinLock(&Q2qWaIdLock, &irql);
    if (Q2qWaById[alloc->Id % Q2Q_WA_IDS] == alloc) Q2qWaById[alloc->Id % Q2Q_WA_IDS] = NULL;
    KeReleaseSpinLock(&Q2qWaIdLock, irql);
    alloc->Id = 0;
}

static Q2Q_WA_ALLOC *q2q_wa_by_id(ULONG id)
{
    Q2Q_WA_ALLOC *alloc;
    KIRQL irql;
    if (!id) return NULL;
    KeAcquireSpinLock(&Q2qWaIdLock, &irql);
    alloc = Q2qWaById[id % Q2Q_WA_IDS];
    if (alloc && (alloc->Id != id || alloc->Magic != Q2Q_WA_MAGIC)) alloc = NULL;
    KeReleaseSpinLock(&Q2qWaIdLock, irql);
    return alloc;
}

/* The live allocation holding this buffer object at this offset (allocations of the user-mode driver). */
static Q2Q_WA_ALLOC *q2q_wa_by_bo(ULONG bo, ULONG offset)
{
    Q2Q_WA_ALLOC *found = NULL;
    KIRQL irql;
    ULONG i;
    if (!bo) return NULL;
    KeAcquireSpinLock(&Q2qWaIdLock, &irql);
    for (i = 0; i < Q2Q_WA_IDS && !found; ++i) {
        Q2Q_WA_ALLOC *alloc = Q2qWaById[i];
        if (alloc && alloc->Magic == Q2Q_WA_MAGIC && alloc->Desc.bo == bo && alloc->Desc.bo_offset == offset) found = alloc;
    }
    KeReleaseSpinLock(&Q2qWaIdLock, irql);
    return found;
}

/* Is this handle a registered live allocation? (an operand of Present) */
static BOOLEAN q2q_wa_registered(HANDLE handle)
{
    Q2Q_WA_ALLOC *alloc = (Q2Q_WA_ALLOC *)handle;
    BOOLEAN found = FALSE;
    KIRQL irql;
    ULONG i;
    if (!alloc) return FALSE;
    KeAcquireSpinLock(&Q2qWaIdLock, &irql);
    for (i = 0; i < Q2Q_WA_IDS && !found; ++i) found = (BOOLEAN)(Q2qWaById[i] == alloc);
    KeReleaseSpinLock(&Q2qWaIdLock, irql);
    return found;
}
static VOID q2q_disp_present_rects(Q2Q_WA_ALLOC *dst, const RECT *rects, ULONG count);
static VOID q2q_disp_thread_work(VOID);

static VOID q2q_wa_event(ULONG kind, const char *stage, NTSTATUS status, ULONGLONG value)
{
    if (InterlockedIncrement(&Q2qWaDetail[kind]) <= Q2Q_WA_DETAIL) q2q_wddm_event(stage, status, value);
}

static const struct topazgpu_alloc *q2q_wa_desc(const VOID *data, UINT bytes)
{
    const struct topazgpu_alloc *desc = data;
    return (desc && bytes >= sizeof(*desc) && desc->magic == TOPAZGPU_ALLOC_MAGIC) ? desc : NULL;
}

/* ---- wddm39: GPU view of the aperture pages of standard allocations ---- */
NTSTATUS Q2qGpuForeignMap(Q2Q_MMUI_MEMORY *owner, PMDL mdl, PVOID *handle, ULONGLONG *iova);
NTSTATUS Q2qGpuForeignUnmap(Q2Q_MMUI_MEMORY *owner, PVOID handle);
#define Q2Q_GA_MIN_BYTES (256U * 1024U) /* wddm41: on again, for the 2D engine */
#define Q2Q_GA_MIN_PIXELS (64U * 1024U)
#define Q2Q_GA_EVENTS 32
static volatile LONG Q2qGaMaps, Q2qGaMapFail, Q2qGaUnmaps, Q2qGaUnmapFail, Q2qGaSmall, Q2qGaEventsLogged, Q2qGaWhole;
static volatile LONGLONG Q2qGaFlushUs;

static VOID q2q_ga_event(const char *stage, NTSTATUS status, ULONGLONG value)
{
    if (InterlockedIncrement(&Q2qGaEventsLogged) <= Q2Q_GA_EVENTS) q2q_wddm_event(stage, status, value);
}

/* PASSIVE_LEVEL. Removes the GPU view before the CPU view and the pages go. */
static VOID q2q_ga_unmap_gpu(Q2Q_WA_ALLOC *alloc)
{
    NTSTATUS status;
    if (!alloc->ApGpu) return;
    KeWaitForSingleObject(&Q2qEngineLock, Executive, KernelMode, FALSE, NULL);
    status = Q2qGpuForeignUnmap(GpuBoOwner, alloc->ApGpu);
    KeReleaseMutex(&Q2qEngineLock, FALSE);
    if (NT_SUCCESS(status)) InterlockedIncrement(&Q2qGaUnmaps);
    else {
        InterlockedIncrement(&Q2qGaUnmapFail);
        q2q_ga_event("wddm39_aperture_gpu_unmap_failed_iova", status, alloc->ApIova);
    }
    alloc->ApGpu = NULL;
    alloc->ApIova = 0;
    if (alloc->ApGpuMdl) { IoFreeMdl(alloc->ApGpuMdl); alloc->ApGpuMdl = NULL; }
}

/* PASSIVE_LEVEL, right after the CPU view of MAP_APERTURE_SEGMENT. A refusal only leaves the CPU copy. */
static VOID q2q_ga_map_gpu(Q2Q_WA_ALLOC *alloc, PMDL use)
{
    NTSTATUS status = STATUS_INVALID_PARAMETER;
    PMDL map = use;
    if (alloc->ApBytes < Q2Q_GA_MIN_BYTES || alloc->ApBytes < alloc->Desc.size || !Q2qEngineKept) return;
    if (MmGetMdlByteOffset(use) == 0 && MmGetMdlByteCount(use) > alloc->ApBytes) {
        map = IoAllocateMdl(MmGetMdlVirtualAddress(use), (ULONG)alloc->ApBytes, FALSE, FALSE, NULL);
        if (map) {
            IoBuildPartialMdl(use, map, MmGetMdlVirtualAddress(use), (ULONG)alloc->ApBytes);
            alloc->ApGpuMdl = map;
        }
    }
    if (map && MmGetMdlByteOffset(map) == 0 && MmGetMdlByteCount(map) == alloc->ApBytes) {
        KeWaitForSingleObject(&Q2qEngineLock, Executive, KernelMode, FALSE, NULL);
        status = Q2qGpuForeignMap(GpuBoOwner, map, &alloc->ApGpu, &alloc->ApIova);
        KeReleaseMutex(&Q2qEngineLock, FALSE);
    }
    if (NT_SUCCESS(status)) InterlockedIncrement(&Q2qGaMaps);
    else {
        InterlockedIncrement(&Q2qGaMapFail);
        alloc->ApGpu = NULL;
        alloc->ApIova = 0;
        if (alloc->ApGpuMdl) { IoFreeMdl(alloc->ApGpuMdl); alloc->ApGpuMdl = NULL; }
    }
    q2q_ga_event("wddm39_aperture_gpu_map_kind_iova_pages", status,
        ((ULONGLONG)(alloc->Desc.kind & 0xf) << 60) | ((alloc->ApIova & 0xffffffffffULL) << 20) |
        ((alloc->ApBytes / PAGE_SIZE) & 0xfffff));
}

/* wddm135: the scanned primaries, defined in the display include (tentative definitions here; same internal linkage) */
static Q2Q_WA_ALLOC *volatile Q2qDispScanCur;
static Q2Q_WA_ALLOC *volatile Q2qCovScanCur;

/* PASSIVE_LEVEL (BuildPagingBuffer, DestroyAllocation), no lock held by the caller.
 * wddm135: the readers of this view copy from q2q_wa_pixels() under the engine lock (q2q_wa_execute and its band workers)
 * or under the scan lock (q2q_disp_scanout, q2q_cov_scanout, q2q_disp_alloc_destroyed, q2q_disp_stop). The view is taken
 * away under both (engine lock, then scan lock: the order of every other path), so a copy in progress ends first and a
 * later reader finds none; the pages are unmapped after the locks are released. */
static VOID q2q_wa_unmap(Q2Q_WA_ALLOC *alloc)
{
    PVOID va;
    PMDL mdl, partial;
    LARGE_INTEGER zero;
    ULONG busy = 0, scanned;
    BOOLEAN engine = Q2qEngineKept, scan = Q2qWddmInitialised;
    if (!alloc || !alloc->ApVa) return;
    q2q_ga_unmap_gpu(alloc); /* wddm39 */
    zero.QuadPart = 0;
    if (engine && KeWaitForSingleObject(&Q2qEngineLock, Executive, KernelMode, FALSE, &zero) == STATUS_TIMEOUT) {
        busy |= 1;
        KeWaitForSingleObject(&Q2qEngineLock, Executive, KernelMode, FALSE, NULL);
    }
    if (scan && KeWaitForSingleObject(&Q2qDispScanLock, Executive, KernelMode, FALSE, &zero) == STATUS_TIMEOUT) {
        busy |= 2;
        KeWaitForSingleObject(&Q2qDispScanLock, Executive, KernelMode, FALSE, NULL);
    }
    scanned = (alloc == Q2qDispScanCur || alloc == Q2qCovScanCur) ? 1U : 0U;
    va = alloc->ApVa;
    mdl = alloc->ApMdl;
    partial = alloc->ApPartial;
    alloc->ApVa = NULL;
    alloc->ApMdl = NULL;
    alloc->ApPartial = NULL;
    alloc->ApBytes = 0;
    if (scan) KeReleaseMutex(&Q2qDispScanLock, FALSE);
    if (engine) KeReleaseMutex(&Q2qEngineLock, FALSE);
    if (busy || scanned)
        q2q_wa_event(17, "wddm135_unmap_waited_locks_scanned_id", STATUS_SUCCESS,
            ((ULONGLONG)busy << 60) | ((ULONGLONG)scanned << 56) |
            (((ULONGLONG)(KeQueryInterruptTime() / 10000ULL) & 0xffffffULL) << 32) | alloc->Id);
    MmUnmapLockedPages(va, mdl);
    if (partial) IoFreeMdl(partial);
}

static NTSTATUS q2q_wa_create_allocation(DXGKARG_CREATEALLOCATION *create)
{
    ULONG i;
    if (!create) return STATUS_INVALID_PARAMETER;
    for (i = 0; i < create->NumAllocations; ++i) {
        DXGK_ALLOCATIONINFO *info = &create->pAllocationInfo[i];
        const struct topazgpu_alloc *desc = q2q_wa_desc(info->pPrivateDriverData, info->PrivateDriverDataSize);
        Q2Q_WA_ALLOC *alloc;
        if (!desc) desc = q2q_wa_desc(create->pPrivateDriverData, create->PrivateDriverDataSize);
        alloc = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*alloc), Q2Q_WDDM_TAG);
        if (!alloc) return STATUS_NO_MEMORY;
        alloc->Magic = Q2Q_WA_MAGIC;
        if (desc) alloc->Desc = *desc;
        else {
            alloc->Desc.magic = TOPAZGPU_ALLOC_MAGIC;
            alloc->Desc.size = PAGE_SIZE;
        }
        if (!alloc->Desc.size) alloc->Desc.size = alloc->Desc.pitch * alloc->Desc.height;
        alloc->Size = ROUND_TO_PAGES(alloc->Desc.size ? alloc->Desc.size : PAGE_SIZE);
        if (!alloc->Desc.bo && alloc->Desc.kind == TOPAZGPU_ALLOC_GDI && desc && info->pPrivateDriverData &&
                info->PrivateDriverDataSize >= sizeof(*desc) &&
                (alloc->Desc.reserved[0] == (unsigned)D3DKMDT_GDISURFACE_TEXTURE ||
                 alloc->Desc.reserved[0] == (unsigned)D3DKMDT_GDISURFACE_TEXTURE_CPUVISIBLE)) {
            struct drm_msm_gem_new arg;
            NTSTATUS made = STATUS_DEVICE_NOT_READY;
            PVOID saved;
            RtlZeroMemory(&arg, sizeof(arg));
            arg.size = alloc->Size;
            KeWaitForSingleObject(&Q2qEngineLock, Executive, KernelMode, FALSE, NULL);
            saved = Q2qMsmCurrentOwner;
            Q2qMsmCurrentOwner = alloc;
            if (Q2qEngineKept) made = q2q_msm_gem_new(&arg);
            Q2qMsmCurrentOwner = saved;
            KeReleaseMutex(&Q2qEngineLock, FALSE);
            if (NT_SUCCESS(made)) {
                alloc->KernelBo = arg.handle;
                alloc->Desc.bo = arg.handle;
                alloc->Desc.bo_offset = 0;
                ((struct topazgpu_alloc *)info->pPrivateDriverData)->bo = arg.handle;
                InterlockedIncrement(&Q2qWaGdiBos);
            }
            q2q_wa_event(10, "wddm16_gdi_texture_buffer", made,
                ((ULONGLONG)alloc->Desc.reserved[0] << 48) | ((ULONGLONG)arg.handle << 32) | (ULONG)alloc->Size);
        }
        if (alloc->Desc.bo) {
            Q2Q_MSM_BO *bo;
            BOOLEAN fits;
            KeWaitForSingleObject(&Q2qEngineLock, Executive, KernelMode, FALSE, NULL);
            bo = q2q_msm_bo(alloc->Desc.bo);
            fits = (BOOLEAN)(bo && bo->Cpu && bo->Bytes >= (SIZE_T)alloc->Desc.bo_offset + alloc->Desc.size);
            /* wddm19: the allocation holds the buffer, as the reference miniport (MsmBoAcquire): a client that
             * opens the allocation after its creator has gone still finds the buffer. */
            if (fits && !alloc->KernelBo) {
                Q2Q_MSM_SHARE *share = q2q_msm_share(bo, alloc, TRUE);
                if (share) {
                    ++share->Refs;
                    alloc->KernelBo = alloc->Desc.bo;
                } else q2q_wa_event(11, "wddm19_allocation_without_buffer_reference", STATUS_INSUFFICIENT_RESOURCES, alloc->Desc.bo);
            }
            KeReleaseMutex(&Q2qEngineLock, FALSE);
            if (!fits) {
                q2q_wa_event(0, "wddm10_create_allocation_bo_missing", STATUS_INVALID_PARAMETER, alloc->Desc.bo);
                ExFreePoolWithTag(alloc, Q2Q_WDDM_TAG);
                return STATUS_INVALID_PARAMETER;
            }
        }
        if (!q2q_wa_register(alloc)) InterlockedIncrement(&Q2qWaUnregistered);
        else if (q2q_wa_desc(info->pPrivateDriverData, info->PrivateDriverDataSize)) {
            ((struct topazgpu_alloc *)info->pPrivateDriverData)->reserved[3] = Q2Q_WA_ID_MAGIC;
            ((struct topazgpu_alloc *)info->pPrivateDriverData)->reserved[4] = alloc->Id;
        }
        q2q_wa_event(15, "wddm29_create_allocation_id_private", STATUS_SUCCESS,
            ((ULONGLONG)alloc->Id << 32) | ((ULONGLONG)(info->pPrivateDriverData ? 1 : 0) << 31) |
            ((ULONGLONG)(q2q_wa_desc(info->pPrivateDriverData, info->PrivateDriverDataSize) ? 1 : 0) << 30) |
            (alloc->Desc.bo & 0x3fffffff));
        info->hAllocation = alloc;
        info->Alignment = 0;
        info->Size = alloc->Size;
        info->PitchAlignedSize = 0;
        info->HintedBank.Value = 0;
        info->PreferredSegment.Value = 0;
        info->PreferredSegment.SegmentId0 = 1;
        info->SupportedReadSegmentSet = 1;
        info->SupportedWriteSegmentSet = 1;
        info->EvictionSegmentSet = 1;
        info->MaximumRenamingListLength = 0;
        info->AllocationPriority = D3DDDI_ALLOCATIONPRIORITY_NORMAL;
        info->Flags.Value = 0;
        info->Flags.CpuVisible = 1;
        InterlockedIncrement(&Q2qWaLive);
        q2q_wddm_note(Q2Q_D_CREATEALLOC, STATUS_SUCCESS,
            ((ULONGLONG)alloc->Desc.kind << 60) | ((ULONGLONG)(desc ? 1 : 0) << 59) | ((ULONGLONG)alloc->Desc.bo << 40) |
            ((ULONGLONG)(alloc->Desc.width & 0xfffff) << 20) | (alloc->Desc.height & 0xfffff));
        q2q_wa_event(1, "wddm10_create_allocation_format_pitch", STATUS_SUCCESS,
            ((ULONGLONG)alloc->Desc.format << 32) | alloc->Desc.pitch);
    }
    return STATUS_SUCCESS;
}

static NTSTATUS q2q_wa_destroy_allocation(const DXGKARG_DESTROYALLOCATION *destroy)
{
    ULONG i;
    if (!destroy) return STATUS_INVALID_PARAMETER;
    for (i = 0; i < destroy->NumAllocations; ++i) {
        Q2Q_WA_ALLOC *alloc = (Q2Q_WA_ALLOC *)destroy->pAllocationList[i];
        if (!alloc || alloc->Magic != Q2Q_WA_MAGIC) continue;
        q2q_disp_alloc_destroyed(alloc);
        if (alloc->KernelBo) {
            struct drm_gem_close arg;
            PVOID saved;
            RtlZeroMemory(&arg, sizeof(arg));
            arg.handle = alloc->KernelBo;
            KeWaitForSingleObject(&Q2qEngineLock, Executive, KernelMode, FALSE, NULL);
            saved = Q2qMsmCurrentOwner;
            Q2qMsmCurrentOwner = alloc;
            if (Q2qEngineKept) q2q_msm_gem_close(&arg);
            Q2qMsmCurrentOwner = saved;
            KeReleaseMutex(&Q2qEngineLock, FALSE);
            alloc->KernelBo = 0;
        }
        q2q_wa_unmap(alloc);
        q2q_wa_unregister(alloc);
        alloc->Magic = 0;
        ExFreePoolWithTag(alloc, Q2Q_WDDM_TAG);
        InterlockedDecrement(&Q2qWaLive);
    }
    q2q_wddm_note(Q2Q_D_DESTROYALLOC, STATUS_SUCCESS, destroy->NumAllocations);
    return STATUS_SUCCESS;
}

/* wddm64: refresh rate of the committed VidPN target mode (60 or 120), written by q2q_disp_commit_vidpn. */
static volatile LONG Q2qDispRefreshNow = Q2Q_DISP_REFRESH;
/* wddm130: defined in the display include (tentative definitions here; same internal linkage) */
static volatile LONG Q2qCovOn;
static volatile LONG Q2qCovRefreshNow;
static volatile LONG Q2qDescribeCover;
static volatile LONG Q2qExtOn; /* h4 rev 2: defined in the display include (tentative definition here) */

static NTSTATUS q2q_wa_describe(DXGKARG_DESCRIBEALLOCATION *describe)
{
    Q2Q_WA_ALLOC *alloc = describe ? (Q2Q_WA_ALLOC *)describe->hAllocation : NULL;
    if (!alloc || alloc->Magic != Q2Q_WA_MAGIC) {
        q2q_wddm_note(Q2Q_D_DESCRIBEALLOC, STATUS_INVALID_PARAMETER, 0);
        return STATUS_INVALID_PARAMETER;
    }
    describe->Width = alloc->Desc.width;
    describe->Height = alloc->Desc.height;
    describe->Format = alloc->Desc.format ? (D3DDDIFORMAT)alloc->Desc.format : D3DDDIFMT_X8R8G8B8;
    describe->MultisampleMethod.NumSamples = 0;
    describe->MultisampleMethod.NumQualityLevels = 0;
    describe->RefreshRate.Numerator = (UINT)Q2qDispRefreshNow; /* wddm64: the committed mode rate */
    if ((alloc->Desc.flags & TOPAZGPU_ALLOC_F_PRIMARY) && alloc->Desc.vidpn == 1 && Q2qCovOn &&
        (Q2qCovRefreshNow == 60 || Q2qCovRefreshNow == 120)) { /* wddm130: the cover primary at the cover rate */
        describe->RefreshRate.Numerator = (UINT)Q2qCovRefreshNow;
        if (InterlockedIncrement(&Q2qDescribeCover) <= 16)
            q2q_wddm_event("wddm130_describe_cover_primary_rate_inner", STATUS_SUCCESS,
                ((ULONGLONG)(ULONG)Q2qCovRefreshNow << 32) | (ULONG)Q2qDispRefreshNow);
    }
    if ((alloc->Desc.flags & TOPAZGPU_ALLOC_F_PRIMARY) && alloc->Desc.vidpn == 2 && Q2qExtOn) { /* h4 rev 2: external modes are 60 Hz */
        describe->RefreshRate.Numerator = 60;
        if (InterlockedIncrement(&Q2qDescribeCover) <= 32)
            q2q_wddm_event("h4_describe_ext_primary_w_h", STATUS_SUCCESS, ((ULONGLONG)alloc->Desc.width << 32) | alloc->Desc.height);
    }
    describe->RefreshRate.Denominator = 1;
    describe->PrivateDriverFormatAttribute = 0;
    q2q_wddm_note(Q2Q_D_DESCRIBEALLOC, STATUS_SUCCESS,
        ((ULONGLONG)alloc->Desc.width << 32) | alloc->Desc.height);
    return STATUS_SUCCESS;
}

static NTSTATUS q2q_wa_standard(DXGKARG_GETSTANDARDALLOCATIONDRIVERDATA *data)
{
    struct topazgpu_alloc desc;
    if (!data) return STATUS_INVALID_PARAMETER;
    RtlZeroMemory(&desc, sizeof(desc));
    desc.magic = TOPAZGPU_ALLOC_MAGIC;
    desc.kind = (unsigned)data->StandardAllocationType;
    switch (data->StandardAllocationType) {
    case D3DKMDT_STANDARDALLOCATION_SHAREDPRIMARYSURFACE:
        desc.width = data->pCreateSharedPrimarySurfaceData->Width;
        desc.height = data->pCreateSharedPrimarySurfaceData->Height;
        desc.format = (unsigned)data->pCreateSharedPrimarySurfaceData->Format;
        desc.vidpn = data->pCreateSharedPrimarySurfaceData->VidPnSourceId;
        desc.flags = TOPAZGPU_ALLOC_F_PRIMARY;
        break;
    case D3DKMDT_STANDARDALLOCATION_SHADOWSURFACE:
        desc.width = data->pCreateShadowSurfaceData->Width;
        desc.height = data->pCreateShadowSurfaceData->Height;
        desc.format = (unsigned)data->pCreateShadowSurfaceData->Format;
        data->pCreateShadowSurfaceData->Pitch = desc.width * 4;
        break;
    case D3DKMDT_STANDARDALLOCATION_STAGINGSURFACE:
        desc.width = data->pCreateStagingSurfaceData->Width;
        desc.height = data->pCreateStagingSurfaceData->Height;
        desc.format = (unsigned)D3DDDIFMT_X8R8G8B8;
        data->pCreateStagingSurfaceData->Pitch = (desc.width * 4 + 63U) & ~63U; /* wddm41: 2D engine pitch unit */
        break;
    case D3DKMDT_STANDARDALLOCATION_GDISURFACE:
        desc.width = data->pCreateGdiSurfaceData->Width;
        desc.height = data->pCreateGdiSurfaceData->Height;
        desc.format = (unsigned)data->pCreateGdiSurfaceData->Format;
        desc.reserved[0] = (unsigned)data->pCreateGdiSurfaceData->Type;
        data->pCreateGdiSurfaceData->Pitch = desc.width * 4;
        break;
    default:
        q2q_wddm_note(Q2Q_D_STDALLOC, STATUS_NOT_SUPPORTED, (ULONG)data->StandardAllocationType);
        return STATUS_NOT_SUPPORTED;
    }
    desc.pitch = data->StandardAllocationType == D3DKMDT_STANDARDALLOCATION_STAGINGSURFACE ?
        (desc.width * 4 + 63U) & ~63U : desc.width * 4; /* wddm41 */
    desc.size = desc.pitch * desc.height;
    if (data->pAllocationPrivateDriverData) RtlCopyMemory(data->pAllocationPrivateDriverData, &desc, sizeof(desc));
    data->AllocationPrivateDriverDataSize = sizeof(desc);
    data->ResourcePrivateDriverDataSize = 0;
    q2q_wddm_note(Q2Q_D_STDALLOC, STATUS_SUCCESS,
        ((ULONGLONG)desc.kind << 56) | ((ULONGLONG)(data->pAllocationPrivateDriverData ? 1 : 0) << 55) |
        ((ULONGLONG)(desc.format & 0xff) << 40) | ((ULONGLONG)(desc.width & 0xfffff) << 20) | (desc.height & 0xfffff));
    return STATUS_SUCCESS;
}

static NTSTATUS q2q_wa_open(const DXGKARG_OPENALLOCATION *open)
{
    ULONG i, nulls = 0, ids = 0, bos = 0;
    if (!open) return STATUS_INVALID_PARAMETER;
    for (i = 0; i < open->NumAllocations; ++i) {
        DXGK_OPENALLOCATIONINFO *info = &open->pOpenAllocation[i];
        const struct topazgpu_alloc *desc = q2q_wa_desc(info->pPrivateDriverData, info->PrivateDriverDataSize);
        Q2Q_WA_ALLOC *alloc = NULL;
        if (desc && desc->reserved[3] == Q2Q_WA_ID_MAGIC && (alloc = q2q_wa_by_id(desc->reserved[4])) != NULL) {
            ++ids;
            InterlockedIncrement(&Q2qWaOpenById);
        } else if (desc && (alloc = q2q_wa_by_bo(desc->bo, desc->bo_offset)) != NULL) {
            ++bos;
            InterlockedIncrement(&Q2qWaOpenByBo);
        }
        if (alloc) info->hDeviceSpecificAllocation = alloc;
        else {
            DXGKARGCB_GETHANDLEDATA get;
            RtlZeroMemory(&get, sizeof(get));
            get.hObject = info->hAllocation;
            get.Type = DXGK_HANDLE_ALLOCATION;
            info->hDeviceSpecificAllocation = Q2qWddmDxgk.DxgkCbGetHandleData(&get);
            if (info->hDeviceSpecificAllocation) InterlockedIncrement(&Q2qWaOpenByHandleData);
            else {
                ++nulls; /* wddm26 */
                InterlockedIncrement(&Q2qWaOpenNull);
            }
        }
    }
    q2q_wa_event(12, "wddm29_open_allocation_ids_bos_nulls_count", STATUS_SUCCESS,
        ((ULONGLONG)(ids & 0xffff) << 48) | ((ULONGLONG)(bos & 0xffff) << 32) | ((ULONGLONG)(nulls & 0xffff) << 16) |
        (open->NumAllocations & 0xffff));
    q2q_wddm_note(Q2Q_D_OPENALLOC, STATUS_SUCCESS, open->NumAllocations);
    return STATUS_SUCCESS;
}

/* wddm29: the two layouts of DXGKARG_PRESENT (d3dkmddi.h): DXGK_ALLOCATIONLIST with the operands at
 * DXGK_PRESENT_SOURCE_INDEX / DXGK_PRESENT_DESTINATION_INDEX, or (WDDM 2.0) DXGK_PRESENTALLOCATIONINFO with
 * NumSrcAllocations sources first. Only offsets below 64 bytes are read for the layout not named. */
typedef struct _Q2Q_WA_OPERAND {
    HANDLE hDeviceSpecificAllocation;
} Q2Q_WA_OPERAND;
static ULONG q2q_wa_operands(const DXGKARG_PRESENT *present, Q2Q_WA_OPERAND *src, Q2Q_WA_OPERAND *dst)
{
    const UCHAR *base = (const UCHAR *)present->pAllocationList;
    ULONG info = (present->NumSrcAllocations || present->NumDstAllocations) ? 1 : 0, found = 0;
    HANDLE ls, ld, is, id;
    src->hDeviceSpecificAllocation = NULL;
    dst->hDeviceSpecificAllocation = NULL;
    if (!base) return 0;
    ls = *(const HANDLE *)(base + DXGK_PRESENT_SOURCE_INDEX * sizeof(DXGK_ALLOCATIONLIST));
    ld = *(const HANDLE *)(base + DXGK_PRESENT_DESTINATION_INDEX * sizeof(DXGK_ALLOCATIONLIST));
    if (info) {
        is = present->pAllocationInfo[0].hDeviceSpecificAllocation;
        id = present->NumDstAllocations ? present->pAllocationInfo[present->NumSrcAllocations].hDeviceSpecificAllocation : NULL;
    } else {
        is = *(const HANDLE *)(base);
        id = *(const HANDLE *)(base + sizeof(DXGK_PRESENTALLOCATIONINFO));
    }
    if (q2q_wa_registered(ls)) found |= 1;
    if (q2q_wa_registered(ld)) found |= 2;
    if (q2q_wa_registered(is)) found |= 4;
    if (q2q_wa_registered(id)) found |= 8;
    found |= info << 4;
    /* The named layout first; the other only if the named one gives no registered destination. */
    if (info ? (found & 8) : !(found & 2) && (found & 8)) {
        if (found & 4) src->hDeviceSpecificAllocation = is;
        dst->hDeviceSpecificAllocation = id;
        found |= 0x40;
    } else if (found & 2) {
        if (found & 1) src->hDeviceSpecificAllocation = ls;
        dst->hDeviceSpecificAllocation = ld;
        found |= 0x20;
    }
    return found;
}

static NTSTATUS q2q_wa_present(DXGKARG_PRESENT *present)
{
    Q2Q_WA_CMD *cmd;
    Q2Q_WA_OPERAND srcop, dstop;
    const Q2Q_WA_OPERAND *src = &srcop, *dst = &dstop;
    ULONG flags, i, layout;
    if (!present) return STATUS_INVALID_PARAMETER;
    RtlCopyMemory(&flags, &present->Flags, sizeof(flags));
    if (present->Flags.Flip) {
        srcop.hDeviceSpecificAllocation = dstop.hDeviceSpecificAllocation = NULL;
        layout = 0;
    } else layout = q2q_wa_operands(present, &srcop, &dstop);
    q2q_wddm_note(Q2Q_D_PRESENT, STATUS_SUCCESS,
        ((ULONGLONG)flags << 32) | ((ULONGLONG)(src->hDeviceSpecificAllocation ? 1 : 0) << 17) |
        ((ULONGLONG)(dst->hDeviceSpecificAllocation ? 1 : 0) << 16) | (present->SubRectCnt & 0xffff));
    q2q_wa_event(2, "wddm10_present_dst_rect", STATUS_SUCCESS,
        ((ULONGLONG)(USHORT)present->DstRect.left << 48) | ((ULONGLONG)(USHORT)present->DstRect.top << 32) |
        ((ULONGLONG)(USHORT)present->DstRect.right << 16) | (USHORT)present->DstRect.bottom);
    q2q_wa_event(3, "wddm10_present_src_rect", STATUS_SUCCESS,
        ((ULONGLONG)(USHORT)present->SrcRect.left << 48) | ((ULONGLONG)(USHORT)present->SrcRect.top << 32) |
        ((ULONGLONG)(USHORT)present->SrcRect.right << 16) | (USHORT)present->SrcRect.bottom);
    if (present->Flags.Flip) return STATUS_SUCCESS;
    q2q_wa_event(16, "wddm29_present_layout_numsrc_numdst_patch", STATUS_SUCCESS,
        ((ULONGLONG)flags << 40) | ((ULONGLONG)(layout & 0xff) << 32) | ((ULONGLONG)(present->NumSrcAllocations & 0xff) << 24) |
        ((ULONGLONG)(present->NumDstAllocations & 0xff) << 16) | (present->PatchLocationListOutSize & 0xffff));
    if (present->DmaSize < 4 || present->DmaBufferPrivateDataSize < sizeof(Q2Q_WA_CMD)) {
        q2q_wa_event(4, "wddm10_present_insufficient", STATUS_GRAPHICS_INSUFFICIENT_DMA_BUFFER,
            ((ULONGLONG)present->DmaSize << 32) | present->DmaBufferPrivateDataSize);
        return STATUS_GRAPHICS_INSUFFICIENT_DMA_BUFFER;
    }
    cmd = (Q2Q_WA_CMD *)present->pDmaBufferPrivateData;
    RtlZeroMemory(cmd, sizeof(*cmd));
    cmd->Op = Q2Q_WA_OP_NOP;
    if ((present->Flags.Blt || present->Flags.ColorFill) && dst->hDeviceSpecificAllocation) {
        cmd->Op = present->Flags.Blt ? Q2Q_WA_OP_BLT : Q2Q_WA_OP_FILL;
        cmd->Src = (Q2Q_WA_ALLOC *)src->hDeviceSpecificAllocation;
        cmd->Dst = (Q2Q_WA_ALLOC *)dst->hDeviceSpecificAllocation;
        cmd->SrcRect = present->SrcRect;
        cmd->DstRect = present->DstRect;
        cmd->Color = present->Color;
        if (present->SubRectCnt > 0 && present->SubRectCnt <= Q2Q_WA_MAX_RECTS) {
            cmd->NumRects = present->SubRectCnt;
            for (i = 0; i < present->SubRectCnt; ++i) cmd->Rects[i] = present->pDstSubRects[i];
        } else if (present->SubRectCnt > Q2Q_WA_MAX_RECTS) {
            RECT box = present->pDstSubRects[0];
            for (i = 1; i < present->SubRectCnt; ++i) {
                if (present->pDstSubRects[i].left < box.left) box.left = present->pDstSubRects[i].left;
                if (present->pDstSubRects[i].top < box.top) box.top = present->pDstSubRects[i].top;
                if (present->pDstSubRects[i].right > box.right) box.right = present->pDstSubRects[i].right;
                if (present->pDstSubRects[i].bottom > box.bottom) box.bottom = present->pDstSubRects[i].bottom;
            }
            cmd->NumRects = 1;
            cmd->Rects[0] = box;
        }
        if (cmd->Op == Q2Q_WA_OP_BLT && !cmd->Src) cmd->Op = Q2Q_WA_OP_NOP;
    }
    /* Patch locations for both operands, as the reference: they make VidMm place them in the segment. */
    if (cmd->Op != Q2Q_WA_OP_NOP && (layout & 0x20) && present->pPatchLocationListOut && present->PatchLocationListOutSize >= 2) {
        D3DDDI_PATCHLOCATIONLIST *patch = present->pPatchLocationListOut;
        RtlZeroMemory(patch, 2 * sizeof(*patch));
        patch[0].AllocationIndex = DXGK_PRESENT_SOURCE_INDEX;
        patch[0].SlotId = 1;
        patch[0].DriverId = 1;
        patch[1].AllocationIndex = DXGK_PRESENT_DESTINATION_INDEX;
        patch[1].SlotId = 2;
        patch[1].DriverId = 2;
        present->pPatchLocationListOut = patch + 2;
        if (cmd->Op == Q2Q_WA_OP_FILL) {
            patch[0] = patch[1];
            present->pPatchLocationListOut = patch + 1;
        }
    }
    q2q_wa_event(13, "wddm26_present_nonflip", STATUS_SUCCESS,
        ((ULONGLONG)flags << 32) | ((ULONGLONG)(src->hDeviceSpecificAllocation ? 1 : 0) << 31) |
        ((ULONGLONG)(dst->hDeviceSpecificAllocation ? 1 : 0) << 30) | ((ULONGLONG)(cmd->Op & 0xff) << 22) |
        ((ULONGLONG)(present->SubRectCnt & 0xff) << 14) | (present->PatchLocationListOutSize & 0x3fff));
    q2q_wa_event(13, "wddm26_present_nonflip_dma", STATUS_SUCCESS,
        ((ULONGLONG)present->DmaSize << 32) | present->DmaBufferPrivateDataSize);
    *(PULONG)present->pDmaBuffer = cmd->Op;
    present->pDmaBuffer = (PUCHAR)present->pDmaBuffer + 4;
    present->pDmaBufferPrivateData = cmd + 1;
    return STATUS_SUCCESS;
}

static NTSTATUS q2q_wa_paging(DXGKARG_BUILDPAGINGBUFFER *paging)
{
    if (paging->Operation == DXGK_OPERATION_MAP_APERTURE_SEGMENT) {
        Q2Q_WA_ALLOC *alloc = (Q2Q_WA_ALLOC *)paging->MapApertureSegment.hAllocation;
        PMDL mdl = paging->MapApertureSegment.pMdl, use = mdl;
        SIZE_T pages = paging->MapApertureSegment.NumberOfPages;
        NTSTATUS status = STATUS_SUCCESS;
        if (alloc && alloc->Magic == Q2Q_WA_MAGIC && mdl && !alloc->Desc.bo) {
            q2q_wa_unmap(alloc);
            if (paging->MapApertureSegment.MdlOffset) {
                PUCHAR start = (PUCHAR)MmGetMdlVirtualAddress(mdl) + (SIZE_T)paging->MapApertureSegment.MdlOffset * PAGE_SIZE;
                use = IoAllocateMdl(start, (ULONG)(pages * PAGE_SIZE), FALSE, FALSE, NULL);
                if (use) {
                    IoBuildPartialMdl(mdl, use, start, (ULONG)(pages * PAGE_SIZE));
                    alloc->ApPartial = use;
                }
            }
            if (use) {
                PVOID va = MmMapLockedPagesSpecifyCache(use, KernelMode, MmCached, NULL, FALSE,
                    NormalPagePriority | MdlMappingNoExecute);
                if (va) {
                    alloc->ApVa = va;
                    alloc->ApMdl = use;
                    alloc->ApBytes = pages * PAGE_SIZE;
                    q2q_ga_map_gpu(alloc, use); /* wddm39 */
                } else {
                    if (alloc->ApPartial) IoFreeMdl(alloc->ApPartial);
                    alloc->ApPartial = NULL;
                    status = STATUS_INSUFFICIENT_RESOURCES;
                }
            } else status = STATUS_INSUFFICIENT_RESOURCES;
        }
        q2q_wa_event(5, "wddm10_map_aperture", status,
            ((ULONGLONG)paging->MapApertureSegment.OffsetInPages << 32) | (ULONG)pages);
        /* A failed CPU view only makes a later copy impossible (recorded there); the map itself stands. */
    } else if (paging->Operation == DXGK_OPERATION_UNMAP_APERTURE_SEGMENT) {
        Q2Q_WA_ALLOC *alloc = (Q2Q_WA_ALLOC *)paging->UnmapApertureSegment.hAllocation;
        if (alloc && alloc->Magic == Q2Q_WA_MAGIC) q2q_wa_unmap(alloc);
        q2q_wa_event(6, "wddm10_unmap_aperture", STATUS_SUCCESS,
            ((ULONGLONG)paging->UnmapApertureSegment.OffsetInPages << 32) | (ULONG)paging->UnmapApertureSegment.NumberOfPages);
    }
    return STATUS_SUCCESS;
}

/* System thread, PASSIVE_LEVEL. The engine lock keeps the buffer objects in place during the copy. */
static PUCHAR q2q_wa_pixels(Q2Q_WA_ALLOC *alloc)
{
    Q2Q_MSM_BO *bo;
    if (!alloc || alloc->Magic != Q2Q_WA_MAGIC) return NULL;
    if (!alloc->Desc.bo) return alloc->ApBytes >= alloc->Desc.size ? (PUCHAR)alloc->ApVa : NULL;
    bo = q2q_msm_bo(alloc->Desc.bo);
    if (!bo || !bo->Cpu || bo->Bytes < (SIZE_T)alloc->Desc.bo_offset + alloc->Desc.size) return NULL;
    return (PUCHAR)bo->Cpu + alloc->Desc.bo_offset;
}

/* ---- wddm35: scheduler markers ---- */
#define Q2Q_MK_MAGIC 0x4b4d3251U /* 'Q2MK' */
#define Q2Q_MK_SLOTS 64U
#define Q2Q_MK_WAIT_MS 1500U
#define Q2Q_MK_EVENTS 24
NTKERNELAPI LONGLONG PsGetProcessCreateTimeQuadPart(PEPROCESS process);
typedef struct _Q2Q_MK_SLOT {
    HANDLE Pid;
    LONGLONG Created;
    ULONG Generation; /* 0: free */
    ULONGLONG LastUse;
    volatile LONG Rendered;
    volatile LONG Done;
} Q2Q_MK_SLOT;
static Q2Q_MK_SLOT Q2qMk[Q2Q_MK_SLOTS];
static KSPIN_LOCK Q2qMkLock;
static KEVENT Q2qMkEvent;
static ULONG Q2qMkGenerations;
static volatile LONG Q2qMkReady, Q2qMkMarkers, Q2qMkDone, Q2qMkWaited, Q2qMkTimeouts, Q2qMkPreempted, Q2qMkStale,
    Q2qMkSlotFull, Q2qMkRefused, Q2qMkEventsLogged;
static volatile LONGLONG Q2qMkWaitUs, Q2qMkWaitUsMax;

static VOID q2q_mk_event(const char *stage, NTSTATUS status, ULONGLONG value)
{
    if (InterlockedIncrement(&Q2qMkEventsLogged) <= Q2Q_MK_EVENTS) q2q_wddm_event(stage, status, value);
}

/* Any IRQL <= DISPATCH_LEVEL, in the context of the calling process. -1 when none (or no free slot). */
static LONG q2q_mk_slot(BOOLEAN create)
{
    HANDLE pid = PsGetCurrentProcessId();
    LONGLONG created = PsGetProcessCreateTimeQuadPart(PsGetCurrentProcess());
    ULONG i, free = Q2Q_MK_SLOTS, idle = Q2Q_MK_SLOTS;
    LONG found = -1;
    KIRQL irql;
    KeAcquireSpinLock(&Q2qMkLock, &irql);
    for (i = 0; i < Q2Q_MK_SLOTS; ++i) {
        Q2Q_MK_SLOT *s = &Q2qMk[i];
        if (s->Generation && s->Pid == pid && s->Created == created) { found = (LONG)i; break; }
        if (!s->Generation) { if (free == Q2Q_MK_SLOTS) free = i; }
        else if (s->Rendered == s->Done && (idle == Q2Q_MK_SLOTS || s->LastUse < Q2qMk[idle].LastUse)) idle = i;
    }
    if (found < 0 && create) {
        i = free != Q2Q_MK_SLOTS ? free : idle;
        if (i != Q2Q_MK_SLOTS) {
            Q2Q_MK_SLOT *s = &Q2qMk[i];
            if (!++Q2qMkGenerations) ++Q2qMkGenerations;
            s->Pid = pid;
            s->Created = created;
            s->Rendered = 0;
            s->Done = 0;
            s->Generation = Q2qMkGenerations;
            found = (LONG)i;
        } else InterlockedIncrement(&Q2qMkSlotFull);
    }
    if (found >= 0) Q2qMk[found].LastUse = KeQueryInterruptTime();
    KeReleaseSpinLock(&Q2qMkLock, irql);
    return found;
}

/* DxgkDdiRender, PASSIVE_LEVEL in the submitting thread. TRUE when the command buffer was a marker (then the DMA
 * buffer holds one opcode and the private data one Q2Q_WA_CMD). */
static BOOLEAN q2q_mk_render(DXGKARG_RENDER *render)
{
    ULONG head[4] = {0, 0, 0, 0};
    Q2Q_WA_CMD *cmd;
    LONG slot;
    if (!Q2qMkReady || !render->pCommand || render->CommandLength < sizeof(head)) return FALSE;
    __try {
        RtlCopyMemory(head, render->pCommand, sizeof(head));
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return FALSE;
    }
    if (head[0] != Q2Q_MK_MAGIC || head[1] != 1U) return FALSE;
    if (!render->pDmaBuffer || render->DmaSize < 4 || !render->pDmaBufferPrivateData ||
            render->DmaBufferPrivateDataSize < sizeof(Q2Q_WA_CMD)) {
        InterlockedIncrement(&Q2qMkRefused);
        return FALSE;
    }
    slot = q2q_mk_slot(TRUE);
    cmd = (Q2Q_WA_CMD *)render->pDmaBufferPrivateData;
    RtlZeroMemory(cmd, sizeof(*cmd));
    cmd->Op = slot >= 0 ? Q2Q_WA_OP_MARKER : Q2Q_WA_OP_NOP;
    if (slot >= 0) {
        cmd->NumRects = (ULONG)slot;
        cmd->Reserved = Q2qMk[slot].Generation;
        cmd->Color = (ULONG)InterlockedIncrement(&Q2qMk[slot].Rendered);
    }
    *(PULONG)render->pDmaBuffer = cmd->Op;
    render->pDmaBuffer = (PUCHAR)render->pDmaBuffer + 4;
    render->pDmaBufferPrivateData = cmd + 1;
    if (InterlockedIncrement(&Q2qMkMarkers) <= 8)
        q2q_mk_event("wddm35_marker_render_slot_k", STATUS_SUCCESS, ((ULONGLONG)(ULONG)slot << 32) | cmd->Color);
    return TRUE;
}

/* Done = min(Done + 1, Rendered) for one slot. */
static VOID q2q_mk_done_slot(LONG slot)
{
    LONG done;
    for (;;) {
        done = Q2qMk[slot].Done;
        if (done - Q2qMk[slot].Rendered >= 0) break;
        if (InterlockedCompareExchange(&Q2qMk[slot].Done, done + 1, done) == done) {
            InterlockedIncrement(&Q2qMkDone);
            break;
        }
    }
}

/* wddm55: markers of submissions still in flight, in seqno order (the msm escape adds them under the engine lock). */
#define Q2Q_MK_PENDING 1024U
static struct { LONG Slot; ULONG Generation; ULONG Seqno; } Q2qMkPending[Q2Q_MK_PENDING];
static ULONG Q2qMkPendHead, Q2qMkPendTail;
static volatile LONG Q2qMkDeferred, Q2qMkPendFull;

/* Any IRQL <= DISPATCH_LEVEL: the markers of every submission up to completed are done. */
static VOID q2q_mk_retire(ULONG completed)
{
    KIRQL irql;
    BOOLEAN any = FALSE;
    if (!Q2qMkReady) return;
    KeAcquireSpinLock(&Q2qMkLock, &irql);
    while (Q2qMkPendHead != Q2qMkPendTail) {
        LONG slot = Q2qMkPending[Q2qMkPendHead % Q2Q_MK_PENDING].Slot;
        if ((LONG)(completed - Q2qMkPending[Q2qMkPendHead % Q2Q_MK_PENDING].Seqno) < 0) break;
        if (Q2qMk[slot].Generation == Q2qMkPending[Q2qMkPendHead % Q2Q_MK_PENDING].Generation) q2q_mk_done_slot(slot);
        ++Q2qMkPendHead;
        any = TRUE;
    }
    KeReleaseSpinLock(&Q2qMkLock, irql);
    if (any) KeSetEvent(&Q2qMkEvent, IO_NO_INCREMENT, FALSE);
}

/* The msm escape, after a GEM_SUBMIT returned (any status). wddm55: a submission in flight completes its marker
 * when its seqno retires; a failed one (Q2qMsmLastSubmit 0) or a full FIFO completes it now, as before. */
static VOID q2q_mk_submit_done(VOID)
{
    LONG slot;
    ULONG seqno = Q2qMsmLastSubmit;
    KIRQL irql;
    BOOLEAN queued = FALSE;
    if (!Q2qMkReady) return;
    slot = q2q_mk_slot(FALSE);
    if (slot < 0) return;
    if (seqno && !q2q_msm_done(seqno)) {
        KeAcquireSpinLock(&Q2qMkLock, &irql);
        if (Q2qMkPendTail - Q2qMkPendHead < Q2Q_MK_PENDING) {
            Q2qMkPending[Q2qMkPendTail % Q2Q_MK_PENDING].Slot = slot;
            Q2qMkPending[Q2qMkPendTail % Q2Q_MK_PENDING].Generation = Q2qMk[slot].Generation;
            Q2qMkPending[Q2qMkPendTail % Q2Q_MK_PENDING].Seqno = seqno;
            ++Q2qMkPendTail;
            queued = TRUE;
        }
        KeReleaseSpinLock(&Q2qMkLock, irql);
        if (queued) {
            InterlockedIncrement(&Q2qMkDeferred);
            q2q_mk_retire(*(volatile ULONG *)&Q2qMsmCompleted); /* it may have retired meanwhile */
            return;
        }
        InterlockedIncrement(&Q2qMkPendFull);
    }
    q2q_mk_done_slot(slot);
    KeSetEvent(&Q2qMkEvent, IO_NO_INCREMENT, FALSE);
}

/* Copy thread: hold the marker until its submission returned, a preemption is requested, or Q2Q_MK_WAIT_MS. */
static VOID q2q_mk_wait(const Q2Q_WA_CMD *cmd)
{
    Q2Q_MK_SLOT *s;
    ULONGLONG start = KeQueryInterruptTime(), spent;
    LONG k = (LONG)cmd->Color, done;
    BOOLEAN waited = FALSE;
    if (cmd->NumRects >= Q2Q_MK_SLOTS) return;
    s = &Q2qMk[cmd->NumRects];
    for (;;) {
        LARGE_INTEGER timeout;
        if (s->Generation != cmd->Reserved) { InterlockedIncrement(&Q2qMkStale); break; }
        if (s->Done - k >= 0) break;
        if (Q2qWaPreemptRequest) { InterlockedIncrement(&Q2qMkPreempted); break; }
        if (KeQueryInterruptTime() - start >= (ULONGLONG)Q2Q_MK_WAIT_MS * 10000ULL) {
            /* A marker without its submission (failed escape, process gone): count it done. */
            InterlockedIncrement(&Q2qMkTimeouts);
            do {
                done = s->Done;
                if (done - k >= 0) break;
            } while (InterlockedCompareExchange(&s->Done, k, done) != done);
            q2q_mk_event("wddm35_marker_timeout_slot_k", STATUS_TIMEOUT, ((ULONGLONG)cmd->NumRects << 32) | (ULONG)k);
            break;
        }
        waited = TRUE;
        timeout.QuadPart = -20000LL; /* 2 ms */
        KeWaitForSingleObject(&Q2qMkEvent, Executive, KernelMode, FALSE, &timeout);
    }
    spent = (KeQueryInterruptTime() - start) / 10;
    if (waited) InterlockedIncrement(&Q2qMkWaited);
    InterlockedExchangeAdd64(&Q2qMkWaitUs, (LONGLONG)spent);
    if ((LONGLONG)spent > Q2qMkWaitUsMax) InterlockedExchange64(&Q2qMkWaitUsMax, (LONGLONG)spent);
}

static VOID q2q_mk_report(const char *when)
{
    q2q_wddm_event(when, STATUS_SUCCESS, ((ULONGLONG)(ULONG)Q2qMkMarkers << 32) | (ULONG)Q2qMkDone);
    q2q_wddm_event("wddm35_marker_waited_timeouts", STATUS_SUCCESS, ((ULONGLONG)(ULONG)Q2qMkWaited << 32) | (ULONG)Q2qMkTimeouts);
    q2q_wddm_event("wddm35_marker_preempted_stale", STATUS_SUCCESS, ((ULONGLONG)(ULONG)Q2qMkPreempted << 32) | (ULONG)Q2qMkStale);
    q2q_wddm_event("wddm35_marker_slotfull_refused", STATUS_SUCCESS, ((ULONGLONG)(ULONG)Q2qMkSlotFull << 32) | (ULONG)Q2qMkRefused);
    q2q_wddm_event("wddm35_marker_wait_us_total", STATUS_SUCCESS, (ULONGLONG)Q2qMkWaitUs);
    q2q_wddm_event("wddm35_marker_wait_us_max", STATUS_SUCCESS, (ULONGLONG)Q2qMkWaitUsMax);
    q2q_wddm_event("wddm55_marker_deferred_fifofull", STATUS_SUCCESS,
        ((ULONGLONG)(ULONG)Q2qMkDeferred << 32) | (ULONG)Q2qMkPendFull);
}

/* ---- wddm36: GPU copy of a blt (CP_MEMCPY through the msm ring submission) ---- */
#define Q2Q_GB_IB_BYTES (256U * 1024U)
#define Q2Q_GB_CHECKS 4
#define Q2Q_GB_EVENTS 24
static Q2Q_MMUI_BO *Q2qGbIbBo;
static ULONG *Q2qGbIb;
static ULONGLONG Q2qGbIbIova;
static SIZE_T Q2qGbIbBytes;
static volatile LONG Q2qGbOff, Q2qGbBlts, Q2qGbFail, Q2qGbChecked, Q2qGbCheckFail, Q2qGbTooBig, Q2qGbEventsLogged, Q2qGbShape;
static volatile LONGLONG Q2qGbUs, Q2qGbCopied;
static ULONG Q2qGbBefore[64]; /* wddm42 */

static VOID q2q_gb_event(const char *stage, NTSTATUS status, ULONGLONG value)
{
    if (InterlockedIncrement(&Q2qGbEventsLogged) <= Q2Q_GB_EVENTS) q2q_wddm_event(stage, status, value);
}

/* Engine lock held. GPU address of the allocation's first pixel, if it lives in an msm buffer object. */
static BOOLEAN q2q_gb_iova(Q2Q_WA_ALLOC *alloc, ULONGLONG *iova)
{
    Q2Q_MSM_BO *bo;
    if (!alloc || alloc->Magic != Q2Q_WA_MAGIC) return FALSE;
    if (!alloc->Desc.bo) { /* wddm39 */
        if (!alloc->ApGpu || !alloc->ApIova || !alloc->ApVa || alloc->ApBytes < alloc->Desc.size) return FALSE;
        *iova = alloc->ApIova;
        return TRUE;
    }
    bo = q2q_msm_bo(alloc->Desc.bo);
    if (!bo || !bo->Iova || bo->Bytes < (SIZE_T)alloc->Desc.bo_offset + alloc->Desc.size) return FALSE;
    *iova = bo->Iova + alloc->Desc.bo_offset;
    return TRUE;
}

/* wddm39: CPU cache maintenance of the aperture rows [top, bottom) of an operand without a buffer object (cacheable
 * CPU pages, GPU access not coherent with the CPU caches): invalidate FALSE cleans (DC CVAC), TRUE invalidates
 * (DC IVAC); a page-aligned partial MDL of the rows, or the whole view if that MDL cannot be built. */
static VOID q2q_ga_flush(Q2Q_WA_ALLOC *alloc, LONG top, LONG bottom, BOOLEAN invalidate)
{
    SIZE_T first, last;
    PMDL part = NULL;
    if (!alloc->ApMdl || bottom <= top) return;
    first = ((SIZE_T)top * alloc->Desc.pitch) & ~(SIZE_T)(PAGE_SIZE - 1);
    last = ROUND_TO_PAGES((SIZE_T)bottom * alloc->Desc.pitch);
    if (last > alloc->ApBytes) last = alloc->ApBytes;
    if (last > first && (last - first) * 2 < alloc->ApBytes) {
        PUCHAR va = (PUCHAR)MmGetMdlVirtualAddress(alloc->ApMdl) + first;
        part = IoAllocateMdl(va, (ULONG)(last - first), FALSE, FALSE, NULL);
        if (part) IoBuildPartialMdl(alloc->ApMdl, part, va, (ULONG)(last - first));
    }
    if (part) {
        KeFlushIoBuffers(part, invalidate, TRUE);
        IoFreeMdl(part);
    } else {
        InterlockedIncrement(&Q2qGaWhole);
        KeFlushIoBuffers(alloc->ApMdl, invalidate, TRUE);
    }
}

/* wddm39: pixels of the copy and its destination row span, clamped as the copy loop clamps them. */
static ULONG q2q_ga_area(const Q2Q_WA_CMD *cmd, ULONG count, LONG dx, LONG dy, LONG *top, LONG *bottom)
{
    ULONG i, pixels = 0;
    *top = MAXLONG;
    *bottom = 0;
    for (i = 0; i < count; ++i) {
        RECT r = cmd->NumRects ? cmd->Rects[i] : cmd->DstRect;
        if (r.left < 0) r.left = 0;
        if (r.top < 0) r.top = 0;
        if (r.right > (LONG)cmd->Dst->Desc.width) r.right = (LONG)cmd->Dst->Desc.width;
        if (r.bottom > (LONG)cmd->Dst->Desc.height) r.bottom = (LONG)cmd->Dst->Desc.height;
        if (r.left + dx < 0) r.left = -dx;
        if (r.top + dy < 0) r.top = -dy;
        if (r.right + dx > (LONG)cmd->Src->Desc.width) r.right = (LONG)cmd->Src->Desc.width - dx;
        if (r.bottom + dy > (LONG)cmd->Src->Desc.height) r.bottom = (LONG)cmd->Src->Desc.height - dy;
        if (r.right <= r.left || r.bottom <= r.top) continue;
        pixels += (ULONG)(r.right - r.left) * (ULONG)(r.bottom - r.top);
        if (r.top < *top) *top = r.top;
        if (r.bottom > *bottom) *bottom = r.bottom;
    }
    return pixels;
}

/* Engine lock held; s and d are the CPU views of the operands. TRUE when the GPU copied every rectangle. */
static BOOLEAN q2q_gb_copy(const Q2Q_WA_CMD *cmd, PUCHAR s, PUCHAR d, ULONG count, ULONG *pixelsOut)
{
    ULONGLONG si, di, start;
    LONG dx = cmd->SrcRect.left - cmd->DstRect.left, dy = cmd->SrcRect.top - cmd->DstRect.top;
    LONG top = 0, bottom = 0;
    BOOLEAN flush = FALSE;
    ULONGLONG flushed = 0;
    ULONG n = 0, i, pixels = 0, fence = 0, sp = cmd->Src->Desc.pitch, dp = cmd->Dst->Desc.pitch;
    ULONG max = (ULONG)(Q2qGbIbBytes / 4U);
    NTSTATUS status;
    if (Q2qGbOff || cmd->Op != Q2Q_WA_OP_BLT || !q2q_gb_iova(cmd->Src, &si) || !q2q_gb_iova(cmd->Dst, &di)) return FALSE;
    /* wddm41: what the 2D engine accepts (linear, 32 bpp, 64-byte pitch and base, coordinates < 16384) */
    if ((sp & 63U) || (dp & 63U) || (si & 63U) || (di & 63U) || !sp || !dp || sp > 0xffc0U * 64U ||
            cmd->Src->Desc.width > 16383U || cmd->Src->Desc.height > 16383U ||
            cmd->Dst->Desc.width > 16383U || cmd->Dst->Desc.height > 16383U) {
        if (InterlockedIncrement(&Q2qGbShape) <= 4)
            q2q_gb_event("wddm41_gpu_blt_shape_refused_sp_dp_si_di", STATUS_NOT_SUPPORTED,
                ((ULONGLONG)(sp & 0xffff) << 48) | ((ULONGLONG)(dp & 0xffff) << 32) | ((si & 0xffff) << 16) | (di & 0xffff));
        return FALSE;
    }
    if (!cmd->Src->Desc.bo || !cmd->Dst->Desc.bo) { /* wddm39 */
        if (q2q_ga_area(cmd, count, dx, dy, &top, &bottom) < Q2Q_GA_MIN_PIXELS) { InterlockedIncrement(&Q2qGaSmall); return FALSE; }
        flush = TRUE;
    }
    if (!Q2qGbIb) {
        PVOID cpu = NULL;
        PMDL mdl = NULL;
        status = Q2qGpuBoCreateLive(GpuBoOwner, Q2Q_GB_IB_BYTES, &Q2qGbIbBo);
        if (NT_SUCCESS(status))
            status = Q2qGpuBoLiveView(GpuBoOwner, Q2qGbIbBo, &cpu, &Q2qGbIbIova, &Q2qGbIbBytes, &mdl);
        q2q_gb_event("wddm36_gpu_blt_ib_iova", status, Q2qGbIbIova);
        if (!NT_SUCCESS(status) || !cpu || Q2qGbIbBytes < 4096) { InterlockedExchange(&Q2qGbOff, 1); return FALSE; }
        Q2qGbIb = cpu;
        max = (ULONG)(Q2qGbIbBytes / 4U);
    }
    {   /* wddm41: CCU to sysmem (tu_emit_cache_flush_ccu / emit_rb_ccu_cntl, A660) and the r2d state */
        ULONGLONG scratch = Q2qMsmCtlIova + 0x800U;
        Q2qGbIb[n++] = cp_packet(70, 4); Q2qGbIb[n++] = 29U; Q2qGbIb[n++] = (ULONG)scratch; Q2qGbIb[n++] = (ULONG)(scratch >> 32); Q2qGbIb[n++] = 0;
        Q2qGbIb[n++] = cp_packet(70, 4); Q2qGbIb[n++] = 28U; Q2qGbIb[n++] = (ULONG)scratch; Q2qGbIb[n++] = (ULONG)(scratch >> 32); Q2qGbIb[n++] = 0;
        Q2qGbIb[n++] = cp_packet(70, 1); Q2qGbIb[n++] = 25U;
        Q2qGbIb[n++] = cp_packet(70, 1); Q2qGbIb[n++] = 24U;
        Q2qGbIb[n++] = cp_packet(70, 1); Q2qGbIb[n++] = 49U; /* wddm42: CACHE_INVALIDATE (UCHE) */
        Q2qGbIb[n++] = cp_packet(38, 0);
        Q2qGbIb[n++] = cp_packet4(0x8e07, 1); Q2qGbIb[n++] = 0x18000000U;
        Q2qGbIb[n++] = cp_packet4(0x8c01, 1); Q2qGbIb[n++] = 0;
        Q2qGbIb[n++] = cp_packet4(0x8c00, 1); Q2qGbIb[n++] = 0x10f03000U;
        Q2qGbIb[n++] = cp_packet4(0x8400, 1); Q2qGbIb[n++] = 0x10f03000U;
        Q2qGbIb[n++] = cp_packet4(0xacc0, 1); Q2qGbIb[n++] = 0xf180U;
        Q2qGbIb[n++] = cp_packet4(0xb4c0, 5);
        Q2qGbIb[n++] = 0x500030U;
        Q2qGbIb[n++] = (cmd->Src->Desc.width & 0x7fffU) | ((cmd->Src->Desc.height & 0x7fffU) << 15);
        Q2qGbIb[n++] = (ULONG)si; Q2qGbIb[n++] = (ULONG)(si >> 32);
        Q2qGbIb[n++] = ((sp >> 6) << 9) & 0x00fffe00U;
        Q2qGbIb[n++] = cp_packet4(0x8c17, 4);
        Q2qGbIb[n++] = 48U; Q2qGbIb[n++] = (ULONG)di; Q2qGbIb[n++] = (ULONG)(di >> 32); Q2qGbIb[n++] = (dp >> 6) & 0xffffU;
        /* wddm42: emit_blit_fini framing (gallium writes 0 here after its own blits) */
        Q2qGbIb[n++] = cp_packet(38, 0);
        Q2qGbIb[n++] = cp_packet4(0x8e04, 1); Q2qGbIb[n++] = 0x04100000U;
    }
    for (i = 0; i < count; ++i) {
        RECT r = cmd->NumRects ? cmd->Rects[i] : cmd->DstRect;
        LONG w;
        if (r.left < 0) r.left = 0;
        if (r.top < 0) r.top = 0;
        if (r.right > (LONG)cmd->Dst->Desc.width) r.right = (LONG)cmd->Dst->Desc.width;
        if (r.bottom > (LONG)cmd->Dst->Desc.height) r.bottom = (LONG)cmd->Dst->Desc.height;
        if (r.left + dx < 0) r.left = -dx;
        if (r.top + dy < 0) r.top = -dy;
        if (r.right + dx > (LONG)cmd->Src->Desc.width) r.right = (LONG)cmd->Src->Desc.width - dx;
        if (r.bottom + dy > (LONG)cmd->Src->Desc.height) r.bottom = (LONG)cmd->Src->Desc.height - dy;
        w = r.right - r.left;
        if (w <= 0 || r.bottom <= r.top) continue;
        if (n + 12U > max) { InterlockedIncrement(&Q2qGbTooBig); return FALSE; }
        /* wddm41: r2d_coords + r2d_run */
        Q2qGbIb[n++] = cp_packet4(0x8405, 2);
        Q2qGbIb[n++] = ((ULONG)r.left & 0x3fffU) | (((ULONG)r.top & 0x3fffU) << 16);
        Q2qGbIb[n++] = ((ULONG)(r.right - 1) & 0x3fffU) | (((ULONG)(r.bottom - 1) & 0x3fffU) << 16);
        Q2qGbIb[n++] = cp_packet4(0x8401, 4);
        Q2qGbIb[n++] = ((ULONG)(r.left + dx) << 8) & 0x01ffff00U; /* wddm43: A6XX_GRAS_2D_SRC_TL_X encoding */
        Q2qGbIb[n++] = ((ULONG)(r.right - 1 + dx) << 8) & 0x01ffff00U;
        Q2qGbIb[n++] = ((ULONG)(r.top + dy) << 8) & 0x01ffff00U;
        Q2qGbIb[n++] = ((ULONG)(r.bottom - 1 + dy) << 8) & 0x01ffff00U;
        Q2qGbIb[n++] = cp_packet(44, 1);
        Q2qGbIb[n++] = 3U;
        pixels += (ULONG)w * (ULONG)(r.bottom - r.top);
    }
    if (!pixels) { *pixelsOut = 0; return TRUE; }
    {   /* wddm41: the 2D writes out of the CCU before the fence */
        ULONGLONG scratch = Q2qMsmCtlIova + 0x800U;
        if (n + 9U > max) { InterlockedIncrement(&Q2qGbTooBig); return FALSE; }
        Q2qGbIb[n++] = cp_packet(38, 0); /* wddm42 */
        Q2qGbIb[n++] = cp_packet(70, 4); Q2qGbIb[n++] = 29U; Q2qGbIb[n++] = (ULONG)scratch; Q2qGbIb[n++] = (ULONG)(scratch >> 32); Q2qGbIb[n++] = 0;
        Q2qGbIb[n++] = cp_packet(70, 1); Q2qGbIb[n++] = 25U;
    }
    if (Q2qGbChecked < Q2Q_GB_CHECKS) { /* wddm42: destination before, same positions as the check below */
        RECT r0 = cmd->NumRects ? cmd->Rects[0] : cmd->DstRect;
        ULONG k;
        LONG hgt, wid;
        if (r0.left < 0) r0.left = 0;
        if (r0.top < 0) r0.top = 0;
        if (r0.right > (LONG)cmd->Dst->Desc.width) r0.right = (LONG)cmd->Dst->Desc.width;
        if (r0.bottom > (LONG)cmd->Dst->Desc.height) r0.bottom = (LONG)cmd->Dst->Desc.height;
        if (r0.right + dx > (LONG)cmd->Src->Desc.width) r0.right = (LONG)cmd->Src->Desc.width - dx;
        if (r0.bottom + dy > (LONG)cmd->Src->Desc.height) r0.bottom = (LONG)cmd->Src->Desc.height - dy;
        wid = r0.right - r0.left;
        hgt = r0.bottom - r0.top;
        for (k = 0; wid > 0 && hgt > 0 && k < 64; ++k) {
            LONG x = r0.left + (LONG)((ULONG)wid * k / 64U), y = r0.top + (LONG)((ULONG)hgt * ((k * 37U) % 64U) / 64U);
            Q2qGbBefore[k] = *(volatile ULONG *)(d + (SIZE_T)y * dp + (SIZE_T)x * 4);
        }
    }
    start = KeQueryInterruptTime();
    if (flush) { /* wddm39: dirty CPU lines of both operands reach memory before the GPU reads or writes it */
        if (!cmd->Src->Desc.bo) q2q_ga_flush(cmd->Src, top + dy, bottom + dy, FALSE);
        if (!cmd->Dst->Desc.bo) q2q_ga_flush(cmd->Dst, top, bottom, FALSE);
        flushed = KeQueryInterruptTime() - start;
    }
    _DataSynchronizationBarrier();
    status = q2q_msm_ring_submit(&Q2qGbIbIova, &n, 1, &fence);
    if (flush && !cmd->Dst->Desc.bo) { /* wddm39: drop stale CPU lines of the destination */
        ULONGLONG before = KeQueryInterruptTime();
        q2q_ga_flush(cmd->Dst, top, bottom, TRUE);
        flushed += KeQueryInterruptTime() - before;
    }
    if (flush) InterlockedExchangeAdd64(&Q2qGaFlushUs, (LONGLONG)(flushed / 10));
    if (!NT_SUCCESS(status)) {
        InterlockedIncrement(&Q2qGbFail);
        InterlockedExchange(&Q2qGbOff, 1);
        q2q_gb_event("wddm36_gpu_blt_submit_failed_dwords", status, n);
        return FALSE;
    }
    InterlockedExchangeAdd64(&Q2qGbUs, (LONGLONG)((KeQueryInterruptTime() - start) / 10));
    InterlockedExchangeAdd64(&Q2qGbCopied, (LONGLONG)pixels * 4);
    {
        LONG blts = InterlockedIncrement(&Q2qGbBlts);
        if (blts == 1 || blts == 8 || blts == 32 || blts == 100 || blts == 300 || blts == 1000) {
            /* blts | total ms (copy + cache maintenance) | of which cache maintenance ms | pixels of this copy / 64 */
            q2q_ga_event("wddm39_gpu_blts_ms_flushms_pixels64", flush ? STATUS_SUCCESS : STATUS_MORE_ENTRIES,
                ((ULONGLONG)(ULONG)blts << 48) | ((ULONGLONG)((ULONGLONG)Q2qGbUs / 1000U & 0xffff) << 32) |
                ((ULONGLONG)((ULONGLONG)Q2qGaFlushUs / 1000U & 0xffff) << 16) | ((ULONGLONG)pixels >> 6 & 0xffff));
        }
    }
    if (InterlockedIncrement(&Q2qGbChecked) <= Q2Q_GB_CHECKS) {
        /* 64 samples over the first rectangle: the destination must hold the source pixel. */
        RECT r = cmd->NumRects ? cmd->Rects[0] : cmd->DstRect;
        ULONG k, bad = 0;
        LONG hgt, wid;
        if (r.left < 0) r.left = 0;
        if (r.top < 0) r.top = 0;
        if (r.right > (LONG)cmd->Dst->Desc.width) r.right = (LONG)cmd->Dst->Desc.width;
        if (r.bottom > (LONG)cmd->Dst->Desc.height) r.bottom = (LONG)cmd->Dst->Desc.height;
        if (r.right + dx > (LONG)cmd->Src->Desc.width) r.right = (LONG)cmd->Src->Desc.width - dx;
        if (r.bottom + dy > (LONG)cmd->Src->Desc.height) r.bottom = (LONG)cmd->Src->Desc.height - dy;
        wid = r.right - r.left;
        hgt = r.bottom - r.top;
        for (k = 0; wid > 0 && hgt > 0 && k < 64; ++k) {
            LONG x = r.left + (LONG)((ULONG)wid * k / 64U), y = r.top + (LONG)((ULONG)hgt * ((k * 37U) % 64U) / 64U);
            ULONG a = *(volatile ULONG *)(s + (SIZE_T)(y + dy) * sp + (SIZE_T)(x + dx) * 4);
            ULONG b = *(volatile ULONG *)(d + (SIZE_T)y * dp + (SIZE_T)x * 4);
            if (a != b) {
                if (!bad) { /* wddm42: first bad sample: index | source, destination before | after */
                    q2q_gb_event("wddm42_2d_bad_k_src", STATUS_DATA_ERROR, ((ULONGLONG)k << 32) | a);
                    q2q_gb_event("wddm42_2d_bad_before_after", STATUS_DATA_ERROR, ((ULONGLONG)Q2qGbBefore[k] << 32) | b);
                }
                ++bad;
            }
        }
        q2q_gb_event("wddm36_gpu_blt_check_pixels_bad_us", bad ? STATUS_DATA_ERROR : STATUS_SUCCESS,
            ((ULONGLONG)bad << 48) | ((ULONGLONG)pixels << 20) | ((KeQueryInterruptTime() - start) / 10 & 0xfffff));
        if (bad) {
            InterlockedIncrement(&Q2qGbCheckFail);
            InterlockedExchange(&Q2qGbOff, 1);
            return FALSE;
        }
    }
    *pixelsOut = pixels;
    return TRUE;
}

static VOID q2q_gb_report(VOID)
{
    q2q_wddm_event("wddm36_gpu_blts_failures", STATUS_SUCCESS, ((ULONGLONG)(ULONG)Q2qGbBlts << 32) | (ULONG)Q2qGbFail);
    q2q_wddm_event("wddm36_gpu_blt_checkfail_toobig_off", STATUS_SUCCESS,
        ((ULONGLONG)(ULONG)Q2qGbCheckFail << 40) | ((ULONGLONG)(ULONG)Q2qGbTooBig << 8) | (ULONG)Q2qGbOff);
    q2q_wddm_event("wddm36_gpu_blt_us_total", STATUS_SUCCESS, (ULONGLONG)Q2qGbUs);
    q2q_wddm_event("wddm36_gpu_blt_bytes_total", STATUS_SUCCESS, (ULONGLONG)Q2qGbCopied);
    q2q_wddm_event("wddm39_aperture_maps_fail_unmaps_fail", STATUS_SUCCESS,
        ((ULONGLONG)(USHORT)Q2qGaMaps << 48) | ((ULONGLONG)(USHORT)Q2qGaMapFail << 32) |
        ((ULONGLONG)(USHORT)Q2qGaUnmaps << 16) | (USHORT)Q2qGaUnmapFail);
    q2q_wddm_event("wddm39_small_whole", STATUS_SUCCESS, ((ULONGLONG)(ULONG)Q2qGaSmall << 32) | (ULONG)Q2qGaWhole);
}

/* ---- wddm40: CPU copy of large blt rectangles in 4 row bands (3 worker threads + the copy thread) ---- */
#define Q2Q_PC_WORKERS 3U
#define Q2Q_PC_MIN_PIXELS (256U * 1024U)
typedef struct _Q2Q_PC_JOB {
    PUCHAR To, From;
    ULONG ToPitch, FromPitch, Bytes;
    LONG Rows;
} Q2Q_PC_JOB;
static Q2Q_PC_JOB Q2qPcJob[Q2Q_PC_WORKERS];
static KEVENT Q2qPcGo[Q2Q_PC_WORKERS], Q2qPcDone[Q2Q_PC_WORKERS];
static PKTHREAD Q2qPcThread[Q2Q_PC_WORKERS];
static volatile LONG Q2qPcStop, Q2qPcReady, Q2qPcCopies, Q2qPcEvents;
static volatile LONGLONG Q2qPcUs, Q2qPcPixels;

static VOID q2q_pc_rows(const Q2Q_PC_JOB *job)
{
    LONG y;
    for (y = 0; y < job->Rows; ++y)
        RtlCopyMemory(job->To + (SIZE_T)y * job->ToPitch, job->From + (SIZE_T)y * job->FromPitch, job->Bytes);
}

static KSTART_ROUTINE q2q_pc_worker;
static VOID q2q_pc_worker(PVOID context)
{
    ULONG index = (ULONG)(ULONG_PTR)context;
    for (;;) {
        KeWaitForSingleObject(&Q2qPcGo[index], Executive, KernelMode, FALSE, NULL);
        if (Q2qPcStop) break;
        q2q_pc_rows(&Q2qPcJob[index]);
        KeSetEvent(&Q2qPcDone[index], IO_NO_INCREMENT, FALSE);
    }
    PsTerminateSystemThread(STATUS_SUCCESS);
}

static VOID q2q_pc_start(VOID)
{
    OBJECT_ATTRIBUTES attributes;
    ULONG i;
    NTSTATUS status = STATUS_SUCCESS;
    InterlockedExchange(&Q2qPcStop, 0);
    for (i = 0; i < Q2Q_PC_WORKERS && NT_SUCCESS(status); ++i) {
        HANDLE thread = NULL;
        KeInitializeEvent(&Q2qPcGo[i], SynchronizationEvent, FALSE);
        KeInitializeEvent(&Q2qPcDone[i], SynchronizationEvent, FALSE);
        InitializeObjectAttributes(&attributes, NULL, OBJ_KERNEL_HANDLE, NULL, NULL);
        status = PsCreateSystemThread(&thread, THREAD_ALL_ACCESS, &attributes, NULL, NULL, q2q_pc_worker, (PVOID)(ULONG_PTR)i);
        if (NT_SUCCESS(status)) {
            status = ObReferenceObjectByHandle(thread, THREAD_ALL_ACCESS, *PsThreadType, KernelMode, (PVOID *)&Q2qPcThread[i], NULL);
            ZwClose(thread);
            if (!NT_SUCCESS(status)) Q2qPcThread[i] = NULL;
        }
    }
    if (NT_SUCCESS(status)) InterlockedExchange(&Q2qPcReady, 1);
    q2q_wddm_event("wddm40_copy_workers_started", status, i);
}

static VOID q2q_pc_stop(VOID)
{
    ULONG i;
    InterlockedExchange(&Q2qPcReady, 0);
    InterlockedExchange(&Q2qPcStop, 1);
    for (i = 0; i < Q2Q_PC_WORKERS; ++i) {
        if (!Q2qPcThread[i]) continue;
        KeSetEvent(&Q2qPcGo[i], IO_NO_INCREMENT, FALSE);
        KeWaitForSingleObject(Q2qPcThread[i], Executive, KernelMode, FALSE, NULL);
        ObDereferenceObject(Q2qPcThread[i]);
        Q2qPcThread[i] = NULL;
    }
}

/* Copy thread, engine lock held. TRUE when the rectangle was copied in bands. */
static BOOLEAN q2q_pc_copy(PUCHAR to, ULONG toPitch, PUCHAR from, ULONG fromPitch, ULONG bytes, LONG rows)
{
    Q2Q_PC_JOB local;
    LONG band, start = 0;
    ULONG i;
    ULONGLONG t0;
    LONG copies;
    if (!Q2qPcReady || rows < 8 || (ULONGLONG)rows * (bytes / 4U) < Q2Q_PC_MIN_PIXELS) return FALSE;
    t0 = KeQueryInterruptTime();
    band = (rows + (LONG)Q2Q_PC_WORKERS) / (LONG)(Q2Q_PC_WORKERS + 1U);
    for (i = 0; i < Q2Q_PC_WORKERS; ++i) {
        LONG n = rows - start < band ? rows - start : band;
        Q2qPcJob[i].To = to + (SIZE_T)start * toPitch;
        Q2qPcJob[i].From = from + (SIZE_T)start * fromPitch;
        Q2qPcJob[i].ToPitch = toPitch;
        Q2qPcJob[i].FromPitch = fromPitch;
        Q2qPcJob[i].Bytes = bytes;
        Q2qPcJob[i].Rows = n > 0 ? n : 0;
        start += Q2qPcJob[i].Rows;
        KeSetEvent(&Q2qPcGo[i], IO_NO_INCREMENT, FALSE);
    }
    local.To = to + (SIZE_T)start * toPitch;
    local.From = from + (SIZE_T)start * fromPitch;
    local.ToPitch = toPitch;
    local.FromPitch = fromPitch;
    local.Bytes = bytes;
    local.Rows = rows - start;
    q2q_pc_rows(&local);
    for (i = 0; i < Q2Q_PC_WORKERS; ++i) KeWaitForSingleObject(&Q2qPcDone[i], Executive, KernelMode, FALSE, NULL);
    InterlockedExchangeAdd64(&Q2qPcUs, (LONGLONG)((KeQueryInterruptTime() - t0) / 10));
    InterlockedExchangeAdd64(&Q2qPcPixels, (LONGLONG)rows * (bytes / 4U));
    copies = InterlockedIncrement(&Q2qPcCopies);
    if ((copies == 1 || copies == 8 || copies == 32 || copies == 100 || copies == 300 || copies == 1000) &&
            InterlockedIncrement(&Q2qPcEvents) <= 12)
        /* copies | total ms | pixels of this copy / 64 */
        q2q_wddm_event("wddm40_band_copies_ms_pixels64", STATUS_SUCCESS,
            ((ULONGLONG)(ULONG)copies << 48) | ((ULONGLONG)((ULONGLONG)Q2qPcUs / 1000U & 0xffffff) << 24) |
            (((ULONGLONG)rows * (bytes / 4U) >> 6) & 0xffffff));
    return TRUE;
}

/* ---- wddm61: the flipped primary copied into the firmware framebuffer by the GPU 2D engine ---- */
static Q2Q_WA_ALLOC Q2qGbFb;
static volatile LONG Q2qGbFbState; /* 0 untried, 1 mapped, -1 off */
static volatile LONG Q2qGbFbCopies, Q2qGbFbFallbacks;
static PMDL Q2qGbFbMdl; /* kept apart from ApMdl: no CPU cache maintenance on the write-combined framebuffer */

/* Copy thread, engine lock held, PASSIVE_LEVEL. TRUE when the GPU copied the whole frame. */
static BOOLEAN q2q_gb_scanout(Q2Q_WA_ALLOC *src, PUCHAR srcCpu, PUCHAR fb, PHYSICAL_ADDRESS fbPa, ULONG fbPitch,
    ULONG fbWidth, ULONG fbHeight)
{
    Q2Q_WA_CMD cmd;
    ULONG pixels = 0;
    BOOLEAN ok;
    if (Q2qGbFbState < 0 || Q2qGbOff || !src || !srcCpu || !fb || !GpuBoOwner) return FALSE;
    if (src->Desc.width != fbWidth || src->Desc.height != fbHeight) return FALSE;
    if (Q2qGbFbState == 0) {
        SIZE_T bytes = ROUND_TO_PAGES((SIZE_T)fbPitch * fbHeight);
        PMDL mdl;
        PPFN_NUMBER pfn;
        SIZE_T i;
        NTSTATUS status;
        Q2qGbFbState = -1;
        if ((fbPa.QuadPart & (PAGE_SIZE - 1)) || ((ULONG_PTR)fb & (PAGE_SIZE - 1)) || bytes > 0x4000000U) return FALSE;
        mdl = IoAllocateMdl(fb, (ULONG)bytes, FALSE, FALSE, NULL);
        if (!mdl) return FALSE;
        pfn = MmGetMdlPfnArray(mdl);
        for (i = 0; i < bytes / PAGE_SIZE; ++i) pfn[i] = (PFN_NUMBER)((ULONGLONG)(fbPa.QuadPart >> PAGE_SHIFT) + i);
        mdl->MdlFlags |= MDL_PAGES_LOCKED;
        RtlZeroMemory(&Q2qGbFb, sizeof(Q2qGbFb));
        Q2qGbFb.Magic = Q2Q_WA_MAGIC;
        Q2qGbFb.Desc.width = fbWidth;
        Q2qGbFb.Desc.height = fbHeight;
        Q2qGbFb.Desc.pitch = fbPitch;
        Q2qGbFb.Desc.format = 22;
        Q2qGbFb.Desc.size = fbPitch * fbHeight;
        Q2qGbFb.Size = bytes;
        Q2qGbFb.ApVa = fb;
        Q2qGbFbMdl = mdl;
        Q2qGbFb.ApBytes = bytes;
        status = Q2qGpuForeignMap(GpuBoOwner, mdl, &Q2qGbFb.ApGpu, &Q2qGbFb.ApIova);
        q2q_gb_event("wddm61_fb_gpu_view_iova", status, Q2qGbFb.ApIova);
        q2q_gb_event("wddm61_fb_physical_bytes", status, ((ULONGLONG)fbPa.QuadPart << 16) ^ bytes);
        if (!NT_SUCCESS(status)) {
            IoFreeMdl(mdl);
            Q2qGbFbMdl = NULL;
            return FALSE;
        }
        Q2qGbFbState = 1;
    }
    RtlZeroMemory(&cmd, sizeof(cmd));
    cmd.Op = Q2Q_WA_OP_BLT;
    cmd.Src = src;
    cmd.Dst = &Q2qGbFb;
    cmd.SrcRect.right = cmd.DstRect.right = (LONG)fbWidth;
    cmd.SrcRect.bottom = cmd.DstRect.bottom = (LONG)fbHeight;
    ok = q2q_gb_copy(&cmd, srcCpu, fb, 1, &pixels);
    if (ok) {
        LONG n = InterlockedIncrement(&Q2qGbFbCopies);
        if (n == 1 || n == 100 || n == 1000 || n == 5000)
            q2q_gb_event("wddm61_fb_gpu_copies_fallbacks", STATUS_SUCCESS, ((ULONGLONG)(ULONG)n << 32) | (ULONG)Q2qGbFbFallbacks);
    } else InterlockedIncrement(&Q2qGbFbFallbacks);
    return ok;
}

static VOID q2q_gb_scanout_release(VOID)
{
    if (Q2qGbFbState == 1 && Q2qGbFb.ApGpu) {
        NTSTATUS status = Q2qGpuForeignUnmap(GpuBoOwner, Q2qGbFb.ApGpu);
        q2q_gb_event("wddm61_fb_gpu_view_released", status, ((ULONGLONG)(ULONG)Q2qGbFbCopies << 32) | (ULONG)Q2qGbFbFallbacks);
        Q2qGbFb.ApGpu = NULL;
    }
    if (Q2qGbFbMdl) { IoFreeMdl(Q2qGbFbMdl); Q2qGbFbMdl = NULL; }
    Q2qGbFbState = -1;
}

static VOID q2q_wa_execute(const Q2Q_WA_CMD *cmd)
{
    PUCHAR s, d;
    ULONG i, count = cmd->NumRects ? cmd->NumRects : 1, pixels = 0;
    LONG dx = cmd->SrcRect.left - cmd->DstRect.left, dy = cmd->SrcRect.top - cmd->DstRect.top;
    if (cmd->Op == Q2Q_WA_OP_MARKER) { q2q_mk_wait(cmd); return; } /* wddm35 */
    if (cmd->Op != Q2Q_WA_OP_BLT && cmd->Op != Q2Q_WA_OP_FILL) return;
    KeWaitForSingleObject(&Q2qEngineLock, Executive, KernelMode, FALSE, NULL);
    d = q2q_wa_pixels(cmd->Dst);
    s = cmd->Op == Q2Q_WA_OP_BLT ? q2q_wa_pixels(cmd->Src) : NULL;
    if (!d || (cmd->Op == Q2Q_WA_OP_BLT && !s) || cmd->Dst->Desc.pitch < cmd->Dst->Desc.width * 4 ||
            (s && cmd->Src->Desc.pitch < cmd->Src->Desc.width * 4)) {
        KeReleaseMutex(&Q2qEngineLock, FALSE);
        InterlockedIncrement(&Q2qWaBltNoView);
        q2q_wa_event(7, "wddm10_blt_without_cpu_view", STATUS_UNSUCCESSFUL,
            ((ULONGLONG)(s ? 1 : 0) << 33) | ((ULONGLONG)(d ? 1 : 0) << 32) | cmd->Op);
        return;
    }
    if (s && q2q_gb_copy(cmd, s, d, count, &pixels)) goto copied; /* wddm36 */
    q2q_msm_wait_idle(); /* wddm55: the CPU reads or writes what submitted GPU work may still write */
    for (i = 0; i < count; ++i) {
        RECT r = cmd->NumRects ? cmd->Rects[i] : cmd->DstRect;
        LONG y, w;
        if (r.left < 0) r.left = 0;
        if (r.top < 0) r.top = 0;
        if (r.right > (LONG)cmd->Dst->Desc.width) r.right = (LONG)cmd->Dst->Desc.width;
        if (r.bottom > (LONG)cmd->Dst->Desc.height) r.bottom = (LONG)cmd->Dst->Desc.height;
        if (s) {
            if (r.left + dx < 0) r.left = -dx;
            if (r.top + dy < 0) r.top = -dy;
            if (r.right + dx > (LONG)cmd->Src->Desc.width) r.right = (LONG)cmd->Src->Desc.width - dx;
            if (r.bottom + dy > (LONG)cmd->Src->Desc.height) r.bottom = (LONG)cmd->Src->Desc.height - dy;
        }
        w = r.right - r.left;
        if (w <= 0 || r.bottom <= r.top) continue;
        if (s && q2q_pc_copy(d + (SIZE_T)r.top * cmd->Dst->Desc.pitch + (SIZE_T)r.left * 4, cmd->Dst->Desc.pitch,
                s + (SIZE_T)(r.top + dy) * cmd->Src->Desc.pitch + (SIZE_T)(r.left + dx) * 4, cmd->Src->Desc.pitch,
                (ULONG)w * 4U, r.bottom - r.top)) { /* wddm40 */
            pixels += (ULONG)w * (ULONG)(r.bottom - r.top);
            continue;
        }
        for (y = r.top; y < r.bottom; ++y) {
            PUCHAR to = d + (SIZE_T)y * cmd->Dst->Desc.pitch + (SIZE_T)r.left * 4;
            if (s) RtlCopyMemory(to, s + (SIZE_T)(y + dy) * cmd->Src->Desc.pitch + (SIZE_T)(r.left + dx) * 4, (SIZE_T)w * 4);
            else {
                LONG x;
                for (x = 0; x < w; ++x) ((ULONG UNALIGNED *)to)[x] = cmd->Color;
            }
        }
        pixels += (ULONG)w * (ULONG)(r.bottom - r.top);
    }
copied:
    q2q_disp_present_rects(cmd->Dst, cmd->NumRects ? cmd->Rects : &cmd->DstRect, count);
    KeReleaseMutex(&Q2qEngineLock, FALSE);
    InterlockedIncrement(&Q2qWaBlts);
    InterlockedExchangeAdd(&Q2qWaBltPixels, (LONG)pixels);
    q2q_wa_event(8, "wddm10_blt_done", STATUS_SUCCESS,
        ((ULONGLONG)cmd->Op << 60) | ((ULONGLONG)(cmd->Src ? cmd->Src->Desc.bo : 0) << 44) |
        ((ULONGLONG)cmd->Dst->Desc.kind << 40) | ((ULONGLONG)(cmd->Dst->Desc.bo & 0xff) << 32) | pixels);
}

static KSTART_ROUTINE q2q_wa_thread;
static VOID q2q_wa_thread(PVOID context)
{
    PVOID objects[2];
    UNREFERENCED_PARAMETER(context);
    objects[0] = &Q2qWaStop;
    objects[1] = &Q2qWaKick;
    for (;;) {
        NTSTATUS status = KeWaitForMultipleObjects(2, objects, WaitAny, Executive, KernelMode, FALSE, NULL, NULL);
        if (status == STATUS_WAIT_0) break;
        for (;;) {
            Q2Q_WA_ITEM *item = NULL;
            KIRQL irql;
            ULONG i;
            if (InterlockedExchange(&Q2qWaPreemptRequest, 0)) {
                /* What was queued and not started is preempted: the scheduler submits it again. */
                KeAcquireSpinLock(&Q2qWaLock, &irql);
                Q2qWaHead = Q2qWaTail;
                KeReleaseSpinLock(&Q2qWaLock, irql);
                InterlockedIncrement(&Q2qWaPreempts);
                InterlockedExchange(&Q2qWddmPreemptPending, 1);
                if (Q2qWddmStarted) KeInsertQueueDpc(&Q2qWddmCompleteDpc, NULL, NULL);
            }
            q2q_disp_thread_work();
            KeAcquireSpinLock(&Q2qWaLock, &irql);
            if (Q2qWaHead != Q2qWaTail) item = &Q2qWaQueue[Q2qWaHead % Q2Q_WA_QUEUE];
            KeReleaseSpinLock(&Q2qWaLock, irql);
            if (!item) break;
            for (i = 0; i < item->Count; ++i) q2q_wa_execute(&item->Cmd[i]);
            InterlockedExchange(&Q2qWddmSubmitted, (LONG)item->Fence);
            KeAcquireSpinLock(&Q2qWaLock, &irql);
            ++Q2qWaHead;
            KeReleaseSpinLock(&Q2qWaLock, irql);
            if (Q2qWddmStarted) KeInsertQueueDpc(&Q2qWddmCompleteDpc, NULL, NULL);
            if (Q2qMkMarkers && (item->Fence % 2000U) == 0 && Q2qMkEventsLogged < Q2Q_MK_EVENTS)
                q2q_mk_event("wddm35_marker_markers_done_at_fence", STATUS_SUCCESS,
                    ((ULONGLONG)(ULONG)Q2qMkMarkers << 32) | (ULONG)Q2qMkDone);
        }
    }
    PsTerminateSystemThread(STATUS_SUCCESS);
}

/* Any IRQL <= DISPATCH_LEVEL. Every submission goes through the queue so that fences stay ordered. */
static VOID q2q_wa_submit(const DXGKARG_SUBMITCOMMAND *submit)
{
    Q2Q_WA_ITEM *item = NULL;
    KIRQL irql;
    ULONG start = submit->DmaBufferPrivateDataSubmissionStartOffset, end = submit->DmaBufferPrivateDataSubmissionEndOffset;
    q2q_wa_event(14, "wddm26_submit_fence_dma_private", STATUS_SUCCESS,
        ((ULONGLONG)submit->SubmissionFenceId << 32) | ((ULONGLONG)(submit->DmaBufferSubmissionEndOffset -
        submit->DmaBufferSubmissionStartOffset) << 16) | ((end - start) & 0xffff));
    if (!Q2qWaThread) {
        InterlockedExchange(&Q2qWddmSubmitted, (LONG)submit->SubmissionFenceId);
        if (Q2qWddmStarted) KeInsertQueueDpc(&Q2qWddmCompleteDpc, NULL, NULL);
        return;
    }
    KeAcquireSpinLock(&Q2qWaLock, &irql);
    if (Q2qWaTail - Q2qWaHead < Q2Q_WA_QUEUE) {
        item = &Q2qWaQueue[Q2qWaTail % Q2Q_WA_QUEUE];
        item->Fence = submit->SubmissionFenceId;
        item->Count = 0;
        if (submit->pDmaBufferPrivateData && end > start) {
            const UCHAR *bytes = (const UCHAR *)submit->pDmaBufferPrivateData;
            ULONG offset;
            for (offset = start; offset + sizeof(Q2Q_WA_CMD) <= end && item->Count < Q2Q_WA_ITEM_CMDS;
                    offset += sizeof(Q2Q_WA_CMD))
                RtlCopyMemory(&item->Cmd[item->Count++], bytes + offset, sizeof(Q2Q_WA_CMD));
        }
        ++Q2qWaTail;
    }
    KeReleaseSpinLock(&Q2qWaLock, irql);
    if (!item) {
        /* Never seen with a hardware queue of a few buffers; the work of this buffer is lost, its fence is not. */
        q2q_wa_event(9, "wddm10_submit_queue_full", STATUS_INSUFFICIENT_RESOURCES, submit->SubmissionFenceId);
        return;
    }
    KeSetEvent(&Q2qWaKick, IO_NO_INCREMENT, FALSE);
}

/* DxgkDdiPreemptCommand, any IRQL <= DISPATCH_LEVEL. */
static VOID q2q_wa_preempt(ULONG fence)
{
    InterlockedExchange(&Q2qWddmPreemptFence, (LONG)fence);
    if (Q2qWaThread) {
        InterlockedExchange(&Q2qWaPreemptRequest, 1);
        KeSetEvent(&Q2qWaKick, IO_NO_INCREMENT, FALSE);
    } else {
        InterlockedExchange(&Q2qWddmPreemptPending, 1);
        if (Q2qWddmStarted) KeInsertQueueDpc(&Q2qWddmCompleteDpc, NULL, NULL);
    }
}

static VOID q2q_wa_start(VOID)
{
    OBJECT_ATTRIBUTES attributes;
    HANDLE thread = NULL;
    NTSTATUS status;
    KeInitializeSpinLock(&Q2qWaLock);
    KeInitializeSpinLock(&Q2qMkLock); /* wddm35 */
    KeInitializeEvent(&Q2qMkEvent, SynchronizationEvent, FALSE);
    KeInitializeEvent(&Q2qWaKick, SynchronizationEvent, FALSE);
    KeInitializeEvent(&Q2qWaStop, NotificationEvent, FALSE);
    InitializeObjectAttributes(&attributes, NULL, OBJ_KERNEL_HANDLE, NULL, NULL);
    status = PsCreateSystemThread(&thread, THREAD_ALL_ACCESS, &attributes, NULL, NULL, q2q_wa_thread, NULL);
    if (NT_SUCCESS(status)) {
        status = ObReferenceObjectByHandle(thread, THREAD_ALL_ACCESS, *PsThreadType, KernelMode, (PVOID *)&Q2qWaThread, NULL);
        ZwClose(thread);
        if (!NT_SUCCESS(status)) Q2qWaThread = NULL;
    }
    q2q_wddm_event("wddm10_copy_thread_started", status, 0);
    if (NT_SUCCESS(status)) q2q_pc_start(); /* wddm40 */
    if (NT_SUCCESS(status)) InterlockedExchange(&Q2qMkReady, 1);
}

static VOID q2q_wa_stop(VOID)
{
    InterlockedExchange(&Q2qMkReady, 0); /* wddm35 */
    if (Q2qWaThread) {
        KeSetEvent(&Q2qWaStop, IO_NO_INCREMENT, FALSE);
        KeWaitForSingleObject(Q2qWaThread, Executive, KernelMode, FALSE, NULL);
        ObDereferenceObject(Q2qWaThread);
        Q2qWaThread = NULL;
    }
    q2q_pc_stop(); /* wddm40: after the copy thread, the only user of the workers */
    KeWaitForSingleObject(&Q2qEngineLock, Executive, KernelMode, FALSE, NULL);
    q2q_gb_scanout_release(); /* wddm61 */
    KeReleaseMutex(&Q2qEngineLock, FALSE);
    q2q_wddm_event("wddm10_blts_pixels", STATUS_SUCCESS, ((ULONGLONG)(ULONG)Q2qWaBlts << 32) | (ULONG)Q2qWaBltPixels);
    q2q_wddm_event("wddm10_blts_without_view_live_allocations", STATUS_SUCCESS,
        ((ULONGLONG)(ULONG)Q2qWaBltNoView << 32) | (ULONG)Q2qWaLive);
    q2q_wddm_event("wddm29_open_by_id_by_bo", STATUS_SUCCESS,
        ((ULONGLONG)(ULONG)Q2qWaOpenById << 32) | (ULONG)Q2qWaOpenByBo);
    q2q_wddm_event("wddm29_open_by_handle_data_null", STATUS_SUCCESS,
        ((ULONGLONG)(ULONG)Q2qWaOpenByHandleData << 32) | (ULONG)Q2qWaOpenNull);
    q2q_wddm_event("wddm29_unregistered_allocations", STATUS_SUCCESS, (ULONG)Q2qWaUnregistered);
    q2q_mk_report("wddm35_marker_markers_done");
    q2q_gb_report();
}
