/* SPDX-License-Identifier: GPL-2.0-only
 * q2q DP step S6b (2026-11-28): link clock, lane setup, voltage swing / pre-emphasis, link training with downshift, pixel clock
 * M/N and MVID/NVID. DESIGN SKELETON: not included by any build, nothing calls it, never run.
 * Needs q2q_wddm_dp_regs_dpx.inc, _clk_, _aux_ and _phy_dpx.inc (AUX on, PLL locked for the rate being tried).
 *
 * Transcribed from the phone's kernel (754466a064a3):
 *   firmware/dt/live-twrp-bitj.dts:30101-30116  secdp,swing-* / secdp,pre-emp-* (Samsung's values for this board; byte j of
 *                                               property N = table[v_level N][p_level j], dp_parser.c:960-1010)
 *   dp_catalog_v420.c  dp_catalog_ctrl_update_vx_px_v420, _lane_pnswap_v420, dp_catalog_panel_config_msa_v420
 *   dp_catalog.c       dp_catalog_ctrl_late_phy_init, _lane_mapping (0xe4), _config_ctrl, _mainlink_levels, _mainlink_ctrl,
 *                      _set_pattern, _reset
 *   dp_ctrl.c          dp_ctrl_link_setup, _link_train, _link_training_1, _link_training_2, _update_sink_vx_px,
 *                      _update_sink_pattern, _select_training_pattern, _link_rate_down_shift, _lane_count_down_shift
 *   dp_link.c          dp_link_adjust_levels
 *   clk-rcg2.c         __clk_rcg2_configure, update_config, clk_dp_set_rate (M/N by rational approximation, 16 bit)
 *   dispcc-lahaina.c   dp_link_clk_src 0x2174 (no MND, parent_map_0: PLL link = 1), dp_pixel_clk_src 0x21a8 (MND 16, VCO div = 2)
 *   DPCD addresses and bits are the DisplayPort standard ones used by the kernel's drm_dp_helper.
 * S6c (transfer unit, MSA timing, MISC, send video, the controller's test pattern) is q2q_wddm_dp_video_dpx.inc.
 */
#ifndef Q2Q_DPX_LINK
#define Q2Q_DPX_LINK

/* dp_link block (0xAE90400) */
#define Q2Q_DPX_MAINLINK_CTRL       0x00U
#define Q2Q_DPX_STATE_CTRL          0x04U       /* bit 0..3 training pattern 1..4, bit 7 send video, bit 8 push idle */
#define Q2Q_DPX_CONFIGURATION_CTRL  0x08U
#define Q2Q_DPX_SOFTWARE_MVID       0x10U
#define Q2Q_DPX_SOFTWARE_NVID       0x18U
#define Q2Q_DPX_L2P_LANE_MAPPING    0x38U
#define Q2Q_DPX_MAINLINK_READY      0x40U
#define Q2Q_DPX_MAINLINK_LEVELS     0x44U
/* dp_ln_txN, v420 */
#define Q2Q_DPX_TX_EMP_POST1_LVL    0x0CU
#define Q2Q_DPX_TX_DRV_LVL          0x14U
#define Q2Q_DPX_TX_TRANSCEIVER_BIAS 0x54U
#define Q2Q_DPX_TX_HIGHZ_DRVR_EN    0x58U
#define Q2Q_DPX_TX_POL_INV          0x5CU
/* dp_mmss_cc = DISP_CC 0xAF02000: pixel RCG M / N as dp_catalog_panel_config_msa_v420 reads them */
#define Q2Q_DPX_CC_PIXEL_M          0x21B0U     /* MMSS_DP_PIXEL_M_V420 0x1B0 + 0x2000 = RCG 0x21A8 + M_REG 0x8 */
#define Q2Q_DPX_CC_PIXEL_N          0x21B4U

/* Samsung q2q tables, [v_level][p_level]; 0xFF = combination not allowed */
static const UCHAR Q2qDpxSwingHigh[4][4] = { {0x09,0x11,0x19,0xFF}, {0x12,0x1A,0x1F,0xFF}, {0x1C,0x1F,0xFF,0xFF}, {0xFF,0xFF,0xFF,0xFF} };  /* secdp,swing-hbr2-hbr3 */
static const UCHAR Q2qDpxPreHigh[4][4]   = { {0x00,0x0E,0x17,0xFF}, {0x00,0x0D,0x16,0xFF}, {0x00,0x0E,0xFF,0xFF}, {0xFF,0xFF,0xFF,0xFF} };  /* secdp,pre-emp-hbr2-hbr3 */
static const UCHAR Q2qDpxSwingLow[4][4]  = { {0x09,0x11,0x19,0xFF}, {0x12,0x1A,0x1F,0xFF}, {0x1C,0x1F,0xFF,0xFF}, {0xFF,0xFF,0xFF,0xFF} };  /* secdp,swing-hbr-rbr */
static const UCHAR Q2qDpxPreLow[4][4]    = { {0x00,0x0E,0x17,0xFF}, {0x00,0x0D,0x16,0xFF}, {0x00,0x0E,0xFF,0xFF}, {0xFF,0xFF,0xFF,0xFF} };  /* secdp,pre-emp-hbr-rbr */
static const UCHAR Q2qDpxSwingOld[4][4]  = { {0x07,0x0F,0x14,0xFF}, {0x11,0x1D,0x1F,0xFF}, {0x18,0x1F,0xFF,0xFF}, {0xFF,0xFF,0xFF,0xFF} };  /* secdp,vm-voltage-swing */
static const UCHAR Q2qDpxPreOld[4][4]    = { {0x00,0x0D,0x15,0xFF}, {0x00,0x0D,0x15,0xFF}, {0x00,0x0C,0xFF,0xFF}, {0xFF,0xFF,0xFF,0xFF} };  /* secdp,vm-pre-emphasis */

typedef struct _Q2Q_DPX_LINK_CTX {
    Q2Q_DPX_AUX_CTX *Aux;
    volatile ULONG *Link, *Tx0, *Tx1, *Cc;      /* dp_link, dp_ln_tx0/1, DISP_CC 0xAF02000 (0x1000) */
    ULONG HwVersion;                            /* DP_HW_VERSION, read once */
    UCHAR Dpcd[16];                             /* receiver capability 0x000-0x00F */
    ULONG RateIndex, Lanes, VLevel, PLevel;     /* current attempt: 0 RBR, 1 HBR, 2 HBR2 */
    UCHAR Status[6];                            /* DPCD 0x202-0x207 of the last read */
    BOOLEAN Flip, Trained;
} Q2Q_DPX_LINK_CTX;

static const UCHAR Q2qDpxBwCode[3] = { 0x06, 0x0A, 0x14 };      /* DP_LINK_BW_1_62, 2_7, 5_4 */

/* ---- clocks ---- */
static BOOLEAN q2q_dpx_rcg_update(volatile ULONG *cc, ULONG rcgr)           /* update_config: CMD_UPDATE, wait up to 500 us */
{
    ULONG i;
    Q2Q_DPX_WR(cc, rcgr - 0x2000, Q2Q_DPX_RD(cc, rcgr - 0x2000) | Q2Q_DPX_RCG_CMD_UPDATE);
    for (i = 0; i < 500; ++i) {
        if (!(Q2Q_DPX_RD(cc, rcgr - 0x2000) & Q2Q_DPX_RCG_CMD_UPDATE)) return TRUE;
        KeStallExecutionProcessor(1);
    }
    return FALSE;
}

static BOOLEAN q2q_dpx_cbcr(volatile ULONG *cc, ULONG cbcr, BOOLEAN on)
{
    ULONG v = Q2Q_DPX_RD(cc, cbcr - 0x2000), i;
    if (!on) { Q2Q_DPX_WR(cc, cbcr - 0x2000, v & ~Q2Q_DPX_CBCR_ENABLE); return TRUE; }
    Q2Q_DPX_WR(cc, cbcr - 0x2000, v | Q2Q_DPX_CBCR_ENABLE);
    for (i = 0; i < 50; ++i) {
        q2q_dpx_sleep_us(100);
        if (q2q_dpx_branch_on(Q2Q_DPX_RD(cc, cbcr - 0x2000))) return TRUE;
    }
    Q2Q_DPX_WR(cc, cbcr - 0x2000, v);
    return FALSE;
}

/* Link clock on the PLL link output. ONLY after q2q_dpx_pll_on() returned TRUE for this rate (an RCG switched to a stopped source
 * never completes its update). F(rate, P_DP_PHY_PLL_LINK_CLK, 1, 0, 0): source 1, pre_div field 2*1-1 = 1. */
static BOOLEAN q2q_dpx_link_clk(Q2Q_DPX_LINK_CTX *l, BOOLEAN on)
{
    ULONG cfg;
    if (!on) {
        (VOID)q2q_dpx_cbcr(l->Cc, Q2Q_DPX_CC_DP_LINK_INTF_CBCR, FALSE);
        (VOID)q2q_dpx_cbcr(l->Cc, Q2Q_DPX_CC_DP_LINK_CBCR, FALSE);
        return TRUE;
    }
    cfg = Q2Q_DPX_RD(l->Cc, Q2Q_DPX_CC_DP_LINK_RCGR + Q2Q_DPX_RCG_CFG - 0x2000);
    Q2Q_DPX_WR(l->Cc, Q2Q_DPX_CC_DP_LINK_RCGR + Q2Q_DPX_RCG_CFG - 0x2000, (cfg & ~0x71FU) | (1U << 8) | 1U);
    if (!q2q_dpx_rcg_update(l->Cc, Q2Q_DPX_CC_DP_LINK_RCGR)) return FALSE;
    return (BOOLEAN)(q2q_dpx_cbcr(l->Cc, Q2Q_DPX_CC_DP_LINK_CBCR, TRUE) && q2q_dpx_cbcr(l->Cc, Q2Q_DPX_CC_DP_LINK_INTF_CBCR, TRUE));
}

/* lib/rational.c as clk_dp_set_rate calls it: den/num ~ src/rate with both terms below 65536. */
static VOID q2q_dpx_rational(ULONG src, ULONG rate, ULONG *m, ULONG *n)
{
    ULONG num = src, den = rate, n0 = 0, d0 = 1, n1 = 1, d1 = 0, t, a;
    for (;;) {
        if (n1 > 0xFFFF || d1 > 0xFFFF) { n1 = n0; d1 = d0; break; }
        if (den == 0) break;
        t = den; a = num / den; den = num % den; num = t;
        t = n0 + a * n1; n0 = n1; n1 = t;
        t = d0 + a * d1; d0 = d1; d1 = t;
    }
    *n = n1;        /* best_numerator -> den of clk_dp_set_rate = N */
    *m = d1;        /* best_denominator -> num = M */
}

/* Pixel clock on the PLL "VCO divided" output (parent_map_0 source 2): 810 MHz at RBR, 1350 MHz at HBR and HBR2
 * (DP_PHY_VCO_DIV 1 = /2, 2 = /4 of the 1620 / 2700 / 5400 MHz HSCLK, dp_pll_5nm.c). pixelKhz = the mode's pixel clock. */
static BOOLEAN q2q_dpx_pixel_clk(Q2Q_DPX_LINK_CTX *l, ULONG pixelKhz, BOOLEAN on)
{
    ULONG srcKhz = (l->RateIndex == 0) ? 810000U : 1350000U, m, n, d, cfg;
    if (!on) return q2q_dpx_cbcr(l->Cc, Q2Q_DPX_CC_DP_PIXEL_CBCR, FALSE);
    q2q_dpx_rational(srcKhz, pixelKhz, &m, &n);
    if (!m || !n || m > n) return FALSE;
    cfg = (2U << 8);                                    /* source: VCO div; pre_div left at 0 as after reset */
    if (m != n) {
        Q2Q_DPX_WR(l->Cc, Q2Q_DPX_CC_DP_PIXEL_RCGR + 0x8 - 0x2000, m & 0xFFFF);                 /* M */
        Q2Q_DPX_WR(l->Cc, Q2Q_DPX_CC_DP_PIXEL_RCGR + 0xC - 0x2000, ~(n - m) & 0xFFFF);          /* N = ~(n - m) */
        d = n; if (d < m) d = m; if (d > 2 * (n - m)) d = 2 * (n - m);
        Q2Q_DPX_WR(l->Cc, Q2Q_DPX_CC_DP_PIXEL_RCGR + 0x10 - 0x2000, ~d & 0xFFFF);               /* D = ~clamp(n, m, 2(n - m)) */
        cfg |= 0x2000U;                                 /* CFG_MODE_DUAL_EDGE */
    }
    Q2Q_DPX_WR(l->Cc, Q2Q_DPX_CC_DP_PIXEL_RCGR + Q2Q_DPX_RCG_CFG - 0x2000, cfg);
    if (!q2q_dpx_rcg_update(l->Cc, Q2Q_DPX_CC_DP_PIXEL_RCGR)) return FALSE;
    return q2q_dpx_cbcr(l->Cc, Q2Q_DPX_CC_DP_PIXEL_CBCR, TRUE);
}

/* dp_catalog_panel_config_msa_v420, stream 0. After q2q_dpx_pixel_clk(). wide = qcom,widebus-enable (present in the phone's DT,
 * live-twrp-bitj.dts:30075): Mvid is doubled because the pixel clock then runs at half the mode's rate (dp_ctrl_enable_stream_clocks). */
static VOID q2q_dpx_mvid_nvid(Q2Q_DPX_LINK_CTX *l, BOOLEAN wide)
{
    ULONG pm = Q2Q_DPX_RD(l->Cc, Q2Q_DPX_CC_PIXEL_M - 0x2000), pn = Q2Q_DPX_RD(l->Cc, Q2Q_DPX_CC_PIXEL_N - 0x2000);
    ULONG mvid = (pm & 0xFFFF) * 5, nvid = (0xFFFF & ~pn) + (pm & 0xFFFF);
    if (nvid && nvid < 0x8000) { ULONG k = 0x8000 / nvid; mvid *= k; nvid *= k; }
    if (wide) mvid <<= 1;
    if (l->RateIndex == 2) nvid *= 2;                   /* HBR2 */
    Q2Q_DPX_WR(l->Link, Q2Q_DPX_SOFTWARE_MVID, mvid);
    Q2Q_DPX_WR(l->Link, Q2Q_DPX_SOFTWARE_NVID, nvid);
}

/* ---- PHY drive ---- */
static VOID q2q_dpx_vx_px(Q2Q_DPX_LINK_CTX *l)          /* dp_catalog_ctrl_update_vx_px_v420 */
{
    BOOLEAN high = (BOOLEAN)(l->RateIndex == 2);
    UCHAR v0, v1;
    if (l->VLevel > 3 || l->PLevel > 3) return;
    if (l->HwVersion >= 0x10020003U) {
        v0 = high ? Q2qDpxSwingHigh[l->VLevel][l->PLevel] : Q2qDpxSwingLow[l->VLevel][l->PLevel];
        v1 = high ? Q2qDpxPreHigh[l->VLevel][l->PLevel] : Q2qDpxPreLow[l->VLevel][l->PLevel];
    } else {
        v0 = Q2qDpxSwingOld[l->VLevel][l->PLevel];
        v1 = Q2qDpxPreOld[l->VLevel][l->PLevel];
    }
    Q2Q_DPX_WR(l->Tx0, Q2Q_DPX_TX_DRV_LVL, 0x2A); Q2Q_DPX_WR(l->Tx0, Q2Q_DPX_TX_EMP_POST1_LVL, 0x20);   /* defaults first */
    Q2Q_DPX_WR(l->Tx1, Q2Q_DPX_TX_DRV_LVL, 0x2A); Q2Q_DPX_WR(l->Tx1, Q2Q_DPX_TX_EMP_POST1_LVL, 0x20);
    v0 |= 0x20; v1 |= 0x20;                             /* the kernel sets bit 5 before its 0xFF test: kept as is */
    if (v0 != 0xFF && v1 != 0xFF) {
        Q2Q_DPX_WR(l->Tx0, Q2Q_DPX_TX_DRV_LVL, v0); Q2Q_DPX_WR(l->Tx0, Q2Q_DPX_TX_EMP_POST1_LVL, v1);
        Q2Q_DPX_WR(l->Tx1, Q2Q_DPX_TX_DRV_LVL, v0); Q2Q_DPX_WR(l->Tx1, Q2Q_DPX_TX_EMP_POST1_LVL, v1);
    }
}

static VOID q2q_dpx_late_phy_init(Q2Q_DPX_LINK_CTX *l)  /* dp_catalog_ctrl_late_phy_init, 2 or 4 lanes */
{
    ULONG b0 = 0x3F, b1 = 0x3F;
    if (l->Lanes == 2) { b0 = l->Flip ? 0x3F : 0x15; b1 = l->Flip ? 0x15 : 0x3F; }
    Q2Q_DPX_WR(l->Tx0, Q2Q_DPX_TX_HIGHZ_DRVR_EN, 0x10); Q2Q_DPX_WR(l->Tx0, Q2Q_DPX_TX_TRANSCEIVER_BIAS, b0);
    Q2Q_DPX_WR(l->Tx1, Q2Q_DPX_TX_HIGHZ_DRVR_EN, 0x10); Q2Q_DPX_WR(l->Tx1, Q2Q_DPX_TX_TRANSCEIVER_BIAS, b1);
    Q2Q_DPX_WR(l->Aux->Phy, Q2Q_DPX_PHY_CFG, 0x18);
    KeStallExecutionProcessor(2000);
    Q2Q_DPX_WR(l->Aux->Phy, Q2Q_DPX_PHY_CFG, 0x19);
}

/* dp_ctrl_configure_source_link_params(true): the q2q DT has no lane map and no pn-swap property (l_pnswap = 0). */
static VOID q2q_dpx_source_link(Q2Q_DPX_LINK_CTX *l)
{
    ULONG v, level = (l->Lanes == 4) ? 5U : 8U;
    Q2Q_DPX_WR(l->Link, Q2Q_DPX_L2P_LANE_MAPPING, 0xE4);
    Q2Q_DPX_WR(l->Tx0, Q2Q_DPX_TX_POL_INV, 0x0A);
    Q2Q_DPX_WR(l->Tx1, Q2Q_DPX_TX_POL_INV, 0x0A);
    v = Q2Q_DPX_RD(l->Link, Q2Q_DPX_CONFIGURATION_CTRL) & ~0x30U;
    Q2Q_DPX_WR(l->Link, Q2Q_DPX_CONFIGURATION_CTRL, v | ((l->Lanes - 1) << 4));
    Q2Q_DPX_WR(l->Link, Q2Q_DPX_MAINLINK_CTRL, Q2Q_DPX_RD(l->Link, Q2Q_DPX_MAINLINK_CTRL) | 0x02000000U);
    Q2Q_DPX_WR(l->Link, Q2Q_DPX_MAINLINK_LEVELS, (Q2Q_DPX_RD(l->Link, Q2Q_DPX_MAINLINK_LEVELS) & 0xFE0U) | level);
    v = Q2Q_DPX_RD(l->Link, Q2Q_DPX_MAINLINK_CTRL);     /* dp_catalog_ctrl_mainlink_ctrl(true): off, reset, off, on */
    Q2Q_DPX_WR(l->Link, Q2Q_DPX_MAINLINK_CTRL, v & ~3U);
    Q2Q_DPX_WR(l->Link, Q2Q_DPX_MAINLINK_CTRL, v | 2U);
    Q2Q_DPX_WR(l->Link, Q2Q_DPX_MAINLINK_CTRL, v & ~3U);
    Q2Q_DPX_WR(l->Link, Q2Q_DPX_MAINLINK_CTRL, v | 1U);
}

/* ---- training ---- */
static NTSTATUS q2q_dpx_dpcd_wr(Q2Q_DPX_LINK_CTX *l, ULONG addr, UCHAR *buf, ULONG n) { return q2q_dpx_aux_xfer(l->Aux, TRUE, FALSE, addr, buf, n); }

static BOOLEAN q2q_dpx_set_pattern(Q2Q_DPX_LINK_CTX *l, ULONG pattern)      /* hardware, then DPCD TRAINING_PATTERN_SET 0x102 */
{
    UCHAR b = (UCHAR)pattern;
    ULONG bit = (pattern == 4) ? 3 : pattern - 1, i;
    Q2Q_DPX_WR(l->Link, Q2Q_DPX_STATE_CTRL, 1U << bit);
    for (i = 0; i < 10 && !(Q2Q_DPX_RD(l->Link, Q2Q_DPX_MAINLINK_READY) & (1U << (bit + 3))); ++i) { }
    if (pattern != 4) b |= 0x20;                        /* DP_LINK_SCRAMBLING_DISABLE */
    return (BOOLEAN)NT_SUCCESS(q2q_dpx_dpcd_wr(l, 0x102, &b, 1));
}

static BOOLEAN q2q_dpx_sink_vx_px(Q2Q_DPX_LINK_CTX *l)                      /* DPCD TRAINING_LANE0_SET 0x103.. */
{
    UCHAR buf[4], v = (UCHAR)(l->VLevel | (l->PLevel << 3));
    ULONG i;
    if (l->VLevel == 2) v |= 0x04;                      /* DP_TRAIN_MAX_SWING_REACHED (DP_LINK_VOLTAGE_MAX = level 2) */
    if (l->PLevel == 3) v |= 0x20;                      /* DP_TRAIN_MAX_PRE_EMPHASIS_REACHED */
    for (i = 0; i < l->Lanes; ++i) buf[i] = v;
    return (BOOLEAN)NT_SUCCESS(q2q_dpx_dpcd_wr(l, 0x103, buf, l->Lanes));
}

static BOOLEAN q2q_dpx_status(Q2Q_DPX_LINK_CTX *l) { return (BOOLEAN)NT_SUCCESS(q2q_dpx_aux_xfer(l->Aux, TRUE, TRUE, 0x202, l->Status, 6)); }

static BOOLEAN q2q_dpx_lanes_ok(const Q2Q_DPX_LINK_CTX *l, UCHAR mask)      /* per lane nibble of DPCD 0x202 / 0x203 */
{
    ULONG i;
    for (i = 0; i < l->Lanes; ++i) if (((l->Status[i >> 1] >> ((i & 1) * 4)) & mask) != mask) return FALSE;
    return TRUE;
}

static VOID q2q_dpx_adjust(Q2Q_DPX_LINK_CTX *l)                             /* dp_link_adjust_levels: max request across lanes */
{
    ULONG i, v = 0, p = 0, x;
    for (i = 0; i < l->Lanes; ++i) {
        x = l->Status[4 + (i >> 1)] >> ((i & 1) * 4);                       /* DPCD 0x206 / 0x207: swing bits 1:0, pre-emphasis 3:2 */
        if ((x & 3) > v) v = x & 3;
        if (((x >> 2) & 3) > p) p = (x >> 2) & 3;
    }
    if (v > 2) v = 2;
    if (p > 3) p = 3;
    if (p > 1 && v == 2) p = 1;
    if (p > 2 && v == 1) p = 2;
    l->VLevel = v; l->PLevel = p;
}

/* dp_ctrl_link_train for the current rate and lane count: 0 trained, 1 clock recovery failed, 2 equalisation failed, 3 AUX error. */
static ULONG q2q_dpx_train_once(Q2Q_DPX_LINK_CTX *l)
{
    UCHAR cfg[2], b;
    ULONG tries, old, pattern2;
    ULONG crWait = 100, eqWait = (l->Dpcd[0x0E] & 0x7F) ? (ULONG)(l->Dpcd[0x0E] & 0x7F) * 4000 : 400;
    Q2Q_DPX_WR(l->Aux->Ahb, Q2Q_DPX_DP_SW_RESET, Q2Q_DPX_RD(l->Aux->Ahb, Q2Q_DPX_DP_SW_RESET) | 1U);   /* dp_catalog_ctrl_reset */
    q2q_dpx_sleep_us(1000);
    Q2Q_DPX_WR(l->Aux->Ahb, Q2Q_DPX_DP_SW_RESET, Q2Q_DPX_RD(l->Aux->Ahb, Q2Q_DPX_DP_SW_RESET) & ~1U);
    l->VLevel = l->PLevel = 0;
    cfg[0] = Q2qDpxBwCode[l->RateIndex];                                    /* LINK_BW_SET 0x100 */
    cfg[1] = (UCHAR)(l->Lanes | ((l->Dpcd[2] & 0x80) ? 0x80 : 0));          /* LANE_COUNT_SET 0x101 + enhanced framing if capable */
    if (!NT_SUCCESS(q2q_dpx_dpcd_wr(l, 0x100, cfg, 2))) return 3;
    b = 0x00; if (!NT_SUCCESS(q2q_dpx_dpcd_wr(l, 0x107, &b, 1))) return 3;  /* DOWNSPREAD_CTRL */
    b = 0x01; if (!NT_SUCCESS(q2q_dpx_dpcd_wr(l, 0x108, &b, 1))) return 3;  /* MAIN_LINK_CHANNEL_CODING_SET: 8b/10b */
    if ((l->Dpcd[0x0E] & 0x7F) && l->Dpcd[0] < 0x14) crWait = (ULONG)(l->Dpcd[0x0E] & 0x7F) * 4000;    /* drm_dp_link_train_clock_recovery_delay */
    /* training 1: clock recovery */
    Q2Q_DPX_WR(l->Link, Q2Q_DPX_STATE_CTRL, 0);
    q2q_dpx_vx_px(l);
    if (!q2q_dpx_set_pattern(l, 1)) return 3;
    for (tries = 0, old = l->VLevel;;) {
        q2q_dpx_vx_px(l);
        if (!q2q_dpx_sink_vx_px(l)) return 3;
        q2q_dpx_sleep_us(crWait);
        if (!q2q_dpx_status(l)) return 3;
        if (q2q_dpx_lanes_ok(l, 0x1)) break;                                /* DP_LANE_CR_DONE */
        if (l->VLevel == 2) return 1;                                       /* max swing reached */
        if (old == l->VLevel) { if (++tries >= 5) return 1; } else { tries = 0; old = l->VLevel; }
        q2q_dpx_adjust(l);
    }
    /* training 2: channel equalisation with TPS3 if the sink has it (TPS4 is downgraded to TPS3, as the kernel does), else TPS2 */
    pattern2 = ((l->Dpcd[3] & 0x80) || (l->Dpcd[2] & 0x40)) ? 3U : 2U;
    Q2Q_DPX_WR(l->Link, Q2Q_DPX_STATE_CTRL, 0);
    q2q_dpx_vx_px(l);
    if (!q2q_dpx_set_pattern(l, pattern2)) return 3;
    for (tries = 0;; ++tries) {
        q2q_dpx_vx_px(l);
        if (!q2q_dpx_sink_vx_px(l)) return 3;
        q2q_dpx_sleep_us(eqWait);
        if (!q2q_dpx_status(l)) return 3;
        if (!q2q_dpx_lanes_ok(l, 0x1)) return 2;                            /* clock recovery lost */
        if (q2q_dpx_lanes_ok(l, 0x7) && (l->Status[2] & 0x01)) break;       /* CR | EQ | SYMBOL_LOCKED per lane, INTERLANE_ALIGN_DONE */
        if (tries >= 5) return 2;
        q2q_dpx_adjust(l);
    }
    b = 0x00; (VOID)q2q_dpx_dpcd_wr(l, 0x102, &b, 1);                       /* TRAINING_PATTERN_DISABLE */
    Q2Q_DPX_WR(l->Link, Q2Q_DPX_STATE_CTRL, 0);
    l->Trained = TRUE;
    return 0;
}

/* dp_ctrl_link_setup: PLL + link clock + lane setup + training, rate downshift on failure (HBR2 -> HBR -> RBR), then 4 -> 2 lanes.
 * maxRateIndex / lanes come from DPCD MAX_LINK_RATE / MAX_LANE_COUNT clipped to what this skeleton supports.
 * result[0] = last q2q_dpx_train_once code, result[1] = last PLL failure stage. The link clock is left on only when trained. */
static BOOLEAN q2q_dpx_link_setup(Q2Q_DPX_LINK_CTX *l, ULONG maxRateIndex, ULONG lanes, ULONG result[2])
{
    ULONG rate, code = 3, pllFail = 0;
    l->Trained = FALSE;
    for (; lanes >= 2; lanes >>= 1) {
        for (rate = maxRateIndex + 1; rate-- > 0;) {
            l->RateIndex = rate; l->Lanes = lanes;
            if (!q2q_dpx_pll_on(l->Aux, rate, lanes, l->Flip, &pllFail)) { code = 3; continue; }
            if (q2q_dpx_link_clk(l, TRUE)) {
                q2q_dpx_late_phy_init(l);
                q2q_dpx_source_link(l);
                code = q2q_dpx_train_once(l);
                if (code == 0) { result[0] = 0; result[1] = 0; return TRUE; }
                Q2Q_DPX_WR(l->Link, Q2Q_DPX_MAINLINK_CTRL, Q2Q_DPX_RD(l->Link, Q2Q_DPX_MAINLINK_CTRL) & ~1U);
            }
            (VOID)q2q_dpx_link_clk(l, FALSE);
            q2q_dpx_sleep_us(20000);                    /* "hw recommended delays before retrying link training" */
        }
    }
    result[0] = code; result[1] = pllFail;
    return FALSE;
}

#endif
