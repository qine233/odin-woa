/* SPDX-License-Identifier: GPL-2.0-only
 * wddm57: DSI0 command transfers to the inner panel from the miniport, FIFO mode of the DSI 2.5 controller as
 * dsi_ctrl_hw_cmn_kickoff_fifo_command / dsi_ctrl_copy_and_pad_cmd / reset_cmd_fifo / get_cmd_read_data of the q2q
 * kernel (techpack/display/msm/dsi). Registers (dsi_ctrl_reg.h): DSI_CTRL 0x004, COMMAND_MODE_DMA_CTRL 0x03c,
 * DMA_CMD_LENGTH 0x04c, ACK_ERR_STATUS 0x068, RDBK_DATA0..3 0x06c-0x078, TRIG_CTRL 0x084, CMD_MODE_DMA_SW_TRIGGER
 * 0x090, INT_CTRL 0x110 (bit 0 CMD_MODE_DMA_DONE status, write 1 to clear), TEST_PATTERN_GEN_CTRL 0x15c,
 * TEST_PATTERN_GEN_CMD_DMA_INIT_VAL 0x17c, RDBK_DATA_CTRL 0x1d0, TPG_DMA_FIFO_RESET 0x1ec.
 * Q2Q_DSI_CMD_MODE selects the trial: 1 = DCS reads only (0x0A power mode, 0x52 brightness, 0x54 control,
 * 0x0E signal mode), nothing written to the panel. Every transfer waits for DMA_DONE with a 50 ms bound; on a
 * timeout the FIFO is reset and the sequence stops. The results go to C:\q2q-session\dsi-cmd.csv.
 */
#ifndef Q2Q_DSI_CMD_MODE
#define Q2Q_DSI_CMD_MODE 1 /* bits: 1 DCS reads, 2 brightness write + readback, 4 120HS sequence, 8 INTF1 counter rates,
                             16 INTF1 autorefresh at every TE after the 120HS sequence */
#endif
#ifndef Q2Q_DSI_BRIGHTNESS
#define Q2Q_DSI_BRIGHTNESS 0x1ff
#endif
#define Q2Q_DSI_R(o) READ_REGISTER_ULONG((volatile ULONG *)(Q2qDsiCmdRegs + (o)))
#define Q2Q_DSI_W(o, v) WRITE_REGISTER_ULONG((volatile ULONG *)(Q2qDsiCmdRegs + (o)), (v))
static PUCHAR Q2qDsiCmdRegs;
static volatile ULONG Q2qDsiCmdMode = Q2Q_DSI_CMD_MODE; /* runtime copy: no constant conditions */
static CHAR Q2qDsiCmdText[16384];
static SIZE_T Q2qDsiCmdUsed;

static VOID q2q_dsi_cmd_note(const char *what, ULONG a, ULONG b, ULONG c, ULONG d)
{
    PCHAR end = NULL;
    size_t left = 0;
    if (NT_SUCCESS(RtlStringCbPrintfExA(Q2qDsiCmdText + Q2qDsiCmdUsed, sizeof(Q2qDsiCmdText) - Q2qDsiCmdUsed, &end,
            &left, 0, "%s,0x%08lx,0x%08lx,0x%08lx,0x%08lx\r\n", what, a, b, c, d)))
        Q2qDsiCmdUsed = (SIZE_T)(end - Q2qDsiCmdText);
}

static VOID q2q_dsi_fifo_reset(VOID)
{
    Q2Q_DSI_W(0x15c, 0);
    Q2Q_DSI_W(0x1ec, 1);
    KeStallExecutionProcessor(2);
    Q2Q_DSI_W(0x1ec, 0);
}

/* One packet: header bytes h0 (data type | VC), h1, h2 as mipi_dsi_packet; payload for long packets.
 * Returns the INT_CTRL value seen with DMA_DONE, or 0 on a timeout. */
static ULONG q2q_dsi_send(UCHAR h0, UCHAR h1, UCHAR h2, const UCHAR *payload, ULONG plen, BOOLEAN bta)
{
    UCHAR buf[64];
    ULONG len = 4 + plen, i, words, reg, waited;
    if (len > sizeof(buf)) return 0;
    RtlFillMemory(buf, sizeof(buf), 0xff);
    buf[0] = h1;
    buf[1] = h2;
    buf[2] = h0;
    buf[3] = 0x80; /* last command */
    if (plen) buf[3] |= 0x40;
    if (bta) buf[3] |= 0x20;
    for (i = 0; i < plen; ++i) buf[4 + i] = payload[i];
    len = (len + 3) & ~3U;
    words = len / 4;
    Q2Q_DSI_W(0x110, Q2Q_DSI_R(0x110) | 1U); /* clear a stale DMA_DONE */
    Q2Q_DSI_W(0x15c, (1U << 1) | (1U << 2) | (3U << 16));
    for (i = 0; i < words; ++i)
        Q2Q_DSI_W(0x17c, (ULONG)buf[i * 4] | ((ULONG)buf[i * 4 + 1] << 8) | ((ULONG)buf[i * 4 + 2] << 16) |
            ((ULONG)buf[i * 4 + 3] << 24));
    if (words & 1U) Q2Q_DSI_W(0x17c, 0);
    reg = Q2Q_DSI_R(0x03c);
    reg &= ~((1U << 31) | (1U << 30) | (1U << 26));
    reg |= 1U << 28; /* embedded mode, high speed, not broadcast */
    Q2Q_DSI_W(0x03c, reg);
    Q2Q_DSI_W(0x04c, len);
    _DataSynchronizationBarrier();
    Q2Q_DSI_W(0x090, 1);
    for (waited = 0; waited < 500; ++waited) {
        reg = Q2Q_DSI_R(0x110);
        if (reg & 1U) break;
        KeStallExecutionProcessor(100);
    }
    q2q_dsi_fifo_reset();
    if (!(reg & 1U)) return 0;
    Q2Q_DSI_W(0x110, reg | 1U);
    return reg | 0x80000000U;
}

/* DCS read of one register: max return packet size, then DCS read (0x06) with BTA. */
static VOID q2q_dsi_dcs_read(UCHAR dcs, ULONG size)
{
    ULONG done, ack, d0, d1, ctrl;
    done = q2q_dsi_send(0x37, (UCHAR)size, 0, NULL, 0, FALSE);
    if (!done) { q2q_dsi_cmd_note("max_return_timeout", dcs, 0, 0, 0); return; }
    Q2Q_DSI_W(0x1d0, 1); /* clear the readback buffer */
    Q2Q_DSI_W(0x1d0, 0);
    done = q2q_dsi_send(0x06, dcs, 0, NULL, 0, TRUE);
    KeStallExecutionProcessor(500);
    ack = Q2Q_DSI_R(0x068);
    d0 = Q2Q_DSI_R(0x06c);
    d1 = Q2Q_DSI_R(0x070);
    ctrl = Q2Q_DSI_R(0x1d0);
    q2q_dsi_cmd_note("dcs_read", dcs, done, ack, ctrl);
    q2q_dsi_cmd_note("dcs_read_data", dcs, d0, d1, Q2Q_DSI_R(0x07c));
}

/* Generic long write (data type 0x29, as the panel's samsung,*_tx_cmds), one packet. */
static ULONG q2q_dsi_write(const UCHAR *bytes, ULONG len)
{
    ULONG done = q2q_dsi_send(0x29, (UCHAR)(len & 0xff), (UCHAR)(len >> 8), bytes, len, FALSE);
    q2q_dsi_cmd_note("write", bytes[0], len, done, Q2Q_DSI_R(0x068));
    return done;
}

/* wddm57: rate of the counters of INTF1 (0x0AE36000; the wddm56 probe saw 0x0ac count frames, PP0 stays 0): every
 * dword read twice 200 ms apart; changed ones are recorded with the measured interval in us. */
static VOID q2q_dsi_pp_rate(const char *when)
{
    PHYSICAL_ADDRESS pa;
    volatile ULONG *pp;
    ULONG first[0x2c4 / 4], i;
    LARGE_INTEGER f, t0, t1, delay;
    pa.QuadPart = 0x0AE36000LL;
    pp = MmMapIoSpaceEx(pa, 0x2c4, PAGE_READWRITE | PAGE_NOCACHE);
    if (!pp) return;
    t0 = KeQueryPerformanceCounter(&f);
    for (i = 0; i < 0x2c4 / 4; ++i) first[i] = READ_REGISTER_ULONG(pp + i);
    delay.QuadPart = -2000000LL;
    KeDelayExecutionThread(KernelMode, FALSE, &delay);
    t1 = KeQueryPerformanceCounter(NULL);
    for (i = 0; i < 0x2c4 / 4; ++i) {
        ULONG second = READ_REGISTER_ULONG(pp + i);
        if (second != first[i]) q2q_dsi_cmd_note(when, i * 4, first[i], second, (ULONG)((t1.QuadPart - t0.QuadPart) * 1000000 / f.QuadPart));
    }
    MmUnmapIoSpace((PVOID)pp, 0x2c4);
}

/* wddm58: INTF1 tear-check autorefresh (INTF_TEAR_AUTOREFRESH_CONFIG 0x2b4 of sde_hw_intf.c: BIT(31) enable | frame
 * count). wddm56/57 measured 0x80000002 from the bootloader: one MDP frame every 2 TE pulses of a 120 Hz tear check
 * (SYNC_CONFIG_VSYNC 0x0018005a), i.e. ~60 frames/s on INTF1. A count of 1 pushes a frame at every TE. */
static VOID q2q_intf1_autorefresh(ULONG frames)
{
    PHYSICAL_ADDRESS pa;
    volatile ULONG *intf;
    ULONG before, after;
    pa.QuadPart = 0x0AE36000LL;
    intf = MmMapIoSpaceEx(pa, 0x2c4, PAGE_READWRITE | PAGE_NOCACHE);
    if (!intf) return;
    before = READ_REGISTER_ULONG(intf + 0x2b4 / 4);
    if ((before & 0x80000000U) && frames >= 1 && frames <= 0xffff)
        WRITE_REGISTER_ULONG(intf + 0x2b4 / 4, 0x80000000U | frames);
    _DataSynchronizationBarrier();
    after = READ_REGISTER_ULONG(intf + 0x2b4 / 4);
    MmUnmapIoSpace((PVOID)intf, 0x2c4);
    q2q_dsi_cmd_note("intf1_autorefresh_before_after", before, after, frames, 0);
}

static VOID q2q_dsi_cmd_trial(VOID)
{
    PHYSICAL_ADDRESS pa;
    if (KeGetCurrentIrql() != PASSIVE_LEVEL) return;
    pa.QuadPart = 0x0AE94000LL;
    Q2qDsiCmdRegs = MmMapIoSpaceEx(pa, 0x400, PAGE_READWRITE | PAGE_NOCACHE);
    if (!Q2qDsiCmdRegs) return;
    q2q_dsi_cmd_note("before_ctrl_status_dma_trig", Q2Q_DSI_R(0x004), Q2Q_DSI_R(0x008), Q2Q_DSI_R(0x03c), Q2Q_DSI_R(0x084));
    q2q_dsi_cmd_note("before_int_ack_tpg_mdp", Q2Q_DSI_R(0x110), Q2Q_DSI_R(0x068), Q2Q_DSI_R(0x15c), Q2Q_DSI_R(0x040));
    if ((Q2qDsiCmdMode & 8) && Q2qDsiCmdRegs) q2q_dsi_pp_rate("intf1_changed_before");
    if ((Q2qDsiCmdMode & 1) && (Q2Q_DSI_R(0x004) & 1U)) {
        q2q_dsi_dcs_read(0x0a, 1);
        q2q_dsi_dcs_read(0x52, 2);
        q2q_dsi_dcs_read(0x54, 1);
        q2q_dsi_dcs_read(0x0e, 1);
    }
    if ((Q2qDsiCmdMode & 1) && (Q2Q_DSI_R(0x004) & 1U)) {
        q2q_dsi_dcs_read(0xda, 1);
        q2q_dsi_dcs_read(0xdb, 1);
        q2q_dsi_dcs_read(0xdc, 1);
    }
    if ((Q2qDsiCmdMode & 4) && (Q2Q_DSI_R(0x004) & 1U)) {
        /* 120HS of the S6E3XA2_AMF755ZE01 ss_vrr (panel revision 2 = 'C'), LFD 10-120 Hz (min_div 12, max_div 1) as
         * TWRP leaves it: samsung,vrr_tx_cmds_revA of the q2q DTBO with AOR_120HZ, BD 06h = 00 0B 14 00 01,
         * VFP_120HZ (F2 06h = 00 C8), FREQ 60 08 00, TE_FRAME_SEL off (B9 01 00); level-1 key around it. */
        static const UCHAR c00[] = { 0xf0, 0x5a, 0x5a };
        static const UCHAR c01[] = { 0xb0, 0x00, 0xae, 0x68 };
        static const UCHAR c02[] = { 0x68, 0x01, 0x30, 0x01, 0x30, 0x01, 0x30 };
        static const UCHAR c03[] = { 0xb0, 0x00, 0x3a, 0xf2 };
        static const UCHAR c04[] = { 0xf2, 0x00 };
        static const UCHAR c05[] = { 0xb0, 0x00, 0x06, 0xbd };
        static const UCHAR c06[] = { 0xbd, 0x00, 0x0b, 0x14, 0x00, 0x01 };
        static const UCHAR c07[] = { 0xbd, 0x01 };
        static const UCHAR c08[] = { 0xb0, 0x00, 0x15, 0xbd };
        static const UCHAR c09[] = { 0xbd, 0x40 };
        static const UCHAR c10[] = { 0xb0, 0x00, 0x06, 0xf2 };
        static const UCHAR c11[] = { 0xf2, 0x00, 0xc8 };
        static const UCHAR c12[] = { 0xb0, 0x00, 0x0d, 0xf2 };
        static const UCHAR c13[] = { 0xf2, 0x00, 0x00 };
        static const UCHAR c14[] = { 0x60, 0x08, 0x00 };
        static const UCHAR c15[] = { 0xb0, 0x00, 0x37, 0x68 };
        static const UCHAR c16[] = { 0x68, 0x00, 0x00, 0x00, 0x11 };
        static const UCHAR c17[] = { 0xb9, 0x01, 0x00 };
        static const UCHAR c18[] = { 0xb0, 0x03, 0xda, 0x67 };
        static const UCHAR c19[] = { 0x67, 0x00 };
        static const UCHAR c20[] = { 0xf7, 0x0f };
        static const UCHAR c21[] = { 0xf0, 0xa5, 0xa5 };
        static const UCHAR *const seq[] = { c00, c01, c02, c03, c04, c05, c06, c07, c08, c09, c10, c11, c12, c13, c14,
                                            c15, c16, c17, c18, c19, c20 };
        static const ULONG len[] = { sizeof(c00), sizeof(c01), sizeof(c02), sizeof(c03), sizeof(c04), sizeof(c05),
            sizeof(c06), sizeof(c07), sizeof(c08), sizeof(c09), sizeof(c10), sizeof(c11), sizeof(c12), sizeof(c13),
            sizeof(c14), sizeof(c15), sizeof(c16), sizeof(c17), sizeof(c18), sizeof(c19), sizeof(c20) };
        ULONG k, sent = 0;
        for (k = 0; k < sizeof(len) / sizeof(len[0]); ++k) {
            if (!q2q_dsi_write(seq[k], len[k])) break;
            ++sent;
        }
        q2q_dsi_write(c21, sizeof(c21));
        q2q_dsi_cmd_note("vrr120_xa2_sent", sent, sizeof(len) / sizeof(len[0]), 0, 0);
        if ((Q2qDsiCmdMode & 16) && sent == sizeof(len) / sizeof(len[0])) q2q_intf1_autorefresh(1);
    }
    if ((Q2qDsiCmdMode & 2) && (Q2Q_DSI_R(0x004) & 1U)) {
        /* WRDISBV (11-bit on this S6E3XA2 panel, the bootloader leaves 0x07ff) through its gamma_mode2_normal set
         * of the q2q DTBO, level-1 key around it; value Q2Q_DSI_BRIGHTNESS, then read back with DCS 0x52. */
        static const UCHAR c00[] = { 0xf0, 0x5a, 0x5a };
        static const UCHAR c01[] = { 0xb0, 0x00, 0x0d, 0x66 };
        static const UCHAR c02[] = { 0x66, 0x60 };
        static const UCHAR c03[] = { 0x53, 0x28 };
        static const UCHAR c04[] = { 0xb0, 0x00, 0x09, 0xb1 };
        static const UCHAR c05[] = { 0xb1, 0x19 };
        static const UCHAR c06[] = { 0xb0, 0x00, 0x0e, 0x66 };
        static const UCHAR c07[] = { 0x66, 0x18 };
        UCHAR c08[3] = { 0x51, (UCHAR)((Q2Q_DSI_BRIGHTNESS >> 8) & 7), (UCHAR)(Q2Q_DSI_BRIGHTNESS & 0xff) };
        static const UCHAR c09[] = { 0xf0, 0xa5, 0xa5 };
        ULONG sent = 0;
        if (q2q_dsi_write(c00, sizeof(c00))) ++sent;
        if (sent == 1 && q2q_dsi_write(c01, sizeof(c01))) ++sent;
        if (sent == 2 && q2q_dsi_write(c02, sizeof(c02))) ++sent;
        if (sent == 3 && q2q_dsi_write(c03, sizeof(c03))) ++sent;
        if (sent == 4 && q2q_dsi_write(c04, sizeof(c04))) ++sent;
        if (sent == 5 && q2q_dsi_write(c05, sizeof(c05))) ++sent;
        if (sent == 6 && q2q_dsi_write(c06, sizeof(c06))) ++sent;
        if (sent == 7 && q2q_dsi_write(c07, sizeof(c07))) ++sent;
        if (sent == 8 && q2q_dsi_write(c08, sizeof(c08))) ++sent;
        q2q_dsi_write(c09, sizeof(c09));
        q2q_dsi_cmd_note("brightness_xa2_sent", Q2Q_DSI_BRIGHTNESS, sent, 0, 0);
        q2q_dsi_dcs_read(0x52, 2);
    }
    if ((Q2qDsiCmdMode & 8) && Q2qDsiCmdRegs) q2q_dsi_pp_rate("intf1_changed_after");
    q2q_dsi_cmd_note("after_ctrl_status_dma_trig", Q2Q_DSI_R(0x004), Q2Q_DSI_R(0x008), Q2Q_DSI_R(0x03c), Q2Q_DSI_R(0x084));
    q2q_dsi_cmd_note("after_int_ack_tpg_mdp", Q2Q_DSI_R(0x110), Q2Q_DSI_R(0x068), Q2Q_DSI_R(0x15c), Q2Q_DSI_R(0x040));
    MmUnmapIoSpace(Q2qDsiCmdRegs, 0x400);
    Q2qDsiCmdRegs = NULL;
    {
        UNICODE_STRING name;
        OBJECT_ATTRIBUTES attributes;
        IO_STATUS_BLOCK iosb;
        HANDLE file = NULL;
        NTSTATUS status;
        RtlInitUnicodeString(&name, L"\\??\\C:\\q2q-session\\dsi-cmd.csv");
        InitializeObjectAttributes(&attributes, &name, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, NULL, NULL);
        status = ZwCreateFile(&file, GENERIC_WRITE | SYNCHRONIZE, &attributes, &iosb, NULL, FILE_ATTRIBUTE_NORMAL, 0,
            FILE_OVERWRITE_IF, FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE, NULL, 0);
        if (NT_SUCCESS(status)) {
            status = ZwWriteFile(file, NULL, NULL, NULL, &iosb, Q2qDsiCmdText, (ULONG)Q2qDsiCmdUsed, NULL, NULL);
            if (NT_SUCCESS(status)) status = ZwFlushBuffersFile(file, &iosb);
            ZwClose(file);
        }
        q2q_wddm_event("wddm57_dsi_cmd_file_written", status, Q2qDsiCmdUsed);
    }
}
