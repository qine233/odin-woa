/* SPDX-License-Identifier: GPL-2.0-only
 * q2q DP step S5 (2026-11-28): AUX channel bring-up and the DPCD / EDID read. DESIGN SKELETON: not included by any build, nothing
 * calls it, never run. Needs q2q_wddm_dp_regs_dpx.inc and q2q_wddm_dp_clk_dpx.inc.
 *
 * Transcribed from the phone's kernel, same order and values:
 *   dp_power_init                  dp_power.c            regulators, aux-en / aux-sel GPIO, core clocks
 *   dp_catalog_ctrl_usb_reset      dp_catalog.c          USB3_DP_COM: DP-only PHY mode, orientation
 *   dp_catalog_ctrl_phy_reset      dp_catalog.c          DP_PHY_CTRL 0x5 -> 0x0
 *   dp_catalog_aux_setup_v420      dp_catalog_v420.c:168 DP_PHY_PD_CTL 0x67, BIAS_EN_CLKBUFLR_EN 0x17, AUX_CFG0..9, AUX int mask 0x1F
 *   dp_catalog_aux_reset / _enable dp_catalog.c          DP_AUX_CTRL bit 1 pulse, bit 0, TIMEOUT_COUNT / AUX_LIMITS 0xffff
 *   dp_aux_write / dp_aux_cmd_fifo_rx  dp_aux.c:118-237  the FIFO protocol
 * Differences from Linux, all deliberate: no interrupt (DP_INTR_STATUS is polled and acked, the mask bits stay 0), one transaction
 * at a time, no retry tuning of AUX_CFG1, no MST sideband.
 *
 * Preconditions checked by the caller before q2q_dpx_aux_on(), in this order, each proven in the same boot:
 *   1. alt mode configured with pin C or E and HPD_State = 1 (q2qbatt AltState 8, AltHpd 1) and the orientation (CCPinStat).
 *   2. L1 912 mV READY, L6 1.2 V READY (PMIC probe); L2 3.07 V (AUX pull-up, already on in l1p1).
 *   3. q2q_dpx_clk_snapshot() == TRUE and q2q_dpx_first_qmp_read() == TRUE (PHY blocks out of reset, aux clocks running).
 *   4. q2q_dpx_aux_clk(TRUE) == TRUE.
 * USB data: the DWC3 runs UTMI-only (SSDT Q2QUSBH, no pipe clock), so putting the combo PHY in DP-only mode takes nothing from it.
 */
#ifndef Q2Q_DPX_AUX
#define Q2Q_DPX_AUX

typedef struct _Q2Q_DPX_AUX_CTX {
    volatile ULONG *Ahb, *Aux, *Phy, *Pll, *Com, *Refgen, *GpioSel, *GpioEn;
    ULONG SavedSelCtl, SavedSelIo, SavedEnCtl, SavedEnIo, SavedRefgenBg, SavedRefgenBias;
    ULONG LastIsr, Errors;
    BOOLEAN On;
} Q2Q_DPX_AUX_CTX;

static VOID q2q_dpx_sleep_us(ULONG us)
{
    LARGE_INTEGER wait;
    wait.QuadPart = -(LONGLONG)us * 10;
    KeDelayExecutionThread(KernelMode, FALSE, &wait);
}

static VOID q2q_dpx_aux_unmap(Q2Q_DPX_AUX_CTX *a)
{
    if (a->Ahb) MmUnmapIoSpace((PVOID)a->Ahb, 0x100);
    if (a->Aux) MmUnmapIoSpace((PVOID)a->Aux, 0x100);
    if (a->Phy) MmUnmapIoSpace((PVOID)a->Phy, 0x100);
    if (a->Pll) MmUnmapIoSpace((PVOID)a->Pll, 0x200);
    if (a->Com) MmUnmapIoSpace((PVOID)a->Com, 0x20);
    if (a->Refgen) MmUnmapIoSpace((PVOID)a->Refgen, 0x84);
    if (a->GpioSel) MmUnmapIoSpace((PVOID)a->GpioSel, 8);
    if (a->GpioEn) MmUnmapIoSpace((PVOID)a->GpioEn, 8);
    RtlZeroMemory(a, sizeof(*a));
}

/* TLMM pin as a GPIO output at the given level: function 0 (mux bits 5:2), OE bit 9; level in IO bit 1 written first. */
static VOID q2q_dpx_gpio_out(volatile ULONG *pin, ULONG level)
{
    ULONG ctl = READ_REGISTER_ULONG(pin);
    WRITE_REGISTER_ULONG(pin + 1, level ? 2U : 0U);
    WRITE_REGISTER_ULONG(pin, (ctl & ~0x3CU) | 0x200U);
}

/* PASSIVE_LEVEL. flip = FALSE for CC1, TRUE for CC2. Preconditions 1-4 above are the caller's. */
static BOOLEAN q2q_dpx_aux_on(Q2Q_DPX_AUX_CTX *a, BOOLEAN flip)
{
    ULONG v, i;
    RtlZeroMemory(a, sizeof(*a));
    a->Ahb = q2q_dpx_map(Q2Q_DPX_DP_AHB, 0x100);
    a->Aux = q2q_dpx_map(Q2Q_DPX_DP_AUX, 0x100);
    a->Phy = q2q_dpx_map(Q2Q_DPX_DP_PHY, 0x100);
    a->Pll = q2q_dpx_map(Q2Q_DPX_DP_PLL, 0x200);
    a->Com = q2q_dpx_map(Q2Q_DPX_USB3_DP_COM, 0x20);
    a->Refgen = q2q_dpx_map(Q2Q_DPX_REFGEN, 0x84);
    a->GpioSel = q2q_dpx_map(Q2Q_DPX_TLMM + 0x1000ULL * Q2Q_DPX_GPIO_AUX_SEL, 8);
    a->GpioEn = q2q_dpx_map(Q2Q_DPX_TLMM + 0x1000ULL * Q2Q_DPX_GPIO_AUX_EN, 8);
    if (!a->Ahb || !a->Aux || !a->Phy || !a->Pll || !a->Com || !a->Refgen || !a->GpioSel || !a->GpioEn) { q2q_dpx_aux_unmap(a); return FALSE; }
    /* refgen regulator (core-supply "refgen"): refgen.c enable = BG_CTRL bits 2:1 = 6, then BIAS_EN = 7 */
    a->SavedRefgenBg = Q2Q_DPX_RD(a->Refgen, Q2Q_DPX_REFGEN_BG_CTRL);
    a->SavedRefgenBias = Q2Q_DPX_RD(a->Refgen, Q2Q_DPX_REFGEN_BIAS_EN);
    Q2Q_DPX_WR(a->Refgen, Q2Q_DPX_REFGEN_BG_CTRL, (a->SavedRefgenBg & ~0x6U) | 0x6U);
    Q2Q_DPX_WR(a->Refgen, Q2Q_DPX_REFGEN_BIAS_EN, 0x7U);
    /* AUX switch (secdp_power_set_gpio): aux-sel = flip, aux-en low = on */
    a->SavedSelCtl = READ_REGISTER_ULONG(a->GpioSel); a->SavedSelIo = READ_REGISTER_ULONG(a->GpioSel + 1);
    a->SavedEnCtl = READ_REGISTER_ULONG(a->GpioEn); a->SavedEnIo = READ_REGISTER_ULONG(a->GpioEn + 1);
    q2q_dpx_gpio_out(a->GpioSel, flip ? 1U : 0U);
    q2q_dpx_gpio_out(a->GpioEn, 0U);
    /* dp_catalog_ctrl_usb_reset: DP only, orientation */
    Q2Q_DPX_WR(a->Com, Q2Q_DPX_COM_RESET_OVRD_CTRL, 0x0A);
    Q2Q_DPX_WR(a->Com, Q2Q_DPX_COM_PHY_MODE_CTRL, 0x02);
    Q2Q_DPX_WR(a->Com, Q2Q_DPX_COM_SW_RESET, 0x01);
    Q2Q_DPX_WR(a->Com, Q2Q_DPX_COM_TYPEC_CTRL, flip ? 0x03 : 0x02);
    Q2Q_DPX_WR(a->Com, Q2Q_DPX_COM_SWI_CTRL, 0x00);
    Q2Q_DPX_WR(a->Com, Q2Q_DPX_COM_SW_RESET, 0x00);
    Q2Q_DPX_WR(a->Com, Q2Q_DPX_COM_POWER_DOWN_CTRL, 0x01);
    Q2Q_DPX_WR(a->Com, Q2Q_DPX_COM_RESET_OVRD_CTRL, 0x00);
    /* dp_catalog_ctrl_phy_reset */
    Q2Q_DPX_WR(a->Ahb, Q2Q_DPX_DP_PHY_CTRL, 0x5);
    q2q_dpx_sleep_us(1000);
    Q2Q_DPX_WR(a->Ahb, Q2Q_DPX_DP_PHY_CTRL, 0x0);
    /* dp_catalog_aux_setup_v420 */
    Q2Q_DPX_WR(a->Phy, Q2Q_DPX_PHY_PD_CTL, 0x67);
    Q2Q_DPX_WR(a->Pll, Q2Q_DPX_PLL_BIAS_EN_CLKBUFLR_EN, 0x17);
    for (i = 0; i < 10; ++i) Q2Q_DPX_WR(a->Phy, Q2Q_DPX_PHY_AUX_CFG0 + 4 * i, Q2qDpxAuxCfg[i]);
    Q2Q_DPX_WR(a->Phy, Q2Q_DPX_PHY_AUX_INT_MASK, 0x1F);
    /* dp_catalog_aux_reset, dp_catalog_aux_enable */
    v = Q2Q_DPX_RD(a->Aux, Q2Q_DPX_AUX_CTRL);
    Q2Q_DPX_WR(a->Aux, Q2Q_DPX_AUX_CTRL, v | 2U);
    q2q_dpx_sleep_us(1000);
    v &= ~2U;
    Q2Q_DPX_WR(a->Aux, Q2Q_DPX_AUX_CTRL, v);
    Q2Q_DPX_WR(a->Aux, Q2Q_DPX_AUX_CTRL, v | 1U);
    Q2Q_DPX_WR(a->Aux, Q2Q_DPX_AUX_TIMEOUT_COUNT, 0xFFFF);
    Q2Q_DPX_WR(a->Aux, Q2Q_DPX_AUX_LIMITS, 0xFFFF);
    a->On = TRUE;
    return TRUE;
}

/* PASSIVE_LEVEL. AUX off, switch off, pins and refgen as found. The PHY stays in DP-only mode until the cable goes (Linux: host_deinit). */
static VOID q2q_dpx_aux_off(Q2Q_DPX_AUX_CTX *a)
{
    if (!a->On) return;
    Q2Q_DPX_WR(a->Aux, Q2Q_DPX_AUX_CTRL, Q2Q_DPX_RD(a->Aux, Q2Q_DPX_AUX_CTRL) & ~1U);
    Q2Q_DPX_WR(a->Phy, Q2Q_DPX_PHY_AUX_INT_MASK, 0x00);
    q2q_dpx_gpio_out(a->GpioEn, 1U);                    /* secdp_power_unset_gpio: aux-en high, aux-sel low */
    q2q_dpx_gpio_out(a->GpioSel, 0U);
    WRITE_REGISTER_ULONG(a->GpioEn + 1, a->SavedEnIo); WRITE_REGISTER_ULONG(a->GpioEn, a->SavedEnCtl);
    WRITE_REGISTER_ULONG(a->GpioSel + 1, a->SavedSelIo); WRITE_REGISTER_ULONG(a->GpioSel, a->SavedSelCtl);
    Q2Q_DPX_WR(a->Refgen, Q2Q_DPX_REFGEN_BIAS_EN, a->SavedRefgenBias);
    Q2Q_DPX_WR(a->Refgen, Q2Q_DPX_REFGEN_BG_CTRL, a->SavedRefgenBg);
    q2q_dpx_aux_unmap(a);
}

/* One AUX transaction (dp_aux_write + polling instead of the ISR + dp_aux_cmd_fifo_rx).
 * native: DPCD address in addr; i2c: 7-bit device address in addr. Returns STATUS_SUCCESS, STATUS_IO_TIMEOUT or STATUS_IO_DEVICE_ERROR. */
static NTSTATUS q2q_dpx_aux_xfer(Q2Q_DPX_AUX_CTX *a, BOOLEAN native, BOOLEAN read, ULONG addr, PUCHAR buf, ULONG size)
{
    ULONG head[4], len, i, reg, isr = 0, waited;
    if (!a->On || size == 0 || size > 16) return STATUS_INVALID_PARAMETER;
    head[0] = ((addr >> 16) & 0xF) | (read ? 0x10U : 0U);
    head[1] = (addr >> 8) & 0xFF;
    head[2] = addr & 0xFF;
    head[3] = (size - 1) & 0xFF;
    len = read ? 4 : size + 4;
    for (i = 0; i < len; ++i) {
        reg = (((i < 4) ? head[i] : buf[i - 4]) << 8) & 0x0000FF00U;
        if (i == 0) reg |= 0x80000000U;                         /* DP_AUX_DATA_INDEX_WRITE */
        Q2Q_DPX_WR(a->Aux, Q2Q_DPX_AUX_DATA, reg);
    }
    Q2Q_DPX_WR(a->Aux, Q2Q_DPX_AUX_TRANS_CTRL, 0);              /* clear_trans(false) */
    (VOID)Q2Q_DPX_RD(a->Phy, Q2Q_DPX_PHY_AUX_INT_STATUS);       /* dp_catalog_aux_clear_hw_int_v420 */
    Q2Q_DPX_WR(a->Phy, Q2Q_DPX_PHY_AUX_INT_CLEAR, 0x1F);
    Q2Q_DPX_WR(a->Phy, Q2Q_DPX_PHY_AUX_INT_CLEAR, 0x9F);
    Q2Q_DPX_WR(a->Phy, Q2Q_DPX_PHY_AUX_INT_CLEAR, 0);
    reg = 0x200U;                                               /* go, one transaction */
    if (!native) reg |= 0x100U | 0x400U | (read ? 0U : 0x800U); /* i2c, no_send_addr; a write keeps the bus (no stop) */
    Q2Q_DPX_WR(a->Aux, Q2Q_DPX_AUX_TRANS_CTRL, reg);
    for (waited = 0; waited < 250; ++waited) {                  /* Linux waits HZ/4 for the ISR */
        q2q_dpx_sleep_us(1000);
        isr = Q2Q_DPX_RD(a->Ahb, Q2Q_DPX_DP_INTR_STATUS) & Q2Q_DPX_INTR_STATUS1_ALL;
        if (isr) break;
    }
    a->LastIsr = isr;
    if (!isr) { a->Errors++; return STATUS_IO_TIMEOUT; }
    Q2Q_DPX_WR(a->Ahb, Q2Q_DPX_DP_INTR_STATUS, isr << 1);       /* ack bits; no mask bit is set */
    if (!(isr & Q2Q_DPX_INTR_AUX_I2C_DONE) || (isr & (Q2Q_DPX_INTR_NACK_DEFER | Q2Q_DPX_INTR_AUX_ERROR)) ||
        (!native && (isr & (Q2Q_DPX_INTR_I2C_NACK | Q2Q_DPX_INTR_I2C_DEFER)))) {
        a->Errors++;
        return STATUS_IO_DEVICE_ERROR;
    }
    if (read) {
        Q2Q_DPX_WR(a->Aux, Q2Q_DPX_AUX_TRANS_CTRL, Q2Q_DPX_RD(a->Aux, Q2Q_DPX_AUX_TRANS_CTRL) & ~0x200U);   /* clear_trans(true) */
        Q2Q_DPX_WR(a->Aux, Q2Q_DPX_AUX_DATA, 0x80000001U);      /* INDEX_WRITE | read */
        (VOID)Q2Q_DPX_RD(a->Aux, Q2Q_DPX_AUX_DATA);             /* discard the first byte */
        for (i = 0; i < size; ++i) {
            reg = Q2Q_DPX_RD(a->Aux, Q2Q_DPX_AUX_DATA);
            buf[i] = (UCHAR)(reg >> 8);
            if (((reg >> 16) & 0xFF) != i) a->Errors++;          /* index mismatch, as the Linux warning */
        }
    }
    return STATUS_SUCCESS;
}

/* DPCD receiver capability field 0x00000..0x0000F (DPCD_REV, MAX_LINK_RATE, MAX_LANE_COUNT, ...). */
static NTSTATUS q2q_dpx_read_dpcd_caps(Q2Q_DPX_AUX_CTX *a, UCHAR caps[16])
{
    return q2q_dpx_aux_xfer(a, TRUE, TRUE, 0x00000, caps, 16);
}

/* EDID block 0 over I2C-over-AUX, device 0x50 (aux2, 2026-12-01): before EVERY 16-byte read the offset is written again (no stop),
 * as Linux dp_aux_transfer_helper does for each MOT read, so the sink's read pointer is right whatever it prefetched. Checks header and checksum. */
static NTSTATUS q2q_dpx_read_edid_block0(Q2Q_DPX_AUX_CTX *a, UCHAR edid[128])
{
    static const UCHAR header[8] = { 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00 };
    UCHAR offset = 0, sum = 0;
    ULONG i;
    NTSTATUS st = STATUS_SUCCESS;
    for (i = 0; NT_SUCCESS(st) && i < 128; i += 16) {
        offset = (UCHAR)i;
        st = q2q_dpx_aux_xfer(a, FALSE, FALSE, 0x50, &offset, 1);
        if (NT_SUCCESS(st)) st = q2q_dpx_aux_xfer(a, FALSE, TRUE, 0x50, edid + i, 16);
    }
    if (!NT_SUCCESS(st)) return st;
    for (i = 0; i < 128; ++i) sum = (UCHAR)(sum + edid[i]);
    if (RtlCompareMemory(edid, header, 8) != 8 || sum != 0) return STATUS_DATA_ERROR;
    return STATUS_SUCCESS;
}

#endif
