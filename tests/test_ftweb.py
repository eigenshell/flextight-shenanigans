# SPDX-License-Identifier: GPL-2.0-or-later
"""The web page's engine (quixote/engine) through ftdev (the engine
driven from files): the streamed preview, the quick JPEGs and DNGs
written while the windows scan, the queue's tasks, the focus map and the
frame edits on synthetic scans; and the engine compiled to wasm32 makes
the same bytes as native (skipped without the wasi-sdk or node)."""
import hashlib
import json
import math
import os
import re
import shutil
import struct
import subprocess
from pathlib import Path

import pytest

from tests.conftest import ROOT, WASI_SDK, WIN_PPI, jpeg_size, needs_cc

LIBFT = ROOT / "libft"
FTWEB = ROOT / "quixote" / "engine"

# frame 2 is turned: every byte check below covers the turn
PRINT = "emulsion = generic-neg\n\n[frame 2]\ncmyd = 3 -2 0 1\n" \
        "rotate = 90\n\n[frame 9]\ncmyd = 0 0 0 2\n"


def make(*args):
    r = subprocess.run(["make", "-s", *map(str, args)], capture_output=True,
                       text=True)
    assert r.returncode == 0, r.stdout + r.stderr


@pytest.fixture(scope="module")
def tools():
    """ftdev, built"""
    make("-C", FTWEB)
    return FTWEB / "ftdev"


@needs_cc
def test_version(tools):
    # pinned: the release name is a wire literal
    r = subprocess.run([str(tools), "--version"], capture_output=True,
                       text=True)
    assert (r.returncode, r.stdout) == (0, "ftdev 1.0.0-alpha1\n")


def windows(d, scan):
    """three window scans of the synthetic strip (scan: window_scan) as
    frames 1, 2, 3; the third with another film base"""
    d.mkdir()
    for ext in (".raw", ".raw.cal", ".raw.txt"):
        shutil.copy(str(scan) + ext, d / ("job_win01" + ext))
    for n in (2, 3):
        w = d / ("job_win%02d.raw" % n)
        shutil.copy(d / "job_win01.raw", w)
        shutil.copy(d / "job_win01.raw.cal", str(w) + ".cal")
        txt = (d / "job_win01.raw.txt").read_text()
        txt = txt.replace("share_frame=1 ", "share_frame=%d " % n)
        if n == 3:
            txt = txt.replace("film_base=0.2076 0.3979 0.6021",
                              "film_base=0.2150 0.4100 0.6200")
        Path(str(w) + ".txt").write_text(txt)
    (d / "strip.print").write_text(PRINT)
    return [d / ("job_win%02d.raw" % n) for n in (1, 2, 3)]


# the streamed preview: a synthetic standard preview (dark 400, white
# 14000; film base, frames with content varying along and across)
PV_FRAMES = [(4, 36), (42, 36), (80, 36), (118, 36), (156, 36), (194, 18)]


def preview_raw(d, frames=PV_FRAMES, px=666, lines=4797):
    """<d>/strip.raw, .raw.cal, .raw.txt: frames at (y0, len) mm along,
    columns 60..560 across (2.9..27.1 mm)"""
    np = pytest.importorskip("numpy")
    ym = 25.4 / 525
    dens = np.zeros((lines, px, 3))
    dens[:] = (0.21, 0.40, 0.60)
    for y0, ln in frames:
        l0, l1 = int(round(y0 / ym)), int(round((y0 + ln) / ym))
        ll = np.arange(l0, l1)[:, None]
        cc = np.arange(60, 560)[None, :]
        pat = 0.5 + 0.4 * np.sin(ll * 0.05 + y0) * np.cos(cc * 0.03)
        dens[l0:l1, 60:560] += (0.3 + 0.9 * pat)[..., None] * \
            np.array([1.0, 0.9, 0.8])
    raw = 400.0 + 10 ** -dens * (14000.0 - 400.0)
    cal = np.concatenate([np.full((200, px, 3), 400.0),
                          np.full((50, px, 3), 14000.0)])
    d.mkdir(parents=True, exist_ok=True)
    (d / "strip.raw").write_bytes(raw.round().astype("<u2").tobytes())
    (d / "strip.raw.cal").write_bytes(cal.astype("<u2").tobytes())
    (d / "strip.raw.txt").write_text("px=%d\nx=2\nbin=12\n" % px)
    return d / "strip"


def stream_run(cli, base, *args):
    """ftdev --stream: [(lines in, json)] per sealing call, the end's
    json, the base job's text"""
    r = subprocess.run([str(cli), "--stream", str(base), *map(str, args)],
                       capture_output=True, text=True)
    assert r.returncode == 0, r.stderr
    feeds, end, job = [], None, []
    for line in r.stdout.splitlines(True):
        if line.startswith("feed "):
            k, j = line[5:].split(": ", 1)
            feeds.append((int(k), json.loads(j)))
        elif line.startswith("end: "):
            end = json.loads(line[5:])
        else:
            job.append(line)
    return feeds, end, "".join(job)


@needs_cc
def test_engine_stream_whatever_the_chunking(tools, tmp_path):
    """the preview fed one line a call, 13, 1..400 at random or all at
    once: the same frames, the same base job; each frame sealed while the
    preview is still coming, right after its gap"""
    cli = tools
    base = preview_raw(tmp_path / "pv")
    runs = [stream_run(cli, base, "--chunk", n) for n in (1, 13, 0, 99999)]
    frames = [[f for _, j in fe for f in j["frames"]] + e["frames"]
              for fe, e, _ in runs]
    assert all(f == frames[0] for f in frames[1:])
    assert all(r[2] == runs[0][2] for r in runs[1:])
    fr = frames[0]
    assert [f["type"] for f in fr] == ["full"] * 5 + ["half"]
    assert [f["n"] for f in fr] == [1, 2, 3, 4, 5, 6]
    ym = 25.4 / 525
    one = runs[0][0]                      # one line a call
    assert len(one) == 6 and runs[0][1]["frames"] == []
    for (k, j), (y0, ln) in zip(one, PV_FRAMES):
        f = j["frames"][0]
        # the box: the frame padded 0.3 mm (6.2 lines) along (+-2 lines:
        # the raw is written unshifted, the alignment moves R and G)
        assert abs(f["x"] - (y0 - 0.3) / ym) < 4 and \
            abs(f["w"] - (ln + 0.6) / ym) < 5
        # sealed by the gap's 0.4 mm of lines (9; + 2 of RGB alignment)
        assert (y0 + ln) / ym < k < (y0 + ln) / ym + 14
    assert "film_base = 0.2100 0.4000 0.6000" in runs[0][2]


@needs_cc
def test_engine_stream_is_develop_then_detect(tools, tmp_path):
    """the engine's line-by-line calibration is develop's (flat-field,
    RGB alignment) to the bit: its frames are the detector's on the whole
    developed preview (libft/test/stream_dump), to the 0.001 mm printed"""
    cli = tools
    base = preview_raw(tmp_path / "pv")
    make("-C", LIBFT, "test/stream_dump")
    r = subprocess.run([str(LIBFT / "test" / "stream_dump"), str(base)],
                       capture_output=True, text=True)
    assert r.returncode == 0, r.stderr
    want = [list(map(float, l.split()[3:7])) for l in r.stdout.splitlines()
            if l.startswith("frame ")]
    _, _, job = stream_run(cli, base, "--chunk", 0)
    got = [list(map(float, w)) for w in
           re.findall(r"window = (\S+) (\S+) (\S+) (\S+)", job)]
    assert len(got) == len(want) == 6
    for g, w in zip(got, want):
        assert g[0] == w[0] and g[1] == w[2]
        assert abs(g[0] + g[2] - w[1]) < 0.0015
        assert abs(g[1] + g[3] - w[3]) < 0.0015


def strip_print(cli, base, d, *extra, text="emulsion = generic-neg\n"):
    """ftdev --stream <base> (all at once) --strip-print 1200: the
    whole strip printed with strip.print text (generic-neg), as the
    page's Invert shows it -> (h, w, 4) uint8 RGBA; extra: e.g. --sqrt1"""
    np = pytest.importorskip("numpy")
    pr = d / "strip.print"
    pr.write_text(text)
    out = d / ("strip%s%d.rgba" % ("".join(extra), len(text)))
    r = subprocess.run([str(cli), "--stream", str(base), "--chunk", "99999",
                        "--print", str(pr), "--strip-print", "1200",
                        str(out), *extra], capture_output=True, text=True)
    assert r.returncode == 0, r.stderr
    w, h = map(int, re.search(r"^strip (\d+) (\d+)$", r.stdout,
                              re.M).groups())
    return np.frombuffer(out.read_bytes(), np.uint8).reshape(h, w, 4)


def print_difference(want, got):
    """|want - got| over RGB, in 8-bit levels: (mean, 99th percentile)"""
    np = pytest.importorskip("numpy")
    d = np.abs(want[..., :3].astype(int) - got[..., :3].astype(int))
    return float(d.mean()), float(np.percentile(d, 99))


# the sqrt1 preview's print against the 16-bit one (plan
# 2026-11-17-preview-8bit, decision 7: a numpy model of the real preview
# gave mean 0.59, p99 3.8 on a 4 x 4 downscaled positive)
SQRT1_MEAN_MAX = 1.0
SQRT1_P99_MAX = 6.0
# a recorded real 525 ppi preview (notes/ is not in the repo)
REAL_PREVIEW = ROOT / "notes" / "hw" / "neg"


def check_sqrt1_print(cli, base, d):
    want = strip_print(cli, base, d)
    got = strip_print(cli, base, d, "--sqrt1")
    assert got.shape == want.shape
    # the round trip really happened: some pixel moved
    assert (got != want).any()
    mean, p99 = print_difference(want, got)
    assert mean <= SQRT1_MEAN_MAX and p99 <= SQRT1_P99_MAX, (mean, p99)
    return mean, p99


@needs_cc
def test_engine_prints_the_film_and_its_paper(tools, tmp_path):
    """strip.print's emulsion and paper reach the print: a tested stock
    prints otherwise than the generic one, and a paper otherwise again"""
    np = pytest.importorskip("numpy")
    base = preview_raw(tmp_path / "pv", PV_FRAMES[:3], lines=2480)
    generic = strip_print(tools, base, tmp_path)
    gold = strip_print(tools, base, tmp_path,
                       text="emulsion = kodak-gold-200\n")
    paper = strip_print(tools, base, tmp_path,
                        text="emulsion = kodak-gold-200\n"
                             "paper = kodak-ektacolor\n")
    assert generic.shape == gold.shape == paper.shape
    for a, b in ((generic, gold), (gold, paper)):
        assert print_difference(a, b)[0] > 1


@needs_cc
def test_engine_sqrt1_preview_prints_as_16bit(tools, tmp_path):
    """the synthetic preview sent as sqrt1 (Sancho's encoder, the
    engine's decode table: ftdev --sqrt1) prints as the 16-bit one,
    within a level on average. Half a strip (its first three frames):
    the print's balance needs frames, not the whole strip."""
    base = preview_raw(tmp_path / "pv", PV_FRAMES[:3], lines=2480)
    check_sqrt1_print(tools, base, tmp_path)


@needs_cc
@pytest.mark.skipif(not REAL_PREVIEW.with_suffix(".raw").exists(),
                    reason="needs the recorded preview notes/hw/neg.raw")
def test_engine_sqrt1_real_preview_prints_as_16bit(tools, tmp_path):
    """the same on a recorded real preview (dark ~311, white R ~3165: the
    dense half of the negative low on the CCD)"""
    print(check_sqrt1_print(tools, REAL_PREVIEW, tmp_path))


@needs_cc
@pytest.mark.skipif(not REAL_PREVIEW.with_suffix(".raw").exists(),
                    reason="needs the recorded preview notes/hw/neg.raw")
def test_engine_real_preview_balance_repeats_under_noise(tools, tmp_path):
    """two scans of a strip differ by the CCD's noise (sigma^2 = 9 +
    0.0355 (s - dark) DN^2): the whole-strip print's balance must not
    move with it. Holder metal reads a few DN above dark; a metal test
    inside the noise moved the highlight, the print 18-30 levels per
    channel. Left: the pixels' own noise, ~0 on average."""
    np = pytest.importorskip("numpy")
    raw = np.fromfile(REAL_PREVIEW.with_suffix(".raw"), "<u2")
    raw = raw.reshape(-1, 3).astype(np.float64)
    cal = np.fromfile(str(REAL_PREVIEW) + ".raw.cal", "<u2")
    meta = Path(str(REAL_PREVIEW) + ".raw.txt").read_text()
    px = int(re.search(r"^px=(\d+)$", meta, re.M).group(1))
    # the dark lines: the .cal's first 100 (of 250)
    dark = cal.reshape(-1, px, 3)[:100].mean(axis=(0, 1))
    sigma = np.sqrt(9 + 0.0355 * np.clip(raw - dark, 0, None))
    want = strip_print(tools, REAL_PREVIEW, tmp_path)
    for seed in (1, 2):
        d = tmp_path / ("noise%d" % seed)
        d.mkdir()
        for ext in (".raw.cal", ".raw.faul", ".raw.txt", ".job"):
            shutil.copy(str(REAL_PREVIEW) + ext, d / ("neg" + ext))
        noise = np.random.default_rng(seed).normal(size=raw.shape)
        noisy = raw + noise * sigma
        np.clip(np.round(noisy), 0, 65535).astype("<u2").tofile(d / "neg.raw")
        got = strip_print(tools, d / "neg", d)
        shift = (got[..., :3].astype(int) - want[..., :3]).reshape(-1, 3)
        shift = shift.mean(axis=0)
        assert (abs(shift) <= 1.0).all(), (seed, shift)


def quick_run(cli, pv, d, wins, chunk, *extra, name=None):
    """ftdev --quick: the preview streamed, then the windows' frames
    written while their lines are fed chunk at a time (extra: e.g.
    --thumb N, --proxy strip.dng) -> (out dir, {frame: pieces}, the
    run); the out dir is d/<name>, else d/quick<chunk>"""
    out = d / (name or "quick%d" % chunk)
    out.mkdir()
    r = subprocess.run([str(cli), "--quick", str(pv), "--print",
                        str(wins[0].parent / "strip.print"), "--chunk",
                        str(chunk), *map(str, extra), "-o", str(out),
                        *map(str, wins)], capture_output=True, text=True)
    pieces = {int(m[0]): int(m[1])
              for m in re.findall(r"^quick (\d+): (\d+) \d+$", r.stdout,
                                  re.M)}
    return out, pieces, r


def exif_orientation(b):
    """the Orientation of the JPEG's EXIF APP1 (big-endian TIFF, IFD0),
    walked by hand; None without one"""
    i = 2
    while b[i] == 0xFF and b[i + 1] != 0xDA:
        n = int.from_bytes(b[i + 2:i + 4], "big")
        d = b[i + 4:i + 2 + n]
        if b[i + 1] == 0xE1 and d[:6] == b"Exif\0\0":
            t = d[6:]
            assert t[:4] == b"MM\0*"
            ifd = int.from_bytes(t[4:8], "big")
            for k in range(int.from_bytes(t[ifd:ifd + 2], "big")):
                e = t[ifd + 2 + 12 * k:ifd + 14 + 12 * k]
                if e[:2] == b"\x01\x12":
                    assert e[2:8] == b"\0\x03\0\0\0\x01"   # SHORT, 1
                    return int.from_bytes(e[8:10], "big")
        i += 2 + n
    return None


@needs_cc
def test_engine_quick_jpeg_while_scanning(tools, window_scan, tmp_path):
    """decision 17: each frame's JPEG written while its window's lines
    come, the print the live strip preview's (the streamed preview's
    balance, the frame's clicks): the same bytes however the lines are
    chunked; the bytes out while the lines come; rows in scan order with
    the EXIF Orientation that shows the review's frame (5; 2 for frame 2,
    turned 90); the .jpg.txt says the noise reduction (the window's .cal
    profile), no sharpening; the thumbs too the same bytes whatever the
    chunking"""
    cli = tools
    pv = preview_raw(tmp_path / "pv")
    wins = windows(tmp_path / "w", window_scan)
    runs = [quick_run(cli, pv, tmp_path, wins, c, "--thumb", 160)
            for c in (1, 13, 0, 99999)]
    for _, _, r in runs:
        assert r.returncode == 0, r.stderr
    for n in (1, 2, 3):
        for name in ("quick_frame%02d.thumb.jpg" % n,
                     "quick_frame%02d.jpg" % n):
            b = [(o / name).read_bytes() for o, _, _ in runs]
            assert all(x == b[0] for x in b[1:]), name
        assert b[0][:2] == b"\xff\xd8" and b[0][-2:] == b"\xff\xd9"
        assert [(o / (name + ".txt")).read_text() for o, _, _ in runs] == \
            [(runs[0][0] / (name + ".txt")).read_text()] * 4
    # one line a call: the header, then the bytes in pieces as the rows
    # filled, a band of the noise reduction's 128 rows at a time
    # (ft_nr_stream: a band whose 62-row reach passes the end comes with
    # the last), then the end; all at once: the header, the rows, the end
    rows = jpeg_size((runs[0][0] / "quick_frame01.jpg").read_bytes())[1]
    bands = -(-rows // 128)
    assert all(v in (bands + 1, bands + 2) for v in runs[0][1].values()), \
        (rows, runs[0][1])
    assert bands > 5
    assert runs[3][1] == {1: 3, 2: 3, 3: 3}
    out = runs[1][0]
    q1 = (out / "quick_frame01.jpg").read_bytes()
    q2 = (out / "quick_frame02.jpg").read_bytes()
    assert (exif_orientation(q1), exif_orientation(q2)) == (5, 2)
    # stored as scanned: a row is a line across the film (24 mm < 36 mm)
    w1, h1 = jpeg_size(q1)
    assert h1 > w1 and jpeg_size(q2) == (w1, h1)
    t2 = (out / "quick_frame02.jpg.txt").read_text()
    assert t2.startswith("emulsion=generic-neg\n")
    assert "\nframe=2\ncmyd=3 -2 0 1\n" in t2 and t2.endswith("rotate=90\n")
    # the noise reduction on the window's .cal profile (ft_share_detail)
    assert "\nnr_sensor=1\nnr_chroma=2\nnr_grain=0\nsharpen=0\n" in t2
    assert "rotate=" not in (out / "quick_frame01.jpg.txt").read_text()


@needs_cc
def test_engine_quick_jpeg_refusals(tools, window_scan, tmp_path):
    """a frame whose window ends before its last row: its end refused
    (the SOF0 height is fixed); a frame not in the preview: no balance
    of its own to print with"""
    cli = tools
    pv = preview_raw(tmp_path / "pv")
    wins = windows(tmp_path / "w", window_scan)
    raw = wins[0].read_bytes()
    px = int(re.search(r"^px=(\d+)$", Path(str(wins[0]) + ".txt")
                       .read_text(), re.M).group(1))
    line = px * 6                         # 16-bit RGB
    wins[0].write_bytes(raw[:len(raw) // 2 // line * line])
    _, _, r = quick_run(cli, pv, tmp_path, wins[:1], 0)
    assert r.returncode == 1
    # the frame's 36 mm of rows
    rows = round(36 / 25.4 * WIN_PPI)
    assert re.fullmatch(r"ftdev: frame 1: jpeg: \d+ of %d rows\n" % rows,
                        r.stderr), r.stderr
    # an empty preview: the frame is not in it (its balance)
    (tmp_path / "pv" / "strip.raw").write_bytes(b"")
    _, _, r = quick_run(cli, pv, tmp_path / "pv", wins[1:2], 0)
    assert (r.returncode, r.stderr) == \
        (1, "ftdev: jpeg: the frame is not in the preview (its balance)\n")


def srgb_to_linear(v):
    """8-bit sRGB levels -> linear 0..1"""
    np = pytest.importorskip("numpy")
    v = np.asarray(v, float) / 255
    return np.where(v <= 0.04045, v / 12.92, ((v + 0.055) / 1.055) ** 2.4)


def linear_to_srgb(v):
    """linear 0..1 -> sRGB levels (unrounded)"""
    np = pytest.importorskip("numpy")
    v = np.clip(v, 0, 1)
    return 255 * np.where(v <= 0.0031308, v * 12.92,
                          1.055 * v ** (1 / 2.4) - 0.055)


def box_downscale(pixels, width, height):
    """(h, w, 3) linear pixels box-averaged to height x width as the
    thumb is: output column = column x width // w, row likewise"""
    np = pytest.importorskip("numpy")
    h, w, _ = pixels.shape
    rows, cols = np.arange(h) * height // h, np.arange(w) * width // w
    # each box's first row and column: the map only grows
    first_rows = np.searchsorted(rows, np.arange(height))
    first_cols = np.searchsorted(cols, np.arange(width))
    box = np.add.reduceat(np.add.reduceat(pixels, first_rows, axis=0),
                          first_cols, axis=1)
    return box / (np.bincount(rows)[:, None, None] *
                  np.bincount(cols)[None, :, None])


# the thumb against the JPEG box-averaged in linear light, in 8-bit
# levels: measured mean 2.9, p99 10.2 on the synthetic frame at 160 px,
# which is the downscale's own q90 JPEG error (2.86, 10.1)
THUMB_MEAN_MAX = 3.5
THUMB_P99_MAX = 12.0


@needs_cc
def test_engine_quick_thumb(tools, window_scan, tmp_path):
    """plan Q8: a thumb with every JPEG (ftw_jpeg_begin's
    thumb_long_edge): its long side the edge asked (the frame scaled as
    ft_get_resized_size rounds it), never up; the JPEG's rows as printed,
    box-averaged in linear light (it matches the JPEG downscaled so,
    within JPEG's own error); the JPEG's EXIF Orientation (the JPEG the
    same bytes as without a thumb: test_engine_proxy_round_trip)"""
    np = pytest.importorskip("numpy")
    Image = pytest.importorskip("PIL.Image")
    import io
    pv = preview_raw(tmp_path / "pv", PV_FRAMES[:3], lines=2480)
    wins = windows(tmp_path / "w", window_scan)[:2]
    out, _, r = quick_run(tools, pv, tmp_path, wins, 0, "--thumb", 160,
                          name="thumbs")
    assert r.returncode == 0, r.stderr
    for n in (1, 2):
        jpg = (out / ("quick_frame%02d.jpg" % n)).read_bytes()
        thumb = (out / ("quick_frame%02d.thumb.jpg" % n)).read_bytes()
        assert re.search(r"^thumb %02d: %d$" % (n, len(thumb)), r.stdout,
                         re.M), r.stdout
        w, h = jpeg_size(jpg)
        tw, th = jpeg_size(thumb)
        scale = 160 / max(w, h)
        assert (tw, th) == (math.floor(w * scale + 0.5),
                            math.floor(h * scale + 0.5)) and max(tw, th) == 160
        assert thumb[:2] == b"\xff\xd8" and thumb[-2:] == b"\xff\xd9"
        assert exif_orientation(thumb) == exif_orientation(jpg)
        big = np.asarray(Image.open(io.BytesIO(jpg)).convert("RGB"))
        small = np.asarray(Image.open(io.BytesIO(thumb)).convert("RGB"))
        want = linear_to_srgb(box_downscale(srgb_to_linear(big), tw, th))
        d = np.abs(want - small)
        assert d.mean() <= THUMB_MEAN_MAX and \
            np.percentile(d, 99) <= THUMB_P99_MAX, \
            (n, d.mean(), np.percentile(d, 99))
    # an edge over the frame's long side: the frame's own size; no
    # thumb asked, none made
    whole, _, r = quick_run(tools, pv, tmp_path, wins[:1], 0, "--thumb",
                            5000, name="whole")
    assert r.returncode == 0, r.stderr
    assert jpeg_size((whole / "quick_frame01.thumb.jpg").read_bytes()) == \
        jpeg_size((whole / "quick_frame01.jpg").read_bytes())
    assert (whole / "quick_frame01.jpg").read_bytes() == \
        (out / "quick_frame01.jpg").read_bytes()


def stream_proxy(cli, base, path):
    """ftdev --stream <base> --proxy path: the strip's proxy DNG written
    -> (width, height, ppi, bytes) as ftdev says them"""
    r = subprocess.run([str(cli), "--stream", str(base), "--chunk", "99999",
                        "--proxy", str(path)], capture_output=True, text=True)
    assert r.returncode == 0, r.stderr
    m = re.search(r"^proxy (\d+) (\d+) (\d+) (\d+)$", r.stdout, re.M)
    return tuple(map(int, m.groups()))


def dng_text(b, tag):
    """an ASCII tag's text (NUL dropped)"""
    typ, count, at = dng_tags(b)[tag]
    assert typ == 2
    return b[at:at + count].rstrip(b"\0").decode()


@needs_cc
def test_engine_strip_proxy_is_the_strip_in_16bit(tools, tmp_path):
    """the strip's proxy (plan Q5, raw/strip.dng) at the preview's end: a
    linear 16-bit DNG of the whole strip's stats proxy, 512 px along (the
    stats edge) by 71 across for the 24 mm strip, rows across the film
    (Orientation 5), XResolution 525 ppi scaled with it (56), the
    preview's .desc as its ImageDescription and DateTime; its pixels the
    strip's transmittance (the synthetic 10^-density: its mean, per
    channel, kept by the resize)"""
    np = pytest.importorskip("numpy")
    base = preview_raw(tmp_path / "pv")
    Path(str(base) + ".raw.desc").write_text(
        "scan=2026-11-26_001 proxy\n2026:11:26 12:00:00\n")
    path = tmp_path / "strip.dng"
    said = stream_proxy(tools, base, path)
    b = path.read_bytes()
    w, h, rows = dng_pixels(b)
    assert said == (w, h, 56, len(b)) and (w, h) == (71, 512)
    assert len(b) < 220_000
    tags = dng_tags(b)
    assert tags[274][2] == 5
    num, den = struct.unpack_from("<II", b, tags[282][2])
    assert num / den == 56
    assert dng_text(b, 270) == "scan=2026-11-26_001 proxy"
    assert dng_text(b, 306) == "2026:11:26 12:00:00"
    got = np.frombuffer(rows, "<u2").reshape(h, w, 3) / 65535
    raw = np.fromfile(str(base) + ".raw", "<u2").reshape(-1, 666, 3)
    want = (raw.astype(float) - 400) / (14000 - 400)
    assert np.allclose(got.mean(axis=(0, 1)), want.mean(axis=(0, 1)),
                       rtol=0.005), (got.mean(axis=(0, 1)),
                                     want.mean(axis=(0, 1)))
    # no preview rows: no proxy
    (tmp_path / "pv" / "strip.raw").write_bytes(b"")
    r = subprocess.run([str(tools), "--stream", str(base), "--proxy",
                        str(tmp_path / "none.dng")], capture_output=True,
                       text=True)
    assert (r.returncode, r.stderr) == \
        (1, "ftdev: proxy: no strip preview rows\n")


@needs_cc
def test_engine_proxy_round_trip(tools, window_scan, tmp_path):
    """the proxy written and loaded back (ftw_proxy_load, as recover()
    does): the frame's JPEG and its .jpg.txt the same bytes as the scan's
    own (a thumb asked there too: it leaves the JPEG as it was); a proxy
    with other pixels leaves them too (a frame's balance is its own, the
    proxy is the strip's); a frame's DNG (over 512 px) and bytes that are
    no DNG are refused"""
    pv = preview_raw(tmp_path / "pv", PV_FRAMES[:3], lines=2480)
    wins = windows(tmp_path / "w", window_scan)[:1]
    proxy = tmp_path / "strip.dng"
    stream_proxy(tools, pv, proxy)
    scan, _, r = quick_run(tools, pv, tmp_path, wins, 0)
    assert r.returncode == 0, r.stderr
    assert not list(scan.glob("*.thumb.jpg"))
    back, _, r = quick_run(tools, pv, tmp_path, wins, 0, "--proxy", proxy,
                           "--thumb", 160, name="back")
    assert r.returncode == 0, r.stderr
    for name in ("quick_frame01.jpg", "quick_frame01.jpg.txt"):
        assert (back / name).read_bytes() == (scan / name).read_bytes()
    # the proxy 10 % darker: the strip's balance, not the frame's
    b = bytearray(proxy.read_bytes())
    first = len(b) - len(dng_pixels(bytes(b))[2])
    samples = struct.unpack_from("<%dH" % ((len(b) - first) // 2), b, first)
    struct.pack_into("<%dH" % len(samples), b, first,
                     *(v * 9 // 10 for v in samples))
    darker = tmp_path / "darker.dng"
    darker.write_bytes(bytes(b))
    other, _, r = quick_run(tools, pv, tmp_path, wins, 0, "--proxy", darker,
                            name="other")
    assert r.returncode == 0, r.stderr
    for name in ("quick_frame01.jpg", "quick_frame01.jpg.txt"):
        assert (other / name).read_bytes() == (scan / name).read_bytes()
    # a frame's DNG is no proxy; nor are bytes that are no DNG
    dngs, _, r = dng_run(tools, tmp_path / "d", wins)
    assert r.returncode == 0, r.stderr
    _, _, r = quick_run(tools, pv, tmp_path, wins, 0, "--proxy",
                        dngs / "dng_frame01.dng", name="frame")
    assert (r.returncode, r.stderr) == (1, "ftdev: proxy: not a strip proxy "
                                        "(705x1063 px: over 512 on a side)\n")
    junk = tmp_path / "junk.dng"
    junk.write_bytes(b"not a dng")
    _, _, r = quick_run(tools, pv, tmp_path, wins, 0, "--proxy", junk,
                        name="junk")
    assert r.returncode == 1 and r.stderr.startswith("ftdev: "), r.stderr


# the reference DNGs' synthetic inputs: the formulas of the generator
# that ran them once through Sancho's sc_archive as of 8ada137^ (the
# commit before 8ada137, which removed it; one-scan-path plan, task A1;
# the generator lives in the private notes), as libft's
# test_dng_reference.c has them
REF_CALIBRATION_LINES = 250       # 200 + 50, as a scan sends them
REF_WHITE_FROM_LINE = 185         # the lamp's white starts here
REF_PIXELS, REF_FIRST_PIXEL, REF_PPI = 48, 5, 3150
REF_CCD_LEAD_IN = 144             # CCD pixel = (p + first) x bin + this
REF_LINES = {1: 60, 2: 40}        # image lines per bin
REF_DATE_TIME = "2026:11:17 12:00:00"
# sha256 of the DNG sc_archive wrote for each set (476a3edd.., 73c8f79d..)
# with the window's NoiseProfile (tag 51041) since noise reduction: the
# rows as sc_archive wrote them
REF_DNG_SHA256 = {
    1: "a15d5702679227315182f77813ca98f0c5ddc646807003ddf7317c081e17c4e3",
    2: "540dd4b37b9c79294eeedf2c4de8ee44e424862aafaeb0e79805746d9010e53a",
}


def ref_calibration_value(line, index):
    """dark, then one line 87 % up, then white"""
    dark = 300 + (index * 7) % 40 + (line & 1)
    white = 2700 + (index * 13) % 900 + (line % 3)
    if line == REF_WHITE_FROM_LINE:
        return dark + (white - dark) * 87 // 100
    return white if line > REF_WHITE_FROM_LINE else dark


def ref_image_value(line, index, b):
    """a spread of levels"""
    return 250 + (line * 131 + index * 977 + b * 17) % 4000


def ref_lines(count, value):
    """count lines of little-endian u16 RGB samples value(line, index)"""
    n = REF_PIXELS * 3
    return b"".join(struct.pack("<%dH" % n, *(value(l, i) for i in range(n)))
                    for l in range(count))


def write_ref_window(raw, b):
    """the reference set at bin b as a window: raw and its .cal, .faul,
    .txt and .desc"""
    lines = REF_LINES[b]
    raw.write_bytes(ref_lines(lines, lambda l, i: ref_image_value(l, i, b)))
    Path(str(raw) + ".cal").write_bytes(
        ref_lines(REF_CALIBRATION_LINES, ref_calibration_value))
    # Faul Pixs: output pixel 4 in red; pixels 9 and 10 in blue
    ccd = [(p + REF_FIRST_PIXEL) * b + REF_CCD_LEAD_IN for p in (4, 9, 10)]
    Path(str(raw) + ".faul").write_bytes(
        ("Faul Pixs\n100\t0\n%d\t+999\n100\t0\n100\t0\n%d\t+999\n"
         "%d\t+999\n" % tuple(ccd)).encode())
    Path(str(raw) + ".txt").write_bytes(
        ("crop=0\nppi=%d\npx=%d\nx=%d\nlines=%d\ny=0\nbin=%d\n"
         "blklen=%d\n" % (REF_PPI, REF_PIXELS, REF_FIRST_PIXEL, lines, b,
                           REF_PIXELS * 6)).encode())
    description = ("holder=ref holder_type=24x217 ppi=%d bin=%d strip=ref "
                   "emulsion=generic-neg frame=0" % (REF_PPI, b))
    Path(str(raw) + ".desc").write_bytes(
        ("%s\n%s\n" % (description, REF_DATE_TIME)).encode())


def dng_tags(b):
    """a DNG's IFD0: {tag: (type, count, value)} (a SHORT's value
    unpacked, else the value or offset field)"""
    ifd = struct.unpack_from("<I", b, 4)[0]
    n = struct.unpack_from("<H", b, ifd)[0]
    tags = {}
    for i in range(n):
        tag, typ, cnt, val = struct.unpack_from("<HHII", b, ifd + 2 + 12 * i)
        tags[tag] = (typ, cnt, val & 0xFFFF if typ == 3 and cnt == 1 else val)
    return tags


def dng_pixels(b):
    """(width, height, the rows' bytes): the strips follow the header in
    order (ft_dng_stream), so the rows are one run from the first"""
    t = dng_tags(b)
    w, h = t[256][2], t[257][2]
    first = t[273][2] if t[273][1] == 1 else \
        struct.unpack_from("<I", b, t[273][2])[0]
    assert len(b) == first + w * h * 6
    return w, h, b[first:]


def dng_run(cli, d, wins, *args):
    """ftdev --dng into d/dng -> (out dir, {frame: (r0, c0, rows,
    cols)}, the run)"""
    out = d / "dng"
    out.mkdir(parents=True, exist_ok=True)
    r = subprocess.run([str(cli), "--dng", *map(str, args), "-o", str(out),
                        *map(str, wins)], capture_output=True, text=True)
    boxes = {int(m[0]): tuple(map(int, m[1:])) for m in re.findall(
        r"^dng (\d+): \d+ \d+ box=(\d+) (\d+) (\d+) (\d+) \{", r.stdout,
        re.M)}
    return out, boxes, r


def dng_digests(r):
    """{frame: ftw_dng_end's {"sha256", "bytes"}} from a dng_run's run"""
    return {int(m[0]): json.loads(m[1]) for m in re.findall(
        r"^dng (\d+): \d+ \d+ box=\d+ \d+ \d+ \d+ (\{.*\})$", r.stdout, re.M)}


@needs_cc
@pytest.mark.parametrize("chunk", [1, 7, 0, 99999])
@pytest.mark.parametrize("b", [1, 2])
def test_engine_dng_window_is_the_archive_dng(tools, tmp_path, b, chunk):
    """frame 0 (the whole window) is, byte for byte, the DNG Sancho's
    archive wrote for the same synthetic lines with the window's
    NoiseProfile added (its sha256 pinned; one-scan-path plan A1),
    however the lines are chunked"""
    write_ref_window(tmp_path / "win.raw", b)
    out, boxes, r = dng_run(tools, tmp_path, [tmp_path / "win.raw"],
                            "--frame", 0, "--chunk", chunk)
    assert r.returncode == 0, r.stderr
    got = (out / "dng_frame00.dng").read_bytes()
    assert hashlib.sha256(got).hexdigest() == REF_DNG_SHA256[b]
    assert boxes[0][:2] == (0, 0)
    # ftw_dng_end's digest, worked out as the bytes went out
    assert dng_digests(r)[0] == {"sha256": REF_DNG_SHA256[b],
                                 "bytes": len(got)}


@needs_cc
def test_engine_dng_frames_are_window_crops(tools, window_scan, tmp_path):
    """a share frame's DNG is its box cut out of the whole window's DNG
    (one flat field, realign and repair); its size is the box; its
    Orientation the print's turn (5; 2 for frame 2, turned 90), as the
    live JPEG's"""
    wins = windows(tmp_path / "w", window_scan)
    out0, _, r = dng_run(tools, tmp_path / "a", wins[:2], "--frame", 0)
    assert r.returncode == 0, r.stderr
    # --frame 0 over two windows: the second overwrites the first's file;
    # window 1's whole DNG is the one wanted, so run it alone
    out0, _, r = dng_run(tools, tmp_path / "a1", wins[:1], "--frame", 0)
    assert r.returncode == 0, r.stderr
    W, H, whole = dng_pixels((out0 / "dng_frame00.dng").read_bytes())
    out1, boxes, r = dng_run(tools, tmp_path / "b", wins[:2], "--print",
                             wins[0].parent / "strip.print")
    assert r.returncode == 0, r.stderr
    r0, c0, nr, nc = boxes[1]
    f1 = (out1 / "dng_frame01.dng").read_bytes()
    w, h, px = dng_pixels(f1)
    assert (w, h) == (nc, nr)
    assert px == b"".join(whole[((r0 + y) * W + c0) * 6:
                                ((r0 + y) * W + c0 + nc) * 6]
                          for y in range(nr))
    assert dng_tags(f1)[274][2] == 5
    assert dng_tags((out1 / "dng_frame02.dng").read_bytes())[274][2] == 2


@needs_cc
def test_engine_dng_is_the_jpeg_size(tools, window_scan, tmp_path):
    """spec rule 3: the JPEG has the DNG's pixel size (one box)"""
    cli = tools
    pv = preview_raw(tmp_path / "pv")
    wins = windows(tmp_path / "w", window_scan)
    q, _, r = quick_run(cli, pv, tmp_path, wins, 0)
    assert r.returncode == 0, r.stderr
    out, boxes, r = dng_run(cli, tmp_path / "d", wins)
    assert r.returncode == 0, r.stderr
    for n in (1, 2, 3):
        w, h, _ = dng_pixels((out / ("dng_frame%02d.dng" % n)).read_bytes())
        assert jpeg_size((q / ("quick_frame%02d.jpg" % n)).read_bytes()) == \
            (w, h)


@needs_cc
@pytest.mark.parametrize("chunk", [1, 0])
def test_engine_dng_digest_is_the_files(tools, window_scan, tmp_path, chunk):
    """ftw_dng_end's out (scan.json's frames[].raw): the SHA-256 and size
    of every byte the handle gave, header and rows, for each frame of
    windows scanned at once, whatever the chunking (SubtleCrypto has no
    incremental digest: the engine's ft_sha256 works it out as the bytes
    go out)"""
    wins = windows(tmp_path / "w", window_scan)
    out, _, r = dng_run(tools, tmp_path, wins, "--chunk", chunk, "--print",
                        wins[0].parent / "strip.print")
    assert r.returncode == 0, r.stderr
    digests = dng_digests(r)
    assert sorted(digests) == [1, 2, 3]
    for n, d in digests.items():
        b = (out / ("dng_frame%02d.dng" % n)).read_bytes()
        assert d == {"sha256": hashlib.sha256(b).hexdigest(),
                     "bytes": len(b)}


@needs_cc
def test_engine_dng_refusals(tools, window_scan, tmp_path):
    """a short window fails its frame's end ("dng: R of N rows"); a
    frame the .txt does not hold is refused at its begin"""
    wins = windows(tmp_path / "w", window_scan)
    raw = wins[0].read_bytes()
    px = int(re.search(r"^px=(\d+)$", Path(str(wins[0]) + ".txt")
                       .read_text(), re.M).group(1))
    line = px * 6                         # 16-bit RGB
    wins[0].write_bytes(raw[:len(raw) // 2 // line * line])
    _, _, r = dng_run(tools, tmp_path / "s", wins[:1])
    assert r.returncode == 1 and "dng: " in r.stderr and " rows" in r.stderr
    _, _, r = dng_run(tools, tmp_path / "f", wins[1:2], "--frame", 9)
    assert r.returncode == 1 and r.stderr.startswith("ftdev: ")


# a re-render against the scan-time JPEG (plan risk: the DNG's 16-bit
# steps and the job's film base to 0.0001 D), in 8-bit levels: measured
# mean 0.08, p99 2, worst 8 on the synthetic frames (the JPEG's own
# blocks spread a step); without the job (the base estimated): mean 0.44
SAME_MEAN_MAX = 0.25
SAME_P99_MAX = 2
SAME_WORST_MAX = 16


def same_picture(a, b):
    """two JPEGs (bytes) show the same picture: the same size and EXIF
    Orientation, their pixels a few levels apart at most (SAME_*);
    asserted -> (mean, p99, worst)"""
    np = pytest.importorskip("numpy")
    Image = pytest.importorskip("PIL.Image")
    import io
    assert jpeg_size(a) == jpeg_size(b)
    assert exif_orientation(a) == exif_orientation(b)
    pa = np.asarray(Image.open(io.BytesIO(a)).convert("RGB"), int)
    pb = np.asarray(Image.open(io.BytesIO(b)).convert("RGB"), int)
    d = np.abs(pa - pb)
    got = (d.mean(), np.percentile(d, 99), d.max())
    assert got[0] <= SAME_MEAN_MAX and got[1] <= SAME_P99_MAX and \
        got[2] <= SAME_WORST_MAX, got
    return got


def render_run(cli, raw, proxy, print_, frame, out, *args):
    """ftdev --render (args: --job, --thumb, --chunk; proxy None: none)
    into out -> (the JPEG's bytes or None, the run)"""
    out.mkdir(parents=True, exist_ok=True)
    r = subprocess.run([str(cli), "--render",
                        *(["--proxy", str(proxy)] if proxy else []),
                        "--print", str(print_), "--frame", str(frame),
                        *map(str, args), "-o", str(out), str(raw)],
                       capture_output=True, text=True)
    jpg = out / ("render_frame%02d.jpg" % frame)
    return (jpg.read_bytes() if r.returncode == 0 else None), r


def made_scan(tools, d, scan):
    """a scan as the page writes it, made with ftdev: the preview (3
    frames) streamed, its job text and its proxy (strip.dng); windows 1
    and 2 (frame 2 turned 90, clicks 3 -2 0 1) as their scan-time JPEGs
    with thumbs (each frame's balance its preview crop's, as the page's)
    and their DNGs -> (job path, proxy path, quick dir, dng dir, windows)"""
    pv = preview_raw(d / "pv", PV_FRAMES[:3], lines=2480)
    wins = windows(d / "w", scan)[:2]
    _, _, job = stream_run(tools, pv, "--chunk", 99999)
    (d / "job.txt").write_text(job)
    stream_proxy(tools, pv, d / "strip.dng")
    quick, _, q = quick_run(tools, pv, d, wins, 0, "--proxy",
                            d / "strip.dng", "--thumb", 160)
    assert q.returncode == 0, q.stderr
    dngs, _, r = dng_run(tools, d / "d", wins, "--print",
                         wins[0].parent / "strip.print")
    assert r.returncode == 0, r.stderr
    return d / "job.txt", d / "strip.dng", quick, dngs, wins


@needs_cc
def test_engine_render_is_the_scan_jpeg(tools, window_scan, tmp_path):
    """re-apply (plan C1): a frame's JPEG made again from its DNG with the
    scan's recipe (strip.print, the job's film base; the frame's own
    balance, measured from the DNG) has the scan-time JPEG's size and turn
    (frame 2's in the Orientation), its text the scan's print but the
    base's rounding and the balance, its thumb the scan's size; the same
    bytes however the rows come, and with no proxy (the strip's balance
    prints no frame); another recipe moves the pixels. Not the scan-time
    JPEG's pixels here: its balance is its preview crop's, and this
    synthetic preview's frames are other pictures than the window's"""
    job, proxy, quick, dngs, wins = made_scan(tools, tmp_path, window_scan)
    pr = wins[0].parent / "strip.print"
    made = {}
    for n in (1, 2):
        raw = dngs / ("dng_frame%02d.dng" % n)
        runs = [render_run(tools, raw, proxy, pr, n, tmp_path / ("r%d_%d" % (
            n, chunk)), "--job", job, "--thumb", 160, "--chunk", chunk)
            for chunk in (1, 64, 0, 99999)]
        runs.append(render_run(tools, raw, None, pr, n, tmp_path / (
            "r%d_none" % n), "--job", job, "--thumb", 160))
        for jpg, r in runs:
            assert jpg is not None, r.stderr
            assert jpg == runs[0][0]
        assert re.search(r"^render %02d: \d+ %d$" % (n, len(runs[0][0])),
                         runs[1][1].stdout, re.M), runs[1][1].stdout
        made[n] = runs[0][0]
        scan_jpg = (quick / ("quick_frame%02d.jpg" % n)).read_bytes()
        assert jpeg_size(made[n]) == jpeg_size(scan_jpg)
        assert exif_orientation(made[n]) == (5 if n == 1 else 2)
        out = tmp_path / ("r%d_1" % n)
        text = (out / ("render_frame%02d.jpg.txt" % n)).read_text()
        want = (quick / ("quick_frame%02d.jpg.txt" % n)).read_text()
        keep = re.compile(r"^(emulsion|frame|cmyd|rotate|nr_\w+|sharpen)=.*$",
                          re.M)
        assert keep.findall(text) == keep.findall(want)
        assert "\nbase=0.21 0.4 0.6\n" in text, text
        thumb = (out / ("render_frame%02d.thumb.jpg" % n)).read_bytes()
        assert jpeg_size(thumb) == jpeg_size(
            (quick / ("quick_frame%02d.thumb.jpg" % n)).read_bytes())
    # other clicks: another picture
    other = tmp_path / "other.print"
    other.write_text("emulsion = generic-neg\n\n[frame 1]\ncmyd = 0 0 0 4\n")
    jpg, r = render_run(tools, dngs / "dng_frame01.dng", proxy, other, 1,
                        tmp_path / "other", "--job", job)
    assert jpg is not None, r.stderr
    with pytest.raises(AssertionError):
        same_picture(jpg, made[1])


@needs_cc
def test_engine_render_refusals(tools, window_scan, tmp_path):
    """a render refuses a DNG cut short (its last strip outside the file),
    one whose strips are no longer one run (rows a band at a time need
    that), a proxy that is a frame's DNG, and bytes that are no DNG; each
    with the reason, nothing written"""
    job, proxy, _, dngs, wins = made_scan(tools, tmp_path, window_scan)
    pr = wins[0].parent / "strip.print"
    b = (dngs / "dng_frame01.dng").read_bytes()
    cut = tmp_path / "cut.dng"
    cut.write_bytes(b[:-1])
    jpg, r = render_run(tools, cut, proxy, pr, 1, tmp_path / "c")
    assert jpg is None and re.fullmatch(
        r"ftdev: dng: strip \d+ outside the file\n", r.stderr), r.stderr
    # two strips' offsets swapped: still a DNG ft_parse_dng reads
    t = dng_tags(b)
    assert t[273][1] > 2
    swapped = bytearray(b)
    at = t[273][2]
    swapped[at + 4:at + 8], swapped[at + 8:at + 12] = \
        b[at + 8:at + 12], b[at + 4:at + 8]
    (tmp_path / "swapped.dng").write_bytes(bytes(swapped))
    jpg, r = render_run(tools, tmp_path / "swapped.dng", proxy, pr, 1,
                        tmp_path / "s")
    assert jpg is None and r.stderr == (
        "ftdev: dng: strip 1 not after strip 0 (the strips are not in one "
        "run)\n"), r.stderr
    jpg, r = render_run(tools, dngs / "dng_frame01.dng",
                        dngs / "dng_frame02.dng", pr, 1, tmp_path / "p")
    assert jpg is None and "not a strip proxy" in r.stderr, r.stderr
    junk = tmp_path / "junk.dng"
    junk.write_bytes(b"not a dng")
    jpg, r = render_run(tools, junk, proxy, pr, 1, tmp_path / "j")
    assert jpg is None and r.stderr == \
        "ftdev: dng: not a little-endian TIFF\n", r.stderr
    for d in ("c", "s", "p", "j"):
        assert not list((tmp_path / d).iterdir())


@needs_cc
@pytest.mark.parametrize("chunk", [1, 7, 0, 65536])
def test_engine_sha256_in_pieces(tools, window_scan, tmp_path, chunk):
    """ftw_sha256_* (the viewer's check of a raw before a render): a
    file's SHA-256 a piece at a time is hashlib's (FIPS 180-4's "" and
    "abc" among them) and its size, whatever the pieces; a DNG's is
    ftw_dng_end's"""
    files = {"empty": b"", "abc": b"abc", "two": b"a" * 64 + b"b" * 65}
    for name, b in files.items():
        (tmp_path / name).write_bytes(b)
    wins = windows(tmp_path / "w", window_scan)[:1]
    out, _, r = dng_run(tools, tmp_path, wins)
    assert r.returncode == 0, r.stderr
    dng = out / "dng_frame01.dng"
    for path in [tmp_path / n for n in files] + [dng]:
        got = json.loads(cli_out(tools, "--sha256", "--chunk", chunk, path))
        b = path.read_bytes()
        assert got == {"sha256": hashlib.sha256(b).hexdigest(),
                       "bytes": len(b)}
    assert json.loads(cli_out(tools, "--sha256", tmp_path / "abc")) == {
        "sha256": "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61"
                  "f20015ad", "bytes": 3}
    assert dng_digests(r)[1] == json.loads(cli_out(tools, "--sha256", dng))


# libft's ft_estimate_depth_of_field95 (ft_focus.c, the focus survey 2026-10-15/16's
# fit): K (1+m)/m^2 x bin, m = p x scale; K and the default p pinned here
DOF95_K, LENS_P = 980.0, 3.4799e-4
LENS_2P = ("film = 1468601.0\nw = 268105.0\nfl = 317836.0\n"
           "p = 6.9598e-04\n")


def dof95(scale, b, p=LENS_P):
    m = p * scale
    return DOF95_K * (1 + m) / (m * m) * max(b, 1)


PPIS = (1220, 1730, 2450, 3000, 3460, 4000, 4800, 6300)  # the landing page's

# a measured Dmax table (dmax.txt, ft_dmax_text.h): the preview's 6300 and
# a 2000 window, numbers of the kind the scanner measures
DMAX_TXT = ("# scale dark_lines white_lines dark_r dark_g dark_b span_r"
            " span_g span_b sigma_r sigma_g sigma_b taken\n"
            "6300 185 53 330 345 345 3300 1990 2120 3.1 3.1 3.2 2026-11-16\n"
            "2000 185 53 333 347 347 11580 6915 7170 3.1 3.1 3.15"
            " 2026-11-17\n")


def write_burst(base, noise=3, span=3000, px=64):
    """a preview's calibration lines as the scanner sends them (base.cal,
    base.txt; 525 ppi x bin 12): 200 dark lines, +-noise in a
    checkerboard (sigma = noise x sqrt(200 / 199)), then 50 white"""
    values = []
    for line in range(250):
        for pixel in range(px):
            for channel in range(3):
                v = 300 + channel * 10
                if line < 200:
                    v += noise if (line + pixel) % 2 == 0 else -noise
                else:
                    v += span
                values.append(v)
    Path(str(base) + ".cal").write_bytes(
        struct.pack("<%dH" % len(values), *values))
    Path(str(base) + ".txt").write_text(
        "px=%d\nppi=525\nbin=12\nx=2\n" % px)


def cli_json(run, *args):
    r = run(list(map(str, args)))
    assert r.returncode == 0, r.stdout + r.stderr
    return json.loads(r.stdout)


@needs_cc
def test_engine_dmax_is_measured(tools, tmp_path):
    """the landing page's Dmax is measured, never modelled: null (#N/A)
    without a measurement; a burst's span over its read noise
    (ftw_dmax_measure), carried to each ppi by libft (ft_estimate_dmax),
    to one decimal, with where and when it was measured"""
    run = lambda a: subprocess.run([str(tools), *map(str, a)],
                                   capture_output=True, text=True)
    res = cli_json(run, "--resolutions", *PPIS)
    assert [r["ppi"] for r in res] == list(PPIS)
    assert all(r["dmax"] is None for r in res)

    write_burst(tmp_path / "pv")
    r = run(["--dmax-measure", tmp_path / "pv", "2026-11-17"])
    assert r.returncode == 0, r.stderr
    table = tmp_path / "dmax.txt"
    table.write_text(r.stdout)
    rows = [x.split() for x in r.stdout.splitlines() if x[:1] != "#"]
    assert len(rows) == 1
    assert rows[0][:3] == ["6300", "200", "50"]
    assert rows[0][-1] == "2026-11-17"
    sigma = 3 * math.sqrt(200 / 199)
    assert [float(x) for x in rows[0][9:12]] == [pytest.approx(sigma,
                                                               abs=1e-3)] * 3
    dmax = math.log10(3000 / sigma)
    assert cli_json(run, "--dmax", table, 6300) == pytest.approx(dmax,
                                                                 abs=1e-3)
    res = cli_json(run, "--resolutions", "--dmax", table, *PPIS)
    for x in res:
        est = cli_json(run, "--dmax", table, x["ppi"])
        assert est is not None
        assert x["dmax"] == float("%.1f" % est)
        assert x["dmax_scale"] == 6300 and x["dmax_taken"] == "2026-11-17"
    # more light per sample at a lower scale: more Dmax
    assert res[0]["dmax"] > res[-1]["dmax"]
    assert cli_json(run, "--dmax", table, 6301) is None
    assert cli_json(run, "--dmax", table, 0) is None

    # a lamp twice as bright: the same scale's row replaced, +log10(2)
    write_burst(tmp_path / "bright", span=6000)
    r = run(["--dmax-measure", tmp_path / "bright", "2026-11-18", table])
    assert r.returncode == 0, r.stderr
    table.write_text(r.stdout)
    rows = [x.split() for x in r.stdout.splitlines() if x[:1] != "#"]
    assert len(rows) == 1 and rows[0][-1] == "2026-11-18"
    assert cli_json(run, "--dmax", table, 6300) - dmax == \
        pytest.approx(math.log10(2), abs=1e-3)

    # refused: no read noise to measure (a flat burst), a burst too short
    write_burst(tmp_path / "flat", noise=0)
    r = run(["--dmax-measure", tmp_path / "flat", "2026-11-18"])
    assert r.returncode == 1 and "no noise" in r.stderr
    cal = tmp_path / "pv.cal"
    cal.write_bytes(cal.read_bytes()[:64 * 6 * 30])
    r = run(["--dmax-measure", tmp_path / "pv", "2026-11-18"])
    assert r.returncode == 1 and "dark" in r.stderr



def node_bin():
    """a node of 22 or later: NODE, the PATH's, /usr/bin/node. Node 20's
    V8 crashes in its GC while the wasm memory grows (SIGSEGV)."""
    for n in (os.environ.get("NODE"), shutil.which("node"), "/usr/bin/node"):
        if not n or not Path(n).exists():
            continue
        r = subprocess.run([n, "-p", "process.versions.node.split('.')[0]"],
                           capture_output=True, text=True)
        if r.returncode == 0 and int(r.stdout) >= 22:
            return n
    return None


NODE = node_bin()
needs_wasm = pytest.mark.skipif(
    not (WASI_SDK / "bin" / "clang").exists() or NODE is None,
    reason="needs the wasi-sdk (WASI_SDK) and node >= 22 (NODE)")

# libc's own (stdio flushed at exit, the clock): the page stubs them.
# Nothing that opens or reads files.
WASM_IMPORTS = {"clock_time_get", "fd_close", "fd_seek", "fd_write"}
# the page's GPU step (quixote/engine/qx_gpu.c, quixote/www/gpu.js)
GPU_IMPORTS = {"reduce_noise"}


@pytest.fixture(scope="module")
def wasm(tools):
    """the page's engine, ftdev under WASI, and the page's engine with
    libft's noise reduction for the GPU step (ftweb_cpu.wasm: node has no
    WebGPU; the worker's JPEGs on it are ftdev's, byte for byte)"""
    make("-C", FTWEB, "wasm", "WASI_SDK=%s" % WASI_SDK)
    return (FTWEB / "ftweb.wasm", FTWEB / "ftdev.wasm",
            FTWEB / "ftweb_cpu.wasm")


@needs_cc
@needs_wasm
def test_wasm_module_imports_and_exports(wasm):
    js = ("const m=new WebAssembly.Module(require('fs').readFileSync("
          "process.argv[1]));console.log(JSON.stringify([WebAssembly.Module"
          ".imports(m),WebAssembly.Module.exports(m).map(e=>e.name)]))")
    r = subprocess.run([NODE, "-e", js, str(wasm[0])], capture_output=True,
                       text=True)
    assert r.returncode == 0, r.stderr
    imports, exports = json.loads(r.stdout)
    assert {i["module"] for i in imports} == {"wasi_snapshot_preview1",
                                              "qx_gpu"}
    assert {i["name"] for i in imports
            if i["module"] == "wasi_snapshot_preview1"} == WASM_IMPORTS
    # the noise reduction is the GPU's: no CPU copy in the page's engine
    assert {i["name"] for i in imports if i["module"] == "qx_gpu"} == \
        GPU_IMPORTS
    for name in ("ftw_new", "ftw_alloc", "ftw_frame_add", "ftw_frame_split",
                 "ftw_frame_merge", "ftw_frames_set", "ftw_frames_redetect",
                 "ftw_jpeg_begin", "ftw_jpeg_lines", "ftw_jpeg_end",
                 "ftw_jpeg_abort", "ftw_dng_begin", "ftw_dng_lines",
                 "ftw_dng_end", "ftw_dng_abort", "ftw_decode_table",
                 "ftw_dark_offsets", "ftw_version", "ftw_strip_proxy",
                 "ftw_proxy_load", "ftw_render_begin", "ftw_render_measure",
                 "ftw_render_rows",
                 "ftw_render_end", "ftw_render_abort", "ftw_sha256_begin",
                 "ftw_sha256_update", "ftw_sha256_end", "ftw_holder_decide",
                 "ftw_scan_state", "ftw_scan_check", "memory"):
        assert name in exports
    # light: the page's logic in C (qx_*.c, -Oz) took it from ~320 KB
    assert wasm[0].stat().st_size < 450_000


@needs_cc
@needs_wasm
def test_wasm_makes_the_native_bytes(wasm, tools, window_scan, tmp_path):
    """the page's outputs, the quick JPEGs with their thumbs, the DNGs
    with their digests and the strip's proxy, written by the wasm build
    are the native build's, byte for byte"""
    pv = preview_raw(tmp_path / "pv")
    wins = windows(tmp_path / "w", window_scan)
    pr = str(wins[0].parent / "strip.print")
    wasi = [NODE, "--no-warnings", str(FTWEB / "wasi_run.mjs"), str(wasm[1]),
            str(tmp_path)]
    proxies = []
    for name, cmd in (("native", [str(tools)]), ("wasm", wasi)):
        path = tmp_path / ("%s.dng" % name)
        r = subprocess.run([*cmd, "--stream", str(pv), "--chunk", "99999",
                            "--proxy", str(path)], capture_output=True,
                           text=True)
        assert r.returncode == 0, r.stdout + r.stderr
        proxies.append((r.stdout, path.read_bytes()))
    assert proxies[0] == proxies[1]
    for k, args in enumerate((["--quick", str(pv), "--print", pr, "--thumb",
                               "96"],
                              ["--dng", "--print", pr])):
        got = []
        for name, cmd in (("native", [str(tools)]), ("wasm", wasi)):
            out = tmp_path / ("%s%d" % (name, k))
            out.mkdir()
            r = subprocess.run([*cmd, *args, "-o", str(out),
                                *map(str, wins)], capture_output=True,
                               text=True)
            assert r.returncode == 0, r.stdout + r.stderr
            got.append((r.stdout, r.stderr,
                        {p.name: p.read_bytes() for p in out.iterdir()}))
        assert got[0][2] and got[0] == got[1], args[0]


@needs_cc
@needs_wasm
def test_wasm_dmax_is_native(wasm, tools, tmp_path):
    lens = tmp_path / "focus.txt"
    lens.write_text(LENS_2P)
    dmax = tmp_path / "dmax.txt"
    dmax.write_text(DMAX_TXT)
    write_burst(tmp_path / "pv")
    for args in (["--resolutions", *map(str, PPIS)],
                 ["--resolutions", "--lens", str(lens), "--dmax", str(dmax),
                  *map(str, PPIS)],
                 ["--dmax", str(dmax), "1220"],
                 ["--dmax-measure", str(tmp_path / "pv"), "2026-11-17",
                  str(dmax)]):
        n = subprocess.run([str(tools), *args], capture_output=True,
                           text=True)
        w = subprocess.run([NODE, "--no-warnings",
                            str(FTWEB / "wasi_run.mjs"), str(wasm[1]),
                            str(tmp_path), *args], capture_output=True,
                           text=True)
        assert n.returncode == 0 and w.returncode == 0, w.stderr
        assert w.stdout == n.stdout


# the page's worker (quixote/www/ftweb.js) run in node: self, fetch and
# the messages faked, the ops called as review.js calls them
WORKER_JS = r'''
// in a function: the worker's own top-level names stay its own
(async () => {
  const fs = require("fs"), vm = require("vm");
  const [jsPath, wasmPath, pv, win, print, dir] = process.argv.slice(1);
  const bytes = f => new Uint8Array(fs.readFileSync(f));
  const read = f => fs.readFileSync(f, "utf8");
  globalThis.fetch = async () => new Response(fs.readFileSync(wasmPath),
    { headers: { "content-type": "application/wasm" } });
  const waits = new Map();
  let next = 1;
  globalThis.self = {
    postMessage(m) {
      const [ok, no] = waits.get(m.id);
      waits.delete(m.id);
      if (m.err) no(new Error(m.err));
      else ok(m.r);
    },
  };
  vm.runInThisContext(read(jsPath), { filename: jsPath });
  const ft = (op, ...a) => new Promise((ok, no) => {
    const id = next++;
    waits.set(id, [ok, no]);
    self.onmessage({ data: { id, op, a } });
  });
  const version = await ft("version");
  await ft("printLoad", read(print));
  await ft("streamBegin", bytes(pv + ".raw.cal"), read(pv + ".raw.txt"),
           null, 0);
  await ft("streamFeed", bytes(pv + ".raw"));
  await ft("streamEnd");
  // dust on a preview frame (review.js pvDust): its rows back unchanged
  // print the same; a band of them darkened prints otherwise; null: as
  // scanned again
  const eq = (a, b) => a.length === b.length && a.every((x, i) => x === b[i]);
  const p0 = (await ft("previewPrint", 1, 200)).rgba;
  const fr = await ft("previewFrame", 1);
  await ft("previewDust", 1, fr.rows);
  const same = (await ft("previewPrint", 1, 200)).rgba, dusted = await ft("previewDusted", 1);
  const dark = fr.rows.slice();
  for (let i = 0; i < dark.length; i++) if (Math.floor(i / 6) % fr.columns < 20) dark[i] = 0;
  await ft("previewDust", 1, dark);
  const other = (await ft("previewPrint", 1, 200)).rgba;
  await ft("previewDust", 1, null);
  const back = (await ft("previewPrint", 1, 200)).rgba, undusted = await ft("previewDusted", 1);
  const dust = { whole: fr.rows.length === fr.columns * fr.count * 6, dusted, undusted,
                 same: eq(p0, same), other: !eq(p0, other), back: eq(p0, back) };
  const proxy = await ft("stripProxy", "", "");
  fs.writeFileSync(dir + "/strip.dng", proxy);
  await ft("proxyLoad", proxy);
  const cal = bytes(win + ".cal"), meta = read(win + ".txt");
  const j = await ft("jpegBegin", 1, cal, meta, null, null, 96);
  const d = await ft("dngBegin", 1, cal, meta, null, "", "");
  const f = await ft("feed", [d.handle], [j.handle], bytes(win));
  if (f.dng[0].err || f.jpeg[0].err)
    throw new Error(f.dng[0].err || f.jpeg[0].err);
  const digest = await ft("dngEnd", d.handle);
  const end = await ft("jpegEnd", j.handle);
  fs.writeFileSync(dir + "/frame01.dng",
                   Buffer.concat([d.head, f.dng[0].bytes]));
  fs.writeFileSync(dir + "/frame01.jpg",
                   Buffer.concat([j.jpg, f.jpeg[0].jpg, end.jpg]));
  fs.writeFileSync(dir + "/frame01.thumb.jpg", end.thumb);
  console.log(JSON.stringify({ version, digest, text: end.text, dust }));
})().catch(e => {
  console.error(e.stack || e.message);
  process.exit(1);
});
'''


@needs_cc
@needs_wasm
def test_wasm_worker_ops_are_ftdevs(wasm, tools, window_scan, tmp_path):
    """the worker's ops (seam B, as review.js calls them; on
    ftweb_cpu.wasm, the noise reduction in C as ftdev's): version, the
    strip's proxy written (stripProxy) and loaded back (proxyLoad), a
    frame's JPEG with its thumb (jpegBegin's thumb edge; jpegEnd's jpg,
    thumb and text) and its DNG with its digest (dngEnd) are ftdev's
    files, byte for byte; a preview frame's dust copy (previewFrame,
    previewDust, previewDusted): its own rows back print the same, others
    print otherwise, none prints as scanned"""
    pv = preview_raw(tmp_path / "pv", PV_FRAMES[:3], lines=2480)
    wins = windows(tmp_path / "w", window_scan)[:1]
    pr = wins[0].parent / "strip.print"
    out = tmp_path / "worker"
    out.mkdir()
    r = subprocess.run([NODE, "-e", WORKER_JS,
                        str(ROOT / "quixote" / "www" / "ftweb.js"),
                        str(wasm[2]), str(pv), str(wins[0]), str(pr),
                        str(out)], capture_output=True, text=True)
    assert r.returncode == 0, r.stderr
    said = json.loads(r.stdout)
    assert said["version"] == "1.0.0-alpha1"
    assert said["dust"] == {"whole": True, "dusted": 1, "undusted": 0,
                            "same": True, "other": True, "back": True}
    stream_proxy(tools, pv, tmp_path / "strip.dng")
    assert (out / "strip.dng").read_bytes() == \
        (tmp_path / "strip.dng").read_bytes()
    quick, _, q = quick_run(tools, pv, tmp_path, wins, 0, "--thumb", 96)
    assert q.returncode == 0, q.stderr
    for got, want in (("frame01.jpg", "quick_frame01.jpg"),
                      ("frame01.thumb.jpg", "quick_frame01.thumb.jpg")):
        assert (out / got).read_bytes() == (quick / want).read_bytes(), got
    assert said["text"] == (quick / "quick_frame01.jpg.txt").read_text()
    dngs, _, d = dng_run(tools, tmp_path / "d", wins, "--print", pr)
    assert d.returncode == 0, d.stderr
    b = (out / "frame01.dng").read_bytes()
    assert b == (dngs / "dng_frame01.dng").read_bytes()
    assert said["digest"] == {"sha256": hashlib.sha256(b).hexdigest(),
                              "bytes": len(b)}


# the viewer's ops (quixote/www/ftweb.js) in node: a raw's digest in
# pieces, then a frame rendered from it in bands of 64 rows, the recipe
# by the print setters; the review's own engine (w) keeps its print
RENDER_WORKER_JS = r"""
(async () => {
  const fs = require("fs"), vm = require("vm");
  const [jsPath, wasmPath, raw, proxy, job, dir] = process.argv.slice(1);
  const bytes = f => new Uint8Array(fs.readFileSync(f));
  globalThis.fetch = async () => new Response(fs.readFileSync(wasmPath),
    { headers: { "content-type": "application/wasm" } });
  const waits = new Map();
  let next = 1;
  globalThis.self = {
    postMessage(m) {
      const [ok, no] = waits.get(m.id);
      waits.delete(m.id);
      if (m.err) no(new Error(m.err));
      else ok(m.r);
    },
  };
  vm.runInThisContext(fs.readFileSync(jsPath, "utf8"), { filename: jsPath });
  const ft = (op, ...a) => new Promise((ok, no) => {
    const id = next++;
    waits.set(id, [ok, no]);
    self.onmessage({ data: { id, op, a } });
  });
  const said = p => p.then(() => "ok", e => e.message);
  // the review's print on the main engine
  await ft("printNew", "generic-neg");
  const b = bytes(raw);
  await ft("sha256Begin");
  for (let at = 0; at < b.length; at += 1 << 20)
    await ft("sha256Update", b.subarray(at, at + (1 << 20)));
  const digest = await ft("sha256End");
  const noneBegun = await said(ft("sha256Update", b.subarray(0, 4)));
  const head = b.subarray(0, Math.min(b.length, 262144));
  const r = await ft("renderBegin", { frame: 2, stock: "generic-neg", look: "",
    cmyd: [3, -2, 0, 1], rotate: 90, job: fs.readFileSync(job, "utf8"),
    thumb: 96 }, bytes(proxy), head, b.length);
  const parts = [r.jpg];
  // the frame's own balance first: every row once (the last begins the
  // JPEG)
  let measured = 0;
  for (let at = r.data; ; at += 64 * r.rowBytes) {
    const x = await ft("renderMeasure", b.subarray(at, at + 64 * r.rowBytes));
    parts.push(x.jpg);
    measured++;
    if (!x.left) break;
  }
  let bands = 0;
  for (let at = r.data; ; at += 64 * r.rowBytes) {
    const x = await ft("renderRows", b.subarray(at, at + 64 * r.rowBytes));
    parts.push(x.jpg);
    bands++;
    if (!x.left) break;
  }
  const e = await ft("renderEnd");
  parts.push(e.jpg);
  fs.writeFileSync(dir + "/frame02.jpg", Buffer.concat(parts));
  fs.writeFileSync(dir + "/frame02.thumb.jpg", e.thumb);
  console.log(JSON.stringify({ digest, noneBegun, text: e.text, bands, measured,
    layout: [r.rows, r.columns, r.data, r.rowBytes],
    after: await said(ft("renderRows", b.subarray(0, 6))),
    review: await ft("printGet", 2),
    bad: await said(ft("renderBegin", { frame: 1, stock: "generic-neg",
      look: "", cmyd: [0, 0, 0, 0], rotate: 0, job: null, thumb: 0 },
      new TextEncoder().encode("not a dng"), head, b.length)) }));
})().catch(e => {
  console.error(e.stack || e.message);
  process.exit(1);
});
"""


@needs_cc
@needs_wasm
def test_wasm_render_and_digest_are_native(wasm, tools, window_scan,
                                           tmp_path):
    """re-apply on the wasm: ftdev.wasm's --render and --sha256 are the
    native's, byte for byte; the worker's ops (on ftweb_cpu.wasm: the
    viewer's sha256Begin/Update/End in pieces, renderBegin with the
    recipe as the print setters
    take it, renderMeasure then renderRows a band of 64 rows at a time,
    renderEnd) give
    ftdev's render and hashlib's digest, on an engine of their own (the
    review's print untouched; rows after the end refused; a proxy that
    is no DNG refused)"""
    job, proxy, _, dngs, wins = made_scan(tools, tmp_path, window_scan)
    pr = wins[0].parent / "strip.print"
    raw = dngs / "dng_frame02.dng"
    wasi = [NODE, "--no-warnings", str(FTWEB / "wasi_run.mjs"), str(wasm[1]),
            str(tmp_path)]
    got = []
    for name, cmd in (("native", [str(tools)]), ("wasm", wasi)):
        out = tmp_path / name
        out.mkdir()
        r = subprocess.run([*cmd, "--render", "--proxy", str(proxy), "--print",
                            str(pr), "--frame", "2", "--job", str(job),
                            "--thumb", "96", "--chunk", "0", "-o", str(out),
                            str(raw)], capture_output=True, text=True)
        assert r.returncode == 0, r.stdout + r.stderr
        s = subprocess.run([*cmd, "--sha256", str(raw)], capture_output=True,
                           text=True)
        assert s.returncode == 0, s.stderr
        got.append((r.stdout, s.stdout,
                    {p.name: p.read_bytes() for p in out.iterdir()}))
    assert len(got[0][2]) == 3 and got[0] == got[1]
    out = tmp_path / "worker"
    out.mkdir()
    r = subprocess.run([NODE, "-e", RENDER_WORKER_JS,
                        str(ROOT / "quixote" / "www" / "ftweb.js"),
                        str(wasm[2]), str(raw), str(proxy), str(job),
                        str(out)], capture_output=True, text=True)
    assert r.returncode == 0, r.stderr
    said = json.loads(r.stdout)
    b = raw.read_bytes()
    assert said["digest"] == {"sha256": hashlib.sha256(b).hexdigest(),
                              "bytes": len(b)}
    assert said["noneBegun"] == "sha256: none begun"
    w, h, rows = dng_pixels(b)
    assert said["layout"] == [h, w, len(b) - len(rows), w * 6]
    assert said["bands"] == said["measured"] == (h + 63) // 64
    native = tmp_path / "native"
    assert (out / "frame02.jpg").read_bytes() == \
        (native / "render_frame02.jpg").read_bytes()
    assert (out / "frame02.thumb.jpg").read_bytes() == \
        (native / "render_frame02.thumb.jpg").read_bytes()
    assert said["text"] == (native / "render_frame02.jpg.txt").read_text()
    assert said["after"] == "render: none begun"
    assert said["review"] == [0, 0, 0, 0]
    assert said["bad"] == "dng: not a little-endian TIFF"


# the worker's holderDecide (ftw_holder_decide over ft_decide_holder),
# as review.js calls it after the preview's END: each [pick, END code]
# printed as the worker answers, or its error
HOLDER_JS = r"""
(async () => {
  const fs = require("fs"), vm = require("vm");
  const [jsPath, wasmPath, cases] = process.argv.slice(1);
  globalThis.fetch = async () => new Response(fs.readFileSync(wasmPath),
    { headers: { "content-type": "application/wasm" } });
  const waits = new Map();
  let next = 1;
  globalThis.self = {
    postMessage(m) {
      const [ok, no] = waits.get(m.id);
      waits.delete(m.id);
      if (m.err) no(new Error(m.err));
      else ok(m.r);
    },
  };
  vm.runInThisContext(fs.readFileSync(jsPath, "utf8"), { filename: jsPath });
  const ft = (op, ...a) => new Promise((ok, no) => {
    const id = next++;
    waits.set(id, [ok, no]);
    self.onmessage({ data: { id, op, a } });
  });
  const out = [];
  for (const [choice, code] of JSON.parse(cases))
    out.push(await ft("holderDecide", choice, code).catch(e => e.message));
  console.log(JSON.stringify(out));
})().catch(e => {
  console.error(e.stack || e.message);
  process.exit(1);
});
"""


@needs_cc
@needs_wasm
def test_wasm_holder_decide(wasm):
    """the holder after a preview (D1: Sancho sends only the END's
    holder_code, the page decides): the pick or the barcode's holder,
    the code as sent, the note; a code that is none of 4 hex digits,
    none, unclear refused"""
    cases = [["auto", "770C"], ["auto", "7709"], ["auto", "1234"],
             ["auto", "none"], ["auto", "unclear"], ["auto", ""],
             ["24x217", "770C"], ["24x217", "7709"], ["24x217", "none"],
             ["24x217", None], ["auto", "770c"], ["auto", "bogus"]]
    r = subprocess.run([NODE, "-e", HOLDER_JS,
                        str(ROOT / "quixote" / "www" / "ftweb.js"),
                        str(wasm[0]), json.dumps(cases)],
                       capture_output=True, text=True)
    assert r.returncode == 0, r.stderr
    bad = "holder_code: 4 hex digits, none or unclear"
    assert json.loads(r.stdout) == [
        {"type": "24x217", "code": "770C", "note": ""},
        {"type": None, "code": "7709",
         "note": "barcode 7709: FlexColor 60x120, not supported yet"},
        {"type": None, "code": "1234", "note": "barcode 1234 unknown"},
        {"type": None, "code": "none",
         "note": "no barcode read off the holder: pick the holder and scan "
                 "again"},
        {"type": None, "code": "unclear",
         "note": "the barcode read differently on its lines: pick the "
                 "holder and scan again"},
        {"type": None, "code": None, "note": ""},
        {"type": "24x217", "code": "770C", "note": ""},
        {"type": "24x217", "code": "7709",
         "note": "barcode 7709: FlexColor 60x120, not the 24x217 picked"},
        {"type": "24x217", "code": "none", "note": ""},
        {"type": "24x217", "code": None, "note": ""},
        bad, bad]


# --- the scanner queue's tasks and the page's focus sweep (sc_queue,
# spec section 10): ftw_tasks, ftw_share_keys, ftw_sweep_* through
# ftdev. Every expected number below is derived by hand in the
# comment beside it, from the old CLI's rule (ft scan --job's
# cli_scan_share and cli_focus_bracket) and libft's formulas.

PREVIEW_JOB = ROOT / "tests" / "fixtures" / "ftwebd" / "preview.job"
# the review's sizes: frames 1, 2 and 5 at 4 MP (2450 px), 3 at 6 MP
# (3000 px), 4 skipped, 6 (partial) out: windows {1, 2}, {3}, {5}
SIZES = (2450, 2450, 3000, 0, 2450, 0)
# frames 1 and 2's keys, as the window's .txt carries them
# (ft_format_share_metadata: the job's film and holder, the group's
# target px, hf_half_res, then each frame's preview box in holder mm:
# along start, length, across start, width; preview.job: frame 1 at
# 4.000 + 36.000 along, 1.600 + 24.400 across, frame 2 at 42.000)
KEYS_12 = ("film=negative\nholder=24x217\nshare=2450\nhf_half_res=0\n"
           "share_frame=1 full 4.000 36.000 1.600 24.400\n"
           "share_frame=2 full 42.000 36.000 1.600 24.400\n")


def cli_out(tools, *args):
    r = subprocess.run([str(tools), *map(str, args)], capture_output=True,
                       text=True)
    assert r.returncode == 0, r.stdout + r.stderr
    return r.stdout


def cli_tasks(tools, tmp_path, strip="webtest", fmap=None,
              holder="24x217", peek=(), strip_focus=None):
    """peek: the frame numbers (1-based, the preview job's order) whose
    peek is on; strip_focus: strip.focus's text (the strip's measured
    frames)"""
    m = "-"
    if fmap is not None:
        m = map_file(tmp_path, fmap)
    f = "-"
    if strip_focus is not None:
        f = tmp_path / "strip.focus"
        f.write_text(strip_focus)
    sizes = ["%g%s" % (px, ":1" if i + 1 in peek else "")
             for i, px in enumerate(SIZES)]
    return json.loads(cli_out(tools, "--tasks", PREVIEW_JOB, strip, "-", m,
                              holder, f, *sizes))


@needs_cc
def test_engine_tasks_are_the_queue_bodies(tools, tmp_path):
    """the plan's windows as ftwebd's task bodies (body.c's keys, in
    body_write_task's order), integer um; frames 1 and 2 peeking: each its
    own window (spec 2026-11-25 rule 8) and its own focus search, nothing
    measured: two crops a step either side of the curve; names stable for
    the same window; the share keys for the cut"""
    got = cli_tasks(tools, tmp_path, peek=(1, 2))
    assert [t["name"] for t in got] == \
        ["w01_h7c400a0d", "w02_ha240c957", "w03_hda0e3130", "w05_h42b00719"]
    # window 1: frame 1 alone, ft_make_share_request's mm x 1000: along
    # from its 4.0 - 2.0 margin to 40.0 + 2.0, across the CCD's reach at
    # 1729 ppi clipped to the holder's 0..32 mm less FT_JOB_EDGE_MM 0.01
    # each side (0.010 + 31.980 mm). ppi: the planner's 1729.x rounded
    # (test_page pins 1729). Focus: never measured -> the curve (0); the
    # search's first two crops one step either side, ft_get_share_focus_
    # step at scale 1729: DOF95 = 980 (1 + m) / m^2, m = 3.4799e-4 x 1729
    # = 0.60167 -> 4336; / 2 = 2168 -> to 50: 2150. The crop: frame 1's
    # 1 mm band at its middle along (no preview rows here: 4 + 36 / 2 =
    # 22.0 -> 21.5 + 1.0), across its own 1.600 + 24.400
    assert got[0]["task"] == {
        "strip": "webtest", "kind": "share", "name": "w01_h7c400a0d",
        "window": {"x": 10, "y": 2000, "w": 31980, "h": 40000, "ppi": 1729,
                   "bin": 1},
        "focus": {"sweep": [-2150, 2150],
                  "crop": {"x": 1600, "y": 21500, "w": 24400, "h": 1000}},
        "frames": [1], "then": "wait"}
    assert list(got[0]["task"]) == ["strip", "kind", "name", "window",
                                    "focus", "frames", "then"]
    assert (got[0]["step"], got[0]["n"], got[0]["source"], got[0]["scan"],
            got[0]["frame"], got[0]["band"]) == \
        (2150, 2, "search", 0, 1, 22.0)
    assert (got[0]["base_source"], got[0]["width"], got[0]["reference"],
            got[0]["lean"]) == (3, 0.0, 0.0, 1)
    assert got[0]["keys"] == KEYS_12.split("share_frame=2")[0]
    assert got[1]["task"]["window"]["y"] == 40000
    assert got[1]["task"]["frames"] == [2]
    # frame 3 alone at 3000 px: 2117 ppi (test_page pins it); step at
    # 2117: m = 0.73669 -> DOF95 3136; / 2 = 1568 -> 1550; frame 3 not
    # peeking: the built-in curve (0), no crops
    assert got[2]["task"]["window"]["ppi"] == 2117
    assert (got[2]["step"], got[2]["n"], got[2]["source"]) == \
        (1550, 0, "offset")
    assert got[2]["task"]["focus"] == {"offset": 0}
    # the same plan again: the same names and bodies
    assert cli_tasks(tools, tmp_path, peek=(1, 2)) == got
    # at high ppi the band is as many lines as the grain score needs (64,
    # the colour rows' 12 / bin and one each side: 78), not 1 mm: 8900 px
    # -> 6280 ppi bin 1: 78 x 25.4 / 6280 mm, centred on the same 22.0
    hi = json.loads(cli_out(tools, "--tasks", PREVIEW_JOB, "webtest", "-",
                            "-", "24x217", "-", "8900:1", 0, 0, 0, 0, 0))[0]
    assert hi["task"]["window"]["ppi"] == 6280
    h = 78 * 25.4 / 6280
    assert hi["task"]["focus"]["crop"]["h"] == round(h * 1000)
    assert hi["task"]["focus"]["crop"]["y"] == round((22.0 - h / 2) * 1000)
    # the peek off, nothing measured: never a crop, every window at 0,
    # frames 1 and 2 in one window again
    off = cli_tasks(tools, tmp_path)
    assert [t["name"] for t in off][0] == "w01.02_h7c3c0632"
    assert [(t["source"], t["n"], t["scan"]) for t in off] == \
        [("offset", 0, 0)] * 3
    assert [t["task"]["focus"] for t in off] == [{"offset": 0}] * 3


@needs_cc
def test_engine_share_keys_by_frames(tools):
    """a landed window's keys from its frames (a reload): the text
    ft_format_share_metadata writes for the same frames"""
    assert cli_out(tools, "--keys", PREVIEW_JOB, 2450, 1, 2) == KEYS_12


def search(tools, ppi, b, centre, width, reference, points, lean=1,
           typical=0):
    return json.loads(cli_out(tools, "--search", ppi, b, centre, width,
                              reference, typical, lean,
                              *("%d=%s" % p for p in points)).splitlines()[-1])


def log_parabola(points):
    """the top, its score and k of the log-parabola through three
    (offset, score) points (ft_focus_search's bracketed fit)"""
    (x0, y0), (x1, y1), (x2, y2) = [(x, math.log(float(y))) for x, y in points]
    d1, d2 = (y1 - y0) / (x1 - x0), (y2 - y1) / (x2 - x1)
    q = (d2 - d1) / (x2 - x0)
    p = (x0 + x1) / 2 - d1 / (2 * q)
    return p, math.exp(y0 + d1 * (p - x0) + q * (p - x0) * (p - x1)), -q


@needs_cc
def test_engine_search_rule(tools):
    """the focus search (spec 2026-11-25 rules 3, 4), the page's answer to
    each crop: two crops give the peak with the curve's width (ln S = ln A
    - k (x - p)^2, k from DOF95: ln(1/0.95) / (DOF95/2)^2); not close
    enough: the next crop past the higher end; bracketed: the free
    log-parabola; the reach, flat, a reference. 1729 ppi bin 1: step 2150
    (test above)"""
    k = math.log(1 / 0.95) / (dof95(1729, 1) / 2) ** 2

    def pair_peak(low, high):
        return math.log(high / low) / (4 * k * 2150)
    # width measured (ratio 1) and a typical in-focus score the pair
    # reaches half of: the pair's peak within half a step: done
    r = search(tools, 1729, 1, 0, 1, 0, [(-2150, "0.25"), (2150, "0.26")],
               typical=0.3)
    assert r["peak"] == pytest.approx(pair_peak(0.25, 0.26), abs=0.1)
    assert (r["crops"], r["width"], r["step"]) == (2, 0, 2150)
    assert r["stats"] == "sharp=-2150:0.2500,2150:0.2600"
    # no typical score known, or the pair under half of it (far out on the
    # curve's flat tail: hardware 2026-11-25): never a two-crop stop
    for typical in (0, 0.6):
        r = search(tools, 1729, 1, 0, 1, 0, [(-2150, "0.25"), (2150, "0.26")],
                   typical=typical)
        assert "next" in r and "peak" not in r
    # not measured: two crops only within 0.12 DOF95 (520 here); 0.27
    # puts it at ~820: one step past the higher crop
    assert pair_peak(0.25, 0.26) < 0.12 * dof95(1729, 1) < \
        pair_peak(0.25, 0.27)
    r = search(tools, 1729, 1, 0, 0, 0, [(-2150, "0.25"), (2150, "0.27")])
    assert r["next"] == 4300 and "peak" not in r
    # bracketed: the free log-parabola, its k against the model's
    pts = [(-2150, "0.20"), (0, "0.30"), (2150, "0.25")]
    top, score, kk = log_parabola(pts)
    r = search(tools, 1729, 1, 0, 0, 0, pts)
    assert r["peak"] == pytest.approx(top, abs=0.1)
    assert r["top"] == pytest.approx(score, abs=1e-6)
    assert r["width"] == pytest.approx(kk / k, abs=1e-3)
    assert r["crops"] == 3
    # rising toward the reach (+-max(4 steps, 4000) = 8600): the next
    # crop would pass it -> no peak, edge (calibration rule a)
    r = search(tools, 1729, 1, 3000, 0, 0, [(850, "0.2"), (5150, "0.4")])
    assert r == {"none": "no peak inside the reach", "edge": 1,
                 "step": 2150, "stats": "sharp=850:0.2000,5150:0.4000"}
    # flat (under 3 %) over >= 2 DOF95: no texture, not the reach
    r = search(tools, 1729, 1, 0, 0, 0, [(-4400, "0.300"), (0, "0.301"),
                                         (4400, "0.302")])
    assert (r["none"], r["edge"]) == \
        ("flat response: no texture to focus on", 0)
    # a reference (the band's in-focus score from before): one crop at
    # the prior at >= 99 % of it is in focus
    r = search(tools, 1729, 1, -620, 1, 0.30, [(-620, "0.299")])
    assert (r["peak"], r["crops"]) == (-620, 1)
    # short of it: the distance from the shortfall, on the lean side
    r = search(tools, 1729, 1, -620, 1, 0.30, [(-620, "0.27")], lean=-1)
    d = math.sqrt(math.log(0.30 / 0.27) / k)
    assert r["next"] == -620 - round(d)


def crop_files(d, name, rows):
    """a focus crop as ftwebd keeps it: <name>.raw (lines x 16 px x RGB),
    .raw.cal (200 dark lines at 300, 50 white at 5000: the fake
    scanner's), .raw.txt (px, x, bin)"""
    import numpy as np
    px = 16
    raw = np.repeat(np.asarray(rows, "<u2")[:, :, None], 3, axis=2)
    assert raw.shape[1] == px
    (d / name).write_bytes(raw.astype("<u2").tobytes())
    cal = np.concatenate([np.full((200, px, 3), 300),
                          np.full((50, px, 3), 5000)]).astype("<u2")
    (d / (name + ".cal")).write_bytes(cal.tobytes())
    (d / (name + ".txt")).write_text("preset=crop\npx=16\nx=0\nbin=1\n")
    return d / name


@needs_cc
def test_engine_search_scores_the_crops(tools, tmp_path):
    """a crop scored by its grain (flat field, rows realigned, the
    neighbour differences with the sensor noise taken out: the fake
    calibration's lines are noiseless): an even crop scores 0, a sharp
    edge more than the same edge blurred; three even crops over 2 DOF95:
    flat"""
    pytest.importorskip("numpy")
    import numpy as np
    even = [[3000] * 16] * 40
    edge = [[1000] * 8 + [4000] * 8] * 40
    soft = [list(np.linspace(1000, 4000, 16).round().astype(int))] * 40
    paths = [crop_files(tmp_path, n, r) for n, r in
             (("e.raw", even), ("s.raw", edge), ("b.raw", soft))]
    out = cli_out(tools, "--search", 1729, 1, 0, 0, 0, 0, 1, "-500@%s" % paths[0],
                  "0@%s" % paths[1], "500@%s" % paths[2]).splitlines()
    scores = [json.loads(l)["sharp"] for l in out[:3]]
    assert scores[0] == 0 and scores[1] > scores[2] > 0
    out = cli_out(tools, "--search", 1729, 1, 0, 0, 0, 0, 1,
                  *("%d@%s" % (o, paths[0]) for o in (-4400, 0, 4400)))
    assert json.loads(out.splitlines()[-1])["none"] == \
        "flat response: no texture to focus on"


# --- the focus map (specs 2026-11-14, 2026-11-16): ftw_focusmap_*, through
# ftdev. Offsets: holder 24x217 at bucket 1750 (1729 ppi: windows 1
# and 3 of preview.job) and 2100 (2117 ppi: window 2).
MAP_A = ("# focusmap 2\n"
         "24x217 1750 offset -620 3 20261101\n"
         "24x217 2100 offset 450 1 20261101\n")


def map_file(tmp_path, text, name="focusmap.txt"):
    p = tmp_path / name
    p.write_text(text)
    return p


@needs_cc
def test_engine_focusmap_records(tools, tmp_path):
    """the map's keys that are no holder type; a focus search's result
    into the history as the peaks line the page PUTs; refusals"""
    m = map_file(tmp_path, MAP_A + "1 4000 offset 10 1 20261101\n")
    # an old holder id (no holder type): kept, reported
    assert json.loads(cli_out(tools, "--focusmap", m, "24x217", "unknown")) \
        == ["1"]
    # a search's result into the history (spec 2026-11-25 rule 6): MAP_A's
    # old 1750 offset first becomes the oldest peak (no crops); the peak
    # -261.5 rounds away from zero, width 0.55 in thousandths
    assert cli_out(tools, "--focusmap", m, "24x217", "peak", 1750, -261.5,
                   3, 358.5, 0.55, 0.081, 20261125) == \
        ("24x217 1750 peaks -620/20261101/0/0/0/0 "
         "-262/20261125/3/359/550/81000\n")
    # none at 3000 yet: its first peak
    assert cli_out(tools, "--focusmap", m, "24x217", "peak", 3000, 100, 2,
                   40, 0, 0, 20261125) == \
        "24x217 3000 peaks 100/20261125/2/40/0/0\n"
    r = subprocess.run([str(tools), "--focusmap", str(m), "24x217",
                        "peak", "3025", "100", "2", "40", "0", "0",
                        "20261125"],
                       capture_output=True, text=True)
    assert (r.returncode, r.stderr) == \
        (1, "ftdev: focus map: a bad result (scale, offset, date, "
            "bounds)\n")
    # not a holder type: refused (an old id too)
    for bad in ("a b", "1"):
        r = subprocess.run([str(tools), "--focusmap", "-", bad,
                            "unknown"], capture_output=True, text=True)
        assert r.stderr == "ftdev: focus map: not a holder type\n"
    bad = map_file(tmp_path, "garbage\n", "bad.txt")
    r = subprocess.run([str(tools), "--focusmap", str(bad), "24x217",
                        "unknown"], capture_output=True, text=True)
    assert (r.returncode, r.stderr) == \
        (1, "ftdev: focusmap: the first line is not # focusmap 3\n")


@needs_cc
def test_engine_focus_calibration(tools, tmp_path):
    """rule (b), spec 10: >= 3 focus results at the bucket (every
    holder's peaks; an offset line without peaks as one; spec 2026-11-24:
    no cells) and |median| > DOF95 at the bucket's scale, bin 1"""
    d = dof95(1750, 1)

    def calib(offsets, extra=""):
        text = "# focusmap 3\n" + "".join(
            "%s 1750 peaks %s\n" % (h, " ".join(
                "%d/20261101/2/0/0" % o for o in offsets[i::2]))
            for i, h in enumerate("ab") if offsets[i::2]) + extra
        m = map_file(tmp_path, text, "c.txt")
        return json.loads(cli_out(tools, "--focusmap", m, "24x217", "calib",
                                  1729, 1))
    r = calib([round(d) + 40, round(d) + 50, round(d) + 60])
    assert (r["bucket"], r["results"], r["median"], r["warn"]) == \
        (1750, 3, round(d) + 50, 1)
    assert r["dof95"] == pytest.approx(d, abs=0.05)
    r = calib([round(d) - 60, round(d) - 50, round(d) - 40])
    assert (r["results"], r["warn"]) == (3, 0)
    # two results, however far: no warning; an old offset line is the
    # third; an old cell line never counts
    r = calib([99000, 99000])
    assert (r["results"], r["warn"]) == (2, 0)
    r = calib([99000, 99000], "c 1750 offset 99000 4 20261101\n"
                              "c 1750 3 99000 1 20261101\n")
    assert (r["results"], r["median"], r["warn"]) == (3, 99000, 1)


@needs_cc
def test_engine_tasks_from_the_focus_map(tools, tmp_path):
    """spec 2026-11-25 rule 2: a window's prior is its holder + bucket's
    base (its own offset, else between its measured neighbours by scale,
    else the nearest, else 0) plus the strip's deviation (its nearest
    measured frame's); a peek window searches from it (two crops, one
    with a reference), unless the holder's history drops the crops (rule
    9)"""
    got = cli_tasks(tools, tmp_path, fmap=MAP_A)
    # windows 1 and 3: 1729 ppi -> 50 x round(34.58) = 1750; window 2:
    # 2117 -> 2100
    assert [t["task"]["focus"] for t in got] == \
        [{"offset": -620}, {"offset": 450}, {"offset": -620}]
    assert [(t["source"], t["bucket"], t["n"], t["scan"], t["base_source"])
            for t in got] == \
        [("offset", 1750, 0, -620, 0), ("offset", 2100, 0, 450, 0),
         ("offset", 1750, 0, -620, 0)]
    # the peek on frames 1 and 2: each its own window, a search from -620
    # (2150 either side), on its frame's middle band
    got = cli_tasks(tools, tmp_path, fmap=MAP_A, peek=(1, 2))
    assert got[0]["task"]["focus"] == {
        "sweep": [-2770, 1530],
        "crop": {"x": 1600, "y": 21500, "w": 24400, "h": 1000}}
    assert [(t["source"], t["n"], t["scan"]) for t in got] == \
        [("search", 2, -620), ("search", 2, -620), ("offset", 0, 450),
         ("offset", 0, -620)]
    # 1750 between 1700 (-900) and 1800 (+300): -300 (by scale); 2100
    # past the top: the nearest, 1800's
    got = cli_tasks(tools, tmp_path,
                    fmap="# focusmap 2\n24x217 1700 offset -900 1 "
                         "20261101\n24x217 1800 offset 300 1 20261101\n")
    assert [(t["scan"], t["base_source"]) for t in got] == \
        [(-300, 1), (300, 2), (-300, 1)]
    # the holder never measured (only an old id's rows): the curve, 0
    got = cli_tasks(tools, tmp_path,
                    fmap="# focusmap 2\n1 1750 offset -620 3 20261101\n")
    assert [(t["scan"], t["base_source"]) for t in got] == [(0, 3)] * 3
    # a peaks line: its median the base
    got = cli_tasks(tools, tmp_path,
                    fmap="# focusmap 3\n24x217 1750 peaks "
                         "-700/20261120/2/0/0 -600/20261121/3/0/0 "
                         "-500/20261122/2/0/0\n")
    assert got[0]["scan"] == -600
    # a version 2 map with old cells (the version 1 migration's): the
    # cells dropped, the offset line the base
    got = cli_tasks(tools, tmp_path,
                    fmap="# focusmap 2\n24x217 1750 offset -400 1 20261101\n"
                         "24x217 1750 8 -620 3 20261101\n"
                         "24x217 1750 30 100 1 20261101\n")
    assert [t["task"]["focus"] for t in got] == [{"offset": -400}] * 3
    # the strip's deviation: frame 1 measured at -420 against its base
    # -620 (+200): every window's prior moves with it, across buckets
    # (film height); the peek on frame 1 again: its own band's in-focus
    # score is the reference, one crop at the prior
    measured = cli_out(tools, "--strip-focus", "-", 1, 22.0, 1750, -420,
                       0.08)
    got = cli_tasks(tools, tmp_path, fmap=MAP_A, strip_focus=measured)
    assert [(t["scan"], t["scan"] - t["base"]) for t in got] == \
        [(-420, 200), (650, 200), (-420, 200)]
    got = cli_tasks(tools, tmp_path, fmap=MAP_A, strip_focus=measured,
                    peek=(1,))
    assert got[0]["task"]["focus"]["sweep"] == [-420]
    assert (got[0]["n"], got[0]["reference"]) == (1, 0.08)
    # rule 9: eight searched results at 1750, each within 100 steps of
    # its prior, DOF95/4 = 1084: the peek's crops are dropped
    quiet = ("# focusmap 3\n24x217 1750 peaks " +
             " ".join("0/202611%02d/2/100/0" % d for d in range(1, 9)) + "\n")
    got = cli_tasks(tools, tmp_path, fmap=quiet, peek=(1, 2))
    assert [(t["source"], t["skipped"]) for t in got][:2] == \
        [("offset", 1), ("offset", 1)]
    assert got[0]["task"]["focus"] == {"offset": 0}
    # not a holder type: refused ("auto" whose barcode named none of
    # ours, a FlexColor holder not supported yet: nothing planned)
    for bad in ("a b", "auto", "36x24x5"):
        r = subprocess.run([str(tools), "--tasks", str(PREVIEW_JOB), "s",
                            "-", "-", bad, "-", *map(str, SIZES)],
                           capture_output=True, text=True)
        assert (r.returncode, r.stderr) == \
            (1, "ftdev: focus map: not a holder type\n"), bad


@needs_cc
def test_engine_peek_skips_a_window_without_room(tools, tmp_path):
    """a window with no room for a focus crop (frames 1 and 2 cut to
    1 mm across, under FT_FOCUS_W_MIN_MM 2) scans at its prior rather
    than "none", while frame 3, whose peek is on too, searches"""
    job = tmp_path / "narrow.job"
    job.write_text(PREVIEW_JOB.read_text()
                   .replace("window = 4.000 1.600 36.000 24.400",
                            "window = 4.000 1.600 36.000 1.000")
                   .replace("window = 42.000 1.600 36.000 24.400",
                            "window = 42.000 1.600 36.000 1.000"))

    def tasks(fmap, peek):
        m = map_file(tmp_path, fmap)
        sizes = ["%g%s" % (px, ":1" if i + 1 in peek else "")
                 for i, px in enumerate(SIZES)]
        return json.loads(cli_out(tools, "--tasks", job, "webtest", "-", m,
                                  "24x217", "-", *sizes))
    got = tasks(MAP_A, (1, 2, 3))
    assert [(t["source"], t["n"], t["scan"]) for t in got] == \
        [("offset", 0, -620), ("offset", 0, -620), ("search", 2, 450),
         ("offset", 0, -620)]
    assert got[0]["task"]["focus"] == {"offset": -620}
    # the holder never measured: from the curve
    got = tasks("# focusmap 3\n", (1, 2, 3))
    assert got[2]["task"]["focus"]["sweep"] == [-1550, 1550]


def edge_window(tmp_path, rises, lines, ppi=2540, px=64):
    """a window's scan (w.raw, .cal, .txt): lines[k] lines of a profile
    whose two long edges rise over rises[k] px (0.1 to 0.9 of the flat
    field: their 10-90 % spread 0.8 x the rise)"""
    def ramp(n, start, width):
        return [0.1 + 0.8 * min(1, 0 if i <= start else (i - start) / width)
                for i in range(n)]
    dark, white = 1000, 61000
    raw = b""
    for rise, n in zip(rises, lines):
        half = ramp(px // 2, 10, rise)
        row = []
        for v in half + half[::-1]:
            row += [int(round(dark + (white - dark) * v))] * 3
        raw += struct.pack("<%dH" % len(row), *row) * n
    w = tmp_path / "w.raw"
    w.write_bytes(raw)
    cal = b"".join(struct.pack("<%dH" % (px * 3), *([level] * (px * 3)))
                   for level in [dark] * 12 + [white] * 12)
    (tmp_path / "w.raw.cal").write_bytes(cal)
    (tmp_path / "w.raw.txt").write_text(
        "crop=0\nppi=%d\npx=%d\nx=0\nlines=%d\nbin=1\n"
        % (ppi, px, sum(lines)))
    return w


@needs_cc
def test_engine_edge_check(tools, tmp_path):
    """spec 2026-11-16 rule 3 through the engine: a window's lines per 5
    mm block (2540 ppi: 10 um a pixel, 0.01 mm a line; from 2.0 mm),
    each block's mask-edge spread judged against the holder + bucket's
    history; the in-band ones joined, as the edge line to PUT"""
    w = edge_window(tmp_path, [10, 15], [300, 600])
    # history: 5 strips, 10 blocks, mean 80 um, sd 2 (m2 = 9 x 4 um^2)
    m = map_file(tmp_path,
                 "# focusmap 2\n24x217 2550 edge 5 10 80000 36000000\n")
    out = cli_out(tools, "--edge", m, "24x217", 2550, 2.0, 1, w).splitlines()
    first, last = json.loads(out[0]), json.loads(out[1])
    # 8 px = 80 um: in (80 +- 1.96 x 2); 12 px = 120 um: out; block 2
    # (1 mm of lines): not measured
    assert [(b["block"], b["edges"], b["spread"], b["verdict"])
            for b in first["blocks"]] == \
        [(0, 2, 80.0, "in"), (1, 2, 120.0, "out")]
    assert (first["low"], first["high"], first["strips"]) == \
        (76.08, 83.92, 5)
    assert [(b["block"], b["spread"], b["verdict"])
            for b in last["blocks"]] == [(2, None, "none")]
    # block 0 alone joins; the strip counted
    assert out[2] == "24x217 2550 edge 6 11 80000 36000000"
    # no history: every measured block learns and joins (no band yet)
    out = cli_out(tools, "--edge", "-", "24x217", 2550, 2.0, 0,
                  w).splitlines()
    assert json.loads(out[0])["low"] is None
    assert [b["verdict"] for b in json.loads(out[0])["blocks"]] == \
        ["learning", "learning"]
    assert out[2].startswith("24x217 2550 edge 0 2 100000 ")


@needs_cc
def test_engine_search_after(tools):
    """rule 7: the window's own band score at the focus it scanned at,
    with the crops, gives the log-parabola's peak; off by more than
    DOF95/2: soft"""
    pts = [(-2150, "0.20"), (2150, "0.25")]
    top, score, kk = log_parabola([(-2150, 0.20), (0, 0.30), (2150, 0.25)])
    r = json.loads(cli_out(tools, "--after", 1729, 1, 0, 0.30,
                           *("%d=%s" % p for p in pts)))
    assert r["peak"] == pytest.approx(top, abs=0.1)
    assert (r["soft"], r["off"]) == (0, round(abs(top)))
    # the window scanned far off the crops' peak: soft
    r = json.loads(cli_out(tools, "--after", 1729, 1, 4300, 0.05,
                           "0=0.30", "2150=0.20"))
    assert r["soft"] == 1 and r["off"] > dof95(1729, 1) / 2
    # too few points: none
    assert json.loads(cli_out(tools, "--after", 1729, 1, 0, 0.3,
                              "2150=0.2")) == {"none": 1}


@needs_cc
def test_engine_strip_focus(tools, tmp_path):
    """the strip's measured frames (rule 6, the scan's focus text): one
    line per measured frame (band, bucket, focus, in-focus score); a frame
    measured again replaces its line; other lines are skipped"""
    one = cli_out(tools, "--strip-focus", "-", 3, 98.0, 2100, 650, 0.12)
    assert one == ("# focus per frame (spec 2026-11-25): band_mm bucket "
                   "offset top\n"
                   "frame 3 = 98.000 2100 650 0.120000\n")
    f = tmp_path / "strip.focus"
    f.write_text("checked = 1\noffset = -620\n" + one)
    two = cli_out(tools, "--strip-focus", f, 1, 22.0, 1750, -400, 0.08)
    assert two.splitlines()[1:] == ["frame 3 = 98.000 2100 650 0.120000",
                                    "frame 1 = 22.000 1750 -400 0.080000"]
    f.write_text(two)
    again = cli_out(tools, "--strip-focus", f, 3, 98.0, 2100, 500, 0.1)
    assert again.splitlines()[1] == "frame 3 = 98.000 2100 500 0.100000"


@needs_cc
def test_engine_region_sharpness(tools, tmp_path):
    """rule 7's window score: a region of a window's raw scored as a crop
    is: the whole crop scores what ftw_sweep_add gives it; its even half
    scores 0"""
    pytest.importorskip("numpy")
    edge = [[1000] * 8 + [4000] * 8] * 40
    p = crop_files(tmp_path, "s.raw", edge)
    whole = json.loads(cli_out(tools, "--region", 0, 16, p))
    swept = json.loads(cli_out(tools, "--search", 1729, 1, 0, 0, 0, 0, 1,
                               "0@%s" % p, "1=0.1").splitlines()[0])
    assert whole == swept and whole["sharp"] > 0
    assert json.loads(cli_out(tools, "--region", 8, 8, p)) == \
        {"sharp": 0.0}
    r = subprocess.run([str(tools), "--region", "10", "8",
                        str(p)], capture_output=True, text=True)
    assert (r.returncode, r.stderr) == \
        (1, "ftdev: columns outside the scan\n")


# --- the frame edits (spec: partial, half and free-form frames): the
# --edit CLI mode drives the four ops on the fixture job. The metadata is
# a file (the CLI loads it), one JSON line per op.

def edit_run(tmp, *args):
    """ftdev --edit on the fixture job: the metadata is a file (the CLI
    loads it), one JSON line per op"""
    meta = tmp / "preview.txt"
    meta.write_text("px=666\nx=2\nbin=12\n")
    return subprocess.run([str(FTWEB / "ftdev"), "--edit",
                           str(PREVIEW_JOB), str(meta),
                           *map(str, args)], capture_output=True, text=True)


def edit_last(r):
    """the last op's out, parsed; a refusal is the test's failure"""
    assert r.returncode == 0, r.stderr
    return json.loads(r.stdout.splitlines()[-1])


def frame_numbers(text):
    return re.findall(r"^\[frame (\d+)\]", text, re.M)


def window_mm(text, number):
    """frame `number`'s window, the job text's mm (y0 x0 length width)"""
    block = text.split("[frame %d]" % number, 1)[1].split("[frame ", 1)[0]
    values = re.search(r"^window = ([\d.]+) ([\d.]+) ([\d.]+) ([\d.]+)",
                       block, re.M)
    return [float(v) for v in values.groups()]


@needs_cc
def test_engine_frame_add(tools, tmp_path):
    """a drawn frame: numbered next_frame, in strip order (its along start
    is past frame 1's, so it is second), the others alone; too small and
    overlapping refused"""
    # the across margin below the film: the frames end at 26.0 mm and the
    # holder is 32 mm across, so a band at 27.1..30.5 mm touches nothing
    # (70 px is 3.4 mm; the numbers are preview px: 100 along, 560 across,
    # 400 x 70)
    r = edit_run(tmp_path, "add", 100, 560, 400, 70)
    out = edit_last(r)
    assert out["n"] == [7]
    assert "[frame 7]\ntype = user" in out["text"]
    assert frame_numbers(out["text"]) == ["1", "7", "2", "3", "4", "5", "6"]
    # 10 px across is 0.5 mm: under the minimum
    r = edit_run(tmp_path, "add", 100, 560, 10, 10)
    assert r.returncode == 1 and "under the minimum" in r.stderr
    # over frame 1
    r = edit_run(tmp_path, "add", 100, 40, 400, 300)
    assert r.returncode == 1 and "overlaps frame 1" in r.stderr


@needs_cc
def test_engine_frame_split(tools, tmp_path):
    """frame 3 split at its middle: the upper part keeps 3, the other takes
    7, and the two touch; a split leaving 1 mm along is refused"""
    r = edit_run(tmp_path, "split", 3, 2025)
    out = edit_last(r)
    assert out["n"] == [3, 7]
    assert frame_numbers(out["text"]) == ["1", "2", "3", "7", "4", "5", "6"]
    left, right = window_mm(out["text"], 3), window_mm(out["text"], 7)
    assert left[0] == pytest.approx(80, abs=0.01)
    assert left[0] + left[2] == pytest.approx(right[0], abs=0.002)
    assert left[2] + right[2] == pytest.approx(36, abs=0.002)
    assert "[frame 3]\ntype = user" in out["text"]
    assert "[frame 7]\ntype = user" in out["text"]
    r = edit_run(tmp_path, "split", 3, 100)
    assert r.returncode == 1 and "part under 3 mm along" in r.stderr


@needs_cc
def test_engine_frame_merge(tools, tmp_path):
    """add 7, merge 5 with 6 (the union takes the gap: no prompt), then a
    later add takes the next number, 8; the last frame cannot merge"""
    r = edit_run(tmp_path, "add", 100, 560, 400, 70, "merge", 5)
    assert r.returncode == 0, r.stderr
    lines = r.stdout.splitlines()
    assert json.loads(lines[0])["n"] == [7]
    merged = json.loads(lines[1])
    assert merged["n"] == [5]
    assert frame_numbers(merged["text"]) == ["1", "7", "2", "3", "4", "5"]
    assert "type = user" in merged["text"].split("[frame 5]", 1)[1]
    # frame 5 at 156.000 + 36 and frame 6 at 194.000 + 20: the union is
    # 156.000 + 58, the 2 mm gap included
    assert window_mm(merged["text"], 5) == \
        pytest.approx([156, 1.6, 58, 24.4], abs=0.002)
    r = edit_run(tmp_path, "add", 100, 560, 400, 70, "merge", 5,
                 "add", 520, 560, 400, 70)
    assert r.returncode == 0, r.stderr
    assert json.loads(r.stdout.splitlines()[-1])["n"] == [8]
    r = edit_run(tmp_path, "merge", 6)
    assert r.returncode == 1 and "last frame in strip order" in r.stderr


@needs_cc
def test_engine_frames_set(tools, tmp_path):
    """a snapshot restores the frames (the add's 7 goes), and the number
    it made is not handed out again: the next add is 8"""
    r = edit_run(tmp_path, "add", 100, 560, 400, 70,
                 "set", PREVIEW_JOB,
                 "add", 520, 560, 400, 70)
    assert r.returncode == 0, r.stderr
    added, restored, again = map(json.loads, r.stdout.splitlines())
    assert added["n"] == [7]
    assert restored["n"] == []
    assert frame_numbers(restored["text"]) == ["1", "2", "3", "4", "5", "6"]
    assert again["n"] == [8]
    assert frame_numbers(again["text"]) == ["1", "8", "2", "3", "4", "5", "6"]


@needs_cc
@needs_wasm
def test_wasm_frames_redetect(wasm, tmp_path):
    """the re-detect op at the wasm boundary: a user frame 9 keeps its
    number in a fresh detection, the detected frames keep theirs and the
    result parses as the wrapper's {n, shift, text}"""
    pv = PREVIEW_JOB.read_text()
    head, rest = pv.split("\n[frame 1]", 1)
    old = (head + "\nnext_frame = 10\n[frame 1]" + rest +
           "\n\n[frame 9]\ntype = user\ninclude = yes\nppi = 1729\n"
           "window = 210.000 27.000 3.000 3.000\n")
    job = tmp_path / "new.job"
    job.write_text(pv)
    snapshot = tmp_path / "old.job"
    snapshot.write_text(old)
    js = r'''
const fs = require("fs");
const [wasmPath, jobPath, oldPath] = process.argv.slice(1);
const enc = new TextEncoder(), dec = new TextDecoder();
const wasi = {
  fd_write: () => 0,
  fd_close: () => 0,
  fd_seek: () => 70,
  clock_time_get: () => 0,
};
(async () => {
  // the GPU step (qx_gpu) is not reached by these calls: it throws
  const gpu = { reduce_noise: () => { throw new Error("no GPU here"); } };
  const r = await WebAssembly.instantiate(fs.readFileSync(wasmPath),
                                          { wasi_snapshot_preview1: wasi, qx_gpu: gpu });
  const X = r.instance.exports;
  if (X._initialize) X._initialize();
  const mem = () => new Uint8Array(X.memory.buffer);
  const put = s => {
    const b = enc.encode(s), p = X.ftw_alloc(b.length);
    mem().set(b, p);
    return [p, b.length];
  };
  const cstr = p => {
    const m = mem();
    let e = p;
    while (m[e]) e++;
    return dec.decode(m.subarray(p, e));
  };
  const out = () => dec.decode(
    new Uint8Array(X.memory.buffer, X.ftw_out(w), X.ftw_out_len(w)));
  const w = X.ftw_new();
  const [jp, jn] = put(fs.readFileSync(jobPath, "utf8"));
  const [op, on] = put(fs.readFileSync(oldPath, "utf8"));
  if (X.ftw_job_load(w, jp, jn) < 0) throw new Error(cstr(X.ftw_error(w)));
  if (X.ftw_frames_redetect(w, op, on, 0, 0) < 0)
    throw new Error(cstr(X.ftw_error(w)));
  console.log(out());
})().catch(e => {
  console.error(e.message);
  process.exit(1);
});
'''
    r = subprocess.run([NODE, "-e", js, str(wasm[0]), str(job),
                        str(snapshot)], capture_output=True, text=True)
    assert r.returncode == 0, r.stderr
    result = json.loads(r.stdout)
    assert result["n"] == [9] and result["shift"] is not None
    assert frame_numbers(result["text"]) == ["1", "2", "3", "4", "5", "6", "9"]


@needs_cc
def test_engine_split_round_trip(tools, tmp_path):
    """a split's parts touch exactly in the job text: after a reload of
    the text (undo, redo, a page load) the right part splits again, and
    the left part's end is the right part's start to the micrometre"""
    r = edit_run(tmp_path, "add", 100.173, 560, 400, 70,
                 "split", 7, 301.337)
    out = edit_last(r)
    assert out["n"] == [7, 8]
    left, right = window_mm(out["text"], 7), window_mm(out["text"], 8)
    assert round((left[0] + left[2]) * 1000) == round(right[0] * 1000)
    snapshot = tmp_path / "split.job"
    snapshot.write_text(out["text"])
    # the reload, then a split of the right part
    r = edit_run(tmp_path, "add", 100.173, 560, 400, 70,
                 "split", 7, 301.337, "set", snapshot, "split", 8, 400)
    again = edit_last(r)
    assert again["n"] == [8, 9]
    # a reload, then a split of the left part (it touches 8)
    r = edit_run(tmp_path, "add", 100.173, 560, 400, 70,
                 "split", 7, 301.337, "set", snapshot, "split", 7, 200)
    assert edit_last(r)["n"] == [7, 9]
    # a merge's union and a reload: the union splits again
    r = edit_run(tmp_path, "add", 100.173, 560, 400, 70,
                 "split", 7, 301.337, "set", snapshot, "merge", 7)
    merged = edit_last(r)
    snapshot.write_text(merged["text"])
    r = edit_run(tmp_path, "add", 100.173, 560, 400, 70, "set", snapshot,
                 "split", 7, 333.333)
    assert edit_last(r)["n"] == [7, 9]


def edit_job(tmp, job_text, *args):
    """ftdev --edit on a job of the test's own (as edit_run)"""
    job = tmp / "own.job"
    job.write_text(job_text)
    meta = tmp / "preview.txt"
    meta.write_text("px=666\nx=2\nbin=12\n")
    return subprocess.run([str(FTWEB / "ftdev"), "--edit", str(job),
                           str(meta), *map(str, args)],
                          capture_output=True, text=True)


def two_frames(first_mm, second_mm, confidence="high"):
    """a job of two full frames (no share), frame 1 at first_mm along and
    frame 2 at second_mm, in that order in the file"""
    frame = ("\n[frame %d]\ntype = full\ninclude = yes\nppi = 1729\n"
             "bin = 1\nwindow = %.3f 1.600 36.000 24.400\n"
             "confidence = %s\n")
    return ("[strip]\nholder = 24x217\nfilm = negative\nfocus = shifted\n" +
            frame % (1, first_mm, confidence) +
            frame % (2, second_mm, confidence))


@needs_cc
def test_engine_merge_on_an_unsorted_job(tools, tmp_path):
    """a job whose file lists frame 1 (100 mm) before frame 2 (40 mm):
    frame 1 is last in strip order, so its merge is refused (it read past
    the frames); frame 2's merge takes 1"""
    r = edit_job(tmp_path, two_frames(100, 40), "merge", 1)
    assert r.returncode == 1 and "last frame in strip order" in r.stderr
    out = edit_last(edit_job(tmp_path, two_frames(100, 40), "merge", 2))
    assert out["n"] == [1]
    assert window_mm(out["text"], 1) == pytest.approx([40, 1.6, 96, 24.4],
                                                     abs=0.002)


@needs_cc
def test_engine_crop_keeps_strip_order(tools, tmp_path):
    """frame 6 cropped to the strip's start (below the film across): the
    job is in strip order after it, and frame 5, last now, cannot merge"""
    r = edit_run(tmp_path, "box", 6, 10, 560, 400, 70)
    out = edit_last(r)
    assert frame_numbers(out["text"]) == ["6", "1", "2", "3", "4", "5"]
    r = edit_run(tmp_path, "box", 6, 10, 560, 400, 70, "merge", 5)
    assert r.returncode == 1 and "last frame in strip order" in r.stderr


@needs_cc
def test_engine_split_and_merge_parts_are_sure(tools, tmp_path):
    """a USER frame is the user's: a split's parts and a merge's union of
    low-confidence frames are not low any more"""
    def confidence(text, number):
        block = text.split("[frame %d]" % number, 1)[1].split("[frame ", 1)[0]
        return re.search(r"^confidence = (\w+)", block, re.M).group(1)
    job = two_frames(4, 42, "low")
    out = edit_last(edit_job(tmp_path, job, "split", 1, 400))
    assert out["n"] == [1, 3]
    assert confidence(out["text"], 1) == "high"
    assert confidence(out["text"], 3) == "high"
    out = edit_last(edit_job(tmp_path, job, "merge", 1))
    assert confidence(out["text"], 1) == "high"


def shifted_old(shift_mm, drop=(), user=""):
    """the fixture job as an older detection: every frame shift_mm earlier
    along (so the fresh one has moved by +shift_mm), the numbers in drop
    gone, next_frame 10 and the user's frames appended"""
    text = PREVIEW_JOB.read_text()
    head, rest = text.split("\n[frame 1]", 1)
    blocks = ("[frame 1]" + rest).split("\n[frame ")
    kept = []
    for b in blocks:
        b = b if b.startswith("[frame ") else "[frame " + b
        n = int(re.match(r"\[frame (\d+)\]", b).group(1))
        if n in drop:
            continue
        kept.append(re.sub(
            r"^window = ([\d.]+)",
            lambda m: "window = %.3f" % (float(m.group(1)) - shift_mm),
            b, flags=re.M))
    return head + "\nnext_frame = 10\n" + "\n".join(kept) + user


USER_FRAME = ("\n[frame %d]\ntype = user\ninclude = yes\nppi = 1729\n"
              "window = %.3f 27.000 3.500 3.000\n")


@needs_cc
def test_engine_redetect_shift_and_numbers(tools, tmp_path):
    """the fresh detection is 2 mm on: the shift is [2, 0], user frame 9
    moves with it and keeps 9, a detected frame with no old match (6, not
    in the old job) numbers from next_frame (10)"""
    old = tmp_path / "old.job"
    old.write_text(shifted_old(2, drop=(6,), user=USER_FRAME % (9, 100)))
    out = edit_last(edit_run(tmp_path, "redetect", old))
    assert out["n"] == [9]
    assert out["shift"] == pytest.approx([2, 0], abs=1e-3)
    assert sorted(map(int, frame_numbers(out["text"]))) == \
        [1, 2, 3, 4, 5, 9, 10]
    assert window_mm(out["text"], 9)[0] == pytest.approx(102, abs=1e-3)
    assert window_mm(out["text"], 10)[0] == pytest.approx(194, abs=1e-3)


@needs_cc
def test_engine_redetect_clamp_must_fit(tools, tmp_path):
    """two user frames at the holder's end, moved 3 mm on by the shift:
    the clamp to the end (231 mm) would lay 9 over 8, refused"""
    old = tmp_path / "old.job"
    old.write_text(shifted_old(3, user=USER_FRAME % (8, 223) +
                               USER_FRAME % (9, 227)))
    r = edit_run(tmp_path, "redetect", old)
    assert r.returncode == 1 and "overlaps frame" in r.stderr, r.stderr


@needs_cc
def test_engine_frame_cap(tools, tmp_path):
    """64 frames: an add and a split are refused, a merge is not"""
    frame = ("\n[frame %d]\ntype = full\ninclude = yes\nppi = 1729\n"
             "bin = 1\nwindow = %.3f 1.600 3.200 24.400\n")
    job = ("[strip]\nholder = 24x217\nfilm = negative\nfocus = shifted\n" +
           "".join(frame % (n + 1, 4 + 3.3 * n) for n in range(64)))
    r = edit_job(tmp_path, job, "add", 100, 560, 400, 70)
    assert r.returncode == 1 and "64 at most" in r.stderr
    r = edit_job(tmp_path, job, "split", 1, 1000)
    assert r.returncode == 1 and "64 at most" in r.stderr
    assert edit_last(edit_job(tmp_path, job, "merge", 1))["n"] == [1]



# the page's logic moved into the engine (quixote/engine/qx_*.c, each with
# its C test in quixote/engine/test): its ops called through the page's
# worker in node, so the bytes in and the answers out are carried as the
# page carries them. Calls: a JSON list of [op, [args]] -> each answer, or
# {"error": message}
OPS_JS = r"""
(async () => {
  const fs = require("fs"), vm = require("vm");
  const [jsPath, wasmPath, calls] = process.argv.slice(1);
  globalThis.fetch = async () => new Response(fs.readFileSync(wasmPath),
    { headers: { "content-type": "application/wasm" } });
  const waits = new Map();
  let next = 1;
  globalThis.self = {
    postMessage(m) {
      const [ok, no] = waits.get(m.id);
      waits.delete(m.id);
      if (m.err) no(new Error(m.err));
      else ok(m.r);
    },
  };
  vm.runInThisContext(fs.readFileSync(jsPath, "utf8"), { filename: jsPath });
  const ft = (op, ...a) => new Promise((ok, no) => {
    const id = next++;
    waits.set(id, [ok, no]);
    self.onmessage({ data: { id, op, a } });
  });
  const said = [];
  for (const [op, args] of JSON.parse(calls))
    said.push(await ft(op, ...args).catch(e => ({ error: e.message })));
  console.log(JSON.stringify(said));
})().catch(e => {
  console.error(e.stack || e.message);
  process.exit(1);
});
"""


def worker_ops(wasm, calls):
    """calls ([op, [args]]) through the page's worker -> its answers"""
    r = subprocess.run([NODE, "-e", OPS_JS,
                        str(ROOT / "quixote" / "www" / "ftweb.js"),
                        str(wasm[2]), json.dumps(calls)],
                       capture_output=True, text=True)
    assert r.returncode == 0, r.stderr
    return json.loads(r.stdout)


@needs_cc
@needs_wasm
def test_wasm_scan_record_ops(wasm):
    """library.js's scanState and scanCheck (qx_scan.c): a v2 record read
    as v4, one unfit, one from a newer page, one not JSON"""
    v2 = {"schema": 2, "created": "2026-11-26T10:00:00",
          "versions": {"libft": "1", "sancho": "1"},
          "holder": {"choice": "auto", "type": None, "code": None,
                     "note": ""},
          "ppi": 1730, "jpeg": True, "stock": "portra400", "look": "",
          "proxy": None, "detected": None, "job": None,
          "focus_checked": True,
          "frames": [{"n": 1, "decision": "pending", "ppi": None,
                      "peek": None, "name": "é", "emulsion": None,
                      "cmyd": [0, 0, 0, 0], "rotate": 0,
                      "detail": {"nr_sensor": 0.5, "nr_chroma": 0,
                                 "nr_grain": 0, "sharpen": 0},
                      "focus": None, "raw": None, "failed": None,
                      "out": None}]}
    want = dict(v2, schema=4, focus=None,
                frames=[dict(v2["frames"][0], dust=False)])
    del want["focus_checked"]
    ok, unfit, newer, broken, fits, why = worker_ops(wasm, [
        ["scanState", [json.dumps(v2)]],
        ["scanState", [json.dumps(dict(v2, ppi="x"))]],
        ["scanState", ['{"schema": 5}']],
        ["scanState", ["{"]],
        # scanWrite's: the text it writes, white space and all
        ["scanCheck", [json.dumps(want, indent=2) + "\n"]],
        ["scanCheck", ['{"schema": 4}']]])
    assert ok == {"state": "ok", "why": "", "scan": want}
    # v2 -> v4 adds what is missing at the end, as the page did
    assert list(ok["scan"])[-1] == "focus"
    assert unfit == {"state": "broken", "why": "scan.json ppi is not a "
                     "number", "scan": None}
    assert newer["state"] == "read-only" and newer["why"] == (
        "made by a newer version of this page (scan schema 5, this page "
        "knows 4)")
    assert broken["why"].startswith("scan.json is not JSON (")
    assert (fits, why) == ("", "created is missing")



@needs_cc
@needs_wasm
def test_wasm_job_text_ops(wasm):
    """review.js's job text questions (qx_job_text.c): a job the edits
    built, the frames an undo changes, the text with the page's peeks"""
    was = "[frame 1]\ntype = full\nwindow = 1 2 3 4\n\n[frame 2]\n" \
          "type = full\npeek = yes\n"
    now = "[frame 1]\ntype = full\nwindow = 1 2 3 5\n\n[frame 3]\n" \
          "type = user\nnext_frame = 4\n"
    assert worker_ops(wasm, [
        ["jobIsStructural", [was]], ["jobIsStructural", [now]],
        ["jobChanged", [was, now]],
        ["jobWithPeeks", [was, [1, 1, 2, 0], 0]],
        ["jobWithPeeks", [was, [], 1]]]) == [
        False, True, [1, 2, 3],
        "[frame 1]\npeek = yes\ntype = full\nwindow = 1 2 3 4\n\n"
        "[frame 2]\ntype = full\n",
        "[frame 1]\npeek = yes\ntype = full\nwindow = 1 2 3 4\n\n"
        "[frame 2]\npeek = yes\ntype = full\n"]



# the old dust.js's dustGauss (the page's kernels before the engine made
# them), in node: V8's Math.exp
GAUSS_JS = r"""
const gauss = (sigma) => {
  const r = (Math.round(sigma * 8 + 1) | 1) >> 1, k = [];
  for (let i = -r; i <= r; i++) k.push(Math.exp((-i * i) / (2 * sigma * sigma)));
  const s = k.reduce((a, b) => a + b, 0);
  return k.map((x) => x / s);
};
console.log(JSON.stringify(Array.from(new Float32Array(
  [4, 1.5, 1, 4].flatMap(gauss)))));
"""


@needs_cc
@needs_wasm
def test_wasm_dust_model_op(wasm):
    """dust.js's network (qx_dust_model.c through the worker): dust.bin
    laid out as the old dust.js laid it out, its weights' floats pinned,
    the kernels the old ones as the shaders get them (float32); another
    file refused by its SHA-256"""
    bin_path = ROOT / "quixote" / "www" / "dust.bin"
    js = OPS_JS.replace(
        "for (const [op, args] of JSON.parse(calls))",
        "for (const [op, args] of JSON.parse(calls).map(([o, a]) => "
        "[o, a.map(x => x === 'DUST' ? new Uint8Array(fs.readFileSync("
        + json.dumps(str(bin_path)) + ")) : x === 'OTHER' ? "
        "new Uint8Array(fs.readFileSync(" + json.dumps(str(bin_path)) +
        ")).map((b, i) => i === 99 ? b ^ 1 : b) : x)]))").replace(
        "said.push(await ft(op, ...args)",
        "said.push(await ft(op, ...args).then(r => r && r.data ? "
        "Object.assign(r, { data: require('crypto').createHash('sha256')"
        ".update(Buffer.from(r.data.buffer, r.data.byteOffset, "
        "r.data.byteLength)).digest('hex') }) : r)")
    r = subprocess.run([NODE, "-e", js,
                        str(ROOT / "quixote" / "www" / "ftweb.js"),
                        str(wasm[2]),
                        json.dumps([["dustModel", ["DUST"]],
                                    ["dustModel", ["OTHER"]]])],
                       capture_output=True, text=True)
    assert r.returncode == 0, r.stderr
    net, other = json.loads(r.stdout)
    assert net["data"] == ("417df30e54adc120eade8cd8a7c0b949cf80e1987db84e3"
                           "f97e8dc9bc8df9a21")
    assert net["widths"] == [16, 32, 48, 48, 48]
    assert net["ellipse"] == [0, 186, 5242852]
    assert net["k0"]["colour"] == {"at": 55, "r": 16}
    g = subprocess.run([NODE, "-e", GAUSS_JS], capture_output=True,
                       text=True)
    assert g.returncode == 0, g.stderr
    f32 = [struct.unpack("<f", struct.pack("<f", x))[0]
           for x in net["kernels"]]
    assert f32 == json.loads(g.stdout)
    assert other["error"].startswith("dust.bin is not the dust network "
                                     "this page was measured with (SHA-256 ")



@needs_cc
@needs_wasm
def test_wasm_keymaps_op(wasm):
    """review.js's keyboard presets (qx_keymap.c through the worker): the
    user's two layouts, one physical block, the hints and the dialog"""
    [km] = worker_ops(wasm, [["keymaps", []]])
    assert km["presets"] == ["qwerty", "dvorak"]
    assert (km["keys"]["qwerty"]["q"], km["keys"]["dvorak"]["'"]) == \
        ("d+", "d+")
    assert km["ctrl"]["dvorak"] == {"z": "undo-edit", "Z": "redo-edit"}
    assert km["hint"]["qwerty"]["next"] == "→"
    assert km["rows"]["qwerty"][0] == [["W"], "C +"]



@needs_cc
@needs_wasm
def test_wasm_library_ops(wasm):
    """library.js's library.json (qx_library.c through the worker): read
    as found, and a new library's marker as the page wrote it"""
    ok, unknown, new = worker_ops(wasm, [
        ["libraryState", ['{"format": "flextight-library", "schema": 1}']],
        ["libraryState", ['{"format": "flextight-library", "schema": 1, '
                          '"x": 0}']],
        ["libraryNew", []]])
    assert ok == {"state": "library", "why": "", "schema": 1}
    assert unknown == {"state": "broken", "schema": 0,
                       "why": 'library.json has an unknown key "x"'}
    assert new == '{\n  "format": "flextight-library",\n  "schema": 1\n}\n'


@needs_cc
@needs_wasm
def test_wasm_view_op(wasm):
    """review.js's large view (qx_view.c through the worker): a frame
    turned 90 on a wide bed at pixel ratio 2, its maps both ways; not 13
    numbers refused"""
    k = 1000 / 1240
    view, short = worker_ops(wasm, [
        ["view", [[500, 200, 1000, 600, 90, 1, 4000, 900, 800, 500, 1000,
                   1, 2]]],
        ["view", [[500, 200, 1000, 600, 90, 1, 4000, 900, 800, 500, 1000,
                   1]]]])
    assert {n: view[n] for n in ("x", "y", "w", "h", "tw", "th")} == \
        {"x": 380, "y": 80, "w": 1240, "h": 820, "tw": 820, "th": 1240}
    assert (view["k"], view["width"], view["height"], view["edge"]) == \
        (k, 661, 1000, 806)
    assert (view["grab"], view["least"]) == (20, 48)
    assert view["toScreen"] == {"fromX": 1000, "fromY": 490, "by": 1,
                                "m": [0, -1, 1, 0], "scale": k,
                                "toX": 330.5, "toY": 500}
    assert view["toStrip"] == {"fromX": 330.5, "fromY": 500, "by": k,
                               "m": [0, 1, -1, 0], "scale": 1,
                               "toX": 1000, "toY": 490}
    assert short == {"error": "the view takes 13 numbers"}


@needs_cc
@needs_wasm
def test_wasm_texts_ops(wasm):
    """the page's words from the engine's results (qx_texts.c through the
    worker): a DNG's description and date, the edge and calibration
    warnings, the re-detect's note, the focus map's boot, the END
    record's holder code and the landing page's buttons"""
    clock = [2026, 3, 7, 9, 5, 0]
    edge = {"blocks": [{"mm": [10, 12.5], "at": [1.5, 2], "spread": 12.25,
                        "verdict": "out"}, {"mm": [0, 5], "verdict": "in"}],
            "low": -0.04, "high": 9.96}
    dng, day, said, calib, note, boot, none, holder, [res] = worker_ops(wasm, [
        ["dngText", [{"holder": "35mm", "ppi": "3200", "bin": "", "scan": "s",
                      "emulsion": "e", "frame": 12}, clock]],
        ["day", [clock]],
        ["edgeSaid", ["frame 3", edge]],
        ["calibrationSaid", [{"bucket": 3200, "median": -120, "dof95": 42.5,
                              "warn": 1}, 0]],
        ["redetectSaid", [{"n": [4], "shift": [1.25, -0.75]}]],
        ["focusmapBoot", ["garbage", {"state": "corrupt"}]],
        ["holderDecideEnd", ["auto", "END lines=3"]],
        ["holderDecideEnd", ["auto", "END holder_code=zz"]],
        ["resolutions", [[6300], "no burst"]]])
    assert dng == {"description": "holder=35mm ppi=3200 bin= scan=s "
                   "emulsion=e frame=12", "date": "2026:03:07 09:05:00"}
    assert day == 20260307
    assert said == {"said": ["frame 3: the holder's edge at 10-12.5 mm is "
                             "out of its usual sharpness (spread 12.3 um, "
                             "band -0.0-10.0): focus may have drifted"],
                    "marks": [[1.5, 2]]}
    assert calib == ("focus calibration required at 3200: the map's median "
                     "offset -120 steps is past DOF95 43")
    assert note == "user frames kept (film shifted 1.3, -0.8 mm)"
    assert boot == ("focus map corrupt (kept as focusmap.txt.bad): starting "
                    "empty, first strips will sweep")
    assert none is None
    assert holder == {"error": "holder_code: 4 hex digits, none or unclear"}
    assert res["ppi"] == 6300 and res["dmax"] is None
    assert res["html"] == ("<b>6300</b><small>ppi · " + "%.1f" % res["mp"] +
                           " MP</small><small>Dmax: #N/A</small>")
    assert res["title"] == "Dmax: none measured (no burst)"



@needs_cc
@needs_wasm
def test_wasm_dust_plan_ops(wasm):
    """dust.js's frame plan (qx_dust_plan.c through the worker): a frame
    taken and refused before the GPU opens, and a frame's plan as the old
    dust.js worked it out (pinned: its rows of tiles, the second's band
    and carried lift, a tile's prep and a sub-band's words)"""
    widths = [16, 32, 48, 48, 48]
    taken, small, ppi, plan = worker_ops(wasm, [
        ["dustPlan", [640, 480, 525]],
        ["dustPlan", [63, 900, 6300]],
        ["dustPlan", [640, 480, 1000]],
        ["dustPlan", [1100, 1300, 3000, widths]]])
    assert taken is None
    assert small == {"error": "a frame of 63 x 900 pixels is too small "
                              "for dust removal"}
    assert ppi == {"error": "dust removal is not measured at 1000 ppi "
                            "(only 525, 1220, 1730, 2450, 3000, 3460, "
                            "4000, 4800, 6300)"}
    assert plan["buffers"]["band"] == 4118400
    rows = plan["rows"]
    assert [r["ready"] for r in rows] == [560, 1072, 1300]
    assert [r["keep"] for r in rows] == [448, 960, 1472]
    assert (rows[1]["top"], rows[1]["lift"], rows[1]["carry"]) == \
        (448, 1, [448 * 8800, 64 * 8800])
    prep = rows[1]["tiles"][2]["dispatches"][0]
    # the scale plane: Math.fround(Math.log2(6300 / 3000) / 4) as bits
    assert prep == {"slot": "prep", "groups": [8, 38, 1],
                    "words": [1100, 976, 16, 124, 608, 0, 0, 0, 1049166468]}
    accept = rows[1]["subs"][0]["dispatches"][0]
    assert accept == {"slot": "accept1", "groups": [69, 12, 1],
                      "words": [1100, 192, 448, 1300, 448, 448, 480, 128]}



@needs_cc
@needs_wasm
def test_wasm_words_ops(wasm):
    """update.js's view, microcode.js's words and stream.js's spool end
    (qx_words.c, qx_spool.c through the worker)"""
    status = {"current": "1.2.0", "current_build": 40, "channel": "main",
              "available": {"version": "1.3.0", "build": 41,
                            "size": 1250000, "changelog": "a\n\nb"},
              "state": "idle", "progress": 0, "error": None}
    end = list(b"crop=0 kept=1 wanted=1")
    tail = [5, 0, 0, 0, 0, len(end), 0, 0, 0] + end
    # {"bytes": [...]} arguments as Uint8Arrays
    js = OPS_JS.replace(
        "for (const [op, args] of JSON.parse(calls))",
        "for (const [op, args] of JSON.parse(calls).map(([o, a]) => "
        "[o, a.map(x => x && x.bytes ? new Uint8Array(x.bytes) : x)]))")
    r = subprocess.run([NODE, "-e", js,
                        str(ROOT / "quixote" / "www" / "ftweb.js"),
                        str(wasm[2]), json.dumps([
        ["updateView", [json.dumps(status), ""]],
        ["microcodeStatus", ['{"scanner":"loader","stored":null,'
                             '"state":"idle","error":null}']],
        ["microcodeSent", [409, "{}"]],
        ["microcodePicked", [{"bytes": [1, 2]}, "a.bin"]],
        ["spoolEndsWhole", [{"bytes": tail}]],
        ["spoolEndsWhole", [{"bytes": tail[:-1]}]]])],
                       capture_output=True, text=True)
    assert r.returncode == 0, r.stderr
    view, mc, sent, picked, whole, torn = json.loads(r.stdout)
    assert (view["state"], view["size"], view["changelog"]) == \
        ("update 1.3.0 available", "build 41, 1.3 MB", ["a", "b"])
    assert view["why"]["busy"].startswith("a scan is queued or running")
    assert (mc["needed"], mc["version"]) == (True, "none stored")
    assert sent["refusal"] == ("the scanner is busy (a scan): try again "
                               "when it is done")
    assert picked["result"] == "size"
    assert picked["refusal"].startswith("a.bin is 2 bytes, not 65536 ")
    assert (whole, torn) == (True, False)



@needs_cc
@needs_wasm
def test_wasm_library_view_ops(wasm):
    """the library as the page shows it (qx_library_view.c through the
    worker): card C's and the viewer's words (library.js's LIB_NO_API the
    same), a scan folder's look, a render's checks, the editor's fit, a
    new scan's id"""
    scan = {"created": "2026-11-26T10:00:00", "stock": "generic-neg",
            "look": "", "ppi": 1730, "proxy": "raw/strip.dng",
            "frames": [{"n": 1, "name": "a", "cmyd": [0, 0, 0, 0],
                        "rotate": 0, "dust": False,
                        "detail": {"nr_sensor": 1, "nr_chroma": 2},
                        "raw": {"file": "raw/01_2.dng", "bytes": 9},
                        "out": None}]}
    look_in = {"scan": scan, "files": [["scan.json", None],
                                       ["raw/01_2.dng", 9], ["x", None]]}
    read = {"state": "ok", "why": "", "scan": scan}
    words, no_api, look, frame, size, fit, name = worker_ops(wasm, [
        ["libraryWords", [{"api": True, "dir": "lib", "perm": "denied",
                           "state": "", "why": "", "said": "",
                           "said_bad": False}]],
        ["libraryWords", [{"api": False, "dir": None}]],
        ["libraryLook", [look_in]],
        ["libraryFrame", [{"read": read, "n": 1, "size": None}]],
        ["libraryFrame", [{"read": read, "n": 1, "size": 8}]],
        ["editorFit", [{"bed_width": 808, "bed_height": 608, "dpr": 2,
                        "compare": False, "rotate": 0, "width": 3000,
                        "height": 2000}]],
        ["libraryName", [{"date": "2026-11-26",
                          "names": ["2026-11-26_009", "2026-11-25_100"]}]]])
    assert words["card"]["text"] == ("the browser refused access: Allow "
                                     "access, or Choose another… folder")
    assert words["card"]["allow_hidden"] is False
    assert words["viewer"] == {"words": {"text": "lib: the browser refused "
                                         "access: Allow access",
                                         "bad": True}, "allow": True}
    lib_js = (ROOT / "quixote" / "www" / "library.js").read_text()
    m = re.search(r'const LIB_NO_API =\s*("[^"]*")\s*\+\s*("[^"]*");', lib_js)
    assert no_api["card"]["text"] == json.loads(m[1]) + json.loads(m[2])
    assert look == {"proxy": "missing", "unknown": ["x"],
                    "frames": [{"n": 1, "raw": "ok", "out": "not rendered"}]}
    assert (frame["jpg"], frame["thumb_name"]) == ("out/01_2.jpg",
                                                   "01_2.jpg")
    assert size["why"] == ("raw/01_2.dng is 8 bytes, scan.json recorded 9: "
                           "it changed since the scan")
    assert fit == {"width": 1600, "height": 1200, "edge": 1200}
    assert name == "2026-11-26_010"



@needs_cc
@needs_wasm
def test_wasm_plan_ops(wasm):
    """review.js's planning (qx_plan.c through the worker): the plan from
    the page's frames as the old size arrays made it, a window task's
    record, the crop band, a replay, the frame names and the split"""
    job = PREVIEW_JOB.read_text()
    spec = {"frames": [1, 2, 3, 4, 5, 6], "planned": [1, 2], "some": 1,
            "ppi": {}, "scan_ppi": 1000, "px": [[1000, 1500]],
            "peek": {"2": 1}, "peek_on": 0}
    (_, plan, frames, none, dofs, band, replay, twice, names,
     cut) = worker_ops(wasm, [
        ["job", [job]],
        ["plan", [[1500, 1500, 0, 0, 0, 0], [0, 1, 0, 0, 0, 0]]],
        ["planFrames", [spec]],
        ["planFrames", [dict(spec, planned=[])]],
        ["planDofs", [None]],
        ["searchBand", [1730, 2, 0, 0, 1000, 2000, 3000, 4000]],
        ["sweepReplay", [[[0, 0.1], [10, None]]]],
        ["sweepReplay", [[[0, 0.1], [0, 0.2]]]],
        ["frameNames", [7]],
        ["splitCut", [10, 20, 0, 1, 12, 1]]])
    assert frames == plan and "text" in plan and none is None
    assert band == {"y0": 129, "ny": 287, "x0": 68, "nx": 204}
    assert replay is None and twice == {"error": "sweep: an offset twice"}
    assert names["names"][:2] == ["07", "07_2"] and len(names["names"]) == 999
    assert names["full"] == "library: too many 07 files"
    assert cut == 12
    task = {"name": "w01_h0badf00d", "source": "offset", "scan": 4,
            "skipped": 1, "keys": "k",
            "task": {"name": "w01_h0badf00d", "frames": [1],
                     "window": {"ppi": 1000, "bin": 2}}}
    [p, skip] = worker_ops(wasm, [
        ["planTask", [{"task": task, "open": [], "wins": [task["name"]],
                       "rescan": 1, "dofs": {"1": 30}, "asked": [1]}]],
        ["planTask", [{"task": task, "open": [task["name"]], "wins": [],
                       "rescan": 0, "dofs": {}, "asked": [1]}]]])
    assert skip is None
    assert p["record"]["name"] == p["record"]["body"]["name"] == \
        "w01_h0badf00d_g1"
    assert p["record"]["dof"] == 30 and p["record"]["lean"] == 1
    assert p["say"] == ("frame 1 · focus +4 from history (the peek is not "
                        "needed at this resolution)")
    assert p["focus"] == {"offset": 4, "scale": 2000, "source": "offset"}
    assert isinstance(dofs, dict)



@needs_cc
@needs_wasm
def test_wasm_scan_change_ops(wasm):
    """review.js's scan record (qx_scan_record.c through the worker): a
    new scan, a frame's DNG over an older one, the maps read back, a
    JPEG's record, the print set from the record in one call"""
    new, raw, read, out, printed, state, unknown = worker_ops(wasm, [
        ["scanNew", [{"created": [2026, 12, 1, 9, 5, 0], "sancho": "0.9",
                      "holder": "auto", "ppi": 1730, "jpeg": True,
                      "stock": "generic-neg"}]],
        ["scanChange", [[{"n": 2, "raw": {"file": "raw/02.dng"},
                          "failed": "x"}],
                        {"op": "raw", "n": 2, "base": "02_2", "bytes": 9,
                         "sha256": "s", "task": 7, "boot": 1}]],
        ["scanDecode", [[{"n": 2, "decision": "confirmed", "ppi": None,
                          "peek": 1, "dust": True, "detail": {},
                          "raw": {"boot": 1, "task": 7},
                          "failed": None}]]],
        ["scanOut", [{"base": "02", "libft": "1", "stock": "s",
                      "look": "", "cmyd": [0, 0, 0, 0], "rotate": 0,
                      "detail": {"nr_sensor": 1}}]],
        ["printFrom", [{"stock": "generic-neg", "look": "", "frames": [
            {"n": 3, "cmyd": [0, 0, 0, 0], "rotate": 90, "name": "x"}]}]],
        ["printState", []],
        ["printFrom", [{"stock": "nope", "frames": []}]]])
    assert list(new) == ["schema", "created", "versions", "holder", "ppi",
                         "jpeg", "stock", "look", "proxy", "detected",
                         "job", "focus", "frames"]
    assert (new["schema"], new["created"], new["versions"]["sancho"]) == \
        (4, "2026-12-01T09:05:00", "0.9")
    assert raw == {"frames": [{"n": 2, "raw": {
        "file": "raw/02_2.dng", "bytes": 9, "sha256": "s", "task": 7,
        "boot": 1}, "failed": None}], "gone": ["raw/02.dng"],
        "film": False}
    assert (read["dec"], read["peek"], read["ledger"], read["landed"]) == \
        ({"2": "confirmed"}, {"2": 1}, [[1, 7, 2]], [2])
    assert (out["file"], out["thumb"], out["dust"]) == \
        ("out/02.jpg", "out/thumbs/02.jpg", False)
    assert printed is None
    assert state == [{"n": 3, "cmyd": [0, 0, 0, 0], "rot": 90,
                      "name": "x"}]
    assert unknown == {"error": "not an emulsion"}



@needs_cc
@needs_wasm
def test_wasm_queue_op(wasm):
    """review.js's queue (qx_queue.c through the worker): the table read
    while the page's facts hold, a snapshot's actions, a refusal"""
    page = {"frames": [1, 2], "dec": {"1": "confirmed"}, "landed": [],
            "rescan": [], "scanning": [], "failed": [],
            "tasks": [{"id": 3, "kind": "share", "state": "queued",
                       "closed": False, "frames": [1]}]}
    step = {"q": {"boot": 1, "rev": 2, "tasks": [
                {"id": 5, "strip": "t", "state": "running"}]},
            "last": {"boot": 1, "rev": 1}, "live": [3], "strip": "s",
            "review": True, "control": True, "reviewed": "s", "full": 1,
            "tasks": page["tasks"], "kept": [], "now": 5}
    table, acts, refused = worker_ops(wasm, [
        ["queue", ["table", json.dumps(page)]],
        ["queue", ["step", json.dumps(step)]],
        ["queue", ["nearest", '{"frames": [], "f": [0, 1]}']]])
    assert table["state"] == {"1": "queued", "2": "pending"}
    assert table["bat"] == "Scanning \u00b7 1 frame left"
    assert table["decide"]["1"] == {"next": 2, "confirmed": "set",
                                    "skipped": "unconfirm",
                                    "pending": "unconfirm",
                                    "after": {"confirmed": "queued",
                                              "skipped": "queued",
                                              "pending": "queued"}}
    assert table["decide"]["2"]["after"]["skipped"] == "skipped"
    assert acts["do"] == [["seen", [5]], ["warn"], ["drop", 3], ["show"],
                          ["start"]]
    assert refused["error"].startswith("Reduce of empty array")
