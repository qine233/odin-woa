/* SPDX-License-Identifier: GPL-2.0-only
 * q2q DP step S6c (2026-11-28): the stream on a trained link = transfer unit, CONFIGURATION_CTRL, MISC, Mvid/Nvid, MSA timing,
 * SEND_VIDEO, and the controller's own test pattern. Never run. Built only into the wddm136port_dpx5 miniport, behind DpxTrial = 5
 * (q2q_wddm_dp_trial5_dpx.inc).
 * Needs q2q_wddm_dp_regs_dpx.inc, _clk_, _aux_, _phy_ and _link_dpx.inc (a link trained by q2q_dpx_link_setup).
 *
 * Transcribed from the phone's kernel (754466a064a3):
 *   include/drm/drm_fixed.h:72-186   the 32.32 fixed point helpers, same operations in the same order
 *   dp_panel.c:162-239, 330-1021     struct tu_algo_data, _tu_param_compare, dp_panel_update_tu_timings, _tu_valid_boundary_calc,
 *                                    _dp_calc_boundary, _dp_calc_extra_bytes, _dp_panel_calc_tu
 *   dp_panel.c:1023-1100             dp_panel_calc_tu_parameters, dp_panel_config_tr_unit
 *   dp_panel.c:2258-2378             dp_panel_tpg_config, dp_panel_config_timing
 *   dp_panel.c:2971-3052, 3098-3135  dp_panel_config_ctrl, _config_misc, _config_msa, dp_panel_hw_cfg (the order)
 *   dp_catalog.c                     dp_catalog_panel_config_misc, _update_transfer_unit, _config_ctrl, _config_dto, _tpg_cfg,
 *                                    _dsc_cfg (what it writes with DSC off), _timing_cfg, dp_catalog_ctrl_state_ctrl, _mainlink_ready
 *   dp_ctrl.c:896-935, 1029-1033, 1361-1412   dp_ctrl_enable_stream_clocks, dp_ctrl_send_video, dp_ctrl_stream_on (the order)
 *   dp_display.c:2557-2560           the test pattern is switched on AFTER stream_on
 *   dp_reg.h                         every offset below
 *
 * Fixed inputs of this transcription, so the branches for other values are NOT here (each one is named where it was left out):
 *   pixel_enc = 444 (the kernel passes 444 always, dp_panel.c:1042), dsc_en = 0, fec_en = 0, async_en = 0, one stream (no MST).
 * DIFFERENCE from the kernel, on purpose: the VSC SDP colorimetry packet is not sent and MISC1 bit 6 stays 0, also for a sink that
 * announces VSC support; colorimetry then travels in MISC0 (default RGB), which every sink has to accept.
 * OPEN, not settled by reading: with qcom,widebus-enable the kernel halves the pixel clock and doubles Mvid, and its test pattern
 * path then writes INTF_CONFIG = 0 (wide bus bit cleared) while the clock stays halved. Whether the pattern is right in that state
 * was never observed. `wide` is therefore a parameter: TRUE = what the phone's kernel does.
 */
#ifndef Q2Q_DPX_VIDEO
#define Q2Q_DPX_VIDEO

/* ---------------------------------------------------------------- 32.32 fixed point (drm_fixed.h) ---- */
static int q2q_fx_2int(LONGLONG a) { return (int)(a >> 32); }
static int q2q_fx_ceil(LONGLONG a) { return (a > 0) ? q2q_fx_2int(a + 0xFFFFFFFFLL) : q2q_fx_2int(a - 0xFFFFFFFFLL); }

static unsigned q2q_fx_msb(LONGLONG a)
{
    unsigned shift, sign = (unsigned)((a >> 63) & 1);
    for (shift = 62; shift > 0; --shift)
        if ((unsigned)((a >> shift) & 1) != sign) return shift;
    return 0;
}

static LONGLONG q2q_fx_mul(LONGLONG a, LONGLONG b)
{
    unsigned shift = q2q_fx_msb(a) + q2q_fx_msb(b);
    LONGLONG result;
    if (shift > 61) { shift = shift - 61; a >>= (shift >> 1) + (shift & 1); b >>= shift >> 1; } else shift = 0;
    result = a * b;
    if (shift > 32) return result << (shift - 32);
    if (shift < 32) return result >> (32 - shift);
    return result;
}

static LONGLONG q2q_fx_div(LONGLONG a, LONGLONG b)
{
    unsigned shift = 62 - q2q_fx_msb(a);
    LONGLONG result;
    a <<= shift;
    if (shift < 32) b >>= (32 - shift);
    result = a / b;
    if (shift > 32) return result >> (shift - 32);
    return result;
}

static LONGLONG q2q_fx_frac(LONGLONG a, LONGLONG b)     /* drm_fixp_from_fraction */
{
    LONGLONG res;
    int aNeg = a < 0, bNeg = b < 0;
    ULONGLONG aAbs = (ULONGLONG)(aNeg ? -a : a), bAbs = (ULONGLONG)(bNeg ? -b : b), rem, resAbs;
    ULONG i = 32;
    resAbs = aAbs / bAbs; rem = aAbs % bAbs;
    do { rem <<= 1; resAbs <<= 1; if (rem >= bAbs) { resAbs |= 1; rem -= bAbs; } } while (--i != 0);
    resAbs += ((rem << 1) >= bAbs) ? 1U : 0U;
    res = (LONGLONG)resAbs;
    if (aNeg ^ bNeg) res = -res;
    return res;
}

/* ---------------------------------------------------------------- transfer unit (dp_panel.c) ---- */
typedef struct _Q2Q_DPX_TU_IN {         /* struct dp_tu_calc_input without the DSC / FEC / async / pixel_enc fields */
    ULONGLONG lclk;                     /* 162, 270, 540 */
    ULONGLONG pclk_khz;                 /* the MODE's pixel clock in kHz (not halved for the wide bus, dp_panel.c:1036) */
    ULONGLONG hactive, hporch;          /* active width; back porch + front porch + sync width */
    int nlanes, bpp;
} Q2Q_DPX_TU_IN;

typedef struct _Q2Q_DPX_TU_OUT {        /* struct dp_vc_tu_mapping_table, the calculated fields */
    ULONG valid_boundary_link, delay_start_link, boundary_moderation_en, valid_lower_boundary_link;
    ULONG upper_boundary_count, lower_boundary_count, tu_size_minus1;
} Q2Q_DPX_TU_OUT;

typedef struct _Q2Q_DPX_TU {            /* struct tu_algo_data: the kernel's field names, only the fields this path uses */
    LONGLONG lclk_fp, pclk_fp, lwidth_fp, hbp_relative_to_pclk_fp;
    int nlanes, bpp;
    unsigned delay_start_link_extra_pixclk;
    int extra_buffer_margin;
    LONGLONG ratio_fp, original_ratio_fp, err_fp, n_err_fp, n_n_err_fp;
    int tu_size, tu_size_desired, tu_size_minus1, valid_boundary_link;
    LONGLONG resulting_valid_fp, total_valid_fp, effective_valid_fp, effective_valid_recorded_fp;
    int n_tus, n_tus_per_lane, paired_tus, remainder_tus, remainder_tus_upper, remainder_tus_lower;
    int extra_bytes, filler_size, delay_start_link, extra_pclk_cycles, extra_pclk_cycles_in_link_clk;
    LONGLONG ratio_by_tu_fp, average_valid2_fp;
    int new_valid_boundary_link, remainder_symbols_exist, n_symbols;
    LONGLONG n_remainder_symbols_per_lane_fp, last_partial_tu_fp, TU_ratio_err_fp;
    int n_tus_incl_last_incomplete_tu, extra_pclk_cycles_tmp, extra_pclk_cycles_in_link_clk_tmp, extra_required_bytes_new_tmp;
    int filler_size_tmp, lower_filler_size_tmp, delay_start_link_tmp;
    int boundary_moderation_en, boundary_mod_lower_err, upper_boundary_count, lower_boundary_count;
    int i_upper_boundary_count, i_lower_boundary_count, valid_lower_boundary_link;
    int even_distribution_BF, even_distribution_legacy, even_distribution, min_hblank_violated;
    LONGLONG delay_start_time_fp, hbp_time_fp, hactive_time_fp, diff_abs_fp, ratio;
} Q2Q_DPX_TU;

static int q2q_dpx_tu_compare(LONGLONG a, LONGLONG b)      /* _tu_param_compare: 0 equal, 1 a > b, 2 a < b */
{
    ULONG aSign, bSign;
    LONGLONG aTemp, bTemp, minus1;
    if (a == b) return 0;
    minus1 = q2q_fx_frac(-1, 1);
    aSign = ((a >> 32) & 0x80000000LL) ? 1U : 0U;
    bSign = ((b >> 32) & 0x80000000LL) ? 1U : 0U;
    if (aSign > bSign) return 2;
    else if (bSign > aSign) return 1;
    if (!aSign && !bSign) { if (a > b) return 1; else return 2; }
    aTemp = q2q_fx_mul(a, minus1);
    bTemp = q2q_fx_mul(b, minus1);
    if (aTemp > bTemp) return 2; else return 1;
}

static VOID q2q_dpx_tu_boundary(Q2Q_DPX_TU *tu)            /* _tu_valid_boundary_calc */
{
    LONGLONG temp1_fp, temp2_fp, temp, temp1, temp2;
    int compare_result_1, compare_result_2, compare_result_3;

    temp1_fp = q2q_fx_frac(tu->tu_size, 1);
    temp2_fp = q2q_fx_mul(tu->ratio_fp, temp1_fp);
    tu->new_valid_boundary_link = q2q_fx_ceil(temp2_fp);

    temp = (tu->i_upper_boundary_count * tu->new_valid_boundary_link + tu->i_lower_boundary_count * (tu->new_valid_boundary_link - 1));
    tu->average_valid2_fp = q2q_fx_frac(temp, (tu->i_upper_boundary_count + tu->i_lower_boundary_count));

    temp1_fp = q2q_fx_frac(tu->bpp, 8);
    temp2_fp = tu->lwidth_fp;
    temp1_fp = q2q_fx_mul(temp2_fp, temp1_fp);
    temp2_fp = q2q_fx_div(temp1_fp, tu->average_valid2_fp);
    tu->n_tus = q2q_fx_2int(temp2_fp);
    if ((temp2_fp & 0xFFFFFFFFLL) > 0xFFFFF000LL) tu->n_tus += 1;

    temp1_fp = q2q_fx_frac(tu->n_tus, 1);
    temp2_fp = q2q_fx_mul(temp1_fp, tu->average_valid2_fp);
    temp1_fp = q2q_fx_frac(tu->n_symbols, 1);
    temp2_fp = temp1_fp - temp2_fp;
    temp1_fp = q2q_fx_frac(tu->nlanes, 1);
    temp2_fp = q2q_fx_div(temp2_fp, temp1_fp);
    tu->n_remainder_symbols_per_lane_fp = temp2_fp;

    temp1_fp = q2q_fx_frac(tu->tu_size, 1);
    tu->last_partial_tu_fp = q2q_fx_div(tu->n_remainder_symbols_per_lane_fp, temp1_fp);

    if (tu->n_remainder_symbols_per_lane_fp != 0) tu->remainder_symbols_exist = 1; else tu->remainder_symbols_exist = 0;

    temp1_fp = q2q_fx_frac(tu->n_tus, tu->nlanes);
    tu->n_tus_per_lane = q2q_fx_2int(temp1_fp);

    tu->paired_tus = (int)((tu->n_tus_per_lane) / (tu->i_upper_boundary_count + tu->i_lower_boundary_count));
    tu->remainder_tus = tu->n_tus_per_lane - tu->paired_tus * (tu->i_upper_boundary_count + tu->i_lower_boundary_count);

    if ((tu->remainder_tus - tu->i_upper_boundary_count) > 0) {
        tu->remainder_tus_upper = tu->i_upper_boundary_count;
        tu->remainder_tus_lower = tu->remainder_tus - tu->i_upper_boundary_count;
    } else {
        tu->remainder_tus_upper = tu->remainder_tus;
        tu->remainder_tus_lower = 0;
    }

    temp = tu->paired_tus * (tu->i_upper_boundary_count * tu->new_valid_boundary_link + tu->i_lower_boundary_count * (tu->new_valid_boundary_link - 1)) +
           (tu->remainder_tus_upper * tu->new_valid_boundary_link) + (tu->remainder_tus_lower * (tu->new_valid_boundary_link - 1));
    tu->total_valid_fp = q2q_fx_frac(temp, 1);

    if (tu->remainder_symbols_exist) {
        temp1_fp = tu->total_valid_fp + tu->n_remainder_symbols_per_lane_fp;
        temp2_fp = q2q_fx_frac(tu->n_tus_per_lane, 1);
        temp2_fp = temp2_fp + tu->last_partial_tu_fp;
        temp1_fp = q2q_fx_div(temp1_fp, temp2_fp);
    } else {
        temp2_fp = q2q_fx_frac(tu->n_tus_per_lane, 1);
        temp1_fp = q2q_fx_div(tu->total_valid_fp, temp2_fp);
    }
    tu->effective_valid_fp = temp1_fp;

    temp1_fp = q2q_fx_frac(tu->tu_size, 1);
    temp2_fp = q2q_fx_mul(tu->ratio_fp, temp1_fp);
    tu->n_n_err_fp = tu->effective_valid_fp - temp2_fp;

    temp1_fp = q2q_fx_frac(tu->tu_size, 1);
    temp2_fp = q2q_fx_mul(tu->ratio_fp, temp1_fp);
    tu->n_err_fp = tu->average_valid2_fp - temp2_fp;

    tu->even_distribution = tu->n_tus % tu->nlanes == 0 ? 1 : 0;

    temp1_fp = q2q_fx_frac(tu->bpp, 8);
    temp2_fp = tu->lwidth_fp;
    temp1_fp = q2q_fx_mul(temp2_fp, temp1_fp);
    temp2_fp = q2q_fx_div(temp1_fp, tu->average_valid2_fp);

    if (temp2_fp) tu->n_tus_incl_last_incomplete_tu = q2q_fx_ceil(temp2_fp); else tu->n_tus_incl_last_incomplete_tu = 0;

    temp1 = 0;
    temp1_fp = q2q_fx_frac(tu->tu_size, 1);
    temp2_fp = q2q_fx_mul(tu->original_ratio_fp, temp1_fp);
    temp1_fp = tu->average_valid2_fp - temp2_fp;
    temp2_fp = q2q_fx_frac(tu->n_tus_incl_last_incomplete_tu, 1);
    temp1_fp = q2q_fx_mul(temp2_fp, temp1_fp);

    if (temp1_fp) temp1 = q2q_fx_ceil(temp1_fp);

    temp = tu->i_upper_boundary_count * tu->nlanes;
    temp1_fp = q2q_fx_frac(tu->tu_size, 1);
    temp2_fp = q2q_fx_mul(tu->original_ratio_fp, temp1_fp);
    temp1_fp = q2q_fx_frac(tu->new_valid_boundary_link, 1);
    temp2_fp = temp1_fp - temp2_fp;
    temp1_fp = q2q_fx_frac(temp, 1);
    temp2_fp = q2q_fx_mul(temp1_fp, temp2_fp);

    if (temp2_fp) temp2 = q2q_fx_ceil(temp2_fp); else temp2 = 0;
    tu->extra_required_bytes_new_tmp = (int)(temp1 + temp2);

    temp1_fp = q2q_fx_frac(8, tu->bpp);
    temp2_fp = q2q_fx_frac(tu->extra_required_bytes_new_tmp, 1);
    temp1_fp = q2q_fx_mul(temp2_fp, temp1_fp);

    if (temp1_fp) tu->extra_pclk_cycles_tmp = q2q_fx_ceil(temp1_fp); else tu->extra_pclk_cycles_tmp = 0;

    temp1_fp = q2q_fx_frac(tu->extra_pclk_cycles_tmp, 1);
    temp2_fp = q2q_fx_div(tu->lclk_fp, tu->pclk_fp);
    temp1_fp = q2q_fx_mul(temp1_fp, temp2_fp);

    if (temp1_fp) tu->extra_pclk_cycles_in_link_clk_tmp = q2q_fx_ceil(temp1_fp); else tu->extra_pclk_cycles_in_link_clk_tmp = 0;

    tu->filler_size_tmp = tu->tu_size - tu->new_valid_boundary_link;
    tu->lower_filler_size_tmp = tu->filler_size_tmp + 1;
    tu->delay_start_link_tmp = tu->extra_pclk_cycles_in_link_clk_tmp + tu->lower_filler_size_tmp + tu->extra_buffer_margin;

    temp1_fp = q2q_fx_frac(tu->delay_start_link_tmp, 1);
    tu->delay_start_time_fp = q2q_fx_div(temp1_fp, tu->lclk_fp);

    compare_result_1 = q2q_dpx_tu_compare(tu->n_n_err_fp, tu->diff_abs_fp);
    if (compare_result_1 == 2) compare_result_1 = 1; else compare_result_1 = 0;

    compare_result_2 = q2q_dpx_tu_compare(tu->n_n_err_fp, tu->err_fp);
    if (compare_result_2 == 2) compare_result_2 = 1; else compare_result_2 = 0;

    compare_result_3 = q2q_dpx_tu_compare(tu->hbp_time_fp, tu->delay_start_time_fp);
    if (compare_result_3 == 2) compare_result_3 = 0; else compare_result_3 = 1;

    if (((tu->even_distribution == 1) || ((tu->even_distribution_BF == 0) && (tu->even_distribution_legacy == 0))) &&
            tu->n_err_fp >= 0 && tu->n_n_err_fp >= 0 &&
            compare_result_2 &&
            (compare_result_1 || (tu->min_hblank_violated == 1)) &&
            (tu->new_valid_boundary_link - 1) > 0 &&
            compare_result_3 &&
            (tu->delay_start_link_tmp <= 1023)) {
        tu->upper_boundary_count = tu->i_upper_boundary_count;
        tu->lower_boundary_count = tu->i_lower_boundary_count;
        tu->err_fp = tu->n_n_err_fp;
        tu->boundary_moderation_en = 1;
        tu->tu_size_desired = tu->tu_size;
        tu->valid_boundary_link = tu->new_valid_boundary_link;
        tu->effective_valid_recorded_fp = tu->effective_valid_fp;
        tu->even_distribution_BF = 1;
        tu->delay_start_link = tu->delay_start_link_tmp;
    } else if (tu->boundary_mod_lower_err == 0) {
        compare_result_1 = q2q_dpx_tu_compare(tu->n_n_err_fp, tu->diff_abs_fp);
        if (compare_result_1 == 2) tu->boundary_mod_lower_err = 1;
    }
}

static VOID q2q_dpx_tu_calc_boundary(Q2Q_DPX_TU *tu)       /* _dp_calc_boundary: up to 4 passes of 33 x 15 x 15 candidates */
{
    LONGLONG temp1_fp = 0, temp2_fp = 0;
    do {
        tu->err_fp = q2q_fx_frac(1000, 1);

        temp1_fp = q2q_fx_div(tu->lclk_fp, tu->pclk_fp);
        temp2_fp = q2q_fx_frac(tu->delay_start_link_extra_pixclk, 1);
        temp1_fp = q2q_fx_mul(temp2_fp, temp1_fp);

        if (temp1_fp) tu->extra_buffer_margin = q2q_fx_ceil(temp1_fp); else tu->extra_buffer_margin = 0;

        temp1_fp = q2q_fx_frac(tu->bpp, 8);
        temp1_fp = q2q_fx_mul(tu->lwidth_fp, temp1_fp);

        if (temp1_fp) tu->n_symbols = q2q_fx_ceil(temp1_fp); else tu->n_symbols = 0;

        for (tu->tu_size = 32; tu->tu_size <= 64; tu->tu_size++)
            for (tu->i_upper_boundary_count = 1; tu->i_upper_boundary_count <= 15; tu->i_upper_boundary_count++)
                for (tu->i_lower_boundary_count = 1; tu->i_lower_boundary_count <= 15; tu->i_lower_boundary_count++)
                    q2q_dpx_tu_boundary(tu);
        tu->delay_start_link_extra_pixclk--;
    } while (!tu->boundary_moderation_en && tu->boundary_mod_lower_err == 1 && tu->delay_start_link_extra_pixclk != 0);
}

static VOID q2q_dpx_tu_extra_bytes(Q2Q_DPX_TU *tu)         /* _dp_calc_extra_bytes */
{
    ULONGLONG temp = 0;
    LONGLONG temp1_fp = 0, temp2_fp = 0;

    temp1_fp = q2q_fx_frac(tu->tu_size_desired, 1);
    temp2_fp = q2q_fx_mul(tu->original_ratio_fp, temp1_fp);
    temp1_fp = q2q_fx_frac(tu->valid_boundary_link, 1);
    temp2_fp = temp1_fp - temp2_fp;
    temp1_fp = q2q_fx_frac(tu->n_tus + 1, 1);
    temp2_fp = q2q_fx_mul(temp1_fp, temp2_fp);

    temp = (ULONGLONG)(LONGLONG)q2q_fx_2int(temp2_fp);
    if (temp && temp2_fp) tu->extra_bytes = q2q_fx_ceil(temp2_fp); else tu->extra_bytes = 0;

    temp1_fp = q2q_fx_frac(tu->extra_bytes, 1);
    temp2_fp = q2q_fx_frac(8, tu->bpp);
    temp1_fp = q2q_fx_mul(temp1_fp, temp2_fp);

    if (temp1_fp) tu->extra_pclk_cycles = q2q_fx_ceil(temp1_fp); else tu->extra_pclk_cycles = q2q_fx_2int(temp1_fp);

    temp1_fp = q2q_fx_div(tu->lclk_fp, tu->pclk_fp);
    temp2_fp = q2q_fx_frac(tu->extra_pclk_cycles, 1);
    temp1_fp = q2q_fx_mul(temp2_fp, temp1_fp);

    if (temp1_fp) tu->extra_pclk_cycles_in_link_clk = q2q_fx_ceil(temp1_fp); else tu->extra_pclk_cycles_in_link_clk = q2q_fx_2int(temp1_fp);
}

static VOID q2q_dpx_tu_calc(const Q2Q_DPX_TU_IN *in, Q2Q_DPX_TU_OUT *out)      /* _dp_panel_calc_tu */
{
    Q2Q_DPX_TU tu;
    int compare_result_1, compare_result_2;
    ULONGLONG temp = 0;
    LONGLONG temp_fp = 0, temp1_fp = 0, temp2_fp = 0;
    LONGLONG RATIO_SCALE_fp = q2q_fx_frac(1001, 1000);
    UCHAR DP_BRUTE_FORCE = 1;
    LONGLONG BRUTE_FORCE_THRESHOLD_fp = q2q_fx_frac(1, 10);
    unsigned EXTRA_PIXCLK_CYCLE_DELAY = 4;
    unsigned HBLANK_MARGIN = 4;         /* the kernel adds 4 more only with dsc_en (its 0.49 / 0.56 ratio test): not here */
    size_t i;

    for (i = 0; i < sizeof(tu); i++) ((UCHAR *)&tu)[i] = 0;

    /* dp_panel_update_tu_timings, pixel_enc 444, no DSC, no FEC (420 / 422 / DSC / FEC branches not here) */
    tu.lclk_fp = q2q_fx_frac((LONGLONG)in->lclk, 1);
    tu.pclk_fp = q2q_fx_frac((LONGLONG)in->pclk_khz, 1000);
    tu.nlanes = in->nlanes;
    tu.bpp = in->bpp;
    tu.lwidth_fp = q2q_fx_frac((LONGLONG)in->hactive, 1);
    tu.hbp_relative_to_pclk_fp = q2q_fx_frac((LONGLONG)in->hporch, 1);

    tu.err_fp = q2q_fx_frac(1000, 1);

    temp1_fp = q2q_fx_frac(4, 1);
    temp2_fp = q2q_fx_mul(temp1_fp, tu.lclk_fp);
    temp_fp = q2q_fx_div(temp2_fp, tu.pclk_fp);
    tu.extra_buffer_margin = q2q_fx_ceil(temp_fp);

    temp1_fp = q2q_fx_frac(tu.bpp, 8);
    temp2_fp = q2q_fx_mul(tu.pclk_fp, temp1_fp);
    temp1_fp = q2q_fx_frac(tu.nlanes, 1);
    temp2_fp = q2q_fx_div(temp2_fp, temp1_fp);
    tu.ratio_fp = q2q_fx_div(temp2_fp, tu.lclk_fp);

    tu.original_ratio_fp = tu.ratio_fp;
    tu.err_fp = q2q_fx_frac(1000, 1);

    tu.ratio = q2q_fx_2int(tu.ratio_fp);
    temp1_fp = q2q_fx_frac(tu.nlanes, 1);
    temp2_fp = tu.lwidth_fp % temp1_fp;
    if (temp2_fp != 0 && !tu.ratio) {                   /* && dsc_en == 0 */
        tu.ratio_fp = q2q_fx_mul(tu.ratio_fp, RATIO_SCALE_fp);
        tu.ratio = q2q_fx_2int(tu.ratio_fp);
        if (tu.ratio) tu.ratio_fp = q2q_fx_frac(1, 1);
    }

    if (tu.ratio > 1) tu.ratio = 1;

    for (tu.tu_size = 32; tu.tu_size <= 64; tu.tu_size++) {
        temp1_fp = q2q_fx_frac(tu.tu_size, 1);
        temp2_fp = q2q_fx_mul(tu.ratio_fp, temp1_fp);
        temp = (ULONGLONG)(LONGLONG)q2q_fx_ceil(temp2_fp);
        temp1_fp = q2q_fx_frac((LONGLONG)temp, 1);
        tu.n_err_fp = temp1_fp - temp2_fp;

        if (tu.n_err_fp < tu.err_fp) {
            tu.err_fp = tu.n_err_fp;
            tu.tu_size_desired = tu.tu_size;
        }
    }

    tu.tu_size_minus1 = tu.tu_size_desired - 1;

    temp1_fp = q2q_fx_frac(tu.tu_size_desired, 1);
    temp2_fp = q2q_fx_mul(tu.ratio_fp, temp1_fp);
    tu.valid_boundary_link = q2q_fx_ceil(temp2_fp);

    temp1_fp = q2q_fx_frac(tu.bpp, 8);
    temp2_fp = tu.lwidth_fp;
    temp2_fp = q2q_fx_mul(temp2_fp, temp1_fp);

    temp1_fp = q2q_fx_frac(tu.valid_boundary_link, 1);
    temp2_fp = q2q_fx_div(temp2_fp, temp1_fp);
    tu.n_tus = q2q_fx_2int(temp2_fp);
    if ((temp2_fp & 0xFFFFFFFFLL) > 0xFFFFF000LL) tu.n_tus += 1;

    tu.even_distribution_legacy = tu.n_tus % tu.nlanes == 0 ? 1 : 0;

    q2q_dpx_tu_extra_bytes(&tu);

    tu.filler_size = tu.tu_size_desired - tu.valid_boundary_link;

    temp1_fp = q2q_fx_frac(tu.tu_size_desired, 1);
    tu.ratio_by_tu_fp = q2q_fx_mul(tu.ratio_fp, temp1_fp);

    tu.delay_start_link = tu.extra_pclk_cycles_in_link_clk + tu.filler_size + tu.extra_buffer_margin;

    tu.resulting_valid_fp = q2q_fx_frac(tu.valid_boundary_link, 1);

    temp1_fp = q2q_fx_frac(tu.tu_size_desired, 1);
    temp2_fp = q2q_fx_div(tu.resulting_valid_fp, temp1_fp);
    tu.TU_ratio_err_fp = temp2_fp - tu.original_ratio_fp;

    temp1_fp = q2q_fx_frac(HBLANK_MARGIN, 1);
    temp1_fp = tu.hbp_relative_to_pclk_fp - temp1_fp;
    tu.hbp_time_fp = q2q_fx_div(temp1_fp, tu.pclk_fp);

    temp1_fp = q2q_fx_frac(tu.delay_start_link, 1);
    tu.delay_start_time_fp = q2q_fx_div(temp1_fp, tu.lclk_fp);

    compare_result_1 = q2q_dpx_tu_compare(tu.hbp_time_fp, tu.delay_start_time_fp);
    if (compare_result_1 == 2) tu.min_hblank_violated = 1;      /* hbp_time_fp < delay_start_time_fp */

    tu.hactive_time_fp = q2q_fx_div(tu.lwidth_fp, tu.pclk_fp);

    compare_result_2 = q2q_dpx_tu_compare(tu.hactive_time_fp, tu.delay_start_time_fp);
    if (compare_result_2 == 2) tu.min_hblank_violated = 1;

    tu.delay_start_time_fp = 0;

    /* brute force */
    tu.delay_start_link_extra_pixclk = EXTRA_PIXCLK_CYCLE_DELAY;
    tu.diff_abs_fp = tu.resulting_valid_fp - tu.ratio_by_tu_fp;

    temp = (ULONGLONG)(LONGLONG)q2q_fx_2int(tu.diff_abs_fp);
    if (!temp && tu.diff_abs_fp <= 0xffff) tu.diff_abs_fp = 0;

    if (tu.diff_abs_fp < 0) tu.diff_abs_fp = q2q_fx_mul(tu.diff_abs_fp, -1);       /* as the kernel writes it: the raw value -1 */

    tu.boundary_mod_lower_err = 0;
    if ((tu.diff_abs_fp != 0 && ((tu.diff_abs_fp > BRUTE_FORCE_THRESHOLD_fp) || (tu.even_distribution_legacy == 0) || (DP_BRUTE_FORCE == 1))) ||
            (tu.min_hblank_violated == 1)) {

        q2q_dpx_tu_calc_boundary(&tu);

        if (tu.boundary_moderation_en) {
            temp1_fp = q2q_fx_frac((tu.upper_boundary_count * tu.valid_boundary_link + tu.lower_boundary_count * (tu.valid_boundary_link - 1)), 1);
            temp2_fp = q2q_fx_frac((tu.upper_boundary_count + tu.lower_boundary_count), 1);
            tu.resulting_valid_fp = q2q_fx_div(temp1_fp, temp2_fp);

            temp1_fp = q2q_fx_frac(tu.tu_size_desired, 1);
            tu.ratio_by_tu_fp = q2q_fx_mul(tu.original_ratio_fp, temp1_fp);

            tu.valid_lower_boundary_link = tu.valid_boundary_link - 1;

            temp1_fp = q2q_fx_frac(tu.bpp, 8);
            temp1_fp = q2q_fx_mul(tu.lwidth_fp, temp1_fp);
            temp2_fp = q2q_fx_div(temp1_fp, tu.resulting_valid_fp);
            tu.n_tus = q2q_fx_2int(temp2_fp);

            tu.tu_size_minus1 = tu.tu_size_desired - 1;
            tu.even_distribution_BF = 1;

            temp1_fp = q2q_fx_frac(tu.tu_size_desired, 1);
            temp2_fp = q2q_fx_div(tu.resulting_valid_fp, temp1_fp);
            tu.TU_ratio_err_fp = temp2_fp - tu.original_ratio_fp;
        }
    }
    /* the kernel's LCLK_FAST_SKEW term only changes delay_start_link with async_en: not here */

    out->valid_boundary_link       = (ULONG)tu.valid_boundary_link;
    out->delay_start_link          = (ULONG)tu.delay_start_link;
    out->boundary_moderation_en    = (ULONG)tu.boundary_moderation_en;
    out->valid_lower_boundary_link = (ULONG)tu.valid_lower_boundary_link;
    out->upper_boundary_count      = (ULONG)tu.upper_boundary_count;
    out->lower_boundary_count      = (ULONG)tu.lower_boundary_count;
    out->tu_size_minus1            = (ULONG)tu.tu_size_minus1;
}

static VOID q2q_dpx_tu_regs(const Q2Q_DPX_TU_OUT *t, ULONG reg[3])     /* dp_panel_config_tr_unit: DP_TU, VALID_BOUNDARY, VALID_BOUNDARY_2 */
{
    reg[0] = t->tu_size_minus1;
    reg[1] = t->valid_boundary_link | (t->delay_start_link << 16);
    reg[2] = (t->valid_lower_boundary_link << 1) | (t->upper_boundary_count << 16) | (t->lower_boundary_count << 20) | (t->boundary_moderation_en ? 1U : 0U);
}

#ifndef Q2Q_DPX_VIDEO_MATH_ONLY
#ifndef Q2Q_DPX_MODE_DEFINED            /* the same typedef as in q2q_wddm_dp_mdp_dpx.inc, for builds without the MDP file */
#define Q2Q_DPX_MODE_DEFINED
typedef struct _Q2Q_DPX_MODE {          /* one progressive mode */
    ULONG Width, Height;
    ULONG HFront, HSync, HBack, VFront, VSync, VBack;
    ULONG HSyncNeg, VSyncNeg;           /* 1 = negative polarity */
} Q2Q_DPX_MODE;
#endif
/* ---------------------------------------------------------------- registers ---- */
/* dp_link block (0xAE90400; the device tree gives it 0x508 bytes: the caller's mapping has to reach 0x18C) */
#define Q2Q_DPX_TOTAL_HOR_VER       0x1CU
#define Q2Q_DPX_START_HOR_VER_SYNC  0x20U
#define Q2Q_DPX_HSYNC_VSYNC_WIDTH   0x24U
#define Q2Q_DPX_ACTIVE_HOR_VER      0x28U
#define Q2Q_DPX_MISC1_MISC0         0x2CU
#define Q2Q_DPX_VALID_BOUNDARY      0x30U
#define Q2Q_DPX_VALID_BOUNDARY_2    0x34U
#define Q2Q_DPX_TU                  0x4CU
#define Q2Q_DPX_COMPRESSION_MODE    0x180U
#define Q2Q_DPX_PPS_HB_0_3          0x184U
#define Q2Q_DPX_PPS_PB_0_3          0x188U
/* dp_p0 block (0xAE91000, 0x94 bytes) */
#define Q2Q_DPX_P0_BIST_ENABLE      0x00U
#define Q2Q_DPX_P0_TIMING_ENGINE_EN 0x10U
#define Q2Q_DPX_P0_INTF_CONFIG      0x14U       /* bit 4 = wide bus */
#define Q2Q_DPX_P0_HSYNC_CTL        0x18U
#define Q2Q_DPX_P0_VSYNC_PERIOD_F0  0x1CU
#define Q2Q_DPX_P0_VSYNC_PERIOD_F1  0x20U
#define Q2Q_DPX_P0_VSYNC_WIDTH_F0   0x24U
#define Q2Q_DPX_P0_VSYNC_WIDTH_F1   0x28U
#define Q2Q_DPX_P0_DISPLAY_V_START_F0 0x2CU
#define Q2Q_DPX_P0_DISPLAY_V_START_F1 0x30U
#define Q2Q_DPX_P0_DISPLAY_V_END_F0 0x34U
#define Q2Q_DPX_P0_DISPLAY_V_END_F1 0x38U
#define Q2Q_DPX_P0_ACTIVE_V_START_F0 0x3CU
#define Q2Q_DPX_P0_ACTIVE_V_START_F1 0x40U
#define Q2Q_DPX_P0_ACTIVE_V_END_F0  0x44U
#define Q2Q_DPX_P0_ACTIVE_V_END_F1  0x48U
#define Q2Q_DPX_P0_DISPLAY_HCTL     0x4CU
#define Q2Q_DPX_P0_ACTIVE_HCTL      0x50U
#define Q2Q_DPX_P0_POLARITY_CTL     0x58U
#define Q2Q_DPX_P0_TPG_MAIN_CONTROL 0x60U
#define Q2Q_DPX_P0_TPG_VIDEO_CONFIG 0x64U
#define Q2Q_DPX_P0_DSC_DTO          0x7CU
#define Q2Q_DPX_P0_DSC_DTO_COUNT    0x84U
#define Q2Q_DPX_P0_ASYNC_FIFO_CONFIG 0x88U

/* The kernel's fail_safe mode (dp_panel.c:92-107): 640 x 480 at 60 Hz, 25.2 MHz, both syncs as the kernel has them (active_low 0). */
static const Q2Q_DPX_MODE Q2qDpxFailSafe = { 640, 480, 16, 96, 48, 10, 2, 33, 0, 0 };
#define Q2Q_DPX_FAILSAFE_KHZ        25200U

/* dp_ctrl_stream_on for stream 0, 24 bpp RGB, on the link q2q_dpx_link_setup() trained. p0 = dp_p0 mapped by the caller.
 * Order: stream clock, CONFIGURATION_CTRL, MISC, Mvid / Nvid, DSC off, transfer unit, MSA timing, DTO, SEND_VIDEO, MAINLINK_READY.
 * Returns FALSE with *step = the step that failed (1 clock, 2 mode does not fit the link, 3 main link not ready). */
static BOOLEAN q2q_dpx_stream_on(Q2Q_DPX_LINK_CTX *l, volatile ULONG *p0, const Q2Q_DPX_MODE *m, ULONG pixelKhz, BOOLEAN wide, ULONG *step)
{
    static const ULONG lclk[3] = { 162, 270, 540 };
    Q2Q_DPX_TU_IN in;
    Q2Q_DPX_TU_OUT tu;
    ULONG reg[3], v, cfg, i, totalH, totalV;

    /* the mode has to fit: pixel clock x 24 bit against lanes x link rate x 8 bit (the 8b/10b payload) */
    *step = 2;
    if (!l->Trained || l->RateIndex > 2 || !pixelKhz) return FALSE;
    if ((ULONGLONG)pixelKhz * 24 > (ULONGLONG)lclk[l->RateIndex] * 1000 * 8 * l->Lanes) return FALSE;

    *step = 1;      /* dp_ctrl_enable_stream_clocks: half the rate with the wide bus */
    if (!q2q_dpx_pixel_clk(l, wide ? (pixelKhz >> 1) : pixelKhz, TRUE)) return FALSE;

    /* dp_panel_config_ctrl + dp_catalog_panel_config_ctrl */
    cfg = (2U << 13);                                   /* LSCLK DIV: 1/4 LCLK */
    cfg |= (1U << 8);                                   /* DP_TEST_BIT_DEPTH_8 >> 5: 8 bit per component, RGB (bits 12:11 = 0) */
    cfg |= ((l->Lanes - 1) << 4);
    if (l->Dpcd[0] >= 0x11 && (l->Dpcd[2] & 0x80)) cfg |= 0x40;        /* drm_dp_enhanced_frame_cap */
    cfg |= 0x04;                                        /* progressive video */
    cfg |= 0x03;                                        /* sync clock and static Mvid */
    Q2Q_DPX_WR(l->Link, Q2Q_DPX_CONFIGURATION_CTRL, cfg);
    v = Q2Q_DPX_RD(l->Link, Q2Q_DPX_MAINLINK_CTRL);
    Q2Q_DPX_WR(p0, Q2Q_DPX_P0_ASYNC_FIFO_CONFIG, (v & 0x100U) ? 0x01U : 0x00U);

    /* dp_panel_config_misc: colorimetry 0 (default RGB), bit depth 8, synchronous clock; no VSC SDP (see the header) */
    Q2Q_DPX_WR(l->Link, Q2Q_DPX_MISC1_MISC0, (1U << 5) | 0x01U);

    /* dp_panel_config_msa */
    q2q_dpx_mvid_nvid(l, wide);

    /* dp_panel_config_dsc + dp_catalog_panel_dsc_cfg with DSC off: what the kernel still writes */
    Q2Q_DPX_WR(p0, Q2Q_DPX_P0_DSC_DTO_COUNT, 0);
    Q2Q_DPX_WR(p0, Q2Q_DPX_P0_DSC_DTO, Q2Q_DPX_RD(p0, Q2Q_DPX_P0_DSC_DTO));
    Q2Q_DPX_WR(l->Link, Q2Q_DPX_PPS_HB_0_3, 0x7F1000);
    Q2Q_DPX_WR(l->Link, Q2Q_DPX_PPS_PB_0_3, 0xA22300);
    Q2Q_DPX_WR(l->Link, Q2Q_DPX_COMPRESSION_MODE, 0);

    /* dp_panel_config_tr_unit */
    in.lclk = lclk[l->RateIndex]; in.pclk_khz = pixelKhz; in.hactive = m->Width; in.hporch = m->HBack + m->HFront + m->HSync;
    in.nlanes = (int)l->Lanes; in.bpp = 24;
    q2q_dpx_tu_calc(&in, &tu);
    q2q_dpx_tu_regs(&tu, reg);
    Q2Q_DPX_WR(l->Link, Q2Q_DPX_VALID_BOUNDARY, reg[1]);
    Q2Q_DPX_WR(l->Link, Q2Q_DPX_TU, reg[0]);
    Q2Q_DPX_WR(l->Link, Q2Q_DPX_VALID_BOUNDARY_2, reg[2]);

    /* dp_panel_config_timing + dp_catalog_panel_timing_cfg */
    totalH = m->Width + m->HBack + m->HFront + m->HSync;
    totalV = m->Height + m->VBack + m->VFront + m->VSync;
    Q2Q_DPX_WR(l->Link, Q2Q_DPX_TOTAL_HOR_VER, (totalV << 16) | totalH);
    Q2Q_DPX_WR(l->Link, Q2Q_DPX_START_HOR_VER_SYNC, ((m->VBack + m->VSync) << 16) | (m->HBack + m->HSync));
    Q2Q_DPX_WR(l->Link, Q2Q_DPX_HSYNC_VSYNC_WIDTH, (m->VSync << 16) | ((m->VSyncNeg & 1U) << 31) | m->HSync | ((m->HSyncNeg & 1U) << 15));
    Q2Q_DPX_WR(l->Link, Q2Q_DPX_ACTIVE_HOR_VER, (m->Height << 16) | m->Width);
    v = Q2Q_DPX_RD(p0, Q2Q_DPX_P0_INTF_CONFIG);
    Q2Q_DPX_WR(p0, Q2Q_DPX_P0_INTF_CONFIG, wide ? (v | 0x10U) : (v & ~0x10U));

    /* dp_catalog_panel_config_dto(ack = false) */
    Q2Q_DPX_WR(p0, Q2Q_DPX_P0_DSC_DTO, Q2Q_DPX_RD(p0, Q2Q_DPX_P0_DSC_DTO) & ~0x2U);

    /* dp_ctrl_send_video, then dp_catalog_ctrl_mainlink_ready (9 reads, 1 ms apart). The kernel also waits up to 500 ms for the
     * "ready for video" interrupt; without an interrupt handler that is the plain wait below. */
    Q2Q_DPX_WR(l->Link, Q2Q_DPX_STATE_CTRL, 0x80);     /* ST_SEND_VIDEO */
    q2q_dpx_sleep_us(500000);
    *step = 3;
    for (i = 0; i < 9; i++) {
        if (Q2Q_DPX_RD(l->Link, Q2Q_DPX_MAINLINK_READY) & 1U) { *step = 0; return TRUE; }
        q2q_dpx_sleep_us(1000);
    }
    return FALSE;
}

/* dp_panel_tpg_config + dp_catalog_panel_tpg_cfg: the controller's own timing engine and test pattern, no MDP involved.
 * Only after q2q_dpx_stream_on() returned TRUE (the kernel requires panel_on). */
static VOID q2q_dpx_tpg(volatile ULONG *p0, const Q2Q_DPX_MODE *m, BOOLEAN on)
{
    ULONG hPeriod, vPeriod, vStart, vEnd, hStartX, hEndX;
    if (!on) {
        Q2Q_DPX_WR(p0, Q2Q_DPX_P0_TPG_MAIN_CONTROL, 0);
        Q2Q_DPX_WR(p0, Q2Q_DPX_P0_BIST_ENABLE, 0);
        Q2Q_DPX_WR(p0, Q2Q_DPX_P0_TIMING_ENGINE_EN, 0);
        return;
    }
    hPeriod = m->HSync + m->HBack + m->Width + m->HFront;
    vPeriod = m->VSync + m->VBack + m->Height + m->VFront;
    vStart = (m->VSync + m->VBack) * hPeriod;
    vEnd = ((vPeriod - m->VFront) * hPeriod) - 1;
    vStart += m->HSync + m->HBack;
    vEnd -= m->HFront;
    hStartX = m->HBack + m->HSync;
    hEndX = hPeriod - m->HFront - 1;

    Q2Q_DPX_WR(p0, Q2Q_DPX_P0_INTF_CONFIG, 0);
    Q2Q_DPX_WR(p0, Q2Q_DPX_P0_HSYNC_CTL, (hPeriod << 16) | m->HSync);
    Q2Q_DPX_WR(p0, Q2Q_DPX_P0_VSYNC_PERIOD_F0, vPeriod * hPeriod);
    Q2Q_DPX_WR(p0, Q2Q_DPX_P0_VSYNC_WIDTH_F0, m->VSync * hPeriod);
    Q2Q_DPX_WR(p0, Q2Q_DPX_P0_VSYNC_PERIOD_F1, 0);
    Q2Q_DPX_WR(p0, Q2Q_DPX_P0_VSYNC_WIDTH_F1, 0);
    Q2Q_DPX_WR(p0, Q2Q_DPX_P0_DISPLAY_HCTL, (hEndX << 16) | hStartX);
    Q2Q_DPX_WR(p0, Q2Q_DPX_P0_ACTIVE_HCTL, 0);
    Q2Q_DPX_WR(p0, Q2Q_DPX_P0_DISPLAY_V_START_F0, vStart);
    Q2Q_DPX_WR(p0, Q2Q_DPX_P0_DISPLAY_V_END_F0, vEnd);
    Q2Q_DPX_WR(p0, Q2Q_DPX_P0_DISPLAY_V_START_F1, 0);
    Q2Q_DPX_WR(p0, Q2Q_DPX_P0_DISPLAY_V_END_F1, 0);
    Q2Q_DPX_WR(p0, Q2Q_DPX_P0_ACTIVE_V_START_F0, 0);
    Q2Q_DPX_WR(p0, Q2Q_DPX_P0_ACTIVE_V_END_F0, 0);
    Q2Q_DPX_WR(p0, Q2Q_DPX_P0_ACTIVE_V_START_F1, 0);
    Q2Q_DPX_WR(p0, Q2Q_DPX_P0_ACTIVE_V_END_F1, 0);
    Q2Q_DPX_WR(p0, Q2Q_DPX_P0_POLARITY_CTL, 0);

    Q2Q_DPX_WR(p0, Q2Q_DPX_P0_TPG_MAIN_CONTROL, 0x100);
    Q2Q_DPX_WR(p0, Q2Q_DPX_P0_TPG_VIDEO_CONFIG, 0x5);
    Q2Q_DPX_WR(p0, Q2Q_DPX_P0_BIST_ENABLE, 0x1);
    Q2Q_DPX_WR(p0, Q2Q_DPX_P0_TIMING_ENGINE_EN, 0x1);
}

/* Stream off, the reverse of the above for a trial that has to leave the block quiet: pattern off, idle, pixel clock off.
 * (dp_ctrl_push_idle writes ST_PUSH_IDLE = bit 8 and waits up to HZ / 10 for the idle interrupt; dp_ctrl_stream_off then drops
 * the stream clock.) */
static VOID q2q_dpx_stream_off(Q2Q_DPX_LINK_CTX *l, volatile ULONG *p0, const Q2Q_DPX_MODE *m)
{
    q2q_dpx_tpg(p0, m, FALSE);
    Q2Q_DPX_WR(l->Link, Q2Q_DPX_STATE_CTRL, 0x100);
    q2q_dpx_sleep_us(100000);
    (VOID)q2q_dpx_pixel_clk(l, 0, FALSE);
}
#endif /* !Q2Q_DPX_VIDEO_MATH_ONLY */

#endif
