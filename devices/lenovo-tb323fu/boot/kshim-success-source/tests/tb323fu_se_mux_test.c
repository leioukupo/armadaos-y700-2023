/* SPDX-License-Identifier: MIT */
/*
 * The first write round gets its tests written before the code, because the
 * thing being tested is a promise: whatever this launcher does to the pin
 * controller, the board it hands to Android must be the board it found. These
 * tests hold a fake cell array and check the ordering, the preflight refusal,
 * and the final state of memory -- including the case where a write silently
 * does not take.
 */
#include <kaanapali_hw.h>
#include <libfdt.h>
#include <tb323fu_se_mux.h>
#include <touch_nvt.h>

#include <assert.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define FAKE_CELLS 8U
static uint32_t FakeCell[FAKE_CELLS];
static uint64_t FakeBase[FAKE_CELLS];
static unsigned FakeWrites;
static unsigned FakeDrops;   /* simulate a write that does not stick */

static uint64_t lane_at(unsigned index)
{
    return kshim_g5_tlmm_ctl(KSHIM_G5_TOUCH_PIN_MISO) + index * KSHIM_G5_TLMM_STRIDE;
}

static uint32_t fake_read(uint64_t address, void *context)
{
    (void)context;
    for (unsigned i = 0; i < FAKE_CELLS; ++i)
        if (FakeBase[i] == address) return FakeCell[i];
    return 0u;   /* an unmapped cell reads as nothing, like a bus fault would */
}

static void fake_write(uint64_t address, uint32_t value, void *context)
{
    (void)context;
    ++FakeWrites;
    for (unsigned i = 0; i < FAKE_CELLS; ++i) {
        if (FakeBase[i] != address) continue;
        if (FakeDrops) { --FakeDrops; return; }
        FakeCell[i] = value;
        return;
    }
}

static void reset_fake(uint32_t value)
{
    memset(FakeCell, 0, sizeof(FakeCell));
    memset(FakeBase, 0, sizeof(FakeBase));
    for (unsigned i = 0; i < KSHIM_SE_MUX_LANE_COUNT; ++i) {
        FakeBase[i] = lane_at(i);
        FakeCell[i] = value;
    }
    FakeWrites = 0;
    FakeDrops = 0;
}

/* A basis that says all four lanes were read this boot and are plain GPIO. */
static void basis_from_cells(struct kshim_nvt_mmio *basis)
{
    memset(basis, 0, sizeof(*basis));
    basis->collected = true;
    basis->read_mask = (1U << KSHIM_NVT_PIN_SLOT_COUNT) - 1U;
    basis->pin[KSHIM_NVT_PIN_SLOT_MISO] = KSHIM_G5_TOUCH_PIN_MISO;
    basis->pin[KSHIM_NVT_PIN_SLOT_MOSI] = KSHIM_G5_TOUCH_PIN_MOSI;
    basis->pin[KSHIM_NVT_PIN_SLOT_CLK] = KSHIM_G5_TOUCH_PIN_CLK;
    basis->pin[KSHIM_NVT_PIN_SLOT_CS] = KSHIM_G5_TOUCH_PIN_CS;
    basis->ctl[KSHIM_NVT_PIN_SLOT_MISO] = FakeCell[0];
    basis->ctl[KSHIM_NVT_PIN_SLOT_MOSI] = FakeCell[1];
    basis->ctl[KSHIM_NVT_PIN_SLOT_CLK] = FakeCell[2];
    basis->ctl[KSHIM_NVT_PIN_SLOT_CS] = FakeCell[3];
}

static void test_poke_and_restore_leaves_memory_untouched(void)
{
    /* Exactly what round five measured on real hardware for these cells. */
    reset_fake(0x00000801U);
    struct kshim_nvt_mmio basis;
    basis_from_cells(&basis);
    kshim_se_mux_probe_t probe;
    assert(kshim_se_mux_probe(fake_read, fake_write, NULL, &basis, &probe) == 0);
    assert(probe.attempted);
    assert(probe.refused == 0U && probe.mismatches == 0U && probe.unrestored == 0U);
    for (unsigned i = 0; i < KSHIM_SE_MUX_LANE_COUNT; ++i) {
        assert(probe.pin[i] == KSHIM_G5_TOUCH_PIN_MISO + i);
        assert(probe.ctl_addr[i] == lane_at(i));
        assert(probe.before[i] == 0x00000801U);
        /* mux field only: every other bit, egpio_present included, preserved. */
        assert(probe.asked[i] == 0x00000805U);
        assert(probe.after[i] == 0x00000805U);
        assert(probe.restored[i] == 0x00000801U);
        /* The promise itself: the cell is back to what we found. */
        assert(FakeCell[i] == 0x00000801U);
    }
    /* Two writes and two reads per lane, nothing else. */
    assert(FakeWrites == 2U * KSHIM_SE_MUX_LANE_COUNT);
}

static void test_lanes_already_muxed_are_refused(void)
{
    /* A lane Android or ABL already pointed at the engine must not be written:
     * we would be changing state we never measured as ours to change. */
    reset_fake(0x00000801U);
    FakeCell[2] = 0x00000805U;          /* clk lane already at qup4_se0 */
    struct kshim_nvt_mmio basis;
    basis_from_cells(&basis);
    kshim_se_mux_probe_t probe;
    assert(kshim_se_mux_probe(fake_read, fake_write, NULL, &basis, &probe) == 0);
    assert(probe.refused == (1U << 2));
    assert(probe.asked[2] == 0U && probe.after[2] == 0U);
    assert(FakeCell[2] == 0x00000805U);              /* untouched */
    assert(FakeWrites == 2U * (KSHIM_SE_MUX_LANE_COUNT - 1U));
    assert(probe.mismatches == 0U && probe.unrestored == 0U);
}

static void test_write_that_does_not_take_is_reported_not_hidden(void)
{
    reset_fake(0x00000801U);
    struct kshim_nvt_mmio basis;
    basis_from_cells(&basis);
    FakeDrops = 1;                     /* the first write is swallowed */
    kshim_se_mux_probe_t probe;
    assert(kshim_se_mux_probe(fake_read, fake_write, NULL, &basis, &probe) == 0);
    assert(probe.mismatches == 1U);
    assert(probe.after[0] == 0x00000801U);
    /* Even then the restore write is issued, and memory ends where it began. */
    assert(probe.unrestored == 0U);
    for (unsigned i = 0; i < KSHIM_SE_MUX_LANE_COUNT; ++i) assert(FakeCell[i] == 0x00000801U);
    assert(FakeWrites == 2U * KSHIM_SE_MUX_LANE_COUNT);
}

static void test_no_measurement_means_no_writes(void)
{
    reset_fake(0x00000801U);
    kshim_se_mux_probe_t probe;
    assert(kshim_se_mux_probe(fake_read, fake_write, NULL, NULL, &probe) == 0);
    assert(!probe.attempted);
    assert(probe.refused == (1U << KSHIM_SE_MUX_LANE_COUNT) - 1U);
    assert(FakeWrites == 0U);
    for (unsigned i = 0; i < KSHIM_SE_MUX_LANE_COUNT; ++i) assert(FakeCell[i] == 0x00000801U);
}

static void test_export_round_trip(void)
{
    static uint8_t handoff[4096];
    reset_fake(0x00000801U);
    struct kshim_nvt_mmio basis;
    basis_from_cells(&basis);
    kshim_se_mux_probe_t probe, again;
    assert(kshim_se_mux_snapshot(&again) == -ENODATA);
    assert(kshim_se_mux_export(handoff) == -ENODATA);   /* must be before the tree exists */

    assert(kshim_se_mux_probe(fake_read, fake_write, NULL, &basis, &probe) == 0);
    kshim_se_mux_record(&probe);
    assert(kshim_se_mux_snapshot(&again) == 0);
    assert(again.asked[3] == 0x00000805U);

    assert(fdt_create_empty_tree(handoff, 4096) == 0);
    assert(fdt_add_subnode(handoff, 0, "chosen") >= 0);
    assert(kshim_se_mux_export(handoff) == 0);
    int chosen = fdt_path_offset(handoff, "/chosen");
    int length = 0;
    const fdt32_t *cells = fdt_getprop(handoff, chosen, "kshim,nvt-mux-v1", &length);
    assert(cells && length == 28 * 4);
    assert(fdt32_to_cpu(cells[0]) == KSHIM_SE_MUX_EXPORT_VERSION);
    assert(fdt32_to_cpu(cells[1]) == 0U);      /* refused     */
    assert(fdt32_to_cpu(cells[2]) == 0U);      /* mismatches  */
    assert(fdt32_to_cpu(cells[3]) == 0U);      /* unrestored  */
    /* lane 0: ctl_addr HI/LO, pin, asked, after, restored */
    assert(fdt32_to_cpu(cells[5]) == 0x0F130000U);
    assert(fdt32_to_cpu(cells[6]) == 48U);
    assert(fdt32_to_cpu(cells[7]) == 0x00000805U);
    assert(fdt32_to_cpu(cells[8]) == 0x00000805U);
    assert(fdt32_to_cpu(cells[9]) == 0x00000801U);
    /* six cells per lane: lane 3 starts at 4 + 6*3 == 22 */
    assert(fdt32_to_cpu(cells[5 + 18]) == 0x0F133000U);
    assert(fdt32_to_cpu(cells[6 + 18]) == 51U);
    assert(fdt32_to_cpu(cells[9 + 18]) == 0x00000801U);
    kshim_se_mux_report(&probe);
}

int main(void)
{
    /* Order matters: the recorder is process-static, so the "nothing recorded
     * yet" assertions have to come first. */
    test_export_round_trip();
    test_poke_and_restore_leaves_memory_untouched();
    test_lanes_already_muxed_are_refused();
    test_write_that_does_not_take_is_reported_not_hidden();
    test_no_measurement_means_no_writes();
    printf("tb323fu_se_mux_test: PASS\n");
    return 0;
}
