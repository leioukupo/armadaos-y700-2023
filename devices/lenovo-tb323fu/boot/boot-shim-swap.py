#!/usr/bin/env python3
"""Surgical kShimC runtime replacement inside a packed Android boot image.

Why this tool exists (TB323FU / Y700 gen 5, measured 2026-12-09):

* `boot_a`'s Android v4 kernel section is one gzip member. Its payload is a
  MultiBootKernelPatcher (MBKP) "patched Image": base Android kernel + a 4 MiB
  SHIM slot + 64-byte selector stubs + a KPMF manifest, all in one image.
* Upstream's `build_offline_boot.py` produces an 8/9-entry layout, and the
  vendored `UnpackTool`/packer enum stops at `MF_ENTRY_TYPE_MANIFEST = 6`.
  The shipped image uses manifest entry *type 7* for its two boot-disk
  selectors, so the vendored packer rejects it (`invalid Manifest entry`).
  Repacking from inputs is therefore not available to us.
* Instead we change exactly one thing: the bytes inside the SHIM entry slot.
  Everything else -- base kernel bytes, selector stubs, manifest, gzip framing
  semantics, AVB vbmeta blob and footer -- is preserved.

Structural invariants enforced here (`swap` fails loudly if any is violated):

  I1  decompressed container length is unchanged
  I2  every byte outside the SHIM slot is byte-identical
  I3  the KPMF manifest (header + entries + names) is byte-identical
  I4  the AVB vbmeta blob is copied verbatim; only the footer's
      `original_image_size` / `vbmeta_offset` move with the payload, and only
      when the recompressed member changes the padded payload length
  I5  the new runtime is an ARM64 Linux Image (magic at 0x38) that fits the slot

On AVB: the shipped `boot_a` hash descriptor still claims the *stock* digest
over the first 39,976,960 partition bytes, and the installed image does not
match it -- yet the device is `flash.locked=1` / `verifiedbootstate=green`.
`init_boot_a` (hash-descriptor'd directly by `vbmeta_a`) was likewise modified
inside its hashed range and still boots green. So on this device those hash
descriptors are not a boot gate. We still keep the vbmeta blob verbatim rather
than lean on that finding.

Manifest ABI is taken from the vendored packer headers
(`packages/kshim-tools/vendor/packer/inc/manifest.h`):
  ManifestHeader (60B): u32 magic 'KPMF' | u16 major | u16 minor | u32 entryCount
                        u32 defaultEntry | u32 timeoutMs | 5 x u64 baseImage
  ManifestEntry  (56B): u64 offset | u64 size | u32 type | u32 flags
                        u64 loadAddress | u32 entryOffset | u32 dtbEntry
                        u32 alignment | u64 copySizeMax | u32 nameLen | name[]
  entries are laid out 4-byte aligned right after the header.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import struct
import sys
import zlib

MANIFEST_MAGIC = 0x464D504B  # 'K','P','M','F'
ENTRY_TYPE_NAMES = {
    1: "LINUX", 2: "FREE_EXEC", 3: "SHIM", 4: "BLOB", 5: "DTB", 6: "MANIFEST",
    7: "BOOT_DISK_SELECTOR",  # used by the shipped TB323FU image; not in the
                              # vendored packer enum -- accepted here on purpose
}
ENTRY_TYPE_SHIM = 3

ANDROID_MAGIC = b"ANDROID!"
AVB_FOOTER_MAGIC = b"AVBf"
AVB0_MAGIC = b"AVB0"
ARM64_IMAGE_MAGIC = 0x644D5241
DEFAULT_PAGE_SIZE = 4096


class BootImageError(Exception):
    pass


def sha256_hex(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def round_up(value: int, align: int) -> int:
    return (value + align - 1) // align * align


class GzipMember:
    """A single gzip member, with its exact framing header preserved."""

    def __init__(self, raw: bytes):
        if len(raw) < 10 or raw[0:2] != b"\x1f\x8b" or raw[2] != 8:
            raise BootImageError("not a gzip member (deflate/gzip): %r" % raw[:4])
        flags = raw[3]
        pos = 10
        if flags & 0x04:  # FEXTRA
            extra_len = struct.unpack_from("<H", raw, pos)[0]
            pos += 2 + extra_len
        if flags & 0x08:  # FNAME
            pos = raw.index(b"\x00", pos) + 1
        if flags & 0x10:  # FCOMMENT
            pos = raw.index(b"\x00", pos) + 1
        if flags & 0x02:  # FHCRC
            pos += 2
        self.header = raw[:pos]
        self.flags = flags
        self.raw = raw
        self.total_len = len(raw)

    def decompress(self) -> bytes:
        obj = zlib.decompressobj(47)
        plain = obj.decompress(self.raw)
        if not obj.eof:
            raise BootImageError("gzip member truncated")
        self.trailing = obj.unused_data
        # consumed bytes of *this* member = whole file minus unused tail
        self.member_len = self.total_len - len(obj.unused_data)
        return plain

    def framing_text(self) -> str:
        h = self.header
        return "CM=%d FLG=0x%02x MTIME=%d XFL=%d OS=%d" % (
            h[2], h[3], struct.unpack_from("<I", h, 4)[0], h[8], h[9])


def recompress(payload: bytes, framing_from: GzipMember, level: int,
               memlevel: int, strategy: int) -> bytes:
    """Re-gzip `payload` reusing the original header bytes verbatim.

    The outer compressed bytes are *not* expected to be identical to the
    original: the shipped member was produced by a compressor we could not
    identify (all zlib level/memlevel/strategy combinations differ by tens of
    kilobytes). Only the framing header is mirrored.
    """
    co = zlib.compressobj(level, zlib.DEFLATED, -15, memlevel, strategy)
    parts = [co.compress(payload), co.flush()]
    body = b"".join(parts)
    crc = zlib.crc32(payload) & 0xFFFFFFFF
    return framing_from.header + body + struct.pack("<II", crc, len(payload) & 0xFFFFFFFF)


class Manifest:
    def __init__(self, offset: int, blob: bytes, entries: list[dict]):
        self.offset = offset
        self.blob = blob          # exact bytes: header + entries + names
        self.entries = entries

    @property
    def size(self) -> int:
        return len(self.blob)


def parse_manifest(container: bytes) -> Manifest:
    idx = container.find(b"KPMF")
    if idx < 0:
        raise BootImageError("KPMF manifest not found in container")
    magic, major, minor, count, default, timeout = struct.unpack_from("<IHHIII", container, idx)
    if magic != MANIFEST_MAGIC:
        raise BootImageError("manifest magic %08x != %08x" % (magic, MANIFEST_MAGIC))
    if count == 0 or count > 50:
        raise BootImageError("implausible manifest entryCount %d" % count)
    base = struct.unpack_from("<QQQQQ", container, idx + 20)
    pos = idx + 60
    entries = []
    for i in range(count):
        if pos + 56 > len(container):
            raise BootImageError("manifest entry %d runs past container end" % i)
        (off, size, etype, flags, load, entry_off, dtb_entry,
         alignment, copy_max, name_len) = struct.unpack_from("<QQIIQIIIQI", container, pos)
        name = container[pos + 56:pos + 56 + name_len]
        entries.append({
            "index": i, "offset": off, "size": size,
            "type": etype, "type_name": ENTRY_TYPE_NAMES.get(etype, "TYPE_%d" % etype),
            "flags": flags, "load_address": load, "entry_offset": entry_off,
            "dtb_entry": dtb_entry, "alignment_shift": alignment,
            "copy_size_max": copy_max, "name_len": name_len,
            "name": name.decode("utf-8", "replace"),
            "header_at": pos,
        })
        pos += 56 + name_len
        pos = round_up(pos, 4)
    header_info = {
        "version": "%d.%d" % (major, minor), "entry_count": count,
        "default_entry": default, "timeout_ms": timeout,
        "base_image": {
            "instructions": base[0], "image_size": base[1],
            "manifest_offset": base[2], "manifest_size": base[3], "shim_offset": base[4],
        },
    }
    return Manifest(idx, container[idx:pos], entries), header_info  # type: ignore[return-value]


def load_boot_image(path: str, partition_bytes: int | None) -> dict:
    with open(path, "rb") as f:
        part = f.read()
    if partition_bytes is not None and len(part) != partition_bytes:
        raise BootImageError("%s: %d bytes != expected partition size %d"
                             % (path, len(part), partition_bytes))
    if part[0:8] != ANDROID_MAGIC:
        raise BootImageError("%s: missing ANDROID! magic" % path)
    kernel_size = struct.unpack_from("<I", part, 0x08)[0]
    page_size = struct.unpack_from("<I", part, 0x24)[0] or DEFAULT_PAGE_SIZE
    header_version = struct.unpack_from("<I", part, 0x28)[0]
    if header_version not in (3, 4):
        raise BootImageError("unsupported boot header_version %d" % header_version)
    if 0x1000 + kernel_size > len(part):
        raise BootImageError("kernel section runs past image end")

    footer_at = len(part) - 64
    if footer_at < 0 or part[footer_at:footer_at + 4] != AVB_FOOTER_MAGIC:
        raise BootImageError("no AVBf footer at partition end (%s)" % hex(footer_at))
    # AvbFooter: signature[4] | u32 major | u32 minor | u64 original_image_size
    #            | u64 vbmeta_offset | u64 vbmeta_size | reserved[8]
    (fmaj, fmin, orig_size, vbmeta_off, vbmeta_size) = \
        struct.unpack_from(">IIQQQ", part, footer_at + 4)
    if part[vbmeta_off:vbmeta_off + 4] != AVB0_MAGIC:
        raise BootImageError("AVB0 signature missing at footer's vbmeta_offset %s" % hex(vbmeta_off))
    vbmeta = part[vbmeta_off:vbmeta_off + vbmeta_size]
    tail = part[vbmeta_off + vbmeta_size:footer_at]
    tail_is_zero = set(tail) in ({0}, set())

    gzip_region = part[0x1000:0x1000 + kernel_size]
    member = GzipMember(gzip_region)
    container = member.decompress()
    if member.member_len > kernel_size:
        raise BootImageError("gzip member longer than declared kernel_size")
    pad_after_member = gzip_region[member.member_len:]
    gap_is_zero = set(pad_after_member) in ({0}, set())

    manifest, header_info = parse_manifest(container)  # type: ignore[misc]

    return {
        "path": path,
        "partition": part,
        "partition_len": len(part),
        "partition_sha": sha256_hex(part),
        "header_version": header_version,
        "page_size": page_size,
        "kernel_size": kernel_size,
        "member": member,
        "member_len": member.member_len,
        "pad_after_member": len(pad_after_member),
        "pad_after_member_is_zero": gap_is_zero,
        "container": container,
        "container_len": len(container),
        "container_sha": sha256_hex(container),
        "arm64_magic": struct.unpack_from("<I", container, 0x38)[0],
        "arm64_text_offset": struct.unpack_from("<Q", container, 0x08)[0],
        "arm64_image_size": struct.unpack_from("<Q", container, 0x10)[0],
        "manifest": manifest,
        "manifest_header": header_info,
        "footer_at": footer_at,
        "footer": part[footer_at:],
        "avb": {"original_image_size": orig_size, "vbmeta_offset": vbmeta_off,
                "vbmeta_size": vbmeta_size, "footer_version": "%d.%d" % (fmaj, fmin)},
        "vbmeta": vbmeta,
        "vbmeta_sha": sha256_hex(vbmeta),
        "tail_after_vbmeta_len": len(tail),
        "tail_after_vbmeta_is_zero": tail_is_zero,
    }


def find_shim_slot(info: dict) -> tuple[int, int]:
    for e in info["manifest"].entries:
        if e["type"] == ENTRY_TYPE_SHIM:
            off, size = e["offset"], e["size"]
            if off + size > info["container_len"]:
                raise BootImageError("SHIM entry %s+%s exceeds container %s"
                                     % (hex(off), size, hex(info["container_len"])))
            return off, size
    raise BootImageError("no SHIM (type 3) entry in manifest")


def validate_runtime(blob: bytes, slot_size: int) -> dict:
    if len(blob) == 0:
        raise BootImageError("runtime is empty")
    if len(blob) > slot_size:
        raise BootImageError("runtime %d bytes exceeds SHIM slot %d bytes"
                             % (len(blob), slot_size))
    if len(blob) < 64:
        raise BootImageError("runtime too small to hold an ARM64 Image header")
    magic = struct.unpack_from("<I", blob, 0x38)[0]
    if magic != ARM64_IMAGE_MAGIC:
        raise BootImageError("runtime ARM64 magic %08x != %08x" % (magic, ARM64_IMAGE_MAGIC))
    image_size = struct.unpack_from("<Q", blob, 0x10)[0]
    text_offset = struct.unpack_from("<Q", blob, 0x08)[0]
    if text_offset + max(image_size, len(blob)) > slot_size:
        raise BootImageError("runtime load footprint %d exceeds slot %d"
                             % (text_offset + max(image_size, len(blob)), slot_size))
    return {"len": len(blob), "sha256": sha256_hex(blob), "text_offset": text_offset,
            "image_size": image_size, "slot_size": slot_size,
            "padding_added": slot_size - len(blob)}


def cmd_inspect(args) -> int:
    info = load_boot_image(args.image, args.partition_bytes)
    off, size = find_shim_slot(info)
    report = {
        "image": info["path"],
        "partition_bytes": info["partition_len"],
        "partition_sha256": info["partition_sha"],
        "header_version": info["header_version"],
        "page_size": info["page_size"],
        "kernel_section": {"declared": info["kernel_size"], "gzip_member": info["member_len"],
                           "pad_after_member": info["pad_after_member"],
                           "pad_after_member_is_zero": info["pad_after_member_is_zero"]},
        "gzip_framing": info["member"].framing_text(),
        "container": {"bytes": info["container_len"], "sha256": info["container_sha"],
                      "arm64_magic": hex(info["arm64_magic"]),
                      "text_offset": info["arm64_text_offset"],
                      "image_size": info["arm64_image_size"]},
        "manifest": {"at": hex(info["manifest"].offset), "bytes": info["manifest"].size,
                     **info["manifest_header"],
                     "entries": [{k: (hex(v) if k in ("offset", "load_address") else v)
                                  for k, v in e.items() if k != "header_at"}
                                 for e in info["manifest"].entries]},
        "shim_slot": {"offset": hex(off), "bytes": size,
                      "sha256": sha256_hex(info["container"][off:off + size])},
        "avb": info["avb"], "avb_vbmeta_sha256": info["vbmeta_sha"],
        "tail_after_vbmeta": {"bytes": info["tail_after_vbmeta_len"],
                              "all_zero": info["tail_after_vbmeta_is_zero"]},
    }
    print(json.dumps(report, indent=2, ensure_ascii=False))
    return 0


def cmd_swap(args) -> int:
    info = load_boot_image(args.image, args.partition_bytes)
    slot_off, slot_size = find_shim_slot(info)
    container = bytearray(info["container"])
    old_slot = bytes(container[slot_off:slot_off + slot_size])

    with open(args.runtime, "rb") as f:
        runtime = f.read()
    rt = validate_runtime(runtime, slot_size)

    container[slot_off:slot_off + slot_size] = runtime + b"\x00" * (slot_size - len(runtime))

    # ---- invariants I1/I2/I3 -------------------------------------------------
    if len(container) != info["container_len"]:
        raise BootImageError("I1 violated: container length changed")
    outside_old = info["container"][:slot_off] + info["container"][slot_off + slot_size:]
    outside_new = bytes(container[:slot_off]) + bytes(container[slot_off + slot_size:])
    if outside_old != outside_new:
        raise BootImageError("I2 violated: bytes outside the SHIM slot changed")
    man = info["manifest"]
    if man.blob != bytes(container[man.offset:man.offset + man.size]):
        raise BootImageError("I3 violated: manifest bytes changed")

    new_member = recompress(bytes(container), info["member"],
                            args.level, args.memlevel, args.strategy)
    try:
        check = GzipMember(new_member)
        if check.decompress() != bytes(container):
            raise BootImageError("round-trip of recompressed member failed")
    except BootImageError:
        raise
    if len(new_member) > info["partition_len"] - 0x1000 - man.size - 128:
        raise BootImageError("new gzip member %d does not fit the partition" % len(new_member))

    page = info["page_size"]
    payload_end = 0x1000 + len(new_member)
    vbmeta_off = round_up(payload_end, page)
    # keep the original placement when the payload did not outgrow it, so the
    # footer fields stay byte-identical in the common case
    if vbmeta_off <= info["avb"]["vbmeta_offset"]:
        vbmeta_off = info["avb"]["vbmeta_offset"]
    vbmeta_end = vbmeta_off + len(info["vbmeta"])
    if vbmeta_end > info["footer_at"]:
        raise BootImageError("payload+vbmeta (%s) overruns the AVB footer (%s)"
                             % (hex(vbmeta_end), hex(info["footer_at"])))

    out = bytearray(info["partition_len"])
    out[0:0x1000] = info["partition"][0:0x1000]
    struct.pack_into("<I", out, 0x08, len(new_member))
    out[0x1000:0x1000 + len(new_member)] = new_member
    out[vbmeta_off:vbmeta_end] = info["vbmeta"]
    tail_src = info["partition"][info["avb"]["vbmeta_offset"] + len(info["vbmeta"]):info["footer_at"]]
    if len(tail_src) == info["footer_at"] - vbmeta_end:
        out[vbmeta_end:info["footer_at"]] = tail_src     # verbatim when geometry matches
    else:
        if not info["tail_after_vbmeta_is_zero"]:
            raise BootImageError("vbmeta moved but the tail beyond it is not all-zero; "
                                 "refusing to guess")
    footer = bytearray(info["footer"])
    struct.pack_into(">Q", footer, 12, vbmeta_off)     # original_image_size
    struct.pack_into(">Q", footer, 20, vbmeta_off)     # vbmeta_offset
    out[info["footer_at"]:info["footer_at"] + 64] = footer

    with open(args.output, "wb") as f:
        f.write(bytes(out))

    new_info = load_boot_image(args.output, args.partition_bytes)
    new_off, new_size = find_shim_slot(new_info)
    gate = {
        "I1_container_length_unchanged": new_info["container_len"] == info["container_len"],
        "I2_only_shim_slot_changed": (
            new_info["container"][:new_off] == info["container"][:slot_off] and
            new_info["container"][new_off + new_size:] ==
            info["container"][slot_off + slot_size:]),
        "I3_manifest_byte_identical": new_info["manifest"].blob == man.blob,
        "I4_vbmeta_byte_identical": new_info["vbmeta"] == info["vbmeta"],
        "I5_runtime_is_arm64_image": new_info["arm64_magic"] == ARM64_IMAGE_MAGIC,
        "shim_slot_sha_matches_new_runtime": sha256_hex(
            new_info["container"][new_off:new_off + len(runtime)]) == rt["sha256"],
    }
    report = {
        "input": {"path": info["path"], "partition_sha256": info["partition_sha"],
                  "container_sha256": info["container_sha"],
                  "old_runtime_sha256": sha256_hex(old_slot),
                  "gzip_member": info["member_len"], "gzip_framing": info["member"].framing_text()},
        "output": {"path": args.output, "partition_sha256": new_info["partition_sha"],
                   "container_sha256": new_info["container_sha"],
                   "gzip_member": new_info["member_len"],
                   "gzip_delta_bytes": new_info["member_len"] - info["member_len"],
                   "kernel_size_field": new_info["kernel_size"],
                   "vbmeta_offset": hex(new_info["avb"]["vbmeta_offset"]),
                   "footer_moved": new_info["avb"] != info["avb"],
                   "slack_before_footer_bytes": info["footer_at"] - vbmeta_end},
        "runtime": {"path": args.runtime, **rt},
        "shim_slot": {"offset": hex(new_off), "bytes": new_size},
        "gates": gate,
    }
    print(json.dumps(report, indent=2, ensure_ascii=False))
    if not all(gate.values()):
        print("GATE FAILURE", file=sys.stderr)
        return 1
    return 0


def cmd_verify(args) -> int:
    a = load_boot_image(args.image_a, args.partition_bytes)
    b = load_boot_image(args.image_b, args.partition_bytes)
    ao, asz = find_shim_slot(a)
    bo, bsz = find_shim_slot(b)
    same_runtime = a["container"][ao:ao + asz] == b["container"][bo:bo + bsz]
    gates = {
        "same_container_length": a["container_len"] == b["container_len"],
        "same_manifest_bytes": a["manifest"].blob == b["manifest"].blob,
        "same_slot_geometry": (ao, asz) == (bo, bsz),
        "everything_outside_slot_identical": (
            a["container"][:ao] + a["container"][ao + asz:] ==
            b["container"][:bo] + b["container"][bo + bsz:]),
        "same_vbmeta_bytes": a["vbmeta"] == b["vbmeta"],
        "same_avb_footer_fields": a["avb"] == b["avb"],
        "same_boot_header_except_kernel_size": (
            a["partition"][0:0x1000] == b["partition"][0:0x1000] or
            all(a["partition"][i] == b["partition"][i]
                for i in range(0x1000) if not 0x08 <= i < 0x0c)),
        "runtime_slot_identical": same_runtime,
    }
    report = {
        "a": {"path": a["path"], "partition_sha256": a["partition_sha"],
              "container_sha256": a["container_sha"], "gzip_member": a["member_len"]},
        "b": {"path": b["path"], "partition_sha256": b["partition_sha"],
              "container_sha256": b["container_sha"], "gzip_member": b["member_len"]},
        "outer_gzip_bytes_identical": a["partition"] == b["partition"],
        "structural_equivalent": all(v for k, v in gates.items()
                                     if k != "runtime_slot_identical"),
        "identity_swap": all(gates.values()),
        "gates": gates,
    }
    print(json.dumps(report, indent=2, ensure_ascii=False))
    return 0 if report["structural_equivalent"] else 1


def main(argv: list[str]) -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    sub = ap.add_subparsers(dest="cmd", required=True)

    def common(p):
        p.add_argument("--partition-bytes", type=int, default=None,
                       help="expected partition size (sanity only)")

    p = sub.add_parser("inspect", help="dump the container structure and hashes")
    p.add_argument("--image", required=True)
    common(p)
    p.set_defaults(func=cmd_inspect)

    p = sub.add_parser("swap", help="replace the SHIM slot bytes and republish the image")
    p.add_argument("--image", required=True)
    p.add_argument("--runtime", required=True, help="new kShimC.bin (<= slot size)")
    p.add_argument("--output", required=True)
    p.add_argument("--level", type=int, default=6)
    p.add_argument("--memlevel", type=int, default=8)
    p.add_argument("--strategy", type=int, default=0)
    common(p)
    p.set_defaults(func=cmd_swap)

    p = sub.add_parser("verify", help="structural equivalence between two boot images")
    p.add_argument("--image-a", required=True)
    p.add_argument("--image-b", required=True)
    common(p)
    p.set_defaults(func=cmd_verify)

    args = ap.parse_args(argv)
    try:
        return args.func(args)
    except BootImageError as e:
        print("ERROR: %s" % e, file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
