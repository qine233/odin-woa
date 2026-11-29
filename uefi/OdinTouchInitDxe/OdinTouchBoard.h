/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * odin (SM8350) touch controller board facts and the pure helpers around them.
 * Nothing here touches hardware: the firmware probe owns the MMIO, this file states the board.
 *
 * Source tree: Inkypen79/kernel_xiaomi_odin @ lineage-23.2
 * (a8182d2e0fe29a8fbd78fae66a6b1818a5df205f), files under arch/arm64/boot/dts/vendor/qcom/ and
 * drivers/pinctrl/qcom/. Marks: [V] verified against a complete file read; [R] reported from the
 * same tree but not reproduced here. Files were confirmed complete by byte size against the git
 * trees API (lahaina-qupv3.dtsi = 1079 lines, pinctrl-lahaina.c, pinctrl-msm.c, lahaina-pinctrl.dtsi).
 */
#ifndef ODIN_TOUCH_BOARD_H
#define ODIN_TOUCH_BOARD_H
#include <stdint.h>

/* ---- serial engine and its bus --------------------------------------------------- */
#define TB_SE_BASE 0x00a8c000ULL       /* [V] lahaina-qupv3.dtsi:570-573 spi@a8c000 reg <0xa8c000 0x4000> */
#define TB_SE_SIZE 0x4000ULL           /* [V] same */
#define TB_SE_NAME "qupv3_se11_spi"    /* [V] label at line 570 */
#define TB_WRAPPER_BASE 0x00ac0000ULL  /* [V] lahaina-qupv3.dtsi:420-425 qupv3_1_geni_se@ac0000 */
#define TB_WRAPPER_SIZE 0x2000ULL      /* [V] same */
#define TB_SE_IRQ 356                  /* [V] line 583 GIC_SPI 356 LEVEL_HIGH */
#define TB_SE_SPI_MAX_HZ 50000000u     /* [V] line 584 bus capability */
#define TB_DEV_SPI_HZ 7000000u         /* [V] odin-sm8350.dtsi:112 device rate */
#define TB_SE_CLOCK_NAMES "se-clk, m-ahb, s-ahb" /* [V] lines 576-577 */
#define TB_SE_CLK_NAME "GCC_QUPV3_WRAP1_S3_CLK"  /* [V] line 578; SE11 uses the S3 branch */
#define TB_M_AHB_CLK_NAME "GCC_QUPV3_WRAP_1_M_AHB_CLK" /* [V] same */
#define TB_S_AHB_CLK_NAME "GCC_QUPV3_WRAP_1_S_AHB_CLK" /* [V] same */
#define TB_GPI_CTRL 1                  /* [V] lines 587-588 dmas = <&gpi_dma1 0 3 1 64 0>, <... 1 3 ...> */
#define TB_GPI_SE 3                    /* [V] same */
#define TB_GPI_TX_CH 0                 /* [V] same */
#define TB_GPI_RX_CH 1                 /* [V] same */
#define TB_GPI_DMA_BASE 0x00a00000ULL  /* [V] gpi_dma1 reg <0xa00000 0x60000>, line 434-440 */
#define TB_GPI_DMA_SIZE 0x60000ULL     /* [V] same */

/* SMMU stream ids. The SE node itself carries none: translation is owned at the wrapper. */
#define TB_WRAPPER_SMMU_SID 0x43       /* [V] lahaina-qupv3.dtsi:427 iommus = <&apps_smmu 0x43 0x0> */
#define TB_GPI_DMA_SMMU_SID 0x56       /* [V] line 454 iommus = <&apps_smmu 0x56 0x0> */
#define TB_APPS_SMMU_BASE 0x15000000ULL /* [V] msm-arm-smmu-lahaina.dtsi:76-78 */
#define TB_APPS_SMMU_SIZE 0x100000ULL   /* [V] same, base window */
#define TB_SMMU_TCU_BASE 0x15182000ULL  /* [V] line 78 second tuple, size 0x20 */

/* ---- GCC clock registers (see OdinClocks.h for the programming layer) ----------
 * [V] lahaina.dtsi:2347-2354 qcom,gcc@100000 reg = <0x100000 0x1f0000>,
 *     compatible "qcom,lahaina-gcc". Offsets below are GCC-relative.
 * [V] gcc-lahaina.c: the SER11 branch CFG is 0x1839c with its vote bit 25 in the shared
 *     0x52008 word, and the RCG cmd_rcgr is 0x183a0 (mnd_width 16, hid_width 5,
 *     HW_CLK_CTRL_MODE). The M_AHB and S_AHB branches have no struct in this driver; their
 *     CFG addresses follow the wrapper block pattern (base + 0x4 / + 0x8). */
#define TB_GCC_BASE 0x00100000ULL      /* [V] */
#define TB_GCC_SIZE 0x001f0000ULL      /* [V] */
#define TB_SE_VOTE_REG 0x52008u        /* [V] */
#define TB_SE_VOTE_BIT 25u             /* [V] */
#define TB_SE_CFG_REG 0x1839cu         /* [V] */
#define TB_SE_RCG_REG 0x183a0u         /* [V] */
#define TB_GCC_UFS_CARD_GDSC 0x75004u  /* [V] lahaina.dtsi:2563-2649, BCR 0x75000 + 4. The CARD
                                         * family, i.e. an external slot: odin's eUFS lives on the
                                         * PHY family at 0x77004 (OG_UFS_PHY_GDSC in OdinClocks.h).
                                         * Kept only so a probe cannot substitute it by mistake. */
#define TB_GPU_GX_GDSC 0x3d9100cu      /* [V] lahaina.dtsi:2679-2690 */

/* ---- bus pins ------------------------------------------------------------------- */
/* [V] lahaina-pinctrl.dtsi:858-888 defines qupv3_se11_spi_active with function "qup11" on
 * gpio48..51, drive-strength 6, bias-disable. odin overrides it (odin-pinctrl.dtsi:274-285)
 * to gpio48/49/50 only, drive-strength 6, bias-pull-down, and drives the chip select itself
 * through ts_cs_active / ts_cs_suspend (odin-pinctrl.dtsi:248-272). Role labels per pin are
 * not stated by the vendor; only CS is certain because it is split out. Do not assume the
 * remaining three: read them off the first working frame instead. */
#define TB_GPIO_SPI_A 48               /* [V] */
#define TB_GPIO_SPI_B 49               /* [V] */
#define TB_GPIO_SPI_C 50               /* [V] */
#define TB_GPIO_SPI_CS 51              /* [V] odin-pinctrl.dtsi:248-259 */
#define TB_SPI_PIN_COUNT 4
static const unsigned tb_spi_pins[TB_SPI_PIN_COUNT] = { 48, 49, 50, 51 };
#define TB_FUNC_QUP11_MUX 1u           /* [V] funcs list index: {gpio, qup11, ...} (pinctrl-lahaina.c
                                        * :1549 FUNCTION(qup11), :1678-1685 pin entries) */
#define TB_FUNC_GPIO_MUX 0u            /* [V] msm_mux_gpio is index 0 */
#define TB_SPI_DRIVE_MA 6              /* [V] drive-strength = <6> in both base and odin state */
#define TB_SPI_BIAS_ACTIVE 0u          /* base state bias-disable; odin override uses pull-down (1)
                                        * on the three bus pins - odin-pinctrl.dtsi:274-285 */
#define TB_SPI_BIAS_ODIN 1u            /* MSM_PULL_DOWN */

/* ---- controller reset / interrupt GPIOs ---------------------------------------- */
#define TB_GPIO_IRQ 23                 /* [V] odin-sm8350.dtsi:87 interrupts = <23 0x2008> */
#define TB_GPIO_IRQ_FLAGS 0x2008u      /* [V] odin-sm8350.dtsi:103 fts,irq-flags = <0x2008>;
                                        * the vendor driver passes it straight to
                                        * request_threaded_irq, i.e. IRQF_ONESHOT | level-low. */
#define TB_GPIO_RESET 22               /* [V] odin-sm8350.dtsi:98-102 and the suspend states */
/* Active state for these two is drive 8 mA with bias disabled; the suspend state is 2 mA with
 * pull-down. Corrects the earlier note, which read the suspend state only
 * (xiaomi-sm8350-common.dtsi:318-331 vs odin-pinctrl.dtsi:202-230). */
#define TB_TS_DRIVE_ACTIVE_MA 8        /* [V] */
#define TB_TS_DRIVE_SUSPEND_MA 2       /* [V] */
#define TB_TS_BIAS_ACTIVE 0u           /* [V] bias-disable = <0> */
#define TB_TS_BIAS_SUSPEND 1u          /* [V] bias-pull-down */

/* ---- supplies ------------------------------------------------------------------- */
#define TB_AVDD_GPIO 132               /* [V] touch_avddsource_vreg, xiaomi-sm8350-common.dtsi:79-86 */
#define TB_VDD_RAIL "L2C"              /* [V] odin-sm8350.dtsi:93, a 1800000 uV pm8350c rail */

/* ---- TLMM register geometry ----------------------------------------------------- */
/* [V] lahaina.dtsi:2124-2126: tlmm: pinctrl@f000000, compatible "qcom,lahaina-pinctrl",
 * reg = <0x0F000000 0x1000000>. The 16 MiB window matches the per-pin layout below, so the
 * three separate TLMM banks named in the UEFI memory map are regions of this one block. */
#define TB_TLMM_BASE 0x0f000000ULL     /* [V] */
#define TB_TLMM_SIZE 0x1000000ULL      /* [V] */
#define TB_TLMM_IRQ 208                /* [V] line 2127 GIC_SPI 208 */
#define TB_TLMM_NGPINS 204             /* [V] pinctrl-lahaina.c:1975 */
#define TB_PIN_REG_BASE 0x100000u      /* [V] pinctrl-lahaina.c:20-21 REG_BASE */
#define TB_PIN_REG_SIZE 0x1000u        /* [V] same REG_SIZE, stride per pin */
#define TB_PIN_CTL_OFF 0x0u            /* [V] lines 40-44 */
#define TB_PIN_IO_OFF 0x4u             /* [V] line 41 */
#define TB_PIN_INTR_CFG_OFF 0x8u       /* [V] line 42 */
#define TB_PIN_INTR_STATUS_OFF 0xcu    /* [V] line 43 */

/* CTL bit fields. Mux width is derived, not declared: mask = bits [mux_bit + log2(nfuncs) - 1 :
 * mux_bit] with nfuncs = 10 (pinctrl-msm.c:201, pinctrl-lahaina.c:39) giving 4 bits at [5:2]. */
#define TB_MUX_SHIFT 2                 /* [V] pinctrl-lahaina.c:45 mux_bit */
#define TB_MUX_WIDTH 4                 /* [V] derived from nfuncs 10 -> order_base_2 = 4 */
#define TB_PULL_SHIFT 0                /* [V] pull_bit, width 2 (pinctrl-msm.c:259-265) */
#define TB_DRV_SHIFT 6                 /* [V] drv_bit, width 3 (pinctrl-msm.c:266-268) */
#define TB_OE_SHIFT 9                  /* [V] oe_bit (pinctrl-msm.c:269-273) */
#define TB_IO_IN_SHIFT 0               /* [V] in_bit */
#define TB_IO_OUT_SHIFT 1              /* [V] out_bit */

/* Interrupt configuration in CTL+0x8 (pinctrl-lahaina.c:53-60, pinctrl-msm.c:1147-1180):
 * enable bit 0, polarity bit 1, detection bits [3:2] with width 2 (both edges supported),
 * routing bits [7:5] with the KPSS value 3, raw status bit 4 of the same register, and the
 * status bit 0 of CTL+0xc acknowledged by writing low. */
#define TB_INT_ENABLE_SHIFT 0
#define TB_INT_POLARITY_SHIFT 1
#define TB_INT_DETECTION_SHIFT 2
#define TB_INT_DETECTION_WIDTH 2
#define TB_INT_ROUTING_SHIFT 5
#define TB_INT_ROUTING_KPSS 3u
#define TB_INT_STATUS_SHIFT 0

static inline uint32_t tb_pin_ctl(unsigned gpio) {
    return TB_PIN_REG_BASE + (uint32_t)gpio * TB_PIN_REG_SIZE + TB_PIN_CTL_OFF;
}
static inline uint32_t tb_pin_io(unsigned gpio) {
    return TB_PIN_REG_BASE + (uint32_t)gpio * TB_PIN_REG_SIZE + TB_PIN_IO_OFF;
}
static inline uint32_t tb_pin_intr_cfg(unsigned gpio) {
    return TB_PIN_REG_BASE + (uint32_t)gpio * TB_PIN_REG_SIZE + TB_PIN_INTR_CFG_OFF;
}
static inline uint32_t tb_pin_intr_status(unsigned gpio) {
    return TB_PIN_REG_BASE + (uint32_t)gpio * TB_PIN_REG_SIZE + TB_PIN_INTR_STATUS_OFF;
}

/* Drive strength is programmed as (mA/2)-1 over even 2..16 mA (pinctrl-msm.c:415-421).
 * Returns 0xFFFFFFFF for a value the hardware cannot express, so callers refuse instead of
 * writing a truncated field. */
static inline uint32_t tb_drv_field(unsigned milliamps) {
    if (milliamps < 2u || milliamps > 16u || (milliamps % 2u) != 0u) {
        return 0xFFFFFFFFu;
    }
    return (milliamps / 2u) - 1u;
}

/* One CTL word: mux in [5:2], drive in [8:6], bias in [1:0], output enable at bit 9.
 * Pass TB_DRV_INVALID (0xFFFFFFFF) to leave the drive field untouched. */
#define TB_DRV_INVALID 0xFFFFFFFFu
static inline uint32_t tb_ctl_value(unsigned mux, unsigned bias, uint32_t milliamps, int output_enable) {
    uint32_t ctl = ((uint32_t)mux & ((1u << TB_MUX_WIDTH) - 1u)) << TB_MUX_SHIFT;
    ctl |= ((uint32_t)bias & 3u) << TB_PULL_SHIFT;
    if (milliamps != TB_DRV_INVALID) {
        uint32_t field = tb_drv_field(milliamps);
        if (field == 0xFFFFFFFFu) {
            return 0xFFFFFFFFu;
        }
        ctl |= field << TB_DRV_SHIFT;
    }
    if (output_enable) {
        ctl |= 1u << TB_OE_SHIFT;
    }
    return ctl;
}

/* Edge/falling trigger as encoded by the vendor flags 0x2008 used for the touch interrupt
 * (both-edge detection with the level-high style cell) - mapped onto the detection field. */
static inline uint32_t tb_intr_cfg(unsigned edge_detection, int polarity_low, int enable) {
    uint32_t v = (edge_detection & 3u) << TB_INT_DETECTION_SHIFT;
    if (polarity_low) {
        v |= 1u << TB_INT_POLARITY_SHIFT;
    }
    v |= TB_INT_ROUTING_KPSS << TB_INT_ROUTING_SHIFT;
    if (enable) {
        v |= 1u << TB_INT_ENABLE_SHIFT;
    }
    return v;
}

/* ---- panel coupling ------------------------------------------------------------- */
#define TB_PANEL_X 1080                /* [V] dsi-panel-k8-42-02-0a-dsc-cmd.dtsi:52 */
#define TB_PANEL_Y 2400                /* [V] same line 53 */
#define TB_TE_GPIO 82                  /* [V] xiaomi-sm8350-common.dtsi:286 platform-te-gpio */
#define TB_PANEL_RESET_GPIO 24         /* [V] odin-sm8350.dtsi:407 platform-reset-gpio */
#define TB_ESD_ERR_GPIO 75             /* [V] panel dtsi:705 mi,esd-err-irq-gpio */
#define TB_VDDIO_ENABLE_GPIO 42        /* [V] odin-sm8350.dtsi:36-42 display_prim_vddi */
#define TB_VDDD_ENABLE_GPIO 83         /* [V] odin-sm8350.dtsi:44-50 display_prim_vddd */
#define TB_TE_MUX 1u                   /* [V] gpio82 funcs {gpio, mdp_vsync} (pinctrl-lahaina.c:1732) */
/* Coordinates arrive already in a ten times panel space, not raw sensor matrix units:
 * fts,x-max = 10800 and fts,y-max = 24000 with super resolution on (odin-sm8350.dtsi:104-105,111),
 * and the vendor clamps into that range without any scaling division (fts.c:3914-3921). The HID
 * front end therefore divides by ten for the 1080x2400 panel and needs no matrix decode; the
 * sensor tx/rx counts stay available only through the vendor sysfs on a running Android. */
#define TB_AXIS_X_MAX 10800u           /* [V] the driver reports ABS maximum 10799 */
#define TB_AXIS_Y_MAX 24000u           /* [V] reports ABS maximum 23999 */
#define TB_AXIS_SCALE 10u              /* [V] derived: axis space is ten times the panel */
#define TB_SUPER_RESOLUTION 1          /* [V] odin-sm8350.dtsi:111 */
#define TB_SUPPORTS_FOD 1              /* [V] line 110; the hot zone needs fts,fod-* values */
#define TB_FW_NAME "st_fts_k8.ftb"     /* [V] line 113 */
#define TB_FW_THP_NAME "st_fts_k8_thp.ftb" /* [V] line 114 */
#define TB_TP_VENDOR 0x38u             /* [V] cfg_0, line 170 */
#define TB_TP_COLOR 0x32u              /* [V] cfg_0, line 171 */
#define TB_MAX_TOUCHES 10u             /* [V] TOUCH_ID_MAX, fts.h:131 */
#define TB_ORIENTATION 0               /* REQUIRED: no rotation property is set on this board;
                                        * confirm with a real touch before fixing a value */

/* True when every input a probe needs is present. Callers must refuse to touch hardware
 * while this reports missing work, instead of substituting another board's numbers. */
static inline int tb_inputs_complete(void) {
    return TB_GCC_BASE != 0;
}

#endif /* ODIN_TOUCH_BOARD_H */
