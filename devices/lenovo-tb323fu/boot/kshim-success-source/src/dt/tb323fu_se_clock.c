/* SPDX-License-Identifier: MIT */
#include <kaanapali_hw.h>
#include <libfdt.h>
#include <tb323fu_se_clock.h>

#include <errno.h>
#include <stdio.h>
#include <string.h>

static kshim_se_clock_probe_t SeClockProbe;
static uint32_t clk_hi32(uint64_t value) { return (uint32_t)(value >> 32); }
static uint32_t clk_lo32(uint64_t value) { return (uint32_t)(value & 0xFFFFFFFFU); }


#define SE0_MASK kshim_g5_gcc_vote_mask(KSHIM_G5_GCC_WRAP4_S0_BIT)

int kshim_se_clock_probe(kshim_se_clock_reader read, kshim_se_clock_writer write,
                         kshim_se_clock_pause pause, void *context,
                         const struct kshim_nvt_mmio *basis, kshim_se_clock_probe_t *out)
{
    if (!read || !write || !out) return -EINVAL;
    memset(out, 0, sizeof(*out));
    out->bit = KSHIM_G5_GCC_WRAP4_S0_BIT;
    if (!basis || !basis->collected) return 0;      /* attempted stays false */

    out->attempted = true;
    out->vote_addr = basis->gcc_vote_addr;
    out->halt_addr = basis->gcc_halt_addr;
    out->rcg_addr = basis->gcc_rcg_addr;
    out->vote_before = basis->gcc_vote;
    out->rcg_before = basis->gcc_rcg;

    /* Preflight one: the snapshot has to be pointing at the cells this round
     * was written against. If the transcription in kaanapali_hw.h moved between
     * the read round and this one, the numbers we are about to act on belong to
     * a different block, and the only safe answer is to write nothing. */
    if (out->vote_addr != KSHIM_G5_GCC_BASE + KSHIM_G5_GCC_WRAP4_VOTE_REG ||
        out->halt_addr != KSHIM_G5_GCC_BASE + KSHIM_G5_GCC_WRAP4_S0_HALT ||
        out->rcg_addr != KSHIM_G5_GCC_BASE + KSHIM_G5_GCC_WRAP4_S0_RCG) {
        out->bad_addr = true;
        out->restored_ok = true;
        return 0;
    }

    /* Preflight two: we only drive a branch this boot observed as off. If the
     * bit is already set, somebody else owns it and the right move is no
     * writes -- clearing a vote we did not cast is how a serial engine gets
     * pulled out from under a boot loader that is still using it. */
    if (out->vote_before & SE0_MASK) {
        out->already_on = true;
        out->restored_ok = true;
        return 0;
    }

    uint32_t asked = out->vote_before | SE0_MASK;
    out->vote_asked = asked;
    write(out->vote_addr, asked, context);
    out->vote_after = read(out->vote_addr, context);
    if (out->vote_after != asked) out->vote_mismatch = true;

    out->polls = 0U;
    uint32_t halt = read(out->halt_addr, context);
    out->halt_at_enable = halt;
    out->halt_seen = halt;
    while (out->polls < KSHIM_SE_CLOCK_POLL_LIMIT) {
        if (halt & SE0_MASK) { out->enabled_ack = true; break; }
        if (pause) pause(context);
        ++out->polls;
        halt = read(out->halt_addr, context);
        out->halt_seen |= halt;
    }

    /* Restore unconditionally, and then prove the branch actually went back
     * down: a clock left on across handoff is a change we do not own. */
    write(out->vote_addr, out->vote_before, context);
    halt = read(out->halt_addr, context);
    out->halt_after_restore = halt;
    out->halt_seen |= halt;
    while (out->polls < 2U * KSHIM_SE_CLOCK_POLL_LIMIT) {
        if (!(halt & SE0_MASK)) { out->ack_cleared = true; break; }
        if (pause) pause(context);
        ++out->polls;
        halt = read(out->halt_addr, context);
        out->halt_seen |= halt;
    }
    out->rcg_after = read(out->rcg_addr, context);
    out->restored_ok = read(out->vote_addr, context) == out->vote_before;
    return 0;
}

void kshim_se_clock_record(const kshim_se_clock_probe_t *probe)
{
    if (!probe) return;
    SeClockProbe = *probe;
}

int kshim_se_clock_snapshot(kshim_se_clock_probe_t *probe)
{
    if (!SeClockProbe.attempted) return -ENODATA;
    if (probe) *probe = SeClockProbe;
    return 0;
}

void kshim_se_clock_report(const kshim_se_clock_probe_t *p)
{
    if (!p) return;
    printf("se clk try=%d on=%d bad=%d ack=%d clr=%d mis=%d rest=%d\n", (int)p->attempted,
           (int)p->already_on, (int)p->bad_addr, (int)p->enabled_ack, (int)p->ack_cleared,
           (int)p->vote_mismatch, (int)p->restored_ok);
    printf("se clk vote %lx: %08x->%08x rb=%08x\n", (unsigned long)p->vote_addr,
           p->vote_before, p->vote_asked, p->vote_after);
    printf("se clk halt %lx: en=%08x seen=%08x off=%08x polls=%u\n",
           (unsigned long)p->halt_addr, p->halt_at_enable, p->halt_seen,
           p->halt_after_restore, p->polls);
    printf("se clk rcg %lx: %08x->%08x\n", (unsigned long)p->rcg_addr,
           p->rcg_before, p->rcg_after);
}

#define KSHIM_SE_CLOCK_CELLS 16U

int kshim_se_clock_export(void *fdt)
{
    if (!SeClockProbe.attempted) return -ENODATA;
    int chosen = fdt_path_offset(fdt, "/chosen");
    if (chosen < 0) return chosen;

    /* Frozen for v1 (append, never reorder): version, flags, bit number, polls,
     * vote_addr HI/LO, vote before/asked/after, halt_addr HI/LO, halt
     * at-enable / seen(OR of every read) / after-restore, then the parent rcg
     * before and after -- published as two cells rather than a difference so
     * the next round can read the parent selection we left behind. */
    fdt32_t record[KSHIM_SE_CLOCK_CELLS];
    unsigned at = 0;
    uint32_t flags = (SeClockProbe.already_on ? KSHIM_SE_CLOCK_FLAG_ALREADY_ON : 0U) |
                     (SeClockProbe.enabled_ack ? KSHIM_SE_CLOCK_FLAG_ENABLED_ACK : 0U) |
                     (SeClockProbe.ack_cleared ? KSHIM_SE_CLOCK_FLAG_ACK_CLEARED : 0U) |
                     (SeClockProbe.restored_ok ? KSHIM_SE_CLOCK_FLAG_RESTORED_OK : 0U) |
                     (SeClockProbe.vote_mismatch ? KSHIM_SE_CLOCK_FLAG_VOTE_MISMATCH : 0U) |
                     (SeClockProbe.bad_addr ? KSHIM_SE_CLOCK_FLAG_BAD_ADDR : 0U);
    record[at++] = cpu_to_fdt32(KSHIM_SE_CLOCK_EXPORT_VERSION);
    record[at++] = cpu_to_fdt32(flags);
    record[at++] = cpu_to_fdt32(SeClockProbe.bit);
    record[at++] = cpu_to_fdt32(SeClockProbe.polls);
    record[at++] = cpu_to_fdt32(clk_hi32(SeClockProbe.vote_addr));
    record[at++] = cpu_to_fdt32(clk_lo32(SeClockProbe.vote_addr));
    record[at++] = cpu_to_fdt32(SeClockProbe.vote_before);
    record[at++] = cpu_to_fdt32(SeClockProbe.vote_asked);
    record[at++] = cpu_to_fdt32(SeClockProbe.vote_after);
    record[at++] = cpu_to_fdt32(clk_hi32(SeClockProbe.halt_addr));
    record[at++] = cpu_to_fdt32(clk_lo32(SeClockProbe.halt_addr));
    record[at++] = cpu_to_fdt32(SeClockProbe.halt_at_enable);
    record[at++] = cpu_to_fdt32(SeClockProbe.halt_seen);
    record[at++] = cpu_to_fdt32(SeClockProbe.halt_after_restore);
    record[at++] = cpu_to_fdt32(SeClockProbe.rcg_before);
    record[at++] = cpu_to_fdt32(SeClockProbe.rcg_after);
    if (at != KSHIM_SE_CLOCK_CELLS) return -EINVAL;
    return fdt_setprop(fdt, chosen, "kshim,se-clk-v1", record, sizeof(record));
}
