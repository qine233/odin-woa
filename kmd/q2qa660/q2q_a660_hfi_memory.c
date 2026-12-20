/* SPDX-License-Identifier: GPL-2.0-only */
#include "q2q_a660_hfi_memory.h"

#define HFI_VERSION 0x20010000U
#define HFI_BYTES 16384U
#define QUEUE_BYTES 4096U

static int span_valid(struct q2q_gmu_va_span span)
{
    return span.bytes && !((span.address | span.bytes) & 4095U) &&
        span.address < UINT64_C(0x100000000) &&
        span.bytes <= UINT64_C(0x100000000) - span.address;
}

static int intersects(struct q2q_gmu_va_span a, struct q2q_gmu_va_span b)
{
    return a.address < b.address + b.bytes && b.address < a.address + a.bytes;
}

static int kernel_span(struct q2q_gmu_va_span span)
{
    return span_valid(span) && span.address >= 0x60000000U &&
        span.address + span.bytes <= 0x80000000U;
}

int q2q_hfi_memory_plan(uint32_t profile, uint32_t firmware_hfi_version,
    struct q2q_gmu_va_span hfi, struct q2q_gmu_va_span log,
    const struct q2q_gmu_va_span *occupied, uint32_t count,
    struct q2q_hfi_memory_plan *output)
{
    struct q2q_hfi_memory_plan plan;
    uint32_t i, j, headers;
    if (!output || count > 64 || (count && !occupied) ||
        (profile != Q2Q_HFI_MEMORY_SAMSUNG_V2 && profile != Q2Q_HFI_MEMORY_QCDX_V2))
        return Q2Q_HFI_MEMORY_INVALID;
    if (firmware_hfi_version != HFI_VERSION) return Q2Q_HFI_MEMORY_VERSION;
    plan.profile = profile;
    plan.hfi_bytes = HFI_BYTES;
    plan.log_bytes = profile == Q2Q_HFI_MEMORY_SAMSUNG_V2 ? 4096U : 16384U;
    if (!kernel_span(hfi) || !kernel_span(log) ||
        hfi.bytes != plan.hfi_bytes || log.bytes != plan.log_bytes)
        return Q2Q_HFI_MEMORY_INVALID;
    if (intersects(hfi, log)) return Q2Q_HFI_MEMORY_OVERLAP;
    for (i = 0; i < count; ++i) {
        if (!span_valid(occupied[i])) return Q2Q_HFI_MEMORY_INVALID;
        if (intersects(hfi, occupied[i]) || intersects(log, occupied[i]))
            return Q2Q_HFI_MEMORY_OVERLAP;
        for (j = 0; j < i; ++j)
            if (intersects(occupied[i], occupied[j])) return Q2Q_HFI_MEMORY_OVERLAP;
    }
    headers = profile == Q2Q_HFI_MEMORY_SAMSUNG_V2 ? 17U : 3U;
    plan.table_bytes = 24U + headers * 48U;
    plan.queues_offset = (plan.table_bytes + 15U) & ~15U;
    /* Both sources reserve table + 16, not ALIGN(table, 16), then add rings.
     * The extra eight bytes are allocation padding, NOT a fourth queue. */
    plan.requested_bytes = plan.table_bytes + 16U + 3U * QUEUE_BYTES;
    plan.hfi_address = (uint32_t)hfi.address;
    plan.log_address = (uint32_t)log.address;
    plan.log_register = plan.log_address | (plan.log_bytes / 4096U - 1U);
    *output = plan;
    return Q2Q_HFI_MEMORY_OK;
}

int q2q_hfi_memory_image(const struct q2q_hfi_memory_plan *input,
    uint32_t *buffer, uint32_t capacity_bytes)
{
    struct q2q_hfi_memory_plan plan;
    struct q2q_gmu_va_span hfi, log;
    uint32_t i, queue, header, type;
    int status;
    if (!input || !buffer || ((uint64_t)(size_t)buffer & 3U)) return Q2Q_HFI_MEMORY_INVALID;
    /* Reconstruct and validate before writing, including a corrupted plan. */
    hfi.address = input->hfi_address; hfi.bytes = input->hfi_bytes;
    log.address = input->log_address; log.bytes = input->log_bytes;
    status = q2q_hfi_memory_plan(input->profile, HFI_VERSION, hfi, log, NULL, 0, &plan);
    if (status) return status;
    if (input->table_bytes != plan.table_bytes || input->queues_offset != plan.queues_offset ||
        input->requested_bytes != plan.requested_bytes || input->log_register != plan.log_register)
        return Q2Q_HFI_MEMORY_INVALID;
    if (capacity_bytes < plan.hfi_bytes) return Q2Q_HFI_MEMORY_SHORT;
    for (i = 0; i < plan.hfi_bytes / 4U; ++i) buffer[i] = 0;
    buffer[0] = plan.profile == Q2Q_HFI_MEMORY_SAMSUNG_V2 ? 0U : 0x20U;
    buffer[1] = plan.table_bytes / 4U;
    buffer[2] = 6;
    buffer[3] = 12;
    buffer[4] = 3;
    buffer[5] = 3;
    for (queue = 0; queue < 3; ++queue) {
        header = 6U + queue * 12U;
        type = plan.profile == Q2Q_HFI_MEMORY_SAMSUNG_V2 ?
            (queue == 2 ? 40U : 10U) : 1U;
        buffer[header] = 1;
        buffer[header + 1] = plan.hfi_address + plan.queues_offset + queue * QUEUE_BYTES;
        buffer[header + 2] = queue | (type << 8);
        buffer[header + 3] = QUEUE_BYTES / 4U;
        if (plan.profile == Q2Q_HFI_MEMORY_QCDX_V2) {
            buffer[header + 6] = 1;
            buffer[header + 7] = 1;
        }
    }
    return Q2Q_HFI_MEMORY_OK;
}
