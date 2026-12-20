/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef Q2Q_A660_HFI_MEMORY_H
#define Q2Q_A660_HFI_MEMORY_H
#include "q2q_a660_types.h"

enum q2q_hfi_memory_profile {
    Q2Q_HFI_MEMORY_SAMSUNG_V2 = 1,
    Q2Q_HFI_MEMORY_QCDX_V2 = 2
};
enum q2q_hfi_memory_result {
    Q2Q_HFI_MEMORY_OK = 0,
    Q2Q_HFI_MEMORY_INVALID = -1,
    Q2Q_HFI_MEMORY_VERSION = -2,
    Q2Q_HFI_MEMORY_OVERLAP = -3,
    Q2Q_HFI_MEMORY_SHORT = -4
};
struct q2q_gmu_va_span {
    uint64_t address;
    uint64_t bytes;
};
struct q2q_hfi_memory_plan {
    uint32_t profile;
    uint32_t hfi_address;
    uint32_t log_address;
    uint32_t hfi_bytes;
    uint32_t log_bytes;
    uint32_t table_bytes;
    uint32_t queues_offset;
    uint32_t requested_bytes;
    uint32_t log_register;
};

/* CPU-only serialization, NOT allocation, cache publication or DMA proof.
 * Addresses must come from the native allocator, never physical/identity
 * guesses. occupied must enumerate ALL other live children in the owner.
 * The caller must separately prove that its native arena contains these spans.
 * Profile selection is explicit: the measured HFI version does not select a
 * queue-table layout. Both profiles use HFI2, not the deprecated ACK id126.
 */
int q2q_hfi_memory_plan(uint32_t profile, uint32_t firmware_hfi_version,
    struct q2q_gmu_va_span hfi, struct q2q_gmu_va_span log,
    const struct q2q_gmu_va_span *occupied, uint32_t count,
    struct q2q_hfi_memory_plan *output);

/* Requires an exclusive CPU-owned, uint32-aligned buffer BEFORE reset release.
 * Does not touch log memory or publish queues. No mutation on validation error.
 */
int q2q_hfi_memory_image(const struct q2q_hfi_memory_plan *plan,
    uint32_t *buffer, uint32_t capacity_bytes);
#endif
