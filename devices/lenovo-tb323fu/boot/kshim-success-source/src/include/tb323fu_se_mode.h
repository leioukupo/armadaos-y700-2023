/* SPDX-License-Identifier: MIT */
/*
 * Layer 6d: the first word this launcher ever writes inside a serial engine,
 * and it is a borrow-and-return of exactly one bit.
 *
 * 层6c read the engine and found it parked in DMA mode: SE_GENI_DMA_MODE_EN
 * (0x258) bit 0 set, and with it GENI_IF_DISABLE_RO (0x64) bit 0 -- "the FIFO
 * interface is disabled". Upstream's geni_se_io_set_mode() clears that same bit
 * in 0x258 before doing anything through the FIFOs, which is why the reading is
 * not a dead end: the FIFO interface is not fused off, it is switched off by the
 * mode the previous owner chose.
 *
 * The panel round (R3) has to know which of the two stories is true on this
 * silicon before it builds a transfer on top of it, and there is only one way
 * to ask: clear the bit, look at 0x64, and put the byte back. Everything else
 * stays untouched -- no IRQ enables, no command, no sequencer, no DMA ring. The
 * write is legal only while the engine is clocked (the same claim/release from
 * 层6b) and only if the cell still holds the value this same boot read a moment
 * ago; the restore runs whatever the answer turns out to be, because Android's
 * own touch driver is wired to the GPI DMA path in the vendor device tree and
 * must find the engine in the mode it expects.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <tb323fu_se_clock.h>
#include <tb323fu_se_observe.h>
#include <touch_nvt.h>

/* Fields, from upstream include/linux/soc/qcom/geni-se.h. */
#define KSHIM_SE_DMA_MODE_EN      (1U << 0)   /* SE_GENI_DMA_MODE_EN 0x258 */
#define KSHIM_SE_FIFO_IF_DISABLE  (1U << 0)   /* GENI_IF_DISABLE_RO  0x64  */

typedef struct {
    bool attempted;          /* we wrote 0x258 (and put it back)               */
    bool refused;            /* a preflight failed: nothing was written        */
    bool clock_claimed;      /* the engine was clocked for the whole sequence  */
    bool branch_running;     /* its own status said powered at that moment     */
    bool readback_match;     /* 0x258 reads back what we asked for             */
    bool restored_match;     /* 0x258 is back to the value found this boot     */
    bool fifo_cleared;       /* 0x64 bit0 dropped while DMA mode was off       */
    bool fifo_restored;      /* 0x64 bit0 came back after the restore          */
    uint64_t se_base;
    uint32_t dma_before, dma_asked, dma_readback, dma_restored;
    uint32_t ifdis_before, ifdis_while, ifdis_after;
    uint32_t polls_at_ack;
} kshim_se_mode_probe_t;

/* se_basis is this boot's 层6c reading of the engine, gcc_basis the read round's
 * snapshot of the clock cells. Without both, nothing is written. */
int kshim_se_mode_probe(kshim_se_clock_reader read, kshim_se_clock_writer write,
                        kshim_se_clock_pause pause, void *context,
                        const struct kshim_nvt_mmio *gcc_basis,
                        const kshim_se_observe_t *se_basis, kshim_se_mode_probe_t *out);

void kshim_se_mode_record(const kshim_se_mode_probe_t *probe);
int kshim_se_mode_snapshot(kshim_se_mode_probe_t *probe);
void kshim_se_mode_report(const kshim_se_mode_probe_t *probe);
/* Publishes /chosen:kshim,se-mode-v<version> (12 cells). */
int kshim_se_mode_export(void *fdt);

/* flags cell, bit order frozen. */
#define KSHIM_SE_MODE_FLAG_ATTEMPTED      (1U << 0)
#define KSHIM_SE_MODE_FLAG_REFUSED        (1U << 1)
#define KSHIM_SE_MODE_FLAG_CLOCK_CLAIMED  (1U << 2)
#define KSHIM_SE_MODE_FLAG_BRANCH_RUNNING (1U << 3)
#define KSHIM_SE_MODE_FLAG_READBACK       (1U << 4)
#define KSHIM_SE_MODE_FLAG_RESTORED       (1U << 5)
#define KSHIM_SE_MODE_FLAG_FIFO_CLEARED   (1U << 6)
#define KSHIM_SE_MODE_FLAG_FIFO_RESTORED  (1U << 7)

#define KSHIM_SE_MODE_EXPORT_VERSION 1U
