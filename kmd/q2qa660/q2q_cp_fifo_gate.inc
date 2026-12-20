/* SPDX-License-Identifier: GPL-2.0-only
 * Stage four source-derived CP FIFO writes; require exact readbacks with SQE
 * enabled, within the original deadline and BEFORE publishing any WPTR.
 */
static const ULONG CpFifoExpected[4][2]={
    {0x8c2,0x02000140},{0x8c1,0x8040362c},{0xb34,32},{0x8c3,128}
};

static NTSTATUS cp_stage_setup(ULONG index,ULONG value)
{
    ULONG i;
    for (i=0;i<4;++i) if (CpFifoExpected[i][0]==index) {
        if (value!=CpFifoExpected[i][1]) return STATUS_DEVICE_PROTOCOL_ERROR;
        if (!gpu_gx_live_gate()) return STATUS_DEVICE_NOT_READY;
        WRITE_REGISTER_ULONG((volatile ULONG *)(RunGfx+index*4),value);
        _DataSynchronizationBarrier();
        /* Issued is deliberately NOT qualified; the exact comparison follows
         * SQE unhalt while WPTR is still zero. No command may bypass it. */
        return gpu_gx_live_gate()?STATUS_SUCCESS:STATUS_DEVICE_NOT_READY;
    }
    return cp_write_checked(index,value);
}

static NTSTATUS cp_qualify_fifo(ULONGLONG start,ULONG *probes,ULONGLONG *elapsed,ULONG values[4])
{
    ULONGLONG now;
    ULONG j;
    BOOLEAN match;
    NTSTATUS status;
    while (*probes<101) {
        ++*probes;
        now=now_us(NULL);
        if (now<start) return STATUS_DEVICE_PROTOCOL_ERROR;
        *elapsed=now-start;
        if (*elapsed>=100000U) return STATUS_IO_TIMEOUT;
        match=TRUE;
        for (j=0;j<4;++j) {
            status=cp_read(CpFifoExpected[j][0],&values[j]);
            if (!NT_SUCCESS(status)) return status;
            if (values[j]!=CpFifoExpected[j][1]) match=FALSE;
        }
        now=now_us(NULL);
        if (now<start) return STATUS_DEVICE_PROTOCOL_ERROR;
        *elapsed=now-start;
        if (*elapsed>=100000U) return STATUS_IO_TIMEOUT;
        if (match) return STATUS_SUCCESS;
        if (delay_one_ms(NULL)!=0) return STATUS_DEVICE_NOT_READY;
    }
    return STATUS_DEVICE_NOT_READY;
}

static NTSTATUS cp_report_fifo(NTSTATUS qualified,ULONG probes,ULONGLONG elapsed,ULONG values[4])
{
    static const char *names[4]={"cp_fifo_roq2_post_sqe_raw","cp_fifo_roq1_post_sqe_raw",
        "cp_fifo_lpac_post_sqe_raw","cp_fifo_pool_post_sqe_raw"};
    ULONG j;
    NTSTATUS logged=trace_val("cp_fifo_qualification_result",qualified,probes);
    for (j=0;j<4 && NT_SUCCESS(logged);++j) logged=trace_val(names[j],qualified,values[j]);
    if (NT_SUCCESS(logged)) logged=trace_val("cp_fifo_qualification_elapsed_us",qualified,elapsed);
    return logged;
}
