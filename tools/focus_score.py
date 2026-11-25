#!/usr/bin/env python3
"""focus_score: score one focus crop (ft's files: .raw, .raw.cal,
.raw.txt) by region, for the focus search tests
(notes/specs/2026-11-25-focus-search-design.md, Gate 1).

Green channel only (no colour-row realignment needed). Two scores per
region:
  sobel  the page's metric today (ft_measure_sharpness): rms Sobel of the
         3x3-box-denoised image over its mean
  grain  differences of neighbours along the line, the sensor's noise
         in such a difference taken out: sqrt(mean(d^2) - noise) /
         mean, the noise each pair's difference variance over the
         crop's own calibration lines (dark and white, linear in
         signal): what the line's pixels share (flicker) cancels, as in
         libft's ft_measure_grain_sharpness

Regions (across, mm; the crop's band given as x0..x1):
  picture  the frame's box, 0.5 mm in from its edges
  rebate   outside the frame's box (0.3 mm out), holes and markings
           masked: only pixels within 25 % of the region's median
           transmittance, eroded
  all      the whole band, base-masked the same way (a band in a gap
           between frames: all base)

  focus_score.py crop.raw --band X0,X1 [--frame FX0,FX1]   -> JSON
"""
import argparse
import json
import sys

import numpy as np


def read_meta(path):
    with open(str(path) + ".txt") as f:
        return dict(l.strip().split("=", 1) for l in f if "=" in l)


def load(path):
    """green transmittance (lines, px), the pair noise along the line
    (dark, white: px - 1 each, transmittance units squared), meta"""
    meta = read_meta(path)
    px = int(meta["px"])
    raw = np.fromfile(path, "<u2")
    raw = raw[: raw.size // (px * 3) * px * 3].reshape(-1, px, 3)
    raw = raw[:, :, 1].astype(np.float64)
    cal = np.fromfile(str(path) + ".cal", "<u2")
    cal = cal[: cal.size // (px * 3) * px * 3].reshape(-1, px, 3)
    cal = cal[:, :, 1].astype(np.float64)
    means = cal.mean(axis=1)
    low, high = means.min(), means.max()
    edge = 0.02 * (high - low)
    dark_lines = cal[means < low + edge]
    white_lines = cal[means > high - edge]
    dark, white = dark_lines.mean(0), white_lines.mean(0)
    span = np.maximum(white - dark, 1.0)
    t = (raw - dark) / span

    def pairs(lines):
        d = lines[:, 1:] / span[1:] - lines[:, :-1] / span[:-1]
        return d.var(0, ddof=1) if len(lines) > 1 else 0 * d[0]
    return t, (pairs(dark_lines), pairs(white_lines)), meta


def box3(a):
    p = np.pad(a, 1, mode="edge")
    h, w = a.shape
    return sum(p[i:i + h, j:j + w] for i in range(3) for j in range(3)) / 9


def erode(keep, r):
    k = keep.copy()
    for _ in range(r):
        n = k.copy()
        n[1:, :] &= k[:-1, :]
        n[:-1, :] &= k[1:, :]
        n[:, 1:] &= k[:, :-1]
        n[:, :-1] &= k[:, 1:]
        n[0, :] = n[-1, :] = False
        n[:, 0] = n[:, -1] = False
        k = n
    return k


def sobel_score(t, keep):
    """the page's metric over the kept pixels (eroded 2 more)"""
    d = box3(t)
    p = np.pad(d, 1, mode="edge")
    h, w = d.shape
    s = lambda i, j: p[i:i + h, j:j + w]
    gx = (s(0, 2) + 2 * s(1, 2) + s(2, 2)) - (s(0, 0) + 2 * s(1, 0) + s(2, 0))
    gy = (s(2, 0) + 2 * s(2, 1) + s(2, 2)) - (s(0, 0) + 2 * s(0, 1) + s(0, 2))
    k = erode(keep, 2)
    if k.sum() < 100:
        return None
    m = t[k].mean()
    return float(np.sqrt(np.mean(gx[k] ** 2 + gy[k] ** 2)) / m) if m > 0 else None


def grain_score(t, noise, keep):
    """differences of neighbours along the line over kept pairs, the
    pairs' noise (calibration) taken out"""
    dark_pairs, white_pairs = noise
    k = keep[:, 1:] & keep[:, :-1]
    n = int(k.sum())
    if n < 100:
        return None
    a, b = t[:, 1:], t[:, :-1]
    level = np.clip((a + b) / 2, 0, 1.5)
    pair_noise = dark_pairs[None, :] + (white_pairs - dark_pairs)[None, :] * level
    d2 = float(np.mean((a[k] - b[k]) ** 2))
    q = float(np.mean(pair_noise[k]))
    m = float(t[keep].mean())
    if not m > 0:
        return None
    return {"grain": float(np.sqrt(max(d2 - q, 0)) / m),
            "raw_rms": float(np.sqrt(d2) / m),
            "noise_share": q / d2 if d2 > 0 else None,
            "mean_t": m, "pixels": int(keep.sum())}


def base_keep(t, cols):
    """the base pixels of these columns: within 25 % of their median
    transmittance (no holes, no markings), eroded 3 px"""
    keep = np.zeros(t.shape, bool)
    keep[:, cols] = True
    if keep.sum() < 100:
        return keep
    med = np.median(t[keep])
    keep &= np.abs(t - med) < 0.25 * med
    return erode(keep, 3)


def score(path, band, frame=None):
    t, noise, meta = load(path)
    px = t.shape[1]
    x = band[0] + (np.arange(px) + 0.5) * (band[1] - band[0]) / px
    regions = {"all": np.ones(px, bool)}
    if frame is not None:
        regions["picture"] = (x > frame[0] + 0.5) & (x < frame[1] - 0.5)
        regions["rebate"] = (x < frame[0] - 0.3) | (x > frame[1] + 0.3)
    out = {"lines": int(t.shape[0]), "px": px, "ppi": meta.get("ppi"),
           "bin": meta.get("bin")}
    for name, cols in regions.items():
        if name == "picture":
            keep = np.zeros(t.shape, bool)
            keep[:, cols] = True
            keep = erode(keep, 2)
        else:
            keep = base_keep(t, cols)
        g = grain_score(t, noise, keep) if keep.sum() >= 100 else None
        if g is not None:
            g["sobel"] = sobel_score(t, keep)
        out[name] = g
    return out


def main(argv):
    ap = argparse.ArgumentParser()
    ap.add_argument("raw")
    ap.add_argument("--band", required=True, help="X0,X1 mm across")
    ap.add_argument("--frame", help="FX0,FX1 mm across")
    a = ap.parse_args(argv)
    band = [float(v) for v in a.band.split(",")]
    frame = [float(v) for v in a.frame.split(",")] if a.frame else None
    print(json.dumps(score(a.raw, band, frame), indent=1))


if __name__ == "__main__":
    main(sys.argv[1:])
