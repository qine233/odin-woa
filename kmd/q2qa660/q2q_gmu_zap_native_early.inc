/* SPDX-License-Identifier: GPL-2.0-only
 * Original PIL GFXSUC/PAS13 load/auth only. Never unload after an attempted load.
 * All I/O storage and kernel handles survive an uncertain completion/unload.
 */
typedef struct {
    GUID Subsystem;
    ULONG PasId;
    WCHAR Path[260];
} Q2Q_PIL_LOAD;
C_ASSERT(sizeof(Q2Q_PIL_LOAD) == 540);
typedef struct {
    HANDLE ProviderFile, FirmwareFile, ApprovalFile, ClaimFile, PilFile;
    IO_STATUS_BLOCK Iosb;
    FILE_STANDARD_INFORMATION FileInfo;
    Q2Q_PIL_LOAD Request;
    ULONGLONG Output;
    PVOID Buffer;
    UCHAR ClaimBytes[40];
    BOOLEAN Attempted, Uncertain;
} Q2Q_PIL_OWNER;
static Q2Q_PIL_OWNER *PilOwner;
static const GUID PilGfxSuc = {0xc7e8fde3,0x884c,0x42c4,{0x82,0x26,0xbb,0xd6,0xaf,0x3e,0x22,0x81}};

static NTSTATUS pil_complete(HANDLE handle, NTSTATUS submitted)
{
    NTSTATUS status;
    if (submitted == STATUS_PENDING || (NT_SUCCESS(submitted) && PilOwner->Iosb.Status == STATUS_PENDING)) {
        status = ZwWaitForSingleObject(handle, FALSE, NULL);
        trace_val("zap_native_io_wait_status", status, 0);
        if (status != STATUS_SUCCESS) {
            PilOwner->Uncertain = TRUE;
            return NT_SUCCESS(status) ? STATUS_UNSUCCESSFUL : status;
        }
    } else if (!NT_SUCCESS(submitted)) {
        return submitted;
    }
    if (PilOwner->Iosb.Status == STATUS_PENDING) {
        PilOwner->Uncertain = TRUE;
        return STATUS_UNSUCCESSFUL;
    }
    return PilOwner->Iosb.Status;
}

static NTSTATUS pil_open(PCWSTR name, ACCESS_MASK access, ULONG share, HANDLE *handle)
{
    UNICODE_STRING path;
    OBJECT_ATTRIBUTES attributes;
    NTSTATUS status;
    RtlInitUnicodeString(&path, name);
    InitializeObjectAttributes(&attributes, &path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    status = ZwCreateFile(handle, access | SYNCHRONIZE, &attributes, &PilOwner->Iosb, NULL,
        FILE_ATTRIBUTE_NORMAL, share, FILE_OPEN,
        FILE_NON_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0);
    trace_val("zap_native_open_status", status, access);
    return status;
}

static NTSTATUS pil_hash_locked(PCWSTR path, ULONG size, const UCHAR *expected, HANDLE *file)
{
    BCRYPT_ALG_HANDLE algorithm = NULL;
    UCHAR digest[32];
    LARGE_INTEGER offset;
    ULONG i;
    NTSTATUS status, closed;
    status = pil_open(path, FILE_READ_DATA, FILE_SHARE_READ, file);
    if (!NT_SUCCESS(status)) return status;
    PilOwner->Iosb.Status = STATUS_PENDING;
    status = ZwQueryInformationFile(*file, &PilOwner->Iosb, &PilOwner->FileInfo,
                                    sizeof(PilOwner->FileInfo), FileStandardInformation);
    trace_val("zap_native_file_size_api", status, size);
    status = pil_complete(*file, status);
    if (!NT_SUCCESS(status)) return status;
    if (PilOwner->FileInfo.EndOfFile.QuadPart != size) return STATUS_FILE_INVALID;
    PilOwner->Buffer = ExAllocatePool2(POOL_FLAG_NON_PAGED, size, 'az2Q');
    if (!PilOwner->Buffer) return STATUS_INSUFFICIENT_RESOURCES;
    offset.QuadPart = 0;
    PilOwner->Iosb.Status = STATUS_PENDING;
    status = ZwReadFile(*file, NULL, NULL, NULL, &PilOwner->Iosb, PilOwner->Buffer, size, &offset, NULL);
    trace_val("zap_native_file_read_api", status, size);
    status = pil_complete(*file, status);
    if (!NT_SUCCESS(status) || PilOwner->Iosb.Information != size) {
        return NT_SUCCESS(status) ? STATUS_END_OF_FILE : status;
    }
    status = BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, NULL, 0);
    trace_val("zap_native_cng_open", status, 0);
    if (NT_SUCCESS(status)) {
        status = BCryptHash(algorithm, NULL, 0, PilOwner->Buffer, size, digest, sizeof(digest));
        trace_val("zap_native_cng_hash", status, size);
        closed = BCryptCloseAlgorithmProvider(algorithm, 0);
        trace_val("zap_native_cng_close", closed, 0);
        if (NT_SUCCESS(status) && !NT_SUCCESS(closed)) status = closed;
    }
    if (NT_SUCCESS(status))
        for (i = 0; i < sizeof(digest); ++i)
            if (digest[i] != expected[i]) { status = STATUS_CRC_ERROR; break; }
    ExFreePoolWithTag(PilOwner->Buffer, 'az2Q');
    PilOwner->Buffer = NULL;
    return status;
}

static NTSTATUS pil_validate_open_target(VOID)
{
    static const UCHAR dispatch[16] = {
        0x7f,0x23,0x03,0xd5,0xf3,0x53,0xbb,0xa9,0xf5,0x5b,0x01,0xa9,0xf7,0x63,0x02,0xa9
    };
    static const UCHAR auth[16] = {
        0x7f,0x23,0x03,0xd5,0xfd,0x7b,0xbb,0xa9,0xf3,0x53,0x01,0xa9,0xf5,0x5b,0x02,0xa9
    };
    PFILE_OBJECT file = NULL;
    PDRIVER_OBJECT driver;
    UCHAR bytes[16];
    ULONG i;
    NTSTATUS status = ObReferenceObjectByHandle(PilOwner->PilFile, FILE_READ_DATA, *IoFileObjectType,
                                              KernelMode, (PVOID *)&file, NULL);
    trace_val("zap_native_file_object_reference", status, 0);
    if (!NT_SUCCESS(status)) return status;
    if (!file->DeviceObject || !(driver = file->DeviceObject->DriverObject) ||
        !driver->DriverStart || driver->DriverSize != 0x71000) {
        ObDereferenceObject(file);
        return STATUS_INVALID_IMAGE_FORMAT;
    }
    status = copy_virtual((PUCHAR)driver->DriverStart + 0x488f0, bytes, sizeof(bytes));
    if (NT_SUCCESS(status))
        for (i = 0; i < sizeof(bytes); ++i)
            if (bytes[i] != dispatch[i]) { status = STATUS_REVISION_MISMATCH; break; }
    if (NT_SUCCESS(status)) status = copy_virtual((PUCHAR)driver->DriverStart + 0xb7d8, bytes, sizeof(bytes));
    if (NT_SUCCESS(status))
        for (i = 0; i < sizeof(bytes); ++i)
            if (bytes[i] != auth[i]) { status = STATUS_REVISION_MISMATCH; break; }
    ObDereferenceObject(file);
    return status;
}

static VOID pil_close_pre_attempt(VOID)
{
    NTSTATUS status;
    if (!PilOwner || PilOwner->Attempted || PilOwner->Uncertain) return;
    if (PilOwner->Buffer) { ExFreePoolWithTag(PilOwner->Buffer, 'az2Q'); PilOwner->Buffer = NULL; }
    if (PilOwner->PilFile) {
        status = ZwClose(PilOwner->PilFile); trace_val("zap_pre_attempt_close_pil", status, 0);
        if (!NT_SUCCESS(status)) { PilOwner->Uncertain = TRUE; return; }
        PilOwner->PilFile = NULL;
    }
    if (PilOwner->FirmwareFile) {
        status = ZwClose(PilOwner->FirmwareFile); trace_val("zap_pre_attempt_close_firmware", status, 0);
        if (!NT_SUCCESS(status)) { PilOwner->Uncertain = TRUE; return; }
        PilOwner->FirmwareFile = NULL;
    }
    if (PilOwner->ApprovalFile) {
        status = ZwClose(PilOwner->ApprovalFile); trace_val("zap_pre_attempt_close_approval", status, 0);
        if (!NT_SUCCESS(status)) { PilOwner->Uncertain = TRUE; return; }
        PilOwner->ApprovalFile = NULL;
    }
    if (PilOwner->ClaimFile) {
        status = ZwClose(PilOwner->ClaimFile); trace_val("zap_pre_attempt_close_claim", status, 0);
        if (!NT_SUCCESS(status)) { PilOwner->Uncertain = TRUE; return; }
        PilOwner->ClaimFile = NULL;
    }
    if (PilOwner->ProviderFile) {
        status = ZwClose(PilOwner->ProviderFile); trace_val("zap_pre_attempt_close_provider", status, 0);
        if (!NT_SUCCESS(status)) { PilOwner->Uncertain = TRUE; return; }
        PilOwner->ProviderFile = NULL;
    }
    ExFreePoolWithTag(PilOwner, 'az2Q');
    PilOwner = NULL;
}

static NTSTATUS pil_claim_authorization(VOID)
{
    UNICODE_STRING path;
    OBJECT_ATTRIBUTES attributes;
    LARGE_INTEGER offset;
    NTSTATUS status;
    {   /* early start: once-per-boot claim = volatile registry key (q2q_wddm_early_edits) */
    HANDLE key = NULL;
    ULONG disposition = 0;
    UNICODE_STRING value = RTL_CONSTANT_STRING(L"Approval");
    UNREFERENCED_PARAMETER(offset);
    RtlInitUnicodeString(&path, L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\Q2qA660Pnp\\Q2qZapClaim");
    InitializeObjectAttributes(&attributes, &path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    status = ZwCreateKey(&key, KEY_SET_VALUE, &attributes, 0, NULL, REG_OPTION_VOLATILE, &disposition);
    trace_val("zap_fresh_authorization_claim_create", status, disposition);
    if (!NT_SUCCESS(status)) return status;
    if (disposition != REG_CREATED_NEW_KEY) { ZwClose(key); return STATUS_OBJECT_NAME_COLLISION; }
    RtlCopyMemory(PilOwner->ClaimBytes, Q2Q_PIL_APPROVAL_BYTES, sizeof(PilOwner->ClaimBytes));
    status = ZwSetValueKey(key, &value, 0, REG_BINARY, PilOwner->ClaimBytes, sizeof(PilOwner->ClaimBytes));
    trace_val("zap_fresh_authorization_claim_write", status, sizeof(PilOwner->ClaimBytes));
    if (NT_SUCCESS(status)) status = ZwFlushKey(key);
    trace_val("zap_fresh_authorization_claim_flush", status, 0);
    ZwClose(key);
    return status;
    }
}

static NTSTATUS load_auth_zap_retained(VOID)
{
    NTSTATUS status, submitted;
    ULONG bytes;
    if (PilOwner || !query_live_gate() || !QuerySent) return STATUS_INVALID_DEVICE_STATE;
    PilOwner = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*PilOwner), 'az2Q');
    if (!PilOwner) return STATUS_INSUFFICIENT_RESOURCES;
    status = pil_hash_locked(q2q_port_provider(), 442592, Q2Q_PIL_PROVIDER_SHA, &PilOwner->ProviderFile);
    if (!PilOwner->ProviderFile && q2q_port_provider_retry(status))   /* wddm136port: build-time path absent -> the qcpil service ImagePath, once */
        status = pil_hash_locked(q2q_port_provider(), 442592, Q2Q_PIL_PROVIDER_SHA, &PilOwner->ProviderFile);
    trace_val("wddm136port_path_sources", STATUS_SUCCESS, Q2qPortFlags);
    trace_val("zap_original_provider_hash_verified", status, 442592);
    if (!NT_SUCCESS(status)) goto done;
    status = pil_hash_locked(q2q_port_firmware(), 14264, Q2Q_PIL_FIRMWARE_SHA, &PilOwner->FirmwareFile);
    trace_val("zap_measured_firmware_hash_verified", status, 19);
    if (!NT_SUCCESS(status)) goto done;
    status = pil_hash_locked(q2q_port_approval(), 40, Q2Q_PIL_APPROVAL_SHA, &PilOwner->ApprovalFile);
    trace_val("zap_current_authorization_file_verified", status, 40);
    if (!NT_SUCCESS(status)) goto done;
    status = pil_open(L"\\??\\PIL", FILE_READ_DATA | FILE_WRITE_DATA,
                      FILE_SHARE_READ | FILE_SHARE_WRITE, &PilOwner->PilFile);
    trace_val("zap_original_pil_open", status, 0);
    if (!NT_SUCCESS(status)) goto done;
    status = pil_validate_open_target();
    trace_val("zap_original_pil_loaded_code_verified", status, 0);
    if (!NT_SUCCESS(status)) goto done;
    PilOwner->Request.Subsystem = PilGfxSuc;
    PilOwner->Request.PasId = 13;
    bytes = q2q_port_bytes(q2q_port_firmware());   /* wddm136port: same count as sizeof(Q2Q_PIL_FIRMWARE_NT) for the default */
    if (bytes > sizeof(PilOwner->Request.Path)) { status = STATUS_NAME_TOO_LONG; goto done; }
    RtlCopyMemory(PilOwner->Request.Path, q2q_port_firmware(), bytes);
    if (!query_live_gate()) { status = STATUS_DEVICE_NOT_READY; goto done; }
    status = pil_claim_authorization();
    if (!NT_SUCCESS(status)) goto done;
    trace_val("zap_native_load_auth_attempted_pas", STATUS_SUCCESS, 13);
    PilOwner->Attempted = TRUE;
    PilOwner->Iosb.Status = STATUS_PENDING;
    submitted = ZwDeviceIoControlFile(PilOwner->PilFile, NULL, NULL, NULL, &PilOwner->Iosb,
        0x9c41241c, &PilOwner->Request, sizeof(PilOwner->Request), &PilOwner->Output, sizeof(PilOwner->Output));
    trace_val("zap_native_load_auth_submitted", submitted, 0);
    status = pil_complete(PilOwner->PilFile, submitted);
    trace_val("zap_native_load_auth_completed", status, PilOwner->Iosb.Information);
    trace_val("zap_native_load_auth_output_opaque", status, PilOwner->Output);
    if (NT_SUCCESS(status) && (status != STATUS_SUCCESS || PilOwner->Iosb.Information != 8 || !PilOwner->Output))
        status = STATUS_DEVICE_PROTOCOL_ERROR;
    trace_val("zap_native_handles_retained_until_reboot", status, 1);
done:
    pil_close_pre_attempt();
    return status;
}
