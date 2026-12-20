/* SPDX-License-Identifier: GPL-2.0-only */
#include "q2q_a660_tcm_load.h"

static int aliases(const void *a, const void *b)
{
    size_t left = (size_t)a, right = (size_t)b, bytes = Q2Q_TCM_BANK_BYTES * 2U;
    return left > ~(size_t)0 - bytes || right > ~(size_t)0 - bytes ||
        (left < right + bytes && right < left + bytes);
}

int q2q_tcm_load_retained(const struct q2q_tcm_io *io,
    const uint8_t *firmware, size_t bytes,
    const struct q2q_gmu_fw_region *regions, uint32_t region_count,
    uint32_t *backup, uint32_t *expected, uint32_t *readback,
    struct q2q_tcm_load_result *output)
{
    struct q2q_gmu_fw_entry entries[32];
    struct q2q_tcm_result *result;
    uint32_t count = 0, index, bank, word;
    if (!output) return Q2Q_TCM_INVALID;
    result = &output->stage;
    result->plan_blocks = result->tcm_payload_bytes = result->external_payload_bytes = 0;
    result->loaded_banks = result->restored_banks = result->core_version_from_loaded_tcm = 0;
    result->touched = result->retention_required = result->stage_verified = result->restore_verified = 0;
    output->hfi_version = 0;
    if (!io || !io->reset_held_and_powered || !io->read_bank || !io->write_words ||
        !io->verify_external || !backup || !expected || !readback ||
        aliases(backup, expected) || aliases(backup, readback) || aliases(expected, readback) ||
        !regions || region_count < 2 || regions[0].address != 0 || regions[1].address != 0x10004000U ||
        regions[0].bytes != Q2Q_TCM_BANK_BYTES || regions[1].bytes != Q2Q_TCM_BANK_BYTES ||
        q2q_gmu_fw_plan(firmware, bytes, regions, region_count, entries, 32, &count) != Q2Q_GMU_FW_OK)
        return Q2Q_TCM_INVALID;
    result->plan_blocks = count;
    for (index = 0; index < count; ++index) {
        const struct q2q_gmu_fw_entry *entry = &entries[index];
        if (!entry->block.bytes) continue;
        if (entry->region_index < 2) result->tcm_payload_bytes += entry->block.bytes;
        else {
            if (!io->verify_external(io->context, entry->block.address,
                                    firmware + entry->block.payload_offset, entry->block.bytes))
                return Q2Q_TCM_MISMATCH;
            result->external_payload_bytes += entry->block.bytes;
        }
    }
    if (!result->tcm_payload_bytes || !result->external_payload_bytes) return Q2Q_TCM_INVALID;
    for (bank = 0; bank < 2; ++bank) {
        if (!io->reset_held_and_powered(io->context)) {
            result->retention_required = 1; return Q2Q_TCM_GATE;
        }
        if (!io->read_bank(io->context, bank, backup + bank * Q2Q_TCM_BANK_BYTES / 4U)) {
            result->retention_required = 1; return Q2Q_TCM_IO;
        }
    }
    for (word = 0; word < Q2Q_TCM_WORDS; ++word) expected[word] = backup[word];
    for (index = 0; index < count; ++index) {
        const struct q2q_gmu_fw_entry *entry = &entries[index];
        uint8_t *target;
        if (!entry->block.bytes || entry->region_index >= 2) continue;
        target = (uint8_t *)expected + entry->region_index * Q2Q_TCM_BANK_BYTES + (size_t)entry->region_offset;
        for (word = 0; word < entry->block.bytes; ++word)
            target[word] = firmware[entry->block.payload_offset + word];
    }
    for (index = 0; index < count; ++index) {
        const struct q2q_gmu_fw_entry *entry = &entries[index];
        if (!entry->block.bytes || entry->region_index >= 2) continue;
        if (!io->reset_held_and_powered(io->context)) {
            result->retention_required = 1; return Q2Q_TCM_GATE;
        }
        result->touched = result->retention_required = 1;
        bank = entry->region_index;
        if (!io->write_words(io->context, bank, (uint32_t)entry->region_offset / 4U,
                            expected + bank * Q2Q_TCM_BANK_BYTES / 4U + (uint32_t)entry->region_offset / 4U,
                            entry->block.bytes / 4U)) return Q2Q_TCM_IO;
        result->loaded_banks |= 1U << bank;
    }
    for (bank = 0; bank < 2; ++bank) {
        if (!io->reset_held_and_powered(io->context)) return Q2Q_TCM_GATE;
        if (!io->read_bank(io->context, bank, readback)) return Q2Q_TCM_IO;
        for (word = 0; word < Q2Q_TCM_BANK_BYTES / 4U; ++word)
            if (readback[word] != expected[bank * Q2Q_TCM_BANK_BYTES / 4U + word])
                return Q2Q_TCM_MISMATCH;
        if (bank == 1) {
            result->core_version_from_loaded_tcm = readback[Q2Q_DTCM_CORE_BYTE_OFFSET / 4U];
            output->hfi_version = readback[0x3ff0U / 4U];
        }
    }
    if (result->core_version_from_loaded_tcm != 0x30010008U || output->hfi_version != 0x20010000U)
        return Q2Q_TCM_MISMATCH;
    result->stage_verified = 1;
    return Q2Q_TCM_OK;
}
