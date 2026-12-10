/* SPDX-License-Identifier: MIT */
/*
 * Layer 6a: the first write this launcher ever makes to this board's pin
 * controller, and it is deliberately a poke-and-restore.
 *
 * Round 5 measured (read only) that the four lanes of the serial engine behind
 * the touch panel -- gpio48/49/50/51 -- are still plain GPIO when the launcher
 * runs: Android only gets them muxed because its own vendor device tree hands
 * the engine a pinctrl-0, which does us no good before handoff. So the round
 * that talks to the panel has to mux them. Before writing a pin controller
 * blind, this round proves three things on hardware and reports them:
 *
 *   1. the cell we aim at still holds exactly what round 5 read this same boot,
 *      and its mux field really is GPIO -- a cell that moved is never touched;
 *   2. a write of the QUP function value lands where we aimed (read-back match);
 *   3. the original 32-bit value goes back bit for bit, so the board we hand
 *      over to Android is the board we found.
 *
 * Everything here is one shared helper shape: read, preflight, write, verify,
 * restore, verify. The writer is injected so a host test can prove the same
 * ordering without hardware -- including the paths where a write does not take.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <touch_nvt.h>

#define KSHIM_SE_MUX_LANE_COUNT 4U

typedef struct {
    bool attempted;
    uint32_t pin[KSHIM_SE_MUX_LANE_COUNT];
    uint64_t ctl_addr[KSHIM_SE_MUX_LANE_COUNT];
    uint32_t before[KSHIM_SE_MUX_LANE_COUNT];    /* read this boot, pre-write  */
    uint32_t asked[KSHIM_SE_MUX_LANE_COUNT];     /* value we wrote             */
    uint32_t after[KSHIM_SE_MUX_LANE_COUNT];     /* read back after the write  */
    uint32_t restored[KSHIM_SE_MUX_LANE_COUNT];  /* read back after restore    */
    uint32_t refused;      /* bit i set: preflight failed, nothing was written */
    uint32_t mismatches;   /* bit i set: read-back did not match what we wrote */
    uint32_t unrestored;   /* bit i set: the cell is NOT back to `before`      */
} kshim_se_mux_probe_t;

typedef uint32_t (*kshim_se_mux_reader)(uint64_t address, void *context);
typedef void (*kshim_se_mux_writer)(uint64_t address, uint32_t value, void *context);

/* basis is the read-only snapshot from round 5; without it nothing is written.
 * Returns 0 (possibly with refusals recorded) or -EINVAL on bad arguments. */
int kshim_se_mux_probe(kshim_se_mux_reader read, kshim_se_mux_writer write, void *context,
                       const struct kshim_nvt_mmio *basis, kshim_se_mux_probe_t *out);

void kshim_se_mux_record(const kshim_se_mux_probe_t *probe);
int kshim_se_mux_snapshot(kshim_se_mux_probe_t *probe);
void kshim_se_mux_report(const kshim_se_mux_probe_t *probe);
/* Publishes /chosen:kshim,nvt-mux-v1 (28 cells). A libfdt error is diagnostic
 * only and must never stop the payload boot. */
int kshim_se_mux_export(void *fdt);

#define KSHIM_SE_MUX_EXPORT_VERSION 1U
