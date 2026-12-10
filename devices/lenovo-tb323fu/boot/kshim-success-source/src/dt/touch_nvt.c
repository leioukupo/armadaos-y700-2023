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

/* Walks the consumer's pinctrl-0 states and records every "gpioN" pin, keeping
 * the state node name it came from. TB323FU names its reset line only through
 * a pinctrl state, so this is how the reset pin becomes known at all. */
static void read_pinctrl(const void *fdt, int consumer, struct kshim_nvt_board *board)
{
    int length;
    const fdt32_t *states = fdt_getprop(fdt, consumer, "pinctrl-0", &length);
    if (!states || length <= 0 || length % 4) return;
    for (int i = 0; i < length / 4; ++i) {
        int state = dt_phandle(fdt, fdt32_to_cpu(states[i]));
        if (state < 0) continue;
        const char *state_name = fdt_get_name(fdt, state, NULL);
        int depth = 0;
        for (int node = state; node >= 0 && depth >= 0; node = fdt_next_node(fdt, node, &depth)) {
            if (!dt_available(fdt, node)) continue;
            int bytes;
            const char *pins = fdt_getprop(fdt, node, "pins", &bytes);
            if (!pins || bytes <= 0 || pins[bytes - 1]) continue;
            for (int off = 0; off < bytes && board->pin_count < 4; off += (int)strlen(pins + off) + 1) {
                const char *pin = pins + off;
                if (strncmp(pin, "gpio", 4) || !pin[4]) continue;
                uint32_t number = 0;
                bool digits = false;
                for (const char *p = pin + 4; *p; ++p) {
                    if (*p < '0' || *p > '9' || number > 1000U) { number = 0U; digits = false; break; }
                    number = number * 10U + (uint32_t)(*p - '0');
                    digits = true;
                }
                if (!digits) continue;
                unsigned slot = board->pin_count++;
                board->pin[slot] = number;
                if (state_name)
                    copy_first_string(state_name, (int)strlen(state_name),
                                      board->pin_state[slot], sizeof(board->pin_state[slot]));
            }
        }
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

static uint32_t resolved_gpio(const void *fdt, int node, const char *property, uintptr_t *address)
{
    struct dt_spec spec;
    if (dt_specifier(fdt, node, property, "#gpio-cells", 0, &spec) || spec.count < 1 || spec.node < 0)
        return KSHIM_NVT_NO_PIN;
    struct dt_range range;
    if (dt_reg(fdt, spec.node, 0, &range)) return KSHIM_NVT_NO_PIN;
    uintptr_t at = 0;
    if (kshim_nvt_gpio_address((uintptr_t)range.base, spec.args[0],
                               kshim_nvt_tlmm_gpio_count(fdt, spec.node), &at))
        return KSHIM_NVT_NO_PIN;
    if (address) *address = at;
    return spec.args[0];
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
    dt_u32(fdt, node, "spi-max-frequency", &board->max_hz);
    (void)dt_bool(fdt, node, "novatek,pen-support", &board->pen_support);

    board->int_pin = resolved_gpio(fdt, node, "irq-gpios", &board->int_addr);
    if (board->int_pin == KSHIM_NVT_NO_PIN)
        board->int_pin = resolved_gpio(fdt, node, "interrupt-gpios", &board->int_addr);
    board->reset_pin = resolved_gpio(fdt, node, "novatek,reset-gpio", &board->reset_addr);
    if (board->reset_pin == KSHIM_NVT_NO_PIN)
        board->reset_pin = resolved_gpio(fdt, node, "reset-gpios", &board->reset_addr);

    read_pinctrl(fdt, node, board);
    read_clocks(fdt, board->bus_node, board);
    return 0;
}

void kshim_nvt_report(const struct kshim_nvt_board *board)
{
    printf("nvt dt se=%llx+%llx cs=%u\n", (unsigned long long)board->se_base,
        (unsigned long long)board->se_size, board->chip_select);
    printf("nvt dt hz=%u pen=%d bus=%s\n", board->max_hz, (int)board->pen_support,
        board->bus_compatible);
    /* 0xFFFFFFFF means "the tree does not name this line"; printing it as a
     * number invites reading it as a pin number. */
    if (board->int_pin == KSHIM_NVT_NO_PIN) printf("nvt dt int=none\n");
    else printf("nvt dt int=%u addr=%lx\n", board->int_pin, (unsigned long)board->int_addr);
    if (board->reset_pin == KSHIM_NVT_NO_PIN) printf("nvt dt rst=none\n");
    else printf("nvt dt rst=%u addr=%lx\n", board->reset_pin, (unsigned long)board->reset_addr);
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
    record[KSHIM_NVT_DT_VERSION] = cpu_to_fdt32(1U);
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
        record[KSHIM_NVT_DT_INT_ADDR_LO] = cpu_to_fdt32(lo32((uint64_t)b->int_addr));
        record[KSHIM_NVT_DT_INT_ADDR_HI] = cpu_to_fdt32(hi32((uint64_t)b->int_addr));
        record[KSHIM_NVT_DT_RESET_PIN] = cpu_to_fdt32(b->reset_pin);
        record[KSHIM_NVT_DT_RESET_ADDR_LO] = cpu_to_fdt32(lo32((uint64_t)b->reset_addr));
        record[KSHIM_NVT_DT_RESET_ADDR_HI] = cpu_to_fdt32(hi32((uint64_t)b->reset_addr));
        record[KSHIM_NVT_DT_PIN_COUNT] = cpu_to_fdt32((uint32_t)b->pin_count);
        for (unsigned i = 0; i < 4 && i < b->pin_count; ++i)
            record[KSHIM_NVT_DT_PIN0 + i] = cpu_to_fdt32(b->pin[i]);
        record[KSHIM_NVT_DT_CLOCK_COUNT] = cpu_to_fdt32((uint32_t)b->clock_count);
        for (unsigned i = 0; i < 4 && i < b->clock_count; ++i)
            record[KSHIM_NVT_DT_CLOCK0 + i] = cpu_to_fdt32(b->clock_id[i]);
    }

    int rc = fdt_setprop(fdt, chosen, "kshim,nvt-dt-v1", record, sizeof(record));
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
