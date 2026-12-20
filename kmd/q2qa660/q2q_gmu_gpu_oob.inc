/* SPDX-License-Identifier: GPL-2.0-only
 * Fresh modern A660 GPU OOB ACK; keep request and backing held to reboot.
 * Only owned GMU CX/AO registers, no GX reads, IRQ unmask or GPU commands.
 */
static BOOLEAN GpuOobAttempted;

static NTSTATUS gpu_oob_keepalive(VOID)
{
    ULONGLONG start, now, elapsed;
    ULONG initial, irq, ao, power, i;
    NTSTATUS status;
    if (GpuOobAttempted || !postvoteSent || !postvote_live_gate())
        return STATUS_INVALID_DEVICE_STATE;
    initial = READ_REGISTER_ULONG((volatile ULONG *)(RunCont + 0x1e648));
    trace_val("gpu_oob_initial_irq_raw", STATUS_SUCCESS, initial);
    if (initial & 0x80000000U) return STATUS_DEVICE_PROTOCOL_ERROR;
    status = trace_val("gpu_oob_request_attempted", STATUS_SUCCESS, 0x40000000U);
    if (!NT_SUCCESS(status)) return status;
    GpuOobAttempted = TRUE;
    /* Once attempted there is no speculative request clear or backing free,
     * including timeout, fault and uncertain logging outcomes. */
    WRITE_REGISTER_ULONG((volatile ULONG *)(RunCont + 0x1e650), 0x40000000U);
    _DataSynchronizationBarrier();
    status = trace_val("gpu_oob_request_write_issued", STATUS_SUCCESS, 0x40000000U);
    if (!NT_SUCCESS(status)) return status;
    start = now_us(NULL);
    for (i = 0; i < 128; ++i) {
        if (!postvote_live_gate()) return STATUS_DEVICE_NOT_READY;
        now = now_us(NULL);
        if (now < start) {
            trace_val("gpu_oob_clock_backwards", STATUS_DEVICE_PROTOCOL_ERROR, i);
            return STATUS_DEVICE_PROTOCOL_ERROR;
        }
        elapsed = now - start;
        if (elapsed >= 100000U) {
            trace_val("gpu_oob_timeout_us", STATUS_IO_TIMEOUT, elapsed);
            return STATUS_IO_TIMEOUT;
        }
        irq = READ_REGISTER_ULONG((volatile ULONG *)(RunCont + 0x1e648));
        ao = READ_REGISTER_ULONG((volatile ULONG *)(RunCont + 0x2ec14));
        if ((irq & 0x8000U) || (ao & 0x29U)) {
            trace_val("gpu_oob_fault_irq_raw", STATUS_DEVICE_PROTOCOL_ERROR, irq);
            trace_val("gpu_oob_fault_ao_raw", STATUS_DEVICE_PROTOCOL_ERROR, ao);
            return STATUS_DEVICE_PROTOCOL_ERROR;
        }
        if (irq & 0x80000000U) {
            trace_val("gpu_oob_fresh_ack_raw", STATUS_SUCCESS, irq);
            trace_val("gpu_oob_elapsed_us", STATUS_SUCCESS, elapsed);
            /* Clear only the observed response, NOT the GPU request. */
            WRITE_REGISTER_ULONG((volatile ULONG *)(RunCont + 0x1e644), 0x80000000U);
            _DataSynchronizationBarrier();
            irq = READ_REGISTER_ULONG((volatile ULONG *)(RunCont + 0x1e648));
            trace_val("gpu_oob_ack_clear_readback", STATUS_SUCCESS, irq);
            if (irq & 0x80000000U) return STATUS_DEVICE_PROTOCOL_ERROR;
            if (!postvote_live_gate()) return STATUS_DEVICE_NOT_READY;
            power = READ_REGISTER_ULONG((volatile ULONG *)(RunCont + 0x1e340));
            trace_val("gpu_oob_held_power_status_raw", STATUS_SUCCESS, power);
            if (power & 0xc0U) return STATUS_DEVICE_NOT_READY;
            trace_val("gpu_oob_gx_on_with_request_held", STATUS_SUCCESS, 1);
            return STATUS_SUCCESS;
        }
        if (delay_one_ms(NULL) != 0) {
            trace_val("gpu_oob_delay_failed", STATUS_DEVICE_NOT_READY, i);
            return STATUS_DEVICE_NOT_READY;
        }
    }
    trace_val("gpu_oob_sample_budget_exhausted", STATUS_DEVICE_NOT_READY, i);
    return STATUS_DEVICE_NOT_READY;
}
