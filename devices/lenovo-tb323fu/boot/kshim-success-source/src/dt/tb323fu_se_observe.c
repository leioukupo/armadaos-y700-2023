/* SPDX-License-Identifier: MIT */
#include <kaanapali_hw.h>
#include <libfdt.h>
#include <tb323fu_se_observe.h>

#include <errno.h>
#include <stdio.h>
#include <string.h>

static uint32_t obs_hi32(uint64_t value) { return (uint32_t)(value >> 32); }
static uint32_t obs_lo32(uint64_t value) { return (uint32_t)(value & 0xFFFFFFFFU); }

/* The cells 层6c looks at, in the order they are published. Each one answers a
 * question the panel round would otherwise have to guess: is this a QUPv3-family
 * engine (FW revision protocol field), is DMA already attached, is either
 * command engine still busy from an earlier life, and are the FIFOs empty. */
static const struct {
    uint32_t offset;
    const char *name;
} SeObs[KSHIM_SE_OBS_COUNT] = {
    { KSHIM_G5_SE_GENERAL_CFG,    "gen_cfg"   },
    { KSHIM_G5_SE_GENI_STATUS,    "status"    },
    { KSHIM_G5_SE_CLK_CTRL_RO,    "clk_ro"    },
    { KSHIM_G5_SE_IF_DISABLE_RO,  "ifdis_ro"  },
    { KSHIM_G5_SE_FW_REVISION_RO, "fw_rev"    },
    { KSHIM_G5_SE_SPI_CPHA,       "spi_cpha"  },
    { KSHIM_G5_SE_SPI_CPOL,       "spi_cpol"  },
    { KSHIM_G5_SE_DMA_MODE_EN,    "dma_mode"  },
    { KSHIM_G5_SE_SPI_WORD_LEN,   "spi_wlen"  },
    { KSHIM_G5_SE_M_CMD_CTRL,     "m_cmd"     },
    { KSHIM_G5_SE_M_IRQ_STATUS,   "m_irq"     },
    { KSHIM_G5_SE_S_CMD_CTRL,     "s_cmd"     },
    { KSHIM_G5_SE_S_IRQ_STATUS,   "s_irq"     },
    { KSHIM_G5_SE_TX_FIFO_STATUS, "tx_fifo"   },
    { KSHIM_G5_SE_RX_FIFO_STATUS, "rx_fifo"   },
    /* 层6e: the interface-control half. 0x2008 is the one that decides whether
     * the panel round can use the FIFOs at all. */
    { KSHIM_G5_SE_M_FW_REVISION,    "m_fw_rev"    },
    { KSHIM_G5_SE_CLK_CTRL,         "clk_ctrl"    },
    { KSHIM_G5_SE_DMA_IF_EN,        "dma_if_en"   },
    { KSHIM_G5_SE_FIFO_IF_DISABLE,  "fifo_if_dis" },
};

static kshim_se_observe_t SeObsState;

int kshim_se_observe(kshim_se_clock_reader read, kshim_se_clock_writer write,
                     kshim_se_clock_pause pause, void *context,
                     const struct kshim_nvt_mmio *basis, const struct kshim_nvt_board *board,
                     kshim_se_observe_t *out)
{
    if (!read || !write || !out) return -EINVAL;
    memset(out, 0, sizeof(*out));
    out->no_reads = true;

    int status = kshim_se_clock_claim(read, write, pause, context, basis, &out->clock);
    if (status) return status;

    /* Only look once the branch itself says it is powered, and only if this
     * boot's snapshot still matches the register table -- a status word read
     * from an address we do not trust must not authorise anything. */
    if (out->clock.attempted && !out->clock.bad_addr) {
        uint32_t halt = read(out->clock.halt_addr, context);
        out->halt_at_read = halt;
        out->branch_running = kshim_g5_gcc_branch_running(halt);
    }
    if (!out->branch_running) {
        (void)kshim_se_clock_release(read, write, pause, context, &out->clock);
        return 0;
    }
    if (!board || !board->se_base || board->se_size <= KSHIM_G5_SE_OBS_HIGHEST_OFF) {
        out->bad_se = true;
        (void)kshim_se_clock_release(read, write, pause, context, &out->clock);
        return 0;
    }

    out->se_base = board->se_base;
    for (unsigned i = 0; i < KSHIM_SE_OBS_COUNT; ++i) {
        out->offset[i] = SeObs[i].offset;
        out->value[i] = read(board->se_base + SeObs[i].offset, context);
        ++out->reads;
    }
    out->attempted = true;
    out->no_reads = false;
    /* The engine is left exactly as found -- we wrote nothing to it -- and the
     * clock we borrowed goes back before this call returns. */
    return kshim_se_clock_release(read, write, pause, context, &out->clock);
}

void kshim_se_observe_record(const kshim_se_observe_t *obs)
{
    if (!obs) return;
    SeObsState = *obs;
}

int kshim_se_observe_snapshot(kshim_se_observe_t *obs)
{
    if (!SeObsState.attempted) return -ENODATA;
    if (obs) *obs = SeObsState;
    return 0;
}

void kshim_se_observe_report(const kshim_se_observe_t *o)
{
    if (!o) return;
    printf("se obs try=%d run=%d noread=%d bad=%d n=%u\n", (int)o->attempted,
           (int)o->branch_running, (int)o->no_reads, (int)o->bad_se, o->reads);
    printf("se obs se=%lx halt=%08x\n", (unsigned long)o->se_base, o->halt_at_read);
    for (unsigned i = 0; i < KSHIM_SE_OBS_COUNT; ++i)
        if (o->offset[i])
            printf("se obs %s +%x=%08x\n", SeObs[i].name, o->offset[i], o->value[i]);
}

#define KSHIM_SE_OBS_CELLS (8U + KSHIM_SE_OBS_COUNT * 2U)

int kshim_se_observe_export(void *fdt)
{
    if (!SeObsState.attempted) return -ENODATA;
    int chosen = fdt_path_offset(fdt, "/chosen");
    if (chosen < 0) return chosen;

    /* Frozen for v1 (append, never reorder): version, flags, se_base HI/LO,
     * the clock's poll counts at ack and at release, the status word that
     * authorised the reads, the entry count, then offset/value pairs. */
    fdt32_t record[KSHIM_SE_OBS_CELLS];
    unsigned at = 0;
    uint32_t flags = (SeObsState.clock.claimed ? KSHIM_SE_OBS_FLAG_CLAIMED : 0U) |
                     (SeObsState.branch_running ? KSHIM_SE_OBS_FLAG_BRANCH_RUNNING : 0U) |
                     (SeObsState.no_reads ? KSHIM_SE_OBS_FLAG_NO_READS : 0U) |
                     (SeObsState.bad_se ? KSHIM_SE_OBS_FLAG_BAD_SE : 0U);
    record[at++] = cpu_to_fdt32(KSHIM_SE_OBS_EXPORT_VERSION);
    record[at++] = cpu_to_fdt32(flags);
    record[at++] = cpu_to_fdt32(obs_hi32(SeObsState.se_base));
    record[at++] = cpu_to_fdt32(obs_lo32(SeObsState.se_base));
    record[at++] = cpu_to_fdt32(SeObsState.clock.polls_at_ack);
    record[at++] = cpu_to_fdt32(SeObsState.clock.polls_at_release);
    record[at++] = cpu_to_fdt32(SeObsState.halt_at_read);
    record[at++] = cpu_to_fdt32(SeObsState.reads);
    for (unsigned i = 0; i < KSHIM_SE_OBS_COUNT; ++i) {
        record[at++] = cpu_to_fdt32(SeObsState.offset[i]);
        record[at++] = cpu_to_fdt32(SeObsState.value[i]);
    }
    if (at != KSHIM_SE_OBS_CELLS) return -EINVAL;
    char name[24];
    snprintf(name, sizeof(name), "kshim,se-obs-v%u", KSHIM_SE_OBS_EXPORT_VERSION);
    return fdt_setprop(fdt, chosen, name, record, sizeof(record));
}
