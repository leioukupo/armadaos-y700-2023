/* SPDX-License-Identifier: MIT */
/*
 * Host tests for the Novatek NT36xxx path: the wire encoding the kernel driver
 * defines, the reset-state acceptance rule, the linear TLMM pin rule, and the
 * device-tree reader against a synthetic baldur-shaped tree.
 */
#include <dt.h>
#include <libfdt.h>
#include <nvt_spi.h>
#include <touch_nvt.h>

#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

static void test_page_and_byte_encoding(void)
{
    uint8_t page[3] = {0};
    kshim_nvt_page_command(0x130900U, page);
    assert(page[0] == 0xFFU && page[1] == 0x26U && page[2] == 0x12U);

    uint8_t write[2] = {0};
    kshim_nvt_write_command(0x130960U, 0xAEU, write);
    /* 0x60 offset with the write bit set: bit 7 is the direction, not data. */
    assert(write[0] == 0xE0U && write[1] == 0xAEU);
    assert(kshim_nvt_read_command(0x130960U) == 0x60U);
    /* Same page, different halves of a 0x80 block still address correctly. */
    kshim_nvt_page_command(0x1FB534U, page);
    assert(page[1] == 0x3FU && page[2] == 0x6AU);
    assert(kshim_nvt_read_command(0x1FB534U) == 0x34U);
}

static void test_reset_state_acceptance(void)
{
    /* nvt_check_fw_reset_state() accepts [wanted, RESET_STATE_MAX]. */
    assert(kshim_nvt_reset_state_ok(0xA3U, KSHIM_NVT_RESET_STATE_NORMAL_RUN));
    assert(kshim_nvt_reset_state_ok(0xAFU, KSHIM_NVT_RESET_STATE_NORMAL_RUN));
    assert(!kshim_nvt_reset_state_ok(0xA0U, KSHIM_NVT_RESET_STATE_NORMAL_RUN));
    assert(!kshim_nvt_reset_state_ok(0xA2U, KSHIM_NVT_RESET_STATE_NORMAL_RUN));
    assert(!kshim_nvt_reset_state_ok(0xB0U, KSHIM_NVT_RESET_STATE_NORMAL_RUN));
}

static void test_linear_tlmm(void)
{
    uintptr_t at = 0;
    /* kaanapali: DT base already carries the bank shift, 217 regular pins. */
    assert(kshim_nvt_gpio_address(0xF100000U, 158U, 217U, &at) == 0);
    assert(at == 0xF19E004U);
    assert(kshim_nvt_gpio_address(0xF100000U, 66U, 217U, &at) == 0);
    assert(at == 0xF142004U);
    assert(kshim_nvt_gpio_address(0xF100000U, 217U, 217U, &at) == -1);
    assert(kshim_nvt_gpio_address(0xF100000U, 0U, 0U, &at) == -1);
}

/* --- fake bus: records writes, replays a canned read window --------------- */

typedef struct fake_bus {
    unsigned writes;
    unsigned last_write_length;
    uint8_t last_write[8];
    uint8_t reply[8];
    unsigned reply_length;
    unsigned reads;
    int fail_writes;
} fake_bus_t;

static int fake_write(void *context, const uint8_t *data, size_t length)
{
    fake_bus_t *bus = context;
    if (bus->fail_writes) return -1;
    ++bus->writes;
    bus->last_write_length = (unsigned)length;
    memcpy(bus->last_write, data, length < sizeof(bus->last_write) ? length : sizeof(bus->last_write));
    return 0;
}

static int fake_read(void *context, uint8_t *buf, size_t length)
{
    fake_bus_t *bus = context;
    ++bus->reads;
    for (size_t i = 1; i < length; ++i)
        buf[i] = i - 1 < bus->reply_length ? bus->reply[i - 1] : 0U;
    return 0;
}

static void test_identity_probe(void)
{
    fake_bus_t bus = {0};
    kshim_nvt_bus_t transport = {&bus, fake_write, fake_read, NULL};
    kshim_nvt_identity_t identity;

    /* A bus with nothing on it answers all zeros or all ones. */
    memset(bus.reply, 0, sizeof(bus.reply));
    bus.reply_length = 6;
    assert(kshim_nvt_probe_identity(&transport, &identity) == KSHIM_NVT_ERR_NO_CHIP);
    memset(bus.reply, 0xFF, sizeof(bus.reply));
    assert(kshim_nvt_probe_identity(&transport, &identity) == KSHIM_NVT_ERR_NO_CHIP);

    /* A plausible NT36536 version/trim read, cascade enabled. */
    const uint8_t trim[6] = {0x55U, 0x72U, 0x00U, 0x36U, 0x53U, 0x00U};
    memcpy(bus.reply, trim, sizeof(trim));
    bus.reply_length = 6;
    bus.fail_writes = 0;
    assert(kshim_nvt_probe_identity(&transport, &identity) == KSHIM_NVT_OK);
    assert(memcmp(identity.version_trim, trim, sizeof(trim)) == 0);
    assert(identity.regs.chip_ver_trim == kshim_nvt_regs_new.chip_ver_trim);
    assert(identity.map.event_buf == kshim_nvt_map_nt36536.event_buf);
    /* The cascade read replays the same buffer, whose first byte is non-zero. */
    assert(identity.cascade);

    /* A transport that cannot write must not be mistaken for a chip. */
    bus.fail_writes = 1;
    assert(kshim_nvt_probe_identity(&transport, &identity) != KSHIM_NVT_OK);
}

static void test_read_bytes_repages(void)
{
    fake_bus_t bus = {0};
    kshim_nvt_bus_t transport = {&bus, fake_write, fake_read, NULL};
    bus.reply[0] = 0x11U; bus.reply[1] = 0x22U; bus.reply_length = 2;
    uint8_t out[3] = {0};
    /* 0x7E + 3 crosses the 0x80 page boundary, so two pages are selected. */
    assert(kshim_nvt_read_bytes(&transport, 0x1FB17EU, out, sizeof(out)) == KSHIM_NVT_OK);
    /* Two set-page commands and two reads: one page each side of the boundary. */
    assert(bus.writes == 2U && bus.reads == 2U);
    assert(out[0] == 0x11U);
}

/* --- device tree -------------------------------------------------------- */

#define TREE_SIZE 8192

static void add_cells(fdt32_t *buffer, const uint32_t *values, unsigned count)
{
    for (unsigned i = 0; i < count; ++i) buffer[i] = cpu_to_fdt32(values[i]);
}

static int build_baldur_shaped_tree(void *fdt)
{
    if (fdt_create_empty_tree(fdt, TREE_SIZE) != 0) return 1;
    int root = 0;
    if (fdt_setprop_cell(fdt, root, "#address-cells", 2) ||
        fdt_setprop_cell(fdt, root, "#size-cells", 2)) return 2;

    int soc = fdt_add_subnode(fdt, root, "soc");
    if (soc < 0) return 3;
    if (fdt_setprop_cell(fdt, soc, "#address-cells", 2) ||
        fdt_setprop_cell(fdt, soc, "#size-cells", 2)) return 4;
    /* dt_reg() refuses to invent an identity map: a simple-bus needs ranges. */
    if (fdt_setprop_empty(fdt, soc, "ranges")) return 40;

    int tlmm = fdt_add_subnode(fdt, soc, "pinctrl@f100000");
    if (tlmm < 0) return 5;
    /* compatible is a packed NUL-separated string list, not an array of char *. */
    static const char tlmm_compatible[] = "qcom,kaanapali-pinctrl\0qcom,kaanapali-tlmm\0";
    if (fdt_setprop(fdt, tlmm, "compatible", tlmm_compatible, sizeof(tlmm_compatible))) return 6;
    uint32_t reg[4] = {0, 0xF100000U, 0, 0x10000U};
    /* One scratch buffer; every setprop below must pass its own element count,
     * not sizeof(blob), or trailing cells leak into the property. */
    fdt32_t blob[4];
    add_cells(blob, reg, 4);
    if (fdt_setprop(fdt, tlmm, "reg", blob, sizeof(reg))) return 7;
    if (fdt_setprop_empty(fdt, tlmm, "gpio-controller")) return 8;
    if (fdt_setprop_cell(fdt, tlmm, "#gpio-cells", 2)) return 9;
    if (fdt_setprop_cell(fdt, tlmm, "phandle", 2)) return 10;

    int state = fdt_add_subnode(fdt, tlmm, "ts-int-default-state");
    if (state < 0) return 11;
    if (fdt_setprop_string(fdt, state, "pins", "gpio158")) return 12;
    if (fdt_setprop_string(fdt, state, "function", "gpio")) return 13;
    if (fdt_setprop_cell(fdt, state, "phandle", 3)) return 14;
    int reset_state = fdt_add_subnode(fdt, tlmm, "ts-reset-default-state");
    if (reset_state < 0) return 15;
    if (fdt_setprop_string(fdt, reset_state, "pins", "gpio66")) return 16;
    if (fdt_setprop_string(fdt, reset_state, "function", "gpio")) return 17;
    if (fdt_setprop_cell(fdt, reset_state, "phandle", 4)) return 18;

    int gcc = fdt_add_subnode(fdt, soc, "clock-controller@100000");
    if (gcc < 0) return 19;
    if (fdt_setprop_string(fdt, gcc, "compatible", "qcom,gcc-kaanapali")) return 20;
    uint32_t gcc_reg[4] = {0, 0x100000U, 0, 0x14000U};
    add_cells(blob, gcc_reg, 4);
    if (fdt_setprop(fdt, gcc, "reg", blob, sizeof(gcc_reg))) return 21;
    if (fdt_setprop_cell(fdt, gcc, "#clock-cells", 1)) return 22;
    if (fdt_setprop_cell(fdt, gcc, "phandle", 5)) return 23;

    int spi = fdt_add_subnode(fdt, soc, "spi@1a80000");
    if (spi < 0) return 24;
    static const char spi_compatible[] = "qcom,spi-geni-qcom\0qcom,spi-geni\0";
    if (fdt_setprop(fdt, spi, "compatible", spi_compatible, sizeof(spi_compatible))) return 25;
    uint32_t spi_reg[4] = {0, 0x1A80000U, 0, 0x4000U};
    add_cells(blob, spi_reg, 4);
    if (fdt_setprop(fdt, spi, "reg", blob, sizeof(spi_reg))) return 26;
    if (fdt_setprop_cell(fdt, spi, "#address-cells", 1)) return 27;
    if (fdt_setprop_cell(fdt, spi, "#size-cells", 0)) return 28;
    uint32_t clocks[4] = {5U, 132U, 5U, 133U};
    add_cells(blob, clocks, 4);
    if (fdt_setprop(fdt, spi, "clocks", blob, sizeof(clocks))) return 29;
    const char clock_names[] = "se\0ahb\0";
    if (fdt_setprop(fdt, spi, "clock-names", clock_names, sizeof(clock_names))) return 30;

    int panel = fdt_add_subnode(fdt, spi, "touchscreen@0");
    if (panel < 0) return 31;
    if (fdt_setprop_string(fdt, panel, "compatible", "novatek,NVT-ts-spi")) return 32;
    if (fdt_setprop_cell(fdt, panel, "reg", 0)) return 33;
    if (fdt_setprop_cell(fdt, panel, "spi-max-frequency", 4800000U)) return 34;
    uint32_t irq[3] = {2U, 158U, 0U};
    add_cells(blob, irq, 3);
    if (fdt_setprop(fdt, panel, "irq-gpios", blob, sizeof(irq))) return 35;
    uint32_t states[2] = {3U, 4U};
    add_cells(blob, states, 2);
    if (fdt_setprop(fdt, panel, "pinctrl-0", blob, sizeof(states))) return 36;
    if (fdt_setprop_string(fdt, panel, "pinctrl-names", "default")) return 37;
    if (fdt_setprop_empty(fdt, panel, "novatek,pen-support")) return 38;

    if (fdt_pack(fdt)) return 39;
    return 0;
}

static void test_device_tree_read(void)
{
    static uint8_t fdt_memory[TREE_SIZE];
    int status = build_baldur_shaped_tree(fdt_memory);
    assert(status == 0);
    assert(dt_validate(fdt_memory, fdt_totalsize((void *)fdt_memory)) == 0);

    struct kshim_nvt_board board;
    status = kshim_dt_touch_nvt(fdt_memory, &board);
    fprintf(stderr, "nvt_test dt: status=%d node=%d bus=%d spi=%d tlmm=%d gcc=%d\n", status, board.node,
        board.bus_node, fdt_path_offset(fdt_memory, "/soc/spi@1a80000"),
        fdt_path_offset(fdt_memory, "/soc/pinctrl@f100000"),
        fdt_path_offset(fdt_memory, "/soc/clock-controller@100000")); fflush(stderr);
    assert(status == 0);
    assert(board.node >= 0 && board.bus_node >= 0);
    assert(board.se_base == 0x1A80000U && board.se_size == 0x4000U);
    assert(board.chip_select == 0U);
    assert(board.max_hz == 4800000U);
    assert(board.pen_support);
    assert(strcmp(board.bus_compatible, "qcom,spi-geni-qcom") == 0);
    assert(board.int_pin == 158U && board.int_addr == 0xF19E004U);
    /* The vendor node names no reset gpio; only the pinctrl state reveals it. */
    assert(board.reset_pin == KSHIM_NVT_NO_PIN);
    assert(board.pin_count == 2U);
    assert(board.pin[0] == 158U || board.pin[0] == 66U);
    assert(board.pin[0] + board.pin[1] == 224U);
    assert(board.clock_count == 2U);
    assert(board.clock_id[0] == 132U && board.clock_id[1] == 133U);
    assert(strcmp(board.clock_name[0], "se") == 0);
    assert(strcmp(board.clock_name[1], "ahb") == 0);
    assert(board.gcc_base == 0x100000U && board.gcc_size == 0x14000U);
    /* Reporting must be safe to call; it is the point of round one. */
    kshim_nvt_report(&board);
}

static void test_chosen_export_round_trip(void)
{
    /* R1a-obs is the whole point of the first flash: on TB323FU the launcher has
     * no readable console, so the payload Linux /chosen is the only channel.
     * Decode the published record exactly the way the OS side will. */
    static uint8_t tree[TREE_SIZE];
    assert(build_baldur_shaped_tree(tree) == 0);
    struct kshim_nvt_board board;
    assert(kshim_dt_touch_nvt(tree, &board) == 0);
    kshim_nvt_record(&board, 0);

    static uint8_t handoff[TREE_SIZE];
    assert(fdt_create_empty_tree(handoff, TREE_SIZE) == 0);
    assert(fdt_add_subnode(handoff, 0, "chosen") >= 0);
    assert(kshim_nvt_export(handoff) == 0);
    assert(dt_validate(handoff, fdt_totalsize((void *)handoff)) == 0);

    int chosen = fdt_path_offset(handoff, "/chosen");
    assert(chosen >= 0);
    int length = 0;
    const fdt32_t *record = fdt_getprop(handoff, chosen, "kshim,nvt-dt-v1", &length);
    assert(record != NULL);
    assert(length == KSHIM_NVT_DT_FIELD_COUNT * 4);
    assert(fdt32_to_cpu(record[KSHIM_NVT_DT_VERSION]) == 1U);
    assert(fdt32_to_cpu(record[KSHIM_NVT_DT_STATUS]) == 0U);
    assert(fdt32_to_cpu(record[KSHIM_NVT_DT_SE_BASE_LO]) == 0x1A80000U);
    assert(fdt32_to_cpu(record[KSHIM_NVT_DT_SE_SIZE_LO]) == 0x4000U);
    assert(fdt32_to_cpu(record[KSHIM_NVT_DT_MAX_HZ]) == 4800000U);
    assert(fdt32_to_cpu(record[KSHIM_NVT_DT_PEN_SUPPORT]) == 1U);
    assert(fdt32_to_cpu(record[KSHIM_NVT_DT_INT_PIN]) == 158U);
    assert(fdt32_to_cpu(record[KSHIM_NVT_DT_INT_ADDR_LO]) == 0xF19E004U);
    assert(fdt32_to_cpu(record[KSHIM_NVT_DT_RESET_PIN]) == KSHIM_NVT_NO_PIN);
    assert(fdt32_to_cpu(record[KSHIM_NVT_DT_PIN_COUNT]) == 2U);
    assert(fdt32_to_cpu(record[KSHIM_NVT_DT_PIN0]) +
           fdt32_to_cpu(record[KSHIM_NVT_DT_PIN0 + 1]) == 224U);
    assert(fdt32_to_cpu(record[KSHIM_NVT_DT_CLOCK_COUNT]) == 2U);
    assert(fdt32_to_cpu(record[KSHIM_NVT_DT_CLOCK0]) == 132U);
    assert(fdt32_to_cpu(record[KSHIM_NVT_DT_CLOCK0 + 1]) == 133U);
    assert(fdt32_to_cpu(record[KSHIM_NVT_DT_GCC_BASE_LO]) == 0x100000U);

    const char *bus = fdt_getprop(handoff, chosen, "kshim,nvt-dt-bus", &length);
    assert(bus && strcmp(bus, "qcom,spi-geni-qcom") == 0);
    const char *clock0 = fdt_getprop(handoff, chosen, "kshim,nvt-dt-clock-0", &length);
    assert(clock0 && strcmp(clock0, "132:se") == 0);
    const char *clock1 = fdt_getprop(handoff, chosen, "kshim,nvt-dt-clock-1", &length);
    assert(clock1 && strcmp(clock1, "133:ahb") == 0);
}

static void test_chosen_export_without_probe(void)
{
    /* A build that never probed must be distinguishable from "chip absent":
     * publish version + the -ENODATA status and leave the rest zero. */
    static uint8_t handoff[TREE_SIZE];
    struct kshim_nvt_board unused;
    assert(fdt_create_empty_tree(handoff, TREE_SIZE) == 0);
    assert(fdt_add_subnode(handoff, 0, "chosen") >= 0);
    assert(kshim_nvt_snapshot(&unused) == -ENODATA);
    assert(kshim_nvt_export(handoff) == 0);
    int chosen = fdt_path_offset(handoff, "/chosen");
    int length = 0;
    const fdt32_t *record = fdt_getprop(handoff, chosen, "kshim,nvt-dt-v1", &length);
    assert(record && length == KSHIM_NVT_DT_FIELD_COUNT * 4);
    assert(fdt32_to_cpu(record[KSHIM_NVT_DT_VERSION]) == 1U);
    assert((int32_t)fdt32_to_cpu(record[KSHIM_NVT_DT_STATUS]) == -ENODATA);
    assert(fdt_getprop(handoff, chosen, "kshim,nvt-dt-bus", &length) == NULL);
}

int main(void)
{
    test_page_and_byte_encoding();
    test_reset_state_acceptance();
    test_linear_tlmm();
    test_identity_probe();
    test_read_bytes_repages();
    test_device_tree_read();
    /* Order matters: the "never probed" case has to be observed before anything
     * records a snapshot (the recorder is process-static by design). */
    test_chosen_export_without_probe();
    test_chosen_export_round_trip();
    printf("nvt_test: PASS\n");
    return 0;
}
