#!/usr/bin/env python3
"""Compare a rebuilt 4 MiB EDL runtime against the factory one, marker by marker.

Why: a round that rebuilds the launcher can silently compile a subsystem out.
The R0.7b layer-3 attempt did exactly that -- tools/build_runtime.py alone left
the disk-boot subsystem out of the image, and the real machine then skipped the
menu entirely and went straight to base Android. Nothing about the image size
(4 MiB, always padded) or the build log said so. The markers below are strings
that only exist if the subsystem is linked in, so comparing them against the
factory runtime turns "we lost a feature" into a build-time failure.

Rule: a candidate may ADD markers (that is the point of a round) but must never
lose one. Any marker whose candidate count is below the factory count fails.

Usage: runtime-feature-diff.py FACTORY.bin CANDIDATE.bin [--json]
"""

import argparse
import json
import sys

# The factory runtime of this exact board is the reference for what a correct
# build must still contain. Counts come from the factory file at run time, so
# this table only names the probes and says what "known absent" means.
MARKERS = [
    ("ARMADA_LINUX_MIRROR_V1", "disk-boot mirror marker"),
    ("armada,boot-source", "disk-boot DT handoff property"),
    ("armada,root-medium", "disk-boot DT handoff property"),
    ("ext4", "filesystem reader"),
    ("KSCFGR1", "shim config container tag"),
    ("KSBOOTL1", "shim boot-chain container tag"),
    ("ARMUPD1", "shim update container tag"),
    ("VNDRBOOT", "vendor-boot container tag"),
    ("AVB0", "AVB footer tag"),
    ("kshim,boot-timing-ms", "/chosen timing publication"),
    ("kshim,mmu-early", "/chosen MMU publication"),
    ("boot-witness", "boot witness record"),
    ("ramoops", "pstore region handling"),
    ("qcom,kaanapali", "SoC name in the built-in tables"),
    ("lenovo,baldur", "board name in the built-in tables"),
    # Known to be absent on this board today; listed so a round that adds one
    # (e.g. firmware download) is visible instead of mysterious.
    ("ARMBTV1", "bluetooth container tag (not used on TB323FU)"),
    ("ARMDEP1", "dependency container tag (not used on TB323FU)"),
    ("novatek_ts_fw", "NVT firmware blob (R3 adds this deliberately)"),
    ("nt36536", "NT36536 register table (R3+ territory)"),
]


def counts(path):
    with open(path, "rb") as handle:
        blob = handle.read()
    return {name: blob.count(name.encode()) for name, _ in MARKERS}, len(blob)


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("factory")
    ap.add_argument("candidate")
    ap.add_argument("--json", action="store_true")
    args = ap.parse_args()

    factory, factory_size = counts(args.factory)
    candidate, candidate_size = counts(args.candidate)
    rows, regressions, added = [], [], []
    for name, meaning in MARKERS:
        f, c = factory[name], candidate[name]
        rows.append({"marker": name, "meaning": meaning, "factory": f, "candidate": c})
        if c < f:
            regressions.append((name, f, c, meaning))
        elif c > f:
            added.append((name, f, c))

    if args.json:
        print(json.dumps({"factory": args.factory, "candidate": args.candidate,
                          "factory_bytes": factory_size, "candidate_bytes": candidate_size,
                          "regressions": [r[0] for r in regressions],
                          "added": [a[0] for a in added], "rows": rows}, indent=2))
    else:
        print("marker                     factory candidate  meaning")
        for row in rows:
            flag = "  <== LOST" if row["candidate"] < row["factory"] else (
                "  (new)" if row["candidate"] > row["factory"] else "")
            print("%-26s %7d %9d  %s%s" % (row["marker"], row["factory"],
                                           row["candidate"], row["meaning"], flag))
        print("sizes: factory %d, candidate %d" % (factory_size, candidate_size))

    if regressions:
        for name, f, c, meaning in regressions:
            print("FAIL: %s %d -> %d (%s)" % (name, f, c, meaning), file=sys.stderr)
        return 1
    print("PASS: no factory marker lost (%d markers checked, %d newly present)"
          % (len(MARKERS), len(added)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
