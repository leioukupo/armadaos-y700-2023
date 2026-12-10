/* SPDX-License-Identifier: MIT */
/*
 * Device-tree view of the Novatek NT36xxx touch controller.
 *
 * R1 scope: read and report, do not drive. The facts this prints are the facts
 * the next round needs: which serial engine the firmware device tree hangs the
 * panel behind, what the bus is called, the SPI speed the board settled on, the
 * interrupt and reset pins, and the GCC clock ids the bus names. Resolving those
 * ids to GCC register offsets is a separate, verified step.
 */
#include <kaanapali_hw.h>
#include <qcom_dt.h>
#include <touch_nvt.h>

#include <errno.h>
#include <stdio.h>
#include <string.h>

static int copy_first_string(const char *list, int length, char *out, size_t capacity)
{
    if (!list || length <= 0 || !capacity) return -1;
    size_t i = 0;
    while (i < (size_t)length && list[i] && i + 1 < capacity) { out[i] = list[i]; ++i; }
    out[i] = '\0';
    return (int)i;
}

uint32_t kshim_nvt_tlmm_gpio_count(const void *fdt, int provider)
{
    static const struct { const char *compatible; uint32_t count; } layouts[] = {
        {"qcom,kaanapali-tlmm", 217U},
        {"qcom,canoe-tlmm", 217U},
        {"qcom,sm8450-tlmm", 210U},
        {"qcom,sm8550-tlmm", 210U},
    };
    if (!fdt) return 0U;
    for (size_t i = 0; i < sizeof(layouts) / sizeof(layouts[0]); ++i)
        if (!fdt_node_check_compatible(fdt, provider, layouts[i].compatible)) return layouts[i].count;
    return 0U;
}

int kshim_nvt_gpio_address(uintptr_t base, uint32_t pin, uint32_t gpio_count, uintptr_t *address)
{
    if (!address || !gpio_count || pin >= gpio_count) return -1;
    *address = base + (uintptr_t)pin * 0x1000U + 4U;
    return 0;
}

static bool parse_pin_name(const char *name, int available, uint32_t *number)
{
    if (available <= 0 || strncmp(name, "gpio", 4) != 0 || !name[4]) return false;
    uint32_t value = 0;
    bool digits = false;
    for (const char *p = name + 4; p < name + available && *p; ++p) {
        if (*p < '0' || *p > '9' || value > 1000U) return false;
        value = value * 10U + (uint32_t)(*p - '0');
        digits = true;
    }
    if (!digits) return false;
    *number = value;
    return true;
}

static void remember_pin(struct kshim_nvt_board *board, uint32_t number, const char *state_name)
{
    for (unsigned i = 0; i < board->pin_count; ++i)
        if (board->pin[i] == number) return;
    if (board->pin_count >= KSHIM_NVT_PIN_SLOTS) return;
    unsigned slot = board->pin_count++;
    board->pin[slot] = number;
    if (state_name)
        copy_first_string(state_name, (int)strlen(state_name),
                          board->pin_state[slot], sizeof(board->pin_state[slot]));
}

/* Walks one pinctrl state's own subtree and records every "gpioN" it names,
 * deduplicated, keeping the state node name. TB323FU names its reset line only
 * through a pinctrl state, so this is how that pin becomes known at all; the
 * vendor tree splits one state into mux{} + config{} children that name the
 * same pin twice, which is why round one saw the pin twice instead of seeing
 * two pins. The walk stops at the subtree on purpose: fdt_next_node() would
 * also sweep the states that follow it inside the pin controller and charge
 * their pins to the state the panel referenced. */
static void read_pinctrl_node(struct kshim_nvt_board *board, const void *fdt, int node,
                              const char *state_name, int depth)
{
    if (node < 0 || !dt_available(fdt, node)) return;
    int bytes;
    const char *pins = fdt_getprop(fdt, node, "pins", &bytes);
    if (pins) {
        /* "pins" is a NUL-separated list, e.g. "gpio11\0gpio12". */
        for (int off = 0; off < bytes;) {
            int length = 0;
            while (off + length < bytes && pins[off + length]) ++length;
            uint32_t number;
            if (length > 0 && parse_pin_name(pins + off, length, &number))
                remember_pin(board, number, state_name);
            off += length + 1;
        }
    }
    if (depth >= 3) return;
    for (int child = fdt_first_subnode(fdt, node); child >= 0;
         child = fdt_next_subnode(fdt, child))
        read_pinctrl_node(board, fdt, child, state_name, depth + 1);
}

static void read_pinctrl(const void *fdt, int consumer, struct kshim_nvt_board *board)
{
    int length;
    const fdt32_t *states = fdt_getprop(fdt, consumer, "pinctrl-0", &length);
    if (!states || length <= 0 || length % 4) return;
    for (int i = 0; i < length / 4; ++i) {
        int state = dt_phandle(fdt, fdt32_to_cpu(states[i]));
        if (state < 0) continue;
        read_pinctrl_node(board, fdt, state, fdt_get_name(fdt, state, NULL), 0);
    }
}

/* The multi-point criteria child carries the panel geometry the event decoder
 * eventually needs. It is named after the controller criteria (this board says
 * novatek-mp-criteria-609F), so match the compatible prefix, not the name. */
static void read_panel_criteria(const void *fdt, int node, struct kshim_nvt_board *board)
{
    static const char prefix[] = "novatek-mp-criteria";
    for (int child = fdt_first_subnode(fdt, node); child >= 0;
         child = fdt_next_subnode(fdt, child)) {
        const char *compatible = fdt_getprop(fdt, child, "compatible", NULL);
        if (!compatible || strncmp(compatible, prefix, sizeof(prefix) - 1) != 0) continue;
        dt_u32(fdt, child, "IC_X_CFG_SIZE", &board->ic_x_cfg_size);
        dt_u32(fdt, child, "IC_Y_CFG_SIZE", &board->ic_y_cfg_size);
        dt_u32(fdt, child, "X_Channel", &board->x_channels);
        dt_u32(fdt, child, "Y_Channel", &board->y_channels);
        return;
    }
}

static void read_clocks(const void *fdt, int bus, struct kshim_nvt_board *board)
{
    int length;
    const char *names = fdt_getprop(fdt, bus, "clock-names", &length);
    for (unsigned i = 0; i < 4; ++i) {
        struct dt_spec spec;
        if (dt_specifier(fdt, bus, "clocks", "#clock-cells", i, &spec) || !spec.count) break;
        board->clock_id[board->clock_count] = spec.args[0];
        board->clock_provider = spec.node;
        if (names && length > 0) {
            unsigned seen = 0;
            for (int off = 0; off < length;) {
                if (seen == board->clock_count) {
                    copy_first_string(names + off, length - off,
                                      board->clock_name[board->clock_count],
                                      sizeof(board->clock_name[0]));
                    break;
                }
                off += (int)strlen(names + off) + 1;
                ++seen;
            }
        }
        ++board->clock_count;
    }
    struct dt_range gcc;
    if (board->clock_provider >= 0 && !dt_reg(fdt, board->clock_provider, 0, &gcc)) {
        board->gcc_base = gcc.base;
        board->gcc_size = gcc.size;
    }
}

/* Vendor trees name the panel lines with the singular, prefixed spelling
 * (novatek,irq-gpio / novatek,reset-gpio); the upstream driver uses the plural
 * binding names. Round one looked only for the plural interrupt name, so it
 * reported int=none on a board where the pin has been there all along. Try the
 * vendor spelling first, then the binding names, and keep the specifier flags
 * because R2 has to drive the line at the right polarity. */
static const char *const NvtInterruptNames[] = {
    "novatek,irq-gpio", "irq-gpios", "interrupt-gpios",
};
static const char *const NvtResetNames[] = {
    "novatek,reset-gpio", "reset-gpios",
};

static uint32_t resolved_gpio(const void *fdt, int node, const char *const *names,
                              size_t name_count, struct kshim_nvt_board *board,
                              uintptr_t *address, uint32_t *flags)
{
    for (size_t i = 0; i < name_count; ++i) {
        struct dt_spec spec;
        if (dt_specifier(fdt, node, names[i], "#gpio-cells", 0, &spec)) continue;
        if (spec.count < 1 || spec.node < 0) continue;
        struct dt_range range;
        if (dt_reg(fdt, spec.node, 0, &range)) continue;
        uint32_t gpio_count = kshim_nvt_tlmm_gpio_count(fdt, spec.node);
        uintptr_t at = 0;
        if (kshim_nvt_gpio_address((uintptr_t)range.base, spec.args[0], gpio_count, &at)) continue;
        if (address) *address = at;
        if (flags) *flags = spec.count > 1 ? spec.args[1] : 0U;
        /* The base the firmware tree carries is what R1b must use; the Linux
         * DT for the same SoC publishes a different one. */
        board->tlmm_base = range.base;
        board->tlmm_gpio_count = gpio_count;
        return spec.args[0];
    }
    return KSHIM_NVT_NO_PIN;
}

int kshim_dt_touch_nvt(const void *fdt, struct kshim_nvt_board *board)
{
    if (!fdt || !board) return -22;
    memset(board, 0, sizeof(*board));
    board->node = -1;
    board->bus_node = -1;
    board->clock_provider = -1;
    board->int_pin = board->reset_pin = KSHIM_NVT_NO_PIN;

    int node = -1, matches = 0;
    for (int n = fdt_node_offset_by_compatible(fdt, -1, "novatek,NVT-ts-spi"); n >= 0;
         n = fdt_node_offset_by_compatible(fdt, n, "novatek,NVT-ts-spi")) {
        if (!dt_available(fdt, n)) continue;
        ++matches;
        node = n;
    }
    if (!matches) return -19;
    /* Two enabled controllers on one panel is not a fact we can act on. */
    if (matches > 1) return -EINVAL;
    board->node = node;
    board->bus_node = dt_parent_offset(fdt, node);
    if (board->bus_node < 0) return -EINVAL;

    int length;
    const char *compatible = fdt_getprop(fdt, board->bus_node, "compatible", &length);
    copy_first_string(compatible, length, board->bus_compatible, sizeof(board->bus_compatible));

    struct dt_range range;
    if (dt_reg(fdt, board->bus_node, 0, &range)) return -EINVAL;
    board->se_base = range.base;
    board->se_size = range.size;
    uint64_t chip_select = 0, unused = 0;
    if (dt_raw_reg(fdt, node, 0, &chip_select, &unused)) return -EINVAL;
    board->chip_select = (uint32_t)chip_select;
    /* The vendor tree declares the speed once, on the controller node: that is
     * the cell the stock spi-msm-geni driver reads and the one the Android
     * 4.8 MHz trial rewrites in place. The SPI binding allows a child to
     * override it, so read both and let the decoder see which one won. */
    dt_u32(fdt, node, "spi-max-frequency", &board->max_hz_child);
    dt_u32(fdt, board->bus_node, "spi-max-frequency", &board->max_hz_bus);
    board->max_hz = board->max_hz_child ? board->max_hz_child : board->max_hz_bus;
    (void)dt_bool(fdt, node, "novatek,pen-support", &board->pen_support);

    board->int_pin = resolved_gpio(fdt, node, NvtInterruptNames,
                                   sizeof(NvtInterruptNames) / sizeof(NvtInterruptNames[0]),
                                   board, &board->int_addr, &board->int_flags);
    board->reset_pin = resolved_gpio(fdt, node, NvtResetNames,
                                     sizeof(NvtResetNames) / sizeof(NvtResetNames[0]),
                                     board, &board->reset_addr, &board->reset_flags);

    read_pinctrl(fdt, node, board);
    read_panel_criteria(fdt, node, board);
    read_clocks(fdt, board->bus_node, board);
    return 0;
}

void kshim_nvt_report(const struct kshim_nvt_board *board)
{
    printf("nvt dt se=%llx+%llx cs=%u\n", (unsigned long long)board->se_base,
        (unsigned long long)board->se_size, board->chip_select);
    printf("nvt dt bus=%s\n", board->bus_compatible);
    printf("nvt dt hz=%u bus=%u child=%u\n", board->max_hz, board->max_hz_bus,
        board->max_hz_child);
    printf("nvt dt pen=%d\n", (int)board->pen_support);
    /* 0xFFFFFFFF means "the tree does not name this line"; printing it as a
     * number invites reading it as a pin number. */
    if (board->int_pin == KSHIM_NVT_NO_PIN) printf("nvt dt int=none\n");
    else printf("nvt dt int=%u addr=%lx flags=%x\n", board->int_pin,
        (unsigned long)board->int_addr, board->int_flags);
    if (board->reset_pin == KSHIM_NVT_NO_PIN) printf("nvt dt rst=none\n");
    else printf("nvt dt rst=%u addr=%lx flags=%x\n", board->reset_pin,
        (unsigned long)board->reset_addr, board->reset_flags);
    /* Recorded, not assumed: an address computed from the wrong TLMM base is the
     * cheapest way to hang a board in R2. */
    printf("nvt dt tlmm=%llx pins=%u\n", (unsigned long long)board->tlmm_base,
        board->tlmm_gpio_count);
    printf("nvt dt panel x=%u y=%u icx=%u icy=%u\n", board->x_channels, board->y_channels,
        board->ic_x_cfg_size, board->ic_y_cfg_size);
    for (unsigned i = 0; i < board->pin_count; ++i)
        printf("nvt dt pin%u=%u:%s\n", i, board->pin[i], board->pin_state[i]);
    printf("nvt dt clocks=%u\n", board->clock_count);
    for (unsigned i = 0; i < board->clock_count; ++i)
        printf("nvt dt clk%u=%u %s\n", i, board->clock_id[i], board->clock_name[i]);
    printf("nvt dt gcc=%llx+%llx (not touched)\n", (unsigned long long)board->gcc_base,
        (unsigned long long)board->gcc_size);
}

/* --- R1a-obs publication -------------------------------------------------
 * The snapshot lives here rather than in platform.c so the parser, the report
 * and the export share one copy of the truth, and so the host test can drive
 * record()+export() without any platform scaffolding.
 */
static struct kshim_nvt_board NvtSnapshot;
static int NvtSnapshotStatus = -ENODATA;

void kshim_nvt_record(const struct kshim_nvt_board *board, int status)
{
    if (!board) { NvtSnapshotStatus = -EINVAL; return; }
    NvtSnapshot = *board;
    NvtSnapshotStatus = status;
}

int kshim_nvt_snapshot(struct kshim_nvt_board *board)
{
    if (NvtSnapshotStatus == -ENODATA) return -ENODATA;
    if (board) *board = NvtSnapshot;
    return NvtSnapshotStatus;
}

static uint32_t hi32(uint64_t value) { return (uint32_t)(value >> 32); }
static uint32_t lo32(uint64_t value) { return (uint32_t)(value & 0xFFFFFFFFU); }

int kshim_nvt_export(void *fdt)
{
    int chosen = fdt_path_offset(fdt, "/chosen");
    if (chosen < 0) return chosen;

    fdt32_t record[KSHIM_NVT_DT_FIELD_COUNT];
    for (unsigned i = 0; i < KSHIM_NVT_DT_FIELD_COUNT; ++i) record[i] = 0;

    const struct kshim_nvt_board *b = &NvtSnapshot;
    int status = NvtSnapshotStatus;
    record[KSHIM_NVT_DT_VERSION] = cpu_to_fdt32(KSHIM_NVT_DT_EXPORT_VERSION);
    record[KSHIM_NVT_DT_STATUS] = cpu_to_fdt32((uint32_t)(int32_t)status);
    if (status != -ENODATA) {
        record[KSHIM_NVT_DT_SE_BASE_HI] = cpu_to_fdt32(hi32(b->se_base));
        record[KSHIM_NVT_DT_SE_BASE_LO] = cpu_to_fdt32(lo32(b->se_base));
        record[KSHIM_NVT_DT_SE_SIZE_HI] = cpu_to_fdt32(hi32(b->se_size));
        record[KSHIM_NVT_DT_SE_SIZE_LO] = cpu_to_fdt32(lo32(b->se_size));
        record[KSHIM_NVT_DT_GCC_BASE_HI] = cpu_to_fdt32(hi32(b->gcc_base));
        record[KSHIM_NVT_DT_GCC_BASE_LO] = cpu_to_fdt32(lo32(b->gcc_base));
        record[KSHIM_NVT_DT_GCC_SIZE_HI] = cpu_to_fdt32(hi32(b->gcc_size));
        record[KSHIM_NVT_DT_GCC_SIZE_LO] = cpu_to_fdt32(lo32(b->gcc_size));
        record[KSHIM_NVT_DT_CHIP_SELECT] = cpu_to_fdt32(b->chip_select);
        record[KSHIM_NVT_DT_MAX_HZ] = cpu_to_fdt32(b->max_hz);
        record[KSHIM_NVT_DT_PEN_SUPPORT] = cpu_to_fdt32(b->pen_support ? 1U : 0U);
        record[KSHIM_NVT_DT_INT_PIN] = cpu_to_fdt32(b->int_pin);
        record[KSHIM_NVT_DT_INT_ADDR_HI] = cpu_to_fdt32(hi32((uint64_t)b->int_addr));
        record[KSHIM_NVT_DT_INT_ADDR_LO] = cpu_to_fdt32(lo32((uint64_t)b->int_addr));
        record[KSHIM_NVT_DT_RESET_PIN] = cpu_to_fdt32(b->reset_pin);
        record[KSHIM_NVT_DT_RESET_ADDR_HI] = cpu_to_fdt32(hi32((uint64_t)b->reset_addr));
        record[KSHIM_NVT_DT_RESET_ADDR_LO] = cpu_to_fdt32(lo32((uint64_t)b->reset_addr));
        record[KSHIM_NVT_DT_PIN_COUNT] = cpu_to_fdt32((uint32_t)b->pin_count);
        for (unsigned i = 0; i < 4 && i < b->pin_count; ++i)
            record[KSHIM_NVT_DT_PIN0 + i] = cpu_to_fdt32(b->pin[i]);
        record[KSHIM_NVT_DT_CLOCK_COUNT] = cpu_to_fdt32((uint32_t)b->clock_count);
        for (unsigned i = 0; i < 4 && i < b->clock_count; ++i)
            record[KSHIM_NVT_DT_CLOCK0 + i] = cpu_to_fdt32(b->clock_id[i]);
        record[KSHIM_NVT_DT_INT_FLAGS] = cpu_to_fdt32(b->int_flags);
        record[KSHIM_NVT_DT_RESET_FLAGS] = cpu_to_fdt32(b->reset_flags);
        record[KSHIM_NVT_DT_HZ_BUS] = cpu_to_fdt32(b->max_hz_bus);
        record[KSHIM_NVT_DT_HZ_CHILD] = cpu_to_fdt32(b->max_hz_child);
        record[KSHIM_NVT_DT_TLMM_BASE_HI] = cpu_to_fdt32(hi32(b->tlmm_base));
        record[KSHIM_NVT_DT_TLMM_BASE_LO] = cpu_to_fdt32(lo32(b->tlmm_base));
        record[KSHIM_NVT_DT_TLMM_GPIO_COUNT] = cpu_to_fdt32(b->tlmm_gpio_count);
        record[KSHIM_NVT_DT_IC_X_CFG_SIZE] = cpu_to_fdt32(b->ic_x_cfg_size);
        record[KSHIM_NVT_DT_IC_Y_CFG_SIZE] = cpu_to_fdt32(b->ic_y_cfg_size);
        record[KSHIM_NVT_DT_X_CHANNELS] = cpu_to_fdt32(b->x_channels);
        record[KSHIM_NVT_DT_Y_CHANNELS] = cpu_to_fdt32(b->y_channels);
    }

    char record_name[24];
    snprintf(record_name, sizeof(record_name), "kshim,nvt-dt-v%u", KSHIM_NVT_DT_EXPORT_VERSION);
    int rc = fdt_setprop(fdt, chosen, record_name, record, sizeof(record));
    if (rc) return rc;

    /* Strings and the clock names go as separate properties: the record stays a
     * fixed-size decode target. Empty strings mean "the tree did not name it". */
    if (status != -ENODATA) {
        rc = fdt_setprop_string(fdt, chosen, "kshim,nvt-dt-bus",
                                b->bus_compatible[0] ? b->bus_compatible : "");
        if (rc) return rc;
        for (unsigned i = 0; i < b->clock_count && i < 4; ++i) {
            char cell[24];
            snprintf(cell, sizeof(cell), "kshim,nvt-dt-clock-%u", i);
            /* id + name in one line, e.g. "132:se", so the SM8850P clock table
             * can be transcribed from the decoded output alone. */
            char value[40];
            snprintf(value, sizeof(value), "%u:%s", b->clock_id[i], b->clock_name[i]);
            rc = fdt_setprop_string(fdt, chosen, cell, value);
            if (rc) return rc;
        }
    }
    return 0;
}

/* --- R1c: read-only hardware snapshot ---------------------------------
 * Nothing below writes. The addresses come from src/include/kaanapali_hw.h,
 * whose sources are named there; the pin *numbers* prefer the device tree and
 * fall back to the table. The decoder for the published record is
 * devices/lenovo-tb323fu/diagnostics/read_nvt_probe.py and mirrors the cell
 * order documented at the export below.
 */
static struct kshim_nvt_mmio NvtMmio;

int kshim_nvt_mmio_collect(kshim_nvt_mmio_reader read, void *context,
                           const struct kshim_nvt_board *board,
                           struct kshim_nvt_mmio *out)
{
    uint32_t pins[KSHIM_NVT_PIN_SLOT_COUNT] = {
        KSHIM_G5_TOUCH_PIN_RESET, KSHIM_G5_TOUCH_PIN_INT, KSHIM_G5_TOUCH_PIN_MISO,
        KSHIM_G5_TOUCH_PIN_MOSI, KSHIM_G5_TOUCH_PIN_CLK, KSHIM_G5_TOUCH_PIN_CS,
    };
    if (!read || !out) return -EINVAL;
    memset(out, 0, sizeof(*out));
    /* A panel variant can name different control lines; trust the tree over the
     * table so we never claim to have read the cell of a pin this board lacks. */
    if (board) {
        if (board->reset_pin != KSHIM_NVT_NO_PIN) pins[KSHIM_NVT_PIN_SLOT_RESET] = board->reset_pin;
        if (board->int_pin != KSHIM_NVT_NO_PIN) pins[KSHIM_NVT_PIN_SLOT_INT] = board->int_pin;
    }
    for (unsigned i = 0; i < KSHIM_NVT_PIN_SLOT_COUNT; ++i) {
        if (!kshim_g5_tlmm_pin_valid(pins[i])) continue;
        uint64_t ctl = kshim_g5_tlmm_ctl(pins[i]);
        out->pin[i] = pins[i];
        out->ctl_addr[i] = ctl;
        out->ctl[i] = read(ctl, context);
        out->io[i] = read(ctl + KSHIM_G5_TLMM_IO_OFF, context);
        out->read_mask |= 1U << i;
    }
    out->gcc_vote_addr = KSHIM_G5_GCC_BASE + KSHIM_G5_GCC_WRAP4_VOTE_REG;
    out->gcc_vote = read(out->gcc_vote_addr, context);
    out->gcc_halt_addr = KSHIM_G5_GCC_BASE + KSHIM_G5_GCC_WRAP4_S0_HALT;
    out->gcc_halt = read(out->gcc_halt_addr, context);
    out->gcc_rcg_addr = KSHIM_G5_GCC_BASE + KSHIM_G5_GCC_WRAP4_S0_RCG;
    out->gcc_rcg = read(out->gcc_rcg_addr, context);
    out->collected = true;
    return 0;
}

void kshim_nvt_mmio_record(const struct kshim_nvt_mmio *snapshot)
{
    if (!snapshot) return;
    NvtMmio = *snapshot;
}

static struct kshim_nvt_mmio NvtMmioPost;

void kshim_nvt_mmio_record_post(const struct kshim_nvt_mmio *snapshot)
{
    if (!snapshot) return;
    NvtMmioPost = *snapshot;
}

int kshim_nvt_mmio_snapshot(struct kshim_nvt_mmio *out)
{
    if (!NvtMmio.collected) return -ENODATA;
    if (out) *out = NvtMmio;
    return 0;
}

int kshim_nvt_mmio_post_snapshot(struct kshim_nvt_mmio *out)
{
    if (!NvtMmioPost.collected) return -ENODATA;
    if (out) *out = NvtMmioPost;
    return 0;
}

static void mmio_print(const char *tag, const struct kshim_nvt_mmio *m)
{
    static const char *const slot_name[KSHIM_NVT_PIN_SLOT_COUNT] = {
        "rst", "int", "miso", "mosi", "clk", "cs",
    };
    if (!m) return;
    printf("%s mask=%x\n", tag, m->read_mask);
    for (unsigned i = 0; i < KSHIM_NVT_PIN_SLOT_COUNT; ++i)
        if (m->read_mask & (1U << i))
            printf("%s %s p%u ctl=%lx:%08x io=%08x\n", tag, slot_name[i], m->pin[i],
                   (unsigned long)m->ctl_addr[i], m->ctl[i], m->io[i]);
    printf("%s vote=%lx:%08x halt=%lx:%08x\n", tag, (unsigned long)m->gcc_vote_addr,
           m->gcc_vote, (unsigned long)m->gcc_halt_addr, m->gcc_halt);
    printf("%s rcg=%lx:%08x\n", tag, (unsigned long)m->gcc_rcg_addr, m->gcc_rcg);
}

void kshim_nvt_mmio_report(const struct kshim_nvt_mmio *m) { mmio_print("nvt mmio", m); }

#define KSHIM_NVT_MMIO_CELLS (2U + KSHIM_NVT_PIN_SLOT_COUNT * 5U + 9U)

static int mmio_export(void *fdt, const struct kshim_nvt_mmio *m, const char *name)
{
    if (!m || !m->collected) return -ENODATA;
    int chosen = fdt_path_offset(fdt, "/chosen");
    if (chosen < 0) return chosen;

    /* Cell order, frozen for v1 (append, never reorder):
     *   0 version   1 read_mask
     *   per slot i: ctl_addr HI, ctl_addr LO, pin, ctl, io
     *   then gcc: vote_addr HI/LO + value, halt_addr HI/LO + value,
     *             rcg_addr HI/LO + value
     */
    fdt32_t record[KSHIM_NVT_MMIO_CELLS];
    unsigned at = 0;
    record[at++] = cpu_to_fdt32(KSHIM_NVT_MMIO_EXPORT_VERSION);
    record[at++] = cpu_to_fdt32(m->read_mask);
    for (unsigned i = 0; i < KSHIM_NVT_PIN_SLOT_COUNT; ++i) {
        record[at++] = cpu_to_fdt32(hi32(m->ctl_addr[i]));
        record[at++] = cpu_to_fdt32(lo32(m->ctl_addr[i]));
        record[at++] = cpu_to_fdt32(m->pin[i]);
        record[at++] = cpu_to_fdt32(m->ctl[i]);
        record[at++] = cpu_to_fdt32(m->io[i]);
    }
    record[at++] = cpu_to_fdt32(hi32(m->gcc_vote_addr));
    record[at++] = cpu_to_fdt32(lo32(m->gcc_vote_addr));
    record[at++] = cpu_to_fdt32(m->gcc_vote);
    record[at++] = cpu_to_fdt32(hi32(m->gcc_halt_addr));
    record[at++] = cpu_to_fdt32(lo32(m->gcc_halt_addr));
    record[at++] = cpu_to_fdt32(m->gcc_halt);
    record[at++] = cpu_to_fdt32(hi32(m->gcc_rcg_addr));
    record[at++] = cpu_to_fdt32(lo32(m->gcc_rcg_addr));
    record[at++] = cpu_to_fdt32(m->gcc_rcg);
    if (at != KSHIM_NVT_MMIO_CELLS) return -EINVAL;
    return fdt_setprop(fdt, chosen, name, record, sizeof(record));
}

int kshim_nvt_mmio_export(void *fdt)
{
    return mmio_export(fdt, &NvtMmio, "kshim,nvt-mmio-v1");
}

void kshim_nvt_mmio_report_post(const struct kshim_nvt_mmio *m)
{
    mmio_print("nvt mmio post", m);
}

int kshim_nvt_mmio_export_post(void *fdt)
{
    return mmio_export(fdt, &NvtMmioPost, "kshim,nvt-mmio-post-v1");
}
