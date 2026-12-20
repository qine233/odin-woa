/* SPDX-License-Identifier: GPL-2.0-only
 * wddm1: the render-only WDDM 2.0 DDI set dxgkrnl 10.0.26100.9568 requires before it
 * accepts an adapter whose DxgkDdiStartDevice returned STATUS_SUCCESS with no VidPN source
 * and no child (contract read from that binary: build/q2q-dxgkrnl-render-contract-20261115).
 *
 * This step adds no GPU work. No allocation can be created (DxgkDdiCreateAllocation returns
 * STATUS_NOT_SUPPORTED), so a paging buffer never carries work and a submitted buffer is
 * reported complete without touching the ring: the completion goes through the port
 * driver's own interrupt synchronisation, DxgkCbNotifyInterrupt(DMA_COMPLETED),
 * DxgkCbQueueDpc and DxgkCbNotifyDpc, the same path a hardware fence will use.
 *
 * Every DDI call is counted, and the first calls of each kind are recorded with one raw
 * value. Recording never does file I/O in the caller's context (a DDI may run at raised
 * IRQL or with APCs disabled): events go to a fixed array and one system thread writes
 * them to the journal.
 */
#define Q2Q_WDDM_TAG 'w66Q'
#define Q2Q_WDDM_EVENTS 3072
#define Q2Q_WDDM_FIRST 12
/* Provisional GPU address range of the aperture segment. Nothing is mapped into it in this
 * step; the range must be reconciled with the CB0 IOVA allocator before the first
 * DXGK_OPERATION_MAP_APERTURE_SEGMENT is honoured. */
/* wddm6: outside the MMUI range of CB0 (0x100000000 + 256 MiB). VidMm bookkeeping only:
 * nothing is ever programmed into the GPU page tables from this segment. */
#define Q2Q_WDDM_APERTURE_BASE 0x200000000ULL
#define Q2Q_WDDM_APERTURE_SIZE 0x40000000ULL
#define Q2Q_WDDM_DMA_BYTES 0x10000U
/* wddm10: defined in q2q_wddm_alloc.inc, included after the msm layer. */
#define Q2Q_WA_MAX_RECTS 8U
#define Q2Q_WA_CMD_BYTES 192U
static NTSTATUS q2q_wa_create_allocation(DXGKARG_CREATEALLOCATION *create);
static NTSTATUS q2q_wa_destroy_allocation(const DXGKARG_DESTROYALLOCATION *destroy);
static NTSTATUS q2q_wa_describe(DXGKARG_DESCRIBEALLOCATION *describe);
static NTSTATUS q2q_wa_standard(DXGKARG_GETSTANDARDALLOCATIONDRIVERDATA *data);
static NTSTATUS q2q_wa_open(const DXGKARG_OPENALLOCATION *open);
static NTSTATUS q2q_wa_present(DXGKARG_PRESENT *present);
static NTSTATUS q2q_wa_paging(DXGKARG_BUILDPAGINGBUFFER *paging);
static VOID q2q_wa_submit(const DXGKARG_SUBMITCOMMAND *submit);
static VOID q2q_wa_start(VOID);
static VOID q2q_wa_stop(VOID);
/* wddm35: scheduler markers (q2q_wddm_alloc_w3.inc). */
static BOOLEAN q2q_mk_render(DXGKARG_RENDER *render);
static VOID q2q_mk_submit_done(VOID);

enum {
    Q2Q_D_QAI, Q2Q_D_CREATEDEVICE, Q2Q_D_DESTROYDEVICE, Q2Q_D_CREATECONTEXT, Q2Q_D_DESTROYCONTEXT,
    Q2Q_D_CREATEALLOC, Q2Q_D_DESTROYALLOC, Q2Q_D_DESCRIBEALLOC, Q2Q_D_OPENALLOC, Q2Q_D_CLOSEALLOC,
    Q2Q_D_STDALLOC, Q2Q_D_SUBMIT, Q2Q_D_PREEMPT, Q2Q_D_PAGING, Q2Q_D_PATCH, Q2Q_D_RENDER,
    Q2Q_D_PRESENT, Q2Q_D_RESET, Q2Q_D_RESTART, Q2Q_D_DBGINFO, Q2Q_D_CONTROLINT, Q2Q_D_FENCE,
    Q2Q_D_NODEMETA, Q2Q_D_CALIBRATE, Q2Q_D_STABLEPOWER, Q2Q_D_ESCAPE, Q2Q_D_SETPOWER, Q2Q_D_DPC,
    Q2Q_D_COMPLETED, Q2Q_D_PREEMPTED, Q2Q_D_ISR_UNARMED, Q2Q_D_COUNT
};
static const char *const Q2qWddmFirstName[Q2Q_D_COUNT] = {
    "wddm_ddi_query_adapter_info", "wddm_ddi_create_device", "wddm_ddi_destroy_device",
    "wddm_ddi_create_context", "wddm_ddi_destroy_context", "wddm_ddi_create_allocation",
    "wddm_ddi_destroy_allocation", "wddm_ddi_describe_allocation", "wddm_ddi_open_allocation",
    "wddm_ddi_close_allocation", "wddm_ddi_standard_allocation", "wddm_ddi_submit_command",
    "wddm_ddi_preempt_command", "wddm_ddi_build_paging_buffer", "wddm_ddi_patch",
    "wddm_ddi_render", "wddm_ddi_present", "wddm_ddi_reset_from_timeout",
    "wddm_ddi_restart_from_timeout", "wddm_ddi_collect_dbg_info", "wddm_ddi_control_interrupt",
    "wddm_ddi_query_current_fence", "wddm_ddi_get_node_metadata", "wddm_ddi_calibrate_gpu_clock",
    "wddm_ddi_set_stable_power_state", "wddm_ddi_escape", "wddm_ddi_set_power_state",
    "wddm_ddi_dpc", "wddm_fence_completed", "wddm_fence_preempted", "wddm_isr_unarmed"
};
static const char *const Q2qWddmCountName[Q2Q_D_COUNT] = {
    "wddm_count_query_adapter_info", "wddm_count_create_device", "wddm_count_destroy_device",
    "wddm_count_create_context", "wddm_count_destroy_context", "wddm_count_create_allocation",
    "wddm_count_destroy_allocation", "wddm_count_describe_allocation", "wddm_count_open_allocation",
    "wddm_count_close_allocation", "wddm_count_standard_allocation", "wddm_count_submit_command",
    "wddm_count_preempt_command", "wddm_count_build_paging_buffer", "wddm_count_patch",
    "wddm_count_render", "wddm_count_present", "wddm_count_reset_from_timeout",
    "wddm_count_restart_from_timeout", "wddm_count_collect_dbg_info", "wddm_count_control_interrupt",
    "wddm_count_query_current_fence", "wddm_count_get_node_metadata", "wddm_count_calibrate_gpu_clock",
    "wddm_count_set_stable_power_state", "wddm_count_escape", "wddm_count_set_power_state",
    "wddm_count_dpc", "wddm_count_fence_completed", "wddm_count_fence_preempted", "wddm_count_isr_unarmed"
};

typedef struct _Q2Q_WDDM_EVENT {
    const char *volatile Stage;
    LONG Status;
    ULONGLONG Value;
} Q2Q_WDDM_EVENT;
static Q2Q_WDDM_EVENT Q2qWddmEvents[Q2Q_WDDM_EVENTS];
static volatile LONG Q2qWddmEventNext, Q2qWddmEventDropped;
static LONG Q2qWddmEventDrained;
static volatile LONG Q2qWddmCount[Q2Q_D_COUNT];
static LONG Q2qWddmCountLogged[Q2Q_D_COUNT];

static DXGKRNL_INTERFACE Q2qWddmDxgk;
static volatile LONG Q2qWddmStarted;
static BOOLEAN Q2qWddmInitialised;
static volatile LONG Q2qWddmSubmitted, Q2qWddmCompleted;
static volatile LONG Q2qWddmPreemptPending, Q2qWddmPreemptFence;
static KDPC Q2qWddmCompleteDpc;
static KEVENT Q2qWddmLoggerStop;
static PKTHREAD Q2qWddmLogger;

/* wddm16: defined in q2q_wddm_disp.inc / q2q_wddm_alloc_disp.inc, included after the msm layer. */
static KMUTEX Q2qDispScanLock;
static volatile LONG Q2qDispVsyncOn;
static NTSTATUS q2q_disp_start(PULONG sources, PULONG children);
static VOID q2q_disp_stop(VOID);
static VOID q2q_disp_fill(DRIVER_INITIALIZATION_DATA *init);
static NTSTATUS q2q_disp_child_relations(PDXGK_CHILD_DESCRIPTOR relations, ULONG bytes);
static NTSTATUS q2q_disp_child_status(PDXGK_CHILD_STATUS status);
static NTSTATUS q2q_disp_device_descriptor(ULONG child, PDXGK_DEVICE_DESCRIPTOR descriptor);
static VOID q2q_wa_preempt(ULONG fence);
typedef struct _Q2Q_WDDM_OBJECT {
    ULONG Magic;
    ULONG Kind;
    HANDLE Runtime;
} Q2Q_WDDM_OBJECT;

/* Any IRQL. The stage pointer is stored last; the logger stops at the first empty slot. */
static VOID q2q_wddm_event(const char *stage, NTSTATUS status, ULONGLONG value)
{
    LONG slot = InterlockedIncrement(&Q2qWddmEventNext) - 1;
    if (slot < 0 || slot >= Q2Q_WDDM_EVENTS) {
        InterlockedIncrement(&Q2qWddmEventDropped);
        return;
    }
    Q2qWddmEvents[slot].Status = status;
    Q2qWddmEvents[slot].Value = value;
    InterlockedExchangePointer((PVOID volatile *)&Q2qWddmEvents[slot].Stage, (PVOID)stage);
}

/* Counts every call and records the first Q2Q_WDDM_FIRST of each kind. */
static VOID q2q_wddm_note(ULONG kind, NTSTATUS status, ULONGLONG value)
{
    if (InterlockedIncrement(&Q2qWddmCount[kind]) <= Q2Q_WDDM_FIRST)
        q2q_wddm_event(Q2qWddmFirstName[kind], status, value);
}

/* Logger thread or a PASSIVE_LEVEL caller that owns no other writer. */
static VOID q2q_wddm_drain(BOOLEAN counts)
{
    ULONG kind;
    while (Q2qWddmEventDrained < Q2Q_WDDM_EVENTS) {
        Q2Q_WDDM_EVENT *event = Q2qWddmEvents + Q2qWddmEventDrained;
        const char *stage = event->Stage;
        if (!stage) break;
        trace_val_direct(stage, event->Status, event->Value);
        ++Q2qWddmEventDrained;
    }
    if (!counts) return;
    for (kind = 0; kind < Q2Q_D_COUNT; ++kind) {
        LONG now = Q2qWddmCount[kind];
        if (now != Q2qWddmCountLogged[kind]) {
            Q2qWddmCountLogged[kind] = now;
            trace_val_direct(Q2qWddmCountName[kind], STATUS_SUCCESS, (ULONGLONG)(ULONG)now);
        }
    }
    trace_val_direct("wddm_logger_uptime_ms", STATUS_SUCCESS, KeQueryInterruptTime() / 10000);
    trace_val_direct("wddm_fence_submitted_completed", STATUS_SUCCESS,
        ((ULONGLONG)(ULONG)Q2qWddmSubmitted << 32) | (ULONG)Q2qWddmCompleted);
    if (Q2qWddmEventDropped)
        trace_val_direct("wddm_events_dropped", STATUS_BUFFER_OVERFLOW, (ULONGLONG)(ULONG)Q2qWddmEventDropped);
}

static KSTART_ROUTINE q2q_wddm_logger;
static VOID q2q_wddm_logger(PVOID context)
{
    ULONG pass = 0;
    UNREFERENCED_PARAMETER(context);
    for (;;) {
        LARGE_INTEGER wait;
        NTSTATUS status;
        wait.QuadPart = -2500000LL; /* 250 ms */
        status = KeWaitForSingleObject(&Q2qWddmLoggerStop, Executive, KernelMode, FALSE, &wait);
        ++pass;
        /* Counters at 1 s, 3 s, 6 s, 12 s and then every 10 s. */
        q2q_wddm_drain((BOOLEAN)(status == STATUS_SUCCESS || pass == 4 || pass == 12 || pass == 24 ||
                                 pass == 48 || (pass > 48 && pass % 40 == 0)));
        if (status == STATUS_SUCCESS) break;
    }
    PsTerminateSystemThread(STATUS_SUCCESS);
}

/* Runs at device interrupt level, serialised with DxgkDdiInterruptRoutine by the port. */
static KSYNCHRONIZE_ROUTINE q2q_wddm_sync_complete;
static BOOLEAN q2q_wddm_sync_complete(PVOID context)
{
    DXGKARGCB_NOTIFY_INTERRUPT_DATA data;
    LONG fence = Q2qWddmSubmitted;
    BOOLEAN notified = FALSE;
    UNREFERENCED_PARAMETER(context);
    if (!Q2qWddmStarted) return FALSE;
    if (fence != Q2qWddmCompleted) {
        RtlZeroMemory(&data, sizeof(data));
        data.InterruptType = DXGK_INTERRUPT_DMA_COMPLETED;
        data.DmaCompleted.SubmissionFenceId = (UINT)fence;
        data.DmaCompleted.NodeOrdinal = 0;
        data.DmaCompleted.EngineOrdinal = 0;
        Q2qWddmDxgk.DxgkCbNotifyInterrupt(Q2qWddmDxgk.DeviceHandle, &data);
        Q2qWddmCompleted = fence;
        q2q_wddm_note(Q2Q_D_COMPLETED, STATUS_SUCCESS, (ULONG)fence);
        notified = TRUE;
    }
    if (InterlockedExchange(&Q2qWddmPreemptPending, 0)) {
        RtlZeroMemory(&data, sizeof(data));
        data.InterruptType = DXGK_INTERRUPT_DMA_PREEMPTED;
        data.DmaPreempted.PreemptionFenceId = (UINT)Q2qWddmPreemptFence;
        data.DmaPreempted.LastCompletedFenceId = (UINT)Q2qWddmCompleted;
        data.DmaPreempted.NodeOrdinal = 0;
        data.DmaPreempted.EngineOrdinal = 0;
        Q2qWddmDxgk.DxgkCbNotifyInterrupt(Q2qWddmDxgk.DeviceHandle, &data);
        q2q_wddm_note(Q2Q_D_PREEMPTED, STATUS_SUCCESS,
            ((ULONGLONG)(ULONG)Q2qWddmPreemptFence << 32) | (ULONG)Q2qWddmCompleted);
        notified = TRUE;
    }
    if (notified) Q2qWddmDxgk.DxgkCbQueueDpc(Q2qWddmDxgk.DeviceHandle);
    return notified;
}

static KDEFERRED_ROUTINE q2q_wddm_complete_dpc;
static VOID q2q_wddm_complete_dpc(PKDPC dpc, PVOID context, PVOID first, PVOID second)
{
    BOOLEAN result = FALSE;
    UNREFERENCED_PARAMETER(dpc);
    UNREFERENCED_PARAMETER(context);
    UNREFERENCED_PARAMETER(first);
    UNREFERENCED_PARAMETER(second);
    if (!Q2qWddmStarted) return;
    Q2qWddmDxgk.DxgkCbSynchronizeExecution(Q2qWddmDxgk.DeviceHandle, q2q_wddm_sync_complete, NULL, 0, &result);
}

/* DxgkDdiDpcRoutine body. */
static VOID q2q_wddm_dpc(VOID)
{
    if (!Q2qWddmStarted) return;
    q2q_wddm_note(Q2Q_D_DPC, STATUS_SUCCESS, (ULONG)Q2qWddmCompleted);
    Q2qWddmDxgk.DxgkCbNotifyDpc(Q2qWddmDxgk.DeviceHandle);
}

/* DxgkDdiStartDevice has finished the GPU bring-up and is about to return STATUS_SUCCESS. */
/* wddm19: the gate file of the user-mode driver, read once at the start; reported in UMDRIVERPRIVATE for
 * the processes that cannot see the file themselves (sandboxed GPU processes). */
static BOOLEAN Q2qUmdGate;
/* wddm20: which process is calling (first eight characters of its image name, packed). */
NTKERNELAPI PCHAR PsGetProcessImageFileName(PEPROCESS process);
static volatile LONG Q2qProcessSeen[2], Q2qProcessBrowserSeen[2];
static VOID q2q_wddm_process_event(ULONG kind, const char *stage)
{
    const char *name = PsGetProcessImageFileName(PsGetCurrentProcess());
    ULONGLONG packed = 0;
    BOOLEAN browser;
    ULONG i;
    if (!name) return;
    for (i = 0; i < 8 && name[i]; ++i) packed |= (ULONGLONG)(UCHAR)name[i] << (8 * i);
    browser = (BOOLEAN)((name[0] == 99 && name[1] == 104 && name[2] == 114) ||
        (name[0] == 109 && name[1] == 115 && name[2] == 101)); /* chr..., mse... */
    if (browser ? InterlockedIncrement(&Q2qProcessBrowserSeen[kind]) <= 40 :
            InterlockedIncrement(&Q2qProcessSeen[kind]) <= 30)
        q2q_wddm_event(stage, STATUS_SUCCESS, packed);
}
static BOOLEAN q2q_umd_gate_file(VOID)
{
    UNICODE_STRING name = RTL_CONSTANT_STRING(L"\\??\\C:\\topaz\\umd.enable");
    OBJECT_ATTRIBUTES attributes;
    IO_STATUS_BLOCK iosb;
    HANDLE file = NULL;
    NTSTATUS status;
    InitializeObjectAttributes(&attributes, &name, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    status = ZwCreateFile(&file, FILE_READ_ATTRIBUTES | SYNCHRONIZE, &attributes, &iosb, NULL, FILE_ATTRIBUTE_NORMAL,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, FILE_OPEN,
        FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE, NULL, 0);
    if (NT_SUCCESS(status)) ZwClose(file);
    q2q_wddm_event("wddm19_umd_gate_file", status, 0);
    return (BOOLEAN)NT_SUCCESS(status);
}

static NTSTATUS q2q_wddm_started(PDXGKRNL_INTERFACE interface)
{
    OBJECT_ATTRIBUTES attributes;
    HANDLE thread = NULL;
    NTSTATUS status;
    if (Q2qWddmStarted || Q2qWddmLogger) return STATUS_INVALID_DEVICE_STATE;
    if (interface->Size < FIELD_OFFSET(DXGKRNL_INTERFACE, DxgkCbNotifyDpc) + sizeof(interface->DxgkCbNotifyDpc) ||
        !interface->DxgkCbSynchronizeExecution || !interface->DxgkCbNotifyInterrupt ||
        !interface->DxgkCbQueueDpc || !interface->DxgkCbNotifyDpc)
        return STATUS_REVISION_MISMATCH;
    Q2qUmdGate = q2q_umd_gate_file();
    KeInitializeMutex(&Q2qDispScanLock, 0);
    Q2qWddmDxgk = *interface;
    KeInitializeDpc(&Q2qWddmCompleteDpc, q2q_wddm_complete_dpc, NULL);
    Q2qWddmInitialised = TRUE;
    KeInitializeEvent(&Q2qWddmLoggerStop, NotificationEvent, FALSE);
    InitializeObjectAttributes(&attributes, NULL, OBJ_KERNEL_HANDLE, NULL, NULL);
    status = PsCreateSystemThread(&thread, THREAD_ALL_ACCESS, &attributes, NULL, NULL, q2q_wddm_logger, NULL);
    if (!NT_SUCCESS(status)) return status;
    status = ObReferenceObjectByHandle(thread, THREAD_ALL_ACCESS, *PsThreadType, KernelMode,
        (PVOID *)&Q2qWddmLogger, NULL);
    ZwClose(thread);
    if (!NT_SUCCESS(status)) {
        /* The thread exists and cannot be joined later: let it end now and wait a bounded time. */
        LARGE_INTEGER wait;
        Q2qWddmLogger = NULL;
        KeSetEvent(&Q2qWddmLoggerStop, IO_NO_INCREMENT, FALSE);
        wait.QuadPart = -10000000LL;
        KeDelayExecutionThread(KernelMode, FALSE, &wait);
        return status;
    }
    q2q_wa_start();
    q2q_wddm_event("wddm_started_uptime_ms", STATUS_SUCCESS, KeQueryInterruptTime() / 10000);
    InterlockedExchange(&Q2qWddmStarted, 1);
    return STATUS_SUCCESS;
}

/* DxgkDdiStopDevice / DxgkDdiUnload: no further callback into the port, logger joined. */
static VOID q2q_wddm_stopped(const char *stage)
{
    if (!Q2qWddmInitialised) return;
    q2q_disp_stop();
    InterlockedExchange(&Q2qWddmStarted, 0);
    KeRemoveQueueDpc(&Q2qWddmCompleteDpc);
    KeFlushQueuedDpcs();
    q2q_wa_stop();
    if (Q2qWddmLogger) {
        KeSetEvent(&Q2qWddmLoggerStop, IO_NO_INCREMENT, FALSE);
        KeWaitForSingleObject(Q2qWddmLogger, Executive, KernelMode, FALSE, NULL);
        ObDereferenceObject(Q2qWddmLogger);
        Q2qWddmLogger = NULL;
        q2q_wddm_drain(TRUE);
    }
    trace_val_direct(stage, STATUS_SUCCESS, (ULONGLONG)(ULONG)Q2qWddmEventNext);
    trace_val_direct("wddm_stop_uptime_ms", STATUS_SUCCESS, KeQueryInterruptTime() / 10000);
}

static NTSTATUS q2q_wddm_driver_caps(const DXGKARG_QUERYADAPTERINFO *info)
{
    DXGK_DRIVERCAPS caps;
    ULONG bytes = info->OutputDataSize;
    /* 576 bytes for interface version 0x5023 in this dxgkrnl; never more than this header's. */
    if (!info->pOutputData || bytes < (ULONG)FIELD_OFFSET(DXGK_DRIVERCAPS, SupportDirectFlip))
        return STATUS_BUFFER_TOO_SMALL;
    RtlZeroMemory(&caps, sizeof(caps));
    caps.HighestAcceptableAddress.QuadPart = -1;
    caps.MaxAllocationListSlotId = 16;
    caps.MaxQueuedFlipOnVSync = 1;
    caps.FlipCaps.FlipOnVSyncMmIo = 1;      /* required of every WDDM 2.x driver */
    caps.SchedulingCaps.MultiEngineAware = 1; /* required of every WDDM 2.x driver */
    caps.MemoryManagementCaps.PagingNode = 0;
    caps.GpuEngineTopology.NbAsymetricProcessingNodes = 1;
    caps.WDDMVersion = DXGKDDI_WDDMv2;
    caps.SupportNonVGA = TRUE;
    /* wddm16, as the reference miniport: flips are SetVidPnSourceAddress latched at the timer vsync. */
    caps.SchedulingCaps.PreemptionAware = 1;
    caps.SchedulingCaps.VSyncPowerSaveAware = 1; /* h4r6it: vsync interrupt off while idle (DxgkDdiControlInterrupt) */
    caps.SupportDirectFlip = 1;
    caps.MemoryManagementCaps.SectionBackedPrimary = 1;
    caps.PresentationCaps.NoScreenToScreenBlt = 1;
    caps.PresentationCaps.NoOverlapScreenBlt = 1;
    caps.PresentationCaps.AlignmentShift = 2;
    caps.PresentationCaps.MaxTextureWidthShift = 2;
    caps.PresentationCaps.MaxTextureHeightShift = 2;
    RtlZeroMemory(info->pOutputData, bytes);
    RtlCopyMemory(info->pOutputData, &caps, bytes < sizeof(caps) ? bytes : sizeof(caps));
    return STATUS_SUCCESS;
}

static NTSTATUS q2q_wddm_segments(const DXGKARG_QUERYADAPTERINFO *info)
{
    DXGK_QUERYSEGMENTOUT4 *out = info->pOutputData;
    DXGK_SEGMENTDESCRIPTOR4 *segment;
    if (!out || info->OutputDataSize < sizeof(*out)) return STATUS_BUFFER_TOO_SMALL;
    if (!out->pSegmentDescriptor) {
        out->NbSegment = 1;
        return STATUS_SUCCESS;
    }
    if (out->NbSegment < 1) return STATUS_BUFFER_TOO_SMALL;
    segment = (DXGK_SEGMENTDESCRIPTOR4 *)out->pSegmentDescriptor;
    RtlZeroMemory(segment, sizeof(*segment));
    segment->Flags.Aperture = 1;
    segment->Flags.CacheCoherent = 1;
    segment->Flags.DirectFlip = 1; /* wddm22: QUERYSEGMENT4 too */
    segment->BaseAddress.QuadPart = (LONGLONG)Q2Q_WDDM_APERTURE_BASE;
    segment->Size = (SIZE_T)Q2Q_WDDM_APERTURE_SIZE;
    segment->CommitLimit = (SIZE_T)Q2Q_WDDM_APERTURE_SIZE;
    out->NbSegment = 1;
    out->PagingBufferSegmentId = 0; /* system memory */
    out->PagingBufferSize = Q2Q_WDDM_DMA_BYTES;
    out->PagingBufferPrivateDataSize = 64;
    return STATUS_SUCCESS;
}

/* wddm6: the WDDM 1.3 forms of the same answers, as the reference KMD of the user-mode
 * driver gives them. */
static NTSTATUS q2q_wddm_segments3(const DXGKARG_QUERYADAPTERINFO *info)
{
    DXGK_QUERYSEGMENTOUT3 *out = info->pOutputData;
    DXGK_SEGMENTDESCRIPTOR3 *segment;
    if (!out || info->OutputDataSize < sizeof(*out)) return STATUS_BUFFER_TOO_SMALL;
    if (!out->pSegmentDescriptor) {
        out->NbSegment = 1;
        return STATUS_SUCCESS;
    }
    if (out->NbSegment < 1) return STATUS_BUFFER_TOO_SMALL;
    segment = out->pSegmentDescriptor;
    RtlZeroMemory(segment, sizeof(*segment));
    segment->Flags.Aperture = 1;
    segment->Flags.CacheCoherent = 1;
    segment->Flags.DirectFlip = 1;
    segment->BaseAddress.QuadPart = (LONGLONG)Q2Q_WDDM_APERTURE_BASE;
    segment->Size = (SIZE_T)Q2Q_WDDM_APERTURE_SIZE;
    segment->CommitLimit = (SIZE_T)Q2Q_WDDM_APERTURE_SIZE;
    out->NbSegment = 1;
    out->PagingBufferSegmentId = 0; /* system memory */
    out->PagingBufferSize = Q2Q_WDDM_DMA_BYTES;
    out->PagingBufferPrivateDataSize = 64;
    return STATUS_SUCCESS;
}

static NTSTATUS q2q_wddm_history_precision(const DXGKARG_QUERYADAPTERINFO *info)
{
    DXGKARG_HISTORYBUFFERPRECISION *precision = info->pOutputData;
    if (!precision || info->OutputDataSize < sizeof(*precision)) return STATUS_BUFFER_TOO_SMALL;
    precision->PrecisionBits = 64;
    return STATUS_SUCCESS;
}

static NTSTATUS q2q_wddm_umd_private(const DXGKARG_QUERYADAPTERINFO *info)
{
    if (!info->pOutputData || info->OutputDataSize < sizeof(ULONG)) return STATUS_BUFFER_TOO_SMALL;
    q2q_wddm_process_event(1, "wddm20_umd_private_query_process");
    *(ULONG *)info->pOutputData = 0x55504754U; /* the escape protocol magic */
    if (info->OutputDataSize >= 2 * sizeof(ULONG)) ((ULONG *)info->pOutputData)[1] = Q2qUmdGate ? 0x314e4547U : 0;
    return STATUS_SUCCESS;
}

static NTSTATUS q2q_wddm_query_adapter_info(const DXGKARG_QUERYADAPTERINFO *info)
{
    NTSTATUS status;
    if (!info) return STATUS_INVALID_PARAMETER;
    if (info->Type == DXGKQAITYPE_DRIVERCAPS) status = q2q_wddm_driver_caps(info);
    else if (info->Type == DXGKQAITYPE_QUERYSEGMENT4) status = q2q_wddm_segments(info);
    else if (info->Type == DXGKQAITYPE_QUERYSEGMENT3) status = q2q_wddm_segments3(info);
    else if (info->Type == DXGKQAITYPE_HISTORYBUFFERPRECISION) status = q2q_wddm_history_precision(info);
    else if (info->Type == DXGKQAITYPE_UMDRIVERPRIVATE) status = q2q_wddm_umd_private(info);
    else status = STATUS_NOT_SUPPORTED;
    /* Not rate limited beyond the event array: the sequence of types is the evidence. */
    InterlockedIncrement(&Q2qWddmCount[Q2Q_D_QAI]);
    if (Q2qWddmCount[Q2Q_D_QAI] <= 96)
        q2q_wddm_event(Q2qWddmFirstName[Q2Q_D_QAI], status,
            ((ULONGLONG)info->InputDataSize << 48) | ((ULONGLONG)info->OutputDataSize << 16) | (ULONG)info->Type);
    return status;
}

static Q2Q_WDDM_OBJECT *q2q_wddm_object(ULONG kind, HANDLE runtime)
{
    Q2Q_WDDM_OBJECT *object = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*object), Q2Q_WDDM_TAG);
    if (object) {
        object->Magic = 0x6d646477;
        object->Kind = kind;
        object->Runtime = runtime;
    }
    return object;
}

static NTSTATUS q2q_wddm_object_free(HANDLE handle, ULONG kind)
{
    Q2Q_WDDM_OBJECT *object = handle;
    if (!object || object->Magic != 0x6d646477 || object->Kind != kind) return STATUS_INVALID_HANDLE;
    object->Magic = 0;
    ExFreePoolWithTag(object, Q2Q_WDDM_TAG);
    return STATUS_SUCCESS;
}

static DXGKDDI_CREATEDEVICE q2q_wddm_create_device;
static NTSTATUS APIENTRY q2q_wddm_create_device(IN_CONST_HANDLE adapter, INOUT_PDXGKARG_CREATEDEVICE create)
{
    Q2Q_WDDM_OBJECT *object;
    ULONG flags;
    UNREFERENCED_PARAMETER(adapter);
    if (!create) return STATUS_INVALID_PARAMETER;
    RtlCopyMemory(&flags, &create->Flags, sizeof(flags));
    q2q_wddm_process_event(0, "wddm20_create_device_process");
    object = q2q_wddm_object(1, create->hDevice);
    q2q_wddm_note(Q2Q_D_CREATEDEVICE, object ? STATUS_SUCCESS : STATUS_INSUFFICIENT_RESOURCES, flags);
    if (!object) return STATUS_INSUFFICIENT_RESOURCES;
    create->hDevice = object;
    return STATUS_SUCCESS;
}

/* wddm7: defined in the msm layer; releases the buffers this device created. */
static VOID q2q_msm_release_owner(PVOID owner);
static DXGKDDI_DESTROYDEVICE q2q_wddm_destroy_device;
static NTSTATUS APIENTRY q2q_wddm_destroy_device(IN_CONST_HANDLE device)
{
    NTSTATUS status;
    q2q_msm_release_owner((PVOID)device);
    status = q2q_wddm_object_free(device, 1);
    q2q_wddm_note(Q2Q_D_DESTROYDEVICE, status, 0);
    return status;
}

static DXGKDDI_CREATECONTEXT q2q_wddm_create_context;
static NTSTATUS APIENTRY q2q_wddm_create_context(IN_CONST_HANDLE device, INOUT_PDXGKARG_CREATECONTEXT create)
{
    Q2Q_WDDM_OBJECT *parent = device, *object;
    ULONG flags;
    if (!create || !parent || parent->Magic != 0x6d646477 || parent->Kind != 1) return STATUS_INVALID_PARAMETER;
    RtlCopyMemory(&flags, &create->Flags, sizeof(flags));
    object = q2q_wddm_object(2, create->hContext);
    q2q_wddm_note(Q2Q_D_CREATECONTEXT, object ? STATUS_SUCCESS : STATUS_INSUFFICIENT_RESOURCES,
        ((ULONGLONG)create->NodeOrdinal << 32) | flags);
    if (!object) return STATUS_INSUFFICIENT_RESOURCES;
    create->hContext = object;
    RtlZeroMemory(&create->ContextInfo, sizeof(create->ContextInfo));
    create->ContextInfo.DmaBufferSize = Q2Q_WDDM_DMA_BYTES;
    create->ContextInfo.DmaBufferSegmentSet = 0; /* system memory */
    create->ContextInfo.DmaBufferPrivateDataSize = 8 * Q2Q_WA_CMD_BYTES;
    create->ContextInfo.AllocationListSize = 64;
    create->ContextInfo.PatchLocationListSize = 64;
    return STATUS_SUCCESS;
}

static DXGKDDI_DESTROYCONTEXT q2q_wddm_destroy_context;
static NTSTATUS APIENTRY q2q_wddm_destroy_context(IN_CONST_HANDLE context)
{
    NTSTATUS status = q2q_wddm_object_free(context, 2);
    q2q_wddm_note(Q2Q_D_DESTROYCONTEXT, status, 0);
    return status;
}

static DXGKDDI_CREATEALLOCATION q2q_wddm_create_allocation;
static NTSTATUS APIENTRY q2q_wddm_create_allocation(IN_CONST_HANDLE adapter, INOUT_PDXGKARG_CREATEALLOCATION create)
{
    UNREFERENCED_PARAMETER(adapter);
    return q2q_wa_create_allocation(create);
}

static DXGKDDI_DESTROYALLOCATION q2q_wddm_destroy_allocation;
static NTSTATUS APIENTRY q2q_wddm_destroy_allocation(IN_CONST_HANDLE adapter, IN_CONST_PDXGKARG_DESTROYALLOCATION destroy)
{
    UNREFERENCED_PARAMETER(adapter);
    return q2q_wa_destroy_allocation(destroy);
}

static DXGKDDI_DESCRIBEALLOCATION q2q_wddm_describe_allocation;
static NTSTATUS APIENTRY q2q_wddm_describe_allocation(IN_CONST_HANDLE adapter, INOUT_PDXGKARG_DESCRIBEALLOCATION describe)
{
    UNREFERENCED_PARAMETER(adapter);
    return q2q_wa_describe(describe);
}

static DXGKDDI_GETSTANDARDALLOCATIONDRIVERDATA q2q_wddm_standard_allocation;
static NTSTATUS APIENTRY q2q_wddm_standard_allocation(IN_CONST_HANDLE adapter,
    INOUT_PDXGKARG_GETSTANDARDALLOCATIONDRIVERDATA data)
{
    UNREFERENCED_PARAMETER(adapter);
    return q2q_wa_standard(data);
}

static DXGKDDI_OPENALLOCATIONINFO q2q_wddm_open_allocation;
static NTSTATUS APIENTRY q2q_wddm_open_allocation(IN_CONST_HANDLE device, IN_CONST_PDXGKARG_OPENALLOCATION open)
{
    UNREFERENCED_PARAMETER(device);
    return q2q_wa_open(open);
}

static DXGKDDI_CLOSEALLOCATION q2q_wddm_close_allocation;
static NTSTATUS APIENTRY q2q_wddm_close_allocation(IN_CONST_HANDLE device, IN_CONST_PDXGKARG_CLOSEALLOCATION close)
{
    UNREFERENCED_PARAMETER(device);
    q2q_wddm_note(Q2Q_D_CLOSEALLOC, STATUS_SUCCESS, close ? close->NumAllocations : 0);
    return STATUS_SUCCESS;
}

/* No allocation exists, so the buffer cannot reference GPU work: complete it in order. */
static DXGKDDI_SUBMITCOMMAND q2q_wddm_submit_command;
static NTSTATUS APIENTRY q2q_wddm_submit_command(IN_CONST_HANDLE adapter, IN_CONST_PDXGKARG_SUBMITCOMMAND submit)
{
    UNREFERENCED_PARAMETER(adapter);
    if (!submit) return STATUS_INVALID_PARAMETER;
    q2q_wddm_note(Q2Q_D_SUBMIT, STATUS_SUCCESS,
        ((ULONGLONG)(submit->DmaBufferSubmissionEndOffset - submit->DmaBufferSubmissionStartOffset) << 32) |
        submit->SubmissionFenceId);
    q2q_wa_submit(submit);
    return STATUS_SUCCESS;
}

static DXGKDDI_PREEMPTCOMMAND q2q_wddm_preempt_command;
static NTSTATUS APIENTRY q2q_wddm_preempt_command(IN_CONST_HANDLE adapter, IN_CONST_PDXGKARG_PREEMPTCOMMAND preempt)
{
    UNREFERENCED_PARAMETER(adapter);
    if (!preempt) return STATUS_INVALID_PARAMETER;
    q2q_wddm_note(Q2Q_D_PREEMPT, STATUS_SUCCESS, preempt->PreemptionFenceId);
    q2q_wa_preempt(preempt->PreemptionFenceId);
    return STATUS_SUCCESS;
}

/* Nothing is ever resident: every operation is complete with an empty paging buffer. */
static DXGKDDI_BUILDPAGINGBUFFER q2q_wddm_build_paging_buffer;
static NTSTATUS APIENTRY q2q_wddm_build_paging_buffer(IN_CONST_HANDLE adapter, IN_PDXGKARG_BUILDPAGINGBUFFER paging)
{
    UNREFERENCED_PARAMETER(adapter);
    if (!paging) return STATUS_INVALID_PARAMETER;
    q2q_wddm_note(Q2Q_D_PAGING, STATUS_SUCCESS, ((ULONGLONG)paging->DmaSize << 32) | (ULONG)paging->Operation);
    return q2q_wa_paging(paging);
}

static DXGKDDI_PATCH q2q_wddm_patch;
static NTSTATUS APIENTRY q2q_wddm_patch(IN_CONST_HANDLE adapter, IN_CONST_PDXGKARG_PATCH patch)
{
    UNREFERENCED_PARAMETER(adapter);
    q2q_wddm_note(Q2Q_D_PATCH, STATUS_SUCCESS, patch ? patch->SubmissionFenceId : 0);
    return STATUS_SUCCESS;
}

static DXGKDDI_RENDER q2q_wddm_render;
static NTSTATUS APIENTRY q2q_wddm_render(IN_CONST_HANDLE context, INOUT_PDXGKARG_RENDER render)
{
    UNREFERENCED_PARAMETER(context);
    if (!render) return STATUS_INVALID_PARAMETER;
    q2q_wddm_note(Q2Q_D_RENDER, STATUS_SUCCESS, render->CommandLength);
    if (q2q_mk_render(render)) return STATUS_SUCCESS; /* wddm35 */
    render->pDmaBuffer = (PUCHAR)render->pDmaBuffer + render->CommandLength;
    return STATUS_SUCCESS;
}

static DXGKDDI_PRESENT q2q_wddm_present;
static NTSTATUS APIENTRY q2q_wddm_present(IN_CONST_HANDLE context, INOUT_PDXGKARG_PRESENT present)
{
    UNREFERENCED_PARAMETER(context);
    return q2q_wa_present(present);
}

static DXGKDDI_RESETFROMTIMEOUT q2q_wddm_reset_from_timeout;
static NTSTATUS APIENTRY q2q_wddm_reset_from_timeout(IN_CONST_HANDLE adapter)
{
    UNREFERENCED_PARAMETER(adapter);
    q2q_wddm_note(Q2Q_D_RESET, STATUS_SUCCESS,
        ((ULONGLONG)(ULONG)Q2qWddmSubmitted << 32) | (ULONG)Q2qWddmCompleted);
    InterlockedExchange(&Q2qWddmCompleted, Q2qWddmSubmitted);
    return STATUS_SUCCESS;
}

static DXGKDDI_RESTARTFROMTIMEOUT q2q_wddm_restart_from_timeout;
static NTSTATUS APIENTRY q2q_wddm_restart_from_timeout(IN_CONST_HANDLE adapter)
{
    UNREFERENCED_PARAMETER(adapter);
    q2q_wddm_note(Q2Q_D_RESTART, STATUS_SUCCESS, 0);
    return STATUS_SUCCESS;
}

static DXGKDDI_COLLECTDBGINFO q2q_wddm_collect_dbg_info;
static NTSTATUS APIENTRY q2q_wddm_collect_dbg_info(IN_CONST_HANDLE adapter, IN_CONST_PDXGKARG_COLLECTDBGINFO collect)
{
    UNREFERENCED_PARAMETER(adapter);
    q2q_wddm_note(Q2Q_D_DBGINFO, STATUS_SUCCESS, collect ? collect->Reason : 0);
    return STATUS_SUCCESS;
}

static DXGKDDI_CONTROLINTERRUPT q2q_wddm_control_interrupt;
static NTSTATUS APIENTRY q2q_wddm_control_interrupt(IN_CONST_HANDLE adapter,
    IN_CONST_DXGK_INTERRUPT_TYPE type, IN_BOOLEAN enable)
{
    UNREFERENCED_PARAMETER(adapter);
    q2q_wddm_note(Q2Q_D_CONTROLINT, STATUS_SUCCESS, ((ULONGLONG)enable << 32) | (ULONG)type);
    if (type == DXGK_INTERRUPT_CRTC_VSYNC) InterlockedExchange(&Q2qDispVsyncOn, enable ? 1 : 0);
    return STATUS_SUCCESS;
}

static DXGKDDI_QUERYCURRENTFENCE q2q_wddm_query_current_fence;
static NTSTATUS APIENTRY q2q_wddm_query_current_fence(IN_CONST_HANDLE adapter, INOUT_PDXGKARG_QUERYCURRENTFENCE fence)
{
    UNREFERENCED_PARAMETER(adapter);
    if (!fence) return STATUS_INVALID_PARAMETER;
    fence->CurrentFence = (UINT)Q2qWddmCompleted;
    q2q_wddm_note(Q2Q_D_FENCE, STATUS_SUCCESS, fence->CurrentFence);
    return STATUS_SUCCESS;
}

static DXGKDDI_GETNODEMETADATA q2q_wddm_get_node_metadata;
static NTSTATUS APIENTRY q2q_wddm_get_node_metadata(IN_CONST_HANDLE adapter, UINT node,
    OUT_PDXGKARG_GETNODEMETADATA metadata)
{
    NTSTATUS status = STATUS_SUCCESS;
    UNREFERENCED_PARAMETER(adapter);
    if (!metadata) return STATUS_INVALID_PARAMETER;
    if ((node & 0xffff) != 0) status = STATUS_INVALID_PARAMETER;
    else {
        RtlZeroMemory(metadata, sizeof(*metadata));
        metadata->EngineType = DXGK_ENGINE_TYPE_3D;
        metadata->FriendlyName[0] = L'3';
        metadata->FriendlyName[1] = L'D';
    }
    q2q_wddm_note(Q2Q_D_NODEMETA, status, node);
    return status;
}

static DXGKDDI_CALIBRATEGPUCLOCK q2q_wddm_calibrate_gpu_clock;
static NTSTATUS APIENTRY q2q_wddm_calibrate_gpu_clock(IN_CONST_HANDLE adapter, IN UINT32 node, IN UINT32 engine,
    OUT_PDXGKARG_CALIBRATEGPUCLOCK calibration)
{
    LARGE_INTEGER frequency, counter;
    UNREFERENCED_PARAMETER(adapter);
    if (!calibration) return STATUS_INVALID_PARAMETER;
    counter = KeQueryPerformanceCounter(&frequency);
    calibration->GpuFrequency = (ULONGLONG)frequency.QuadPart;
    calibration->GpuClockCounter = (ULONGLONG)counter.QuadPart;
    calibration->CpuClockCounter = (ULONGLONG)counter.QuadPart;
    q2q_wddm_note(Q2Q_D_CALIBRATE, STATUS_SUCCESS, ((ULONGLONG)node << 32) | engine);
    return STATUS_SUCCESS;
}

static DXGKDDI_SETSTABLEPOWERSTATE q2q_wddm_set_stable_power_state;
static VOID APIENTRY q2q_wddm_set_stable_power_state(IN_CONST_HANDLE adapter,
    IN_CONST_PDXGKARG_SETSTABLEPOWERSTATE arguments)
{
    UNREFERENCED_PARAMETER(adapter);
    q2q_wddm_note(Q2Q_D_STABLEPOWER, STATUS_SUCCESS, arguments ? (ULONG)arguments->Enabled : 0);
}

/* The render DDIs of interface version 0x5023. Every VidPN/display DDI stays NULL: with no
 * source and no child that is what classifies the adapter as render-only. */
static VOID q2q_wddm_fill(DRIVER_INITIALIZATION_DATA *init)
{
    init->DxgkDdiCreateDevice = q2q_wddm_create_device;
    init->DxgkDdiDestroyDevice = q2q_wddm_destroy_device;
    init->DxgkDdiCreateContext = q2q_wddm_create_context;
    init->DxgkDdiDestroyContext = q2q_wddm_destroy_context;
    init->DxgkDdiCreateAllocation = q2q_wddm_create_allocation;
    init->DxgkDdiDestroyAllocation = q2q_wddm_destroy_allocation;
    init->DxgkDdiDescribeAllocation = q2q_wddm_describe_allocation;
    init->DxgkDdiGetStandardAllocationDriverData = q2q_wddm_standard_allocation;
    init->DxgkDdiOpenAllocation = q2q_wddm_open_allocation;
    init->DxgkDdiCloseAllocation = q2q_wddm_close_allocation;
    init->DxgkDdiSubmitCommand = q2q_wddm_submit_command;
    init->DxgkDdiPreemptCommand = q2q_wddm_preempt_command;
    init->DxgkDdiBuildPagingBuffer = q2q_wddm_build_paging_buffer;
    init->DxgkDdiPatch = q2q_wddm_patch;
    init->DxgkDdiRender = q2q_wddm_render;
    init->DxgkDdiPresent = q2q_wddm_present;
    init->DxgkDdiResetFromTimeout = q2q_wddm_reset_from_timeout;
    init->DxgkDdiRestartFromTimeout = q2q_wddm_restart_from_timeout;
    init->DxgkDdiCollectDbgInfo = q2q_wddm_collect_dbg_info;
    init->DxgkDdiControlInterrupt = q2q_wddm_control_interrupt;
    init->DxgkDdiQueryCurrentFence = q2q_wddm_query_current_fence;
    init->DxgkDdiGetNodeMetadata = q2q_wddm_get_node_metadata;
    init->DxgkDdiCalibrateGpuClock = q2q_wddm_calibrate_gpu_clock;
    init->DxgkDdiSetStablePowerState = q2q_wddm_set_stable_power_state;
    q2q_disp_fill(init);
}
