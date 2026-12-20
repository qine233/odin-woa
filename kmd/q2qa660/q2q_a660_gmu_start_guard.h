/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef Q2Q_A660_GMU_START_GUARD_H
#define Q2Q_A660_GMU_START_GUARD_H
#include "q2q_a660_types.h"

enum q2q_gmu_start_status {
    Q2Q_GMU_START_OK = 0,
    Q2Q_GMU_START_INVALID = -1,
    Q2Q_GMU_START_CONSUMED = -2,
    Q2Q_GMU_START_VERSION = -3,
    Q2Q_GMU_START_STALE = -4,
    Q2Q_GMU_START_TIMEOUT = -5,
    Q2Q_GMU_START_FAULT = -6,
    Q2Q_GMU_START_CLOCK = -7,
    Q2Q_GMU_START_CALLBACK = -8,
    Q2Q_GMU_START_SAMPLE_LIMIT = -9
};
struct q2q_gmu_start_sample {
    uint32_t fw_init;
    uint32_t core_version;
    uint32_t hfi_version;
    uint32_t faults;
};
struct q2q_gmu_start_result {
    uint32_t consumed;
    uint32_t release_attempted;
    uint32_t retention_required;
    uint32_t fresh_fw_init;
    uint32_t samples;
    uint64_t elapsed_us;
    int callback_status;
    struct q2q_gmu_start_sample last;
};
struct q2q_gmu_start_ops {
    void *context;
    int (*memory_ready)(void *context);
    int (*power_ready)(void *context);
    int (*clear_fw_init)(void *context);
    int (*sample)(void *context, struct q2q_gmu_start_sample *sample);
    int (*release_reset)(void *context);
    int (*delay_one_ms)(void *context);
    uint64_t (*now_us)(void *context);
};

/* Synchronous CPU control-flow component. NO kernel adapter is supplied:
 * successful injected callbacks are not hardware evidence.
 *
 * memory_ready must qualify every live MDL/parent, complete firmware/queues,
 * actual CPU/device cache publication, and framework/code lifetime.
 * power_ready must qualify reset-held AND the audited q2q cold/warm power
 * prerequisites, not merely PEP F0 or a readable register.
 * sample must fail on incomplete register/fault/clock observations.
 * Every MMIO callback must recheck its own live power/ownership gates, not
 * reuse power_ready as a permanently valid authorization for register access.
 *
 * Caller zero-initializes result ONCE per new owner/attempt and serializes
 * calls. No reset, quiescence, free or unload operation exists in this API.
 * After any release attempt all backing/parents/code must remain owned until
 * normal reboot: this component deliberately offers NO early-drain shortcut.
 * Fresh FW_INIT establishes only the corresponding firmware milestone;
 * it does not establish IRQ, HFI commands, GPU rendering or DXGI.
 */
int q2q_gmu_start_once(const struct q2q_gmu_start_ops *ops,
    struct q2q_gmu_start_result *result);
#endif
