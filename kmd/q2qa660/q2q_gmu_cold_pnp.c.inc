/* SPDX-License-Identifier: GPL-2.0-only
 * Separate WDDM PnP GPU_CC + PEP G1MD + GMU CX/AO MMIO probe.
 */
#include <ntifs.h>
#include <dispmprt.h>
#include <ntstrsafe.h>

static HANDLE Journal;

static NTSTATUS open_journal(VOID);
static VOID q2q_early_note(PCWSTR step, NTSTATUS status);
static BOOLEAN Q2qJournalDeferred;      /* wddm114: journal not openable in DriverEntry (early boot) */
static volatile LONG Q2qJournalOpening, Q2qJournalDropped;

static NTSTATUS trace_val_direct(const char *stage, NTSTATUS status, ULONGLONG value)
{
    char line[256];
    IO_STATUS_BLOCK iosb;
    LARGE_INTEGER offset;
    SIZE_T bytes = 0;
    NTSTATUS result;
    if (!Journal && Q2qJournalDeferred) {  /* wddm114: open it at the first PASSIVE trace that can */
        if (KeGetCurrentIrql() != PASSIVE_LEVEL || InterlockedCompareExchange(&Q2qJournalOpening, 1, 0)) {
            InterlockedIncrement(&Q2qJournalDropped);
            return STATUS_SUCCESS;
        }
        if (!Journal && Q2qJournalDeferred) {
            if (NT_SUCCESS(open_journal())) {
                Q2qJournalDeferred = FALSE;
                q2q_early_note(L"journal_late", (NTSTATUS)Q2qJournalDropped);
            } else {
                InterlockedIncrement(&Q2qJournalDropped);
            }
        }
        InterlockedExchange(&Q2qJournalOpening, 0);
        if (!Journal) return STATUS_SUCCESS;
    }
    if (!Journal)
        return STATUS_INVALID_HANDLE;
    result = RtlStringCbPrintfA(line, sizeof(line),
        "{\"stage\":\"%s\",\"ntstatus\":%ld,\"value\":%llu,\"gpu_work_possible\":true}\r\n",
        stage, status, value);
    if (!NT_SUCCESS(result))
        return result;
    result = RtlStringCbLengthA(line, sizeof(line), &bytes);
    if (!NT_SUCCESS(result))
        return result;
    offset.HighPart = -1;
    offset.LowPart = FILE_WRITE_TO_END_OF_FILE;
    result = ZwWriteFile(Journal, NULL, NULL, NULL, &iosb, line, (ULONG)bytes, &offset, NULL);
    if (!NT_SUCCESS(result))
        return result;
    return ZwFlushBuffersFile(Journal, &iosb);
}

#include "q2q_gmu_timed_log.inc"
#include "q2q_wddm_render_core.inc"
/* wddm4: defined in q2q_wddm_engine.inc, after the CP stream code. */
static BOOLEAN Q2qEngineKept;
static volatile LONG Q2qEngineSubmitActive;
static VOID q2q_engine_init(VOID);
static VOID q2q_engine_stop(VOID);
static VOID q2q_engine_isr(VOID);
static VOID q2q_engine_dpc(VOID);
static NTSTATUS q2q_engine_escape(const DXGKARG_ESCAPE *request);
/* wddm5: defined in q2q_wddm_msm.inc. */
static BOOLEAN q2q_msm_escape(const DXGKARG_ESCAPE *request, NTSTATUS *result);

static NTSTATUS trace(const char *stage, NTSTATUS status)
{
    return trace_val(stage, status, 0);
}

static VOID close_journal(VOID)
{
    if (Journal) {
        ZwClose(Journal);
        Journal = NULL;
    }
}

#include "q2q_wddm_portpaths_w16port.inc"   /* wddm136port: journal / payload / qcpil locations from the service Parameters */
/* early start: folder created here, the previous boot's journal kept as entry-prev.jsonl (q2q_wddm_early_edits) */
static NTSTATUS open_journal(VOID)
{
    UNICODE_STRING name, folder;
    OBJECT_ATTRIBUTES attributes;
    IO_STATUS_BLOCK iosb;
    HANDLE dir = NULL, old = NULL;
    NTSTATUS status;
    USHORT cut;
    UCHAR rename_buffer[sizeof(FILE_RENAME_INFORMATION) + 64];
    PFILE_RENAME_INFORMATION rename = (PFILE_RENAME_INFORMATION)rename_buffer;
    static const WCHAR prev[] = L"entry-prev.jsonl";
    static WCHAR early[300];
    static const WCHAR dos[] = L"\\??\\C:\\Windows\\";
    const WCHAR *src = q2q_port_journal();   /* wddm136port: default = Q2Q_WDDM_JOURNAL */
    if (q2q_port_prefix(src, L"\\SystemRoot\\")) {   /* wddm136port: a JournalFolder value is already in the early-boot form */
        status = RtlStringCbCopyW(early, sizeof(early), src);
    } else {
    if (RtlCompareMemory(src, dos, sizeof(dos) - sizeof(WCHAR)) != sizeof(dos) - sizeof(WCHAR)) return STATUS_OBJECT_PATH_INVALID;
    status = RtlStringCbPrintfW(early, sizeof(early), L"\\SystemRoot\\%ws", src + (sizeof(dos) / sizeof(WCHAR) - 1));
    }
    if (!NT_SUCCESS(status)) return status;
    RtlInitUnicodeString(&name, early);
    folder = name;
    for (cut = name.Length / sizeof(WCHAR); cut > 0 && name.Buffer[cut - 1] != L'\\'; --cut) {}
    if (cut < 2) return STATUS_OBJECT_PATH_INVALID;
    folder.Length = folder.MaximumLength = (USHORT)((cut - 1) * sizeof(WCHAR));
    InitializeObjectAttributes(&attributes, &folder, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    status = ZwCreateFile(&dir, FILE_LIST_DIRECTORY | FILE_TRAVERSE | SYNCHRONIZE, &attributes, &iosb, NULL,
        FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, FILE_OPEN_IF,
        FILE_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0);
    q2q_early_note(L"journal_dir", status);
    if (!NT_SUCCESS(status)) return status;
    InitializeObjectAttributes(&attributes, &name, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (NT_SUCCESS(ZwCreateFile(&old, DELETE | SYNCHRONIZE, &attributes, &iosb, NULL, FILE_ATTRIBUTE_NORMAL,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, FILE_OPEN,
            FILE_NON_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0))) {
        RtlZeroMemory(rename_buffer, sizeof(rename_buffer));
        rename->ReplaceIfExists = TRUE;
        rename->RootDirectory = dir;
        rename->FileNameLength = sizeof(prev) - sizeof(WCHAR);
        RtlCopyMemory(rename->FileName, prev, sizeof(prev) - sizeof(WCHAR));
        ZwSetInformationFile(old, &iosb, rename, sizeof(rename_buffer), FileRenameInformation);
        ZwClose(old);
    }
    ZwClose(dir);
    status = ZwCreateFile(&Journal, FILE_APPEND_DATA | SYNCHRONIZE, &attributes, &iosb, NULL,
        FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ, FILE_CREATE,
        FILE_NON_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT | FILE_WRITE_THROUGH, NULL, 0);
    if (status == STATUS_OBJECT_NAME_COLLISION)  /* rename refused: supersede the old journal */
        status = ZwCreateFile(&Journal, FILE_APPEND_DATA | SYNCHRONIZE, &attributes, &iosb, NULL,
            FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ, FILE_SUPERSEDE,
            FILE_NON_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT | FILE_WRITE_THROUGH, NULL, 0);
    return status;
}

/* wddm114 early diagnostics (q2q_wddm_early_diag): <step> = (NTSTATUS << 32) | uptime ms in the VOLATILE key
 * Services\Q2qA660Pnp\EarlyDiag (no flush; read by the baseline runner in the same boot). */
static VOID q2q_early_note(PCWSTR step, NTSTATUS status)
{
    UNICODE_STRING path = RTL_CONSTANT_STRING(L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\Q2qA660Pnp\\EarlyDiag");
    UNICODE_STRING value;
    OBJECT_ATTRIBUTES attributes;
    HANDLE key = NULL;
    ULONG disposition = 0;
    ULONGLONG data = ((ULONGLONG)(ULONG)status << 32) | (ULONG)(KeQueryInterruptTime() / 10000ULL);
    if (KeGetCurrentIrql() != PASSIVE_LEVEL) return;
    InitializeObjectAttributes(&attributes, &path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (!NT_SUCCESS(ZwCreateKey(&key, KEY_SET_VALUE, &attributes, 0, NULL, REG_OPTION_VOLATILE, &disposition))) return;
    RtlInitUnicodeString(&value, step);
    ZwSetValueKey(key, &value, 0, REG_QWORD, &data, sizeof(data));
    ZwClose(key);
}

/* early start crash guard (q2q_wddm_early_edits): every DriverEntry counts one attempt in
 * <service>\Parameters\EarlyAttempts (flushed); the Q2qGpuBaseline service resets it after the device ran stable.
 * Two unconfirmed attempts (crash/hang loop) -> the driver refuses to load and Windows keeps the basic display. */
static NTSTATUS q2q_early_attempt_gate(PUNICODE_STRING path)
{
    OBJECT_ATTRIBUTES attributes;
    HANDLE service = NULL, key = NULL;
    NTSTATUS status;
    UNICODE_STRING sub = RTL_CONSTANT_STRING(L"Parameters"), value = RTL_CONSTANT_STRING(L"EarlyAttempts");
    UCHAR buffer[sizeof(KEY_VALUE_PARTIAL_INFORMATION) + sizeof(ULONG)];
    PKEY_VALUE_PARTIAL_INFORMATION info = (PKEY_VALUE_PARTIAL_INFORMATION)buffer;
    ULONG got = 0, n = 0;
    InitializeObjectAttributes(&attributes, path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    status = ZwOpenKey(&service, KEY_READ | KEY_CREATE_SUB_KEY, &attributes);
    q2q_early_note(L"gate_open", status);
    if (!NT_SUCCESS(status)) return status;
    InitializeObjectAttributes(&attributes, &sub, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, service, NULL);
    status = ZwCreateKey(&key, KEY_QUERY_VALUE | KEY_SET_VALUE, &attributes, 0, NULL, REG_OPTION_NON_VOLATILE, NULL);
    ZwClose(service);
    q2q_early_note(L"gate_params", status);
    if (!NT_SUCCESS(status)) return status;
    if (NT_SUCCESS(ZwQueryValueKey(key, &value, KeyValuePartialInformation, info, sizeof(buffer), &got))
            && info->Type == REG_DWORD && info->DataLength == sizeof(ULONG))
        RtlCopyMemory(&n, info->Data, sizeof(n));
    q2q_early_note(L"gate_count", (NTSTATUS)n);
    if (n >= 2) { ZwClose(key); return STATUS_DEVICE_CONFIGURATION_ERROR; }
    n++;
    status = ZwSetValueKey(key, &value, 0, REG_DWORD, &n, sizeof(n));
    q2q_early_note(L"gate_set", status);
    if (NT_SUCCESS(status)) q2q_early_note(L"gate_flush", ZwFlushKey(key));  /* wddm114: not fatal */
    ZwClose(key);
    return status;
}

static DXGKDDI_ADD_DEVICE add_device;
static DXGKDDI_START_DEVICE start_device;
static DXGKDDI_STOP_DEVICE stop_device;
static DXGKDDI_REMOVE_DEVICE remove_device;
static DXGKDDI_INTERRUPT_ROUTINE interrupt_routine;
static DXGKDDI_DPC_ROUTINE dpc_routine;
static DXGKDDI_UNLOAD unload;
static DXGKDDI_QUERYADAPTERINFO query_adapter_info;
static DXGKDDI_ESCAPE escape;
static DXGKDDI_DISPATCH_IO_REQUEST dispatch_io_request;
static DXGKDDI_QUERY_CHILD_RELATIONS query_child_relations;
static DXGKDDI_QUERY_CHILD_STATUS query_child_status;
static DXGKDDI_QUERY_DEVICE_DESCRIPTOR query_device_descriptor;
static DXGKDDI_SET_POWER_STATE set_power_state;
static DXGKDDI_RESET_DEVICE reset_device;

C_ASSERT(FIELD_OFFSET(DRIVER_INITIALIZATION_DATA, DxgkDdiDispatchIoRequest) == 40);
C_ASSERT(FIELD_OFFSET(DRIVER_INITIALIZATION_DATA, DxgkDdiQueryChildRelations) == 64);
C_ASSERT(FIELD_OFFSET(DRIVER_INITIALIZATION_DATA, DxgkDdiQueryChildStatus) == 72);
C_ASSERT(FIELD_OFFSET(DRIVER_INITIALIZATION_DATA, DxgkDdiQueryDeviceDescriptor) == 80);
C_ASSERT(FIELD_OFFSET(DRIVER_INITIALIZATION_DATA, DxgkDdiSetPowerState) == 88);
C_ASSERT(FIELD_OFFSET(DRIVER_INITIALIZATION_DATA, DxgkDdiResetDevice) == 104);

static NTSTATUS dispatch_io_request(const PVOID context, ULONG source, PVIDEO_REQUEST_PACKET request)
{
    UNREFERENCED_PARAMETER(context);
    UNREFERENCED_PARAMETER(source);
    UNREFERENCED_PARAMETER(request);
    return STATUS_NOT_SUPPORTED;
}

static NTSTATUS query_child_relations(const PVOID context, PDXGK_CHILD_DESCRIPTOR relations, ULONG bytes)
{
    UNREFERENCED_PARAMETER(context);
    return q2q_disp_child_relations(relations, bytes);
}

static NTSTATUS query_child_status(const PVOID context, PDXGK_CHILD_STATUS status, BOOLEAN non_destructive)
{
    UNREFERENCED_PARAMETER(context);
    UNREFERENCED_PARAMETER(non_destructive);
    return q2q_disp_child_status(status);
}

static NTSTATUS query_device_descriptor(const PVOID context, ULONG child, PDXGK_DEVICE_DESCRIPTOR descriptor)
{
    UNREFERENCED_PARAMETER(context);
    return q2q_disp_device_descriptor(child, descriptor);
}

static VOID q2q_panel_monitor_power(ULONG uid, DEVICE_POWER_STATE state); /* wddm115, q2q_wddm_disp_w25.inc */
static NTSTATUS set_power_state(const PVOID context, ULONG uid, DEVICE_POWER_STATE state, POWER_ACTION action)
{
    UNREFERENCED_PARAMETER(context);
    /* The GPU stays as the bring-up left it; a started adapter must accept the transition. */
    q2q_wddm_note(Q2Q_D_SETPOWER, STATUS_SUCCESS,
        ((ULONGLONG)uid << 40) | ((ULONGLONG)(ULONG)action << 32) | (ULONG)state);
    q2q_panel_monitor_power(uid, state); /* wddm115: the monitor children turn their panel off/on; wddm117: every call
                                           is journalled with its uid, action and state (q2q_wddm_disp_w26.inc) */
    UNREFERENCED_PARAMETER(action);
    return STATUS_SUCCESS;
}

static VOID reset_device(const PVOID context)
{
    UNREFERENCED_PARAMETER(context);
}

#include "q2q_gmu_cold_pnp.inc"

static BOOLEAN interrupt_routine(const PVOID context, ULONG message)
{
    UNREFERENCED_PARAMETER(context);
    if (!Q2qIsrArmed) {
        InterlockedIncrement(&Q2qIsrUnarmedCalls);
        return FALSE;
    }
    Q2qIsrMessage = message;
    if (!q2q_gfx_isr_body()) return FALSE;
    q2q_engine_isr();
    return TRUE;
}

static VOID dpc_routine(const PVOID context)
{
    UNREFERENCED_PARAMETER(context);
    q2q_wddm_dpc();
    q2q_engine_dpc();
}

static VOID unload(VOID)
{
    q2q_wddm_stopped("wddm_unload_events_recorded");
    trace("dxgk_ddi_unload", STATUS_SUCCESS);
    close_journal();
}

static NTSTATUS APIENTRY query_adapter_info(const HANDLE context, const DXGKARG_QUERYADAPTERINFO *info)
{
    UNREFERENCED_PARAMETER(context);
    return q2q_wddm_query_adapter_info(info);
}

static NTSTATUS APIENTRY escape(const HANDLE context, const DXGKARG_ESCAPE *request)
{
    NTSTATUS result = STATUS_SUCCESS;
    UNREFERENCED_PARAMETER(context);
    if (q2q_msm_escape(request, &result)) return result;
    return q2q_engine_escape(request);
}

DRIVER_INITIALIZE DriverEntry;

NTSTATUS DriverEntry(PDRIVER_OBJECT object, PUNICODE_STRING path)
{
    DRIVER_INITIALIZATION_DATA init = {0};
    NTSTATUS status;
    if (!object || !path)
        return STATUS_INVALID_PARAMETER;
    q2q_early_note(L"de_enter", STATUS_SUCCESS);
    status = q2q_early_attempt_gate(path);  /* early start crash guard */
    q2q_early_note(L"gate", status);
    if (status == STATUS_DEVICE_CONFIGURATION_ERROR)  /* wddm114: only the guard's refusal blocks */
        return status;
    status = open_journal();
    q2q_early_note(L"journal", status);
    if (!NT_SUCCESS(status)) {  /* wddm114: continue, journal deferred to the first later trace */
        Q2qJournalDeferred = TRUE;
        status = STATUS_SUCCESS;
    }
    status = trace("driver_entry_pnp_gpu_bo_active", STATUS_SUCCESS);
    if (!NT_SUCCESS(status)) {
        close_journal();
        return status;
    }
    init.Version = DXGKDDI_INTERFACE_VERSION_WDDM2_0;
    init.DxgkDdiAddDevice = add_device;
    init.DxgkDdiStartDevice = start_device;
    init.DxgkDdiStopDevice = stop_device;
    init.DxgkDdiRemoveDevice = remove_device;
    init.DxgkDdiInterruptRoutine = interrupt_routine;
    init.DxgkDdiDpcRoutine = dpc_routine;
    init.DxgkDdiUnload = unload;
    init.DxgkDdiQueryAdapterInfo = query_adapter_info;
    init.DxgkDdiEscape = escape;
    init.DxgkDdiDispatchIoRequest = dispatch_io_request;
    init.DxgkDdiQueryChildRelations = query_child_relations;
    init.DxgkDdiQueryChildStatus = query_child_status;
    init.DxgkDdiQueryDeviceDescriptor = query_device_descriptor;
    init.DxgkDdiSetPowerState = set_power_state;
    init.DxgkDdiResetDevice = reset_device;
    q2q_wddm_fill(&init);
    status = DxgkInitialize(object, path, &init);
    q2q_early_note(L"dxgk_initialize", status);
    trace("dxgk_initialize", status);
    if (!NT_SUCCESS(status)) {
        close_journal();
        return status;
    }
    return STATUS_SUCCESS;
}
