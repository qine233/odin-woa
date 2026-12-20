/* SPDX-License-Identifier: GPL-2.0-only
 * wddm5: the Linux msm DRM ioctl set over DxgkDdiEscape, on the engine of wddm4.
 *
 * The protocol is the one the Mesa ARM64 user-mode driver already built for this project
 * speaks (src/freedreno/drm/wddm/topazgpu_escape.h of the Topaz overlay): one escape is one
 * msm ioctl with the Linux structs (msm_drm_k.h). Only the protocol and the dispatch shape
 * follow that reference; memory and submission are this driver's own:
 *   - buffers are created live in the native CB0 range through the MMUI provider
 *     (q2q_gpu_bo_live.c) and the provider assigns their GPU address;
 *   - a submission appends one CP_INDIRECT_BUFFER per command buffer and the fence
 *     CP_EVENT_WRITE(CACHE_FLUSH_TS | IRQ) of the verified stream to the ring, publishes
 *     CP_RB_WPTR behind the same gates, and waits for the fence interrupt through the port
 *     DPC; it returns when the GPU has retired it (synchronous), so WAIT_FENCE never blocks.
 * Registers written: RBBM_INT_0_MASK (0x38) and CP_RB_WPTR (byte 0x201c), as wddm4.
 * Buffer addresses in a command stream are the caller's responsibility, as in Linux with
 * softpin: the GPU can only reach what the CB0 page tables map.
 */
#include "msm_drm_k.h"
#include "topazgpu_escape.h"
C_ASSERT(sizeof(struct topazgpu_escape) == 16 + TOPAZGPU_ESC_MAX_DATA);
#define Q2Q_MSM_VERSION_MINOR 9 /* FD_VERSION_VA_SIZE, as the reference KMD reports */
#define Q2Q_MSM_BOS 8192U /* wddm32 */
#define Q2Q_MSM_SHARES 6U
#define Q2Q_MSM_BO_MAX_BYTES 0x30000000U /* h4r6cv2bo: 768 MiB (wddm32: 256 MiB) */
#define Q2Q_MSM_MAX_CMDS 512U
#define Q2Q_MSM_MAX_SUBMIT_BOS 4096U /* wddm32 */
#define Q2Q_MSM_GMEM_BYTES 0x180000U    /* a660v2: 1.5 MiB (adreno-gpulist.h of the q2q kernel) */
#define Q2Q_MSM_CHIP_ID 0x06060001U     /* q2q device tree qcom,chipid */
#define Q2Q_MSM_EVENTS_PER_KIND 48

NTSTATUS Q2qGpuBoCreateLive(Q2Q_MMUI_MEMORY *owner, SIZE_T bytes, Q2Q_MMUI_BO **pointer);
extern PETHREAD volatile Q2qLiveCachedThread; /* wddm96: q2q_gpu_bo_live_range.c */
NTSTATUS Q2qGpuBoDestroyLive(Q2Q_MMUI_MEMORY *owner, Q2Q_MMUI_BO **pointer);
NTSTATUS Q2qGpuBoLiveView(Q2Q_MMUI_MEMORY *owner, Q2Q_MMUI_BO *bo, PVOID *cpu, ULONGLONG *iova,
    SIZE_T *bytes, PMDL *mdl);

typedef struct _Q2Q_MSM_BO {
    Q2Q_MMUI_BO *Bo;
    PVOID Cpu;
    PMDL Mdl;
    ULONGLONG Iova;
    SIZE_T Bytes;
    ULONG Flags;
    ULONG LastFence;
    BOOLEAN Zombie; /* wddm55 */
    /* wddm13: one entry per client device that holds the buffer (creator or GEM_OPEN) and its view */
    struct _Q2Q_MSM_SHARE {
        BOOLEAN Used;
        ULONG Refs;
        PVOID Owner;
        PEPROCESS Process;
        PVOID Va;
    } Share[Q2Q_MSM_SHARES];
} Q2Q_MSM_BO;
typedef struct _Q2Q_MSM_SHARE Q2Q_MSM_SHARE;
static Q2Q_MSM_BO Q2qMsmBo[Q2Q_MSM_BOS];
static Q2Q_MMUI_BO *Q2qMsmCtlBo;
static volatile ULONG *Q2qMsmCtl;
static ULONGLONG Q2qMsmCtlIova;
static ULONG Q2qMsmFence, Q2qMsmCompleted, Q2qMsmLiveBytes, Q2qMsmLiveCount;
static LONG Q2qMsmSeen[8];
static PVOID Q2qMsmCurrentOwner;
static volatile LONG Q2qMsmNewFailures;
/* ---- wddm55: asynchronous submission state ---- */
#define Q2Q_MSM_HANG_MS 2500
#define Q2Q_MSM_INFLIGHT_HIGH 24 /* wddm59 */
#define Q2Q_GX_GATE_CACHE_MS 20 /* wddm83 */
static volatile LONG64 Q2qGxGateOkTime; /* interrupt time of the last full gate that passed, 0 = none */
static volatile LONG Q2qGxGateFull, Q2qGxGateCached, Q2qGxGateFailed;
#define Q2Q_MSM_INFLIGHT_LOW 12
static volatile LONG Q2qMsmStatThrottles;
static VOID q2q_mk_retire(ULONG completed);
static KEVENT Q2qMsmRetireEvent;
static volatile LONG Q2qMsmRetireInit;
static ULONG Q2qMsmLastSubmit;
static volatile LONG64 Q2qMsmProgressQpc;
static LONGLONG Q2qMsmFreq;
static volatile LONG Q2qMsmZombies;
static volatile LONG Q2qMsmStatRetires, Q2qMsmStatWaits, Q2qMsmStatWaitTimeouts, Q2qMsmStatSpaceWaits,
    Q2qMsmStatMaxInflight, Q2qMsmStatZombied, Q2qMsmStatReaped, Q2qMsmStatHangs, Q2qMsmStatSubmits;
static volatile LONG64 Q2qMsmStatWaitUs;

static BOOLEAN q2q_msm_done(ULONG seqno)
{
    return (LONG)(*(volatile ULONG *)&Q2qMsmCompleted - seqno) >= 0;
}

/* Any IRQL <= DISPATCH_LEVEL: the newest seqno the GPU stamped becomes the completed one. */
static VOID q2q_msm_retire(VOID)
{
    ULONG stamp, done, last;
    if (!Q2qMsmCtl || !Q2qMsmRetireInit) return;
    KeMemoryBarrier();
    stamp = Q2qMsmCtl[0];
    last = *(volatile ULONG *)&Q2qMsmFence;
    for (;;) {
        done = *(volatile ULONG *)&Q2qMsmCompleted;
        if ((LONG)(stamp - done) <= 0 || (LONG)(stamp - last) > 0) return;
        if ((ULONG)InterlockedCompareExchange((volatile LONG *)&Q2qMsmCompleted, (LONG)stamp, (LONG)done) == done) break;
    }
    InterlockedExchange64(&Q2qMsmProgressQpc, KeQueryPerformanceCounter(NULL).QuadPart);
    InterlockedIncrement(&Q2qMsmStatRetires);
    q2q_mk_retire(stamp);
    KeSetEvent(&Q2qMsmRetireEvent, IO_NO_INCREMENT, FALSE);
}

static LONGLONG q2q_msm_now(VOID)
{
    return KeQueryPerformanceCounter(NULL).QuadPart;
}

/* PASSIVE_LEVEL. No progress for Q2Q_MSM_HANG_MS with work pending: the engine is broken from now on. */
static VOID q2q_msm_hang(ULONG seqno)
{
    ULONG rptr = 0, wptr = 0, fault = 0, cpint = 0;
    if (Q2qEngineBroken) return;
    Q2qEngineBroken = TRUE;
    InterlockedIncrement(&Q2qMsmStatHangs);
    (void)cp_read(0x806, &rptr);
    (void)cp_read(0x807, &wptr);
    (void)cp_read(0x821, &fault);
    (void)cp_read(0x823, &cpint);
    q2q_wddm_event("wddm55_msm_hang_seqno_completed", STATUS_IO_TIMEOUT,
        ((ULONGLONG)seqno << 32) | *(volatile ULONG *)&Q2qMsmCompleted);
    q2q_wddm_event("wddm55_msm_hang_fence_stamp", STATUS_IO_TIMEOUT,
        ((ULONGLONG)*(volatile ULONG *)&Q2qMsmFence << 32) | (Q2qMsmCtl ? Q2qMsmCtl[0] : 0));
    q2q_wddm_event("wddm55_msm_hang_rptr_wptr", STATUS_IO_TIMEOUT, ((ULONGLONG)rptr << 32) | wptr);
    q2q_wddm_event("wddm55_msm_hang_fault_cpint", STATUS_IO_TIMEOUT, ((ULONGLONG)fault << 32) | cpint);
}

/* PASSIVE_LEVEL, with or without the engine lock (retirement never takes it). deadline: QPC ticks. */
static NTSTATUS q2q_msm_wait_seqno(ULONG seqno, LONGLONG deadline)
{
    LARGE_INTEGER timeout;
    LONGLONG start = q2q_msm_now(), now;
    NTSTATUS status;
    BOOLEAN waited = FALSE;
    if (!Q2qMsmRetireInit) return STATUS_SUCCESS;
    for (;;) {
        LONGLONG ms;
        KeClearEvent(&Q2qMsmRetireEvent);
        q2q_msm_retire();
        if (q2q_msm_done(seqno)) { status = STATUS_SUCCESS; break; }
        if (Q2qEngineBroken) { status = STATUS_DEVICE_HARDWARE_ERROR; break; }
        now = q2q_msm_now();
        if (now >= deadline) { status = STATUS_TIMEOUT; break; }
        if (now - Q2qMsmProgressQpc > Q2qMsmFreq * Q2Q_MSM_HANG_MS / 1000) {
            q2q_msm_hang(seqno);
            status = STATUS_DEVICE_HARDWARE_ERROR;
            break;
        }
        ms = (deadline - now) * 1000 / Q2qMsmFreq + 1;
        if (ms > 4) ms = 4; /* a lost interrupt costs one poll period */
        timeout.QuadPart = -ms * 10000LL;
        waited = TRUE;
        KeWaitForSingleObject(&Q2qMsmRetireEvent, Executive, KernelMode, FALSE, &timeout);
    }
    if (waited) {
        InterlockedIncrement(&Q2qMsmStatWaits);
        InterlockedExchangeAdd64(&Q2qMsmStatWaitUs, (q2q_msm_now() - start) * 1000000 / Q2qMsmFreq);
        if (status == STATUS_TIMEOUT) InterlockedIncrement(&Q2qMsmStatWaitTimeouts);
    }
    return status;
}

static LONGLONG q2q_msm_after_ms(ULONG ms)
{
    return q2q_msm_now() + Q2qMsmFreq * ms / 1000;
}

/* An absolute CLOCK_MONOTONIC of the Mesa port (QueryPerformanceCounter) in QPC ticks. */
static LONGLONG q2q_msm_deadline(const struct drm_msm_timespec *t)
{
    if (t->tv_sec < 0 || t->tv_nsec < 0) return 0;
    if (t->tv_sec > 0x7fffffffLL) return 0x3fffffffffffffffLL;
    return t->tv_sec * Q2qMsmFreq + (LONGLONG)((ULONGLONG)t->tv_nsec * (ULONGLONG)Q2qMsmFreq / 1000000000ULL);
}

/* PASSIVE_LEVEL: everything submitted so far has retired (or 3 s / a hang passed). Before CPU reads of GPU output. */
static VOID q2q_msm_wait_idle(VOID)
{
    if (!Q2qMsmRetireInit || !Q2qMsmArmed || Q2qEngineBroken) return;
    (void)q2q_msm_wait_seqno(*(volatile ULONG *)&Q2qMsmFence, q2q_msm_after_ms(3000));
}

static VOID q2q_msm_stats(const char *when)
{
    q2q_wddm_event(when, STATUS_SUCCESS, ((ULONGLONG)(ULONG)Q2qMsmStatSubmits << 32) | (ULONG)Q2qMsmStatRetires);
    q2q_wddm_event("wddm55_msm_waits_timeouts", STATUS_SUCCESS,
        ((ULONGLONG)(ULONG)Q2qMsmStatWaits << 32) | (ULONG)Q2qMsmStatWaitTimeouts);
    q2q_wddm_event("wddm55_msm_wait_us_total", STATUS_SUCCESS, (ULONGLONG)Q2qMsmStatWaitUs);
    q2q_wddm_event("wddm55_msm_space_waits_max_inflight", STATUS_SUCCESS,
        ((ULONGLONG)(ULONG)Q2qMsmStatSpaceWaits << 32) | (ULONG)Q2qMsmStatMaxInflight);
    q2q_wddm_event("wddm55_msm_zombied_reaped", STATUS_SUCCESS,
        ((ULONGLONG)(ULONG)Q2qMsmStatZombied << 32) | (ULONG)Q2qMsmStatReaped);
    q2q_wddm_event("wddm83_gx_gate_full_cached_failed", STATUS_SUCCESS,
        ((ULONGLONG)(ULONG)Q2qGxGateFull << 40) | ((ULONGLONG)((ULONG)Q2qGxGateCached & 0xffffff) << 16) |
        ((ULONG)Q2qGxGateFailed & 0xffff));
    q2q_wddm_event("wddm59_msm_throttles", STATUS_SUCCESS, (ULONG)Q2qMsmStatThrottles);
    q2q_wddm_event("wddm55_msm_hangs_zombies_live", STATUS_SUCCESS,
        ((ULONGLONG)(ULONG)Q2qMsmStatHangs << 48) | ((ULONGLONG)(ULONG)Q2qMsmZombies << 32) | Q2qMsmLiveCount);
}

/* The first calls of each kind are recorded; counts of every kind go out with the result. */
static VOID q2q_msm_event(ULONG kind, const char *stage, NTSTATUS status, ULONGLONG value)
{
    if (InterlockedIncrement(&Q2qMsmSeen[kind]) <= Q2Q_MSM_EVENTS_PER_KIND) q2q_wddm_event(stage, status, value);
}

static Q2Q_MSM_BO *q2q_msm_bo(ULONG handle)
{
    return handle && handle < Q2Q_MSM_BOS && Q2qMsmBo[handle].Bo && !Q2qMsmBo[handle].Zombie ? &Q2qMsmBo[handle] : NULL;
}

/* wddm83: the full GX liveness gate at most every Q2Q_GX_GATE_CACHE_MS on the msm hot paths; a failure is
 * never cached and clears the last pass. */
static BOOLEAN gpu_gx_live_gate_hot(VOID)
{
    LONG64 now = (LONG64)KeQueryInterruptTime(), ok = Q2qGxGateOkTime;
    if (ok && !Q2qEngineBroken && now >= ok && now - ok < Q2Q_GX_GATE_CACHE_MS * 10000LL) {
        InterlockedIncrement(&Q2qGxGateCached);
        return TRUE;
    }
    InterlockedIncrement(&Q2qGxGateFull);
    if (!gpu_gx_live_gate()) {
        InterlockedExchange64(&Q2qGxGateOkTime, 0);
        InterlockedIncrement(&Q2qGxGateFailed);
        return FALSE;
    }
    InterlockedExchange64(&Q2qGxGateOkTime, now);
    return TRUE;
}

/* wddm87: cp_read with the cached hot-path gate, for the per-submission register reads only. */
static NTSTATUS cp_read_hot(ULONG index, ULONG *value)
{
    if (!value || index >= 0x10000 || !gpu_gx_live_gate_hot()) return STATUS_DEVICE_NOT_READY;
    *value = READ_REGISTER_ULONG((volatile ULONG *)(RunGfx + index * 4));
    return gpu_gx_live_gate_hot() ? STATUS_SUCCESS : STATUS_DEVICE_NOT_READY;
}

static NTSTATUS q2q_msm_gem_new(struct drm_msm_gem_new *arg)
{
    Q2Q_MSM_BO *slot = NULL;
    SIZE_T bytes;
    ULONG handle;
    NTSTATUS status;
    if (!arg->size || arg->size > Q2Q_MSM_BO_MAX_BYTES) return STATUS_INVALID_PARAMETER;
    bytes = (SIZE_T)((arg->size + PAGE_SIZE - 1) & ~(ULONGLONG)(PAGE_SIZE - 1));
    for (handle = 1; handle < Q2Q_MSM_BOS; ++handle)
        if (!Q2qMsmBo[handle].Bo) { slot = &Q2qMsmBo[handle]; break; }
    if (!slot) {
        if (InterlockedIncrement(&Q2qMsmNewFailures) <= 16)
            q2q_wddm_event("wddm17_msm_gem_new_no_slot", STATUS_NO_MEMORY,
                ((ULONGLONG)Q2qMsmLiveCount << 32) | Q2qMsmLiveBytes);
        return STATUS_NO_MEMORY;
    }
    if (!gpu_gx_live_gate_hot()) return STATUS_DEVICE_HARDWARE_ERROR; /* wddm83 */
    RtlZeroMemory(slot, sizeof(*slot));
    if ((arg->flags & MSM_BO_CACHE_MASK) == MSM_BO_CACHED) /* wddm96 */
        InterlockedExchangePointer((PVOID volatile *)&Q2qLiveCachedThread, PsGetCurrentThread());
    status = q2q_scan_bo_create(GpuBoOwner, bytes, &slot->Bo); /* wddm69 */
    InterlockedExchangePointer((PVOID volatile *)&Q2qLiveCachedThread, NULL); /* wddm96 */
    if (NT_SUCCESS(status))
        status = Q2qGpuBoLiveView(GpuBoOwner, slot->Bo, &slot->Cpu, &slot->Iova, &slot->Bytes, &slot->Mdl);
    q2q_msm_event(0, "wddm5_msm_gem_new", status, ((ULONGLONG)handle << 48) | (slot->Iova & 0xffffffffffffULL));
    if (!NT_SUCCESS(status)) {
        if (InterlockedIncrement(&Q2qMsmNewFailures) <= 16) {
            q2q_wddm_event("wddm17_msm_gem_new_failed_live_count_bytes", status,
                ((ULONGLONG)Q2qMsmLiveCount << 32) | Q2qMsmLiveBytes);
            q2q_wddm_event("wddm17_msm_gem_new_failed_request_bytes", status, bytes);
        }
        /* A buffer that exists but cannot be viewed stays with the owner until reboot. */
        slot->Bo = NULL;
        return status == STATUS_INSUFFICIENT_RESOURCES ? STATUS_NO_MEMORY : status;
    }
    slot->Flags = arg->flags;
    slot->Share[0].Used = TRUE;
    slot->Share[0].Refs = 1;
    slot->Share[0].Owner = Q2qMsmCurrentOwner;
    Q2qMsmLiveBytes += (ULONG)slot->Bytes;
    ++Q2qMsmLiveCount;
    arg->handle = handle;
    return STATUS_SUCCESS;
}

static NTSTATUS q2q_msm_gem_info(struct drm_msm_gem_info *arg)
{
    Q2Q_MSM_BO *bo = q2q_msm_bo(arg->handle);
    if (!bo) return STATUS_INVALID_HANDLE;
    switch (arg->info) {
    case MSM_INFO_GET_OFFSET: arg->value = (ULONGLONG)arg->handle << PAGE_SHIFT; return STATUS_SUCCESS;
    case MSM_INFO_GET_IOVA: arg->value = bo->Iova; return STATUS_SUCCESS;
    case MSM_INFO_GET_FLAGS: arg->value = bo->Flags; return STATUS_SUCCESS;
    case MSM_INFO_SET_NAME:
    case MSM_INFO_SET_METADATA: return STATUS_SUCCESS;
    default: return STATUS_NOT_SUPPORTED;
    }
}

/* One user view per buffer, in the process that asked for it. */
static Q2Q_MSM_SHARE *q2q_msm_share(Q2Q_MSM_BO *bo, PVOID owner, BOOLEAN create)
{
    ULONG i;
    for (i = 0; i < Q2Q_MSM_SHARES; ++i)
        if (bo->Share[i].Used && bo->Share[i].Owner == owner) return &bo->Share[i];
    if (!create) return NULL;
    for (i = 0; i < Q2Q_MSM_SHARES; ++i)
        if (!bo->Share[i].Used) {
            RtlZeroMemory(&bo->Share[i], sizeof(bo->Share[i]));
            bo->Share[i].Used = TRUE;
            bo->Share[i].Owner = owner;
            return &bo->Share[i];
        }
    return NULL;
}

static BOOLEAN q2q_msm_shared(Q2Q_MSM_BO *bo)
{
    ULONG i;
    for (i = 0; i < Q2Q_MSM_SHARES; ++i)
        if (bo->Share[i].Used) return TRUE;
    return FALSE;
}

/* Removes the user view of one reference; attaches to its process when called from another. */
static VOID q2q_msm_share_unmap(Q2Q_MSM_BO *bo, Q2Q_MSM_SHARE *share)
{
    if (!share->Va) return;
    if (share->Process == PsGetCurrentProcess()) MmUnmapLockedPages(share->Va, bo->Mdl);
    else {
        KAPC_STATE state;
        KeStackAttachProcess((PRKPROCESS)share->Process, &state);
        MmUnmapLockedPages(share->Va, bo->Mdl);
        KeUnstackDetachProcess(&state);
    }
    ObDereferenceObject(share->Process);
    share->Va = NULL;
    share->Process = NULL;
}

static NTSTATUS q2q_msm_destroy(Q2Q_MSM_BO *bo)
{
    NTSTATUS status;
    /* wddm55: a buffer a submission in flight names stays (without handle) until that seqno retired. */
    if (!bo->Zombie && bo->LastFence && Q2qMsmRetireInit && !q2q_msm_done(bo->LastFence)) {
        bo->Zombie = TRUE;
        InterlockedIncrement(&Q2qMsmZombies);
        InterlockedIncrement(&Q2qMsmStatZombied);
        return STATUS_SUCCESS;
    }
    /* wddm16: the scanout copy reads a buffer under this lock, without the engine lock. */
    KeWaitForSingleObject(&Q2qDispScanLock, Executive, KernelMode, FALSE, NULL);
    status = q2q_scan_bo_destroy(GpuBoOwner, &bo->Bo); /* wddm71 */
    if (NT_SUCCESS(status)) {
        Q2qMsmLiveBytes -= (ULONG)bo->Bytes;
        --Q2qMsmLiveCount;
        RtlZeroMemory(bo, sizeof(*bo));
    }
    KeReleaseMutex(&Q2qDispScanLock, FALSE);
    return status;
}

static NTSTATUS q2q_msm_mmap(struct topazgpu_mmap *arg)
{
    Q2Q_MSM_BO *bo = q2q_msm_bo((ULONG)(arg->offset >> PAGE_SHIFT));
    Q2Q_MSM_SHARE *share;
    PVOID va = NULL;
    if (!bo) return STATUS_INVALID_HANDLE;
    share = q2q_msm_share(bo, Q2qMsmCurrentOwner, FALSE);
    if (!share) return STATUS_INVALID_HANDLE;
    if (share->Va) {
        if (share->Process != PsGetCurrentProcess()) return STATUS_DEVICE_BUSY;
        arg->addr = (ULONGLONG)(ULONG_PTR)share->Va;
        return STATUS_SUCCESS;
    }
    __try {
        va = MmMapLockedPagesSpecifyCache(bo->Mdl, UserMode, /* wddm96 */
            (bo->Flags & MSM_BO_CACHE_MASK) == MSM_BO_CACHED ? MmCached : MmWriteCombined, NULL, FALSE,
            NormalPagePriority | MdlMappingNoExecute);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        va = NULL;
    }
    q2q_msm_event(1, "wddm5_msm_mmap", va ? STATUS_SUCCESS : STATUS_NO_MEMORY, bo->Bytes);
    if (!va) return STATUS_NO_MEMORY;
    share->Process = PsGetCurrentProcess();
    ObReferenceObject(share->Process);
    share->Va = va;
    arg->addr = (ULONGLONG)(ULONG_PTR)va;
    return STATUS_SUCCESS;
}

static NTSTATUS q2q_msm_munmap(struct topazgpu_mmap *arg)
{
    ULONG handle, i;
    for (handle = 1; handle < Q2Q_MSM_BOS; ++handle) {
        Q2Q_MSM_BO *bo = &Q2qMsmBo[handle];
        if (!bo->Bo) continue;
        for (i = 0; i < Q2Q_MSM_SHARES; ++i)
            if (bo->Share[i].Used && bo->Share[i].Va == (PVOID)(ULONG_PTR)arg->addr &&
                    bo->Share[i].Process == PsGetCurrentProcess()) {
                q2q_msm_share_unmap(bo, &bo->Share[i]);
                return STATUS_SUCCESS;
            }
    }
    return STATUS_NOT_FOUND;
}

static NTSTATUS q2q_msm_gem_open(struct drm_gem_open *arg)
{
    Q2Q_MSM_BO *bo = q2q_msm_bo(arg->name);
    Q2Q_MSM_SHARE *share;
    if (!bo) return STATUS_INVALID_HANDLE;
    share = q2q_msm_share(bo, Q2qMsmCurrentOwner, TRUE);
    if (!share) return STATUS_NO_MEMORY;
    ++share->Refs;
    arg->handle = arg->name;
    arg->size = bo->Bytes;
    return STATUS_SUCCESS;
}

static NTSTATUS q2q_msm_gem_close(struct drm_gem_close *arg)
{
    Q2Q_MSM_BO *bo = q2q_msm_bo(arg->handle);
    Q2Q_MSM_SHARE *share;
    NTSTATUS status = STATUS_SUCCESS;
    if (!bo) return STATUS_INVALID_HANDLE;
    share = q2q_msm_share(bo, Q2qMsmCurrentOwner, FALSE);
    if (!share) return STATUS_INVALID_HANDLE;
    if (share->Refs > 1) {
        --share->Refs;
        return STATUS_SUCCESS;
    }
    if (share->Va && share->Process != PsGetCurrentProcess()) return STATUS_DEVICE_BUSY;
    q2q_msm_share_unmap(bo, share);
    share->Used = FALSE;
    /* Every submission is retired before it returns, so no stream still runs from it. */
    if (!q2q_msm_shared(bo)) status = q2q_msm_destroy(bo);
    q2q_msm_event(2, "wddm5_msm_gem_close", status, arg->handle);
    return status;
}

/* wddm55, engine lock held: zombies whose seqno retired are released. */
static VOID q2q_msm_reap(VOID)
{
    ULONG handle;
    if (!Q2qMsmZombies || Q2qEngineBroken) return;
    q2q_msm_retire();
    for (handle = 1; handle < Q2Q_MSM_BOS && Q2qMsmZombies > 0; ++handle) {
        Q2Q_MSM_BO *bo = &Q2qMsmBo[handle];
        if (!bo->Bo || !bo->Zombie || !q2q_msm_done(bo->LastFence)) continue;
        bo->Zombie = FALSE;
        if (NT_SUCCESS(q2q_msm_destroy(bo))) InterlockedIncrement(&Q2qMsmStatReaped);
        else bo->Zombie = TRUE; /* kept without handle, as a failed release kept it before */
        InterlockedDecrement(&Q2qMsmZombies);
    }
}

/* wddm55, engine lock held, PASSIVE_LEVEL: idle, masked and disarmed (stop, escape-engine draw). */
static VOID q2q_msm_quiesce_locked(VOID)
{
    if (!Q2qMsmArmed) return;
    if (!Q2qEngineBroken) (void)q2q_msm_wait_seqno(*(volatile ULONG *)&Q2qMsmFence, q2q_msm_after_ms(3000));
    if (gpu_gx_live_gate()) {
        WRITE_REGISTER_ULONG((volatile ULONG *)(RunGfx + 0x38 * 4), 0);
        _DataSynchronizationBarrier();
    }
    InterlockedExchange(&Q2qMsmArmed, 0);
    InterlockedExchange(&Q2qEngineSubmitActive, 0);
    q2q_irq_disconnect();
    q2q_msm_retire();
    q2q_msm_reap();
    q2q_msm_stats("wddm55_msm_quiesce_submits_retires");
}

/* wddm55, engine lock held: room for need dwords between the write pointer and CP_RB_RPTR. */
static NTSTATUS q2q_msm_ring_space(ULONG w, ULONG need)
{
    ULONG rptr = 0, wptr = 0, fault = 0, used, tries;
    for (tries = 0; ; ++tries) {
        NTSTATUS status;
        if (!NT_SUCCESS(cp_read_hot(0x806, &rptr)) || !NT_SUCCESS(cp_read_hot(0x807, &wptr)) || /* wddm87 */
                !NT_SUCCESS(cp_read_hot(0x821, &fault))) { Q2qEngineBroken = TRUE; return STATUS_DEVICE_HARDWARE_ERROR; }
        if (fault || wptr != w || rptr >= Q2Q_ENGINE_RING_DWORDS) {
            q2q_wddm_event("wddm55_msm_ring_state_rptr_wptr", STATUS_DEVICE_BUSY, ((ULONGLONG)rptr << 32) | wptr);
            q2q_wddm_event("wddm55_msm_ring_state_fault_w", STATUS_DEVICE_BUSY, ((ULONGLONG)fault << 32) | w);
            Q2qEngineBroken = TRUE;
            return STATUS_DEVICE_HARDWARE_ERROR;
        }
        used = (w + Q2Q_ENGINE_RING_DWORDS - rptr) % Q2Q_ENGINE_RING_DWORDS;
        if (Q2Q_ENGINE_RING_DWORDS - 1U - used >= need + 8U) return STATUS_SUCCESS;
        if (tries == 0) InterlockedIncrement(&Q2qMsmStatSpaceWaits);
        if (q2q_msm_done(*(volatile ULONG *)&Q2qMsmFence) && tries > 2) {
            q2q_wddm_event("wddm55_msm_ring_full_while_idle", STATUS_DEVICE_BUSY, ((ULONGLONG)rptr << 32) | w);
            Q2qEngineBroken = TRUE;
            return STATUS_DEVICE_HARDWARE_ERROR;
        }
        status = q2q_msm_wait_seqno(*(volatile ULONG *)&Q2qMsmCompleted + 1U, q2q_msm_after_ms(3000));
        if (status == STATUS_DEVICE_HARDWARE_ERROR) return status;
    }
}

/* wddm55, engine lock held: the commands go to the ring and the seqno comes back at once. */
static NTSTATUS q2q_msm_ring_submit_async(const ULONGLONG *ib, const ULONG *dwords, ULONG count, ULONG *fenceOut)
{
    volatile ULONG *result = CpCpus[1];
    ULONG *ring = CpCpus[0];
    ULONG w = Q2qEngineWptr, next, rptr = 0, wptr = 0, rbbm = 0, fault = 0, cpint = 0, drop, i, n, seqno, inflight;
    ULONG irqInfo[4] = {0};
    LONG submits;
    NTSTATUS status;
    if (!Q2qEngineReady || Q2qEngineBroken || !ring || !result) return STATUS_DEVICE_HARDWARE_ERROR;
    if (!gpu_gx_live_gate_hot()) { Q2qEngineBroken = TRUE; return STATUS_DEVICE_HARDWARE_ERROR; } /* wddm83 */
    if (!Q2qMsmCtl) {
        PVOID cpu = NULL;
        SIZE_T bytes = 0;
        PMDL mdl = NULL;
        status = Q2qGpuBoCreateLive(GpuBoOwner, PAGE_SIZE, &Q2qMsmCtlBo);
        if (NT_SUCCESS(status))
            status = Q2qGpuBoLiveView(GpuBoOwner, Q2qMsmCtlBo, &cpu, &Q2qMsmCtlIova, &bytes, &mdl);
        q2q_wddm_event("wddm5_msm_fence_page_iova", status, Q2qMsmCtlIova);
        if (!NT_SUCCESS(status)) return STATUS_NO_MEMORY;
        Q2qMsmCtl = cpu;
    }
    if (!Q2qMsmRetireInit) {
        LARGE_INTEGER frequency;
        KeQueryPerformanceCounter(&frequency);
        Q2qMsmFreq = frequency.QuadPart;
        KeInitializeEvent(&Q2qMsmRetireEvent, NotificationEvent, FALSE);
        Q2qMsmProgressQpc = q2q_msm_now();
        InterlockedExchange(&Q2qMsmRetireInit, 1);
    }
    if (!Q2qMsmArmed) {
        /* Taking the ring over: it must be exactly where the last verified submission left it, and idle. */
        if (!NT_SUCCESS(cp_read(0x806, &rptr)) || !NT_SUCCESS(cp_read(0x807, &wptr)) ||
                !NT_SUCCESS(cp_read(0x210, &rbbm)) || !NT_SUCCESS(cp_read(0x821, &fault)) ||
                rptr != w || wptr != w || (rbbm & 0xfffffffeU) || fault) {
            q2q_wddm_event("wddm5_msm_submit_ring_not_idle", STATUS_DEVICE_BUSY, ((ULONGLONG)rptr << 32) | wptr);
            q2q_wddm_event("wddm5_msm_submit_rbbm_fault", STATUS_DEVICE_BUSY, ((ULONGLONG)rbbm << 32) | fault);
            Q2qEngineBroken = TRUE;
            return STATUS_DEVICE_HARDWARE_ERROR;
        }
        Q2qIsrCalls = Q2qIsrFenceCalls = Q2qIsrEmpty = 0;
        Q2qIsrFirst = Q2qIsrOr = 0;
        Q2qEngineIsrQueued = Q2qEngineDpcSignals = 0;
        status = q2q_irq_connect(irqInfo);
        if (!NT_SUCCESS(status)) {
            q2q_wddm_event("wddm55_msm_arm_failed", status, 0);
            return STATUS_DEVICE_HARDWARE_ERROR;
        }
        /* The bring-up watchdog (mask all after 200 ms armed) does not fit an engine armed for good;
         * the storm guard of the service body stays. */
        KeCancelTimer(&Q2qIrqTimer[0]);
        KeCancelTimer(&Q2qIrqTimer[1]);
        KeFlushQueuedDpcs();
        InterlockedExchange(&Q2qEngineSubmitActive, 1);
        InterlockedExchange(&Q2qMsmArmed, 1);
        q2q_wddm_event("wddm55_msm_async_armed_vector_level", STATUS_SUCCESS, ((ULONGLONG)irqInfo[0] << 32) | irqInfo[1]);
    }
    if (!NT_SUCCESS(cp_read_hot(0x823, &cpint)) || cpint) { /* wddm87 */
        q2q_wddm_event("wddm55_msm_cp_interrupt_status", STATUS_DEVICE_HARDWARE_ERROR, cpint);
        Q2qEngineBroken = TRUE;
        return STATUS_DEVICE_HARDWARE_ERROR;
    }
    status = q2q_msm_ring_space(w, 4U + 4U * count + 5U);
    if (!NT_SUCCESS(status)) return status;
    seqno = Q2qMsmFence + 1;
    n = w;
    /* As a6xx_submit of the q2q kernel: invalidate the depth and colour CCU first. */
    ring[n] = cp_packet(0x46, 1); n = (n + 1) % Q2Q_ENGINE_RING_DWORDS;
    ring[n] = Q2Q_EV_CCU_INVALIDATE_DEPTH; n = (n + 1) % Q2Q_ENGINE_RING_DWORDS;
    ring[n] = cp_packet(0x46, 1); n = (n + 1) % Q2Q_ENGINE_RING_DWORDS;
    ring[n] = Q2Q_EV_CCU_INVALIDATE_COLOR; n = (n + 1) % Q2Q_ENGINE_RING_DWORDS;
    for (i = 0; i < count; ++i) {
        ring[n] = cp_packet(0x3f, 3); n = (n + 1) % Q2Q_ENGINE_RING_DWORDS;
        ring[n] = (ULONG)ib[i]; n = (n + 1) % Q2Q_ENGINE_RING_DWORDS;
        ring[n] = (ULONG)(ib[i] >> 32); n = (n + 1) % Q2Q_ENGINE_RING_DWORDS;
        ring[n] = dwords[i]; n = (n + 1) % Q2Q_ENGINE_RING_DWORDS;
    }
    /* The fence of the verified stream: CP_EVENT_WRITE, CACHE_FLUSH_TS with the interrupt bit. */
    ring[n] = cp_packet(0x46, 4); n = (n + 1) % Q2Q_ENGINE_RING_DWORDS;
    ring[n] = 0x4U | 0x80000000U; n = (n + 1) % Q2Q_ENGINE_RING_DWORDS;
    ring[n] = (ULONG)Q2qMsmCtlIova; n = (n + 1) % Q2Q_ENGINE_RING_DWORDS;
    ring[n] = (ULONG)(Q2qMsmCtlIova >> 32); n = (n + 1) % Q2Q_ENGINE_RING_DWORDS;
    ring[n] = seqno; n = (n + 1) % Q2Q_ENGINE_RING_DWORDS;
    next = n;
    q2q_msm_retire();
    if (q2q_msm_done(Q2qMsmFence)) InterlockedExchange64(&Q2qMsmProgressQpc, q2q_msm_now()); /* idle -> busy */
    inflight = seqno - *(volatile ULONG *)&Q2qMsmCompleted;
    if ((LONG)inflight > Q2qMsmStatMaxInflight) InterlockedExchange(&Q2qMsmStatMaxInflight, (LONG)inflight);
    *(volatile ULONG *)&Q2qMsmFence = seqno;
    _DataSynchronizationBarrier();
    InterlockedExchange(&Q2qIsrCalls, 0);
    WRITE_REGISTER_ULONG((volatile ULONG *)(RunGfx + 0x38 * 4), 0x00100000U);
    _DataSynchronizationBarrier();
    drop = READ_REGISTER_ULONG((volatile ULONG *)(RunCont + 0x2ec4c));
    if ((drop & 1U) || !gpu_gx_live_gate_hot()) { /* wddm83 */
        q2q_wddm_event("wddm55_msm_wptr_not_published", STATUS_DEVICE_HARDWARE_ERROR, drop);
        Q2qEngineBroken = TRUE;
        return STATUS_DEVICE_HARDWARE_ERROR;
    }
    WRITE_REGISTER_ULONG((volatile ULONG *)(RunGfx + 0x201c), next);
    _DataSynchronizationBarrier();
    drop = READ_REGISTER_ULONG((volatile ULONG *)(RunCont + 0x2ec4c));
    Q2qEngineWptr = next;
    ++Q2qEngineSubmissions;
    if (drop & 1U) {
        /* The GMU reports the write dropped: no retry of an uncertain WPTR. */
        q2q_wddm_event("wddm55_msm_wptr_dropped", STATUS_DEVICE_HARDWARE_ERROR, drop);
        Q2qEngineBroken = TRUE;
        return STATUS_DEVICE_HARDWARE_ERROR;
    }
    submits = InterlockedIncrement(&Q2qMsmStatSubmits);
    q2q_msm_event(3, "wddm55_msm_submit_wptr", STATUS_SUCCESS, ((ULONGLONG)w << 32) | next);
    q2q_msm_event(3, "wddm55_msm_submit_seqno_inflight", STATUS_SUCCESS, ((ULONGLONG)seqno << 32) | inflight);
    if (submits == 64 || submits == 1024 || submits == 8192 || (submits % 32768) == 0)
        q2q_msm_stats("wddm55_msm_submits_retires");
    *fenceOut = seqno;
    return STATUS_SUCCESS;
}

/* The allocation layer's GPU blit: submitted and retired before it returns (as every submission was until wddm54). */
static NTSTATUS q2q_msm_ring_submit(const ULONGLONG *ib, const ULONG *dwords, ULONG count, ULONG *fenceOut)
{
    NTSTATUS status = q2q_msm_ring_submit_async(ib, dwords, count, fenceOut);
    if (!NT_SUCCESS(status)) return status;
    status = q2q_msm_wait_seqno(*fenceOut, q2q_msm_after_ms(3000));
    if (!NT_SUCCESS(status)) {
        q2q_msm_hang(*fenceOut);
        return STATUS_DEVICE_HARDWARE_ERROR;
    }
    return STATUS_SUCCESS;
}

/* wddm96: CPU cache invalidation of a retired MSM_BO_CACHED buffer before the CPU reads it (engine lock). */
static volatile LONG Q2qMsmCachedInvalidates;
static VOID q2q_msm_cached_invalidate(ULONG handle)
{
    Q2Q_MSM_BO *bo;
    KeWaitForSingleObject(&Q2qEngineLock, Executive, KernelMode, FALSE, NULL);
    bo = q2q_msm_bo(handle);
    if (bo && bo->Mdl && (bo->Flags & MSM_BO_CACHE_MASK) == MSM_BO_CACHED) {
        KeFlushIoBuffers(bo->Mdl, TRUE, TRUE);
        if (InterlockedIncrement(&Q2qMsmCachedInvalidates) <= 4)
            q2q_wddm_event("wddm96_msm_cached_invalidate_bytes", STATUS_SUCCESS, bo->Bytes);
    }
    KeReleaseMutex(&Q2qEngineLock, FALSE);
}

/* wddm55: WAIT_FENCE and GEM_CPU_PREP, PASSIVE_LEVEL, outside the engine lock while they wait. */
static NTSTATUS q2q_msm_wait_escape(ULONG nr, PVOID data, ULONG size)
{
    ULONG seqno = 0, cached = 0; /* wddm96 */
    const struct drm_msm_timespec *timeout;
    if (nr == DRM_COMMAND_BASE + DRM_MSM_WAIT_FENCE) {
        struct drm_msm_wait_fence *arg = (struct drm_msm_wait_fence *)data;
        if (size < sizeof(*arg)) return STATUS_INVALID_PARAMETER;
        seqno = arg->fence;
        timeout = &arg->timeout;
        if ((LONG)(seqno - *(volatile ULONG *)&Q2qMsmFence) > 0) return STATUS_INVALID_PARAMETER;
    } else {
        struct drm_msm_gem_cpu_prep *arg = (struct drm_msm_gem_cpu_prep *)data;
        Q2Q_MSM_BO *bo;
        if (size < sizeof(*arg)) return STATUS_INVALID_PARAMETER;
        KeWaitForSingleObject(&Q2qEngineLock, Executive, KernelMode, FALSE, NULL);
        bo = q2q_msm_bo(arg->handle);
        if (bo) seqno = bo->LastFence;
        if (bo && (bo->Flags & MSM_BO_CACHE_MASK) == MSM_BO_CACHED && (arg->op & MSM_PREP_READ) &&
                !(arg->op & MSM_PREP_NOSYNC)) cached = arg->handle; /* wddm96 */
        KeReleaseMutex(&Q2qEngineLock, FALSE);
        if (!bo) return STATUS_INVALID_HANDLE;
        timeout = &arg->timeout;
        if (seqno && Q2qMsmRetireInit && (arg->op & MSM_PREP_NOSYNC)) {
            q2q_msm_retire();
            return q2q_msm_done(seqno) ? STATUS_SUCCESS : STATUS_DEVICE_BUSY;
        }
    }
    {   /* wddm96 */
        NTSTATUS waited = (!seqno || !Q2qMsmRetireInit) ? STATUS_SUCCESS :
            q2q_msm_wait_seqno(seqno, q2q_msm_deadline(timeout));
        if (waited == STATUS_SUCCESS && cached) q2q_msm_cached_invalidate(cached);
        return waited;
    }
}

static NTSTATUS q2q_msm_submit(struct drm_msm_gem_submit *arg)
{
    struct drm_msm_gem_submit_bo *bos = NULL;
    struct drm_msm_gem_submit_cmd *cmds = NULL;
    ULONGLONG *ib = NULL;
    ULONG *dwords = NULL, i, fence = 0;
    NTSTATUS status = STATUS_SUCCESS;
    if (arg->nr_cmds > Q2Q_MSM_MAX_CMDS || arg->nr_bos > Q2Q_MSM_MAX_SUBMIT_BOS) /* wddm34: 0 allowed */
        return STATUS_INVALID_PARAMETER;
    bos = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*bos) * (arg->nr_bos ? arg->nr_bos : 1), Q2Q_WDDM_TAG);
    cmds = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*cmds) * (arg->nr_cmds ? arg->nr_cmds : 1), Q2Q_WDDM_TAG);
    ib = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*ib) * (arg->nr_cmds ? arg->nr_cmds : 1), Q2Q_WDDM_TAG);
    dwords = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*dwords) * (arg->nr_cmds ? arg->nr_cmds : 1), Q2Q_WDDM_TAG);
    if (!bos || !cmds || !ib || !dwords) { status = STATUS_NO_MEMORY; goto out; }
    __try {
        ProbeForRead((PVOID)(ULONG_PTR)arg->bos, sizeof(*bos) * arg->nr_bos, 4);
        RtlCopyMemory(bos, (PVOID)(ULONG_PTR)arg->bos, sizeof(*bos) * arg->nr_bos);
        ProbeForRead((PVOID)(ULONG_PTR)arg->cmds, sizeof(*cmds) * arg->nr_cmds, 4);
        RtlCopyMemory(cmds, (PVOID)(ULONG_PTR)arg->cmds, sizeof(*cmds) * arg->nr_cmds);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        status = STATUS_ACCESS_VIOLATION;
    }
    if (!NT_SUCCESS(status)) goto out;
    for (i = 0; i < arg->nr_bos; ++i)
        if (!q2q_msm_bo(bos[i].handle)) { status = STATUS_INVALID_HANDLE; goto out; }
    for (i = 0; i < arg->nr_cmds; ++i) {
        Q2Q_MSM_BO *bo;
        if (cmds[i].submit_idx >= arg->nr_bos || cmds[i].nr_relocs || (cmds[i].size & 3U) || !cmds[i].size ||
                (cmds[i].submit_offset & 3U)) { status = STATUS_INVALID_PARAMETER; goto out; }
        bo = q2q_msm_bo(bos[cmds[i].submit_idx].handle);
        if ((ULONGLONG)cmds[i].submit_offset + cmds[i].size > bo->Bytes) { status = STATUS_INVALID_PARAMETER; goto out; }
        ib[i] = bo->Iova + cmds[i].submit_offset;
        dwords[i] = cmds[i].size / 4U;
    }
    Q2qMsmLastSubmit = 0;
    status = q2q_msm_ring_submit_async(ib, dwords, arg->nr_cmds, &fence); /* wddm55 */
    if (NT_SUCCESS(status)) Q2qMsmLastSubmit = fence;
    if (NT_SUCCESS(status)) {
        for (i = 0; i < arg->nr_bos; ++i) q2q_msm_bo(bos[i].handle)->LastFence = fence;
        arg->fence = fence;
        arg->fence_fd = -1;
    }
out:
    if (bos) ExFreePoolWithTag(bos, Q2Q_WDDM_TAG);
    if (cmds) ExFreePoolWithTag(cmds, Q2Q_WDDM_TAG);
    if (ib) ExFreePoolWithTag(ib, Q2Q_WDDM_TAG);
    if (dwords) ExFreePoolWithTag(dwords, Q2Q_WDDM_TAG);
    return status;
}

static NTSTATUS q2q_msm_get_param(struct drm_msm_param *arg)
{
    switch (arg->param) {
    case MSM_PARAM_GPU_ID: arg->value = 660; break;
    case MSM_PARAM_GMEM_SIZE: arg->value = Q2Q_MSM_GMEM_BYTES; break;
    case MSM_PARAM_CHIP_ID: arg->value = Q2Q_MSM_CHIP_ID; break;
    case MSM_PARAM_MAX_FREQ: arg->value = 0; break;
    case MSM_PARAM_TIMESTAMP: arg->value = (ULONGLONG)KeQueryPerformanceCounter(NULL).QuadPart; break;
    case MSM_PARAM_GMEM_BASE: arg->value = 0; break; /* a650 family */
    case MSM_PARAM_PRIORITIES: arg->value = 1; break;
    case MSM_PARAM_PP_PGTABLE: arg->value = 0; break;
    case MSM_PARAM_FAULTS: arg->value = 0; break;
    case MSM_PARAM_SUSPENDS: arg->value = 0; break;
    default: return STATUS_INVALID_PARAMETER;
    }
    return STATUS_SUCCESS;
}

static int q2q_msm_errno(NTSTATUS status)
{
    switch (status) {
    case STATUS_SUCCESS: return 0;
    case STATUS_INVALID_HANDLE: return -2;          /* ENOENT */
    case STATUS_NOT_FOUND: return -2;
    case STATUS_NO_MEMORY: return -12;              /* ENOMEM */
    case STATUS_ACCESS_VIOLATION: return -14;       /* EFAULT */
    case STATUS_DEVICE_BUSY: return -16;            /* EBUSY */
    case STATUS_TIMEOUT: return -138;               /* wddm55: ETIMEDOUT of the Windows CRT the Mesa port uses */
    case STATUS_DEVICE_HARDWARE_ERROR: return -5;   /* EIO */
    case STATUS_NOT_SUPPORTED: return -38;          /* ENOSYS */
    default: return -22;                            /* EINVAL */
    }
}

/* DxgkDdiEscape body for the msm protocol. TRUE when the request was this protocol's. */
static BOOLEAN q2q_msm_escape(const DXGKARG_ESCAPE *request, NTSTATUS *result)
{
    struct topazgpu_escape *esc;
    NTSTATUS status = STATUS_SUCCESS;
    PVOID data;
    if (!request || !request->pPrivateDriverData ||
            request->PrivateDriverDataSize != sizeof(struct topazgpu_escape)) return FALSE;
    esc = request->pPrivateDriverData;
    if (esc->magic != TOPAZGPU_ESC_MAGIC) return FALSE;
    *result = STATUS_SUCCESS;
    InterlockedIncrement(&Q2qWddmCount[Q2Q_D_ESCAPE]);
    if (esc->size > TOPAZGPU_ESC_MAX_DATA) {
        *result = STATUS_INVALID_PARAMETER;
        return TRUE;
    }
    data = esc->data;
    if (KeGetCurrentIrql() != PASSIVE_LEVEL || !Q2qEngineKept) {
        esc->ret = -19; /* ENODEV */
        return TRUE;
    }
    if (esc->nr == DRM_COMMAND_BASE + DRM_MSM_WAIT_FENCE || esc->nr == DRM_COMMAND_BASE + DRM_MSM_GEM_CPU_PREP) {
        status = q2q_msm_wait_escape(esc->nr, data, esc->size); /* wddm55: waits without the engine lock */
        esc->ret = q2q_msm_errno(status);
        return TRUE;
    }
    if (esc->nr == DRM_COMMAND_BASE + DRM_MSM_GEM_SUBMIT && Q2qMsmRetireInit && Q2qMsmArmed) {
        /* wddm59: bounded queue, waited for outside the engine lock */
        ULONG last = *(volatile ULONG *)&Q2qMsmFence;
        if ((LONG)(last - *(volatile ULONG *)&Q2qMsmCompleted) > Q2Q_MSM_INFLIGHT_HIGH) {
            InterlockedIncrement(&Q2qMsmStatThrottles);
            (void)q2q_msm_wait_seqno(last - Q2Q_MSM_INFLIGHT_LOW, q2q_msm_after_ms(3000));
        }
    }
    KeWaitForSingleObject(&Q2qEngineLock, Executive, KernelMode, FALSE, NULL);
    Q2qMsmCurrentOwner = request->hDevice;
    if (Q2qMsmZombies) q2q_msm_reap(); /* wddm55 */
#define Q2Q_MSM_NEED(type) (esc->size >= sizeof(type))
    switch (esc->nr) {
    case TOPAZGPU_NR_VERSION:
        if (!Q2Q_MSM_NEED(struct topazgpu_version)) { status = STATUS_INVALID_PARAMETER; break; }
        {
            struct topazgpu_version *version = data;
            version->major = 1;
            version->minor = Q2Q_MSM_VERSION_MINOR;
            version->patch = 0;
            RtlZeroMemory(version->name, sizeof(version->name));
            version->name[0] = 'm'; version->name[1] = 's'; version->name[2] = 'm';
        }
        break;
    case DRM_COMMAND_BASE + DRM_MSM_GET_PARAM:
        status = Q2Q_MSM_NEED(struct drm_msm_param) ? q2q_msm_get_param(data) : STATUS_INVALID_PARAMETER;
        break;
    case DRM_COMMAND_BASE + DRM_MSM_SET_PARAM:
        break;
    case DRM_COMMAND_BASE + DRM_MSM_GEM_NEW:
        status = Q2Q_MSM_NEED(struct drm_msm_gem_new) ? q2q_msm_gem_new(data) : STATUS_INVALID_PARAMETER;
        break;
    case DRM_COMMAND_BASE + DRM_MSM_GEM_INFO:
        status = Q2Q_MSM_NEED(struct drm_msm_gem_info) ? q2q_msm_gem_info(data) : STATUS_INVALID_PARAMETER;
        break;
    case DRM_COMMAND_BASE + DRM_MSM_GEM_CPU_PREP:
        if (!Q2Q_MSM_NEED(struct drm_msm_gem_cpu_prep)) status = STATUS_INVALID_PARAMETER;
        else if (!q2q_msm_bo(((struct drm_msm_gem_cpu_prep *)data)->handle)) status = STATUS_INVALID_HANDLE;
        break; /* every submission is already retired */
    case DRM_COMMAND_BASE + DRM_MSM_GEM_CPU_FINI:
        break;
    case DRM_COMMAND_BASE + DRM_MSM_GEM_MADVISE:
        if (!Q2Q_MSM_NEED(struct drm_msm_gem_madvise)) status = STATUS_INVALID_PARAMETER;
        else if (!q2q_msm_bo(((struct drm_msm_gem_madvise *)data)->handle)) status = STATUS_INVALID_HANDLE;
        else ((struct drm_msm_gem_madvise *)data)->retained = 1; /* never purged */
        break;
    case DRM_COMMAND_BASE + DRM_MSM_GEM_SUBMIT:
        status = Q2Q_MSM_NEED(struct drm_msm_gem_submit) ? q2q_msm_submit(data) : STATUS_INVALID_PARAMETER;
        q2q_mk_submit_done(); /* wddm35: the marker of this submission may complete */
        break;
    case DRM_COMMAND_BASE + DRM_MSM_WAIT_FENCE:
        if (!Q2Q_MSM_NEED(struct drm_msm_wait_fence)) status = STATUS_INVALID_PARAMETER;
        else if ((LONG)(Q2qMsmCompleted - ((struct drm_msm_wait_fence *)data)->fence) < 0)
            status = Q2qEngineBroken ? STATUS_DEVICE_HARDWARE_ERROR : STATUS_TIMEOUT;
        break;
    case DRM_COMMAND_BASE + DRM_MSM_SUBMITQUEUE_NEW:
        if (!Q2Q_MSM_NEED(struct drm_msm_submitqueue)) status = STATUS_INVALID_PARAMETER;
        else ((struct drm_msm_submitqueue *)data)->id = 1;
        break;
    case DRM_COMMAND_BASE + DRM_MSM_SUBMITQUEUE_CLOSE:
        break;
    case DRM_COMMAND_BASE + DRM_MSM_SUBMITQUEUE_QUERY:
        if (!Q2Q_MSM_NEED(struct drm_msm_submitqueue_query)) status = STATUS_INVALID_PARAMETER;
        else ((struct drm_msm_submitqueue_query *)data)->len = 0;
        break;
    case TOPAZGPU_NR_GEM_FLINK:
        if (!Q2Q_MSM_NEED(struct drm_gem_flink)) status = STATUS_INVALID_PARAMETER;
        else {
            struct drm_gem_flink *flink = (struct drm_gem_flink *)data;
            status = q2q_msm_bo(flink->handle) ? STATUS_SUCCESS : STATUS_INVALID_HANDLE;
            flink->name = flink->handle;
            q2q_msm_event(6, "wddm11_msm_gem_flink", status, flink->handle);
        }
        break;
    case TOPAZGPU_NR_GEM_OPEN:
        status = Q2Q_MSM_NEED(struct drm_gem_open) ? q2q_msm_gem_open(data) : STATUS_INVALID_PARAMETER;
        q2q_msm_event(7, "wddm11_msm_gem_open", status,
            Q2Q_MSM_NEED(struct drm_gem_open) ? ((struct drm_gem_open *)data)->name : 0);
        break;
    case TOPAZGPU_NR_GEM_CLOSE:
        status = Q2Q_MSM_NEED(struct drm_gem_close) ? q2q_msm_gem_close(data) : STATUS_INVALID_PARAMETER;
        break;
    case TOPAZGPU_NR_MMAP:
        status = Q2Q_MSM_NEED(struct topazgpu_mmap) ? q2q_msm_mmap(data) : STATUS_INVALID_PARAMETER;
        break;
    case TOPAZGPU_NR_MUNMAP:
        status = Q2Q_MSM_NEED(struct topazgpu_mmap) ? q2q_msm_munmap(data) : STATUS_INVALID_PARAMETER;
        break;
    default:
        status = STATUS_NOT_SUPPORTED;
        break;
    }
#undef Q2Q_MSM_NEED
    KeReleaseMutex(&Q2qEngineLock, FALSE);
    q2q_msm_event(4, "wddm5_msm_escape", status, ((ULONGLONG)esc->size << 32) | esc->nr);
    if (!NT_SUCCESS(status) || esc->nr == DRM_COMMAND_BASE + DRM_MSM_GEM_SUBMIT) {
        q2q_msm_event(5, "wddm5_msm_live_bos_bytes", status, ((ULONGLONG)Q2qMsmLiveCount << 32) | Q2qMsmLiveBytes);
    }
    esc->ret = q2q_msm_errno(status);
    return TRUE;
}

/* wddm7, DxgkDdiDestroyDevice: the buffers a device created go with it, views first. A
 * client that ends without closing its buffers must not leave user views or CB0 mappings. */
static VOID q2q_msm_release_owner(PVOID owner)
{
    ULONG handle, released = 0, failed = 0, dropped = 0;
    if (!owner || !Q2qEngineKept) return;
    KeWaitForSingleObject(&Q2qEngineLock, Executive, KernelMode, FALSE, NULL);
    for (handle = 1; handle < Q2Q_MSM_BOS; ++handle) {
        Q2Q_MSM_BO *bo = &Q2qMsmBo[handle];
        Q2Q_MSM_SHARE *share;
        if (!bo->Bo) continue;
        share = q2q_msm_share(bo, owner, FALSE);
        if (!share) continue;
        q2q_msm_share_unmap(bo, share);
        share->Used = FALSE;
        if (q2q_msm_shared(bo)) {
            ++dropped;
            continue;
        }
        if (NT_SUCCESS(q2q_msm_destroy(bo))) ++released;
        else ++failed;
    }
    KeReleaseMutex(&Q2qEngineLock, FALSE);
    q2q_wddm_event("wddm7_msm_release_owner", failed ? STATUS_UNSUCCESSFUL : STATUS_SUCCESS,
        ((ULONGLONG)failed << 32) | released);
    if (dropped) q2q_wddm_event("wddm13_msm_release_reference_kept_shared", STATUS_SUCCESS, dropped);
}
