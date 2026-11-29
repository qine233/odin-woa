/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* OdinClocks implementation. See OdinClocks.h for the citations behind every offset. */
#include "OdinClocks.h"

#include <stddef.h>

#define OG_MASK(width) ((width) >= 32u ? 0xFFFFFFFFu : ((1u << (width)) - 1u))

int og_branch_is_halted(uint32_t status) { return (status & OG_BRANCH_CLK_OFF) != 0u; }
int og_gdscr_is_on(uint32_t status) { return (status & OG_GDSCR_PWR_ON) != 0u; }

static uint32_t og_clamp(uint32_t value, uint32_t low, uint32_t high) {
    if (value < low) return low;
    if (value > high) return high;
    return value;
}

int og_rate_lookup(const struct og_rate *table, unsigned count, uint32_t requested_hz,
                   const struct og_rate **out) {
    /* [V] clk_rcg2_determine_rate uses the CEIL policy and qcom_find_freq returns the lowest
     * entry at or above the request (clk-rcg2.c:377-383, common.c:36-49). */
    const struct og_rate *best = NULL;

    if (table == NULL || out == NULL || count == 0u) {
        return OG_ERR_PARAM;
    }
    for (unsigned i = 0; i < count; i++) {
        if (table[i].hz >= requested_hz && (best == NULL || table[i].hz < best->hz)) {
            best = &table[i];
        }
    }
    if (best == NULL) {
        return OG_ERR_NOSUCHRATE;
    }
    *out = best;
    return OG_OK;
}

int og_rcg_cfg(const struct og_rate *rate, int hw_ctrl, uint32_t *cfg, uint32_t *m,
               uint32_t *n, uint32_t *d) {
    uint32_t mask, nv = 0, dv = 0, mode = 0;

    if (rate == NULL || cfg == NULL) {
        return OG_ERR_PARAM;
    }
    mask = OG_MASK(rate->mnd_width);

    /* [V] clk-rcg2.c:426-473. */
    if (rate->mnd_width != 0u && rate->m != 0u && rate->n != 0u) {
        nv = (~(rate->n - rate->m)) & mask;
        dv = (~og_clamp(rate->n, rate->m, 2u * (rate->n - rate->m))) & mask;
        mode = (rate->m != rate->n) ? OG_RCG_CFG_DUAL_EDGE : (1u << OG_RCG_CFG_MODE_SHIFT);
    }
    *cfg = (rate->pre_div & 0x1fu)
         | (rate->src << OG_RCG_CFG_SRC_SHIFT)
         | mode
         | (hw_ctrl ? OG_RCG_CFG_HW_CTRL : 0u);
    if (m != NULL) { *m = rate->m & mask; }
    if (n != NULL) { *n = nv; }
    if (d != NULL) { *d = dv; }
    return OG_OK;
}

static int og_poll(struct og_io *io, uint32_t reg, uint32_t mask, uint32_t expect,
                   unsigned limit_us) {
    for (unsigned i = 0; i < limit_us; i++) {
        if ((io->rd(io->ctx, reg) & mask) == expect) {
            return OG_OK;
        }
        if (io->delay_us != NULL) {
            io->delay_us(io->ctx, 1);
        }
    }
    return OG_ERR_TIMEOUT;
}

int og_enable_branch(struct og_io *io, uint32_t cfg_reg, uint32_t mask) {
    uint32_t value;
    if (io == NULL || io->rd == NULL || io->wr == NULL || mask == 0u) {
        return OG_ERR_PARAM;
    }
    value = io->rd(io->ctx, cfg_reg);
    io->wr(io->ctx, cfg_reg, value | mask);           /* [V] clk-regmap.c:51-63 */
    return og_poll(io, cfg_reg, OG_BRANCH_CLK_OFF, 0u, OG_BRANCH_POLL_LIMIT);
}

int og_vote_enable(struct og_io *io, uint32_t vote_reg, unsigned bit, uint32_t cfg_reg) {
    if (io == NULL || io->rd == NULL || io->wr == NULL || bit > 31u) {
        return OG_ERR_PARAM;
    }
    io->wr(io->ctx, vote_reg, og_vote_set(io->rd(io->ctx, vote_reg), bit));
    return og_enable_branch(io, cfg_reg, 1u << 0);
}

int og_rcg_set_rate(struct og_io *io, uint32_t cmd_rcgr, const struct og_rate *rate, int hw_ctrl) {
    uint32_t cfg, m, n, d;
    int ret;

    if (io == NULL || io->rd == NULL || io->wr == NULL || rate == NULL) {
        return OG_ERR_PARAM;
    }
    if ((ret = og_rcg_cfg(rate, hw_ctrl, &cfg, &m, &n, &d)) != OG_OK) {
        return ret;
    }
    if (rate->mnd_width != 0u && rate->m != 0u && rate->n != 0u) {
        io->wr(io->ctx, cmd_rcgr + OG_RCG_M_OFF, m);
        io->wr(io->ctx, cmd_rcgr + OG_RCG_N_OFF, n);
        io->wr(io->ctx, cmd_rcgr + OG_RCG_D_OFF, d);
    }
    io->wr(io->ctx, cmd_rcgr + OG_RCG_CFG_OFF, cfg);
    io->wr(io->ctx, cmd_rcgr + OG_RCG_CMD_OFF,
           io->rd(io->ctx, cmd_rcgr + OG_RCG_CMD_OFF) | OG_RCG_CMD_UPDATE);
    /* [V] clk-rcg2.c:110-133: poll CMD_UPDATE to zero, 500 attempts at one microsecond. */
    return og_poll(io, cmd_rcgr + OG_RCG_CMD_OFF, OG_RCG_CMD_UPDATE, 0u, OG_RCG_POLL_LIMIT);
}

int og_gdsc_enable(struct og_io *io, uint32_t gdscr, uint32_t timeout_us) {
    uint32_t value;

    if (io == NULL || io->rd == NULL || io->wr == NULL || timeout_us == 0u) {
        return OG_ERR_PARAM;
    }
    value = io->rd(io->ctx, gdscr);
    /* [V] gdsc-regulator.c:234-239 refuses a domain that hardware owns. */
    if ((value & OG_GDSCR_HW_CONTROL) != 0u) {
        return OG_ERR_HWCTRL;
    }
    io->wr(io->ctx, gdscr, value & ~OG_GDSCR_SW_COLLAPSE);   /* :319-321 */
    return og_poll(io, gdscr, OG_GDSCR_PWR_ON, OG_GDSCR_PWR_ON, timeout_us);
}

int og_reset_pulse(struct og_io *io, uint32_t bcr, unsigned bit) {
    uint32_t mask;
    if (io == NULL || io->rd == NULL || io->wr == NULL || bit > 31u) {
        return OG_ERR_PARAM;
    }
    mask = 1u << bit;                                        /* [V] reset.c:33 */
    io->wr(io->ctx, bcr, io->rd(io->ctx, bcr) | mask);
    if (io->delay_us != NULL) {
        io->delay_us(io->ctx, OG_RESET_UDelay_US);           /* reset.c:14-22 */
    }
    io->wr(io->ctx, bcr, io->rd(io->ctx, bcr) & ~mask);
    return OG_OK;
}

int og_se11_enable(struct og_io *io, uint32_t requested_hz, int double_oversampling) {
    const struct og_rate *rate;
    uint32_t want;
    int ret;

    if (io == NULL || requested_hz == 0u) {
        return OG_ERR_PARAM;
    }
    /* [V] spi-msm-geni.c:273-297 asks for speed_hz * oversampling; oversampling is 1 unless the
     * QUPv3 hardware version reports major 1 minor 0 (:1312-1313). */
    want = double_oversampling ? requested_hz * 2u : requested_hz;
    if ((ret = og_rate_lookup(og_ser_rates, sizeof og_ser_rates / sizeof og_ser_rates[0],
                              want, &rate)) != OG_OK) {
        return ret;
    }
    /* AHB clocks first: the serial engine register access needs both bus legs. */
    if ((ret = og_vote_enable(io, OG_VOTE_52008, OG_M_AHB_VOTE_BIT, OG_QUP1_M_AHB_CFG)) != OG_OK) {
        return ret;
    }
    if ((ret = og_vote_enable(io, OG_VOTE_52008, OG_S_AHB_VOTE_BIT, OG_QUP1_S_AHB_CFG)) != OG_OK) {
        return ret;
    }
    if ((ret = og_vote_enable(io, OG_VOTE_52008, OG_QUP1_CORE_2X_VOTE_BIT,
                              OG_QUP1_CORE_2X_CFG)) != OG_OK) {
        return ret;
    }
    if ((ret = og_vote_enable(io, OG_VOTE_52008, OG_QUP1_CORE_VOTE_BIT, OG_QUP1_CORE_CFG)) != OG_OK) {
        return ret;
    }
    /* All the wrapper 1 RCGs were built with HW_CLK_CTRL_MODE (gcc-lahaina.c:1139). */
    if ((ret = og_rcg_set_rate(io, OG_SE11_RCG, rate, 1)) != OG_OK) {
        return ret;
    }
    return og_vote_enable(io, OG_VOTE_52008, OG_SE11_VOTE_BIT, OG_SE11_CFG);
}

static int og_ufs_lookup(uint32_t hz, const struct og_rate **out) {
    return og_rate_lookup(og_ufs_axi_rates, sizeof og_ufs_axi_rates / sizeof og_ufs_axi_rates[0],
                          hz, out);
}

static int og_ufs_ice_lookup(uint32_t hz, const struct og_rate **out) {
    return og_rate_lookup(og_ufs_ice_rates, sizeof og_ufs_ice_rates / sizeof og_ufs_ice_rates[0],
                          hz, out);
}

int og_ufs_phy_enable(struct og_io *io, uint32_t target_hz) {
    const struct og_rate *axi, *ice;
    int ret;

    if (io == NULL || target_hz == 0u) {
        return OG_ERR_PARAM;
    }
    if ((ret = og_ufs_lookup(target_hz, &axi)) != OG_OK) {
        return ret;
    }
    if ((ret = og_ufs_ice_lookup(axi->hz, &ice)) != OG_OK) {
        return ret;
    }
    if ((ret = og_gdsc_enable(io, OG_UFS_PHY_GDSC, OG_GDSC_TIMEOUT_US)) != OG_OK) {
        return ret;
    }
    /* Bus fabric first, then the controller clocks, as the host driver's ordering expects. */
    if ((ret = og_enable_branch(io, OG_UFS_PHY_AHB_CFG, 1u << 0)) != OG_OK) {
        return ret;
    }
    if ((ret = og_rcg_set_rate(io, OG_UFS_PHY_AXI_RCG, axi, 1)) != OG_OK) {
        return ret;
    }
    if ((ret = og_enable_branch(io, OG_UFS_PHY_AXI_CFG, 1u << 0)) != OG_OK) {
        return ret;
    }
    if ((ret = og_enable_branch(io, OG_UFS_PHY_AGGRE_CFG, 1u << 0)) != OG_OK) {
        return ret;
    }
    if ((ret = og_rcg_set_rate(io, OG_UFS_PHY_UNIPRO_RCG, ice, 1)) != OG_OK) {
        return ret;
    }
    if ((ret = og_enable_branch(io, OG_UFS_PHY_UNIPRO_CFG, 1u << 0)) != OG_OK) {
        return ret;
    }
    if ((ret = og_rcg_set_rate(io, OG_UFS_PHY_ICE_RCG, ice, 1)) != OG_OK) {
        return ret;
    }
    if ((ret = og_enable_branch(io, OG_UFS_PHY_ICE_CFG, 1u << 0)) != OG_OK) {
        return ret;
    }
    if ((ret = og_enable_branch(io, OG_UFS_PHY_TX_SYM_CFG, 1u << 0)) != OG_OK) {
        return ret;
    }
    if ((ret = og_enable_branch(io, OG_UFS_PHY_RX_SYM0_CFG, 1u << 0)) != OG_OK) {
        return ret;
    }
    if ((ret = og_enable_branch(io, OG_UFS_PHY_RX_SYM1_CFG, 1u << 0)) != OG_OK) {
        return ret;
    }
    /* [V] the GCC probe sets FORCE_MEM_CORE_ON in the ICE branch register alongside the gate. */
    io->wr(io->ctx, OG_UFS_PHY_ICE_CFG,
           io->rd(io->ctx, OG_UFS_PHY_ICE_CFG) | OG_BRANCH_FORCE_MEM);
    return OG_OK;
}
