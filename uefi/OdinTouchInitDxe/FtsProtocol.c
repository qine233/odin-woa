/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* FtsProtocol implementation. See FtsProtocol.h for the citations behind every sequence. */
#include "FtsProtocol.h"

#define FTS_MAX_HEADER 8   /* opcode plus the widest address field */

static int fts_send(struct fts_bus *bus, const uint8_t *data, size_t len, int keep_cs) {
    if (bus == NULL || bus->xfer == NULL || data == NULL || len == 0) {
        return FTS_ERR_PARAM;
    }
    return bus->xfer(bus->ctx, data, NULL, len, keep_cs) == 0 ? FTS_OK : FTS_ERR_BUS;
}

static int fts_receive(struct fts_bus *bus, uint8_t *out, size_t len, int keep_cs) {
    if (bus == NULL || bus->xfer == NULL || out == NULL || len == 0) {
        return FTS_ERR_PARAM;
    }
    return bus->xfer(bus->ctx, NULL, out, len, keep_cs) == 0 ? FTS_OK : FTS_ERR_BUS;
}

static size_t fts_build_header(uint8_t *cmd, uint8_t opcode, uint32_t address, unsigned addr_size) {
    size_t i;
    /* [V] ftsIO.c:650-661: opcode first, then the address big-endian over addr_size bytes. */
    cmd[0] = opcode;
    for (i = 0; i < addr_size; i++) {
        cmd[i + 1] = (uint8_t)((address >> ((addr_size - 1 - i) * 8)) & 0xFFu);
    }
    return 1u + addr_size;
}

int fts_write_hw_reg(struct fts_bus *bus, uint32_t address, const uint8_t *data, size_t len) {
    uint8_t cmd[FTS_MAX_HEADER + FTS_WRITE_CHUNK];
    size_t header, done = 0;

    if (data == NULL && len != 0) {
        return FTS_ERR_PARAM;
    }
    header = fts_build_header(cmd, FTS_CMD_HW_REG_W, address, FTS_ADDR_HW);
    while (done < len) {
        size_t chunk = len - done;
        if (chunk > FTS_WRITE_CHUNK) {
            chunk = FTS_WRITE_CHUNK;
        }
        cmd[header] = 0;
        for (size_t i = 0; i < chunk; i++) {
            cmd[header + i] = data[done + i];
        }
        {
            int ret = fts_send(bus, cmd, header + chunk, done + chunk < len ? 1 : 0);
            if (ret != FTS_OK) {
                return ret;
            }
        }
        done += chunk;
    }
    return FTS_OK;
}

/* A read is the command frame followed by a receive whose first byte is a dummy.
 * [V] ftsIO.c:712-727 and the DUMMY_* flags in ftsHardware.h:222-230. */
static int fts_read_framed(struct fts_bus *bus, uint8_t opcode, uint32_t address,
                           unsigned addr_size, uint8_t *out, size_t len) {
    uint8_t cmd[FTS_MAX_HEADER];
    uint8_t buffer[FTS_READ_CHUNK + 1];
    size_t header = fts_build_header(cmd, opcode, address, addr_size);

    if (out == NULL || len == 0) {
        return FTS_ERR_PARAM;
    }
    if (len > FTS_READ_CHUNK) {
        return FTS_ERR_PARAM;
    }
    {
        int ret = fts_send(bus, cmd, header, 1);
        if (ret != FTS_OK) {
            return ret;
        }
    }
    {
        int ret = fts_receive(bus, buffer, len + 1, 0);
        if (ret != FTS_OK) {
            return ret;
        }
    }
    for (size_t i = 0; i < len; i++) {
        out[i] = buffer[i + 1];
    }
    return FTS_OK;
}

int fts_read_hw_reg(struct fts_bus *bus, uint32_t address, uint8_t *out, size_t len) {
    return fts_read_framed(bus, FTS_CMD_HW_REG_R, address, FTS_ADDR_HW, out, len);
}

int fts_read_memory(struct fts_bus *bus, uint32_t opcode, uint16_t address, uint8_t *out, size_t len) {
    return fts_read_framed(bus, opcode, address, FTS_ADDR_MEM, out, len);
}

int fts_write_memory(struct fts_bus *bus, uint32_t opcode, uint16_t address,
                     const uint8_t *data, size_t len) {
    uint8_t cmd[FTS_MAX_HEADER + FTS_WRITE_CHUNK];
    size_t header = fts_build_header(cmd, opcode, address, FTS_ADDR_MEM);

    if (data == NULL || len == 0 || len > FTS_WRITE_CHUNK) {
        return FTS_ERR_PARAM;
    }
    for (size_t i = 0; i < len; i++) {
        cmd[header + i] = data[i];
    }
    return fts_send(bus, cmd, header + len, 0);
}

int fts_fifo_read_events(struct fts_bus *bus, uint8_t *events, unsigned max_events,
                         unsigned *remaining) {
    uint8_t buffer[FTS_EVENT_SIZE * 2];
    unsigned count, total;

    if (events == NULL || max_events == 0) {
        return FTS_ERR_PARAM;
    }
    /* First read: the FIFO command carries no address but still consumes one dummy byte.
     * [V] fts.c:4927-4938. */
    if (fts_read_framed(bus, FTS_CMD_FIFO_READALL, 0, FTS_ADDR_NONE, buffer, FTS_EVENT_SIZE) != FTS_OK) {
        return FTS_ERR_BUS;
    }
    for (int i = 0; i < FTS_EVENT_SIZE; i++) {
        events[i] = buffer[i];
    }
    count = buffer[7] & 0x1Fu;
    if (count > FTS_FIFO_DEPTH - 1u) {
        count = FTS_FIFO_DEPTH - 1u;
    }
    if (count > max_events - 1u) {
        count = max_events - 1u;
    }
    total = 1u;
    while (count > 0u) {
        uint8_t more[FTS_EVENT_SIZE * FTS_MAX_TOUCHES];
        size_t capacity = sizeof more / FTS_EVENT_SIZE;
        size_t want;
        if (count > capacity) {
            count = (unsigned)capacity;
        }
        want = count * FTS_EVENT_SIZE;
        if (fts_read_framed(bus, FTS_CMD_FIFO_READALL, 0, FTS_ADDR_NONE, more, want) != FTS_OK) {
            return FTS_ERR_BUS;
        }
        for (size_t i = 0; i < want; i++) {
            events[(total * FTS_EVENT_SIZE) + i] = more[i];
        }
        total += count;
        count = 0u;
    }
    if (remaining != NULL) {
        *remaining = buffer[7] & 0x1Fu;
    }
    return (int)total;
}

int fts_clear_interrupt(struct fts_bus *bus) {
    /* [V] fts.c:2544-2546: the raw frame {0xfa,0x20,0x00,0x00,0x29,0x02}. */
    const uint8_t value = FTS_IER_CLEAR;
    return fts_write_hw_reg(bus, FTS_REG_IER, &value, 1);
}

int fts_scan_mode_set(struct fts_bus *bus, uint8_t mode, uint8_t settings) {
    /* [V] ftsCore.c:338-355: u8 cmd[3] = { FTS_CMD_SCAN_MODE, mode, settings } and the frame is
     * two bytes only for SCAN_MODE_LOW_POWER. The vendor writes it with one send, no read phase. */
    uint8_t cmd[3];
    size_t size = 3;
    if (mode > FTS_SCAN_MODE_LOCKED) {
        return FTS_ERR_PARAM;
    }
    cmd[0] = FTS_CMD_SCAN_MODE;
    cmd[1] = mode;
    cmd[2] = settings;
    if (mode == FTS_SCAN_MODE_LOW_POWER) {
        size = 2;
    }
    if (bus->xfer == NULL) {
        return FTS_ERR_BUS;
    }
    return bus->xfer(bus->ctx, cmd, NULL, size, 0) == 0 ? FTS_OK : FTS_ERR_BUS;
}

int fts_spi4_mode_set(struct fts_bus *bus) {
    int ret;
    /* [V] fts.c:5343-5415, in this order, with a millisecond sleep at the end. */
    static const struct { uint32_t reg; uint8_t value; } seq[] = {
        { FTS_REG_GPIO_DIR,    FTS_GPIO_DIR_SPI4_VALUE },
        { FTS_REG_GPIO_PULLUP, FTS_GPIO_PULLUP_SPI4_VALUE },
        { FTS_REG_GPIO_CFG3,   FTS_GPIO_CFG3_SALIXP },
        { FTS_REG_GPIO_CFG0,   FTS_GPIO_CFG0_SALIXP },
        { FTS_REG_ICR,         FTS_SPI4_MASK },
    };
    for (size_t i = 0; i < sizeof seq / sizeof seq[0]; i++) {
        ret = fts_write_hw_reg(bus, seq[i].reg, &seq[i].value, 1);
        if (ret != FTS_OK) {
            return ret;
        }
    }
    if (bus->delay_ms != NULL) {
        bus->delay_ms(bus->ctx, 1);
    }
    return FTS_OK;
}

int fts_read_chip_id(struct fts_bus *bus, uint8_t *id0, uint8_t *id1) {
    uint8_t id[2];
    int ret = fts_read_hw_reg(bus, FTS_REG_CHIP_ID, id, sizeof id);
    if (ret != FTS_OK) {
        return ret;
    }
    if (id0 != NULL) { *id0 = id[0]; }
    if (id1 != NULL) { *id1 = id[1]; }
    return (id[0] == FTS_DCHIP_ID_0 && id[1] == FTS_DCHIP_ID_1) ? FTS_OK : FTS_ERR_NODEV;
}

int fts_system_reset(struct fts_bus *bus, uint8_t boot_mode) {
    return fts_write_hw_reg(bus, FTS_REG_SYSTEM_RESET, &boot_mode, 1);
}

int fts_wait_controller_ready(struct fts_bus *bus) {
    uint8_t events[FTS_EVENT_SIZE];
    unsigned remaining = 0;

    /* [V] pollForEvent in ftsCore.c:85-146: FIFO read, compare the event id, GENERAL_TIMEOUT
     * 100 ms per attempt, RETRY_SYSTEM_RESET 3 attempts. */
    for (unsigned attempt = 0; attempt < FTS_READY_ATTEMPTS; attempt++) {
        for (unsigned elapsed = 0; elapsed < FTS_READY_POLL_MS; elapsed++) {
            int count = fts_fifo_read_events(bus, events, 1, &remaining);
            /* [V] ftsCore.c:237 readData[0] == EVT_ID_CONTROLLER_READY, a whole-byte compare:
             * the ids are 0x00/0x03/0x13/0x23/0x33/... and only the *dispatch* index is the high
             * nibble (fts.c:4849 eventId = evt_data[0] >> 4). A masked or shifted controller id
             * would never match and the reset would look like a timeout. */
            /* A bus failure is not an idle controller. Returning a timeout here would hide a
             * broken serial engine behind a reset that merely looks slow, and the vendor only
             * keeps polling while the read itself succeeded. [V] ftsCore.c:213-215. */
            if (count < 0) {
                return count;
            }
            if (count >= 1 && events[0] == FTS_EVT_CONTROLLER_READY) {
                return FTS_OK;
            }
            if (bus->delay_ms != NULL) {
                bus->delay_ms(bus->ctx, 1);
            }
        }
    }
    return FTS_ERR_TIMEOUT;
}

int fts_read_sys_info(struct fts_bus *bus, uint8_t *out, size_t len) {
    if (len == 0) {
        len = FTS_SYS_INFO_SIZE;
    }
    if (len > FTS_READ_CHUNK) {
        return FTS_ERR_PARAM;
    }
    /* [V] readSysInfo(0): framebuffer read at address 0, SYS_INFO_SIZE 208 bytes. */
    return fts_read_memory(bus, FTS_CMD_FRAMEBUFFER_R, 0x0000, out, len);
}

int fts_ftb_field(const uint8_t *image, unsigned offset, uint32_t *out) {
    if (image == NULL || out == NULL) {
        return FTS_ERR_PARAM;
    }
    *out = (uint32_t)image[offset] | ((uint32_t)image[offset + 1] << 8) |
           ((uint32_t)image[offset + 2] << 16) | ((uint32_t)image[offset + 3] << 24);
    return FTS_OK;
}

int fts_ftb_check(const uint8_t *image, size_t size, uint32_t *payload_size) {
    uint32_t signature, version, sec0, sec1, sec2, sec3;
    int ret;

    if (image == NULL || size < FTS_FW_HEADER_SIZE + FTS_FW_BYTES_ALIGN) {
        return FTS_ERR_FORMAT;
    }
    /* [V] parseBinFile, ftsFlash.c:358-475. */
    if ((ret = fts_ftb_field(image, FTS_FW_OFF_SIGNATURE, &signature)) != FTS_OK) return ret;
    if (signature != FTS_FW_SIGNATURE) {
        return FTS_ERR_FORMAT;
    }
    if ((ret = fts_ftb_field(image, FTS_FW_OFF_VERSION, &version)) != FTS_OK) return ret;
    if (version != FTS_FW_FTB_VERSION) {
        return FTS_ERR_FORMAT;
    }
    /* The target pair must name this controller. [V] ftsFlash.c:394. */
    if (image[FTS_FW_OFF_TARGET] != FTS_DCHIP_ID_0 ||
        image[FTS_FW_OFF_TARGET + 1] != FTS_DCHIP_ID_1) {
        return FTS_ERR_NODEV;
    }
    if ((ret = fts_ftb_field(image, FTS_FW_OFF_SEC0_SIZE, &sec0)) != FTS_OK) return ret;
    if ((ret = fts_ftb_field(image, FTS_FW_OFF_SEC1_SIZE, &sec1)) != FTS_OK) return ret;
    if ((ret = fts_ftb_field(image, FTS_FW_OFF_SEC2_SIZE, &sec2)) != FTS_OK) return ret;
    if ((ret = fts_ftb_field(image, FTS_FW_OFF_SEC3_SIZE, &sec3)) != FTS_OK) return ret;
    if (sec0 + sec1 + sec2 + sec3 > size - FTS_FW_HEADER_SIZE - FTS_FW_BYTES_ALIGN) {
        return FTS_ERR_FORMAT;
    }
    if (payload_size != NULL) {
        *payload_size = sec0 + sec1 + sec2 + sec3;
    }
    return FTS_OK;
}

void fts_ftb_area_words(const uint8_t *image, uint32_t *code_words, uint32_t *cx_start_words,
                        uint32_t *config_start_words) {
    uint32_t pages_code = 0, pages_panel = 0, pages_cx = 0, pages_config = 0;

    /* [V] ftsFlash.c:512-546. The four page counts are single bytes read with index++ at
     * FLASH_ORG_INFO_INDEX 280, not 32-bit fields: on this board's st_fts_k8.ftb the bytes are
     * 44, 1, 2, 1 while the 32-bit word at 280 is 0x0102012C, which would put the CX area some
     * sixteen gigabytes past the start of flash. The vendor rule falls back to the fixed bases
     * when ANY of the four counts is zero, so all four participate in the test even though only
     * the first three enter the arithmetic. */
    if (image != NULL) {
        pages_code = image[FTS_FW_OFF_PAGE_COUNTS];
        pages_panel = image[FTS_FW_OFF_PAGE_COUNTS + 1];
        pages_cx = image[FTS_FW_OFF_PAGE_COUNTS + 2];
        pages_config = image[FTS_FW_OFF_PAGE_COUNTS + 3];
    }
    const int computed = pages_code != 0u && pages_panel != 0u && pages_cx != 0u &&
                         pages_config != 0u;
    const uint32_t words_per_page = FTS_FLASH_PAGE_SIZE / 4u;

    if (code_words != NULL) {
        *code_words = FTS_FLASH_ADDR_CODE;
    }
    if (cx_start_words != NULL) {
        *cx_start_words = computed ? (pages_code + pages_panel) * words_per_page
                                   : FTS_FLASH_ADDR_CX;
    }
    if (config_start_words != NULL) {
        *config_start_words = computed ? (pages_code + pages_panel + pages_cx) * words_per_page
                                       : FTS_FLASH_ADDR_CONFIG;
    }
}

int fts_crc8(const uint8_t *data, size_t size, uint8_t *out) {
    uint8_t remainder = 0x00u;

    /* [V] calculateCRC8, ftsCore.c:1016-1046: polynomial 0x9B, MSB first. */
    if (out == NULL || (data == NULL && size != 0)) {
        return FTS_ERR_PARAM;
    }
    for (size_t i = 0; i < size; i++) {
        remainder ^= data[i];
        for (unsigned bit = 8; bit > 0; --bit) {
            if (remainder & (1u << 7)) {
                remainder = (uint8_t)((remainder << 1) ^ 0x9Bu);
            } else {
                remainder = (uint8_t)(remainder << 1);
            }
        }
    }
    *out = remainder;
    return FTS_OK;
}

int fts_decode_point(const uint8_t *event, struct fts_touch *out) {
    if (event == NULL || out == NULL) {
        return FTS_ERR_PARAM;
    }
    /* [V] fts.c:3896-3919, super-resolution branch (odin sets the property, dtsi line 111). */
    out->type = event[1] & 0x0Fu;
    out->id = (event[1] & 0xF0u) >> 4;
    out->x = ((uint32_t)event[3] << 8) | event[2];
    out->y = ((uint32_t)event[5] << 8) | event[4];
    out->major = (((event[0] & 0x0Cu) << 2) | ((event[6] & 0xF0u) >> 4));
    out->minor = (((event[7] & 0xC0u) >> 2) | (event[6] & 0x0Fu));
    out->angle = (int8_t)event[5];
    /* The vendor clamps into the axis space and honours the swap flags; odin sets neither
     * swap property, so only the clamp applies (fts.c:3914-3921). */
    if (out->x >= FTS_AXIS_X_MAX) { out->x = FTS_AXIS_X_MAX - 1u; }
    if (out->y >= FTS_AXIS_Y_MAX) { out->y = FTS_AXIS_Y_MAX - 1u; }
    return FTS_OK;
}

/* ---- flash burn path. Frames are the vendor literals; see FtsProtocol.h. ------- */

static int fts_hw_write_bytes(struct fts_bus *bus, uint32_t address, const uint8_t *data, size_t len) {
    return fts_write_hw_reg(bus, address, data, len);
}

int fts_hold_m3(struct fts_bus *bus) {
    const uint8_t hold = FTS_SYSTEM_RESET_HOLD_M3;
    int ret = fts_hw_write_bytes(bus, FTS_REG_SYSTEM_RESET, &hold, 1);
    if (ret != FTS_OK) {
        return ret;
    }
    return fts_spi4_mode_set(bus);            /* [V] the vendor re-applies the remux here */
}

int fts_flash_unlock(struct fts_bus *bus) {
    int ret = fts_send(bus, (const uint8_t[]){ FTS_CMD_HW_REG_W, 0x20, 0x00, 0x00, 0x25, 0x20 }, 6, 0);
    if (ret != FTS_OK) {
        return ret;
    }
    return fts_send(bus, (const uint8_t[]){ FTS_CMD_HW_REG_W, 0x20, 0x00, 0x00, 0x6B, 0x00 }, 6, 0);
}

int fts_flash_erase_unlock(struct fts_bus *bus) {
    return fts_send(bus, (const uint8_t[]){ FTS_CMD_HW_REG_W, 0x20, 0x00, 0x00, 0xDE, 0x03 }, 6, 0);
}

int fts_flash_power_guards(struct fts_bus *bus) {
    int ret = fts_send(bus, (const uint8_t[]){ FTS_CMD_HW_REG_W, 0x20, 0x00, 0x00, 0x1B, 0x66 }, 6, 0);
    if (ret != FTS_OK) {
        return ret;
    }
    return fts_send(bus, (const uint8_t[]){ FTS_CMD_HW_REG_W, 0x20, 0x00, 0x00, 0x68, 0x13 }, 6, 0);
}

int fts_flash_set_page_mask(struct fts_bus *bus, const uint8_t mask[6]) {
    uint8_t frame[11];
    if (mask == NULL) {
        return FTS_ERR_PARAM;
    }
    /* [V] cmd2 in the SALIXP erase: address bytes 0x20 0x00 0x01 0x28 then six mask bytes. */
    frame[0] = FTS_CMD_HW_REG_W;
    frame[1] = 0x20; frame[2] = 0x00; frame[3] = 0x01; frame[4] = 0x28;
    for (int i = 0; i < 6; i++) {
        frame[5 + i] = mask[i];
    }
    return fts_send(bus, frame, sizeof frame, 0);
}

int fts_flash_erase_page(struct fts_bus *bus, const uint8_t mask[6]) {
    int ret;
    /* [V] three writes: start the erase, set the page mask, then trigger with 0xFF 0x1C 0x90. */
    ret = fts_send(bus, (const uint8_t[]){ FTS_CMD_HW_REG_W, 0x20, 0x00, 0x00,
                                           FTS_FLASH_ERASE_CODE0, FTS_FLASH_ERASE_START }, 6, 0);
    if (ret != FTS_OK) {
        return ret;
    }
    ret = fts_flash_set_page_mask(bus, mask);
    if (ret != FTS_OK) {
        return ret;
    }
    return fts_send(bus, (const uint8_t[]){ FTS_CMD_HW_REG_W, 0x20, 0x00, 0x00,
                                           FTS_FLASH_ERASE_CODE0 + 1, 0x00, 0xFF, 0x1C, 0x90 }, 9, 0);
}

int fts_flash_wait_ready(struct fts_bus *bus, uint32_t status_reg) {
    uint8_t status[2];
    /* [V] wait_for_flash_ready: the register pair is read and the device is busy while
     * byte 1 has bit 7 set; 200 attempts at 50 ms. */
    for (unsigned attempt = 0; attempt < FTS_FLASH_RETRY_COUNT; attempt++) {
        if (fts_read_hw_reg(bus, status_reg, status, sizeof status) != FTS_OK) {
            return FTS_ERR_BUS;
        }
        if ((status[1] & (1u << FTS_FLASH_READY_SHIFT)) == 0u) {
            return FTS_OK;
        }
        if (bus->delay_ms != NULL) {
            bus->delay_ms(bus->ctx, FTS_FLASH_WAIT_MS);
        }
    }
    return FTS_ERR_TIMEOUT;
}

int fts_flash_stage(struct fts_bus *bus, uint32_t address_words, const uint8_t *data, size_t len) {
    uint8_t frame[5 + FTS_DMA_CHUNK];
    size_t done = 0;

    if (data == NULL || len == 0u || len > FTS_DMA_CHUNK || (len % 4u) != 0u) {
        return FTS_ERR_PARAM;
    }
    /* [V] fillFlash writes {0xFA, addr>>24, addr>>16, addr>>8, addr, data...} in 32 byte units. */
    frame[0] = FTS_CMD_HW_REG_W;
    frame[1] = (uint8_t)(address_words >> 24);
    frame[2] = (uint8_t)(address_words >> 16);
    frame[3] = (uint8_t)(address_words >> 8);
    frame[4] = (uint8_t)address_words;
    for (size_t i = 0; i < len; i++) {
        frame[5 + i] = data[i];
    }
    (void)done;
    return fts_send(bus, frame, 5u + len, 0);
}

int fts_flash_program(struct fts_bus *bus, uint32_t target_words, uint32_t byte_count) {
    uint32_t words;
    uint8_t config[12];
    int ret;

    if (byte_count == 0u || (byte_count % 4u) != 0u) {
        return FTS_ERR_PARAM;
    }
    words = byte_count / 4u - 1u;                  /* [V] byteBlock / 4 - 1 */
    /* [V] the DMA config frame: 0xFA, 0x20 0x00 0x00 0x72, then 0x00 0x00, address low/high,
     * word count low/high, 0x00. */
    config[0] = FTS_CMD_HW_REG_W;
    config[1] = 0x20; config[2] = 0x00; config[3] = 0x00; config[4] = FTS_FLASH_DMA_CONFIG;
    config[5] = 0x00; config[6] = 0x00;
    config[7] = (uint8_t)(target_words & 0xFFu);
    config[8] = (uint8_t)((target_words >> 8) & 0xFFu);
    config[9] = (uint8_t)(words & 0xFFu);
    config[10] = (uint8_t)((words >> 8) & 0xFFu);
    config[11] = 0x00;
    ret = fts_send(bus, config, sizeof config, 0);
    if (ret != FTS_OK) {
        return ret;
    }
    /* [V] the start frame ends with FLASH_DMA_CODE1. */
    return fts_send(bus, (const uint8_t[]){ FTS_CMD_HW_REG_W, 0x20, 0x00, 0x00, 0x6B, 0x00,
                                            0xFF, 0x1C, 0x10, 0x00, 0x00, FTS_FLASH_DMA_CODE1 },
                    12, 0);
}

int fts_flash_burn_section(struct fts_bus *bus, const uint8_t *image, size_t size,
                           uint32_t target_words, const uint8_t erase_mask[6]) {
    size_t done = 0;
    int ret;

    if (bus == NULL || image == NULL || size == 0u || (size % 4u) != 0u || erase_mask == NULL) {
        return FTS_ERR_PARAM;
    }
    ret = fts_flash_erase_page(bus, erase_mask);
    if (ret != FTS_OK) {
        return ret;
    }
    ret = fts_flash_wait_ready(bus, FTS_FLASH_ERASE_CODE0);
    if (ret != FTS_OK) {
        return ret;
    }
    while (done < size) {
        size_t chunk = size - done;
        uint32_t stage_words = FTS_DMA_STAGING_ADDR / 4u + (uint32_t)(done / 4u);
        if (chunk > FTS_DMA_CHUNK) {
            chunk = FTS_DMA_CHUNK;
            /* keep the loop going by staging a whole number of DMA blocks */
            chunk = FTS_FLASH_PAGE_SIZE < chunk ? chunk : FTS_DMA_CHUNK;
        }
        if (chunk > FTS_FLASH_PAGE_SIZE) {
            chunk = FTS_FLASH_PAGE_SIZE;
        }
        ret = fts_flash_stage(bus, stage_words, image + done, chunk);
        if (ret != FTS_OK) {
            return ret;
        }
        ret = fts_flash_program(bus, target_words + (uint32_t)(done / 4u), (uint32_t)chunk);
        if (ret != FTS_OK) {
            return ret;
        }
        ret = fts_flash_wait_ready(bus, FTS_FLASH_DMA_REG);
        if (ret != FTS_OK) {
            return ret;
        }
        done += chunk;
    }
    return FTS_OK;
}
