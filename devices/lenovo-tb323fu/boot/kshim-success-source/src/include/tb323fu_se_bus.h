/* SPDX-License-Identifier: MIT */
/*
 * Layer 8 (R2a): drive this serial engine through the FIFO path once, in
 * **loopback**, and hand every cell back.
 *
 * 层6f settled the architecture question -- clearing the writable
 * SE_FIFO_IF_DISABLE(0x2008) bit makes the read-only status admit the FIFO
 * interface, so the panel round does not need GPI descriptor rings or an SMMU
 * context. The next unknown is not the panel at all: it is whether *this*
 * engine, at this boot stage, will actually run a FIFO command to completion.
 * If it will not, everything after it (NOP, FWINFO, report window) is moot, and
 * a failure would be ambiguous -- engine, pins, or controller?
 *
 * So this round removes the panel and the pads from the experiment. SPI loopback
 * (`SPI_GENI_SE_LOOPBACK`, 0x22c) keeps the bytes inside the engine: no pin is
 * muxed, no reset line is touched, nothing on the board can see it. A four-byte
 * TX+RX segment has to come back out of the RX FIFO with the same bytes. That
 * single fact exercises: the clock claim, the 0x2008 lock, CrGeniInit's own
 * gates (protocol in FW_REVISION_RO, FIFO interface open, engine idle, FIFO
 * depths sane), the TX FIFO watermark pump, M_CMD + M_IRQ_STATUS completion,
 * the RX FIFO drain, and CS assert/deassert commands.
 *
 * Handback is measured, not promised. CrDK's `CrGeniQuiesce()` restores the 26
 * registers it saved, but it writes three cells it never saves --
 * FORCE_DEFAULT_REG (0x20) among them -- and that one is a mode bit that outlives
 * the transfer, so this round saves and restores it itself. Then all 27
 * must-match cells are read again and compared with what this boot read before
 * init; the transaction scratch cells (M_CMD0, M_CMD_CTRL_REG, M_IRQ_STATUS,
 * S_CMD_CTRL and the two TRANS_LEN cells) are published but not judged, because
 * a command word sitting in a scratch register is exactly what any SPI driver
 * leaves behind.
 *
 * Preflight is the same discipline as 层6c/6d/6f: this boot's snapshot has to
 * name this engine, the clock claim has to succeed (or nothing is read or
 * written inside the SE at all), and the FIFO lock has to actually open, because
 * CrGeniInit refuses a closed one and pretending otherwise just burns a round.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <tb323fu_se_clock.h>
#include <touch_nvt.h>

/* 26 registers CrDK saves itself + FORCE_DEFAULT_REG, which it writes but does
 * not save. Order is the export's order: append, never reorder. */
#define KSHIM_SE_BUS_MATCH_COUNT 27U
/* Scratch cells a driver is allowed to leave dirty; published, not judged. */
#define KSHIM_SE_BUS_SCRATCH_COUNT 6U

/* The transfer this round runs. Four bytes is the smallest payload that proves
 * the packing and the FIFO pump without any protocol meaning at all. */
#define KSHIM_SE_BUS_PAYLOAD_BYTES 4U
/* First real speed for this engine. Deliberately below both the vendor DT's
 * 19.2 MHz and the 4.8 MHz Android trial: this round never reaches a pad, and
 * a slower divider is the one variable we do not want to be guessing about. */
#define KSHIM_SE_BUS_SPEED_HZ 2400000U

typedef uint64_t (*kshim_se_bus_now)(void *context);
typedef void (*kshim_se_bus_delay)(void *context, uint32_t microseconds);

typedef struct {
    bool attempted;
    bool refused;                /* preflight failed: nothing inside the SE written */
    bool clock_claimed;
    bool fifo_lock_was_closed;   /* 0x2008 bit0 was set when we found it            */
    bool fifo_lock_opened;       /* we cleared it and read it back clear            */
    bool if_disable_opened;      /* read-only +0x64 followed the lock (层6f again)  */
    bool fifo_lock_restored;
    bool no_timer;               /* now_us not injected -> CrGeni cannot be used    */
    bool init_ok, xfer_ok, echo_ok;
    bool loopback_readback_on, loopback_back_to_found;
    bool force_default_restored; /* the cell CrDK writes without saving             */
    bool all_match;
    int init_result, xfer_result;
    uint64_t se_base, se_size;
    uint32_t match_offset[KSHIM_SE_BUS_MATCH_COUNT];
    uint32_t match_before[KSHIM_SE_BUS_MATCH_COUNT];
    uint32_t match_after[KSHIM_SE_BUS_MATCH_COUNT];
    uint32_t scratch_offset[KSHIM_SE_BUS_SCRATCH_COUNT];
    uint32_t scratch_before[KSHIM_SE_BUS_SCRATCH_COUNT];
    uint32_t scratch_after[KSHIM_SE_BUS_SCRATCH_COUNT];
    uint32_t mismatch_count, mismatch_offset, mismatch_expected, mismatch_found;
    uint32_t if_disable_before, if_disable_open, if_disable_after;
    uint32_t lock_before, lock_cleared, lock_after;
    uint32_t loopback_found, loopback_asked, loopback_on, loopback_after;
    uint32_t ser_clk_before, ser_clk_after, force_default_before, force_default_after;
    uint32_t tx_word, rx_word, irq_at_done;
    kshim_se_clock_probe_t clock;
} kshim_se_bus_trial_t;

/* claim -> open the FIFO lock -> CrGeniInit -> loopback transfer -> Quiesce ->
 * restore the lock -> release the clock. Every step that can fail is published;
 * the release runs on every path. Returns 0, or -EINVAL on bad arguments. */
int kshim_se_bus_trial(kshim_se_clock_reader read, kshim_se_clock_writer write,
                       kshim_se_clock_pause pause, kshim_se_bus_now now,
                       kshim_se_bus_delay delay_us, void *context,
                       const struct kshim_nvt_mmio *basis,
                       const struct kshim_nvt_board *board, kshim_se_bus_trial_t *out);

void kshim_se_bus_record(const kshim_se_bus_trial_t *trial);
int kshim_se_bus_snapshot(kshim_se_bus_trial_t *trial);
void kshim_se_bus_report(const kshim_se_bus_trial_t *trial);
/* Publishes /chosen:kshim,se-bus-v<version>. */
int kshim_se_bus_export(void *fdt);

/* flags cell, bit order frozen (append, never reorder). */
#define KSHIM_SE_BUS_FLAG_ATTEMPTED        (1U << 0)
#define KSHIM_SE_BUS_FLAG_REFUSED          (1U << 1)
#define KSHIM_SE_BUS_FLAG_CLOCK_CLAIMED    (1U << 2)
#define KSHIM_SE_BUS_FLAG_LOCK_WAS_CLOSED  (1U << 3)
#define KSHIM_SE_BUS_FLAG_LOCK_OPENED      (1U << 4)
#define KSHIM_SE_BUS_FLAG_IF_DISABLE_OPEN  (1U << 5)
#define KSHIM_SE_BUS_FLAG_LOCK_RESTORED    (1U << 6)
#define KSHIM_SE_BUS_FLAG_NO_TIMER         (1U << 7)
#define KSHIM_SE_BUS_FLAG_INIT_OK          (1U << 8)
#define KSHIM_SE_BUS_FLAG_XFER_OK          (1U << 9)
#define KSHIM_SE_BUS_FLAG_ECHO_OK          (1U << 10)
#define KSHIM_SE_BUS_FLAG_LOOPBACK_ON      (1U << 11)
#define KSHIM_SE_BUS_FLAG_LOOPBACK_BACK    (1U << 12)
#define KSHIM_SE_BUS_FLAG_FORCE_RESTORED   (1U << 13)
#define KSHIM_SE_BUS_FLAG_ALL_MATCH        (1U << 14)
#define KSHIM_SE_BUS_FLAG_CLOCK_RESTORED   (1U << 15)

#define KSHIM_SE_BUS_EXPORT_VERSION 1U
