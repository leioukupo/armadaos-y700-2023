/* SPDX-License-Identifier: MIT */
/*
 * Layer 6b: claim the serial engine's clock, prove it answered, put it back.
 *
 * Round 5 measured that the boot loader leaves this engine's branch off: the
 * shared wrap vote register reads 0 and the branch's own status register still
 * has the "halted" shape. So the round that talks to the panel has to enable
 * the clock itself, and the round before that has to prove two things without
 * leaving anything changed: the enable bit in the vote register really takes,
 * and the branch reports it in its status register.
 *
 * 层6b on hardware settled both halves, and corrected one thing this file used
 * to claim. Upstream tags the branch BRANCH_HALT_VOTED with
 * .enable_reg = 0x52018 / .enable_mask = BIT(26) / .halt_reg = 0xa9004, and I
 * read that as "the status register answers with the same enable bit". It does
 * not: with the vote held for 3.2 ms, bit 26 never showed up in 0x1a9004 across
 * 65 reads, while bit 31 -- the classic BRANCH_HALT "disabled" flag, 0 ==
 * running -- cleared, and the parent rcg's halt_ctl cleared beside it. So the
 * vote bit and the answer bit are different registers' bits, and the wait is
 * longer than the first round allowed for. That is what the 6b-fix here is:
 * watch bit 31, wait long enough to actually see it move, and publish how long
 * it took, because the round that drives the bus needs that number.
 *
 * Preflight again refuses anything we did not measure this boot, and the
 * restore runs whether or not the branch ever answers. A clock we cannot turn
 * off on the way out is a change Android never asked for -- so the answer to
 * "does this register really take a clear?" is not assumed here, it is
 * published: vote_after proves the set, ack_cleared plus the vote read-back
 * prove the clear, and rcg before / at-ack / after prove we never wrote the
 * parent but did watch it come up.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <touch_nvt.h>

/* Upstream waits 125 us and doubles before declaring a branch stuck; 400 x
 * ~50 us = 20 ms is well past the >3.2 ms 层6b measured, and a fixed budget
 * keeps this from ever becoming an unbounded spin in the boot path. */
#define KSHIM_SE_CLOCK_POLL_LIMIT 400U

typedef struct {
    bool attempted;
    bool voted;             /* internal: we wrote the vote, so release() owes it */
    bool claimed;           /* internal: the vote was written at any point      */
    bool already_on;        /* this boot saw the vote bit set: nothing written   */
    bool already_running;   /* this boot saw the branch running: nothing written */
    bool bad_addr;          /* snapshot cells are not the table's: nothing written */
    bool enabled_ack;       /* the branch's status bit reached "running"         */
    bool ack_cleared;       /* the status bit went back to "halted" after restore */
    bool vote_mismatch;     /* the vote read-back is not what we asked for       */
    bool restored_ok;       /* the vote register reads as it did before          */
    uint64_t vote_addr, halt_addr, rcg_addr;
    uint32_t vote_before, vote_asked, vote_after;
    uint32_t halt_at_enable, halt_seen, halt_after_restore;
    uint32_t rcg_before, rcg_at_ack, rcg_after;
    uint32_t polls;                        /* total waits, bounded by 2*LIMIT   */
    uint32_t polls_at_ack;                 /* waits until the branch came up    */
    uint32_t polls_at_release;             /* waits until it went back down     */
    uint32_t bit;                          /* the vote bit we exercised (26)    */
    uint32_t status_bit;                   /* where it answers: 31, 0 == up     */
} kshim_se_clock_probe_t;

/* Published as u32; "never happened" has to survive a u32 round trip. */
#define KSHIM_SE_CLOCK_NO_POLL 0xFFFFFFFFU

typedef uint32_t (*kshim_se_clock_reader)(uint64_t address, void *context);
typedef void (*kshim_se_clock_writer)(uint64_t address, uint32_t value, void *context);
/* One quanta of waiting between polls (about 50 us on hardware). Injected so a
 * host test can count polls, and so a test can script "the bit comes up on the
 * third wait" without any sleeping. */
typedef void (*kshim_se_clock_pause)(void *context);

/* basis is this boot's read-only snapshot; without it nothing is written.
 * Returns 0 (possibly with a refusal recorded) or -EINVAL on bad arguments. */
int kshim_se_clock_probe(kshim_se_clock_reader read, kshim_se_clock_writer write,
                         kshim_se_clock_pause pause, void *context,
                         const struct kshim_nvt_mmio *basis, kshim_se_clock_probe_t *out);

/* The same promise in two halves, for a round that needs the clock while it
 * works (层6c reads the serial engine with it up). claim() applies every
 * preflight and may refuse without writing anything -- in that case release()
 * has no debt to pay and is a no-op. A caller that claims must release before
 * it returns control, on every path. */
int kshim_se_clock_claim(kshim_se_clock_reader read, kshim_se_clock_writer write,
                         kshim_se_clock_pause pause, void *context,
                         const struct kshim_nvt_mmio *basis, kshim_se_clock_probe_t *out);
int kshim_se_clock_release(kshim_se_clock_reader read, kshim_se_clock_writer write,
                           kshim_se_clock_pause pause, void *context,
                           kshim_se_clock_probe_t *out);

void kshim_se_clock_record(const kshim_se_clock_probe_t *probe);
int kshim_se_clock_snapshot(kshim_se_clock_probe_t *probe);
void kshim_se_clock_report(const kshim_se_clock_probe_t *probe);
/* Publishes /chosen:kshim,se-clk-v<version> (20 cells). A libfdt error is
 * diagnostic only and must never stop the payload boot. */
int kshim_se_clock_export(void *fdt);

/* flags cell, bit order frozen (append, never reorder). */
#define KSHIM_SE_CLOCK_FLAG_ALREADY_ON    (1U << 0)
#define KSHIM_SE_CLOCK_FLAG_ENABLED_ACK   (1U << 1)
#define KSHIM_SE_CLOCK_FLAG_ACK_CLEARED   (1U << 2)
#define KSHIM_SE_CLOCK_FLAG_RESTORED_OK   (1U << 3)
#define KSHIM_SE_CLOCK_FLAG_VOTE_MISMATCH (1U << 4)
#define KSHIM_SE_CLOCK_FLAG_BAD_ADDR      (1U << 5)
#define KSHIM_SE_CLOCK_FLAG_ALREADY_RUN   (1U << 6)

/* v1 was 16 cells and watched the wrong bit; v2 appends status_bit,
 * polls_at_ack, polls_at_release and rcg_at_ack, so an older decoder still
 * reads the leading cells of a new runtime. */
#define KSHIM_SE_CLOCK_EXPORT_VERSION 2U
