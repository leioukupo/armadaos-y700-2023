/* SPDX-License-Identifier: MIT */
#include <kaanapali_hw.h>
#include <libfdt.h>
#include <tb323fu_gpio_poke.h>

#include <errno.h>
#include <stdio.h>
#include <string.h>

static uint32_t poke_hi32(uint64_t value) { return (uint32_t)(value >> 32); }
static uint32_t poke_lo32(uint64_t value) { return (uint32_t)(value & 0xFFFFFFFFU); }

static kshim_gpio_poke_t GpioPoke;

static uint32_t mux_of(uint32_t ctl)
{
    return (ctl & KSHIM_G5_TLMM_MUX_MASK) >> KSHIM_G5_TLMM_MUX_SHIFT;
}

/* Both pins have to be plain GPIO for any of this to mean anything: on a pin
 * owned by a function, the IO cell's bit 0 is no longer the pad level we would
 * be watching. */
static bool pin_is_gpio(uint32_t ctl)
{
    return mux_of(ctl) == KSHIM_G5_TLMM_MUX_GPIO;
}

int kshim_gpio_poke(kshim_gpio_reader read, kshim_gpio_writer write,
                    kshim_gpio_delay delay, void *context,
                    const struct kshim_nvt_mmio *basis, kshim_gpio_poke_t *out)
{
    if (!read || !write || !out) return -EINVAL;
    memset(out, 0, sizeof(*out));
    out->refused = true;
    if (!basis || !basis->collected) return 0;

    unsigned rs = KSHIM_NVT_PIN_SLOT_RESET, is = KSHIM_NVT_PIN_SLOT_INT;
    if (!(basis->read_mask & (1U << rs)) || !(basis->read_mask & (1U << is))) return 0;
    out->reset_pin = basis->pin[rs];
    out->int_pin = basis->pin[is];
    out->reset_ctl_addr = basis->ctl_addr[rs];
    out->int_ctl_addr = basis->ctl_addr[is];
    if (!kshim_g5_tlmm_pin_valid(out->reset_pin) || out->reset_ctl_addr == 0) return 0;
    if (!kshim_g5_tlmm_pin_valid(out->int_pin) || out->int_ctl_addr == 0) return 0;

    uint64_t ctl = out->reset_ctl_addr, io = ctl + KSHIM_G5_TLMM_IO_OFF;
    uint64_t int_ctl = out->int_ctl_addr, int_io = int_ctl + KSHIM_G5_TLMM_IO_OFF;

    /* Preflight one: the direction cell must still be what this boot read, and
     * it must still say plain GPIO. A pin already pointed at some function is
     * somebody else's output, and driving it would be a change we never
     * measured ourselves. */
    uint32_t ctl_now = read(ctl, context);
    if (ctl_now != basis->ctl[rs] || !pin_is_gpio(ctl_now)) return 0;
    /* Preflight two: only the latch half of the IO cell is ours to compare. Bit
     * 0 is the pad's own level, and the panel is allowed to be doing whatever
     * it likes to it; that is the very thing this round goes on to measure. */
    uint32_t io_now = read(io, context);
    if ((io_now & KSHIM_G5_TLMM_IO_OUT) != (basis->io[rs] & KSHIM_G5_TLMM_IO_OUT)) return 0;
    /* Preflight three: the observer has to still be an observer, or every
     * interrupt sample below would be reading somebody's output. */
    uint32_t int_ctl_now = read(int_ctl, context);
    if (int_ctl_now != basis->ctl[is] || !pin_is_gpio(int_ctl_now)) return 0;

    out->ctl_before = ctl_now;
    out->io_before = io_now;
    out->oe_was_out = (ctl_now & KSHIM_G5_TLMM_CTL_OE) != 0;

    /* 层7b baseline: TLMM's own interrupt cells for both pins. Loads only -- an
     * ack would be a write, and this round writes nothing here. The reset pin
     * is read the same way as a control: 层7 proved we create an edge on that
     * pad, so if TLMM latches anything un-enabled, it has to latch that one. */
    uint64_t int_cfg = int_ctl + KSHIM_G5_TLMM_INTR_CFG_OFF;
    uint64_t int_stat = int_ctl + KSHIM_G5_TLMM_INTR_STAT_OFF;
    uint64_t rst_cfg = ctl + KSHIM_G5_TLMM_INTR_CFG_OFF;
    uint64_t rst_stat = ctl + KSHIM_G5_TLMM_INTR_STAT_OFF;
    out->int_intr_cfg_addr = int_cfg;
    out->int_intr_stat_addr = int_stat;
    out->int_cfg_before = read(int_cfg, context);
    out->int_stat_before = read(int_stat, context);
    out->rst_cfg_before = read(rst_cfg, context);
    out->rst_stat_before = read(rst_stat, context);

    /* Released, first time through: set the latch, then enable the driver --
     * upstream's order in msm_gpio_direction_output(), so the pad never comes
     * out of input driving a stale value. */
    out->asked_high = io_now | KSHIM_G5_TLMM_IO_OUT;
    write(io, out->asked_high, context);
    out->ctl_driving = ctl_now | KSHIM_G5_TLMM_CTL_OE;
    write(ctl, out->ctl_driving, context);
    out->oe_set_ok = (read(ctl, context) & KSHIM_G5_TLMM_CTL_OE) != 0;
    out->rb_high = read(io, context);
    out->latch_high_ok = (out->rb_high & KSHIM_G5_TLMM_IO_OUT) != 0;
    out->pad_high_ok = (out->rb_high & KSHIM_G5_TLMM_IO_IN) != 0;
    out->int_io_at_high = read(int_io, context);
    if (delay) delay(context, KSHIM_GPIO_RESET_SETTLE_MS);

    /* Asserted: the driver stays enabled and only the latch clears -- this is
     * the reset pulse, and the length is the vendor driver's order of
     * magnitude. */
    out->asked_low = out->asked_high & ~KSHIM_G5_TLMM_IO_OUT;
    write(io, out->asked_low, context);
    out->rb_low = read(io, context);
    out->latch_low_ok = (out->rb_low & KSHIM_G5_TLMM_IO_OUT) == 0;
    out->pad_low_ok = (out->rb_low & KSHIM_G5_TLMM_IO_IN) == 0;
    out->int_io_at_low = read(int_io, context);
    if (delay) delay(context, KSHIM_GPIO_RESET_LOW_MS);

    /* Released again: this rising edge is what the controller reacts to. */
    out->asked_release = out->asked_high;
    write(io, out->asked_release, context);
    out->rb_release = read(io, context);
    out->latch_release_ok = (out->rb_release & KSHIM_G5_TLMM_IO_OUT) != 0;
    out->pad_release_ok = (out->rb_release & KSHIM_G5_TLMM_IO_IN) != 0;
    out->int_io_at_release = read(int_io, context);
    out->int_stat_at_release = read(int_stat, context);
    if (delay) delay(context, KSHIM_GPIO_INT_LATE_MS);
    /* A controller coming out of reset announces itself some time after the
     * edge. Rather than one more single sample -- which can miss a short pulse
     * outright -- the line is then walked in a short burst, and the burst is
     * summarised (levels seen, transitions seen) instead of dumped. */
    unsigned low = 0U, high = 0U, transitions = 0U;
    uint32_t previous = 0U;
    bool have_previous = false;
    for (unsigned i = 0; i < KSHIM_GPIO_INT_BURST_SAMPLES; ++i) {
        uint32_t sample = read(int_io, context);
        if (i == 0U) out->int_io_late = sample;
        if (sample & KSHIM_G5_TLMM_IO_IN) ++high; else ++low;
        if (have_previous && ((sample ^ previous) & KSHIM_G5_TLMM_IO_IN)) ++transitions;
        previous = sample;
        have_previous = true;
        if (delay) delay(context, KSHIM_GPIO_INT_BURST_GAP_MS);
    }
    out->burst_samples = KSHIM_GPIO_INT_BURST_SAMPLES;
    out->burst_low = low;
    out->burst_high = high;
    out->burst_transitions = transitions;
    out->int_stat_after_window = read(int_stat, context);

    /* Hand both cells back: direction first (this boot's exact CTL word, which
     * puts the pad back to being an input), then the latch. */
    write(ctl, out->ctl_before, context);
    write(io, out->io_before, context);
    out->io_restored = read(io, context);
    out->ctl_restored = read(ctl, context);
    out->latch_restored_ok = (out->io_restored & KSHIM_G5_TLMM_IO_OUT) ==
                             (out->io_before & KSHIM_G5_TLMM_IO_OUT);
    out->ctl_restored_ok = out->ctl_restored == out->ctl_before;
    out->int_ctl_after = read(int_ctl, context);
    out->int_ctl_stable = out->int_ctl_after == basis->ctl[is];
    out->int_io_after_restore = read(int_io, context);
    out->int_cfg_after = read(int_cfg, context);
    out->int_stat_after_restore = read(int_stat, context);
    out->rst_cfg_after = read(rst_cfg, context);
    out->rst_stat_after_window = read(rst_stat, context);

    out->attempted = true;
    out->refused = false;
    const uint32_t samples[5] = { out->int_io_at_high, out->int_io_at_low,
                                  out->int_io_at_release, out->int_io_late,
                                  out->int_io_after_restore };
    for (unsigned i = 0; i < 5; ++i) {
        if (samples[i] & KSHIM_G5_TLMM_IO_IN) out->int_went_high = true;
        else out->int_went_low = true;
    }

    /* The latch question, both sides. "Nothing changed" on the observer alone
     * would be ambiguous; the control pin says whether an un-enabled TLMM latch
     * can be seen at all on this SoC. */
    out->int_stat_changed = out->int_stat_after_restore != out->int_stat_before ||
                            out->int_stat_at_release != out->int_stat_before ||
                            out->int_stat_after_window != out->int_stat_before;
    out->int_raw_before = (out->int_stat_before & KSHIM_G5_TLMM_ISTAT_RAW) != 0;
    out->int_raw_after = ((out->int_stat_at_release | out->int_stat_after_window |
                           out->int_stat_after_restore) & KSHIM_G5_TLMM_ISTAT_RAW) != 0U;
    out->rst_stat_changed = out->rst_stat_after_window != out->rst_stat_before;
    out->rst_raw_before = (out->rst_stat_before & KSHIM_G5_TLMM_ISTAT_RAW) != 0;
    out->rst_raw_after = (out->rst_stat_after_window & KSHIM_G5_TLMM_ISTAT_RAW) != 0;
    out->int_cfg_untouched = out->int_cfg_after == out->int_cfg_before;
    out->rst_cfg_untouched = out->rst_cfg_after == out->rst_cfg_before;
    out->burst_edge = out->burst_transitions != 0U;
    return 0;
}

void kshim_gpio_poke_record(const kshim_gpio_poke_t *probe)
{
    if (!probe) return;
    GpioPoke = *probe;
}

int kshim_gpio_poke_snapshot(kshim_gpio_poke_t *probe)
{
    if (!GpioPoke.attempted) return -ENODATA;
    if (probe) *probe = GpioPoke;
    return 0;
}

static const char *poke_yes(bool value) { return value ? "yes" : "no"; }

void kshim_gpio_poke_report(const kshim_gpio_poke_t *p)
{
    if (!p) return;
    printf("gpio poke try=%d refuse=%d oe_was_out=%s oe_set=%s\n", (int)p->attempted,
           (int)p->refused, poke_yes(p->oe_was_out), poke_yes(p->oe_set_ok));
    printf("gpio poke p%u ctl %lx: %08x -> %08x -> back %08x (%s)\n", p->reset_pin,
           (unsigned long)p->reset_ctl_addr, p->ctl_before, p->ctl_driving,
           p->ctl_restored, poke_yes(p->ctl_restored_ok));
    printf("gpio poke p%u io %lx: found %08x ask %08x rb %08x ask %08x rb %08x "
           "ask %08x rb %08x back %08x latch_ok=%d/%d/%d pad_ok=%d/%d/%d rest=%s\n",
           p->reset_pin, (unsigned long)(p->reset_ctl_addr + KSHIM_G5_TLMM_IO_OFF),
           p->io_before, p->asked_high, p->rb_high, p->asked_low, p->rb_low,
           p->asked_release, p->rb_release, p->io_restored, p->latch_high_ok,
           p->latch_low_ok, p->latch_release_ok, p->pad_high_ok, p->pad_low_ok,
           p->pad_release_ok, poke_yes(p->latch_restored_ok));
    printf("gpio poke int p%u io %lx: %08x %08x %08x late=%08x back=%08x "
           "low=%s high=%s ctl=%s\n", p->int_pin,
           (unsigned long)(p->int_ctl_addr + KSHIM_G5_TLMM_IO_OFF), p->int_io_at_high,
           p->int_io_at_low, p->int_io_at_release, p->int_io_late,
           p->int_io_after_restore, poke_yes(p->int_went_low),
           poke_yes(p->int_went_high), poke_yes(p->int_ctl_stable));
    printf("gpio poke burst n%u low=%u high=%u edges=%u\n", p->burst_samples,
           p->burst_low, p->burst_high, p->burst_transitions);
    printf("gpio poke istat p%u %lx: before %08x rel %08x win %08x back %08x "
           "changed=%s raw %s->%s cfg_untouched=%s\n", p->int_pin,
           (unsigned long)p->int_intr_stat_addr, p->int_stat_before,
           p->int_stat_at_release, p->int_stat_after_window, p->int_stat_after_restore,
           poke_yes(p->int_stat_changed), poke_yes(p->int_raw_before),
           poke_yes(p->int_raw_after), poke_yes(p->int_cfg_untouched));
    printf("gpio poke ctrl p%u istat %lx: before %08x after %08x changed=%s "
           "raw %s->%s cfg_untouched=%s\n", p->reset_pin,
           (unsigned long)(p->reset_ctl_addr + KSHIM_G5_TLMM_INTR_STAT_OFF),
           p->rst_stat_before, p->rst_stat_after_window, poke_yes(p->rst_stat_changed),
           poke_yes(p->rst_raw_before), poke_yes(p->rst_raw_after),
           poke_yes(p->rst_cfg_untouched));
}

#define KSHIM_GPIO_POKE_CELLS 43U

int kshim_gpio_poke_export(void *fdt)
{
    if (!GpioPoke.attempted) return -ENODATA;
    int chosen = fdt_path_offset(fdt, "/chosen");
    if (chosen < 0) return chosen;

    /* Frozen for v1 (append, never reorder): version, flags, reset pin and its
     * CTL address, the direction cell (found / driving / handed back), the IO
     * cell sequence (found, each asked latch, each raw read-back, the handed
     * back word), then the interrupt pin with the raw IO word read at each of
     * four moments plus its CTL at the end. */
    fdt32_t record[KSHIM_GPIO_POKE_CELLS];
    unsigned at = 0;
    uint32_t flags = (GpioPoke.attempted ? KSHIM_GPIO_FLAG_ATTEMPTED : 0U) |
                     (GpioPoke.refused ? KSHIM_GPIO_FLAG_REFUSED : 0U) |
                     (GpioPoke.oe_was_out ? KSHIM_GPIO_FLAG_OE_WAS_OUT : 0U) |
                     (GpioPoke.oe_set_ok ? KSHIM_GPIO_FLAG_OE_SET : 0U) |
                     (GpioPoke.latch_high_ok ? KSHIM_GPIO_FLAG_LATCH_HIGH : 0U) |
                     (GpioPoke.latch_low_ok ? KSHIM_GPIO_FLAG_LATCH_LOW : 0U) |
                     (GpioPoke.latch_release_ok ? KSHIM_GPIO_FLAG_LATCH_RELEASE : 0U) |
                     (GpioPoke.pad_high_ok ? KSHIM_GPIO_FLAG_PAD_HIGH : 0U) |
                     (GpioPoke.pad_low_ok ? KSHIM_GPIO_FLAG_PAD_LOW : 0U) |
                     (GpioPoke.pad_release_ok ? KSHIM_GPIO_FLAG_PAD_RELEASE : 0U) |
                     (GpioPoke.latch_restored_ok ? KSHIM_GPIO_FLAG_LATCH_RESTORED : 0U) |
                     (GpioPoke.ctl_restored_ok ? KSHIM_GPIO_FLAG_CTL_RESTORED : 0U) |
                     (GpioPoke.int_ctl_stable ? KSHIM_GPIO_FLAG_INT_CTL_STABLE : 0U) |
                     (GpioPoke.int_went_low ? KSHIM_GPIO_FLAG_INT_LOW : 0U) |
                     (GpioPoke.int_went_high ? KSHIM_GPIO_FLAG_INT_HIGH : 0U) |
                     (GpioPoke.int_stat_changed ? KSHIM_GPIO_FLAG_INT_STAT_CHANGED : 0U) |
                     (GpioPoke.int_raw_before ? KSHIM_GPIO_FLAG_INT_RAW_BEFORE : 0U) |
                     (GpioPoke.int_raw_after ? KSHIM_GPIO_FLAG_INT_RAW_AFTER : 0U) |
                     (GpioPoke.rst_stat_changed ? KSHIM_GPIO_FLAG_RST_STAT_CHANGED : 0U) |
                     (GpioPoke.rst_raw_before ? KSHIM_GPIO_FLAG_RST_RAW_BEFORE : 0U) |
                     (GpioPoke.rst_raw_after ? KSHIM_GPIO_FLAG_RST_RAW_AFTER : 0U) |
                     (GpioPoke.int_cfg_untouched ? KSHIM_GPIO_FLAG_INT_CFG_UNTOUCHED : 0U) |
                     (GpioPoke.rst_cfg_untouched ? KSHIM_GPIO_FLAG_RST_CFG_UNTOUCHED : 0U) |
                     (GpioPoke.burst_edge ? KSHIM_GPIO_FLAG_BURST_EDGE : 0U);
    record[at++] = cpu_to_fdt32(KSHIM_GPIO_POKE_EXPORT_VERSION);
    record[at++] = cpu_to_fdt32(flags);
    record[at++] = cpu_to_fdt32(GpioPoke.reset_pin);
    record[at++] = cpu_to_fdt32(poke_hi32(GpioPoke.reset_ctl_addr));
    record[at++] = cpu_to_fdt32(poke_lo32(GpioPoke.reset_ctl_addr));
    record[at++] = cpu_to_fdt32(GpioPoke.ctl_before);
    record[at++] = cpu_to_fdt32(GpioPoke.ctl_driving);
    record[at++] = cpu_to_fdt32(GpioPoke.ctl_restored);
    record[at++] = cpu_to_fdt32(GpioPoke.io_before);
    record[at++] = cpu_to_fdt32(GpioPoke.asked_high);
    record[at++] = cpu_to_fdt32(GpioPoke.rb_high);
    record[at++] = cpu_to_fdt32(GpioPoke.asked_low);
    record[at++] = cpu_to_fdt32(GpioPoke.rb_low);
    record[at++] = cpu_to_fdt32(GpioPoke.asked_release);
    record[at++] = cpu_to_fdt32(GpioPoke.rb_release);
    record[at++] = cpu_to_fdt32(GpioPoke.io_restored);
    record[at++] = cpu_to_fdt32(GpioPoke.int_pin);
    record[at++] = cpu_to_fdt32(poke_hi32(GpioPoke.int_ctl_addr));
    record[at++] = cpu_to_fdt32(poke_lo32(GpioPoke.int_ctl_addr));
    record[at++] = cpu_to_fdt32(GpioPoke.int_io_at_high);
    record[at++] = cpu_to_fdt32(GpioPoke.int_io_at_low);
    record[at++] = cpu_to_fdt32(GpioPoke.int_io_at_release);
    record[at++] = cpu_to_fdt32(GpioPoke.int_io_late);
    record[at++] = cpu_to_fdt32(GpioPoke.int_io_after_restore);
    record[at++] = cpu_to_fdt32(GpioPoke.int_ctl_after);
    /* Appended by 层7b (v1's 25 cells keep their order): the interrupt latch
     * cells of both pins -- addresses, then the readings around the pulse --
     * then the burst summary of the interrupt pad. */
    record[at++] = cpu_to_fdt32(poke_hi32(GpioPoke.int_intr_cfg_addr));
    record[at++] = cpu_to_fdt32(poke_lo32(GpioPoke.int_intr_cfg_addr));
    record[at++] = cpu_to_fdt32(GpioPoke.int_cfg_before);
    record[at++] = cpu_to_fdt32(GpioPoke.int_cfg_after);
    record[at++] = cpu_to_fdt32(poke_hi32(GpioPoke.int_intr_stat_addr));
    record[at++] = cpu_to_fdt32(poke_lo32(GpioPoke.int_intr_stat_addr));
    record[at++] = cpu_to_fdt32(GpioPoke.int_stat_before);
    record[at++] = cpu_to_fdt32(GpioPoke.int_stat_at_release);
    record[at++] = cpu_to_fdt32(GpioPoke.int_stat_after_window);
    record[at++] = cpu_to_fdt32(GpioPoke.int_stat_after_restore);
    record[at++] = cpu_to_fdt32(GpioPoke.rst_cfg_before);
    record[at++] = cpu_to_fdt32(GpioPoke.rst_cfg_after);
    record[at++] = cpu_to_fdt32(GpioPoke.rst_stat_before);
    record[at++] = cpu_to_fdt32(GpioPoke.rst_stat_after_window);
    record[at++] = cpu_to_fdt32(GpioPoke.burst_samples);
    record[at++] = cpu_to_fdt32(GpioPoke.burst_low);
    record[at++] = cpu_to_fdt32(GpioPoke.burst_high);
    record[at++] = cpu_to_fdt32(GpioPoke.burst_transitions);
    if (at != KSHIM_GPIO_POKE_CELLS) return -EINVAL;
    char name[24];
    snprintf(name, sizeof(name), "kshim,gpio-poke-v%u", KSHIM_GPIO_POKE_EXPORT_VERSION);
    return fdt_setprop(fdt, chosen, name, record, sizeof(record));
}
