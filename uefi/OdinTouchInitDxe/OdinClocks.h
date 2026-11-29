/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * OdinClocks - SM8350 GCC register programming for the clocks this port needs, as a transport
 * independent layer over a 32-bit register interface. Offsets are GCC-relative; the GCC window
 * is 0x100000 size 0x1f0000 ("qcom,gcc@100000", compatible "qcom,lahaina-gcc"), so a caller maps
 * that block and passes offsets into it.
 *
 * Source: Inkypen79/kernel_xiaomi_odin @ lineage-23.2, drivers/clk/qcom/ (gcc-lahaina.c,
 * clk-rcg2.c, clk-branch.c/h, clk-regmap.c, gdsc.h, gdsc-regulator.c, reset.c) plus
 * include/dt-bindings/clock/qcom,gcc-lahaina.h. Every offset and bit quoted by file:line in the
 * comments. Note two things this generation does NOT have, because later kernels do and copying
 * them would silently do nothing: the CMD_SRC 0x1c4 / CFG_SRC 0x1c8 RCG layout, and any
 * GCC_*_GDSC dt-binding ids (the power domains here are DT "qcom,gdsc" nodes addressed directly).
 */
#ifndef ODIN_CLOCKS_H
#define ODIN_CLOCKS_H

#include <stdint.h>

/* ---- GCC window --------------------------------------------------------------- */
#define OG_GCC_BASE 0x100000u          /* [V] lahaina.dtsi:2347-2354 reg = <0x100000 0x1f0000> */
#define OG_GCC_SIZE 0x1f0000u          /* [V] same; the driver's regmap max_register is 0x9c100 */

/* ---- shared clock-on (vote) registers ----------------------------------------- */
/* [V] gcc-lahaina.c: 40 branches put their enable_reg in one of these four words. */
#define OG_VOTE_52000 0x52000u
#define OG_VOTE_52008 0x52008u         /* QUPv3 wrapper 1 core, AHB and SER branches */
#define OG_VOTE_52010 0x52010u
#define OG_VOTE_52018 0x52018u         /* GPLLs: BIT(0) gpll0, BIT(4) gpll4, BIT(9) gpll9 */

/* Branch CFG status bits. [V] clk-branch.c:45-69. */
#define OG_BRANCH_CLK_OFF   (1u << 31) /* set means still halted */
#define OG_BRANCH_HW_GATING (1u << 1)  /* hwcg bit in the same CFG register */
#define OG_BRANCH_CLK_DIS   (1u << 22)
#define OG_BRANCH_FORCE_MEM (1u << 14)
#define OG_BRANCH_NOC_FSM_SHIFT 28
#define OG_BRANCH_NOC_FSM_MASK  0x7u
#define OG_BRANCH_NOC_FSM_ON    0x2u

/* RCG2 register layout in this tree. [V] clk-rcg2.c:24-50 and the debug list at 492-515. */
#define OG_RCG_CMD_OFF   0x0u
#define OG_RCG_CFG_OFF   0x4u
#define OG_RCG_M_OFF     0x8u
#define OG_RCG_N_OFF     0xcu
#define OG_RCG_D_OFF     0x10u
#define OG_RCG_CMD_DFSR  0x14u
#define OG_RCG_CMD_UPDATE     (1u << 0)
#define OG_RCG_CMD_ROOT_EN    (1u << 1)
#define OG_RCG_CMD_ROOT_OFF   (1u << 31)
#define OG_RCG_CFG_SRC_SHIFT  8
#define OG_RCG_CFG_MODE_SHIFT 12
#define OG_RCG_CFG_HW_CTRL    (1u << 20)   /* set when the RCG was built with HW_CLK_CTRL_MODE */
#define OG_RCG_CFG_DUAL_EDGE  (2u << 12)   /* CFG_MODE_DUAL_EDGE */
#define OG_RCG_POLL_LIMIT     500u         /* [V] clk-rcg2.c:110-133, 500 x 1 us */
#define OG_BRANCH_POLL_LIMIT  200u         /* [V] clk-branch.c:71-100, 200 x 1 us */

/* GDSC. [V] gdsc-regulator.c:33-46,234-321 and gdsc.c:18-46: the domain register is the node's
 * own address, CFG sits four bytes above it, enable clears SW_COLLAPSE and ready is PWR_ON. */
#define OG_GDSCR_HW_CONTROL   (1u << 1)
#define OG_GDSCR_SW_COLLAPSE  (1u << 0)
#define OG_GDSCR_PWR_ON       (1u << 31)
#define OG_GDSCR_RETAIN_FF    (1u << 11)
#define OG_GDSC_CFG_OFF       0x4u
#define OG_GDSC_TIMEOUT_US    500u

/* Reset behaviour. [V] reset.c:14-22,33: assert BIT(bit) or the explicit bitmask, udelay, then
 * deassert. Every GCC reset entry in gcc-lahaina.c uses bit 0 (BLK_ARES). */
#define OG_RESET_ARES_BIT     0u
#define OG_RESET_UDelay_US    1u

/* ---- QUPv3 wrapper 1 and serial engine 11 ------------------------------------- */
/* Block pattern quoted from gcc-lahaina.c: wrapper base = its BCR, +0x4 M_AHB branch CFG,
 * +0x8 S_AHB branch CFG, SER n branch CFG = base + 0xc + 0x130n, SER n cmd_rcgr = base +
 * 0x10 + 0x130n (verified with the s0..s4 halt registers 0x1800c/0x1813c/0x1826c/0x1839c/0x184cc
 * at :2893,2911,2929,2947,2965 and cmd 0x183a0 for S3 at :1126). */
#define OG_QUP1_BASE       0x18000u   /* [V] GCC_QUPV3_WRAPPER_1_BCR id 18 */
#define OG_QUP1_M_AHB_CFG  0x18004u   /* [V] derived from the block pattern; the two AHB branches
                                       * have no struct in this driver, see the note below */
#define OG_QUP1_S_AHB_CFG  0x18008u   /* [V] derived, same note */
#define OG_QUP1_SER_CFG(n) (OG_QUP1_BASE + 0xcu + 0x130u * (n))
#define OG_QUP1_SER_RCG(n) (OG_QUP1_BASE + 0x10u + 0x130u * (n))
#define OG_SE11_SER_INDEX  3u         /* [V] S3 branch CFG 0x1839c, RCG cmd 0x183a0 */
#define OG_SE11_CFG        0x1839cu   /* [V] gcc-lahaina.c:2947 */
#define OG_SE11_RCG        0x183a0u   /* [V] gcc-lahaina.c:1126 */
#define OG_SE11_VOTE_BIT   25u        /* [V] gcc-lahaina.c:2950-2951, enable_reg 0x52008 */
#define OG_QUP1_CORE_VOTE_BIT      19u /* [V] :2880 region, halt 0x23138 */
#define OG_QUP1_CORE_2X_VOTE_BIT   18u /* [V] :2867 region, halt 0x23240/0x23140 pair */
#define OG_QUP1_CORE_CFG       0x23138u
#define OG_QUP1_CORE_2X_CFG    0x23140u
#define OG_M_AHB_VOTE_BIT      20u    /* [V] probe writes 0x52008 raw at :4384 */
#define OG_S_AHB_VOTE_BIT      21u    /* [V] :4385 */

/* dt-binding ids, for cross-checking only. [V] qcom,gcc-lahaina.h. */
#define OG_ID_QUPV3_WRAP1_CORE_2X  98u
#define OG_ID_QUPV3_WRAP1_CORE     99u
#define OG_ID_QUPV3_WRAP1_S3       106u
#define OG_ID_QUPV3_WRAP1_S3_SRC   107u
#define OG_ID_QUPV3_WRAP_1_M_AHB   128u
#define OG_ID_QUPV3_WRAP_1_S_AHB   129u
#define OG_ID_UFS_CARD_AHB         140u
#define OG_ID_UFS_CARD_AXI         141u
#define OG_ID_UFS_CARD_AXI_SRC     142u
#define OG_ID_UFS_CARD_ICE_CORE    144u
#define OG_ID_GPU_CFG_AHB           43u

/* ---- parent clocks and rates -------------------------------------------------- */
/* [V] xo 19.2 MHz (clk-rcg2.c:65-70 cxo_f, gcc-lahaina.c:800); GPLL0 main 600 MHz and its even
 * postdiv 300 MHz (derived from the cited tables: F(100000000, MAIN, 6) and F(75000000, EVEN, 4)). */
#define OG_RATE_XO_HZ        19200000u
#define OG_RATE_GPLL0_HZ     600000000u
#define OG_RATE_GPLL0_EVEN_HZ 300000000u
#define OG_SRC_XO            0u        /* [V] gcc_parent_map_0: P_BI_TCXO */
#define OG_SRC_GPLL0_MAIN    1u        /* [V] cfg 1 */
#define OG_SRC_GPLL0_EVEN    6u        /* [V] cfg 6 */

/* Rate table entries used by this port, verbatim from gcc-lahaina.c:797-810 (SER) and
 * :1414-1452 (UFS). Each entry is the frequency, the selected parent cfg value and the
 * half-integer pre divider h (stored as pre_div = 2h-1), plus m and n. */
struct og_rate {
    uint32_t hz;
    uint32_t src;
    uint32_t pre_div;   /* the 2h-1 form the register takes: F()'s third argument is h, and
                         * clk-rcg.h:10 stores pre_div = 2*h - 1 */
    uint32_t m;
    uint32_t n;
    unsigned mnd_width; /* 16 for the SER RCGs, 8 for UFS AXI, 0 where M/N/D are never written */
};

/* [V] ftbl_gcc_qupv3_wrap0_s0_clk_src, the table the S3 RCG actually uses. */
static const struct og_rate og_ser_rates[] = {
    {   7372800u, OG_SRC_GPLL0_EVEN, 1u,  384u, 15625u, 16u },
    {  14745600u, OG_SRC_GPLL0_EVEN, 1u,  768u, 15625u, 16u },
    {  19200000u, OG_SRC_XO,         1u,    0u,     0u, 16u },
    {  29491200u, OG_SRC_GPLL0_EVEN, 1u, 1536u, 15625u, 16u },
    {  32000000u, OG_SRC_GPLL0_EVEN, 1u,    8u,    75u, 16u },
    {  48000000u, OG_SRC_GPLL0_EVEN, 1u,    4u,    25u, 16u },
    {  64000000u, OG_SRC_GPLL0_EVEN, 1u,   16u,    75u, 16u },
    {  75000000u, OG_SRC_GPLL0_EVEN, 7u,    0u,     0u, 16u },
    {  80000000u, OG_SRC_GPLL0_EVEN, 1u,    4u,    15u, 16u },
    {  96000000u, OG_SRC_GPLL0_EVEN, 1u,    8u,    25u, 16u },
    { 100000000u, OG_SRC_GPLL0_MAIN, 11u,   0u,     0u, 16u },
};

/* [V] ftbl_gcc_ufs_card_axi_clk_src: m and n are zero throughout, so M/N/D stay untouched. */
static const struct og_rate og_ufs_axi_rates[] = {
    {  25000000u, OG_SRC_GPLL0_EVEN, 23u, 0u, 0u, 8u },
    {  75000000u, OG_SRC_GPLL0_EVEN,  7u, 0u, 0u, 8u },
    { 150000000u, OG_SRC_GPLL0_MAIN,  7u, 0u, 0u, 8u },
    { 300000000u, OG_SRC_GPLL0_MAIN,  3u, 0u, 0u, 8u },
};

/* ---- UFS and GPU blocks ------------------------------------------------------- */
/* [V] gcc-lahaina.c:2655-3460 region and the reset map at :4248-4286. */
#define OG_UFS_CARD_BCR      0x75000u   /* id 24 */
#define OG_UFS_CARD_GDSC     0x75004u   /* [V] lahaina.dtsi:2563-2649; equals BCR + 4 */
#define OG_UFS_AHB_CFG       0x75018u   /* [V] :3265-3271 */
#define OG_UFS_AXI_CFG       0x75010u   /* [V] :3280-3286 */
#define OG_UFS_AXI_RCG       0x75024u   /* [V] :1423 */
#define OG_UFS_ICE_CFG       0x75064u   /* [V] :3320-3326 */
#define OG_UFS_ICE_RCG       0x7506cu    /* [V] :1455 */
#define OG_UFS_RESET_ID      24u
#define OG_GPU_CFG_AHB_CFG   0x71004u   /* [V] :2233-2242, CLK_IS_CRITICAL */
#define OG_GPU_BCR           0x71000u   /* [V] reset id 2 */
#define OG_GPU_CC_BASE       0x3d90000u /* [V] gpucc-lahaina.c / lahaina.dtsi:2391-2399 */
#define OG_GPU_CX_GDSC       0x3d9106cu /* [V] lahaina.dtsi:2652-2667, hw-ctrl 0x3d91540 */
#define OG_GPU_GX_GDSC       0x3d9100cu /* [V] lahaina.dtsi:2679-2690, sw-reset 0x3d91008,
                                         * domain-addr 0x3d9158c */
#define OG_GPU_GMU_RCG       (OG_GPU_CC_BASE + 0x1120u) /* [V] gpucc-lahaina.c:175-176 */

/* ---- UFS PHY (the board's eUFS; NOT the card family) ---------------------------
 * [V] lahaina.dtsi:3038-3080 ufshc@1d84000 requests GCC_UFS_PHY_* clocks with
 *     freq-table-hz 75000000/300000000, phys = <&ufsphy_mem>. The card family
 *     (0x75xxx) belongs to an external slot and must not be used here.
 * [V] gcc-lahaina.c: these branches use the self-contained form, enable_reg == halt_reg
 *     with BIT(0) (and BIT(1) for the hardware-controlled twin), not the shared 0x52008
 *     vote word that the QUPv3 branches use. */
#define OG_UFS_PHY_BCR        0x77000u   /* [V] gcc-lahaina.c:4274 reset map */
#define OG_UFS_PHY_GDSC       0x77004u   /* [V] BCR + 4, matching the observed pattern */
#define OG_UFS_PHY_AXI_CFG    0x77010u   /* [V] :3508-3519 */
#define OG_UFS_PHY_AHB_CFG    0x77018u   /* [V] :3494-3500 */
#define OG_UFS_PHY_TX_SYM_CFG 0x7701cu    /* [V] :3665-3673 */
#define OG_UFS_PHY_RX_SYM0_CFG 0x77020u  /* [V] :3629-3637 */
#define OG_UFS_PHY_AXI_RCG    0x77024u   /* [V] :1532, mnd_width 8 */
#define OG_UFS_PHY_ICE_CFG    0x77064u   /* [V] :3320-3326 region for the phy family */
#define OG_UFS_PHY_ICE_RCG    0x7706cu    /* [V] :1455 region, mnd_width 0 */
#define OG_UFS_PHY_UNIPRO_RCG 0x77084u    /* [V] :1606, mnd_width 0 */
#define OG_UFS_PHY_UNIPRO_CFG 0x7705cu    /* [V] :3683-3689 */
#define OG_UFS_PHY_RX_SYM1_CFG 0x770b8u   /* [V] :3647-3655 */
#define OG_UFS_PHY_AGGRE_CFG  0x770ccu    /* [V] :1894-1904 */
#define OG_BRANCH_FORCE_MEM   (1u << 14)   /* [V] probe writes it into the ICE branch CFG */

/* [V] ftbl_gcc_ufs_card_ice_core_clk_src, reused by the phy family's ICE and UNIPRO RCGs. */
static const struct og_rate og_ufs_ice_rates[] = {
    {  75000000u, OG_SRC_GPLL0_EVEN,  7u, 0u, 0u, 0u },
    { 150000000u, OG_SRC_GPLL0_MAIN,  7u, 0u, 0u, 0u },
    { 300000000u, OG_SRC_GPLL0_MAIN,  3u, 0u, 0u, 0u },
};

/* ---- register interface ------------------------------------------------------- */
struct og_io {
    void *ctx;
    uint32_t (*rd)(void *ctx, uint32_t offset);
    void (*wr)(void *ctx, uint32_t offset, uint32_t value);
    void (*delay_us)(void *ctx, unsigned us);
};

#define OG_OK             0
#define OG_ERR_PARAM   (-22)
#define OG_ERR_TIMEOUT (-110)
#define OG_ERR_HWCTRL  (-95)   /* the branch or domain is under hardware control, refuse */
#define OG_ERR_NOSUCHRATE (-19)

/* Bit math that the port gets wrong without a test: the vote registers are read-modify-write
 * words shared with other masters, so the code sets one bit and never touches the rest. */
static inline uint32_t og_vote_set(uint32_t value, unsigned bit) { return value | (1u << bit); }
static inline uint32_t og_vote_clear(uint32_t value, unsigned bit) { return value & ~(1u << bit); }

/* Register encodings derived by the same arithmetic the driver uses (clk-rcg2.c:426-473):
 * N = ~(n - m), D = ~(clamp(n, m, 2*(n - m))), both masked to mnd_width bits. */
int og_rcg_cfg(const struct og_rate *rate, int hw_ctrl, uint32_t *cfg,
               uint32_t *m, uint32_t *n, uint32_t *d);
int og_rate_lookup(const struct og_rate *table, unsigned count, uint32_t requested_hz,
                   const struct og_rate **out);
int og_branch_is_halted(uint32_t status);
int og_gdscr_is_on(uint32_t status);

/* Sequences, each mirroring one driver path. */
int og_enable_branch(struct og_io *io, uint32_t cfg_reg, uint32_t mask);
int og_vote_enable(struct og_io *io, uint32_t vote_reg, unsigned bit, uint32_t cfg_reg);
int og_rcg_set_rate(struct og_io *io, uint32_t cmd_rcgr, const struct og_rate *rate, int hw_ctrl);
int og_gdsc_enable(struct og_io *io, uint32_t gdscr, uint32_t timeout_us);
int og_reset_pulse(struct og_io *io, uint32_t bcr, unsigned bit);

/* The one this port needs first: power up serial engine 11 for odin's touch controller.
 * The vendor selects 7372800 Hz for a 7 MHz request (CEIL policy), or 14745600 Hz when the
 * controller runs double oversampling; pass the rate you want and the table lookup rounds up. */
int og_se11_enable(struct og_io *io, uint32_t requested_hz, int double_oversampling);

/* Power up the board's eUFS clock tree: the PHY power domain, then the AHB, AXI, aggregate,
 * UNIPRO, ICE and lane-symbol branches. target_hz picks the shared AXI/ICE rate (75 or 300 MHz
 * are what the device tree asks for). Returns the first failure. */
int og_ufs_phy_enable(struct og_io *io, uint32_t target_hz);

#endif /* ODIN_CLOCKS_H */
