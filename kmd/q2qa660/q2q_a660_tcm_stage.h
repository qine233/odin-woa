/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef Q2Q_A660_TCM_STAGE_H
#define Q2Q_A660_TCM_STAGE_H
#include "q2q_a660_gmu_fw.h"

#define Q2Q_TCM_BANK_BYTES 0x4000U
#define Q2Q_TCM_WORDS (2U * Q2Q_TCM_BANK_BYTES / 4U)
#define Q2Q_DTCM_CORE_BYTE_OFFSET (0xff8U * 4U)

struct q2q_tcm_io {
    void *context;
    int (*reset_held_and_powered)(void *context);
    int (*read_bank)(void *context, uint32_t bank, uint32_t *data);
    int (*write_words)(void *context, uint32_t bank, uint32_t word_offset,
                       const uint32_t *data, uint32_t word_count);
    int (*verify_external)(void *context, uint32_t address, const uint8_t *data, uint32_t bytes);
};

struct q2q_tcm_result {
    uint32_t plan_blocks, tcm_payload_bytes, external_payload_bytes;
    uint32_t loaded_banks, restored_banks, core_version_from_loaded_tcm;
    int touched, retention_required, stage_verified, restore_verified;
};

enum q2q_tcm_status {
    Q2Q_TCM_OK = 0,
    Q2Q_TCM_INVALID = -20,
    Q2Q_TCM_GATE = -21,
    Q2Q_TCM_IO = -22,
    Q2Q_TCM_MISMATCH = -23,
    Q2Q_TCM_RESTORE = -24
};

/* Buffers must be separate, non-overlapping arrays of Q2Q_TCM_WORDS words.
 * Only a reset-held stage/readback/restore transaction: no reset release,
 * firmware execution, interrupt, routing, HFI command or security operation. */
int q2q_tcm_stage_restore(const struct q2q_tcm_io *io,
    const uint8_t *firmware, size_t bytes,
    const struct q2q_gmu_fw_region *regions, uint32_t region_count,
    uint32_t *backup, uint32_t *expected, uint32_t *readback,
    struct q2q_tcm_result *result);
#endif
