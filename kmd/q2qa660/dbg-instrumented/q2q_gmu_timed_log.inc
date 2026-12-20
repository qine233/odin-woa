/* SPDX-License-Identifier: GPL-2.0-only
 * Synchronous bounded deferral only during FW_INIT qualification/polling.
 * No filesystem calls, allocation, worker or asynchronous callback in capture.
 */
typedef struct {
    char Name[96];
    NTSTATUS Status;
    ULONGLONG Value;
} Q2Q_TIMED_ROW;
static Q2Q_TIMED_ROW TimedRows[64];
static ULONG TimedCount, TimedFlushed;
static BOOLEAN TimedCapturing, TimedConsumed;
static NTSTATUS TimedError;

static NTSTATUS timed_log_begin(VOID)
{
    if (TimedConsumed) return STATUS_INVALID_DEVICE_STATE;
    TimedConsumed=TRUE;
    TimedCapturing=TRUE;
    return STATUS_SUCCESS;
}

static NTSTATUS trace_val(const char *stage, NTSTATUS status, ULONGLONG value)
{
    ULONG i;
    Q2Q_TIMED_ROW *row;
    if (stage && KeGetCurrentIrql() == PASSIVE_LEVEL) {
        char nm[48];
        for (i = 0; stage[i] && i < sizeof(nm) - 1; ++i) nm[i] = stage[i];
        nm[i] = 0;
        q2q_rawval(nm, status, value);   /* r98b: crash-safe, survives a hard reset */
    }
    if (!TimedCapturing) return trace_val_direct(stage,status,value);
    if (!NT_SUCCESS(TimedError)) return TimedError;
    if (!stage || TimedCount==64) {
        TimedError=STATUS_BUFFER_OVERFLOW;
        return TimedError;
    }
    row=TimedRows+TimedCount;
    for (i=0;i<sizeof(row->Name);++i) {
        row->Name[i]=stage[i];
        if (!stage[i]) break;
    }
    if (i==sizeof(row->Name)) {
        TimedError=STATUS_BUFFER_OVERFLOW;
        return TimedError;
    }
    row->Status=status;
    row->Value=value;
    ++TimedCount;
    return STATUS_SUCCESS;
}

static NTSTATUS timed_log_end(VOID)
{
    NTSTATUS status;
    if (!TimedCapturing) return STATUS_INVALID_DEVICE_STATE;
    TimedCapturing=FALSE;
    for (TimedFlushed=0;TimedFlushed<TimedCount;++TimedFlushed) {
        Q2Q_TIMED_ROW *row=TimedRows+TimedFlushed;
        status=trace_val_direct(row->Name,row->Status,row->Value);
        if (!NT_SUCCESS(status)) return status;
    }
    return TimedError;
}
