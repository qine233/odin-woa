/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef Q2Q_A660_TCM_LOAD_H
#define Q2Q_A660_TCM_LOAD_H
#include "q2q_a660_tcm_stage.h"

struct q2q_tcm_load_result {
    struct q2q_tcm_result stage;
    uint32_t hfi_version;
};

/* Separate load-and-RETAIN primitive for a future execution owner.
 * Reset remains held throughout this call. No reset-release operation exists.
 * A write attempt, even a failing partial write, makes retention sticky.
 * Unlike stage_restore, success NEVER restores TCM or authorizes cleanup.
 * Caller keeps banks, backing, parent references and any required code alive.
 */
int q2q_tcm_load_retained(const struct q2q_tcm_io *io,
    const uint8_t *firmware, size_t bytes,
    const struct q2q_gmu_fw_region *regions, uint32_t region_count,
    uint32_t *backup, uint32_t *expected, uint32_t *readback,
    struct q2q_tcm_load_result *result);
#endif
