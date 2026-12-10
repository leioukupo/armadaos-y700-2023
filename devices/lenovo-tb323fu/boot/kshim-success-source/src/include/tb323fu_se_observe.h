/* SPDX-License-Identifier: MIT */
/*
 * Layer 6c: look inside the serial engine itself -- with its clock claimed, and
 * without writing a single word to it.
 *
 * Rounds 6a and 6b proved the launcher can drive the pin controller and the
 * clock controller and put both back. The round that talks to the touch panel
 * has to program this engine, and the configuration it needs is not guessable:
 * which GENI firmware the block runs (the register family decides which SPI
 * config offsets exist at all), whether DMA mode is already enabled (on the
 * previous generation a DMA-attached SE reset the SoC when poked from a
 * non-Linux context), whether either command engine is busy, and what the FIFOs
 * hold. Reading those cells is also the first test that the clock claim from 6b
 * is worth anything: an unclocked GENI block is not merely unreadable, on this
 * family a load from it can hang the bus.
 *
 * So the rule here is narrower than it looks: claim the clock, re-read the
 * branch's own status, and touch the engine only while that status says it is
 * powered -- never because we hoped our vote had taken. The clock is released
 * on every path, including the ones where the reads were refused.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <tb323fu_se_clock.h>
#include <touch_nvt.h>

/* 15 protocol/sequencer cells (层6c) + 4 interface-control cells (层6e). */
#define KSHIM_SE_OBS_COUNT 19U

typedef struct {
    bool attempted;            /* the engine really was read                    */
    bool branch_running;       /* status said powered at the moment of the read */
    bool no_reads;             /* we refused to read anything                   */
    bool bad_se;               /* the device tree's SE window was unusable      */
    uint64_t se_base;
    uint32_t halt_at_read;     /* the status word that authorised the reads     */
    uint32_t reads;
    uint32_t offset[KSHIM_SE_OBS_COUNT];
    uint32_t value[KSHIM_SE_OBS_COUNT];
    kshim_se_clock_probe_t clock;   /* the claim/release that made this safe   */
} kshim_se_observe_t;

/* claim -> (maybe) read -> release, in one call, so no caller can forget the
 * release. board/basis come from this boot's measurement; without them nothing
 * is written and nothing is read. Returns 0, or -EINVAL on bad arguments. */
int kshim_se_observe(kshim_se_clock_reader read, kshim_se_clock_writer write,
                     kshim_se_clock_pause pause, void *context,
                     const struct kshim_nvt_mmio *basis, const struct kshim_nvt_board *board,
                     kshim_se_observe_t *out);

void kshim_se_observe_record(const kshim_se_observe_t *obs);
int kshim_se_observe_snapshot(kshim_se_observe_t *obs);
void kshim_se_observe_report(const kshim_se_observe_t *obs);
/* Publishes /chosen:kshim,se-obs-v<version> (46 cells at v2, 38 at v1). */
int kshim_se_observe_export(void *fdt);

/* flags cell, bit order frozen. */
#define KSHIM_SE_OBS_FLAG_CLAIMED        (1U << 0)
#define KSHIM_SE_OBS_FLAG_BRANCH_RUNNING (1U << 1)
#define KSHIM_SE_OBS_FLAG_NO_READS       (1U << 2)
#define KSHIM_SE_OBS_FLAG_BAD_SE         (1U << 3)

/* v1 published 15 entries; v2 appends 4 more at the end of the pair list, so a
 * v1 decoder still reads the leading cells of a v2 record. */
#define KSHIM_SE_OBS_EXPORT_VERSION 2U
