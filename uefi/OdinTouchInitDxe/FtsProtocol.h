/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * FtsProtocol - FocalTech FTM5 ("V521", SALIXP build) SPI protocol for the odin touch panel.
 *
 * Transport independent: the caller supplies one full-duplex/half-duplex transfer with the
 * chip select held across a command, plus a microsecond delay. On odin that is QcomGeniSpi
 * through OdinTouchBus (GENI SE11, FIFO mode - the vendor Linux controller driver also only
 * uses FIFO, leaving the DT GPI DMA phandles unused).
 *
 * Protocol source: Inkypen79/kernel_xiaomi_odin @ lineage-23.2, drivers/input/touchscreen/
 * fts_spi/ (fts.c, fts_lib/ftsHardware.h, ftsSoftware.h, ftsCore.c, ftsFlash.c) - the driver
 * that binds this board's compatible = "st,spi" node (fts.c:9004-9009). Every opcode, address,
 * byte sequence and timing below is quoted from it with file:line. Marks: [V] quoted from a
 * byte-verified complete file, [S] stated by this board's device tree.
 */
#ifndef FTS_PROTOCOL_H
#define FTS_PROTOCOL_H

#include <stddef.h>
#include <stdint.h>

/* ---- opcodes ------------------------------------------------------------------ */
#define FTS_CMD_HW_REG_W       0xFAu  /* [V] ftsHardware.h:204-217 */
#define FTS_CMD_HW_REG_R       0xFBu
#define FTS_CMD_FRAMEBUFFER_W  0xA6u  /* [V] lines 208-211 */
#define FTS_CMD_FRAMEBUFFER_R  0xA7u
#define FTS_CMD_CONFIG_W       0xA8u  /* [V] lines 214-217 */
#define FTS_CMD_CONFIG_R       0xA9u
#define FTS_CMD_FIFO_READALL   0x87u  /* [V] line 179: FIFO_CMD_READALL for the SPI branch */
#define FTS_CMD_SCAN_MODE      0xA0u  /* [V] ftsSoftware.h:56 */
#define FTS_CMD_FEATURE        0xA2u  /* [V] line 57 */
#define FTS_CMD_SYSTEM         0xA4u  /* [V] line 58 */
#define FTS_CMD_CUSTOM_W       0xC0u  /* [V] fts.c custom command writes */
#define FTS_CMD_CUSTOM_R       0xC1u  /* [V] fts.c:5797 */

/* Address widths in bytes, as the vendor frames them: hardware registers use a 32-bit
 * address, framebuffer and config a 16-bit one, FIFO operations carry no address at all.
 * [V] ftsCore.h:31 ADDR_SIZE_HW_REG = BITS_32; ftsFlash.c uses BITS_16 for the memory areas;
 * fts.c FIFO reads pass addrSize 0. */
#define FTS_ADDR_HW            4
#define FTS_ADDR_MEM            2
#define FTS_ADDR_NONE           0

/* ---- hardware register addresses --------------------------------------------- */
#define FTS_REG_CHIP_ID        0x20000000u  /* [V] ftsHardware.h:277, 2 bytes */
#define FTS_REG_FW_VER         0x20000004u  /* [V] line 279 */
#define FTS_REG_INPUT          0x20000030u   /* [V] line 319 region */
#define FTS_REG_GPIO_DIR       0x20000032u   /* [V] line 305 */
#define FTS_REG_GPIO_PULLUP    0x20000034u   /* [V] line 307 */
#define FTS_REG_SYSTEM_RESET   0x20000024u   /* [V] lines 257-262 */
#define FTS_REG_IER            0x20000029u   /* [V] line 271 */
#define FTS_REG_ICR            0x2000002Du   /* [V] lines 284-288 */
#define FTS_REG_CRC            0x20000078u   /* [V] lines 292-296 */
#define FTS_REG_GPIO_CFG0      0x2000003Du   /* [V] line 313 */
#define FTS_REG_GPIO_CFG3      0x2000003Eu   /* [V] line 311 */
#define FTS_REG_FLASH_PAGE_MASK 0x20000128u  /* [V] ftsFlash.c:702-736 second command uses
                                              * 0x20 0x00 0x01 0x28 (address byte sequence) */

#define FTS_SYSTEM_RESET_BOOT_FLASH  0x81u   /* [V] ftsHardware.h:257-262 */
#define FTS_SYSTEM_RESET_HOLD_M3     0x01u   /* [V] same, used before flashing */
#define FTS_SPI4_MASK                0x02u   /* [V] line 288 */
#define FTS_IER_CLEAR                0x02u   /* [V] fts.c:2544-2546 raw write */
#define FTS_CRC_MASK                 0x03u   /* [V] line 296 */
#define FTS_GPIO_DIR_SPI4_VALUE      0x10u   /* [V] fts.c:5343-5360 */
#define FTS_GPIO_PULLUP_SPI4_VALUE   0x02u   /* [V] same */
#define FTS_GPIO_CFG3_SALIXP         0x07u   /* [V] same */
#define FTS_GPIO_CFG0_SALIXP         0x30u   /* [V] same */

/* Flash helper byte pairs written through the hardware-register write opcode.
 * [V] ftsHardware.h:85-117 and ftsFlash.c:1016-1197. */
#define FTS_FLASH_UNLOCK_A      0x25u, 0x20u   /* {0xFA,0x20,0,0,0x25,0x20} */
#define FTS_FLASH_UNLOCK_B      0x6Bu, 0x00u
#define FTS_FLASH_UVLO_ON       0x1Bu, 0x66u
#define FTS_FLASH_AUTOPOWDOWN   0x68u, 0x13u
#define FTS_FLASH_ERASE_UNLOCK  0xDEu, 0x03u
#define FTS_FLASH_ERASE_START   0x80u
#define FTS_FLASH_ERASE_CODE0   0x6Au
#define FTS_FLASH_DMA_REG       0x71u
#define FTS_FLASH_DMA_CONFIG    0x72u
#define FTS_FLASH_DMA_CODE1     0xC0u
#define FTS_FLASH_READY_SHIFT   7               /* [V] ready when (status[1] & 0x80) == 0 */
#define FTS_DMA_STAGING_ADDR    0x00100000u     /* [V] fillFlash stages image words here */

/* ---- chip identity ------------------------------------------------------------ */
#define FTS_DCHIP_ID_0         0x36u   /* [V] ftsHardware.h:27-43, SALIXP (FTM5) */
#define FTS_DCHIP_ID_1         0x40u   /* [V] same */

/* ---- events ------------------------------------------------------------------ */
#define FTS_EVT_NOEVENT            0x00u /* [V] ftsSoftware.h:273, terminates a FIFO batch */
#define FTS_EVT_CONTROLLER_READY 0x03u /* [V] ftsSoftware.h:274, issued after a system reset */
#define FTS_EVT_STATUS_UPDATE    0x43u /* [V] :278 */
#define FTS_EVT_USER_REPORT      0x53u /* [V] :279 */
#define FTS_EVT_DEBUG            0xE3u /* [V] :280 */
#define FTS_EVT_ERROR            0xF3u /* [V] :281, the driver runs its error handler on it */
#define FTS_EVT_ENTER_POINT      0x13u /* [V] lines 275-277 */
#define FTS_EVT_MOTION_POINT     0x23u
#define FTS_EVT_LEAVE_POINT      0x33u
#define FTS_EVT_STATUS_UPDATE    0x43u /* [V] echo check, ftsCore.c:289-330 */
#define FTS_EVT_STATUS_ECHO      0x01u
#define FTS_EVENT_SIZE           8     /* [V] ftsHardware.h:173 */
#define FTS_FIFO_DEPTH           32    /* [V] line 175 */

/* Touch types. [V] ftsSoftware.h:364-369 */
#define FTS_TOUCH_FINGER  0x01u
#define FTS_TOUCH_GLOVE   0x02u
#define FTS_TOUCH_STYLUS  0x03u
#define FTS_TOUCH_PALM    0x04u
#define FTS_TOUCH_HOVER   0x05u

/* ---- timing and geometry (this board) ---------------------------------------- */
#define FTS_RESET_LOW_US        10000u  /* [V] ftsCore.c:109-113 mdelay(10) then release */
#define FTS_SPI_CS_DELAY_US     10u     /* [V] ftsHardware.h:67-68 SPI_DELAY_CS */
#define FTS_READY_POLL_MS       100u    /* [V] GENERAL_TIMEOUT, 3 attempts (RETRY_SYSTEM_RESET) */
#define FTS_READY_ATTEMPTS      3
#define FTS_SYS_INFO_SIZE       208u    /* [V] ftsCore.c:526-534 */

/* Scan mode selector values. [V] ftsSoftware.h:86-89, used by setScanMode (ftsCore.c:338).
 * The third byte is the per-feature enable mask, so 0x01 is "sensing on" and 0x00 "sensing off"
 * exactly as fts.c:1277-1307, 1732-1734 and 5553-5556 use them. */
#define FTS_SCAN_MODE_ACTIVE     0x00u  /* [V] ftsSoftware.h:86 */
#define FTS_SCAN_MODE_LOW_POWER  0x01u  /* [V] :87 */
#define FTS_SCAN_MODE_JIG_1      0x02u  /* [V] :88 */
#define FTS_SCAN_MODE_LOCKED     0x03u  /* [V] :89 */
#define FTS_SCAN_ENABLE_SENSING  0x01u
#define FTS_SCAN_DISABLE_SENSING 0x00u

/* Event dispatch: the controller's first byte is the id, and the handler index is its high nibble
 * ([V] fts.c:4846-4855, which also stops the batch at EVT_ID_NOEVENT). */
#define FTS_EVENT_ID(byte)       ((byte) & 0xF0u)
#define FTS_EVENT_INDEX(byte)    ((byte) >> 4)
#define FTS_WRITE_CHUNK         1024u   /* [V] ftsHardware.h:50-58 */
#define FTS_READ_CHUNK          1024u
#define FTS_DMA_CHUNK           32u     /* [V] fillFlash DMA_CHUNK */
#define FTS_FLASH_PAGE_SIZE     4096u   /* [V] FLASH_PAGE_SIZE */
#define FTS_MAX_TOUCHES         10u     /* [V] TOUCH_ID_MAX, fts.h:131 */
#define FTS_SUPER_RESOLUTION    1       /* [S] odin-sm8350.dtsi:111 */
#define FTS_AXIS_X_MAX          10800u  /* [S] line 104, reported as ABS max 10799 */
#define FTS_AXIS_Y_MAX          24000u  /* [S] line 105, reported as ABS max 23999 */
#define FTS_FW_NAME             "st_fts_k8.ftb"       /* [S] line 113 */
#define FTS_FW_THP_NAME         "st_fts_k8_thp.ftb"   /* [S] line 114 */
#define FTS_TP_VENDOR           0x38u    /* [S] line 170 */
#define FTS_TP_COLOR            0x32u    /* [S] line 171 */
#define FTS_SUPPORT_FOD         1        /* [S] line 110 */

/* Memory area bases, in 32-bit words as the vendor stores them.
 * [V] ftsHardware.h:139-147: code 0x00000000, CX 0x00007000, config 0x00007C00. */
#define FTS_FLASH_ADDR_CODE     0x00000000u
#define FTS_FLASH_ADDR_CX       0x00007000u
#define FTS_FLASH_ADDR_CONFIG   0x00007C00u

/* ---- .ftb image header ------------------------------------------------------- */
#define FTS_FW_HEADER_SIZE      64u      /* [V] ftsHardware.h:157-167 */
#define FTS_FW_SIGNATURE        0xAA55AA55u
#define FTS_FW_FTB_VERSION      0x00000001u
/* Byte offsets inside the header, all little-endian 32-bit fields. [V] parseBinFile,
 * ftsFlash.c:358-562. */
#define FTS_FW_OFF_SIGNATURE    0
#define FTS_FW_OFF_VERSION      4
#define FTS_FW_OFF_TARGET       8      /* [8] = chip id low, [9] = chip id high */
#define FTS_FW_OFF_SVN          12
#define FTS_FW_OFF_FW_VER       16     /* FW_BIN_VER_OFFSET */
#define FTS_FW_OFF_CONFIG_ID    20     /* FW_BIN_CONFIG_ID_OFFSET */
#define FTS_FW_OFF_CONFIG_VER   24
#define FTS_FW_OFF_RELEASE      36     /* externalRelease[8], same-FW detection */
#define FTS_FW_OFF_SEC0_SIZE    44     /* code */
#define FTS_FW_OFF_SEC1_SIZE    48     /* panel config */
#define FTS_FW_OFF_SEC2_SIZE    52     /* CX area */
#define FTS_FW_OFF_SEC3_SIZE    56
#define FTS_FW_OFF_HEADER_CRC   60
#define FTS_FW_OFF_PAGE_COUNTS  280    /* four single-byte page counts: code, panel, cx, config */
#define FTS_FW_BYTES_ALIGN      4u     /* trailing content CRC */

/* ---- transport contract ------------------------------------------------------ */
struct fts_bus {
    void *ctx;
    /* One transaction. tx may be NULL for a receive, rx NULL for a send. keep_cs holds the
     * line low so the caller can follow it with the read phase of a command. */
    int (*xfer)(void *ctx, const uint8_t *tx, uint8_t *rx, size_t len, int keep_cs);
    void (*delay_us)(void *ctx, unsigned us);
    void (*delay_ms)(void *ctx, unsigned ms);
};

struct fts_touch {
    uint32_t id;
    uint32_t type;
    uint32_t x, y;
    uint32_t major, minor;
    int32_t angle;
};

/* Returns 0 on success, or one of the negative codes below. */
#define FTS_OK              0
#define FTS_ERR_BUS      (-5)
#define FTS_ERR_TIMEOUT  (-110)
#define FTS_ERR_NODEV    (-19)
#define FTS_ERR_FORMAT   (-71)
#define FTS_ERR_PARAM    (-22)

/* Low level framed access. */
int fts_write_hw_reg(struct fts_bus *bus, uint32_t address, const uint8_t *data, size_t len);
int fts_read_hw_reg(struct fts_bus *bus, uint32_t address, uint8_t *out, size_t len);
int fts_read_memory(struct fts_bus *bus, uint32_t opcode, uint16_t address, uint8_t *out, size_t len);
int fts_write_memory(struct fts_bus *bus, uint32_t opcode, uint16_t address, const uint8_t *data, size_t len);

/* FIFO: read up to `max_events` 8-byte events. Returns the count read, or a negative code.
 * The controller reports how many events remain in byte 7 of the first read. */
int fts_fifo_read_events(struct fts_bus *bus, uint8_t *events, unsigned max_events, unsigned *remaining);

/* Sequence steps quoted from the driver. */
int fts_spi4_mode_set(struct fts_bus *bus);
/* Set the scan mode with the vendor's own frame; low power takes a two-byte command. */
int fts_scan_mode_set(struct fts_bus *bus, uint8_t mode, uint8_t settings);
int fts_clear_interrupt(struct fts_bus *bus);
int fts_read_chip_id(struct fts_bus *bus, uint8_t *id0, uint8_t *id1);
int fts_system_reset(struct fts_bus *bus, uint8_t boot_mode);
int fts_wait_controller_ready(struct fts_bus *bus);
int fts_read_sys_info(struct fts_bus *bus, uint8_t *out, size_t len);

/* Header validation and the flash arithmetic the driver derives from it. */
int fts_ftb_check(const uint8_t *image, size_t size, uint32_t *payload_size);
int fts_ftb_field(const uint8_t *image, unsigned offset, uint32_t *out);
void fts_ftb_area_words(const uint8_t *image, uint32_t *code_words, uint32_t *cx_start_words,
                        uint32_t *config_start_words);

/* CRC-8 with polynomial 0x9B, MSB first, as used to guard lockdown writes.
 * [V] calculateCRC8, ftsCore.c:1016-1046. */
int fts_crc8(const uint8_t *data, size_t size, uint8_t *out);

/* Decode one 8-byte point event in this board's configuration (super resolution on).
 * [V] fts.c:3896-3921. */
int fts_decode_point(const uint8_t *event, struct fts_touch *out);

/* ---- flash burn path ----------------------------------------------------------
 * The ten steps of flash_burn in ftsFlash.c:1016-1197, split so each byte sequence is
 * testable on its own. Every frame below is the vendor's literal command array. */
#define FTS_FLASH_RETRY_COUNT   200u   /* [V] ftsFlash.h:37-41 */
#define FTS_FLASH_WAIT_MS        50u   /* [V] same, so 200 x 50 ms = 10 s */
#define FTS_FLASH_PAGE_BITS       48u  /* [V] SALIXP has 48 pages; page 31 is bit 0 of word 3?
                                        * The vendor writes a six-byte mask, so 48 bits: word 0
                                        * covers pages 0..23 with the 0xFF pattern below. */
#define FTS_FLASH_STAGE_ADDR  FTS_DMA_STAGING_ADDR   /* [V] fillFlash stages at 0x00100000 */

/* Hold the M3 core, then re-apply the SPI4 remux. [V] ftsFlash.c:260-343. */
int fts_hold_m3(struct fts_bus *bus);
/* Unlock the flash and the erase path. [V] the pairs FTS_FLASH_UNLOCK_A/B and erase unlock. */
int fts_flash_unlock(struct fts_bus *bus);
int fts_flash_erase_unlock(struct fts_bus *bus);
/* UVLO and automatic power down, written before erasing. [V] cmd and cmd1 in step 3. */
int fts_flash_power_guards(struct fts_bus *bus);
/* Set the erase page mask. `mask` is six bytes as the vendor writes them. */
int fts_flash_set_page_mask(struct fts_bus *bus, const uint8_t mask[6]);
/* Erase one page: the three writes in the SALIXP branch. [V] ftsFlash.c:702-736. */
int fts_flash_erase_page(struct fts_bus *bus, const uint8_t mask[6]);
/* Poll the flash busy register until it reports ready. [V] wait_for_flash_ready, 200 x 50 ms. */
int fts_flash_wait_ready(struct fts_bus *bus, uint32_t status_reg);
/* Stage one DMA chunk of the image at the staging address. [V] fillFlash, 32 bytes per write. */
int fts_flash_stage(struct fts_bus *bus, uint32_t address_words, const uint8_t *data, size_t len);
/* Program the DMA transfer of `byte_count` bytes and start it. [V] the 0x72 config frame with
 * word count encoded as byte_count / 4 - 1, and the 0x6B start frame ending in 0xC0. */
int fts_flash_program(struct fts_bus *bus, uint32_t target_words, uint32_t byte_count);
/* The whole sequence for one section, in the vendor's order. */
int fts_flash_burn_section(struct fts_bus *bus, const uint8_t *image, size_t size,
                           uint32_t target_words, const uint8_t erase_mask[6]);

#endif /* FTS_PROTOCOL_H */
