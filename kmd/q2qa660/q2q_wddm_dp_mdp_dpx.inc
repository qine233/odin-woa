/* SPDX-License-Identifier: GPL-2.0-only
 * q2q DP step S7 (2026-11-28): the MDP path of the external monitor on the blocks the two panels do not use:
 *     DMA0 -> LM4 -> (PP4) -> INTF0, under CTL2.
 * Never run. Built only into the wddm136port_dpx7 miniport, behind DpxTrial = 6 / 7 (q2q_wddm_dp_trial7_dpx.inc).
 * Needs q2q_wddm_dp_regs_dpx.inc.
 *
 * Who uses what today [R: backups/wddm76-session-20261116/dsi-probe.csv, cover-probe.csv; wddm71 sspp-probe.csv]:
 *   inner  CTL0 0xAE16000: LAYER(LM0) 0x01000005, LAYER(LM1) 0x01000028, DSC_ACTIVE 0x3, INTF_ACTIVE 0x2 (INTF1), FETCH 0x00030000
 *   cover  CTL1 0xAE17000: LAYER(LM2) 0x01000140, LAYER(LM3) 0x15000000, DSC_ACTIVE 0xC, INTF_ACTIVE 0x4 (INTF2), FETCH 0x000C0000
 *   INTF1 MUX 0x000F0000 (PP0), INTF2 MUX 0x000F0002 (PP2); DMA0-3 read as zero.
 * Those values decode exactly with the tables of sde_hw_ctl.c used below (VIG0 stage bits 2:0, VIG1 5:3, VIG2 8:6, VIG3 28:26,
 * BORDER_OUT bit 24, fetch bits 16-19), which is the check that the tables apply to this hardware.
 * CTL2, LM4, PP4 and INTF0 have NEVER been read: q2q_dpx_mdp_snapshot() is the first step and everything else refuses without it.
 *
 * Register use transcribed from techpack/display/msm/sde (kernel 754466a064a3):
 *   sde_hw_intf.c  sde_hw_intf_setup_timing_engine (DP branch, no compression; wide bus = INTF_CONFIG2 bit 0 only), _bind_pingpong_blk, _enable_timing_engine
 *   sde_hw_ctl.c   sde_hw_ctl_intf_cfg_v1 (CTL_TOP 0xf0000000 = video, *_ACTIVE), mixer_tbl / sspp_tbl / fetch_tbl / intf_flush_tbl,
 *                  CTL_LAYER(lm) = (lm) * 4 for LM0-4, _sde_hw_ctl_get_mixer_cfg (DMA0: stage bits 20:18, ext bit 16)
 *   sde_hw_lm.c    sde_hw_lm_setup_out, _setup_border_color
 *   sde_hw_sspp.c  SSPP_SRC_SIZE 0x00, SRC_XY 0x08, OUT_SIZE 0x0c, OUT_XY 0x10, SRC0_ADDR 0x14, YSTRIDE0 0x24, FORMAT 0x30,
 *                  UNPACK_PATTERN 0x34, OP_MODE 0x38 (the offsets the KMD already writes on VIG0-3)
 * Preconditions of any write here: the DP link is trained and disp_cc_mdss_dp_pixel_clk runs at the mode's pixel clock (S6);
 * without the pixel clock the INTF0 timing engine does not run and a flush of CTL2 never completes.
 * Limits of this path: one mixer (qcom,sde-mixer-linewidth 2560), no DSC (all four are in use), so modes up to 2560 wide.
 */
#ifndef Q2Q_DPX_MDP
#define Q2Q_DPX_MDP

/* sde_hw_ctl.c */
#define Q2Q_DPX_CTL_LAYER_LM4       0x010U      /* CTL_LAYER(LM_4) */
#define Q2Q_DPX_CTL_LAYER_EXT_LM4   0x050U
#define Q2Q_DPX_CTL_LAYER_EXT2_LM4  0x080U
#define Q2Q_DPX_CTL_LAYER_EXT3_LM4  0x0B0U
#define Q2Q_DPX_CTL_TOP             0x014U
#define Q2Q_DPX_CTL_FLUSH           0x018U
#define Q2Q_DPX_CTL_MERGE_3D_ACTIVE 0x0E4U
#define Q2Q_DPX_CTL_DSC_ACTIVE      0x0E8U
#define Q2Q_DPX_CTL_WB_ACTIVE       0x0ECU
#define Q2Q_DPX_CTL_CWB_ACTIVE      0x0F0U
#define Q2Q_DPX_CTL_INTF_ACTIVE     0x0F4U
#define Q2Q_DPX_CTL_CDM_ACTIVE      0x0F8U
#define Q2Q_DPX_CTL_FETCH_ACTIVE    0x0FCU
#define Q2Q_DPX_CTL_INTF_FLUSH      0x110U
#define Q2Q_DPX_CTL_INTF_MASTER     0x134U
#define Q2Q_DPX_CTL_BORDER_OUT      0x01000000U
#define Q2Q_DPX_FLUSH_DMA0          (1U << 11)  /* sspp_tbl[SSPP_DMA0] */
#define Q2Q_DPX_FLUSH_LM4           (1U << 10)  /* mixer_tbl[LM_4] */
#define Q2Q_DPX_FLUSH_CTL           (1U << 17)  /* CTL_FLUSH_MASK_CTL */
#define Q2Q_DPX_FLUSH_INTF          (1U << 31)  /* INTF_IDX: CTL_INTF_FLUSH holds the per-interface bits */
#define Q2Q_DPX_INTF0_BIT           0x1U        /* INTF_0 in CTL_INTF_ACTIVE and CTL_INTF_FLUSH */
#define Q2Q_DPX_FETCH_DMA0          0x1U        /* fetch_tbl[SSPP_DMA0] */
#define Q2Q_DPX_LAYER_DMA0_SHIFT    18
/* sde_hw_intf.c */
#define Q2Q_DPX_INTF_TIMING_EN      0x000U
#define Q2Q_DPX_INTF_CONFIG         0x004U
#define Q2Q_DPX_INTF_HSYNC_CTL      0x008U
#define Q2Q_DPX_INTF_VSYNC_PERIOD   0x00CU
#define Q2Q_DPX_INTF_VSYNC_PULSE    0x014U
#define Q2Q_DPX_INTF_DISP_V_START   0x01CU
#define Q2Q_DPX_INTF_DISP_V_END     0x024U
#define Q2Q_DPX_INTF_ACT_V_START    0x02CU
#define Q2Q_DPX_INTF_ACT_V_END      0x034U
#define Q2Q_DPX_INTF_DISPLAY_HCTL   0x03CU
#define Q2Q_DPX_INTF_ACTIVE_HCTL    0x040U
#define Q2Q_DPX_INTF_BORDER_COLOR   0x044U
#define Q2Q_DPX_INTF_UNDERFLOW      0x048U
#define Q2Q_DPX_INTF_HSYNC_SKEW     0x04CU
#define Q2Q_DPX_INTF_POLARITY       0x050U
#define Q2Q_DPX_INTF_CONFIG2        0x060U
#define Q2Q_DPX_INTF_DISP_DATA_HCTL 0x064U
#define Q2Q_DPX_INTF_ACT_DATA_HCTL  0x068U
#define Q2Q_DPX_INTF_PANEL_FORMAT   0x090U
#define Q2Q_DPX_INTF_FRAME_LINE_EN  0x0A8U
#define Q2Q_DPX_INTF_LINE_COUNT     0x0B0U
#define Q2Q_DPX_INTF_MUX            0x25CU
#define Q2Q_DPX_INTF_STATUS         0x26CU
/* sde_hw_lm.c */
#define Q2Q_DPX_LM_OP_MODE          0x00U
#define Q2Q_DPX_LM_OUT_SIZE         0x04U
#define Q2Q_DPX_LM_BORDER_COLOR_0   0x08U
#define Q2Q_DPX_LM_BORDER_COLOR_1   0x10U

#ifndef Q2Q_DPX_MODE_DEFINED            /* the same typedef is in q2q_wddm_dp_video_dpx.inc for builds without the MDP file */
#define Q2Q_DPX_MODE_DEFINED
typedef struct _Q2Q_DPX_MODE {          /* one progressive mode, from the detailed timing descriptor of the EDID */
    ULONG Width, Height;
    ULONG HFront, HSync, HBack, VFront, VSync, VBack;
    ULONG HSyncNeg, VSyncNeg;           /* 1 = negative polarity (intf hsync_polarity / vsync_polarity) */
} Q2Q_DPX_MODE;
#endif

typedef struct _Q2Q_DPX_MDP_CTX {
    volatile ULONG *Ctl0, *Ctl1, *Ctl2, *Lm4, *Intf0, *Dma0, *Lm0, *Vig0;
    ULONG Ctl2Top, Ctl2IntfActive, Ctl2Fetch, Ctl2LayerLm4, Intf0TimingEn, Intf0Mux, Lm4OutSize, Lm4OpMode;   /* as found */
    BOOLEAN Free;                       /* snapshot says nobody uses CTL2 / LM4 / INTF0 / DMA0 */
    BOOLEAN Running;
} Q2Q_DPX_MDP_CTX;

/* PASSIVE_LEVEL, READ ONLY. Maps the blocks and decides whether the external path is free. MDP blocks share the MDP core clock
 * with CTL0/CTL1/INTF1/INTF2, which the KMD reads on every boot. */
static BOOLEAN q2q_dpx_mdp_snapshot(Q2Q_DPX_MDP_CTX *m)
{
    ULONG other;
    RtlZeroMemory(m, sizeof(*m));
    m->Ctl0 = q2q_dpx_map(0x0AE16000ULL, 0x200);
    m->Ctl1 = q2q_dpx_map(0x0AE17000ULL, 0x200);
    m->Ctl2 = q2q_dpx_map(Q2Q_DPX_MDP_CTL2, 0x200);
    m->Lm4 = q2q_dpx_map(Q2Q_DPX_MDP_LM4, 0x200);
    m->Intf0 = q2q_dpx_map(Q2Q_DPX_MDP_INTF0, 0x300);
    m->Dma0 = q2q_dpx_map(Q2Q_DPX_MDP_DMA0, 0x100);
    m->Lm0 = q2q_dpx_map(0x0AE45000ULL, 0x200);          /* [R] read by the SSPP probes */
    m->Vig0 = q2q_dpx_map(0x0AE05000ULL, 0x100);         /* [R] the pipe the KMD re-points on every flip */
    if (!m->Ctl0 || !m->Ctl1 || !m->Ctl2 || !m->Lm4 || !m->Intf0 || !m->Dma0 || !m->Lm0 || !m->Vig0) return FALSE;
    m->Ctl2Top = Q2Q_DPX_RD(m->Ctl2, Q2Q_DPX_CTL_TOP);
    m->Ctl2IntfActive = Q2Q_DPX_RD(m->Ctl2, Q2Q_DPX_CTL_INTF_ACTIVE);
    m->Ctl2Fetch = Q2Q_DPX_RD(m->Ctl2, Q2Q_DPX_CTL_FETCH_ACTIVE);
    m->Ctl2LayerLm4 = Q2Q_DPX_RD(m->Ctl2, Q2Q_DPX_CTL_LAYER_LM4);
    m->Intf0TimingEn = Q2Q_DPX_RD(m->Intf0, Q2Q_DPX_INTF_TIMING_EN);
    m->Intf0Mux = Q2Q_DPX_RD(m->Intf0, Q2Q_DPX_INTF_MUX);
    m->Lm4OutSize = Q2Q_DPX_RD(m->Lm4, Q2Q_DPX_LM_OUT_SIZE);
    m->Lm4OpMode = Q2Q_DPX_RD(m->Lm4, Q2Q_DPX_LM_OP_MODE);
    /* the two panel controllers must not reference INTF0, LM4 or DMA0 */
    other = (Q2Q_DPX_RD(m->Ctl0, Q2Q_DPX_CTL_INTF_ACTIVE) | Q2Q_DPX_RD(m->Ctl1, Q2Q_DPX_CTL_INTF_ACTIVE)) & Q2Q_DPX_INTF0_BIT;
    other |= Q2Q_DPX_RD(m->Ctl0, Q2Q_DPX_CTL_LAYER_LM4) | Q2Q_DPX_RD(m->Ctl1, Q2Q_DPX_CTL_LAYER_LM4);
    other |= (Q2Q_DPX_RD(m->Ctl0, Q2Q_DPX_CTL_FETCH_ACTIVE) | Q2Q_DPX_RD(m->Ctl1, Q2Q_DPX_CTL_FETCH_ACTIVE)) & Q2Q_DPX_FETCH_DMA0;
    m->Free = (BOOLEAN)(other == 0 && m->Ctl2IntfActive == 0 && m->Ctl2Fetch == 0 && (m->Intf0TimingEn & 1U) == 0 &&
                        Q2Q_DPX_RD(m->Dma0, 0x14) == 0);
    return m->Free;
}

/* sde_hw_intf_setup_timing_engine, DP interface, RGB888, no compression. wide = the DP side runs the wide bus (same value as
 * q2q_dpx_stream_on): for a DP interface the kernel then only adds INTF_CONFIG2 bit 0, the data width is not halved. */
static VOID q2q_dpx_intf0_timing(Q2Q_DPX_MDP_CTX *m, const Q2Q_DPX_MODE *p, BOOLEAN wide)
{
    ULONG hsyncPeriod = p->HSync + p->HBack + p->Width + p->HFront;
    ULONG vsyncPeriod = p->VSync + p->VBack + p->Height + p->VFront;
    ULONG displayVStart = (p->VSync + p->VBack) * hsyncPeriod;
    ULONG displayVEnd = (vsyncPeriod - p->VFront) * hsyncPeriod - 1;
    ULONG hsyncStartX = p->HBack + p->HSync;
    ULONG activeHStart, activeHEnd, activeVStart, activeVEnd, activeHctl, cfg;
    displayVStart += p->HSync + p->HBack;           /* "DP timing adjustment" */
    displayVEnd -= p->HFront;
    activeHStart = hsyncStartX;
    activeHEnd = activeHStart + p->Width - 1;
    activeVStart = displayVStart;
    activeVEnd = activeVStart + p->Height * hsyncPeriod - 1;
    activeHctl = (activeHEnd << 16) | activeHStart;
    cfg = Q2Q_DPX_RD(m->Intf0, Q2Q_DPX_INTF_CONFIG) | (1U << 29) | (1U << 30);     /* ACTIVE_H_ENABLE, ACTIVE_V_ENABLE */
    Q2Q_DPX_WR(m->Intf0, Q2Q_DPX_INTF_HSYNC_CTL, (hsyncPeriod << 16) | p->HSync);
    Q2Q_DPX_WR(m->Intf0, Q2Q_DPX_INTF_VSYNC_PERIOD, vsyncPeriod * hsyncPeriod);
    Q2Q_DPX_WR(m->Intf0, Q2Q_DPX_INTF_VSYNC_PULSE, p->VSync * hsyncPeriod);
    Q2Q_DPX_WR(m->Intf0, Q2Q_DPX_INTF_DISPLAY_HCTL, activeHctl);                   /* dp_intf: display_hctl = active_hctl */
    Q2Q_DPX_WR(m->Intf0, Q2Q_DPX_INTF_DISP_V_START, displayVStart);
    Q2Q_DPX_WR(m->Intf0, Q2Q_DPX_INTF_DISP_V_END, displayVEnd);
    Q2Q_DPX_WR(m->Intf0, Q2Q_DPX_INTF_ACTIVE_HCTL, activeHctl);
    Q2Q_DPX_WR(m->Intf0, Q2Q_DPX_INTF_ACT_V_START, activeVStart);
    Q2Q_DPX_WR(m->Intf0, Q2Q_DPX_INTF_ACT_V_END, activeVEnd);
    Q2Q_DPX_WR(m->Intf0, Q2Q_DPX_INTF_BORDER_COLOR, 0);
    Q2Q_DPX_WR(m->Intf0, Q2Q_DPX_INTF_UNDERFLOW, 0);
    Q2Q_DPX_WR(m->Intf0, Q2Q_DPX_INTF_HSYNC_SKEW, 0);
    Q2Q_DPX_WR(m->Intf0, Q2Q_DPX_INTF_POLARITY, (p->VSyncNeg << 1) | p->HSyncNeg);
    Q2Q_DPX_WR(m->Intf0, Q2Q_DPX_INTF_FRAME_LINE_EN, 0x3);
    Q2Q_DPX_WR(m->Intf0, Q2Q_DPX_INTF_CONFIG, cfg);
    Q2Q_DPX_WR(m->Intf0, Q2Q_DPX_INTF_PANEL_FORMAT, 0x3U | (0x3U << 2) | (0x3U << 4) | (0x21U << 8));   /* COLOR_8BIT x3 */
    Q2Q_DPX_WR(m->Intf0, Q2Q_DPX_INTF_CONFIG2, (1U << 4) | (wide ? 1U : 0U));       /* DATA_HCTL_EN, DATABUS_WIDEN */
    Q2Q_DPX_WR(m->Intf0, Q2Q_DPX_INTF_DISP_DATA_HCTL, ((hsyncStartX + p->Width - 1) << 16) | hsyncStartX);
    Q2Q_DPX_WR(m->Intf0, Q2Q_DPX_INTF_ACT_DATA_HCTL, 0);
}

/* PASSIVE_LEVEL. First image = a solid colour from the LM4 border, no pipe and no buffer: CTL2 drives LM4 -> PP4 -> INTF0.
 * level = one 12-bit value used for the three colour components (a grey): the kernel names them only color_0..color_3
 * (struct sde_mdss_color), so which register field is R, G or B is NOT known and is not guessed here; color_3 is written 0xFFF.
 * Requires m->Free and the pixel clock of this mode running (S6). */
static BOOLEAN q2q_dpx_mdp_start_border(Q2Q_DPX_MDP_CTX *m, const Q2Q_DPX_MODE *p, ULONG level, BOOLEAN wide)
{
    ULONG c = level & 0xFFFU;
    if (!m->Free || m->Running || p->Width > 2560) return FALSE;
    /* mixer: size, not a right mixer, border colour (sde_hw_lm_setup_border_color: color_0 | color_1 << 16, color_2 | color_3 << 16) */
    Q2Q_DPX_WR(m->Lm4, Q2Q_DPX_LM_OUT_SIZE, (p->Height << 16) | p->Width);
    Q2Q_DPX_WR(m->Lm4, Q2Q_DPX_LM_OP_MODE, m->Lm4OpMode & ~0x80000000U);
    Q2Q_DPX_WR(m->Lm4, Q2Q_DPX_LM_BORDER_COLOR_0, c | (c << 16));
    Q2Q_DPX_WR(m->Lm4, Q2Q_DPX_LM_BORDER_COLOR_1, c | (0xFFFU << 16));
    /* interface: PP4 feeds INTF0 (sde_hw_intf_bind_pingpong_blk), timing */
    Q2Q_DPX_WR(m->Intf0, Q2Q_DPX_INTF_MUX, (m->Intf0Mux & ~0xFU) | 4U);
    q2q_dpx_intf0_timing(m, p, wide);
    /* controller: sde_hw_ctl_intf_cfg_v1 (video), no pipe staged -> border out */
    Q2Q_DPX_WR(m->Ctl2, Q2Q_DPX_CTL_TOP, 0xF0000000U);
    Q2Q_DPX_WR(m->Ctl2, Q2Q_DPX_CTL_WB_ACTIVE, 0);
    Q2Q_DPX_WR(m->Ctl2, Q2Q_DPX_CTL_CWB_ACTIVE, 0);
    Q2Q_DPX_WR(m->Ctl2, Q2Q_DPX_CTL_INTF_ACTIVE, Q2Q_DPX_INTF0_BIT);
    Q2Q_DPX_WR(m->Ctl2, Q2Q_DPX_CTL_CDM_ACTIVE, 0);
    Q2Q_DPX_WR(m->Ctl2, Q2Q_DPX_CTL_MERGE_3D_ACTIVE, 0);
    Q2Q_DPX_WR(m->Ctl2, Q2Q_DPX_CTL_INTF_MASTER, 0);
    Q2Q_DPX_WR(m->Ctl2, Q2Q_DPX_CTL_FETCH_ACTIVE, 0);
    Q2Q_DPX_WR(m->Ctl2, Q2Q_DPX_CTL_LAYER_LM4, Q2Q_DPX_CTL_BORDER_OUT);
    Q2Q_DPX_WR(m->Ctl2, Q2Q_DPX_CTL_LAYER_EXT_LM4, 0);
    Q2Q_DPX_WR(m->Ctl2, Q2Q_DPX_CTL_LAYER_EXT2_LM4, 0);
    Q2Q_DPX_WR(m->Ctl2, Q2Q_DPX_CTL_LAYER_EXT3_LM4, 0);
    /* sde_hw_ctl_trigger_flush_v1: the per-interface register first, then CTL_FLUSH; then the timing engine */
    Q2Q_DPX_WR(m->Ctl2, Q2Q_DPX_CTL_INTF_FLUSH, Q2Q_DPX_INTF0_BIT);
    Q2Q_DPX_WR(m->Ctl2, Q2Q_DPX_CTL_FLUSH, Q2Q_DPX_FLUSH_INTF | Q2Q_DPX_FLUSH_LM4 | Q2Q_DPX_FLUSH_CTL);
    Q2Q_DPX_WR(m->Intf0, Q2Q_DPX_INTF_TIMING_EN, 1);
    m->Running = TRUE;
    return TRUE;
}

/* PASSIVE_LEVEL, once running. Second image = a real buffer through DMA0 on LM4. Nothing about the pixel format or the blend is
 * chosen here, both are CLONED at run time from what shows the inner panel today:
 *   - pipe format registers from VIG0 (the firmware's 32 bpp configuration that the KMD scans out);
 *   - blend registers from the LM0 stage VIG0 sits on. CTL0 LAYER(LM0) bits 2:0 = f = stage + 1 (sde_hw_ctl.c mixer config,
 *     SDE_STAGE_BASE = 0); the blend registers of stage s >= 1 are at qcom,sde-mixer-blend-op-off[s - 1] = 0x20 + 0x18 * (s - 1)
 *     (DT line 25455; OP +0, +4 and +8 cover both sde_hw_lm_setup_blend_config variants). They go to LM4 stage 1 (offset 0x20)
 *     and DMA0 is staged there (field value 2 at bits 20:18). The base stage is not used: the kernel never stages a plane on it.
 * pa/pitch describe a contiguous Width x Height buffer below 4 GB. Returns FALSE without writing when VIG0 is not on a blend stage. */
static BOOLEAN q2q_dpx_mdp_show_dma0(Q2Q_DPX_MDP_CTX *m, const Q2Q_DPX_MODE *p, ULONG pa, ULONG pitch, ULONG *seen)
{
    ULONG size = (p->Height << 16) | p->Width, f, src, i;
    if (!m->Running) return FALSE;
    f = Q2Q_DPX_RD(m->Ctl0, 0x00) & 0x7U;                                  /* CTL_LAYER(LM_0), VIG0 field */
    *seen = f;
    if (f < 2) return FALSE;
    src = 0x20U + 0x18U * (f - 2);
    for (i = 0; i < 3; ++i) Q2Q_DPX_WR(m->Lm4, 0x20U + 4 * i, Q2Q_DPX_RD(m->Lm0, src + 4 * i));
    Q2Q_DPX_WR(m->Dma0, 0x30, Q2Q_DPX_RD(m->Vig0, 0x30));                  /* SSPP_SRC_FORMAT */
    Q2Q_DPX_WR(m->Dma0, 0x34, Q2Q_DPX_RD(m->Vig0, 0x34));                  /* SSPP_SRC_UNPACK_PATTERN */
    Q2Q_DPX_WR(m->Dma0, 0x38, Q2Q_DPX_RD(m->Vig0, 0x38));                  /* SSPP_SRC_OP_MODE */
    Q2Q_DPX_WR(m->Dma0, 0x00, size);                                       /* SSPP_SRC_SIZE */
    Q2Q_DPX_WR(m->Dma0, 0x08, 0);                                          /* SSPP_SRC_XY */
    Q2Q_DPX_WR(m->Dma0, 0x0C, size);                                       /* SSPP_OUT_SIZE */
    Q2Q_DPX_WR(m->Dma0, 0x10, 0);                                          /* SSPP_OUT_XY */
    Q2Q_DPX_WR(m->Dma0, 0x24, pitch & 0xFFFFU);                            /* SSPP_SRC_YSTRIDE0, plane 0 */
    Q2Q_DPX_WR(m->Dma0, 0x14, pa);                                         /* SSPP_SRC0_ADDR */
    Q2Q_DPX_WR(m->Ctl2, Q2Q_DPX_CTL_FETCH_ACTIVE, Q2Q_DPX_FETCH_DMA0);
    Q2Q_DPX_WR(m->Ctl2, Q2Q_DPX_CTL_LAYER_LM4, Q2Q_DPX_CTL_BORDER_OUT | (2U << Q2Q_DPX_LAYER_DMA0_SHIFT));
    Q2Q_DPX_WR(m->Ctl2, Q2Q_DPX_CTL_FLUSH, Q2Q_DPX_FLUSH_DMA0 | Q2Q_DPX_FLUSH_LM4 | Q2Q_DPX_FLUSH_CTL);
    return TRUE;
}

/* Any IRQL once q2q_dpx_mdp_show_dma0() returned TRUE: another buffer of the same geometry (what a flip will do in S8). */
static VOID q2q_dpx_mdp_point_dma0(Q2Q_DPX_MDP_CTX *m, ULONG pa)
{
    Q2Q_DPX_WR(m->Dma0, 0x14, pa);
    Q2Q_DPX_WR(m->Ctl2, Q2Q_DPX_CTL_FLUSH, Q2Q_DPX_FLUSH_DMA0);
}

/* PASSIVE_LEVEL. Stop: timing engine off first (sde_encoder_phys_vid_disable), then everything back as the snapshot found it. */
static VOID q2q_dpx_mdp_stop(Q2Q_DPX_MDP_CTX *m)
{
    if (!m->Running) return;
    Q2Q_DPX_WR(m->Intf0, Q2Q_DPX_INTF_TIMING_EN, 0);
    Q2Q_DPX_WR(m->Ctl2, Q2Q_DPX_CTL_FETCH_ACTIVE, m->Ctl2Fetch);
    Q2Q_DPX_WR(m->Ctl2, Q2Q_DPX_CTL_LAYER_LM4, m->Ctl2LayerLm4);
    Q2Q_DPX_WR(m->Ctl2, Q2Q_DPX_CTL_INTF_ACTIVE, m->Ctl2IntfActive);
    Q2Q_DPX_WR(m->Ctl2, Q2Q_DPX_CTL_TOP, m->Ctl2Top);
    Q2Q_DPX_WR(m->Intf0, Q2Q_DPX_INTF_MUX, m->Intf0Mux);
    Q2Q_DPX_WR(m->Dma0, 0x14, 0);
    Q2Q_DPX_WR(m->Lm4, Q2Q_DPX_LM_OUT_SIZE, m->Lm4OutSize);
    Q2Q_DPX_WR(m->Lm4, Q2Q_DPX_LM_OP_MODE, m->Lm4OpMode);
    m->Running = FALSE;
}

static VOID q2q_dpx_mdp_unmap(Q2Q_DPX_MDP_CTX *m)
{
    if (m->Ctl0) MmUnmapIoSpace((PVOID)m->Ctl0, 0x200);
    if (m->Ctl1) MmUnmapIoSpace((PVOID)m->Ctl1, 0x200);
    if (m->Ctl2) MmUnmapIoSpace((PVOID)m->Ctl2, 0x200);
    if (m->Lm4) MmUnmapIoSpace((PVOID)m->Lm4, 0x200);
    if (m->Intf0) MmUnmapIoSpace((PVOID)m->Intf0, 0x300);
    if (m->Dma0) MmUnmapIoSpace((PVOID)m->Dma0, 0x100);
    if (m->Lm0) MmUnmapIoSpace((PVOID)m->Lm0, 0x200);
    if (m->Vig0) MmUnmapIoSpace((PVOID)m->Vig0, 0x100);
    RtlZeroMemory(m, sizeof(*m));
}

#endif
