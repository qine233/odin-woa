#ifndef Q2Q_A660_GMU_FW_H
#define Q2Q_A660_GMU_FW_H

#include "q2q_a660_types.h"

#ifdef __cplusplus
extern "C" {
#endif

enum q2q_gmu_fw_result {
    Q2Q_GMU_FW_OK = 0,
    Q2Q_GMU_FW_END = 1,
    Q2Q_GMU_FW_INVALID = -1,
    Q2Q_GMU_FW_TRUNCATED = -2,
    Q2Q_GMU_FW_OVERFLOW = -3,
    Q2Q_GMU_FW_UNMAPPED = -4,
    Q2Q_GMU_FW_CAPACITY = -5,
    Q2Q_GMU_FW_METADATA_ORDER = -6,
    Q2Q_GMU_FW_OVERLAP = -7
};

struct q2q_gmu_fw_block {
    uint32_t address, bytes, type, value;
    size_t payload_offset;
};

struct q2q_gmu_fw_region {
    uint32_t address;
    uint64_t bytes;
};

struct q2q_gmu_fw_entry {
    struct q2q_gmu_fw_block block;
    uint32_t region_index;
    uint64_t region_offset;
};

int q2q_gmu_fw_next(const uint8_t *image, size_t bytes, size_t offset,
    struct q2q_gmu_fw_block *block, size_t *next);
int q2q_gmu_fw_plan(const uint8_t *image, size_t bytes,
    const struct q2q_gmu_fw_region *regions, uint32_t region_count,
    struct q2q_gmu_fw_entry *entries, uint32_t capacity, uint32_t *count);

#ifdef __cplusplus
}
#endif

#endif
