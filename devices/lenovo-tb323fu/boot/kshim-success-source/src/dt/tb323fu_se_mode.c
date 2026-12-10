/* SPDX-License-Identifier: MIT */
#include <kaanapali_hw.h>
#include <libfdt.h>
#include <tb323fu_se_mode.h>

#include <errno.h>
#include <stdio.h>
#include <string.h>

static uint32_t mode_hi32(uint64_t value) { return (uint32_t)(value >> 32); }
static uint32_t mode_lo32(uint64_t value) { return (uint32_t)(value & 0xFFFFFFFFU); }

static kshim_se_mode_probe_t SeModeProbe;

/* Pull one cell out of this boot's engine reading. The value we are about to
 * edit has to be a value we measured, not one we remember from a table. */
static bool observed(const kshim_se_observe_t *basis, uint32_t offset, uint32_t *value)
{
    for (unsigned i = 0; i < basis->reads && i < KSHIM_SE_OBS_COUNT; ++i)
        if (basis->offset[i] == offset) { *value = basis->value[i]; return true; }
    return false;
}

int kshim_se_mode_probe(kshim_se_clock_reader read, kshim_se_clock_writer write,
                        kshim_se_clock_pause pause, void *context,
                        const struct kshim_nvt_mmio *gcc_basis,
                        const kshim_se_observe_t *se_basis, kshim_se_mode_probe_t *out)
{
    if (!read || !write || !out) return -EINVAL;
    memset(out, 0, sizeof(*out));
    out->polls_at_ack = KSHIM_SE_CLOCK_NO_POLL;
    out->refused = true;

    if (!se_basis || !se_basis->attempted || !se_basis->se_base) return 0;
    if (!gcc_basis || !gcc_basis->collected) return 0;
    uint32_t dma_seen = 0, ifdis_seen = 0;
    if (!observed(se_basis, KSHIM_G5_SE_DMA_MODE_EN, &dma_seen) ||
        !observed(se_basis, KSHIM_G5_SE_IF_DISABLE_RO, &ifdis_seen)) return 0;
    /* Nothing to prove if the engine is not in DMA mode: clearing a cleared bit
     * would be a write for no information. */
    if (!(dma_seen & KSHIM_SE_DMA_MODE_EN)) return 0;

    out->dma_before = dma_seen;
    out->ifdis_before = ifdis_seen;
    out->se_base = se_basis->se_base;

    /* The write is only legal with the engine powered, and "powered" is what
     * the branch's own status register says -- not what we hope our vote did. */
    kshim_se_clock_probe_t clock;
    if (kshim_se_clock_claim(read, write, pause, context, gcc_basis, &clock) != 0) return -EINVAL;
    bool running = false;
    if (clock.attempted && !clock.bad_addr) {
        out->clock_claimed = clock.claimed;
        running = kshim_g5_gcc_branch_running(read(clock.halt_addr, context));
    }
    out->branch_running = running;
    out->polls_at_ack = clock.polls_at_ack;
    if (!running) {
        (void)kshim_se_clock_release(read, write, pause, context, &clock);
        return 0;
    }

    /* Second preflight: the cell must still hold what this boot read from it
     * minutes ago. If it moved, somebody else is driving this engine. */
    uint32_t now = read(se_basis->se_base + KSHIM_G5_SE_DMA_MODE_EN, context);
    if (now != dma_seen) {
        (void)kshim_se_clock_release(read, write, pause, context, &clock);
        return 0;
    }

    uint32_t asked = now & ~KSHIM_SE_DMA_MODE_EN;
    out->dma_asked = asked;
    write(se_basis->se_base + KSHIM_G5_SE_DMA_MODE_EN, asked, context);
    out->dma_readback = read(se_basis->se_base + KSHIM_G5_SE_DMA_MODE_EN, context);
    out->readback_match = out->dma_readback == asked;
    out->ifdis_while = read(se_basis->se_base + KSHIM_G5_SE_IF_DISABLE_RO, context);
    out->fifo_cleared = (out->ifdis_while & KSHIM_SE_FIFO_IF_DISABLE) == 0U;

    /* Put the byte back whatever we learned: Android's own touch driver is
     * wired to the GPI DMA path, and it must find the engine the way its
     * device tree says it left it. */
    write(se_basis->se_base + KSHIM_G5_SE_DMA_MODE_EN, now, context);
    out->dma_restored = read(se_basis->se_base + KSHIM_G5_SE_DMA_MODE_EN, context);
    out->restored_match = out->dma_restored == now;
    out->ifdis_after = read(se_basis->se_base + KSHIM_G5_SE_IF_DISABLE_RO, context);
    out->fifo_restored = (out->ifdis_after & KSHIM_SE_FIFO_IF_DISABLE) != 0U;

    out->attempted = true;
    out->refused = false;

    /* 层6f: 0x258 turned out not to be the switch. The writable one, per
     * upstream qcom-geni-se.c, is SE_FIFO_IF_DISABLE at 0x2008 -- 层6e read it
     * as 1 on this board, which is what is holding the FIFO interface off.
     * Same borrow-and-return, and this time we watch the read-only status cell
     * 0x64 beside it: if the status follows the switch, the panel round can
     * drive the engine through the FIFOs. */
    uint32_t ctl_seen = 0;
    if (!observed(se_basis, KSHIM_G5_SE_FIFO_IF_DISABLE, &ctl_seen)) {
        out->ctl_skipped = true;
    } else {
        uint32_t ctl_now = read(se_basis->se_base + KSHIM_G5_SE_FIFO_IF_DISABLE, context);
        if (ctl_now != ctl_seen) {
            out->ctl_moved = true;
        } else if (!(ctl_now & KSHIM_SE_FIFO_CTL_DISABLE)) {
            out->ctl_skipped = true;      /* already open: nothing to prove */
        } else {
            uint32_t ctl_asked = ctl_now & ~KSHIM_SE_FIFO_CTL_DISABLE;
            out->ctl_before = ctl_now;
            out->ctl_asked = ctl_asked;
            write(se_basis->se_base + KSHIM_G5_SE_FIFO_IF_DISABLE, ctl_asked, context);
            out->ctl_readback = read(se_basis->se_base + KSHIM_G5_SE_FIFO_IF_DISABLE, context);
            out->ctl_readback_match = out->ctl_readback == ctl_asked;
            out->ifdis_ctl_while = read(se_basis->se_base + KSHIM_G5_SE_IF_DISABLE_RO, context);
            write(se_basis->se_base + KSHIM_G5_SE_FIFO_IF_DISABLE, ctl_now, context);
            out->ctl_restored = read(se_basis->se_base + KSHIM_G5_SE_FIFO_IF_DISABLE, context);
            out->ctl_restored_match = out->ctl_restored == ctl_now;
            out->ifdis_ctl_after = read(se_basis->se_base + KSHIM_G5_SE_IF_DISABLE_RO, context);
            out->ctl_attempted = true;
        }
    }

    (void)kshim_se_clock_release(read, write, pause, context, &clock);
    return 0;
}

void kshim_se_mode_record(const kshim_se_mode_probe_t *probe)
{
    if (!probe) return;
    SeModeProbe = *probe;
}

int kshim_se_mode_snapshot(kshim_se_mode_probe_t *probe)
{
    if (!SeModeProbe.attempted) return -ENODATA;
    if (probe) *probe = SeModeProbe;
    return 0;
}

void kshim_se_mode_report(const kshim_se_mode_probe_t *p)
{
    if (!p) return;
    printf("se mode try=%d refuse=%d run=%d rb=%d res=%d\n", (int)p->attempted,
           (int)p->refused, (int)p->branch_running, (int)p->readback_match,
           (int)p->restored_match);
    printf("se mode 258: %08x->%08x rb=%08x back=%08x\n", p->dma_before, p->dma_asked,
           p->dma_readback, p->dma_restored);
    printf("se mode 64: %08x->%08x->%08x off=%d on=%d\n", p->ifdis_before,
           p->ifdis_while, p->ifdis_after, (int)p->fifo_cleared, (int)p->fifo_restored);
    printf("se mode 2008: %08x->%08x rb=%08x back=%08x\n", p->ctl_before, p->ctl_asked,
           p->ctl_readback, p->ctl_restored);
    printf("se mode 64b: while=%08x after=%08x skip=%d moved=%d\n", p->ifdis_ctl_while,
           p->ifdis_ctl_after, (int)p->ctl_skipped, (int)p->ctl_moved);
}

#define KSHIM_SE_MODE_CELLS 18U

int kshim_se_mode_export(void *fdt)
{
    if (!SeModeProbe.attempted) return -ENODATA;
    int chosen = fdt_path_offset(fdt, "/chosen");
    if (chosen < 0) return chosen;

    /* Frozen for v1 (append, never reorder): version, flags, se_base HI/LO,
     * then the three reads and the write-back of 0x258, then the three reads of
     * 0x64 around it, then how long the clock claim took. */
    fdt32_t record[KSHIM_SE_MODE_CELLS];
    unsigned at = 0;
    uint32_t flags = (SeModeProbe.attempted ? KSHIM_SE_MODE_FLAG_ATTEMPTED : 0U) |
                     (SeModeProbe.refused ? KSHIM_SE_MODE_FLAG_REFUSED : 0U) |
                     (SeModeProbe.clock_claimed ? KSHIM_SE_MODE_FLAG_CLOCK_CLAIMED : 0U) |
                     (SeModeProbe.branch_running ? KSHIM_SE_MODE_FLAG_BRANCH_RUNNING : 0U) |
                     (SeModeProbe.readback_match ? KSHIM_SE_MODE_FLAG_READBACK : 0U) |
                     (SeModeProbe.restored_match ? KSHIM_SE_MODE_FLAG_RESTORED : 0U) |
                     (SeModeProbe.fifo_cleared ? KSHIM_SE_MODE_FLAG_FIFO_CLEARED : 0U) |
                     (SeModeProbe.fifo_restored ? KSHIM_SE_MODE_FLAG_FIFO_RESTORED : 0U) |
                     (SeModeProbe.ctl_attempted ? KSHIM_SE_MODE_FLAG_CTL_ATTEMPTED : 0U) |
                     (SeModeProbe.ctl_skipped ? KSHIM_SE_MODE_FLAG_CTL_SKIPPED : 0U) |
                     (SeModeProbe.ctl_readback_match ? KSHIM_SE_MODE_FLAG_CTL_READBACK : 0U) |
                     (SeModeProbe.ctl_restored_match ? KSHIM_SE_MODE_FLAG_CTL_RESTORED : 0U) |
                     (SeModeProbe.ctl_moved ? KSHIM_SE_MODE_FLAG_CTL_MOVED : 0U) |
                     ((SeModeProbe.ifdis_ctl_while & KSHIM_SE_FIFO_IF_DISABLE) == 0U &&
                      SeModeProbe.ctl_attempted ? KSHIM_SE_MODE_FLAG_CTL_FIFO_OPEN : 0U);
    record[at++] = cpu_to_fdt32(KSHIM_SE_MODE_EXPORT_VERSION);
    record[at++] = cpu_to_fdt32(flags);
    record[at++] = cpu_to_fdt32(mode_hi32(SeModeProbe.se_base));
    record[at++] = cpu_to_fdt32(mode_lo32(SeModeProbe.se_base));
    record[at++] = cpu_to_fdt32(SeModeProbe.dma_before);
    record[at++] = cpu_to_fdt32(SeModeProbe.dma_asked);
    record[at++] = cpu_to_fdt32(SeModeProbe.dma_readback);
    record[at++] = cpu_to_fdt32(SeModeProbe.dma_restored);
    record[at++] = cpu_to_fdt32(SeModeProbe.ifdis_before);
    record[at++] = cpu_to_fdt32(SeModeProbe.ifdis_while);
    record[at++] = cpu_to_fdt32(SeModeProbe.ifdis_after);
    record[at++] = cpu_to_fdt32(SeModeProbe.polls_at_ack);
    /* v2 appends: the writable 0x2008 switch we borrowed, and the read-only
     * status cell watched while it was open and after it was closed again. */
    record[at++] = cpu_to_fdt32(SeModeProbe.ctl_before);
    record[at++] = cpu_to_fdt32(SeModeProbe.ctl_asked);
    record[at++] = cpu_to_fdt32(SeModeProbe.ctl_readback);
    record[at++] = cpu_to_fdt32(SeModeProbe.ctl_restored);
    record[at++] = cpu_to_fdt32(SeModeProbe.ifdis_ctl_while);
    record[at++] = cpu_to_fdt32(SeModeProbe.ifdis_ctl_after);
    if (at != KSHIM_SE_MODE_CELLS) return -EINVAL;
    char name[24];
    snprintf(name, sizeof(name), "kshim,se-mode-v%u", KSHIM_SE_MODE_EXPORT_VERSION);
    return fdt_setprop(fdt, chosen, name, record, sizeof(record));
}
