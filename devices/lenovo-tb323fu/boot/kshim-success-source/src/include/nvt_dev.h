/* SPDX-License-Identifier: MIT */
/*
 * Novatek NT36xxx (NT36536 on TB323FU / "baldur") SPI contract.
 *
 * Transcribed from the kernel driver this board actually uses:
 *   packages/kernel/patches/0164-Input-touchscreen-import-NT36536-host-download-SPI-d.patch
 *   (drivers/input/touchscreen/nt36536: nt36xxx.h, nt36xxx_mem_map.h, nt36xxx.c)
 * plus the TB323FU fixes in patches/0165 and patches/0166. Nothing here is
 * inferred: if patches/0164 does not state it, it does not belong in this file.
 *
 * The Y700 Gen 2 work (NT36523N on SM8475) is a different controller and a
 * different kernel driver, so it is not a source of constants for this file.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* --- wire protocol ------------------------------------------------------- */

/* A 24-bit chip address is addressed as a page plus a byte offset. Bit 7 of the
 * first byte on the wire is the direction: CTP_SPI_WRITE() ORs 0x80 in
 * (SPI_WRITE_MASK) and CTP_SPI_READ() clears it (SPI_READ_MASK).
 *   set page : {0xFF, (addr >> 15) & 0xFF, (addr >> 7) & 0xFF}  3-byte write
 *   write    : {(addr & 0x7F) | 0x80, value}                    2-byte write
 *   read     : {addr & 0x7F}, then [dummy][payload...] on MISO
 * The page command byte 0xFF already carries the write bit. A read returns the
 * echoed command byte plus KSHIM_NVT_DUMMY_BYTES before the payload, which is
 * why the vendor driver copies its response from rbuf + 2. */
#define KSHIM_NVT_CMD_SET_PAGE 0xFFU
#define KSHIM_NVT_PAGE_HI_SHIFT 15U
#define KSHIM_NVT_PAGE_MID_SHIFT 7U
#define KSHIM_NVT_PAGE_LOW_SHIFT 0U
#define KSHIM_NVT_WRITE_BIT 0x80U
#define KSHIM_NVT_READ_OFFSET_MASK 0x7FU
#define KSHIM_NVT_PAGE_BYTES 3U
#define KSHIM_NVT_DUMMY_BYTES 1U

/* Vendor transfer sizes. nvt_write_firmware() moves 63 KiB per SPI write, and
 * reads come back in 8 KiB slices; both stay well clear of a single SE FIFO. */
#define KSHIM_NVT_TRANSFER_LEN (63U * 1024U)
#define KSHIM_NVT_READ_LEN (8U * 1024U)

/* --- event buffer map (offsets inside EVENT_BUF_ADDR) -------------------- */

enum kshim_nvt_event_map {
    KSHIM_NVT_EVENT_HOST_CMD = 0x50,
    KSHIM_NVT_EVENT_HANDSHAKING_or_SUB_CMD_BYTE = 0x51,
    KSHIM_NVT_EVENT_RESET_COMPLETE = 0x60,
    KSHIM_NVT_EVENT_FWINFO = 0x78,
    KSHIM_NVT_EVENT_PROJECTID = 0x9A,
};

/* --- reset state -------------------------------------------------------- */

/* nvt_check_fw_reset_state() accepts [wanted, RESET_STATE_MAX] and polls
 * 10 ms x 50 (10 x for RESET_STATE_INIT). Waiting only for "some value in the
 * 0xA0..0xAF band" is not enough: the report window keeps returning garbage
 * until NORMAL_RUN is reached. */
enum kshim_nvt_reset_state {
    KSHIM_NVT_RESET_STATE_INIT = 0xA0,      /* IC reset */
    KSHIM_NVT_RESET_STATE_REK,              /* ReK baseline */
    KSHIM_NVT_RESET_STATE_REK_FINISH,       /* baseline ready */
    KSHIM_NVT_RESET_STATE_NORMAL_RUN,       /* reports usable from here */
    KSHIM_NVT_RESET_STATE_MAX = 0xAF,
};
#define KSHIM_NVT_RESET_POLL_US 10000U
#define KSHIM_NVT_RESET_RETRIES 50U
#define KSHIM_NVT_RESET_RETRIES_INIT 10U

/* --- software reset and host commands ---------------------------------- */

#define KSHIM_NVT_SWRST_55 0x55U   /* nvt_sw_reset            */
#define KSHIM_NVT_SWRST_AA 0xAAU   /* nvt_sw_reset_idle       */
#define KSHIM_NVT_SWRST_69 0x69U   /* nvt_bootloader_reset    */
#define KSHIM_NVT_ENG_RST_5A 0x5AU /* nvt_eng_reset           */
#define KSHIM_NVT_HOST_CMD_FW_CRC_ENABLE 0xAEU
#define KSHIM_NVT_AUTO_COPY_TX_EN_69 0x69U
#define KSHIM_NVT_AUTO_COPY_TX_EN_56 0x56U
#define KSHIM_NVT_POR_CD_A0 0xA0U
#define KSHIM_NVT_BOOT_RDY_ON 1U
#define KSHIM_NVT_BOOT_RDY_OFF 0U
#define KSHIM_NVT_BOOT_READY_DELAY_US 5000U

/* --- register discovery ------------------------------------------------- */

/* Which register family the chip answers depends on its version/trim, exactly
 * as in nt36xxx_mem_map.h. For NT36536 the cascade and single maps share every
 * address this shim needs, and both differ from the older ISP families. */
struct kshim_nvt_hw_regs {
    uint32_t chip_ver_trim;
    uint32_t swrst_sif;
    uint32_t crc_err_flag;
};

static const struct kshim_nvt_hw_regs kshim_nvt_regs_new = {
    0x1FB104U, 0x1FB43EU, 0x1FB535U,
};
static const struct kshim_nvt_hw_regs kshim_nvt_regs_old_w_isp = {
    0x3F004U, 0x3F0FEU, 0x3F135U,
};
static const struct kshim_nvt_hw_regs kshim_nvt_regs_legacy_w_isp = {
    0x1F64EU, 0x1F01AU, 0U,
};

/* The subset of nvt_ts_mem_map that a boot menu needs: the event window and the
 * Phase-2 host-download control words. Values are identical for
 * NT36536_cascade_memory_map and NT36536_single_memory_map in patches/0164. */
struct kshim_nvt_mem_map {
    uint32_t event_buf;
    uint32_t boot_rdy;
    uint32_t tx_auto_copy_en;
    uint32_t spi_dma_tx_info;
    uint32_t bld_length, ilm_length, dlm_length;
    uint32_t bld_des, ilm_des, dlm_des;
    uint32_t g_ilm_checksum, g_dlm_checksum;
    uint32_t r_ilm_checksum, r_dlm_checksum;
    uint32_t dma_crc_en, bld_ilm_dlm_crc, dma_crc_flag;
    uint32_t enb_casc_addr;
    uint8_t enb_casc_mask;
};

static const struct kshim_nvt_mem_map kshim_nvt_map_nt36536 = {
    .event_buf = 0x130900U,
    .boot_rdy = 0x1FB50DU,
    .tx_auto_copy_en = 0x1FC825U,
    .spi_dma_tx_info = 0x1FC814U,
    .bld_length = 0x1FB518U, .ilm_length = 0x1FCC34U, .dlm_length = 0x1FCC44U,
    .bld_des = 0x1FB514U,   .ilm_des = 0x1FCC30U,   .dlm_des = 0x1FCC40U,
    .g_ilm_checksum = 0x1FCC38U, .g_dlm_checksum = 0x1FCC48U,
    .r_ilm_checksum = 0x1FCC7CU, .r_dlm_checksum = 0x1FCC80U,
    .dma_crc_en = 0x1FB51BU, .bld_ilm_dlm_crc = 0x1FB532U, .dma_crc_flag = 0x1FB534U,
    .enb_casc_addr = 0x1FB12CU, .enb_casc_mask = 0x01U,
};

/* --- pure encoding helpers (host-testable, no bus) ---------------------- */

/* Builds the 3-byte set-page command for addr. */
static inline void kshim_nvt_page_command(uint32_t addr, uint8_t *out)
{
    out[0] = KSHIM_NVT_CMD_SET_PAGE;
    out[1] = (uint8_t)((addr >> KSHIM_NVT_PAGE_HI_SHIFT) & 0xFFU);
    out[2] = (uint8_t)((addr >> KSHIM_NVT_PAGE_MID_SHIFT) & 0xFFU);
}

/* One byte write to addr: the offset byte keeps the write bit. */
static inline void kshim_nvt_write_command(uint32_t addr, uint8_t value, uint8_t *out)
{
    out[0] = (uint8_t)((addr & 0x7FU) | KSHIM_NVT_WRITE_BIT) & 0xFFU;
    out[1] = value;
}

/* Read priming byte: offset with the write bit cleared. */
static inline uint8_t kshim_nvt_read_command(uint32_t addr)
{
    return (uint8_t)(addr & KSHIM_NVT_READ_OFFSET_MASK);
}

/* nvt_check_fw_reset_state() acceptance. */
static inline bool kshim_nvt_reset_state_ok(uint8_t value, uint8_t wanted)
{
    return value >= wanted && value <= KSHIM_NVT_RESET_STATE_MAX;
}

