/* SPDX-License-Identifier: GPL-2.0-only
 * q2q DP step S4 (2026-11-28): power/clock prerequisites and the first MMIO of the DP path. DESIGN SKELETON: not included by any
 * build, nothing calls it, never run. Needs q2q_wddm_dp_regs_dpx.inc.
 *
 * Why our own driver programs DISP_CC: qcpep8350.sys (b5773ed4) carries a display clock table whose offsets are not Lahaina's
 * (its mdss_0_disp_cc_mdss_dptx0_aux_clk is 0xAF0206C = Lahaina's edp_pixel CBCR); see docs/usbc-video-2026-11-27.md 7.1.
 *
 * Order, each step gated by the one before (a gate that fails stops and leaves everything as it was):
 *   G0  GCC (always clocked; Q2QUSBH's ASL already reads GCC 0x10F0xx on every boot): gcc_disp_ahb_clk running.
 *   G1  DISP_CC, read only: MDSS GDSC powered, disp_cc_mdss_ahb_clk running, the four DP CBCRs and the aux RCG as found.
 *   G2  PMIC, outside this file: L1 = 912 mV READY (q2ql1probe, the l1v2 PEP vote) and L6 = 1.2 V READY. Passed in by the caller.
 *   S4a disp_cc_mdss_dp_aux_clk on (RCG must already be TCXO / div 1: it is not reprogrammed here), wait for CLK_OFF to clear.
 *   S4b first DP read: DP_HW_VERSION / DP_CLK_ACTIVE / DP_INTR_STATUS of dp_ahb. These need only the MDSS GDSC and the AHB clock
 *       (dp_ahb is part of the MDSS register space, sde_dp reg 0xae90000 next to DSI 0xae94000 that the KMD maps today).
 *   S4c QMP side, read only, ONLY with G2: GCC BCRs not asserted and gcc_usb3_prim_phy_aux/com_aux running -> USB3_DP_COM
 *       PHY_MODE_CTRL / POWER_DOWN_CTRL / TYPEC_CTRL and DP_PHY REVISION_ID0..3.
 * Linux does all of it in dp_power_init (regulators, GPIO, core clocks) before dp_ctrl_host_init touches a register.
 */
#ifndef Q2Q_DPX_CLK
#define Q2Q_DPX_CLK

typedef struct _Q2Q_DPX_CLK_STATE {
    ULONG GccDispAhb, GccPhyAux, GccPhyComAux, GccPhyPipe, GccBcr[3];
    ULONG Gdscr, CcAhb, CcDpAux, CcDpLink, CcDpLinkIntf, CcDpPixel, AuxRcgCmd, AuxRcgCfg;
    ULONG Stage;        /* last gate passed: 0 none, 1 G0, 2 G1 */
} Q2Q_DPX_CLK_STATE;

static BOOLEAN q2q_dpx_branch_on(ULONG cbcr) { return (BOOLEAN)((cbcr & Q2Q_DPX_CBCR_ENABLE) && !(cbcr & Q2Q_DPX_CBCR_CLK_OFF)); }

/* PASSIVE_LEVEL, read only. Returns TRUE when G0 and G1 hold. */
static BOOLEAN q2q_dpx_clk_snapshot(Q2Q_DPX_CLK_STATE *s)
{
    volatile ULONG *gccDisp, *gccUsb, *gccBcr, *cc;
    RtlZeroMemory(s, sizeof(*s));
    gccDisp = q2q_dpx_map(Q2Q_DPX_GCC + 0x27000, 0x1000);
    gccUsb = q2q_dpx_map(Q2Q_DPX_GCC + 0x0F000, 0x1000);
    gccBcr = q2q_dpx_map(Q2Q_DPX_GCC + 0x50000, 0x1000);
    if (!gccDisp || !gccUsb || !gccBcr) goto out;
    s->GccDispAhb = Q2Q_DPX_RD(gccDisp, Q2Q_DPX_GCC_DISP_AHB_CBCR - 0x27000);
    s->GccPhyAux = Q2Q_DPX_RD(gccUsb, Q2Q_DPX_GCC_USB3_PHY_AUX - 0x0F000);
    s->GccPhyComAux = Q2Q_DPX_RD(gccUsb, Q2Q_DPX_GCC_USB3_PHY_COMAUX - 0x0F000);
    s->GccPhyPipe = Q2Q_DPX_RD(gccUsb, Q2Q_DPX_GCC_USB3_PHY_PIPE - 0x0F000);
    s->GccBcr[0] = Q2Q_DPX_RD(gccBcr, Q2Q_DPX_GCC_USB3_PHY_BCR - 0x50000);
    s->GccBcr[1] = Q2Q_DPX_RD(gccBcr, Q2Q_DPX_GCC_USB3PHY_PHY_BCR - 0x50000);
    s->GccBcr[2] = Q2Q_DPX_RD(gccBcr, Q2Q_DPX_GCC_USB3_DP_PHY_BCR - 0x50000);
    if (!q2q_dpx_branch_on(s->GccDispAhb)) goto out;          /* G0: without it a DISP_CC access is not clocked */
    s->Stage = 1;
    cc = q2q_dpx_map(Q2Q_DPX_DISPCC + 0x2000, 0x2000);         /* 0xAF02000..0xAF03FFF: clocks and the GDSC */
    if (!cc) goto out;
    s->Gdscr = Q2Q_DPX_RD(cc, Q2Q_DPX_CC_MDSS_GDSCR - 0x2000);
    s->CcAhb = Q2Q_DPX_RD(cc, Q2Q_DPX_CC_AHB_CBCR - 0x2000);
    s->CcDpAux = Q2Q_DPX_RD(cc, Q2Q_DPX_CC_DP_AUX_CBCR - 0x2000);
    s->CcDpLink = Q2Q_DPX_RD(cc, Q2Q_DPX_CC_DP_LINK_CBCR - 0x2000);
    s->CcDpLinkIntf = Q2Q_DPX_RD(cc, Q2Q_DPX_CC_DP_LINK_INTF_CBCR - 0x2000);
    s->CcDpPixel = Q2Q_DPX_RD(cc, Q2Q_DPX_CC_DP_PIXEL_CBCR - 0x2000);
    s->AuxRcgCmd = Q2Q_DPX_RD(cc, Q2Q_DPX_CC_DP_AUX_RCGR - 0x2000);
    s->AuxRcgCfg = Q2Q_DPX_RD(cc, Q2Q_DPX_CC_DP_AUX_RCGR + Q2Q_DPX_RCG_CFG - 0x2000);
    MmUnmapIoSpace((PVOID)cc, 0x2000);
    if ((s->Gdscr & Q2Q_DPX_GDSC_PWR_ON) && !(s->Gdscr & Q2Q_DPX_GDSC_SW_COLLAPSE) && q2q_dpx_branch_on(s->CcAhb)) s->Stage = 2;
out:
    if (gccDisp) MmUnmapIoSpace((PVOID)gccDisp, 0x1000);
    if (gccUsb) MmUnmapIoSpace((PVOID)gccUsb, 0x1000);
    if (gccBcr) MmUnmapIoSpace((PVOID)gccBcr, 0x1000);
    return (BOOLEAN)(s->Stage == 2);
}

/* PASSIVE_LEVEL. S4a: the one write of S4. TRUE = disp_cc_mdss_dp_aux_clk runs. On a timeout the enable bit is cleared again. */
static BOOLEAN q2q_dpx_aux_clk(const Q2Q_DPX_CLK_STATE *s, BOOLEAN on)
{
    volatile ULONG *cc;
    ULONG v, i;
    BOOLEAN ok = FALSE;
    LARGE_INTEGER wait;
    if (s->Stage != 2) return FALSE;
    /* aux RCG at 19.2 MHz: source TCXO (bits 10:8 = 0) and divider 1, which is field 0 (reset) or 1 (2*1-1, as clk_rcg2 writes
     * it for F(19200000, P_BI_TCXO, 1, 0, 0)); no update pending */
    if (on && ((s->AuxRcgCfg & 0x700) != 0 || (s->AuxRcgCfg & 0x1F) > 1 || (s->AuxRcgCmd & Q2Q_DPX_RCG_CMD_UPDATE))) return FALSE;
    cc = q2q_dpx_map(Q2Q_DPX_DISPCC + 0x2000, 0x1000);
    if (!cc) return FALSE;
    v = Q2Q_DPX_RD(cc, Q2Q_DPX_CC_DP_AUX_CBCR - 0x2000);
    if (!on) {
        Q2Q_DPX_WR(cc, Q2Q_DPX_CC_DP_AUX_CBCR - 0x2000, v & ~Q2Q_DPX_CBCR_ENABLE);
        ok = TRUE;
    } else {
        Q2Q_DPX_WR(cc, Q2Q_DPX_CC_DP_AUX_CBCR - 0x2000, v | Q2Q_DPX_CBCR_ENABLE);
        wait.QuadPart = -1000;      /* 100 us */
        for (i = 0; i < 50 && !ok; ++i) {
            KeDelayExecutionThread(KernelMode, FALSE, &wait);
            ok = q2q_dpx_branch_on(Q2Q_DPX_RD(cc, Q2Q_DPX_CC_DP_AUX_CBCR - 0x2000));
        }
        if (!ok) Q2Q_DPX_WR(cc, Q2Q_DPX_CC_DP_AUX_CBCR - 0x2000, v);
    }
    MmUnmapIoSpace((PVOID)cc, 0x1000);
    return ok;
}

/* PASSIVE_LEVEL, read only. S4b: first DP controller read. values[0..2] = HW_VERSION, CLK_ACTIVE, INTR_STATUS. */
static BOOLEAN q2q_dpx_first_dp_read(const Q2Q_DPX_CLK_STATE *s, ULONG values[3])
{
    volatile ULONG *ahb;
    if (s->Stage != 2) return FALSE;
    ahb = q2q_dpx_map(Q2Q_DPX_DP_AHB, 0x100);
    if (!ahb) return FALSE;
    values[0] = Q2Q_DPX_RD(ahb, Q2Q_DPX_DP_HW_VERSION);
    values[1] = Q2Q_DPX_RD(ahb, Q2Q_DPX_DP_CLK_ACTIVE);
    values[2] = Q2Q_DPX_RD(ahb, Q2Q_DPX_DP_INTR_STATUS);
    MmUnmapIoSpace((PVOID)ahb, 0x100);
    return TRUE;
}

/* PASSIVE_LEVEL, read only. S4c: first QMP read. railsReady = L1 and L6 READY proven in this boot by the PMIC probe.
 * values[0..2] = COM PHY_MODE_CTRL, POWER_DOWN_CTRL, TYPEC_CTRL; values[3] = DP_PHY REVISION_ID3..0 packed. */
static BOOLEAN q2q_dpx_first_qmp_read(const Q2Q_DPX_CLK_STATE *s, BOOLEAN railsReady, ULONG values[4])
{
    volatile ULONG *com, *phy;
    if (!railsReady || s->Stage < 1) return FALSE;
    if ((s->GccBcr[0] | s->GccBcr[1] | s->GccBcr[2]) & 1U) return FALSE;                /* a PHY block is held in reset */
    if (!q2q_dpx_branch_on(s->GccPhyAux) || !q2q_dpx_branch_on(s->GccPhyComAux)) return FALSE;
    com = q2q_dpx_map(Q2Q_DPX_USB3_DP_COM, 0x20);
    phy = q2q_dpx_map(Q2Q_DPX_DP_PHY, 0x100);
    if (com && phy) {
        values[0] = Q2Q_DPX_RD(com, Q2Q_DPX_COM_PHY_MODE_CTRL);
        values[1] = Q2Q_DPX_RD(com, Q2Q_DPX_COM_POWER_DOWN_CTRL);
        values[2] = Q2Q_DPX_RD(com, Q2Q_DPX_COM_TYPEC_CTRL);
        values[3] = (Q2Q_DPX_RD(phy, 0x0C) & 0xFF) << 24 | (Q2Q_DPX_RD(phy, 0x08) & 0xFF) << 16 |
                    (Q2Q_DPX_RD(phy, 0x04) & 0xFF) << 8 | (Q2Q_DPX_RD(phy, 0x00) & 0xFF);
    }
    if (com) MmUnmapIoSpace((PVOID)com, 0x20);
    if (phy) MmUnmapIoSpace((PVOID)phy, 0x100);
    return (BOOLEAN)(com && phy);
}

#endif
