#!/usr/bin/env python3
"""Decode the launcher's Novatek report from the live device tree.

Why this exists: on TB323FU the kShimC launcher has no readable console
(printf goes to a PL011 UART that is not brought out, pstore is empty, and its
reserved regions are no-map while CONFIG_STRICT_DEVMEM=y blocks /dev/mem). The
one channel that is provably readable from the payload OS is
/proc/device-tree/chosen/, which the launcher already uses for kshim,boot-timing-ms
and friends. R1a-obs publishes the Novatek facts there as kshim,nvt-dt-v<version>.

The record layout is frozen in src/include/touch_nvt.h (KSHIM_NVT_DT_*). Keep
these tables in sync with that enum: appending fields is fine, reordering is not.
A v2 record is a v1 record with the R1a-fix fields appended, so an old launcher
and a new decoder (or the reverse) still share the leading cells.
"""

import argparse
import json
import os
import struct
import sys

CHOSEN = "/proc/device-tree/chosen"

# name, width in cells (8 == a 64-bit value published as HI cell then LO cell)
BASE_FIELDS = [
    ("version", 4), ("status", 4),
    ("se_base", 8), ("se_size", 8),      # GENI serial engine window
    ("gcc_base", 8), ("gcc_size", 8),    # recorded only; R1 never writes GCC
    ("chip_select", 4), ("max_hz", 4), ("pen_support", 4),
    ("int_pin", 4), ("int_addr", 8),
    ("reset_pin", 4), ("reset_addr", 8),
    ("pin_count", 4), ("pin0", 4), ("pin1", 4), ("pin2", 4), ("pin3", 4),
    ("clock_count", 4), ("clock0", 4), ("clock1", 4), ("clock2", 4), ("clock3", 4),
]
# appended by R1a-fix, same order as the enum
V2_FIELDS = [
    ("int_flags", 4), ("reset_flags", 4),
    ("hz_bus", 4), ("hz_child", 4),      # where spi-max-frequency really lives
    ("tlmm_base", 8), ("tlmm_gpio_count", 4),
    ("ic_x_cfg_size", 4), ("ic_y_cfg_size", 4),
    ("x_channels", 4), ("y_channels", 4),
]
RECORDS = [
    ("kshim,nvt-dt-v2", BASE_FIELDS + V2_FIELDS),
    ("kshim,nvt-dt-v1", BASE_FIELDS),
]
NO_PIN = 0xFFFFFFFF

# errno values the launcher may publish as u32 two's complement
ERRNO_NAMES = {
    0: "ok",
    (1 << 32) - 19: "ENODEV (no novatek,NVT-ts-spi node)",
    (1 << 32) - 2: "ENODATA (this build never probed: the round is absent)",
    (1 << 32) - 22: "EINVAL",
    (1 << 32) - 17: "EEXIST (ambiguous: more than one controller node)",
}


def read_property(name):
    path = os.path.join(CHOSEN, name)
    try:
        with open(path, "rb") as handle:
            return handle.read()
    except OSError:
        return None


def cells_to_record(cells, layout):
    out, index = {}, 0
    for name, width in layout:
        if index + width // 4 > len(cells):
            break
        if width == 8:
            out[name] = (cells[index] << 32) | cells[index + 1]
            index += 2
        else:
            out[name] = cells[index]
            index += 1
    return out


def strings(out):
    names = sorted(os.listdir(CHOSEN)) if os.path.isdir(CHOSEN) else []
    for name in names:
        if name.startswith("kshim,nvt-dt-clock-"):
            raw = read_property(name)
            if raw:
                out.setdefault("clock_labels", {})[name.rsplit("-", 1)[1]] = \
                    raw.split(b"\0")[0].decode("utf-8", "replace")
        if name == "kshim,nvt-dt-bus":
            raw = read_property(name)
            if raw:
                out["bus_compatible"] = raw.split(b"\0")[0].decode("utf-8", "replace")


# --- R1c: the read-only register snapshot (kshim,nvt-mmio-v1) -----------
# Cell order mirrors kshim_nvt_mmio_export() in src/dt/touch_nvt.c:
#   version, read_mask, then per pin slot (5 cells): ctl_addr HI/LO, pin, CTL, IO
#   then three triples: GCC vote, GCC branch halt, GCC rcg.
MMIO_SLOTS = ["rst", "int", "miso", "mosi", "clk", "cs"]
MMIO_MASK = 0x100000  # the shared wrap4 vote register bit layout


def decode_mmio(prop="kshim,nvt-mmio-v1"):
    blob = read_property(prop)
    if blob is None:
        return None
    if len(blob) < 41 * 4:
        return {"present": False, "reason": "%d bytes, expected 164" % len(blob)}
    cells = struct.unpack(">41I", blob[:164])
    out = {"present": True, "record": prop, "version": cells[0], "read_mask": cells[1],
           "pins": [], "gcc": {}, "flat": []}
    at = 2
    flat = out["flat"]
    flat.append(("version", cells[0]))
    flat.append(("read_mask", cells[1]))
    for index, label in enumerate(MMIO_SLOTS):
        ctl_addr = (cells[at] << 32) | cells[at + 1]
        entry = {"slot": label, "read": bool(cells[1] & (1 << index)), "pin": cells[at + 2],
                 "ctl_addr": ctl_addr, "ctl": cells[at + 3], "io": cells[at + 4]}
        if entry["read"]:
            # Fields as declared by PINGROUP() in upstream pinctrl-kaanapali.c:
            # 12 functions at mux_bit 2 -> a 4-bit field at CTL[5:2]; in/status
            # bit 0, out bit 1, output-enable bit 9, drive strength from bit 6
            # (its width is not pinned down by the macro, so it stays raw as
            # bits 6..8), egpio_present bit 11. Masking mux wider than 4 bits
            # turns egpio_present into a phantom "function 512".
            entry["status_bit_0"] = entry["ctl"] & 1
            entry["mux"] = (entry["ctl"] >> 2) & 0xF
            entry["out_bit"] = (entry["ctl"] >> 1) & 1
            entry["oe_bit"] = (entry["ctl"] >> 9) & 1
            entry["drive_bits_6_8"] = (entry["ctl"] >> 6) & 7
            entry["egpio_present"] = (entry["ctl"] >> 11) & 1
        out["pins"].append(entry)
        flat.append(("%s.ctl_addr" % label, ctl_addr))
        flat.append(("%s.pin" % label, cells[at + 2]))
        flat.append(("%s.CTL" % label, cells[at + 3]))
        flat.append(("%s.IO" % label, cells[at + 4]))
        at += 5
    for key in ("vote", "halt", "rcg"):
        out["gcc"][key] = {"addr": (cells[at] << 32) | cells[at + 1], "value": cells[at + 2]}
        flat.append(("%s.addr" % key, (cells[at] << 32) | cells[at + 1]))
        flat.append(("%s.value" % key, cells[at + 2]))
        at += 3
    votes = out["gcc"]["vote"]["value"]
    out["gcc"]["vote_bits"] = {"wrap4_core": bool(votes & (1 << 24)),
                               "wrap4_core_2x": bool(votes & (1 << 25)),
                               "wrap4_se0": bool(votes & (1 << 26))}
    return out


# --- 层6a: poke-and-restore 的结果（kshim,nvt-mux-v1）-------------------
# version, refused, mismatches, unrestored, then per lane (6 cells):
# ctl_addr HI/LO, pin, asked, read-back, restored-after-write-back.
MUX_LANES = ["miso", "mosi", "clk", "cs"]


def decode_mux():
    blob = read_property("kshim,nvt-mux-v1")
    if blob is None:
        return None
    if len(blob) < 28 * 4:
        return {"present": False, "reason": "%d bytes, expected 112" % len(blob)}
    cells = struct.unpack(">28I", blob[:112])
    out = {"present": True, "version": cells[0], "refused": cells[1],
           "mismatches": cells[2], "unrestored": cells[3], "lanes": []}
    at = 4
    for index, label in enumerate(MUX_LANES):
        out["lanes"].append({
            "lane": label,
            "ctl_addr": (cells[at] << 32) | cells[at + 1],
            "pin": cells[at + 2], "asked": cells[at + 3],
            "read_back": cells[at + 4], "restored": cells[at + 5],
            "refused": bool(cells[1] & (1 << index)),
            "mismatch": bool(cells[2] & (1 << index)),
            "unrestored": bool(cells[3] & (1 << index)),
        })
        at += 6
    return out


# --- 层6b: 时钟认领与释放（kshim,se-clk-v1）--------------------------
# Cell order mirrors kshim_se_clock_export() in src/dt/tb323fu_se_clock.c:
#   version, flags, bit, polls,
#   vote_addr HI/LO, vote before/asked/read-back,
#   halt_addr HI/LO, halt at-enable/seen(OR of every read)/after-restore,
#   rcg before, rcg after.
SE_CLK_FLAGS = ["already_on", "enabled_ack", "ack_cleared", "restored_ok",
                "vote_mismatch", "bad_addr", "already_running"]


NO_POLL = 0xFFFFFFFF


def decode_se_clock():
    """层6b's clock probe record. v2 appends the answer bit, the two poll counts
    and the rcg read taken while the branch was up; v1 (16 cells) watched the
    wrong bit, so its `enabled_ack` is reported as such rather than trusted."""
    for prop, cells_n in (("kshim,se-clk-v2", 20), ("kshim,se-clk-v1", 16)):
        blob = read_property(prop)
        if blob is None:
            continue
        if len(blob) < cells_n * 4:
            return {"present": False,
                    "reason": "%s is %d bytes, expected %d" %
                              (prop, len(blob), cells_n * 4)}
        c = struct.unpack(">%dI" % cells_n, blob[:cells_n * 4])
        out = {"present": True, "record": prop, "version": c[0], "flags": c[1],
               "flag_names": [n for i, n in enumerate(SE_CLK_FLAGS) if c[1] & (1 << i)],
               "bit": c[2], "polls": c[3],
               "vote_addr": (c[4] << 32) | c[5],
               "vote_before": c[6], "vote_asked": c[7], "vote_after": c[8],
               "halt_addr": (c[9] << 32) | c[10],
               "halt_at_enable": c[11], "halt_seen": c[12],
               "halt_after_restore": c[13],
               "rcg_before": c[14], "rcg_after": c[15],
               "status_bit": (c[16] if cells_n == 20 else c[2]),
               "polls_at_ack": (c[17] if cells_n == 20 else NO_POLL),
               "polls_at_release": (c[18] if cells_n == 20 else NO_POLL),
               "rcg_at_ack": (c[19] if cells_n == 20 else NO_POLL),
               "mask": (1 << c[2]) if c[2] < 32 else 0,
               "status_mask": (1 << c[16]) if cells_n == 20 and c[16] < 32 else 0x80000000}
        for key, bit in (("already_on", 1), ("enabled_ack", 2), ("ack_cleared", 4),
                         ("restored_ok", 8), ("vote_mismatch", 16), ("bad_addr", 32),
                         ("already_running", 64)):
            out[key] = bool(c[1] & bit)
        return out
    return None


# --- 层6c: 引擎自己的格子（kshim,se-obs-v1）---------------------------
# version, flags, se_base HI/LO, polls_at_ack, polls_at_release, halt_at_read,
# reads, then `reads` (offset, value) pairs. Names mirror SeObs[] in
# src/dt/tb323fu_se_observe.c, which mirrors upstream
# include/linux/soc/qcom/geni-se.h + drivers/spi/spi-geni-qcom.c.
SE_OBS_NAMES = {
    0x0010: "gen_cfg", 0x0040: "status", 0x0060: "clk_ro", 0x0064: "ifdis_ro",
    0x0068: "fw_rev", 0x0224: "spi_cpha", 0x0230: "spi_cpol", 0x0258: "dma_mode",
    0x0268: "spi_wlen", 0x0604: "m_cmd", 0x0610: "m_irq", 0x0634: "s_cmd",
    0x0640: "s_irq", 0x0800: "tx_fifo", 0x0804: "rx_fifo",
    # 层6e: the interface-control cells (upstream qcom-geni-se.c). These live in
    # the SE window: the device tree gives the SE 0x4000 bytes but its wrapper
    # only 0x2000, which cannot hold 0x2000+.
    0x1000: "m_fw_rev", 0x2000: "clk_ctrl", 0x2004: "dma_if_en",
    0x2008: "fifo_if_dis",
}
SE_OBS_FLAGS = ["clock_claimed_by_us", "branch_running_at_read", "no_reads", "bad_se"]
# GENI_FW_REVISION_RO bits 15:8 = the protocol this SE's microcode is loaded
# for. Values are upstream include/linux/soc/qcom/geni-se.h `enum
# geni_se_protocol_type`, and CrDK's QUPV3_SE_TYPE agrees with them exactly.
SE_PROTOCOLS = {0: "none", 1: "SPI", 2: "UART", 3: "I2C", 4: "I3C",
                5: "SPI_SLAVE", 255: "unconfigured (an SE image would have to be loaded)"}


def decode_se_obs():
    for prop in ("kshim,se-obs-v2", "kshim,se-obs-v1"):
        blob = read_property(prop)
        if blob is not None:
            break
    if blob is None:
        return None
    if len(blob) < 8 * 4:
        return {"present": False, "reason": "%d bytes, expected >= 32" % len(blob)}
    head = struct.unpack(">8I", blob[:32])
    count = head[7]
    need = (8 + 2 * count) * 4
    if len(blob) < need:
        return {"present": False,
                "reason": "%d bytes for %d entries, expected %d" % (len(blob), count, need)}
    cells = struct.unpack(">%dI" % (8 + 2 * count), blob[:need])
    entries = [{"offset": cells[8 + 2 * i], "value": cells[9 + 2 * i],
                "name": SE_OBS_NAMES.get(cells[8 + 2 * i], "?")} for i in range(count)]
    return {"present": True, "record": prop, "version": head[0], "flags": head[1],
            "flag_names": [n for i, n in enumerate(SE_OBS_FLAGS) if head[1] & (1 << i)],
            "se_base": (head[2] << 32) | head[3],
            "polls_at_ack": head[4], "polls_at_release": head[5],
            "halt_at_read": head[6], "reads": count, "entries": entries,
            "by_offset": dict((e["offset"], e["value"]) for e in entries)}


# --- 层6d: 借了模式位又还回去（kshim,se-mode-v1）----------------------
# version, flags, se_base HI/LO, 0x258 before/asked/read-back/restored,
# 0x64 before/while/after, polls_at_ack.  Names mirror the flags in
# src/include/tb323fu_se_mode.h.
SE_MODE_FLAGS = ["attempted", "refused", "clock_claimed", "branch_running",
                 "readback_match", "restored_match", "fifo_cleared", "fifo_restored",
                 "ctl_attempted", "ctl_skipped", "ctl_readback_match",
                 "ctl_restored_match", "ctl_moved", "ctl_fifo_open"]


def decode_se_mode():
    """层6d/6f's borrow-and-return record. v1 (12 cells) is the 0x258 borrow;
    v2 (18 cells) appends the writable 0x2008 switch and the status cell watched
    around it -- the answer that decides FIFO/PIO versus GPI DMA."""
    for prop, n in (("kshim,se-mode-v2", 18), ("kshim,se-mode-v1", 12)):
        blob = read_property(prop)
        if blob is not None:
            break
    if blob is None:
        return None
    if len(blob) < n * 4:
        return {"present": False, "reason": "%s is %d bytes, expected %d"
                % (prop, len(blob), n * 4)}
    c = struct.unpack(">%dI" % n, blob[:n * 4])
    out = {"present": True, "version": c[0], "flags": c[1],
           "flag_names": [n for i, n in enumerate(SE_MODE_FLAGS) if c[1] & (1 << i)],
           "se_base": (c[2] << 32) | c[3],
           "dma_before": c[4], "dma_asked": c[5], "dma_readback": c[6],
           "dma_restored": c[7],
           "ifdis_before": c[8], "ifdis_while": c[9], "ifdis_after": c[10],
           "polls_at_ack": c[11],
           "ctl_before": (c[12] if n == 18 else None),
           "ctl_asked": (c[13] if n == 18 else None),
           "ctl_readback": (c[14] if n == 18 else None),
           "ctl_restored": (c[15] if n == 18 else None),
           "ifdis_ctl_while": (c[16] if n == 18 else None),
           "ifdis_ctl_after": (c[17] if n == 18 else None)}
    for key, bit in (("attempted", 1), ("refused", 2), ("clock_claimed", 4),
                     ("branch_running", 8), ("readback_match", 16),
                     ("restored_match", 32), ("fifo_cleared", 64),
                     ("fifo_restored", 128), ("ctl_attempted", 256),
                     ("ctl_skipped", 512), ("ctl_readback_match", 1024),
                     ("ctl_restored_match", 2048), ("ctl_moved", 4096),
                     ("ctl_fifo_open", 8192)):
        out[key] = bool(c[1] & bit)
    return out


# --- 层7/7b: reset 脉冲、int 观察、TLMM 中断锁存格（kshim,gpio-poke-v1/v2）----
# kaanapali 的 PINGROUP()：CTL bit9 = 输出使能（oe_bit），IO bit1 = 输出锁存
# （out_bit），IO bit0 = pad 实际电平（in_bit，板子写的，不是我们写的）。所以
# "格子认了" 与 "线真的动了" 是两件事，这份解码必须分开报。
# 层7b 追加（只读）：INTR_CFG(CTL+8) / INTR_STAT(CTL+0xC)，raw 位 = bit4、status
# 位 = bit0。观测脚（gpio158）之外还读**对照脚**（gpio66 —— 那根线的边沿是我们
# 自己打的、层7 已证 pad 跟着走），用来回答"未使能的 TLMM 到底锁不锁边沿"。
GPIO_FLAGS = ["attempted", "refused", "oe_was_out", "oe_set", "latch_high",
              "latch_low", "latch_release", "pad_high", "pad_low", "pad_release",
              "latch_restored", "ctl_restored", "int_ctl_stable",
              "int_low", "int_high", "int_stat_changed", "int_raw_before",
              "int_raw_after", "rst_stat_changed", "rst_raw_before", "rst_raw_after",
              "int_cfg_untouched", "rst_cfg_untouched", "burst_edge"]
GPIO_FLAG_BITS = {n: (1 << i) for i, n in enumerate(GPIO_FLAGS)}
GPIO_V1_CELLS, GPIO_V2_CELLS = 25, 43


def decode_gpio_poke():
    for name, ncells in (("kshim,gpio-poke-v2", GPIO_V2_CELLS),
                         ("kshim,gpio-poke-v1", GPIO_V1_CELLS)):
        blob = read_property(name)
        if blob is None:
            continue
        if len(blob) < ncells * 4:
            return {"present": False, "reason": "%s is %d bytes, expected %d"
                              % (name, len(blob), ncells * 4)}
        c = struct.unpack(">%dI" % ncells, blob[:ncells * 4])
        out = {"present": True, "record": name, "version": c[0], "flags": c[1],
               "flag_names": [n for i, n in enumerate(GPIO_FLAGS) if c[1] & (1 << i)],
               "reset_pin": c[2],
               "reset_ctl_addr": (c[3] << 32) | c[4],
               "ctl_before": c[5], "ctl_driving": c[6], "ctl_restored": c[7],
               "io_before": c[8],
               "asked_high": c[9], "rb_high": c[10],
               "asked_low": c[11], "rb_low": c[12],
               "asked_release": c[13], "rb_release": c[14], "io_restored": c[15],
               "int_pin": c[16], "int_ctl_addr": (c[17] << 32) | c[18],
               "int_io_at_high": c[19], "int_io_at_low": c[20],
               "int_io_at_release": c[21], "int_io_late": c[22],
               "int_io_after_restore": c[23], "int_ctl_after": c[24]}
        for flag_name, bit in GPIO_FLAG_BITS.items():
            out[flag_name] = bool(c[1] & bit)
        if ncells == GPIO_V2_CELLS:
            out.update({
                "int_intr_cfg_addr": (c[25] << 32) | c[26],
                "int_cfg_before": c[27], "int_cfg_after": c[28],
                "int_intr_stat_addr": (c[29] << 32) | c[30],
                "int_stat_before": c[31], "int_stat_at_release": c[32],
                "int_stat_after_window": c[33], "int_stat_after_restore": c[34],
                "rst_cfg_before": c[35], "rst_cfg_after": c[36],
                "rst_stat_before": c[37], "rst_stat_after_window": c[38],
                "burst_samples": c[39], "burst_low": c[40], "burst_high": c[41],
                "burst_transitions": c[42], "is_v2": True})
        else:
            out["is_v2"] = False
        return out
    return None


# --- 层8(R2a): SE 的 FIFO 通道 + 回环 + 逐格交还（kshim,se-bus-v1）-----------
# 35 个头格 + 27 组（偏移/本 boot 值/交还后值）+ 6 组 scratch。CrDK 的结果码是
# 负的 errno 形式，这里翻回名字，判决要看码而不是只看"有没有报错"。
SE_BUS_FLAGS = ["attempted", "refused", "clock_claimed", "lock_was_closed",
                "lock_opened", "if_disable_open", "lock_restored", "no_timer",
                "init_ok", "xfer_ok", "echo_ok", "loopback_on", "loopback_back",
                "force_restored", "all_match", "clock_restored"]
SE_BUS_FLAG_BITS = {n: (1 << i) for i, n in enumerate(SE_BUS_FLAGS)}
SE_BUS_RESULT = {0: "ok", -5: "IO", -11: "AGAIN", -16: "BUSY", -22: "INVALID",
                 -95: "UNSUPPORTED", -110: "TIMEOUT", -121: "NACK"}
SE_BUS_HEADER, SE_BUS_MATCH, SE_BUS_SCRATCH = 38, 27, 6
SE_BUS_CELLS = SE_BUS_HEADER + SE_BUS_MATCH * 3 + SE_BUS_SCRATCH * 3


def _s32(value):
    return value - (1 << 32) if value & 0x80000000 else value


def decode_se_bus():
    blob = read_property("kshim,se-bus-v1")
    if blob is None:
        return None
    if len(blob) < SE_BUS_CELLS * 4:
        return {"present": False, "reason": "%d bytes, expected %d"
                          % (len(blob), SE_BUS_CELLS * 4)}
    c = struct.unpack(">%dI" % SE_BUS_CELLS, blob[:SE_BUS_CELLS * 4])
    out = {"present": True, "version": c[0], "flags": c[1],
           "flag_names": [n for i, n in enumerate(SE_BUS_FLAGS) if c[1] & (1 << i)],
           "se_base": (c[2] << 32) | c[3], "se_size": (c[4] << 32) | c[5],
           "init_result": SE_BUS_RESULT.get(_s32(c[6]), str(_s32(c[6]))),
           "xfer_result": SE_BUS_RESULT.get(_s32(c[7]), str(_s32(c[7]))),
           "match_count": c[8], "mismatch_count": c[9],
           "mismatch_offset": c[10], "mismatch_expected": c[11],
           "mismatch_found": c[12],
           "if_dis_before": c[13], "if_dis_open": c[14], "if_dis_after": c[15],
           "lock_before": c[16], "lock_cleared": c[17], "lock_after": c[18],
           "lb_found": c[19], "lb_asked": c[20], "lb_set": c[21],
           "lb_after": c[22], "force_before": c[23], "force_after": c[24],
           "ser_clk_before": c[25], "ser_clk_after": c[26],
           "tx_word": c[27], "rx_word": c[28], "irq_at_done": c[29],
           "clock_polls_ack": c[30], "clock_polls_release": c[31],
           "vote_before": c[32], "vote_asked": c[33], "halt_at_enable": c[34],
           "halt_after_release": c[35], "rcg_before": c[36], "rcg_after": c[37]}
    pairs = []
    for i in range(SE_BUS_MATCH):
        pairs.append((c[SE_BUS_HEADER + i],
                      c[SE_BUS_HEADER + SE_BUS_MATCH + i],
                      c[SE_BUS_HEADER + 2 * SE_BUS_MATCH + i]))
    scratch = []
    base = SE_BUS_HEADER + 3 * SE_BUS_MATCH
    for i in range(SE_BUS_SCRATCH):
        scratch.append((c[base + i], c[base + SE_BUS_SCRATCH + i],
                        c[base + 2 * SE_BUS_SCRATCH + i]))
    out["pairs"] = pairs
    out["scratch"] = scratch
    out["dirty_pairs"] = [(o, b, a) for o, b, a in pairs if a != b]
    for name, bit in SE_BUS_FLAG_BITS.items():
        out[name] = bool(c[1] & bit)
    return out


def mmio_diff(pre, post):
    """Which cells the write rounds left changed -- from two independent reads."""
    if not pre or not pre.get("present") or not post or not post.get("present"):
        return None
    if len(pre["flat"]) != len(post["flat"]):
        return None
    return [(name, before, after) for (name, before), (_, after)
            in zip(pre["flat"], post["flat"]) if before != after]


def decode():
    for record_name, layout in RECORDS:
        blob = read_property(record_name)
        if blob is None:
            continue
        # a field width is in bytes (8 == two cells, HI first)
        required = sum(width for _, width in layout)
        if len(blob) < required:
            return {"present": False,
                    "reason": "%s is %d bytes, expected %d" %
                              (record_name, len(blob), required)}
        cells = struct.unpack(">%dI" % (len(blob) // 4), blob)
        out = cells_to_record(cells, layout)
        out["present"] = True
        out["record"] = record_name
        status = out.get("status")
        out["status_name"] = ERRNO_NAMES.get(status, "errno-as-u32 %u" % status if status else "ok")
        for key in ("int_pin", "reset_pin"):
            if out.get(key) == NO_PIN:
                out[key + "_note"] = "the tree does not name this line"
        pins = [out.get("pin%d" % i) for i in range(4)]
        out["pins"] = [p for p in pins[: out.get("pin_count", 0)]]
        clocks = [out.get("clock%d" % i) for i in range(4)]
        out["clock_ids"] = clocks[: out.get("clock_count", 0)]
        strings(out)
        return out
    return {"present": False,
            "reason": "no kshim,nvt-dt-v* in /chosen (the running launcher "
                      "predates the probe, or this boot did not go through the "
                      "Linux handoff)"}


def line(label, value):
    print("  %-18s : %s" % (label, value))


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--json", action="store_true", help="machine-readable output")
    args = ap.parse_args()
    result = decode()
    mmio = decode_mmio()
    mmio_post = decode_mmio("kshim,nvt-mmio-post-v1")
    mux = decode_mux()
    se_clock = decode_se_clock()
    result["mmio"], result["mmio_post"] = mmio, mmio_post
    result["mux"], result["se_clock"] = mux, se_clock
    se_obs = decode_se_obs()
    result["se_obs"] = se_obs
    se_mode = decode_se_mode()
    result["se_mode"] = se_mode
    poke = decode_gpio_poke()
    result["gpio_poke"] = poke
    bus = decode_se_bus()
    result["se_bus"] = bus
    result["left_behind"] = mmio_diff(mmio, mmio_post)
    if args.json:
        print(json.dumps(result, indent=2, ensure_ascii=False))
        return 0 if result["present"] else 1
    if not result["present"]:
        print("nvt probe: absent -- %s" % result["reason"])
        return 1
    print("Novatek controller as the firmware device tree describes it (%s):"
          % result["record"])
    line("record version", result["version"])
    line("parse status", result["status_name"])
    line("serial engine", "%#x + %#x" % (result["se_base"], result["se_size"]))
    line("bus compatible", result.get("bus_compatible", "?"))
    line("chip select", result["chip_select"])
    if "hz_bus" in result:
        line("spi speed", "%u Hz (bus cell %u, child cell %u)"
             % (result["max_hz"], result["hz_bus"], result["hz_child"]))
    else:
        line("spi speed", "%u Hz" % result["max_hz"])
    line("pen support", bool(result["pen_support"]))
    for label, pin, addr, flags in (
            ("interrupt line", result["int_pin"], result["int_addr"], result.get("int_flags")),
            ("reset line", result["reset_pin"], result["reset_addr"], result.get("reset_flags"))):
        text = "gpio %s @ %#x" % ("none" if pin == NO_PIN else pin, addr)
        if flags is not None and pin != NO_PIN:
            text += "  flags %#x" % flags
        line(label, text)
    if "tlmm_base" in result:
        line("TLMM base", "%#x (%u pins) -- the firmware tree's base, not the "
                          "Linux one" % (result["tlmm_base"], result["tlmm_gpio_count"]))
    line("pinctrl pins", result["pins"] or "none")
    if "x_channels" in result:
        line("panel channels", "X=%u Y=%u (IC cfg %u x %u)"
             % (result["x_channels"], result["y_channels"],
                result["ic_x_cfg_size"], result["ic_y_cfg_size"]))
    line("GCC window", "%#x + %#x (recorded, never written)" % (result["gcc_base"], result["gcc_size"]))
    line("clock ids", result["clock_ids"])
    for index, label in sorted((result.get("clock_labels") or {}).items()):
        print("    clock %s -> %s" % (index, label))

    if mmio is None:
        line("MMIO snapshot", "absent (this runtime predates R1c)")
    elif not mmio.get("present", True):
        line("MMIO snapshot", "malformed: %s" % mmio["reason"])
    else:
        print("\nRead-only register snapshot taken by the launcher (R1c), "
              "TLMM bank = firmware base + 0x100000:")
        for entry in mmio["pins"]:
            if not entry["read"]:
                continue
            print("  %-4s gpio%-3s CTL %#010x = %08x   IO %#010x = %08x"
                  % (entry["slot"], entry["pin"], entry["ctl_addr"], entry["ctl"],
                     entry["ctl_addr"] + 4, entry["io"]))
            print("        mux=%d%s out=%d oe=%d drive(6..8)=%d status=%d"
                  % (entry["mux"], " (gpio)" if entry["mux"] == 0 else "",
                     entry["out_bit"], entry["oe_bit"], entry["drive_bits_6_8"],
                     entry["status_bit_0"]))
        print("  GCC vote  %#010x = %08x   bits: core=%s core_2x=%s SE0=%s"
              % (mmio["gcc"]["vote"]["addr"], mmio["gcc"]["vote"]["value"],
                 mmio["gcc"]["vote_bits"]["wrap4_core"],
                 mmio["gcc"]["vote_bits"]["wrap4_core_2x"],
                 mmio["gcc"]["vote_bits"]["wrap4_se0"]))
        print("  GCC halt %#010x = %08x      rcg  %#010x = %08x"
              % (mmio["gcc"]["halt"]["addr"], mmio["gcc"]["halt"]["value"],
                 mmio["gcc"]["rcg"]["addr"], mmio["gcc"]["rcg"]["value"]))
        print("  (nothing above was written; these are loads only)")

    if mux is None:
        line("mux probe", "absent (this runtime predates 层6a)")
    elif not mux.get("present", True):
        line("mux probe", "malformed: %s" % mux["reason"])
    else:
        ok = (mux["refused"] | mux["mismatches"] | mux["unrestored"]) == 0
        print("\nPoke-and-restore on the four serial-engine lanes (层6a): "
              "refused=%02x mismatch=%02x unrestored=%02x -> %s"
              % (mux["refused"], mux["mismatches"], mux["unrestored"],
                 "every lane wrote, verified and put itself back" if ok else
                 "READ THE PER-LANE ROWS BELOW"))
        for lane in mux["lanes"]:
            tag = "refused (not written)" if lane["refused"] else (
                "NOT RESTORED" if lane["unrestored"] else (
                "read-back mismatch" if lane["mismatch"] else "ok"))
            print("  %-4s gpio%-3s CTL %#010x  asked=%08x read-back=%08x restored=%08x  [%s]"
                  % (lane["lane"], lane["pin"], lane["ctl_addr"], lane["asked"],
                     lane["read_back"], lane["restored"], tag))

    if se_clock is None:
        line("clock probe", "absent (this runtime predates 层6b)")
    elif not se_clock.get("present", True):
        line("clock probe", "malformed: %s" % se_clock["reason"])
    else:
        print("\nSerial-engine clock claim and release (%s): vote bit=%u, answer bit=%u "
              "(0 = running), polls=%u/%s ack, %s release, flags=%s"
              % (se_clock["record"], se_clock["bit"], se_clock["status_bit"],
                 se_clock["polls"],
                 str(se_clock["polls_at_ack"]) if se_clock["polls_at_ack"] != NO_POLL else "never",
                 str(se_clock["polls_at_release"]) if se_clock["polls_at_release"] != NO_POLL else "never",
                 ",".join(se_clock["flag_names"]) or "none"))
        print("  GCC vote %#010x  before=%08x asked=%08x read-back=%08x  [%s]"
              % (se_clock["vote_addr"], se_clock["vote_before"], se_clock["vote_asked"],
                 se_clock["vote_after"],
                 "the set took (plain read/write register)"
                 if se_clock["vote_after"] == se_clock["vote_asked"]
                 else "THE VOTE READ-BACK DISAGREES"))
        print("  branch halt %#010x  at-enable=%08x seen=%08x after-restore=%08x  [%s]"
              % (se_clock["halt_addr"], se_clock["halt_at_enable"], se_clock["halt_seen"],
                 se_clock["halt_after_restore"],
                 "watched bit%u: it came up and went back down" % se_clock["status_bit"]
                 if se_clock["enabled_ack"] and se_clock["ack_cleared"] else
                 ("never answered inside the budget; it was still released"
                  if se_clock["ack_cleared"] else "READ THIS: the answer bit is still up")))
        rcg_ack = ("not read (no ack)" if se_clock["rcg_at_ack"] == NO_POLL
                   else "%08x (while the branch was up)" % se_clock["rcg_at_ack"])
        print("  parent rcg %#010x  %08x -> %s -> end %08x  (never written by this round)"
              % (mmio["gcc"]["rcg"]["addr"] if mmio and mmio.get("present") else 0,
                 se_clock["rcg_before"], rcg_ack, se_clock["rcg_after"]))
        print("  left behind: %s" % ("nothing, the vote register reads as it did before"
                                     if se_clock["restored_ok"] else
                                     "THE VOTE REGISTER DID NOT GO BACK"))
        if se_clock["record"] == "kshim,se-clk-v1":
            print("  NOTE: v1 polled its own vote bit (bit%u) in the halt register -- 层6b "
                  "showed that bit never moves there; only a v2 runtime answers with bit31."
                  % se_clock["bit"])

    if se_obs is None:
        line("SE snapshot", "absent (this runtime predates 层6c)")
    elif not se_obs.get("present", True):
        line("SE snapshot", "malformed: %s" % se_obs["reason"])
    else:
        print("\nInside the serial engine, read while it was clocked (层6c): se_base=%#x "
              "flags=%s halt=%08x polls(ack/release)=%s/%s reads=%u"
              % (se_obs["se_base"], ",".join(se_obs["flag_names"]) or "none",
                 se_obs["halt_at_read"],
                 str(se_obs["polls_at_ack"]) if se_obs["polls_at_ack"] != NO_POLL else "never",
                 str(se_obs["polls_at_release"]) if se_obs["polls_at_release"] != NO_POLL else "never",
                 se_obs["reads"]))
        for entry in se_obs["entries"]:
            note = ""
            if entry["offset"] == 0x68:
                proto = (entry["value"] >> 8) & 0xFF
                note = "  protocol=%u (%s), fw=%#x" % (
                    proto, SE_PROTOCOLS.get(proto, "unknown"), entry["value"] & 0xFF)
            elif entry["offset"] == 0x258:
                note = "  %s" % ("DMA mode is ON -- upstream geni_se_io_set_mode() "
                                 "clears this bit before any FIFO/PIO transfer"
                                 if entry["value"] & 1 else "FIFO/PIO mode selected")
            elif entry["offset"] == 0x2008:
                note = "  %s" % ("this is the WRITABLE FIFO-interface switch, and it is "
                                 "holding the FIFOs off" if entry["value"] & 1 else
                                 "FIFO interface enabled here")
            elif entry["offset"] == 0x2004:
                note = "  %s" % ("DMA interface enabled" if entry["value"] & 1 else
                                 "DMA interface off")
            elif entry["offset"] == 0x64:
                note = "  %s" % ("FIFO_IF_DISABLE set -- expected while DMA mode is on"
                                 if entry["value"] & 1 else "FIFO interface enabled")
            elif entry["offset"] in (0x604, 0x634):
                note = "  %s" % ("idle" if entry["value"] == 0 else "COMMAND STILL RUNNING?")
            elif entry["offset"] == 0x804:
                note = "  rx_words=%u" % (entry["value"] & 0x1F)
            elif entry["offset"] in (0x224, 0x230):
                note = "  mode=%s" % ("0" if entry["value"] == 0 else "%#x" % entry["value"])
            print("    +0x%04x %-9s = %08x%s" % (entry["offset"], entry["name"],
                                                 entry["value"], note))

    if se_mode is None:
        line("mode probe", "absent (this runtime predates 层6d)")
    elif not se_mode.get("present", True):
        line("mode probe", "malformed: %s" % se_mode["reason"])
    else:
        print("\nBorrowed the engine's DMA-mode bit and gave it back (层6d): flags=%s "
              "polls_at_ack=%s" % (",".join(se_mode["flag_names"]) or "none",
                                   str(se_mode["polls_at_ack"])
                                   if se_mode["polls_at_ack"] != NO_POLL else "never"))
        print("  SE+0x258 DMA_MODE_EN  before=%08x asked=%08x read-back=%08x restored=%08x  [%s]"
              % (se_mode["dma_before"], se_mode["dma_asked"], se_mode["dma_readback"],
                 se_mode["dma_restored"],
                 "writable, and back where it started"
                 if se_mode["readback_match"] and se_mode["restored_match"] else
                 "READ THIS: the mode bit did not take or did not come back"))
        print("  SE+0x064 IF_DISABLE   before=%08x while=%08x after=%08x  [%s]"
              % (se_mode["ifdis_before"], se_mode["ifdis_while"], se_mode["ifdis_after"],
                 "FIFO interface follows the mode bit -- PIO path is open"
                 if se_mode["fifo_cleared"] else
                 "FIFO interface stayed disabled -- PIO is NOT available without "
                 "another trick; plan for the vendor GPI DMA path instead"))
        if se_mode["ctl_before"] is None:
            line("0x2008 switch", "not exercised (a v1 record: only 0x258 was borrowed)")
        else:
            print("  SE+0x2008 FIFO_IF_DISABLE(writable) before=%08x asked=%08x "
                  "read-back=%08x restored=%08x  [%s]"
                  % (se_mode["ctl_before"], se_mode["ctl_asked"], se_mode["ctl_readback"],
                     se_mode["ctl_restored"],
                     "writable, and back where it started"
                     if se_mode["ctl_readback_match"] and se_mode["ctl_restored_match"]
                     else ("skipped (already open, or no basis cell)" if se_mode["ctl_skipped"]
                           else ("cell moved since this boot read it: left alone"
                                 if se_mode["ctl_moved"] else "READ THIS: not restored"))))
            print("  SE+0x064 status while the switch was open = %08x, after = %08x  [%s]"
                  % (se_mode["ifdis_ctl_while"], se_mode["ifdis_ctl_after"],
                     "the read-only status FOLLOWS the writable switch"
                     if se_mode["ctl_fifo_open"] else
                     "the status stayed disabled even with the switch cleared"))
        print("  verdict: %s" % (
            "FIFO/PIO is reachable: clear SE+0x2008 bit0 to drive the engine through "
            "the FIFOs, and put it back before handoff"
            if se_mode["ctl_fifo_open"] else
            ("FIFO is still not reachable this way -- plan for the vendor GPI DMA path"
             if se_mode["ctl_attempted"] or se_mode["ctl_skipped"]
             else "see the rows above")))

    if poke is None:
        line("reset pulse", "absent (this runtime predates 层7)")
    elif not poke.get("present", True):
        line("reset pulse", "malformed: %s" % poke["reason"])
    elif not poke["attempted"]:
        line("reset pulse", "refused, not a single write "
                            "(flags=%s)" % (",".join(poke["flag_names"]) or "none"))
    else:
        print("\nReset pulse: latch bit 1 + driver (CTL bit 9), pad level in bit 0 "
              "(层7): flags=%s" % (",".join(poke["flag_names"]) or "none"))

        def cell(value):
            return "%08x [latch=%d pad=%d]" % (value, (value >> 1) & 1, value & 1)

        print("  gpio%-3s CTL %#010x: found=%08x driving=%08x back=%08x (%s)"
              % (poke["reset_pin"], poke["reset_ctl_addr"], poke["ctl_before"],
                 poke["ctl_driving"], poke["ctl_restored"],
                 "CTL 还干净" if poke["ctl_restored"] else "★CTL 没还回去"))
        print("  gpio%-3s IO  %#010x found=%s" % (poke["reset_pin"],
                                                 poke["reset_ctl_addr"] + 4,
                                                 cell(poke["io_before"])))
        for tag, asked, rb, ok in (("released ", poke["asked_high"], poke["rb_high"],
                                   poke["latch_high"]),
                                  ("asserted ", poke["asked_low"], poke["rb_low"],
                                   poke["latch_low"]),
                                  ("release  ", poke["asked_release"], poke["rb_release"],
                                   poke["latch_release"])):
            print("      %s ask latch=%d -> %s  [%s]"
                  % (tag, (asked >> 1) & 1, cell(rb),
                     "锁存认了" if ok else "★锁存没跟上"))
        print("      handed back %s  [latch %s; bit0 是板子给的电平，不归我们还]"
              % (cell(poke["io_restored"]),
                 "已还原" if poke["latch_restored"] else "★未还原"))
        print("  gpio%-3s IO  %#010x pad levels: at_released=%d at_asserted=%d "
              "at_release=%d +50ms=%d after_restore=%d"
              % (poke["int_pin"], poke["int_ctl_addr"] + 4,
                 poke["int_io_at_high"] & 1, poke["int_io_at_low"] & 1,
                 poke["int_io_at_release"] & 1, poke["int_io_late"] & 1,
                 poke["int_io_after_restore"] & 1))

        if poke["oe_set"] and poke["latch_high"] and poke["latch_low"] and poke["latch_release"]:
            if poke["pad_high"] and poke["pad_low"] and poke["pad_release"]:
                verdict = ("★reset 线真的动了：驱动一开 pad 就跟着锁存走"
                           "（R2 可以按这条脉冲排时序）")
            else:
                verdict = ("格子认了但 pad 没跟着走（pad_high=%d pad_low=%d pad_release=%d）"
                           "⇒ 板子把这根线按得比我们的驱动更死，R2 得先解决驱动能力/外部状态"
                           % (poke["pad_high"], poke["pad_low"], poke["pad_release"]))
        elif not poke["oe_set"]:
            verdict = "★CTL bit9（输出使能）写不进去 ⇒ 这个阶段还不能把脚变成输出"
        else:
            verdict = "输出使能开了但锁存不完全跟（见上面三行）"
        line("verdict", verdict)
        if poke["int_low"] and poke["int_high"]:
            line("int line", "★脉冲期间动过（至少一个采样与其余不同）⇒ 面板有反应可看")
        else:
            line("int line", "整段只读到一个电平 ⇒ 别指望 reset 释放会有中断，"
                             "R2/R4 要按轮询排")
        line("handed back", "CTL %s；IO 锁存 %s；int CTL %s"
             % ("ok" if poke["ctl_restored"] else "★FAIL",
                "ok" if poke["latch_restored"] else "★FAIL",
                "unchanged" if poke["int_ctl_stable"] else "★CHANGED"))
        if not poke["is_v2"]:
            line("intr latch", "absent（这份 runtime 是层7 v1，没有 TLMM 中断格）")
        else:
            print("  burst on gpio%-3s: n=%u low=%u high=%u edges=%u"
                  % (poke["int_pin"], poke["burst_samples"], poke["burst_low"],
                     poke["burst_high"], poke["burst_transitions"]))
            print("  gpio%-3s INTR_CFG %#010x: before=%08x after=%08x (%s)"
                  % (poke["int_pin"], poke["int_intr_cfg_addr"], poke["int_cfg_before"],
                     poke["int_cfg_after"],
                     "没动过" if poke["int_cfg_untouched"] else "★动了"))
            print("  gpio%-3s INTR_STAT %#010x: before=%08x at_release=%08x "
                  "after_window=%08x after_restore=%08x  [raw %s→%s]"
                  % (poke["int_pin"], poke["int_intr_stat_addr"], poke["int_stat_before"],
                     poke["int_stat_at_release"], poke["int_stat_after_window"],
                     poke["int_stat_after_restore"],
                     "set" if poke["int_raw_before"] else "clear",
                     "set" if poke["int_raw_after"] else "clear"))
            print("  对照 gpio%-3s INTR_STAT %#010x: before=%08x after=%08x "
                  "[raw %s→%s]（这根线的边沿是我们自己打的）"
                  % (poke["reset_pin"], poke["reset_ctl_addr"] + 0xC,
                     poke["rst_stat_before"], poke["rst_stat_after_window"],
                     "set" if poke["rst_raw_before"] else "clear",
                     "set" if poke["rst_raw_after"] else "clear"))
            if poke["int_raw_after"] or poke["burst_transitions"]:
                latch = ("★面板在复位之后用 int 回过话：raw 锁存%s、burst 边沿 %u 次 "
                         "⇒ R4 可以靠**读 INTR_STAT** 抓边沿，不必一路轮询"
                         % ("置位" if poke["int_raw_after"] else "没置",
                            poke["burst_transitions"]))
            elif poke["rst_stat_changed"] or poke["rst_raw_after"]:
                latch = ("对照脚亮了（我们自己打的边沿被 TLMM 锁住了）而观测脚没亮 "
                         "⇒ 未使能的 TLMM **能**锁边沿，所以 gpio%d 整段没动是真的没动 "
                         "⇒ R4 按轮询排" % poke["int_pin"])
            else:
                latch = ("两个脚的 raw 都没亮 ⇒ 分不清「TLMM 未使能不锁存」与「面板真没动」"
                         "⇒ 要么下一轮使能 INTR_CFG（写+还）再测，要么直接按轮询排")
            line("intr latch", latch)

    if bus is None:
        line("se fifo loopback", "absent (this runtime predates 层8)")
    elif not bus.get("present", True):
        line("se fifo loopback", "malformed: %s" % bus["reason"])
    else:
        print("\nSerial engine run through the FIFO path, in loopback (层8/R2a): "
              "flags=%s" % (",".join(bus["flag_names"]) or "none"))
        print("  SE window %#x + %#x" % (bus["se_base"], bus["se_size"]))
        print("  锁 SE+0x2008: %08x -> %08x -> %08x (%s)"
              % (bus["lock_before"], bus["lock_cleared"], bus["lock_after"],
                 "已还" if bus["lock_restored"] else "★没还"))
        print("  状态 SE+0x64: %08x -> %08x -> %08x (跟着开=%s)"
              % (bus["if_dis_before"], bus["if_dis_open"], bus["if_dis_after"],
                 "是" if bus["if_disable_open"] else "否"))
        print("  回环 SE+0x22c: found=%08x 要求=%08x 读到=%08x 交还=%08x (%s)"
              % (bus["lb_found"], bus["lb_asked"], bus["lb_set"],
                 bus["lb_after"],
                 "已回到找到的值" if bus["loopback_back"] else "★没回到找到的值"))
        print("  init=%s xfer=%s   tx=%08x rx=%08x echo=%s   M_IRQ(交还后)=%08x"
              % (bus["init_result"], bus["xfer_result"], bus["tx_word"],
                 bus["rx_word"], bus["echo_ok"], bus["irq_at_done"]))
        print("  SER_M_CLK(0x48) %08x -> %08x ; FORCE_DEFAULT(0x20) %08x -> %08x (%s)"
              % (bus["ser_clk_before"], bus["ser_clk_after"], bus["force_before"],
                 bus["force_after"], "已还" if bus["force_restored"] else "★没还"))
        print("  时钟: polls ack=%s release=%s ; vote %08x -> %08x (还=%s)"
              " ; halt %08x -> %08x ; rcg %08x -> %08x"
              % (bus["clock_polls_ack"], bus["clock_polls_release"],
                 bus["vote_before"], bus["vote_asked"],
                 "已还" if bus["clock_restored"] else "★没还",
                 bus["halt_at_enable"], bus["halt_after_release"],
                 bus["rcg_before"], bus["rcg_after"]))
        print("  交还核对: 查 %d 格，%d 格与写前不同"
              % (bus["match_count"], bus["mismatch_count"]))
        for offset, before, after in bus["dirty_pairs"]:
            print("      ★SE+%#05x: 本 boot %08x → 交还后 %08x" % (offset, before, after))
        if bus["mismatch_count"] and not bus["dirty_pairs"]:
            print("      ★SE+%#05x: 期望 %08x → 读到 %08x（记录里的第一处）"
                  % (bus["mismatch_offset"], bus["mismatch_expected"],
                     bus["mismatch_found"]))
        print("  scratch（命令留下的正常残渣，不参与判定）: %s"
              % ", ".join("SE+%#05x %08x→%08x" % t for t in bus["scratch"]))

        if not bus["attempted"]:
            verdict = ("没动手（先决条件没过：%s）"
                       % (",".join(bus["flag_names"]) or "无本 boot 读数/窗口不符"))
        elif not bus["clock_claimed"]:
            verdict = ("时钟不是我们投的（这台引擎已被别人点亮或投票位已置）⇒ SE 里一格都没写")
        elif not bus["if_disable_open"]:
            verdict = ("0x2008 写开了但只读 +0x64 不认 ⇒ 按纪律不进引擎（CrGeniInit 会拒绝）"
                       "；格子仍然交还了" if bus["lock_restored"] else
                       "0x2008 写开了但只读 +0x64 不认 ⇒ 按纪律不进引擎")
        elif bus["no_timer"]:
            verdict = "没有可用的 now_us ⇒ 不给 CrDK 计时 ⇒ 不发传输（否则会盲自旋）"
        elif bus["init_result"] != "ok":
            hint = {"UNSUPPORTED": "CrGeniInit 的门槛没过（协议号/接口开关/FIFO 深度任一不对）",
                    "BUSY": "命令引擎当时是活的 ⇒ 别人在用",
                    "INVALID": "配置本身不合法"}.get(bus["init_result"], "")
            verdict = "CrGeniInit 拒绝：%s %s" % (bus["init_result"], hint)
        elif bus["xfer_result"] != "ok":
            verdict = ("命令发出去了但没走完：%s ⇒ 看上面 scratch 的 M_IRQ_STATUS/M_CMD0 "
                       "判断是卡在哪一步" % bus["xfer_result"])
        elif not bus["echo_ok"]:
            verdict = ("★命令走完了（xfer=ok）但回环字节没回来 ⇒ 回环位/打包可疑；"
                       "**引擎能应答 FIFO 命令**这一条已经成立")
        else:
            verdict = ("★这台引擎能被 FIFO 驱动走完一条 SPI 命令，4 字节原样回来 ⇒ "
                       "R2b 可以发真命令（NOP/FWINFO）")
        line("verdict", verdict)
        line("handback", "★有格子没还回去" if bus["dirty_pairs"] else
                        "%d 格全部与写前相同（含 CrDK 不保存的 FORCE_DEFAULT）"
                        % bus["match_count"])

    if mmio_post is None:
        line("post re-read", "absent (this runtime predates 层6b)")
    elif not mmio_post.get("present", True):
        line("post re-read", "malformed: %s" % mmio_post["reason"])
    else:
        changed = mmio_diff(mmio, mmio_post)
        if changed is None:
            line("post re-read", "cannot compare (the pre-write snapshot is absent)")
        elif not changed:
            line("post re-read", "every snapshot cell reads exactly as it did before "
                                 "the write rounds ran")
        else:
            print("\nPost-write re-read found %d cell(s) that changed and stayed changed:"
                  % len(changed))
            for name, before, after in changed:
                print("  %-16s %#010x -> %#010x" % (name, before, after))
    return 0


if __name__ == "__main__":
    sys.exit(main())
