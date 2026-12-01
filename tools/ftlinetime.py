#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
import re
import sys
from pathlib import Path

import numpy as np

FLOOD = re.compile(r"\[flood: (\d+) reads in (\d+) ms; (\d+) full, (\d+) short")


def parse_flood(text):
    found = FLOOD.findall(text)
    if not found:
        raise ValueError("no [flood: ...] line")
    reads, ms, full, short = map(int, found[-1])
    return {"reads": reads, "ms": ms, "full": full, "short": short}


def parse_meta(text):
    kv = dict(line.split("=", 1) for line in text.splitlines() if "=" in line)
    return {"ppi": float(kv["ppi"]), "px": int(kv["px"]), "bin": int(kv["bin"])}


def fit(px_bin_ms_per_line_rows):
    rows = px_bin_ms_per_line_rows
    px = np.array([r[0] for r in rows], float)
    bn = np.array([r[1] for r in rows], float)
    t = np.array([r[2] for r in rows], float)
    m = np.column_stack([np.ones_like(px), px, px * bn])
    (fixed_ms, ms_per_output_pixel, ms_per_ccd_pixel_spanned), *_ = \
        np.linalg.lstsq(m, t, rcond=None)
    return (float(fixed_ms), float(ms_per_output_pixel),
            float(ms_per_ccd_pixel_spanned))


def main(argv):
    rows = []
    print(f"{'run':24} {'ppi':>6} {'bin':>3} {'px':>5} {'ms/line':>8} {'kpx/s':>7} {'short%':>6}")
    for log in map(Path, argv):
        f = parse_flood(log.read_text(errors="replace"))
        meta = parse_meta(log.with_suffix(".raw.txt").read_text())
        ms = f["ms"] / f["full"]
        rows.append((meta["px"], meta["bin"], ms))
        print(f"{log.stem:24} {meta['ppi']:6.0f} {meta['bin']:3d} {meta['px']:5d} "
              f"{ms:8.2f} {meta['px'] / ms:7.1f} {100 * f['short'] / f['reads']:6.1f}")
    if len(rows) >= 3:
        a, b, c = fit(rows)
        print(f"\nfit: t = {a:.3f} ms + {b * 1000:.3f} us/px + {c * 1000:.3f} us/(px*bin)")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
