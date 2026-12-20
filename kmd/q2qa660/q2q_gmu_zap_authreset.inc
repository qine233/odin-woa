/* SPDX-License-Identifier: GPL-2.0-only
 * Original IOCTL_PIL_TZ_AUTH_IMAGE_AND_RESET (0x9c412410) on the retained PIL handle,
 * after the original IOCTL_PIL_TZ_LOAD_IMAGE (0x9c41241c) succeeded on that same handle.
 * The original qcdxkm8350 issues both, in this order, with a 4-byte input and a 4-byte
 * output (RVA 33f39c..33f428); the original qcpil turns this one into the TrustedRuntime
 * request for SCM 0x02000205 (PAS auth-and-reset) with the PAS id of the loaded image.
 * One request, never repeated, never an unload; its buffer is resident until reboot.
 */
static ULONG *PilAuthResetWord;

static NTSTATUS zap_auth_and_reset_retained(VOID)
{
    NTSTATUS status, submitted;
    if (!PilOwner || !PilOwner->Attempted || PilOwner->Uncertain || !PilOwner->PilFile ||
        !PilOwner->Output || PilAuthResetWord || !query_live_gate())
        return STATUS_INVALID_DEVICE_STATE;
    PilAuthResetWord = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(ULONG), 'az2Q');
    if (!PilAuthResetWord) return STATUS_INSUFFICIENT_RESOURCES;
    *PilAuthResetWord = 0;
    trace_val("zap_native_auth_reset_attempted_ioctl", STATUS_SUCCESS, 0x9c412410U);
    PilOwner->Iosb.Status = STATUS_PENDING;
    PilOwner->Iosb.Information = 0;
    submitted = ZwDeviceIoControlFile(PilOwner->PilFile, NULL, NULL, NULL, &PilOwner->Iosb,
        0x9c412410U, PilAuthResetWord, sizeof(ULONG), PilAuthResetWord, sizeof(ULONG));
    trace_val("zap_native_auth_reset_submitted", submitted, 0);
    status = pil_complete(PilOwner->PilFile, submitted);
    trace_val("zap_native_auth_reset_completed", status, PilOwner->Iosb.Information);
    trace_val("zap_native_auth_reset_output_raw", status, *PilAuthResetWord);
    if (NT_SUCCESS(status) && status != STATUS_SUCCESS) status = STATUS_DEVICE_PROTOCOL_ERROR;
    return status;
}
