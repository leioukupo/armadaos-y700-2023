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
 * Semantics taken from upstream clk-qcom (clk_branch2, ACM style: an enable
 * register that is a bitmask plus a separate status register), with the offsets
 * and bit numbers from src/include/kaanapali_hw.h -- where the branch is
 * declared BRANCH_HALT_VOTED with .enable_reg = 0x52018 / .enable_mask =
 * BIT(26) and .halt_reg = 0xa9004:
 *   - enabling sets the clock's bit in the vote register (0x52018);
 *   - the branch is up when the same bit is set in the status/halt register
 *     (0x1a9004) -- the classic "bit 31 means halted" form does NOT apply to a
 *     VOTED branch, so we watch our own bit;
 *   - disabling clears that bit again, which for this register layout is the
 *     same as writing back the value we found.
 *
 * Preflight again refuses anything we did not measure this boot, and the
 * restore runs whether or not the branch ever answers. A clock we cannot turn
 * off on the way out is a change Android never asked for -- so the answer to
 * "does this register really take a clear?" is not assumed here, it is
 * published: vote_after proves the set, ack_cleared plus the vote read-back
 * prove the clear, and rcg before/after prove we never touched the parent.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <touch_nvt.h>

/* Upstream waits 125 us and doubles; a fixed quanta and a fixed poll budget
 * keeps this from ever becoming an unbounded spin in the boot path. */
#define KSHIM_SE_CLOCK_POLL_LIMIT 64U

typedef struct {
    bool attempted;
    bool already_on;        /* preflight found the bit set: nothing was written */
    bool bad_addr;          /* snapshot cells are not the table's: nothing written */
    bool enabled_ack;       /* the status bit came up while polling             */
    bool ack_cleared;       /* the status bit went back down after the restore   */
    bool vote_mismatch;     /* the vote read-back is not what we asked for      */
    bool restored_ok;       /* the vote register reads as it did before         */
    uint64_t vote_addr, halt_addr, rcg_addr;
    uint32_t vote_before, vote_asked, vote_after;
    uint32_t halt_at_enable, halt_seen, halt_after_restore;
    uint32_t rcg_before, rcg_after;
    uint32_t polls;
    uint32_t bit;                          /* the enable bit we exercised      */
} kshim_se_clock_probe_t;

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

void kshim_se_clock_record(const kshim_se_clock_probe_t *probe);
int kshim_se_clock_snapshot(kshim_se_clock_probe_t *probe);
void kshim_se_clock_report(const kshim_se_clock_probe_t *probe);
/* Publishes /chosen:kshim,se-clk-v1 (16 cells). A libfdt error is diagnostic
 * only and must never stop the payload boot. */
int kshim_se_clock_export(void *fdt);

/* flags cell, bit order frozen for v1 (append, never reorder). */
#define KSHIM_SE_CLOCK_FLAG_ALREADY_ON   (1U << 0)
#define KSHIM_SE_CLOCK_FLAG_ENABLED_ACK  (1U << 1)
#define KSHIM_SE_CLOCK_FLAG_ACK_CLEARED  (1U << 2)
#define KSHIM_SE_CLOCK_FLAG_RESTORED_OK  (1U << 3)
#define KSHIM_SE_CLOCK_FLAG_VOTE_MISMATCH (1U << 4)
#define KSHIM_SE_CLOCK_FLAG_BAD_ADDR     (1U << 5)

#define KSHIM_SE_CLOCK_EXPORT_VERSION 1U
