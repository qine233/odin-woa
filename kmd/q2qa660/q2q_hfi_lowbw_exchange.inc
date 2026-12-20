static BOOLEAN lowbwSent;
static BOOLEAN lowbw_live_gate(VOID)
{
    ULONG count = 0;
    return QueryPreZero && RunBackingPinned && RunReleased && live_power() &&
        LoadedCoreVersion == 0x30010008U && LoadedHfiVersion == 0x20010000U &&
        NT_SUCCESS(Q2qGmuMemoryPowerCheck(MemoryOwner, &count)) &&
        NT_SUCCESS(Q2qGmuMemoryAssociationCheck(MemoryOwner)) &&
        (READ_REGISTER_ULONG((volatile ULONG *)(RunCont + 0x1e070)) & 0x1ffU) == 0x100U &&
        READ_REGISTER_ULONG((volatile ULONG *)(RunCont + 0x1e64c)) == 0xffffffffU &&
        READ_REGISTER_ULONG((volatile ULONG *)(RunCont + 0x2ec18)) == 0x3fU;
}

static NTSTATUS hfi_lowbw_exchange(VOID)
{
    PVOID cpu = NULL;
    ULONGLONG iova = 0, start, now, elapsed = 0;
    SIZE_T bytes = 0;
    volatile ULONG *table, *command, *message, *cmd_header, *msg_header;
    ULONG i, q, init, ready, read = 0, write = 0, cmd_read = 0;
    ULONG words = 0, consumed, ao = 0, irq = 0;
    uint32_t header = 0, packet[19] = {0}, error = 0;
    static const ULONG types[3] = {0xa00, 0xa01, 0x2802};
    NTSTATUS status;
    int decoded;
    if (lowbwSent || !lowbw_live_gate()) return STATUS_INVALID_DEVICE_STATE;
    ready = READ_REGISTER_ULONG((volatile ULONG *)(RunCont + 0x1e600));
    init = READ_REGISTER_ULONG((volatile ULONG *)(RunCont + 0x1e618));
    trace_val("hfi_lowbw_post_fw_status_raw", STATUS_SUCCESS, ready);
    trace_val("hfi_lowbw_post_fw_init_raw", STATUS_SUCCESS, init);
    if (!(ready & 1U) || init > 1U) return STATUS_DEVICE_NOT_READY;
    trace_val("hfi_lowbw_fresh_auto_ready_observed", STATUS_SUCCESS, 1);
    status = Q2qGmuMemoryView(MemoryOwner, 6, &cpu, &iova, &bytes);
    trace_val("hfi_lowbw_owned_view", status, bytes);
    if (!NT_SUCCESS(status)) return status;
    if (!cpu || ((ULONG_PTR)cpu & 3U) || bytes != 16384 ||
        iova != HfiPlan.hfi_address || HfiPlan.profile != Q2Q_HFI_MEMORY_SAMSUNG_V2 ||
        HfiPlan.table_bytes != 840 || HfiPlan.queues_offset != 848)
        return STATUS_DEVICE_PROTOCOL_ERROR;
    table = cpu;
    if (table[0] != 0 || table[1] != 210 || table[2] != 6 || table[3] != 12 ||
        table[4] != 3 || table[5] != 3) return STATUS_DEVICE_PROTOCOL_ERROR;
    for (q = 0; q < 3; ++q) {
        volatile ULONG *qh = table + 6 + 12 * q;
        if (qh[0] != 1 || qh[1] != (ULONG)iova + 848 + q * 4096 ||
            qh[2] != types[q] || qh[3] != 1024 || qh[4] != 0 ||
            qh[10] >= 1024 || qh[11] >= 1024 || ((qh[10] | qh[11]) & 3U))
            return STATUS_DEVICE_PROTOCOL_ERROR;
    }
    cmd_header = table + 6;
    msg_header = table + 18;
    command = table + 848 / 4;
    message = command + 1024;
    trace_val("hfi_lowbw_initial_cmd_read", STATUS_SUCCESS, cmd_header[10]);
    trace_val("hfi_lowbw_initial_cmd_write", STATUS_SUCCESS, cmd_header[11]);
    trace_val("hfi_lowbw_initial_msg_read", STATUS_SUCCESS, msg_header[10]);
    trace_val("hfi_lowbw_initial_msg_write", STATUS_SUCCESS, msg_header[11]);
    if (msg_header[10] != msg_header[11])
        for (q = 0; q < 4; ++q)
            trace_val("hfi_lowbw_preexisting_message_prefix", STATUS_SUCCESS,
                      message[(msg_header[10] + q) & 1023U]);
    if (cmd_header[10] != 236 || cmd_header[11] != 236 || msg_header[10] != 24 || msg_header[11] != 24)
        return STATUS_DEVICE_PROTOCOL_ERROR;
    if (q2q_hfi_header(30, 4, 0, 7, &header) != Q2Q_HFI_OK) return STATUS_DEVICE_PROTOCOL_ERROR;
    if (!lowbw_live_gate()) return STATUS_DEVICE_NOT_READY;
    if (init != 1) return STATUS_DEVICE_NOT_READY;
    trace_val("hfi_lowbw_submission_attempted", STATUS_SUCCESS, header);
    lowbwSent = TRUE;
    start = now_us(NULL);
    command[236] = header; command[237] = 0x1U;
    command[238] = 0xffU; command[239] = 0x2U;
    _DataSynchronizationBarrier();
    cmd_header[11] = 240;
    _DataSynchronizationBarrier();
    WRITE_REGISTER_ULONG((volatile ULONG *)(RunCont + 0x1e650), 1);
    _DataSynchronizationBarrier();
    for (i = 0; i < 128; ++i) {
        if (!lowbw_live_gate()) {
            trace_val("hfi_lowbw_poll_gate_rejected", STATUS_DEVICE_NOT_READY, i);
            return STATUS_DEVICE_NOT_READY;
        }
        now = now_us(NULL);
        if (now < start) {
            trace_val("hfi_lowbw_clock_backwards", STATUS_DEVICE_PROTOCOL_ERROR, i);
            return STATUS_DEVICE_PROTOCOL_ERROR;
        }
        elapsed = now - start;
        if (elapsed >= 100000U) {
            trace_val("hfi_lowbw_timeout_us", STATUS_IO_TIMEOUT, elapsed);
            break;
        }
        ao = READ_REGISTER_ULONG((volatile ULONG *)(RunCont + 0x2ec14));
        irq = READ_REGISTER_ULONG((volatile ULONG *)(RunCont + 0x1e648));
        if ((ao & 0x29U) || (irq & 0x8000U)) {
            trace_val("hfi_lowbw_ao_fault_raw", STATUS_DEVICE_PROTOCOL_ERROR, ao);
            trace_val("hfi_lowbw_gmu_fault_raw", STATUS_DEVICE_PROTOCOL_ERROR, irq);
            return STATUS_DEVICE_PROTOCOL_ERROR;
        }
        cmd_read = cmd_header[10]; read = msg_header[10]; write = msg_header[11];
        _DataSynchronizationBarrier();
        if (cmd_read < 236 || cmd_read > 240 || (cmd_read & 3U) || read != 24 || write >= 1024 || (write & 3U) || cmd_header[11] != 240)
            return STATUS_DEVICE_PROTOCOL_ERROR;
        if (write != 24 && cmd_read == 240) {
            words = (message[read] >> 8) & 255U;
            consumed = (words + 3U) & ~3U;
            if (!words || words > 19 || consumed > ((write - read) & 1023U)) {
                trace_val("hfi_lowbw_invalid_response_header", STATUS_DEVICE_PROTOCOL_ERROR, message[read]);
                trace_val("hfi_lowbw_invalid_response_available", STATUS_DEVICE_PROTOCOL_ERROR, write);
                return STATUS_DEVICE_PROTOCOL_ERROR;
            }
            for (q = 0; q < words; ++q) packet[q] = message[(read + q) & 1023U];
            decoded = q2q_hfi_v2_response(packet, words, header, &error);
            for (q = 0; q < words; ++q) trace_val("hfi_lowbw_response_dword", STATUS_SUCCESS, packet[q]);
            trace_val("hfi_lowbw_response_decode", STATUS_SUCCESS, (ULONGLONG)(LONG64)decoded);
            trace_val("hfi_lowbw_firmware_error", STATUS_SUCCESS, error);
            if (decoded != Q2Q_HFI_OK || words != 3)
                return STATUS_DEVICE_PROTOCOL_ERROR;
            msg_header[10] = (read + consumed) & 1023U;
            _DataSynchronizationBarrier();
            trace_val("hfi_lowbw_command_consumed", STATUS_SUCCESS, cmd_read);
            trace_val("hfi_lowbw_response_words", STATUS_SUCCESS, words);
            trace_val("hfi_lowbw_registered_opcode", STATUS_SUCCESS, 30);
            trace_val("hfi_lowbw_elapsed_us", STATUS_SUCCESS, elapsed);
            trace_val("hfi_lowbw_gmu_pending_irq_raw", STATUS_SUCCESS, irq);
            trace_val("hfi_lowbw_fresh_roundtrip_verified", STATUS_SUCCESS, 1);
            return STATUS_SUCCESS;
        }
        if (delay_one_ms(NULL) != 0) {
            trace_val("hfi_lowbw_delay_failed", STATUS_DEVICE_NOT_READY, i);
            return STATUS_DEVICE_NOT_READY;
        }
    }
    trace_val("hfi_lowbw_terminal_cmd_read", STATUS_DEVICE_NOT_READY, cmd_read);
    trace_val("hfi_lowbw_terminal_msg_write", STATUS_DEVICE_NOT_READY, write);
    trace_val("hfi_lowbw_budget_or_timeout", STATUS_DEVICE_NOT_READY, i);
    return STATUS_DEVICE_NOT_READY;
}
