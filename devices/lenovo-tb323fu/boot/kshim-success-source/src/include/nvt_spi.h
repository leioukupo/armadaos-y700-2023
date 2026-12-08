/* SPDX-License-Identifier: MIT */
#pragma once

#include <nvt_dev.h>
#include <touch.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Bus seam, same shape as the FTM5 transport: the driver owns the protocol, the
 * platform owns the serial engine, the clocks, the pins and the power. On the
 * board this is a CrGeniSpiTransfer wrapper; in host tests it is a recorder.
 *
 * write() sends exactly length bytes. read() sends buf[0] (the offset byte with
 * the read bit applied by the caller helper) and must place the payload in
 * buf[1] .. buf[length-1], discarding KSHIM_NVT_DUMMY_BYTES. */
typedef int (*kshim_nvt_write_fn)(void *context, const uint8_t *data, size_t length);
typedef int (*kshim_nvt_read_fn)(void *context, uint8_t *buf, size_t length);
typedef void (*kshim_nvt_delay_fn)(void *context, uint32_t microseconds);

typedef struct kshim_nvt_bus {
    void *context;
    kshim_nvt_write_fn write;
    kshim_nvt_read_fn read;
    kshim_nvt_delay_fn delay_us;
} kshim_nvt_bus_t;

enum {
    KSHIM_NVT_OK = 0,
    KSHIM_NVT_ERR_INVALID = -22,
    KSHIM_NVT_ERR_IO = -5,
    KSHIM_NVT_ERR_TIMEOUT = -110,
    KSHIM_NVT_ERR_NO_CHIP = -19,
};

/* What the identity read says about the controller. */
typedef struct kshim_nvt_identity {
    uint8_t version_trim[6];
    bool cascade;
    struct kshim_nvt_hw_regs regs;
    struct kshim_nvt_mem_map map;
} kshim_nvt_identity_t;

int kshim_nvt_set_page(const kshim_nvt_bus_t *bus, uint32_t address);
int kshim_nvt_write_byte(const kshim_nvt_bus_t *bus, uint32_t address, uint8_t value);
/* Reads count bytes starting at address; re-pages on 0x80 boundaries. */
int kshim_nvt_read_bytes(const kshim_nvt_bus_t *bus, uint32_t address, uint8_t *out, size_t count);
/* Big-endian 24-bit value, the form the vendor driver uses for lengths. */
int kshim_nvt_read_u24(const kshim_nvt_bus_t *bus, uint32_t address, uint32_t *out);

/* Reads the version/trim window and the cascade bit, then binds the register
 * family and memory map for the rest of the driver. Requires the platform to
 * have powered, pin-muxed, clocked and reset the controller already. */
int kshim_nvt_probe_identity(const kshim_nvt_bus_t *bus, kshim_nvt_identity_t *identity);

/* One look at EVENT_MAP_RESET_COMPLETE; *state receives the raw byte. */
int kshim_nvt_reset_state(const kshim_nvt_bus_t *bus, const struct kshim_nvt_mem_map *map,
                          uint8_t *state);
