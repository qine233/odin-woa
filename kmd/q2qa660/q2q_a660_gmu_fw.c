#include "q2q_a660_gmu_fw.h"

static uint32_t read_le32(const uint8_t *data)
{
    return (uint32_t)data[0] | ((uint32_t)data[1] << 8) |
        ((uint32_t)data[2] << 16) | ((uint32_t)data[3] << 24);
}

int q2q_gmu_fw_next(const uint8_t *image, size_t bytes, size_t offset,
    struct q2q_gmu_fw_block *block, size_t *next)
{
    struct q2q_gmu_fw_block value;
    if (!image || !block || !next || offset > bytes || (offset & 3U))
        return Q2Q_GMU_FW_INVALID;
    if (offset == bytes)
        return Q2Q_GMU_FW_END;
    if (bytes - offset < 16U)
        return Q2Q_GMU_FW_TRUNCATED;
    value.address = read_le32(image + offset);
    value.bytes = read_le32(image + offset + 4U);
    value.type = read_le32(image + offset + 8U);
    value.value = read_le32(image + offset + 12U);
    value.payload_offset = offset + 16U;
    if ((value.bytes & 3U) || (value.bytes && (value.address & 3U)))
        return Q2Q_GMU_FW_INVALID;
    if ((uint64_t)value.address + value.bytes > UINT64_C(0x100000000))
        return Q2Q_GMU_FW_OVERFLOW;
    if (value.bytes > bytes - value.payload_offset)
        return Q2Q_GMU_FW_TRUNCATED;
    *block = value;
    *next = value.payload_offset + value.bytes;
    return Q2Q_GMU_FW_OK;
}

static int match_region(const struct q2q_gmu_fw_block *block,
    const struct q2q_gmu_fw_region *regions, uint32_t count, uint32_t *index)
{
    uint32_t i;
    *index = UINT32_MAX;
    if (!block->bytes)
        return Q2Q_GMU_FW_OK;
    for (i = 0; i < count; ++i) {
        if (block->address >= regions[i].address &&
            (uint64_t)block->address + block->bytes <= (uint64_t)regions[i].address + regions[i].bytes) {
            *index = i;
            return Q2Q_GMU_FW_OK;
        }
    }
    return Q2Q_GMU_FW_UNMAPPED;
}

int q2q_gmu_fw_plan(const uint8_t *image, size_t bytes,
    const struct q2q_gmu_fw_region *regions, uint32_t region_count,
    struct q2q_gmu_fw_entry *entries, uint32_t capacity, uint32_t *count)
{
    uint32_t i, j, total = 0, index;
    size_t offset = 0, next = 0;
    int data_seen = 0, result;
    struct q2q_gmu_fw_block block;
    if (!count)
        return Q2Q_GMU_FW_INVALID;
    *count = 0;
    if (!image || !bytes || !regions || !region_count || region_count > 64U || !entries || !capacity || capacity > 4096U)
        return Q2Q_GMU_FW_INVALID;
    for (i = 0; i < region_count; ++i) {
        uint64_t end = (uint64_t)regions[i].address + regions[i].bytes;
        if (!regions[i].bytes || regions[i].bytes > UINT64_C(0x100000000) || end > UINT64_C(0x100000000) ||
            ((regions[i].address | regions[i].bytes) & 3U))
            return Q2Q_GMU_FW_INVALID;
        for (j = 0; j < i; ++j)
            if ((uint64_t)regions[i].address < (uint64_t)regions[j].address + regions[j].bytes &&
                (uint64_t)regions[j].address < end)
                return Q2Q_GMU_FW_OVERLAP;
    }
    while (offset < bytes) {
        size_t previous = 0, previous_next;
        struct q2q_gmu_fw_block prior;
        result = q2q_gmu_fw_next(image, bytes, offset, &block, &next);
        if (result != Q2Q_GMU_FW_OK)
            return result;
        if (total == capacity)
            return Q2Q_GMU_FW_CAPACITY;
        if (!block.bytes && data_seen)
            return Q2Q_GMU_FW_METADATA_ORDER;
        data_seen |= block.bytes != 0U;
        result = match_region(&block, regions, region_count, &index);
        if (result != Q2Q_GMU_FW_OK)
            return result;
        while (block.bytes && previous < offset) {
            result = q2q_gmu_fw_next(image, bytes, previous, &prior, &previous_next);
            if (result != Q2Q_GMU_FW_OK)
                return result;
            if (prior.bytes && (uint64_t)block.address < (uint64_t)prior.address + prior.bytes &&
                (uint64_t)prior.address < (uint64_t)block.address + block.bytes)
                return Q2Q_GMU_FW_OVERLAP;
            previous = previous_next;
        }
        offset = next;
        ++total;
    }
    offset = 0;
    for (i = 0; i < total; ++i) {
        result = q2q_gmu_fw_next(image, bytes, offset, &block, &next);
        if (result != Q2Q_GMU_FW_OK || match_region(&block, regions, region_count, &index) != Q2Q_GMU_FW_OK)
            return Q2Q_GMU_FW_INVALID;
        entries[i].block = block;
        entries[i].region_index = index;
        entries[i].region_offset = block.bytes ? (uint64_t)block.address - regions[index].address : 0;
        offset = next;
    }
    *count = total;
    return Q2Q_GMU_FW_OK;
}
