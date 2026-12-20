/* SPDX-License-Identifier: GPL-2.0-only
 * reclaim (2026-11-29): q2q_wddm_scan_adopt2.inc + three entry fields (msm handle, kind 1 = inner adoption, last scan time),
 *   set at an inner adoption and cleared whenever the entry is committed or freed; q2q_scan_reclaim
 *   (q2q_wddm_disp_w34_reclaim.inc) uses them to free an idle inner entry. Lines added only.
 * wddm74: q2q_wddm_scan_adopt.inc with size classes (inner primaries and cover primaries) and one staging buffer for
 * the cover source: q2q_scan_pool_add appends entries of one size, the reservation takes the smallest free entry that
 * fits, and every contiguous buffer comes from q2q_scan_contig_alloc.
 * wddm72: the contiguous scanout pool of wddm71 (q2q_wddm_scan_pool.inc), used for the buffers DWM actually FLIPS.
 *
 * wddm71 measured: the 4 pool entries went to the first four 16 MiB GEM_NEW requests, only one of which became a
 * flipped primary; DWM flips three primaries, so 1 flip in 3 was direct and 2 in 3 were still copied by the CPU
 * (2183 direct / 4347 copies). A GEM_NEW request cannot tell a primary from another screen-sized buffer (the
 * user-mode driver marks presentable resources PIPE_BIND_DISPLAY_TARGET, never MSM_BO_SCANOUT).
 *
 * Here GEM_NEW allocates normal live buffers again, and the copy thread gives a flipped primary a pool entry the
 * first time it is flipped (q2q_wddm_disp_w14.inc): with the engine lock held, its last submission retired and no
 * user view, its contents are copied into the entry and Q2qGpuBoAdoptPages (q2q_live_adopt_tail.c.inc) maps the
 * entry's pages at the buffer's SAME GPU address; the original pages stay allocated until the buffer is released.
 * Pool: up to Q2Q_SCAN_POOL buffers of the largest accepted primary size reserved ONCE at the display start
 * (contiguous allocator, 0 .. 4 GiB - 1, write-combined, the allocation the wddm69 cover experiment proved), never
 * freed. q2q_scan_bo_destroy (msm destroy) returns an adopted buffer's entry; any other buffer goes to
 * Q2qGpuBoDestroyLive unchanged. No register access.
 */
#define Q2Q_SCAN_POOL 8
#define Q2Q_SCAN_RESERVED ((PVOID)(ULONG_PTR)1)
static volatile SIZE_T Q2qScanWantBytes;
static volatile LONG Q2qScanContigMade, Q2qScanContigMiss, Q2qScanPoolReleased;
typedef struct _Q2Q_SCAN_POOL_ENTRY {
    PUCHAR Va;
    ULONG Pa;
    SIZE_T Bytes;
    PMDL Mdl;          /* over the adopted buffer's size, while adopted */
    PMDL OldMdl;       /* the adopted buffer's original pages and kernel view, freed with it */
    PVOID OldCpu;
    PVOID volatile Bo; /* the adopted Q2Q_MMUI_BO, Q2Q_SCAN_RESERVED while being adopted, NULL when free */
    ULONG WitnessOld, WitnessNew, Checked;
    LONG64 AdoptQpc;
    ULONG Handle;       /* reclaim: msm handle of an inner adoption, 0 otherwise */
    LONG Kind;          /* reclaim: 1 = adopted by q2q_scan_adopt (inner), 0 = free, reserved or cover */
    LONG64 LastScanQpc; /* reclaim: adoption or last direct inner flip from this entry */
} Q2Q_SCAN_POOL_ENTRY;
static Q2Q_SCAN_POOL_ENTRY Q2qScanPool[Q2Q_SCAN_POOL];
static volatile LONG Q2qScanPoolCount;

NTSTATUS Q2qGpuBoCreateLive(Q2Q_MMUI_MEMORY *owner, SIZE_T bytes, Q2Q_MMUI_BO **pointer);    /* live-range TU */
NTSTATUS Q2qGpuBoDestroyLive(Q2Q_MMUI_MEMORY *owner, Q2Q_MMUI_BO **pointer);                 /* live-range TU */
NTSTATUS Q2qGpuBoAdoptPages(Q2Q_MMUI_MEMORY *owner, Q2Q_MMUI_BO *bo, PMDL mdl, PVOID cpu,
    PMDL *oldMdl, PVOID *oldCpu);                                                            /* live-range TU */
NTSTATUS Q2qGpuBoReleaseAdopted(Q2Q_MMUI_MEMORY *owner, Q2Q_MMUI_BO **pointer, PMDL oldMdl, PVOID oldCpu);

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

/* PASSIVE_LEVEL. One physically contiguous write-combined buffer below 4 GiB, never freed by its users. */
static PVOID q2q_scan_contig_alloc(SIZE_T bytes, ULONG *paOut)
{
    PHYSICAL_ADDRESS low, high, boundary, pa;
    PVOID va;
    *paOut = 0;
    low.QuadPart = 0; high.QuadPart = 0xFFFFFFFFLL; boundary.QuadPart = 0;
    va = MmAllocateContiguousMemorySpecifyCache(bytes, low, high, boundary, MmWriteCombined);
    if (!va) return NULL;
    pa = MmGetPhysicalAddress(va);
    if (!pa.QuadPart || (pa.QuadPart & (PAGE_SIZE - 1)) || (ULONGLONG)pa.QuadPart + bytes > 0x100000000ULL) {
        q2q_wddm_event("wddm71_scan_pool_buffer_out_of_range", STATUS_CONFLICTING_ADDRESSES, (ULONGLONG)pa.QuadPart);
        MmFreeContiguousMemorySpecifyCache(va, bytes, MmWriteCombined);
        return NULL;
    }
    *paOut = (ULONG)pa.QuadPart;
    return va;
}

/* PASSIVE_LEVEL, display start: `count` more entries for primaries of up to `want` bytes plus a quarter. */
static VOID q2q_scan_pool_add(SIZE_T want, LONG count)
{
    SIZE_T bytes = ROUND_TO_PAGES(want + (want >> 2));
    LONG i = Q2qScanPoolCount, added = 0;
    if (!want || bytes > 0x4000000) return;
    for (; added < count && i < Q2Q_SCAN_POOL; ++added, ++i) {
        ULONG pa = 0;
        PVOID va = q2q_scan_contig_alloc(bytes, &pa);
        if (!va) {
            q2q_wddm_event("wddm71_scan_pool_buffer_refused", STATUS_INSUFFICIENT_RESOURCES, ((ULONGLONG)i << 32) | bytes);
            break;
        }
        RtlZeroMemory(&Q2qScanPool[i], sizeof(Q2qScanPool[i]));
        Q2qScanPool[i].Va = va;
        Q2qScanPool[i].Pa = pa;
        Q2qScanPool[i].Bytes = bytes;
        q2q_wddm_event("wddm71_scan_pool_buffer_pa_bytes", STATUS_SUCCESS, ((ULONGLONG)pa << 32) | bytes);
    }
    KeMemoryBarrier();
    InterlockedExchange(&Q2qScanPoolCount, i);
    q2q_wddm_event("wddm71_scan_pool_buffers", STATUS_SUCCESS, (ULONG)i);
}

/* PASSIVE_LEVEL, display start, once: `want` = the page-rounded primary size of the mode handed over. */
static VOID q2q_scan_pool_init(SIZE_T want)
{
    if (!Q2qScanPoolCount) q2q_scan_pool_add(want, 4);
}

/* Copy thread, engine lock held. A free entry for a buffer of `bytes`, reserved, with a locked MDL over its first
 * `bytes` checked as one contiguous run at the entry's address; NULL if none. */
static Q2Q_SCAN_POOL_ENTRY *q2q_scan_pool_reserve(SIZE_T bytes)
{
    LONG i, count = Q2qScanPoolCount, best;
    if (bytes > MAXULONG) return NULL;
    for (;;) {
        Q2Q_SCAN_POOL_ENTRY *entry;
        PMDL mdl;
        ULONG pa = 0;
        best = -1;
        for (i = 0; i < count; ++i)   /* wddm74: the smallest free entry that fits */
            if (Q2qScanPool[i].Va && bytes <= Q2qScanPool[i].Bytes && !Q2qScanPool[i].Bo &&
                    (best < 0 || Q2qScanPool[i].Bytes < Q2qScanPool[best].Bytes)) best = i;
        if (best < 0) return NULL;
        entry = &Q2qScanPool[best];
        if (InterlockedCompareExchangePointer((PVOID volatile *)&entry->Bo, Q2Q_SCAN_RESERVED, NULL) != NULL)
            continue;
        mdl = IoAllocateMdl(entry->Va, (ULONG)bytes, FALSE, FALSE, NULL);
        if (!mdl) { InterlockedExchangePointer((PVOID volatile *)&entry->Bo, NULL); return NULL; }
        __try {
            MmProbeAndLockPages(mdl, KernelMode, IoWriteAccess);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            IoFreeMdl(mdl);
            InterlockedExchangePointer((PVOID volatile *)&entry->Bo, NULL);
            return NULL;
        }
        if (MmGetMdlByteCount(mdl) != bytes || MmGetMdlByteOffset(mdl) || !q2q_scan_mdl_contiguous(mdl, bytes, &pa) ||
                pa != entry->Pa) {
            MmUnlockPages(mdl);
            IoFreeMdl(mdl);
            InterlockedExchangePointer((PVOID volatile *)&entry->Bo, NULL);
            return NULL;
        }
        entry->Mdl = mdl;
        return entry;
    }
}

/* The reservation is given up (nothing was adopted). */
static VOID q2q_scan_pool_cancel(Q2Q_SCAN_POOL_ENTRY *entry)
{
    if (entry->Mdl) {
        MmUnlockPages(entry->Mdl);
        IoFreeMdl(entry->Mdl);
        entry->Mdl = NULL;
    }
    InterlockedExchangePointer((PVOID volatile *)&entry->Bo, NULL);
}

/* Copy thread, engine lock held, contents already copied into entry->Va: the buffer's GPU address now maps the
 * entry's pages. On failure the reservation is given up and the buffer keeps its own pages. */
static NTSTATUS q2q_scan_pool_commit(Q2Q_SCAN_POOL_ENTRY *entry, Q2Q_MMUI_MEMORY *owner, Q2Q_MMUI_BO *bo)
{
    PMDL oldMdl = NULL;
    PVOID oldCpu = NULL;
    NTSTATUS status;
    KeMemoryBarrier();
    status = Q2qGpuBoAdoptPages(owner, bo, entry->Mdl, entry->Va, &oldMdl, &oldCpu);
    if (!NT_SUCCESS(status)) {
        q2q_scan_pool_cancel(entry);
        return status;
    }
    entry->OldMdl = oldMdl;
    entry->OldCpu = oldCpu;
    entry->Checked = 0;
    entry->Kind = 0; entry->Handle = 0; /* reclaim: q2q_scan_adopt sets them for an inner adoption */
    InterlockedExchangePointer((PVOID volatile *)&entry->Bo, bo);
    InterlockedIncrement(&Q2qScanContigMade);
    return STATUS_SUCCESS;
}

/* GEM_NEW: normal live buffers (wddm72; adoption happens at the first flip). */
static NTSTATUS q2q_scan_bo_create(Q2Q_MMUI_MEMORY *owner, SIZE_T bytes, Q2Q_MMUI_BO **pointer)
{
    return Q2qGpuBoCreateLive(owner, bytes, pointer);
}

/* msm destroy (engine lock and scan lock held): an adopted buffer frees its original pages and returns its entry;
 * the rest as before. */
static NTSTATUS q2q_scan_bo_destroy(Q2Q_MMUI_MEMORY *owner, Q2Q_MMUI_BO **pointer)
{
    LONG i, count = Q2qScanPoolCount;
    for (i = 0; *pointer && i < count; ++i) {
        Q2Q_SCAN_POOL_ENTRY *entry = &Q2qScanPool[i];
        if (entry->Bo == (PVOID)*pointer) {
            NTSTATUS status = Q2qGpuBoReleaseAdopted(owner, pointer, entry->OldMdl, entry->OldCpu);
            if (!NT_SUCCESS(status)) return status; /* the entry stays taken with its buffer object */
            entry->OldMdl = NULL;
            entry->OldCpu = NULL;
            if (entry->Mdl) {
                MmUnlockPages(entry->Mdl);
                IoFreeMdl(entry->Mdl);
                entry->Mdl = NULL;
            }
            entry->Kind = 0; entry->Handle = 0; /* reclaim */
            InterlockedExchangePointer((PVOID volatile *)&entry->Bo, NULL);
            InterlockedIncrement(&Q2qScanPoolReleased);
            return STATUS_SUCCESS;
        }
    }
    return Q2qGpuBoDestroyLive(owner, pointer);
}

/* Sampled checksum of every 64th row of a buffer (CPU view), for the adoption witness. */
static ULONG q2q_scan_witness(PUCHAR cpu, ULONG pitch, ULONG rows, ULONG rowBytes)
{
    ULONG y, x, sum = 0x811c9dc5U;
    for (y = 0; y < rows; y += 64)
        for (x = 0; x + 4 <= rowBytes; x += 64) {
            sum ^= *(volatile ULONG *)(cpu + (SIZE_T)y * pitch + x);
            sum *= 0x01000193U;
        }
    return sum;
}
