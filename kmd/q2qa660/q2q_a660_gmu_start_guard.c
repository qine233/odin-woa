/* SPDX-License-Identifier: GPL-2.0-only */
#include "q2q_a660_gmu_start_guard.h"

#define CORE_VERSION 0x30010008U
#define HFI_VERSION 0x20010000U
#define TIMEOUT_US 100000U
#define MAX_SAMPLES 101U

static int failed(struct q2q_gmu_start_result *result, int status)
{
    result->callback_status = status;
    /* A failed qualification cannot prove reset, power or DMA state safe. */
    result->retention_required = 1;
    return Q2Q_GMU_START_CALLBACK;
}

static int snapshot(const struct q2q_gmu_start_ops *ops, struct q2q_gmu_start_result *result)
{
    struct q2q_gmu_start_sample sample = {0};
    int status = ops->sample(ops->context, &sample);
    if (status) return failed(result, status);
    result->last = sample;
    ++result->samples;
    if (sample.faults) {
        result->retention_required = 1;
        return Q2Q_GMU_START_FAULT;
    }
    if (sample.core_version != CORE_VERSION || sample.hfi_version != HFI_VERSION) {
        result->retention_required = 1;
        return Q2Q_GMU_START_VERSION;
    }
    return Q2Q_GMU_START_OK;
}

int q2q_gmu_start_once(const struct q2q_gmu_start_ops *ops,
    struct q2q_gmu_start_result *result)
{
    uint64_t start, previous, now;
    uint32_t polls;
    int status;
    if (!result) return Q2Q_GMU_START_INVALID;
    if (result->consumed) return Q2Q_GMU_START_CONSUMED;
    if (!ops || !ops->memory_ready || !ops->power_ready || !ops->clear_fw_init ||
        !ops->sample || !ops->release_reset || !ops->delay_one_ms || !ops->now_us)
        return Q2Q_GMU_START_INVALID;
    result->consumed = 1;
    status = ops->memory_ready(ops->context);
    if (status) return failed(result, status);
    status = ops->power_ready(ops->context);
    if (status) return failed(result, status);
    status = ops->clear_fw_init(ops->context);
    if (status) return failed(result, status);
    status = snapshot(ops, result);
    if (status) return status;
    if (result->last.fw_init != 0) {
        result->retention_required = 1;
        return Q2Q_GMU_START_STALE;
    }
    start = ops->now_us(ops->context);
    previous = start;
    /* Sticky BEFORE the write: failure can mean a posted/partial operation.
     * Neither a callback error, timeout, later reset nor a successful ACK is
     * permission to unmap/free any DMA-visible child or parent. */
    result->retention_required = 1;
    result->release_attempted = 1;
    status = ops->release_reset(ops->context);
    if (status) return failed(result, status);
    for (polls = 0; polls < MAX_SAMPLES; ++polls) {
        now = ops->now_us(ops->context);
        if (now < previous) return Q2Q_GMU_START_CLOCK;
        result->elapsed_us = now - start;
        if (result->elapsed_us >= TIMEOUT_US) return Q2Q_GMU_START_TIMEOUT;
        previous = now;
        status = snapshot(ops, result);
        if (status) return status;
        now = ops->now_us(ops->context);
        if (now < previous) return Q2Q_GMU_START_CLOCK;
        result->elapsed_us = now - start;
        if (result->elapsed_us >= TIMEOUT_US) return Q2Q_GMU_START_TIMEOUT;
        if ((result->last.fw_init & 0x1ffU) == 0x100U) {
            result->fresh_fw_init = 1;
            return Q2Q_GMU_START_OK;
        }
        previous = now;
        status = ops->delay_one_ms(ops->context);
        if (status) return failed(result, status);
        now = ops->now_us(ops->context);
        if (now <= previous) return Q2Q_GMU_START_CLOCK;
        result->elapsed_us = now - start;
        if (result->elapsed_us >= TIMEOUT_US) return Q2Q_GMU_START_TIMEOUT;
        previous = now;
    }
    return Q2Q_GMU_START_SAMPLE_LIMIT;
}
