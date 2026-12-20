/* SPDX-License-Identifier: GPL-2.0-only
 * wddm4: the engine the bring-up left running, resubmitted from user mode.
 *
 * DxgkDdiStartDevice keeps the four MMIO mappings when the bring-up and the first stream
 * succeeded. DxgkDdiEscape (PASSIVE_LEVEL, called by dxgkrnl for D3DKMTEscape) then accepts
 * one private request: it refills the result page with the canary, replaces the four
 * constant-colour immediates of the fragment shader with the caller's, appends one
 * CP_INDIRECT_BUFFER to the ring that points at the same verified indirect buffer and
 * publishes CP_RB_WPTR. Completion comes from the hardware: the fence interrupt reaches
 * DxgkDdiInterruptRoutine, which queues the port DPC, and DxgkDdiDpcRoutine signals the
 * event this request waits on. Memory (token, fence, shadow RPTR) decides the status.
 *
 * Registers written here, both already written by the verified stream: RBBM_INT_0_MASK
 * (0x38, CP_CACHE_FLUSH_TS only while the request runs) and CP_RB_WPTR (byte 0x201c).
 * No allocation, no VidMm memory, no user-mode driver: the buffers are the three BOs of
 * the bring-up and the command stream is the driver's own.
 */
#include "q2q_wddm4_escape.h"
C_ASSERT(sizeof(Q2Q_WDDM4_ESCAPE) == 128 + 4 * Q2Q_WDDM4_PIXELS);
#define Q2Q_ENGINE_RING_DWORDS 8192U
#define Q2Q_ENGINE_FS_DWORD (Q2Q_DRAW_FS_BYTE / 4U)

static KMUTEX Q2qEngineLock;
static KEVENT Q2qEngineFence;
static BOOLEAN Q2qEngineReady, Q2qEngineBroken;
static ULONG Q2qEngineWptr, Q2qEngineSubmissions;
static volatile LONG Q2qEngineIsrQueued, Q2qEngineDpcSignals;
/* wddm55: the msm layer keeps the interrupt armed while it owns the ring (q2q_wddm_msm_umd.inc). */
static volatile LONG Q2qMsmArmed;
static VOID q2q_msm_retire(VOID);
static VOID q2q_msm_quiesce_locked(VOID);

/* DxgkDdiStartDevice, after a successful bring-up; the mappings stay. */
static VOID q2q_engine_init(VOID)
{
    KeInitializeMutex(&Q2qEngineLock, 0);
    KeInitializeEvent(&Q2qEngineFence, NotificationEvent, FALSE);
    Q2qEngineWptr = 18;
    Q2qEngineSubmissions = 0;
    Q2qEngineBroken = FALSE;
    Q2qEngineReady = TRUE;
}

/* DxgkDdiStopDevice: no further submission; a running one finishes first. */
static VOID q2q_engine_stop(VOID)
{
    if (!Q2qEngineKept) return;
    KeWaitForSingleObject(&Q2qEngineLock, Executive, KernelMode, FALSE, NULL);
    q2q_msm_quiesce_locked(); /* wddm55 */
    Q2qEngineReady = FALSE;
    KeReleaseMutex(&Q2qEngineLock, FALSE);
}

/* Device interrupt level, after the service body acknowledged the interrupt. */
static VOID q2q_engine_isr(VOID)
{
    if (Q2qEngineSubmitActive && Q2qIsrFenceCalls && Q2qWddmStarted) {
        InterlockedIncrement(&Q2qEngineIsrQueued);
        Q2qWddmDxgk.DxgkCbQueueDpc(Q2qWddmDxgk.DeviceHandle);
    }
}

/* DxgkDdiDpcRoutine. */
static VOID q2q_engine_dpc(VOID)
{
    if (Q2qMsmArmed) { /* wddm55: the processor runs DPCs, so no storm: the guard counter restarts */
        InterlockedExchange(&Q2qIsrCalls, 0);
        q2q_msm_retire();
    }
    if (Q2qEngineSubmitActive && Q2qEngineIsrQueued) {
        InterlockedIncrement(&Q2qEngineDpcSignals);
        KeSetEvent(&Q2qEngineFence, IO_NO_INCREMENT, FALSE);
    }
}

/* Engine lock held, PASSIVE_LEVEL. */
static NTSTATUS q2q_engine_submit(Q2Q_WDDM4_ESCAPE *esc)
{
    volatile ULONG *result = CpCpus[1];
    ULONG *ring = CpCpus[0], *list = CpCpus[2];
    ULONG w = Q2qEngineWptr, rptr = 0, wptr = 0, rbbm = 0, fault = 0, drop, i;
    ULONG token = 0, fence = 0, shadow = 0, irqInfo[4] = {0};
    ULONGLONG start, now;
    LARGE_INTEGER timeout;
    NTSTATUS status, armed;
    q2q_msm_quiesce_locked(); /* wddm55: the escape engine needs the idle ring and its own arming */
    if (!Q2qEngineReady || Q2qEngineBroken || !ring || !result || !list) return STATUS_DEVICE_NOT_READY;
    esc->Gate = (RunGfx ? 1U : 0U) | (gpu_bo_gate() ? 2U : 0U);
    if (esc->Gate == 3U && GpuBoOwner && NT_SUCCESS(Q2qGpuBoAssociationCheck(GpuBoOwner))) esc->Gate |= 4U;
    if (esc->Gate != 7U || !gpu_gx_live_gate()) {
        Q2qEngineBroken = TRUE;
        return STATUS_DEVICE_NOT_READY;
    }
    if (!NT_SUCCESS(cp_read(0x806, &rptr)) || !NT_SUCCESS(cp_read(0x807, &wptr)) ||
            !NT_SUCCESS(cp_read(0x210, &rbbm)) || !NT_SUCCESS(cp_read(0x821, &fault))) {
        Q2qEngineBroken = TRUE;
        return STATUS_DEVICE_NOT_READY;
    }
    esc->WptrBefore = wptr;
    esc->RptrBefore = rptr;
    esc->RbbmBefore = rbbm;
    esc->Fault = fault;
    /* The ring must be exactly where the last verified submission left it, and idle. */
    if (rptr != w || wptr != w || (rbbm & 0xfffffffeU) || fault) {
        Q2qEngineBroken = TRUE;
        return STATUS_DEVICE_BUSY;
    }
    if (w + 4U > Q2Q_ENGINE_RING_DWORDS - 64U) return STATUS_BUFFER_OVERFLOW;
    /* Canary everywhere but the shadow RPTR; sentinels where the token and the fence land. */
    for (i = 1; i < 1024; ++i) result[i] = 0xa5a5a5a5U;
    result[16] = Q2Q_CP_SENTINEL;
    result[32] = Q2Q_CP_SENTINEL;
    /* The four mov.f16 immediates of the reference fragment shader (R, G, B, A). */
    for (i = 0; i < 4; ++i) list[Q2Q_ENGINE_FS_DWORD + i * 2U] = esc->Colour[i];
    ring[w] = cp_packet(0x3f, 3);
    ring[w + 1] = (ULONG)(CpIovas[2] + Q2Q_CP_IB_DWORD * 4);
    ring[w + 2] = (ULONG)((CpIovas[2] + Q2Q_CP_IB_DWORD * 4) >> 32);
    ring[w + 3] = Q2Q_CP_IB_DWORDS;
    _DataSynchronizationBarrier();
    if (result[16] != Q2Q_CP_SENTINEL || result[32] != Q2Q_CP_SENTINEL ||
            result[Q2Q_2D_DST_DWORD] != 0xa5a5a5a5U) return STATUS_DEVICE_PROTOCOL_ERROR;
    Q2qIsrCalls = Q2qIsrFenceCalls = Q2qIsrEmpty = 0;
    Q2qIsrFirst = Q2qIsrOr = 0;
    Q2qEngineIsrQueued = Q2qEngineDpcSignals = 0;
    KeClearEvent(&Q2qEngineFence);
    armed = q2q_irq_connect(irqInfo);
    if (!NT_SUCCESS(armed)) return armed;
    InterlockedExchange(&Q2qEngineSubmitActive, 1);
    WRITE_REGISTER_ULONG((volatile ULONG *)(RunGfx + 0x38 * 4), 0x00100000U);
    _DataSynchronizationBarrier();
    esc->MaskReadback = READ_REGISTER_ULONG((volatile ULONG *)(RunGfx + 0x38 * 4));
    status = STATUS_DEVICE_NOT_READY;
    start = now_us(NULL);
    now = start;
    drop = READ_REGISTER_ULONG((volatile ULONG *)(RunCont + 0x2ec4c));
    if (!(drop & 1U) && gpu_gx_live_gate()) {
        WRITE_REGISTER_ULONG((volatile ULONG *)(RunGfx + 0x201c), w + 4U);
        _DataSynchronizationBarrier();
        esc->WptrPublished = w + 4U;
        drop = READ_REGISTER_ULONG((volatile ULONG *)(RunCont + 0x2ec4c));
        if (drop & 1U) {
            /* The GMU reports the write dropped: no retry of an uncertain WPTR. */
            Q2qEngineBroken = TRUE;
        } else {
            timeout.QuadPart = -1000000LL; /* 100 ms */
            esc->FenceWaitStatus = KeWaitForSingleObject(&Q2qEngineFence, Executive, KernelMode, FALSE, &timeout);
            status = STATUS_IO_TIMEOUT;
            for (i = 0; i < 50; ++i) {
                _DataSynchronizationBarrier();
                token = result[16];
                fence = result[32];
                shadow = result[0];
                if (!NT_SUCCESS(cp_read(0x806, &rptr)) || !NT_SUCCESS(cp_read(0x807, &wptr)) ||
                        !NT_SUCCESS(cp_read(0x821, &fault))) {
                    status = STATUS_DEVICE_NOT_READY;
                    break;
                }
                if (fault) {
                    status = STATUS_DEVICE_PROTOCOL_ERROR;
                    break;
                }
                if (token == Q2Q_CP_TOKEN && fence == Q2Q_CP_FENCE && shadow == w + 4U &&
                        rptr == w + 4U && wptr == w + 4U) {
                    status = STATUS_SUCCESS;
                    break;
                }
                if (delay_one_ms(NULL) != 0) {
                    status = STATUS_DEVICE_NOT_READY;
                    break;
                }
            }
            now = now_us(NULL);
        }
    }
    if (gpu_gx_live_gate()) {
        WRITE_REGISTER_ULONG((volatile ULONG *)(RunGfx + 0x38 * 4), 0);
        _DataSynchronizationBarrier();
        esc->MaskAfter = READ_REGISTER_ULONG((volatile ULONG *)(RunGfx + 0x38 * 4));
        if (NT_SUCCESS(cp_read(0x823, &rbbm))) esc->CpInterrupt = rbbm;
        if (NT_SUCCESS(cp_read(0x210, &rbbm))) esc->RbbmAfter = rbbm;
    } else esc->MaskAfter = 0xffffffffU;
    InterlockedExchange(&Q2qEngineSubmitActive, 0);
    q2q_irq_disconnect();
    esc->Token = token;
    esc->Fence = fence;
    esc->ShadowRptr = shadow;
    esc->Rptr = rptr;
    esc->Wptr = wptr;
    esc->Fault = fault;
    esc->IsrCalls = (ULONG)Q2qIsrCalls;
    esc->IsrFenceCalls = (ULONG)Q2qIsrFenceCalls;
    esc->IsrOrStatus = Q2qIsrOr;
    esc->IsrQueuedDpc = (ULONG)Q2qEngineIsrQueued;
    esc->DpcSignals = (ULONG)Q2qEngineDpcSignals;
    esc->Watchdog = q2q_irq_watchdog();
    esc->ElapsedUs = now >= start ? (ULONG)(now - start) : 0xffffffffU;
    _DataSynchronizationBarrier();
    for (i = 0; i < Q2Q_WDDM4_PIXELS; ++i) esc->Pixels[i] = result[Q2Q_2D_DST_DWORD + i];
    if (NT_SUCCESS(status)) {
        Q2qEngineWptr = w + 4U;
        ++Q2qEngineSubmissions;
    } else Q2qEngineBroken = TRUE;
    esc->Submissions = Q2qEngineSubmissions;
    return status;
}

/* DxgkDdiEscape body. A request that is not this driver's is refused untouched. */
static NTSTATUS q2q_engine_escape(const DXGKARG_ESCAPE *request)
{
    Q2Q_WDDM4_ESCAPE *esc;
    NTSTATUS status;
    ULONG i;
    if (!request || !request->pPrivateDriverData ||
            request->PrivateDriverDataSize != sizeof(Q2Q_WDDM4_ESCAPE)) {
        q2q_wddm_note(Q2Q_D_ESCAPE, STATUS_NOT_SUPPORTED, request ? request->PrivateDriverDataSize : 0);
        return STATUS_NOT_SUPPORTED;
    }
    esc = request->pPrivateDriverData;
    if (esc->Magic != Q2Q_WDDM4_MAGIC || esc->Version != Q2Q_WDDM4_VERSION ||
            esc->Size != sizeof(*esc) || esc->Op != Q2Q_WDDM4_OP_DRAW) {
        q2q_wddm_note(Q2Q_D_ESCAPE, STATUS_NOT_SUPPORTED, request->PrivateDriverDataSize);
        return STATUS_NOT_SUPPORTED;
    }
    for (i = 0; i < 4; ++i)
        if (esc->Colour[i] > Q2Q_WDDM4_HALF_ONE) {
            q2q_wddm_note(Q2Q_D_ESCAPE, STATUS_INVALID_PARAMETER, esc->Colour[i]);
            return STATUS_INVALID_PARAMETER;
        }
    RtlZeroMemory(&esc->EngineStatus, sizeof(*esc) - FIELD_OFFSET(Q2Q_WDDM4_ESCAPE, EngineStatus));
    esc->FenceWaitStatus = STATUS_UNSUCCESSFUL;
    q2q_wddm_note(Q2Q_D_ESCAPE, STATUS_SUCCESS, request->PrivateDriverDataSize);
    q2q_wddm_event("wddm4_escape_request_colour", STATUS_SUCCESS,
        (ULONGLONG)esc->Colour[0] | ((ULONGLONG)esc->Colour[1] << 16) |
        ((ULONGLONG)esc->Colour[2] << 32) | ((ULONGLONG)esc->Colour[3] << 48));
    q2q_wddm_event("wddm4_escape_request_sequence", STATUS_SUCCESS, esc->Sequence);
    q2q_wddm_event("wddm4_escape_request_flags_device_context", STATUS_SUCCESS,
        ((ULONGLONG)(request->hDevice != NULL) << 33) | ((ULONGLONG)(request->hContext != NULL) << 32) |
        (ULONG)request->Flags.Value);
    if (KeGetCurrentIrql() != PASSIVE_LEVEL || !Q2qEngineKept) status = STATUS_INVALID_DEVICE_STATE;
    else {
        KeWaitForSingleObject(&Q2qEngineLock, Executive, KernelMode, FALSE, NULL);
        status = q2q_engine_submit(esc);
        KeReleaseMutex(&Q2qEngineLock, FALSE);
    }
    esc->EngineStatus = status;
    q2q_wddm_event("wddm4_escape_gate", status, esc->Gate);
    q2q_wddm_event("wddm4_escape_wptr_before", status, esc->WptrBefore);
    q2q_wddm_event("wddm4_escape_rptr_before", status, esc->RptrBefore);
    q2q_wddm_event("wddm4_escape_rbbm_before_raw", status, esc->RbbmBefore);
    q2q_wddm_event("wddm4_escape_wptr_published", status, esc->WptrPublished);
    q2q_wddm_event("wddm4_escape_fence_wait", esc->FenceWaitStatus, esc->DpcSignals);
    q2q_wddm_event("wddm4_escape_token_raw", status, esc->Token);
    q2q_wddm_event("wddm4_escape_fence_ts_raw", status, esc->Fence);
    q2q_wddm_event("wddm4_escape_shadow_rptr_raw", status, esc->ShadowRptr);
    q2q_wddm_event("wddm4_escape_rptr_raw", status, esc->Rptr);
    q2q_wddm_event("wddm4_escape_wptr_raw", status, esc->Wptr);
    q2q_wddm_event("wddm4_escape_fault_raw", status, esc->Fault);
    q2q_wddm_event("wddm4_escape_cp_interrupt_raw", status, esc->CpInterrupt);
    q2q_wddm_event("wddm4_escape_rbbm_after_raw", status, esc->RbbmAfter);
    q2q_wddm_event("wddm4_escape_mask_readback_raw", status, esc->MaskReadback);
    q2q_wddm_event("wddm4_escape_mask_after_raw", status, esc->MaskAfter);
    q2q_wddm_event("wddm4_escape_isr_calls", status, esc->IsrCalls);
    q2q_wddm_event("wddm4_escape_isr_fence_calls", status, esc->IsrFenceCalls);
    q2q_wddm_event("wddm4_escape_isr_or_status_raw", status, esc->IsrOrStatus);
    q2q_wddm_event("wddm4_escape_isr_queued_dpc", status, esc->IsrQueuedDpc);
    q2q_wddm_event("wddm4_escape_watchdog_fired", status, esc->Watchdog);
    q2q_wddm_event("wddm4_escape_elapsed_us", status, esc->ElapsedUs);
    q2q_wddm_event("wddm4_escape_submissions", status, esc->Submissions);
    for (i = 0; i < Q2Q_WDDM4_PIXELS; ++i)
        q2q_wddm_event("wddm4_escape_pixel_raw", STATUS_SUCCESS, esc->Pixels[i]);
    q2q_wddm_event("wddm4_escape_result", status, esc->Sequence);
    /* The request was this driver's and well formed: the outcome travels in the buffer. */
    return STATUS_SUCCESS;
}
