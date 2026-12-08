/* SPDX-License-Identifier: MIT */
/*
 * Novatek NT36xxx protocol driver for the boot menu.
 *
 * Only the protocol lives here: page selection, byte reads/writes and the
 * identity read. The serial engine, its clocks, the interrupt/reset pins and
 * the rail stay with the platform layer, exactly as src/drivers/st_ftm5.c does
 * it, so that a bring-up round can change one of those without touching this.
 */
#include <nvt_spi.h>

#define KSHIM_NVT_PAGE_SPAN 0x80U

int kshim_nvt_set_page(const kshim_nvt_bus_t *bus, uint32_t address)
{
    uint8_t command[KSHIM_NVT_PAGE_BYTES];
    if (!bus || !bus->write) return KSHIM_NVT_ERR_INVALID;
    kshim_nvt_page_command(address, command);
    return bus->write(bus->context, command, sizeof(command)) ? KSHIM_NVT_ERR_IO : KSHIM_NVT_OK;
}

int kshim_nvt_write_byte(const kshim_nvt_bus_t *bus, uint32_t address, uint8_t value)
{
    uint8_t command[2];
    if (!bus || !bus->write) return KSHIM_NVT_ERR_INVALID;
    int status = kshim_nvt_set_page(bus, address);
    if (status) return status;
    kshim_nvt_write_command(address, value, command);
    return bus->write(bus->context, command, sizeof(command)) ? KSHIM_NVT_ERR_IO : KSHIM_NVT_OK;
}

int kshim_nvt_read_bytes(const kshim_nvt_bus_t *bus, uint32_t address, uint8_t *out, size_t count)
{
    if (!bus || !bus->read || !out) return KSHIM_NVT_ERR_INVALID;
    size_t done = 0;
    while (done < count) {
        uint32_t current = address + (uint32_t)done;
        size_t room = KSHIM_NVT_PAGE_SPAN - (size_t)(current & (KSHIM_NVT_PAGE_SPAN - 1U));
        size_t want = count - done < room ? count - done : room;
        if (want > KSHIM_NVT_READ_LEN) want = KSHIM_NVT_READ_LEN;
        int status = kshim_nvt_set_page(bus, current);
        if (status) return status;
        /* buf[0] travels on MOSI as the offset byte; the payload comes back in
         * buf[1..], after the dummy byte the transport discards. */
        uint8_t buf[KSHIM_NVT_DUMMY_BYTES + 1U + KSHIM_NVT_READ_LEN];
        buf[0] = kshim_nvt_read_command(current);
        if (bus->read(bus->context, buf, want + 1U)) return KSHIM_NVT_ERR_IO;
        for (size_t i = 0; i < want; ++i) out[done + i] = buf[1U + i];
        done += want;
    }
    return KSHIM_NVT_OK;
}

int kshim_nvt_read_u24(const kshim_nvt_bus_t *bus, uint32_t address, uint32_t *out)
{
    uint8_t value[3] = {0};
    if (!out) return KSHIM_NVT_ERR_INVALID;
    int status = kshim_nvt_read_bytes(bus, address, value, sizeof(value));
    if (status) return status;
    *out = ((uint32_t)value[0] << 16) | ((uint32_t)value[1] << 8) | value[2];
    return KSHIM_NVT_OK;
}

int kshim_nvt_reset_state(const kshim_nvt_bus_t *bus, const struct kshim_nvt_mem_map *map,
                          uint8_t *state)
{
    uint8_t value = 0;
    if (!map || !state) return KSHIM_NVT_ERR_INVALID;
    int status = kshim_nvt_read_bytes(bus, map->event_buf + KSHIM_NVT_EVENT_RESET_COMPLETE,
                                      &value, 1);
    if (status) return status;
    *state = value;
    return KSHIM_NVT_OK;
}

/* The vendor driver picks its register family out of a trim table matched
 * against the version/trim window. That table is big, and no TB323FU reading
 * has been taken yet, so this first version binds the family the NT36536 maps
 * use and reports the raw bytes for the bring-up round to confirm. It rejects
 * the two readings that can only mean "no chip answered". */
int kshim_nvt_probe_identity(const kshim_nvt_bus_t *bus, kshim_nvt_identity_t *identity)
{
    if (!bus || !identity) return KSHIM_NVT_ERR_INVALID;
    uint8_t raw[6] = {0};
    int status = kshim_nvt_read_bytes(bus, kshim_nvt_regs_new.chip_ver_trim, raw, sizeof(raw));
    if (status) return status;
    bool all_zero = true, all_set = true;
    for (unsigned i = 0; i < sizeof(raw); ++i) {
        if (raw[i]) all_zero = false;
        if (raw[i] != 0xFFU) all_set = false;
    }
    if (all_zero || all_set) return KSHIM_NVT_ERR_NO_CHIP;

    *identity = (kshim_nvt_identity_t){0};
    for (unsigned i = 0; i < sizeof(raw); ++i) identity->version_trim[i] = raw[i];
    identity->regs = kshim_nvt_regs_new;
    identity->map = kshim_nvt_map_nt36536;

    uint8_t cascade = 0;
    if (!kshim_nvt_read_bytes(bus, kshim_nvt_map_nt36536.enb_casc_addr, &cascade, 1))
        identity->cascade = (cascade & kshim_nvt_map_nt36536.enb_casc_mask) != 0;
    /* A failed cascade read is not fatal for a boot menu: the cascade and single
     * NT36536 maps agree on every address the menu reads. */
    return KSHIM_NVT_OK;
}
