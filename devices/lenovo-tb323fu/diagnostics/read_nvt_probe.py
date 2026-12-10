#!/usr/bin/env python3
"""Decode the launcher's round-one Novatek report from the live device tree.

Why this exists: on TB323FU the kShimC launcher has no readable console
(printf goes to a PL011 UART that is not brought out, pstore is empty, and its
reserved regions are no-map while CONFIG_STRICT_DEVMEM=y blocks /dev/mem). The
one channel that is provably readable from the payload OS is
/proc/device-tree/chosen/, which the launcher already uses for kshim,boot-timing-ms
and friends. R1a-obs publishes the Novatek facts there as kshim,nvt-dt-v1.

The record layout is frozen in src/include/touch_nvt.h (KSHIM_NVT_DT_*). Keep
this table in sync with that enum; appending fields is fine, reordering is not.
"""

import argparse
import json
import os
import struct
import sys

CHOSEN = "/proc/device-tree/chosen"

FIELDS = [
    "version", "status",
    "se_base", "se_size",          # GENI serial engine window
    "gcc_base", "gcc_size",        # recorded only; R1 never writes GCC
    "chip_select", "max_hz", "pen_support",
    "int_pin", "int_addr",
    "reset_pin", "reset_addr",
    "pin_count", "pin0", "pin1", "pin2", "pin3",
    "clock_count", "clock0", "clock1", "clock2", "clock3",
]
WIDTHS = [4, 4, 8, 8, 8, 8, 4, 4, 4, 4, 8, 4, 8, 4, 4, 4, 4, 4, 4, 4, 4, 4]
NO_PIN = 0xFFFFFFFF

# errno values the launcher may publish as u32 two's complement
ERRNO_NAMES = {
    0: "ok",
    (1 << 32) - 19: "ENODEV (no novatek,NVT-ts-spi node)",
    (1 << 32) - 2: "ENODATA (this build never probed: R1a-obs absent)",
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


def decode():
    blob = read_property("kshim,nvt-dt-v1")
    if blob is None:
        return {"present": False, "reason": "no kshim,nvt-dt-v1 in /chosen "
                "(the running launcher predates R1a-obs, or this boot did not "
                "go through the Linux handoff)"}
    if len(blob) < 4 * 23:
        return {"present": False, "reason": "record too short: %d bytes" % len(blob)}
    cells = struct.unpack(">%dI" % (len(blob) // 4), blob)
    out, index = {"present": True}, 0
    for name, width in zip(FIELDS, WIDTHS):
        if index + width // 4 > len(cells):
            break
        if width == 8:
            value = (cells[index] << 32) | cells[index + 1]
            index += 2
        else:
            value = cells[index]
            index += 1
        out[name] = value
    status = out.get("status")
    out["status_name"] = ERRNO_NAMES.get(status, "errno-as-u32 %u" % status if status else "ok")
    for key in ("int_pin", "reset_pin"):
        if out.get(key) == NO_PIN:
            out[key + "_note"] = "the tree does not name this line"
    pins = [out.get("pin%d" % i) for i in range(4)]
    out["pins"] = [p for p in pins[: out.get("pin_count", 0)]]
    clocks = [out.get("clock%d" % i) for i in range(4)]
    out["clock_ids"] = clocks[: out.get("clock_count", 0)]
    for name in sorted(os.listdir(CHOSEN)) if os.path.isdir(CHOSEN) else []:
        if name.startswith("kshim,nvt-dt-clock-"):
            raw = read_property(name)
            if raw:
                out.setdefault("clock_labels", {})[name.rsplit("-", 1)[1]] = \
                    raw.split(b"\0")[0].decode("utf-8", "replace")
        if name == "kshim,nvt-dt-bus":
            raw = read_property(name)
            if raw:
                out["bus_compatible"] = raw.split(b"\0")[0].decode("utf-8", "replace")
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--json", action="store_true", help="machine-readable output")
    args = ap.parse_args()
    result = decode()
    if args.json:
        print(json.dumps(result, indent=2, ensure_ascii=False))
        return 0 if result["present"] else 1
    if not result["present"]:
        print("nvt probe: absent -- %s" % result["reason"])
        return 1
    print("Novatek controller as the firmware device tree describes it (launcher R1a-obs):")
    print("  record version   : %d" % result["version"])
    print("  parse status     : %s" % result["status_name"])
    print("  serial engine    : %#x + %#x" % (result["se_base"], result["se_size"]))
    print("  bus compatible   : %s" % result.get("bus_compatible", "?"))
    print("  chip select      : %u    spi-max-frequency: %u Hz" % (result["chip_select"], result["max_hz"]))
    print("  pen support      : %s" % bool(result["pen_support"]))
    print("  interrupt line   : gpio %s @ %#x" % (
        "none" if result["int_pin"] == NO_PIN else result["int_pin"], result["int_addr"]))
    print("  reset line       : gpio %s @ %#x" % (
        "none" if result["reset_pin"] == NO_PIN else result["reset_pin"], result["reset_addr"]))
    print("  pinctrl pins     : %s" % (result["pins"] or "none"))
    print("  GCC window       : %#x + %#x (recorded, never written)" % (result["gcc_base"], result["gcc_size"]))
    print("  clock ids        : %s" % result["clock_ids"])
    for index, label in sorted((result.get("clock_labels") or {}).items()):
        print("    clock %s -> %s" % (index, label))
    return 0


if __name__ == "__main__":
    sys.exit(main())
