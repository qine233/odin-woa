/* SPDX-License-Identifier: GPL-2.0-only
 * q2q DP step S6a (2026-11-28): QMP combo PHY in DP mode and its PLL (qcom,pll-revision "5nm-v1", qcom,phy-version 0x420).
 * DESIGN SKELETON: not included by any build, nothing calls it, never run. Needs q2q_wddm_dp_regs_dpx.inc and the AUX context of
 * q2q_wddm_dp_aux_dpx.inc (same mappings; the PHY is already out of reset and biased by q2q_dpx_aux_on()).
 *
 * Transcribed, same order and values, from techpack/display/msm/dp (kernel 754466a064a3):
 *   dp_catalog_ctrl_phy_lane_cfg   dp_catalog.c       DP_PHY_SPARE0 (v420: 0xC8) = lanes | BIT(flip) << 4
 *   dp_vco_pll_init_db_5nm         dp_pll_5nm.c:170   per link rate: HSCLK_SEL, DEC_START, DIV_FRAC, LOCK_CMP, VCO_DIV
 *   dp_config_vco_rate_5nm         dp_pll_5nm.c:320   PHY and QSERDES COM programming (ssc off, no bonding: neither is in the q2q DT)
 *   dp_pll_config_tx_5nm           dp_pll_5nm.c:284   both TX blocks
 *   dp_pll_enable_5nm              dp_pll_5nm.c:503   DP_PHY_CFG 01 05 01 09, RESETSM_CNTRL 0x20, C_READY, FREQ_DONE, PLL_LOCKED,
 *                                                     DP_PHY_CFG 0x19, TSYNC_DONE, PHY_READY (500 us polls, 10 ms each)
 * NOT here (S6b, still to transcribe): the DISP_CC link / pixel RCGs on the PLL outputs, late_phy_init, voltage swing and
 * pre-emphasis (dp_catalog_ctrl_update_vx_px_v420 with the secdp,* tables of the q2q DT), the DPCD side of link training
 * (dp_ctrl_link_train, _training_1, _training_2) and the main link / MSA programming.
 * 8.1 Gbps (HBR3) is left out on purpose: the 5nm-v1 PLL needs the MX rail in turbo for it (dp_vco_prepare_5nm).
 */
#ifndef Q2Q_DPX_PHY
#define Q2Q_DPX_PHY

#define Q2Q_DPX_DP_LN_TX0           0x088EA200ULL   /* dp_ln_tx0, 0x200 */
#define Q2Q_DPX_DP_LN_TX1           0x088EA600ULL   /* dp_ln_tx1, 0x200 */
/* dp_phy */
#define Q2Q_DPX_PHY_CFG_1           0x14U
#define Q2Q_DPX_PHY_VCO_DIV         0x70U
#define Q2Q_DPX_PHY_TX0_TX1_LANE_CTL 0x78U
#define Q2Q_DPX_PHY_TX2_TX3_LANE_CTL 0x9CU
#define Q2Q_DPX_PHY_SPARE0          0xC8U           /* v420 */
/* dp_pll = QSERDES COM */
#define Q2Q_DPX_COM_BG_TIMER        0x00CU
#define Q2Q_DPX_COM_CLK_ENABLE1     0x048U
#define Q2Q_DPX_COM_SYS_CLK_CTRL    0x04CU
#define Q2Q_DPX_COM_SYSCLK_BUF_EN   0x050U
#define Q2Q_DPX_COM_PLL_IVCO        0x058U
#define Q2Q_DPX_COM_CP_CTRL_MODE0   0x074U
#define Q2Q_DPX_COM_PLL_RCTRL_MODE0 0x07CU
#define Q2Q_DPX_COM_PLL_CCTRL_MODE0 0x084U
#define Q2Q_DPX_COM_SYSCLK_EN_SEL   0x094U
#define Q2Q_DPX_COM_RESETSM_CNTRL   0x09CU
#define Q2Q_DPX_COM_LOCK_CMP_EN     0x0A4U
#define Q2Q_DPX_COM_LOCK_CMP1_MODE0 0x0ACU
#define Q2Q_DPX_COM_LOCK_CMP2_MODE0 0x0B0U
#define Q2Q_DPX_COM_DEC_START_MODE0 0x0BCU
#define Q2Q_DPX_COM_DIV_FRAC1_MODE0 0x0CCU
#define Q2Q_DPX_COM_DIV_FRAC2_MODE0 0x0D0U
#define Q2Q_DPX_COM_DIV_FRAC3_MODE0 0x0D4U
#define Q2Q_DPX_COM_INTEGLOOP_GAIN0 0x0ECU
#define Q2Q_DPX_COM_INTEGLOOP_GAIN1 0x0F0U
#define Q2Q_DPX_COM_VCO_TUNE_CTRL   0x108U
#define Q2Q_DPX_COM_VCO_TUNE_MAP    0x10CU
#define Q2Q_DPX_COM_CMN_STATUS      0x140U          /* bit 0 FREQ_DONE, bit 1 PLL_LOCKED */
#define Q2Q_DPX_COM_CLK_SEL         0x154U
#define Q2Q_DPX_COM_HSCLK_SEL       0x158U
#define Q2Q_DPX_COM_CORECLK_DIV     0x168U
#define Q2Q_DPX_COM_CORE_CLK_EN     0x174U
#define Q2Q_DPX_COM_C_READY_STATUS  0x178U          /* bit 0 C_READY */
#define Q2Q_DPX_COM_CMN_CONFIG      0x17CU
#define Q2Q_DPX_COM_SVS_MODE_CLK_SEL 0x184U
/* dp_ln_txN */
#define Q2Q_DPX_TX_CLKBUF_ENABLE    0x08U
#define Q2Q_DPX_TX_RESET_TSYNC_EN   0x1CU
#define Q2Q_DPX_TX_PRE_STALL_LDO    0x20U
#define Q2Q_DPX_TX_BAND             0x24U
#define Q2Q_DPX_TX_INTERFACE_SELECT 0x2CU
#define Q2Q_DPX_TX_RES_CODE_TX      0x3CU
#define Q2Q_DPX_TX_RES_CODE_RX      0x40U
#define Q2Q_DPX_TX_PARRATE_REC      0x60U
#define Q2Q_DPX_TX_DRVR_EMP_EN      0xC0U
#define Q2Q_DPX_TX_INTERFACE_MODE   0xC4U
#define Q2Q_DPX_TX_VMODE_CTRL1      0xC8U

typedef struct _Q2Q_DPX_PLL_RATE {      /* dp_vco_pll_init_db_5nm */
    ULONG LinkKhz;                      /* 162000 RBR, 270000 HBR, 540000 HBR2 (per lane symbol clock x 10) */
    UCHAR HsclkSel, DecStart, DivFrac2, DivFrac3, LockCmp1, LockCmp2, VcoDiv, LockCmpEn;
} Q2Q_DPX_PLL_RATE;
static const Q2Q_DPX_PLL_RATE Q2qDpxPllRates[3] = {
    { 162000, 0x05, 0x69, 0x80, 0x07, 0x6F, 0x08, 0x1, 0x04 },
    { 270000, 0x03, 0x69, 0x80, 0x07, 0x0F, 0x0E, 0x1, 0x08 },
    { 540000, 0x01, 0x8C, 0x00, 0x0A, 0x1F, 0x1C, 0x2, 0x08 },
};

static BOOLEAN q2q_dpx_poll_bit(volatile ULONG *base, ULONG off, ULONG bit)
{
    ULONG i;
    for (i = 0; i < 20; ++i) {                  /* DP_PHY_PLL_POLL_SLEEP_US 500, TIMEOUT 10000 */
        if (Q2Q_DPX_RD(base, off) & bit) return TRUE;
        q2q_dpx_sleep_us(500);
    }
    return (BOOLEAN)((Q2Q_DPX_RD(base, off) & bit) != 0);
}

static VOID q2q_dpx_tx_cfg(volatile ULONG *tx)  /* dp_pll_config_tx_5nm, one TX block */
{
    Q2Q_DPX_WR(tx, Q2Q_DPX_TX_VMODE_CTRL1, 0x40);
    Q2Q_DPX_WR(tx, Q2Q_DPX_TX_PRE_STALL_LDO, 0x30);
    Q2Q_DPX_WR(tx, Q2Q_DPX_TX_INTERFACE_SELECT, 0x3B);
    Q2Q_DPX_WR(tx, Q2Q_DPX_TX_CLKBUF_ENABLE, 0x0F);
    Q2Q_DPX_WR(tx, Q2Q_DPX_TX_RESET_TSYNC_EN, 0x03);
    Q2Q_DPX_WR(tx, Q2Q_DPX_TX_DRVR_EMP_EN, 0x0F);
    Q2Q_DPX_WR(tx, Q2Q_DPX_TX_PARRATE_REC, 0x00);
    Q2Q_DPX_WR(tx, Q2Q_DPX_TX_INTERFACE_MODE, 0x00);
    Q2Q_DPX_WR(tx, Q2Q_DPX_TX_RES_CODE_TX, 0x11);
    Q2Q_DPX_WR(tx, Q2Q_DPX_TX_RES_CODE_RX, 0x11);
    Q2Q_DPX_WR(tx, Q2Q_DPX_TX_BAND, 0x04);
}

/* PASSIVE_LEVEL. a = the AUX context that is ON (PHY powered, biased, out of reset). lanes = 2 or 4, flip = CC2.
 * failedAt: 0 ok, 1 C_READY, 2 FREQ_DONE, 3 PLL_LOCKED, 4 TSYNC_DONE, 5 PHY_READY, 6 bad arguments / mapping.
 * On a failure the PHY is powered down as dp_pll_disable_5nm does (DP_PHY_PD_CTL 0x2). */
static BOOLEAN q2q_dpx_pll_on(Q2Q_DPX_AUX_CTX *a, ULONG rateIndex, ULONG lanes, BOOLEAN flip, ULONG *failedAt)
{
    const Q2Q_DPX_PLL_RATE *r;
    volatile ULONG *tx0, *tx1, *phy = a->Phy, *pll = a->Pll;
    ULONG fail = 0;
    *failedAt = 6;
    if (!a->On || rateIndex > 2 || (lanes != 2 && lanes != 4)) return FALSE;
    r = &Q2qDpxPllRates[rateIndex];
    tx0 = q2q_dpx_map(Q2Q_DPX_DP_LN_TX0, 0x100);
    tx1 = q2q_dpx_map(Q2Q_DPX_DP_LN_TX1, 0x100);
    if (!tx0 || !tx1) goto unmap;
    /* dp_catalog_ctrl_phy_lane_cfg */
    Q2Q_DPX_WR(phy, Q2Q_DPX_PHY_SPARE0, (lanes & 0x0F) | ((flip ? 2U : 1U) << 4));
    /* dp_config_vco_rate_5nm */
    Q2Q_DPX_WR(phy, Q2Q_DPX_PHY_CFG_1, 0x0F);
    Q2Q_DPX_WR(phy, Q2Q_DPX_PHY_PD_CTL, lanes == 4 ? 0x7D : (flip ? 0x6D : 0x75));
    Q2Q_DPX_WR(pll, Q2Q_DPX_COM_SVS_MODE_CLK_SEL, 0x05);
    Q2Q_DPX_WR(pll, Q2Q_DPX_COM_SYSCLK_EN_SEL, 0x3B);
    Q2Q_DPX_WR(pll, Q2Q_DPX_COM_SYS_CLK_CTRL, 0x02);
    Q2Q_DPX_WR(pll, Q2Q_DPX_COM_CLK_ENABLE1, 0x0C);
    Q2Q_DPX_WR(pll, Q2Q_DPX_COM_SYSCLK_BUF_EN, 0x06);
    Q2Q_DPX_WR(pll, Q2Q_DPX_COM_CLK_SEL, 0x30);
    Q2Q_DPX_WR(pll, Q2Q_DPX_COM_PLL_IVCO, 0x0F);
    Q2Q_DPX_WR(pll, Q2Q_DPX_COM_PLL_CCTRL_MODE0, 0x36);
    Q2Q_DPX_WR(pll, Q2Q_DPX_COM_PLL_RCTRL_MODE0, 0x16);
    Q2Q_DPX_WR(pll, Q2Q_DPX_COM_CP_CTRL_MODE0, 0x06);
    Q2Q_DPX_WR(pll, Q2Q_DPX_COM_HSCLK_SEL, r->HsclkSel);
    Q2Q_DPX_WR(pll, Q2Q_DPX_COM_DEC_START_MODE0, r->DecStart);
    Q2Q_DPX_WR(pll, Q2Q_DPX_COM_DIV_FRAC1_MODE0, 0x00);
    Q2Q_DPX_WR(pll, Q2Q_DPX_COM_DIV_FRAC2_MODE0, r->DivFrac2);
    Q2Q_DPX_WR(pll, Q2Q_DPX_COM_DIV_FRAC3_MODE0, r->DivFrac3);
    Q2Q_DPX_WR(pll, Q2Q_DPX_COM_LOCK_CMP1_MODE0, r->LockCmp1);
    Q2Q_DPX_WR(pll, Q2Q_DPX_COM_LOCK_CMP2_MODE0, r->LockCmp2);
    Q2Q_DPX_WR(pll, Q2Q_DPX_COM_LOCK_CMP_EN, r->LockCmpEn);
    Q2Q_DPX_WR(phy, Q2Q_DPX_PHY_VCO_DIV, r->VcoDiv);
    Q2Q_DPX_WR(pll, Q2Q_DPX_COM_CMN_CONFIG, 0x02);
    Q2Q_DPX_WR(pll, Q2Q_DPX_COM_INTEGLOOP_GAIN0, 0x3F);
    Q2Q_DPX_WR(pll, Q2Q_DPX_COM_INTEGLOOP_GAIN1, 0x00);
    Q2Q_DPX_WR(pll, Q2Q_DPX_COM_VCO_TUNE_MAP, 0x00);
    Q2Q_DPX_WR(pll, Q2Q_DPX_COM_BG_TIMER, 0x0A);
    Q2Q_DPX_WR(pll, Q2Q_DPX_COM_CORECLK_DIV, 0x0A);
    Q2Q_DPX_WR(pll, Q2Q_DPX_COM_VCO_TUNE_CTRL, 0x00);
    Q2Q_DPX_WR(pll, Q2Q_DPX_PLL_BIAS_EN_CLKBUFLR_EN, 0x17);
    Q2Q_DPX_WR(pll, Q2Q_DPX_COM_CORE_CLK_EN, 0x1F);
    Q2Q_DPX_WR(phy, Q2Q_DPX_PHY_MODE, flip ? 0x4C : 0x5C);
    Q2Q_DPX_WR(phy, Q2Q_DPX_PHY_AUX_CFG0 + 4, 0x13);        /* DP_PHY_AUX_CFG1 */
    Q2Q_DPX_WR(phy, Q2Q_DPX_PHY_AUX_CFG0 + 8, 0xA4);        /* DP_PHY_AUX_CFG2 */
    Q2Q_DPX_WR(phy, Q2Q_DPX_PHY_TX0_TX1_LANE_CTL, 0x05);
    q2q_dpx_tx_cfg(tx0);
    Q2Q_DPX_WR(phy, Q2Q_DPX_PHY_TX2_TX3_LANE_CTL, 0x05);
    q2q_dpx_tx_cfg(tx1);
    /* dp_pll_enable_5nm */
    Q2Q_DPX_WR(phy, Q2Q_DPX_PHY_CFG, 0x01);
    Q2Q_DPX_WR(phy, Q2Q_DPX_PHY_CFG, 0x05);
    Q2Q_DPX_WR(phy, Q2Q_DPX_PHY_CFG, 0x01);
    Q2Q_DPX_WR(phy, Q2Q_DPX_PHY_CFG, 0x09);
    Q2Q_DPX_WR(pll, Q2Q_DPX_COM_RESETSM_CNTRL, 0x20);
    if (!q2q_dpx_poll_bit(pll, Q2Q_DPX_COM_C_READY_STATUS, 1U)) fail = 1;
    else if (!q2q_dpx_poll_bit(pll, Q2Q_DPX_COM_CMN_STATUS, 1U)) fail = 2;
    else if (!q2q_dpx_poll_bit(pll, Q2Q_DPX_COM_CMN_STATUS, 2U)) fail = 3;
    else {
        Q2Q_DPX_WR(phy, Q2Q_DPX_PHY_CFG, 0x19);
        if (!q2q_dpx_poll_bit(phy, Q2Q_DPX_PHY_STATUS, 1U)) fail = 4;
        else if (!q2q_dpx_poll_bit(phy, Q2Q_DPX_PHY_STATUS, 2U)) fail = 5;
    }
    if (fail) Q2Q_DPX_WR(phy, Q2Q_DPX_PHY_PD_CTL, 0x02);
    *failedAt = fail;
unmap:
    if (tx0) MmUnmapIoSpace((PVOID)tx0, 0x100);
    if (tx1) MmUnmapIoSpace((PVOID)tx1, 0x100);
    return (BOOLEAN)(*failedAt == 0);
}

#endif
