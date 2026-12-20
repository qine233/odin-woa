/* SPDX-License-Identifier: GPL-2.0-only
 * q2q DP (USB-C video) register map, 2026-11-28. DESIGN SKELETON: not included by any build, nothing calls it, never run.
 *
 * Every address and bit below is copied from the phone's own kernel (src/android_kernel_samsung_q2q, commit 754466a064a3) or from
 * a block the KMD already reads on the device. Nothing is inferred from another SoC. "[R]" = already read at runtime by the KMD.
 *
 * Sources:
 *   DT   arch/arm64/boot/dts/vendor/qcom/display/lahaina-sde.dtsi:21-52 (sde_dp reg/reg-names), lahaina-usb.dtsi:130-152,
 *        lahaina-regulators.dtsi:972 (refgen), firmware/dt/live-twrp-bitj.dts:25387-25458 (MDSS block offsets), :30064-30089
 *   CLK  drivers/clk/qcom/dispcc-lahaina.c (halt_reg / cmd_rcgr), gcc-lahaina.c, clk-rcg2.c:25-45, clk-branch.c:46
 *   GDSC drivers/clk/qcom/gdsc-regulator.c:30-36
 *   DP   techpack/display/msm/dp/dp_reg.h, dp_catalog.c, dp_catalog_v420.c, dp_catalog.h:15-24
 *   SDE  techpack/display/msm/sde/sde_hw_ctl.c, sde_hw_intf.c, sde_hw_lm.c, sde_hw_sspp.c
 *   TLMM drivers/pinctrl/qcom/pinctrl-lahaina.c:20-52
 */
#ifndef Q2Q_DPX_REGS
#define Q2Q_DPX_REGS

/* ---- clock controllers ---- */
#define Q2Q_DPX_GCC                 0x00100000ULL
#define Q2Q_DPX_GCC_DISP_AHB_CBCR   0x27004U    /* gcc_disp_ahb_clk: the bus clock of DISP_CC and MDSS registers */
#define Q2Q_DPX_GCC_USB3_PHY_AUX    0x0F054U    /* gcc_usb3_prim_phy_aux_clk      (same offsets in qcpep8350.sys) */
#define Q2Q_DPX_GCC_USB3_PHY_COMAUX 0x0F058U    /* gcc_usb3_prim_phy_com_aux_clk */
#define Q2Q_DPX_GCC_USB3_PHY_PIPE   0x0F05CU    /* gcc_usb3_prim_phy_pipe_clk (BRANCH_HALT_DELAY: its source is the PHY PLL) */
#define Q2Q_DPX_GCC_USB3_PHY_BCR    0x50000U    /* GCC_USB3_PHY_PRIM_BCR      bit 0 = block in reset */
#define Q2Q_DPX_GCC_USB3PHY_PHY_BCR 0x50004U    /* GCC_USB3PHY_PHY_PRIM_BCR */
#define Q2Q_DPX_GCC_USB3_DP_PHY_BCR 0x50008U    /* GCC_USB3_DP_PHY_PRIM_BCR */

#define Q2Q_DPX_DISPCC              0x0AF00000ULL
#define Q2Q_DPX_CC_AHB_CBCR         0x207CU     /* disp_cc_mdss_ahb_clk */
#define Q2Q_DPX_CC_DP_LINK_CBCR     0x2040U     /* disp_cc_mdss_dp_link_clk */
#define Q2Q_DPX_CC_DP_LINK_INTF_CBCR 0x2044U    /* disp_cc_mdss_dp_link_intf_clk */
#define Q2Q_DPX_CC_DP_PIXEL_CBCR    0x204CU     /* disp_cc_mdss_dp_pixel_clk */
#define Q2Q_DPX_CC_DP_AUX_CBCR      0x2054U     /* disp_cc_mdss_dp_aux_clk */
#define Q2Q_DPX_CC_DP_LINK_RCGR     0x2174U     /* disp_cc_mdss_dp_link_clk_src : parent_map_0 {TCXO 0, DP_PHY_PLL_LINK 1, VCO_DIV 2} */
#define Q2Q_DPX_CC_DP_PIXEL_RCGR    0x21A8U     /* disp_cc_mdss_dp_pixel_clk_src: parent_map_0, MND */
#define Q2Q_DPX_CC_DP_AUX_RCGR      0x21D8U     /* disp_cc_mdss_dp_aux_clk_src  : parent_map_1 {TCXO 0}, 19.2 MHz, div 1 */
#define Q2Q_DPX_CC_MDSS_GDSCR       0x3000U     /* disp_cc_mdss_core_gdsc */
/* clk-branch.c / clk-rcg2.c / gdsc-regulator.c */
#define Q2Q_DPX_CBCR_ENABLE         0x00000001U
#define Q2Q_DPX_CBCR_CLK_OFF        0x80000000U
#define Q2Q_DPX_RCG_CMD_UPDATE      0x00000001U
#define Q2Q_DPX_RCG_CMD_ROOT_OFF    0x80000000U
#define Q2Q_DPX_RCG_CFG             0x4U        /* SRC_DIV bits 4:0 (2*div-1), SRC_SEL bits 10:8 */
#define Q2Q_DPX_GDSC_PWR_ON         0x80000000U
#define Q2Q_DPX_GDSC_SW_COLLAPSE    0x00000001U

/* ---- DP controller (sde_dp reg) ---- */
#define Q2Q_DPX_DP_AHB              0x0AE90000ULL   /* 0x0dc */
#define Q2Q_DPX_DP_AUX              0x0AE90200ULL   /* 0x0c0 */
#define Q2Q_DPX_DP_LINK             0x0AE90400ULL   /* 0x508 */
#define Q2Q_DPX_DP_P0               0x0AE91000ULL   /* 0x094 */
/* dp_ahb */
#define Q2Q_DPX_DP_HW_VERSION       0x00U
#define Q2Q_DPX_DP_SW_RESET         0x10U
#define Q2Q_DPX_DP_PHY_CTRL         0x14U
#define Q2Q_DPX_DP_CLK_CTRL         0x18U
#define Q2Q_DPX_DP_CLK_ACTIVE       0x1CU
#define Q2Q_DPX_DP_INTR_STATUS      0x20U
#define Q2Q_DPX_DP_INTR_STATUS2     0x24U
/* DP_INTR_STATUS: status bit n, ack bit n+1, mask bit n+2 (dp_catalog.c:28-35, 475-479) */
#define Q2Q_DPX_INTR_AUX_I2C_DONE   0x00000008U
#define Q2Q_DPX_INTR_WRONG_ADDR     0x00000040U
#define Q2Q_DPX_INTR_TIMEOUT        0x00000200U
#define Q2Q_DPX_INTR_NACK_DEFER     0x00001000U
#define Q2Q_DPX_INTR_WRONG_DATA_CNT 0x00008000U
#define Q2Q_DPX_INTR_I2C_NACK       0x00040000U
#define Q2Q_DPX_INTR_I2C_DEFER      0x00200000U
#define Q2Q_DPX_INTR_PLL_UNLOCKED   0x01000000U
#define Q2Q_DPX_INTR_AUX_ERROR      0x08000000U
#define Q2Q_DPX_INTR_STATUS1_ALL    (Q2Q_DPX_INTR_AUX_I2C_DONE | Q2Q_DPX_INTR_WRONG_ADDR | Q2Q_DPX_INTR_TIMEOUT | Q2Q_DPX_INTR_NACK_DEFER | \
                                     Q2Q_DPX_INTR_WRONG_DATA_CNT | Q2Q_DPX_INTR_I2C_NACK | Q2Q_DPX_INTR_I2C_DEFER | Q2Q_DPX_INTR_PLL_UNLOCKED | \
                                     Q2Q_DPX_INTR_AUX_ERROR)
/* dp_aux */
#define Q2Q_DPX_AUX_CTRL            0x30U       /* bit 0 enable, bit 1 reset */
#define Q2Q_DPX_AUX_DATA            0x34U       /* bit 31 INDEX_WRITE, data in bits 15:8, bit 0 read */
#define Q2Q_DPX_AUX_TRANS_CTRL      0x38U       /* bit 8 i2c, bit 9 go, bit 10 no address, bit 11 no stop */
#define Q2Q_DPX_AUX_TIMEOUT_COUNT   0x3CU
#define Q2Q_DPX_AUX_LIMITS          0x40U
#define Q2Q_DPX_AUX_STATUS          0x44U

/* ---- QMP combo PHY, DP part (needs L1 0.912 V + L6 1.2 V + refgen; never read before those are proven) ---- */
#define Q2Q_DPX_REFGEN              0x088E7000ULL   /* refgen-regulator@88e7000, 0x84 */
#define Q2Q_DPX_REFGEN_BIAS_EN      0x08U       /* bits 2:0: 7 enable, 6 disable (drivers/regulator/refgen.c:19-22) */
#define Q2Q_DPX_REFGEN_BG_CTRL      0x14U       /* bits 2:1: 6 enable, 4 disable */
#define Q2Q_DPX_REFGEN_PWRDWN_CTRL5 0x80U
#define Q2Q_DPX_USB3_DP_COM         0x088E8000ULL   /* usb3_dp_com, 0x20 */
#define Q2Q_DPX_COM_PHY_MODE_CTRL   0x00U
#define Q2Q_DPX_COM_SW_RESET        0x04U
#define Q2Q_DPX_COM_POWER_DOWN_CTRL 0x08U
#define Q2Q_DPX_COM_SWI_CTRL        0x0CU
#define Q2Q_DPX_COM_TYPEC_CTRL      0x10U       /* 0x02 = CC1, 0x03 = CC2 (dp_catalog_ctrl_usb_reset) */
#define Q2Q_DPX_COM_RESET_OVRD_CTRL 0x1CU
#define Q2Q_DPX_DP_PLL              0x088EA000ULL   /* dp_pll (QSERDES COM), 0x200 */
#define Q2Q_DPX_PLL_BIAS_EN_CLKBUFLR_EN 0x44U
#define Q2Q_DPX_DP_PHY              0x088EAA00ULL   /* dp_phy, 0x200 */
#define Q2Q_DPX_PHY_REVISION_ID0    0x00U       /* ID0..ID3 at 0x00,0x04,0x08,0x0C */
#define Q2Q_DPX_PHY_CFG             0x10U
#define Q2Q_DPX_PHY_PD_CTL          0x18U
#define Q2Q_DPX_PHY_MODE            0x1CU
#define Q2Q_DPX_PHY_AUX_CFG0        0x20U       /* CFG0..CFG9 at 0x20..0x44 */
#define Q2Q_DPX_PHY_AUX_INT_MASK    0x54U       /* v420 */
#define Q2Q_DPX_PHY_AUX_INT_CLEAR   0x58U       /* v420 */
#define Q2Q_DPX_PHY_AUX_INT_STATUS  0xD8U       /* v420 */
#define Q2Q_DPX_PHY_STATUS          0xDCU
/* qcom,aux-cfgN-settings of the q2q device tree (firmware/dt/live-twrp-bitj.dts:30064-30073): first value of each LUT */
static const UCHAR Q2qDpxAuxCfg[10] = { 0x00, 0x13, 0xA4, 0x00, 0x0A, 0x26, 0x0A, 0x03, 0xB7, 0x03 };

/* ---- TLMM [R]: base + 0x1000 * gpio; CTL at +0 (pull 1:0, mux 5:2, drive 8:6, OE bit 9), IO at +4 (in bit 0, out bit 1) ---- */
#define Q2Q_DPX_TLMM                0x0F100000ULL
#define Q2Q_DPX_GPIO_AUX_SEL        15U         /* qcom,aux-sel-gpio: 0 = CC1, 1 = CC2 (secdp_power_set_gpio) */
#define Q2Q_DPX_GPIO_AUX_EN         16U         /* qcom,aux-en-gpio: 0 = on, 1 = off */
#define Q2Q_DPX_GPIO_CC_DIR         81U         /* qcom,usbplug-cc-gpio: input from the MAX77705 */

/* ---- MDSS blocks for the external path (base 0xAE00000 + qcom,sde-*-off). Inner panel = CTL0/LM0-1/PP0-1/INTF1, cover = CTL1/LM2-3/
 * PP2-3/INTF2 [R, wddm56/65/71/76 probes]: NEVER written from this file. ---- */
#define Q2Q_DPX_MDP_DMA0            0x0AE25000ULL   /* [R] read as all zero */
#define Q2Q_DPX_MDP_CTL2            0x0AE18000ULL
#define Q2Q_DPX_MDP_LM4             0x0AE49000ULL
#define Q2Q_DPX_MDP_PP4             0x0AE6E000ULL
#define Q2Q_DPX_MDP_INTF0           0x0AE35000ULL   /* qcom,sde-intf-type "dp"; 0xAE36000 is INTF1 = the inner panel */

static volatile ULONG *q2q_dpx_map(ULONGLONG address, SIZE_T bytes)
{
    PHYSICAL_ADDRESS pa;
    pa.QuadPart = (LONGLONG)address;
    return (volatile ULONG *)MmMapIoSpaceEx(pa, bytes, PAGE_READWRITE | PAGE_NOCACHE);
}
#define Q2Q_DPX_RD(base, off)       READ_REGISTER_ULONG((base) + ((off) >> 2))
#define Q2Q_DPX_WR(base, off, v)    WRITE_REGISTER_ULONG((base) + ((off) >> 2), (v))

#endif
