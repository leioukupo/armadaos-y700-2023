/* SPDX-License-Identifier: MIT */
#include <kaanapali_hw.h>
#include <libfdt.h>
#include <tb323fu_se_mux.h>

#include <errno.h>
#include <stdio.h>
#include <string.h>

/* The four lanes, in the order the round reports them. */
static const struct {
    uint32_t pin;
    unsigned basis_slot;
} SeLanes[KSHIM_SE_MUX_LANE_COUNT] = {
    { KSHIM_G5_TOUCH_PIN_MISO, KSHIM_NVT_PIN_SLOT_MISO },
    { KSHIM_G5_TOUCH_PIN_MOSI, KSHIM_NVT_PIN_SLOT_MOSI },
    { KSHIM_G5_TOUCH_PIN_CLK,  KSHIM_NVT_PIN_SLOT_CLK  },
    { KSHIM_G5_TOUCH_PIN_CS,   KSHIM_NVT_PIN_SLOT_CS   },
};

static kshim_se_mux_probe_t SeMuxProbe;

int kshim_se_mux_probe(kshim_se_mux_reader read, kshim_se_mux_writer write, void *context,
                       const struct kshim_nvt_mmio *basis, kshim_se_mux_probe_t *out)
{
    if (!read || !write || !out) return -EINVAL;
    memset(out, 0, sizeof(*out));
    if (!basis || !basis->collected) {
        /* No measurement from this boot means no permission to write. */
        out->attempted = false;
        out->refused = (1U << KSHIM_SE_MUX_LANE_COUNT) - 1U;
        return 0;
    }
    out->attempted = true;
    for (unsigned i = 0; i < KSHIM_SE_MUX_LANE_COUNT; ++i) {
        unsigned slot = SeLanes[i].basis_slot;
        uint32_t pin = SeLanes[i].pin;
        out->pin[i] = pin;
        if (!kshim_g5_tlmm_pin_valid(pin)) {
            out->refused |= 1U << i;
            continue;
        }
        uint64_t ctl_at = kshim_g5_tlmm_ctl(pin);
        out->ctl_addr[i] = ctl_at;
        uint32_t before = basis->ctl[slot];
        out->before[i] = before;
        /* Preflight: the cell must still be the one round five read this same
         * boot, and it must still say GPIO. Anything else means the map moved
         * underneath us and the correct answer is to write nothing. */
        if (!(basis->read_mask & (1U << slot)) ||
            basis->pin[slot] != pin ||
            ((before & KSHIM_G5_TLMM_MUX_MASK) >> KSHIM_G5_TLMM_MUX_SHIFT) != KSHIM_G5_TLMM_MUX_GPIO) {
            out->refused |= 1U << i;
            continue;
        }
        uint32_t asked = (before & ~KSHIM_G5_TLMM_MUX_MASK) |
                         (KSHIM_G5_TOUCH_MUX_QUP4_SE0 << KSHIM_G5_TLMM_MUX_SHIFT);
        out->asked[i] = asked;
        write(ctl_at, asked, context);
        out->after[i] = read(ctl_at, context);
        if (out->after[i] != asked) out->mismatches |= 1U << i;
        /* Restore unconditionally, even when the write did not take: leaving a
         * lane pointed at the serial engine is a change Android did not ask for. */
        write(ctl_at, before, context);
        out->restored[i] = read(ctl_at, context);
        if (out->restored[i] != before) out->unrestored |= 1U << i;
    }
    return 0;
}

void kshim_se_mux_record(const kshim_se_mux_probe_t *probe)
{
    if (!probe) return;
    SeMuxProbe = *probe;
}

int kshim_se_mux_snapshot(kshim_se_mux_probe_t *probe)
{
    if (!SeMuxProbe.attempted) return -ENODATA;
    if (probe) *probe = SeMuxProbe;
    return 0;
}

void kshim_se_mux_report(const kshim_se_mux_probe_t *p)
{
    static const char *const lane_name[KSHIM_SE_MUX_LANE_COUNT] = { "miso", "mosi", "clk", "cs" };
    if (!p) return;
    printf("nvt mux try=%d refuse=%x miss=%x unrest=%x\n", (int)p->attempted,
           p->refused, p->mismatches, p->unrestored);
    for (unsigned i = 0; i < KSHIM_SE_MUX_LANE_COUNT; ++i)
        printf("nvt mux %s p%u %lx: %08x->%08x rb=%08x rest=%08x\n", lane_name[i], p->pin[i],
               (unsigned long)p->ctl_addr[i], p->before[i], p->asked[i], p->after[i],
               p->restored[i]);
}

#define KSHIM_SE_MUX_CELLS (4U + KSHIM_SE_MUX_LANE_COUNT * 6U)

int kshim_se_mux_export(void *fdt)
{
    if (!SeMuxProbe.attempted) return -ENODATA;
    int chosen = fdt_path_offset(fdt, "/chosen");
    if (chosen < 0) return chosen;

    /* Frozen for v1 (append, never reorder): version, then the three bitmaps
     * refused/mismatches/unrestored, then per lane: ctl_addr HI/LO, pin,
     * asked, after, restored. `before` is already published by the round-five
     * record, so the cell count stays small. */
    fdt32_t record[KSHIM_SE_MUX_CELLS];
    unsigned at = 0;
    record[at++] = cpu_to_fdt32(KSHIM_SE_MUX_EXPORT_VERSION);
    record[at++] = cpu_to_fdt32(SeMuxProbe.refused);
    record[at++] = cpu_to_fdt32(SeMuxProbe.mismatches);
    record[at++] = cpu_to_fdt32(SeMuxProbe.unrestored);
    for (unsigned i = 0; i < KSHIM_SE_MUX_LANE_COUNT; ++i) {
        record[at++] = cpu_to_fdt32((uint32_t)(SeMuxProbe.ctl_addr[i] >> 32));
        record[at++] = cpu_to_fdt32((uint32_t)(SeMuxProbe.ctl_addr[i] & 0xFFFFFFFFU));
        record[at++] = cpu_to_fdt32(SeMuxProbe.pin[i]);
        record[at++] = cpu_to_fdt32(SeMuxProbe.asked[i]);
        record[at++] = cpu_to_fdt32(SeMuxProbe.after[i]);
        record[at++] = cpu_to_fdt32(SeMuxProbe.restored[i]);
    }
    if (at != KSHIM_SE_MUX_CELLS) return -EINVAL;
    return fdt_setprop(fdt, chosen, "kshim,nvt-mux-v1", record, sizeof(record));
}
