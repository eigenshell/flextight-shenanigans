# SPDX-License-Identifier: GPL-2.0-or-later
import array
import base64
import collections
import hashlib
import io
import json
import math
import os
import re
import shutil
import struct
import subprocess
import tarfile
from pathlib import Path

import pytest

from tests.conftest import (ROOT, SHARE_WINDOW_PPI, WASI_SDK, jpeg_size,
                            needs_cc, run_make)
from tests.test_ftwebd import SRC as SANCHO_POSIX
from tests.test_ftwebd import fake as sancho_fake

LIBFT = ROOT / "libft"
FTWEB = ROOT / "quixote" / "engine"
SCAN_SERVER_HOLDERS = json.dumps({
    p.stem: json.loads(p.read_text())
    for p in sorted((ROOT / "holders").glob("*.json"))})
LOAD_THE_SCAN_SERVERS_HOLDERS_JS = (
    'ft("holdersLoad", %s);\n' % json.dumps(SCAN_SERVER_HOLDERS))

PRINT_FRAME2_TURNED = ("emulsion = generic-neg\n\n[frame 2]\ncmyd = 3 -2 0 1\n"
                       "rotate = 90\n\n[frame 9]\ncmyd = 0 0 0 2\n")


def make(*args):
    r = run_make("-s", *args)
    assert r.returncode == 0, r.stdout + r.stderr


@pytest.fixture(scope="module")
def tools():
    make("-C", FTWEB)
    return FTWEB / "ftdev"


@needs_cc
def test_version_is_the_release_literal(tools):
    r = subprocess.run([str(tools), "--version"], capture_output=True,
                       text=True)
    assert (r.returncode, r.stdout) == (0, "ftdev 1.0.0-alpha1\n")


def window_txt_keys(scan):
    return dict(line.split("=", 1) for line in
                Path(str(scan) + ".raw.txt").read_text().splitlines())


@needs_cc
def test_synthetic_share_window_scans_99_to_139_mm_at_bin_1(
        synthetic_share_window_scan):
    keys = window_txt_keys(synthetic_share_window_scan)
    mm_per_line = 25.4 / SHARE_WINDOW_PPI
    assert (int(keys["ppi"]), keys["bin"]) == (SHARE_WINDOW_PPI, "1")
    assert round(int(keys["y"]) * mm_per_line) == 99
    assert round((int(keys["y"]) + int(keys["lines"])) * mm_per_line) == 139


@needs_cc
def test_synthetic_share_window_scans_one_full_frame_its_box_1_mm_off_100(
        synthetic_share_window_scan):
    keys = window_txt_keys(synthetic_share_window_scan)
    frame_at_holder_mm, frame_long_mm = 100.0, 36.0
    preview_box_offset_mm = 1.0
    number, kind, along_mm, length_mm = keys["scan_frame"].split()[:4]
    assert (number, kind) == ("1", "full")
    assert float(along_mm) == frame_at_holder_mm + preview_box_offset_mm
    assert float(length_mm) == frame_long_mm


THIRD_WINDOW_FILM_BASE = "film_base=0.2150 0.4100 0.6200"


def three_window_scans(d, scan):
    d.mkdir()
    for ext in (".raw", ".raw.cal", ".raw.txt"):
        shutil.copy(str(scan) + ext, d / ("job_win01" + ext))
    for n in (2, 3):
        w = d / ("job_win%02d.raw" % n)
        shutil.copy(d / "job_win01.raw", w)
        shutil.copy(d / "job_win01.raw.cal", str(w) + ".cal")
        txt = (d / "job_win01.raw.txt").read_text()
        txt = txt.replace("scan_frame=1 ", "scan_frame=%d " % n)
        if n == 3:
            txt = txt.replace("film_base=0.2076 0.3979 0.6021",
                              THIRD_WINDOW_FILM_BASE)
        Path(str(w) + ".txt").write_text(txt)
    (d / "strip.print").write_text(PRINT_FRAME2_TURNED)
    return [d / ("job_win%02d.raw" % n) for n in (1, 2, 3)]


PREVIEW_DARK, PREVIEW_WHITE = 400.0, 14000.0
PREVIEW_FRAMES_START_LENGTH_MM = [(4, 36), (42, 36), (80, 36), (118, 36),
                                  (156, 36), (194, 18)]


def write_synthetic_preview(d, frames=PREVIEW_FRAMES_START_LENGTH_MM,
                            px=666, lines=4797, scene_colour=(1.0, 0.9, 0.8)):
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
            np.array(scene_colour)
    raw = PREVIEW_DARK + 10 ** -dens * (PREVIEW_WHITE - PREVIEW_DARK)
    cal = np.concatenate([np.full((200, px, 3), PREVIEW_DARK),
                          np.full((50, px, 3), PREVIEW_WHITE)])
    d.mkdir(parents=True, exist_ok=True)
    (d / "strip.raw").write_bytes(raw.round().astype("<u2").tobytes())
    (d / "strip.raw.cal").write_bytes(cal.astype("<u2").tobytes())
    (d / "strip.raw.txt").write_text("px=%d\nx=2\nbin=12\nholder=24x217\n" % px)
    return d / "strip"


def stream_run(cli, base, *args):
    r = subprocess.run([str(cli), "--stream", str(base), *map(str, args)],
                       capture_output=True, text=True)
    assert r.returncode == 0, r.stderr
    feeds, end, job = [], None, []
    for line in r.stdout.splitlines(True):
        if line.startswith("feed "):
            lines_in, answer = line[5:].split(": ", 1)
            feeds.append((int(lines_in), json.loads(answer)))
        elif line.startswith("end: "):
            end = json.loads(line[5:])
        else:
            job.append(line)
    return feeds, end, "".join(job)


@needs_cc
def test_engine_stream_seals_the_same_frames_whatever_the_chunking(
        tools, tmp_path):
    cli = tools
    base = write_synthetic_preview(tmp_path / "pv")
    runs = [stream_run(cli, base, "--chunk", n) for n in (1, 13, 0, 99999)]
    frames = [[f for _, j in fe for f in j["frames"]] + e["frames"]
              for fe, e, _ in runs]
    assert all(f == frames[0] for f in frames[1:])
    assert all(r[2] == runs[0][2] for r in runs[1:])
    fr = frames[0]
    assert [f["type"] for f in fr] == ["full"] * 5 + ["half"]
    assert [f["n"] for f in fr] == [1, 2, 3, 4, 5, 6]
    ym = 25.4 / 525
    one_line_a_call = runs[0][0]
    assert len(one_line_a_call) == 6 and runs[0][1]["frames"] == []
    box_pad_mm = 0.3
    rgb_alignment_slack_lines = 4
    sealed_within_lines_of_the_frame_end = 14
    for (k, j), (y0, ln) in zip(one_line_a_call,
                                PREVIEW_FRAMES_START_LENGTH_MM):
        f = j["frames"][0]
        assert abs(f["x"] - (y0 - box_pad_mm) / ym) < \
            rgb_alignment_slack_lines and \
            abs(f["w"] - (ln + 2 * box_pad_mm) / ym) < \
            rgb_alignment_slack_lines + 1
        assert (y0 + ln) / ym < k < \
            (y0 + ln) / ym + sealed_within_lines_of_the_frame_end
    assert "film_base = 0.2100 0.4000 0.6000" in runs[0][2]


@needs_cc
def test_engine_stream_is_develop_then_detect(tools, tmp_path):
    cli = tools
    base = write_synthetic_preview(tmp_path / "pv")
    make("-C", LIBFT, "test/stream_dump")
    r = subprocess.run([str(LIBFT / "test" / "stream_dump"), str(base)],
                       capture_output=True, text=True, cwd=LIBFT / "test")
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


def strip_print_rgba(cli, base, d, *extra,
                     text="emulsion = generic-neg\n"):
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


def print_difference_mean_p99(want, got):
    np = pytest.importorskip("numpy")
    d = np.abs(want[..., :3].astype(int) - got[..., :3].astype(int))
    return float(d.mean()), float(np.percentile(d, 99))


SQRT1_MEAN_MAX = 1.0
SQRT1_P99_MAX = 6.0
CCD_READ_NOISE_DN2, CCD_SHOT_NOISE_DN2_PER_DN = 9, 0.0355
RECORDED_PREVIEW = ROOT / "notes" / "hw" / "neg"


def check_sqrt1_print(cli, base, d):
    want = strip_print_rgba(cli, base, d)
    got = strip_print_rgba(cli, base, d, "--sqrt1")
    assert got.shape == want.shape
    assert (got != want).any(), "the sqrt1 round trip moved no pixel"
    mean, p99 = print_difference_mean_p99(want, got)
    assert mean <= SQRT1_MEAN_MAX and p99 <= SQRT1_P99_MAX, (mean, p99)
    return mean, p99


@needs_cc
def test_engine_prints_the_film_and_its_paper(tools, tmp_path):
    np = pytest.importorskip("numpy")
    base = write_synthetic_preview(tmp_path / "pv",
        PREVIEW_FRAMES_START_LENGTH_MM[:3], lines=2480)
    generic = strip_print_rgba(tools, base, tmp_path)
    gold = strip_print_rgba(tools, base, tmp_path,
                       text="emulsion = kodak-gold-200\n")
    paper = strip_print_rgba(tools, base, tmp_path,
                        text="emulsion = kodak-gold-200\n"
                             "paper = kodak-ektacolor\n")
    assert generic.shape == gold.shape == paper.shape
    for a, b in ((generic, gold), (gold, paper)):
        assert print_difference_mean_p99(a, b)[0] > 1


@needs_cc
def test_engine_sqrt1_preview_prints_within_a_level_of_16bit(tools,
                                                              tmp_path):
    base = write_synthetic_preview(tmp_path / "pv",
        PREVIEW_FRAMES_START_LENGTH_MM[:3], lines=2480)
    check_sqrt1_print(tools, base, tmp_path)


@needs_cc
@pytest.mark.skipif(not RECORDED_PREVIEW.with_suffix(".raw").exists(),
                    reason="needs the recorded preview notes/hw/neg.raw")
def test_engine_sqrt1_recorded_preview_prints_as_16bit(tools, tmp_path):
    print(check_sqrt1_print(tools, RECORDED_PREVIEW, tmp_path))


@needs_cc
@pytest.mark.skipif(not RECORDED_PREVIEW.with_suffix(".raw").exists(),
                    reason="needs the recorded preview notes/hw/neg.raw")
def test_engine_recorded_preview_balance_holds_under_ccd_noise(tools,
                                                                tmp_path):
    np = pytest.importorskip("numpy")
    raw = np.fromfile(RECORDED_PREVIEW.with_suffix(".raw"), "<u2")
    raw = raw.reshape(-1, 3).astype(np.float64)
    cal = np.fromfile(str(RECORDED_PREVIEW) + ".raw.cal", "<u2")
    meta = Path(str(RECORDED_PREVIEW) + ".raw.txt").read_text()
    px = int(re.search(r"^px=(\d+)$", meta, re.M).group(1))
    cal_dark_lines = 100
    dark = cal.reshape(-1, px, 3)[:cal_dark_lines].mean(axis=(0, 1))
    sigma = np.sqrt(CCD_READ_NOISE_DN2 + CCD_SHOT_NOISE_DN2_PER_DN *
                    np.clip(raw - dark, 0, None))
    want = strip_print_rgba(tools, RECORDED_PREVIEW, tmp_path)
    for seed in (1, 2):
        d = tmp_path / ("noise%d" % seed)
        d.mkdir()
        for ext in (".raw.cal", ".raw.faul", ".raw.txt", ".job"):
            shutil.copy(str(RECORDED_PREVIEW) + ext, d / ("neg" + ext))
        noise = np.random.default_rng(seed).normal(size=raw.shape)
        noisy = raw + noise * sigma
        np.clip(np.round(noisy), 0, 65535).astype("<u2").tofile(d / "neg.raw")
        got = strip_print_rgba(tools, d / "neg", d)
        shift = (got[..., :3].astype(int) - want[..., :3]).reshape(-1, 3)
        shift = shift.mean(axis=0)
        assert (abs(shift) <= 1.0).all(), (seed, shift)


def quick_run(cli, pv, d, wins, chunk, *extra, name=None):
    out = d / (name or "quick%d" % chunk)
    out.mkdir()
    r = subprocess.run([str(cli), "--quick", str(pv), "--print",
                        str(wins[0].parent / "strip.print"), "--chunk",
                        str(chunk), *map(str, extra), "-o", str(out),
                        *map(str, wins)], capture_output=True, text=True)
    pieces_per_frame = {int(m[0]): int(m[1])
                        for m in re.findall(r"^quick (\d+): (\d+) \d+$",
                                            r.stdout, re.M)}
    return out, pieces_per_frame, r


TIFF_TYPE_SHORT_COUNT_1_BIG_ENDIAN = b"\0\x03\0\0\0\x01"


def exif_orientation(b):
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
                    assert e[2:8] == TIFF_TYPE_SHORT_COUNT_1_BIG_ENDIAN
                    return int.from_bytes(e[8:10], "big")
        i += 2 + n
    return None


@needs_cc
def test_engine_quick_jpeg_while_scanning(
        tools, synthetic_share_window_scan, tmp_path):
    cli = tools
    pv = write_synthetic_preview(tmp_path / "pv")
    wins = three_window_scans(tmp_path / "w", synthetic_share_window_scan)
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
    noise_reduction_band_rows = 128
    header_and_end = 2
    rows = jpeg_size((runs[0][0] / "quick_frame01.jpg").read_bytes())[1]
    bands = -(-rows // noise_reduction_band_rows)
    last_two_bands_as_one = bands + header_and_end - 1
    assert all(v in (last_two_bands_as_one, bands + header_and_end)
               for v in runs[0][1].values()), (rows, runs[0][1])
    assert bands > 5
    all_rows_at_once = 1
    assert runs[3][1] == {n: header_and_end + all_rows_at_once
                          for n in (1, 2, 3)}
    out = runs[1][0]
    q1 = (out / "quick_frame01.jpg").read_bytes()
    q2 = (out / "quick_frame02.jpg").read_bytes()
    assert (exif_orientation(q1), exif_orientation(q2)) == (5, 2)
    across_px, along_px = jpeg_size(q1)
    assert along_px > across_px and jpeg_size(q2) == (across_px, along_px)
    t2 = (out / "quick_frame02.jpg.txt").read_text()
    assert t2.startswith("emulsion=generic-neg\n")
    assert "\nframe=2\ncmyd=3 -2 0 1\n" in t2 and t2.endswith("rotate=90\n")
    assert "\nnr_sensor=1\nnr_chroma=2\nnr_grain=0\nsharpen=0\n" in t2
    assert "rotate=" not in (out / "quick_frame01.jpg.txt").read_text()


@needs_cc
def test_engine_quick_jpeg_refuses_short_windows_and_unpreviewed_frames(
        tools, synthetic_share_window_scan, tmp_path):
    cli = tools
    pv = write_synthetic_preview(tmp_path / "pv")
    wins = three_window_scans(tmp_path / "w", synthetic_share_window_scan)
    raw = wins[0].read_bytes()
    px = int(re.search(r"^px=(\d+)$", Path(str(wins[0]) + ".txt")
                       .read_text(), re.M).group(1))
    rgb16_line_bytes = px * 6
    wins[0].write_bytes(raw[:len(raw) // 2 // rgb16_line_bytes *
                            rgb16_line_bytes])
    _, _, r = quick_run(cli, pv, tmp_path, wins[:1], 0)
    assert r.returncode == 1
    rows_in_36mm = round(36 / 25.4 * SHARE_WINDOW_PPI)
    assert re.fullmatch(r"ftdev: frame 1: jpeg: \d+ of %d rows\n" %
                        rows_in_36mm, r.stderr), r.stderr
    (tmp_path / "pv" / "strip.raw").write_bytes(b"")
    _, _, r = quick_run(cli, pv, tmp_path / "pv", wins[1:2], 0)
    assert (r.returncode, r.stderr) == \
        (1, "ftdev: jpeg: the frame is not in the preview (its balance)\n")


def srgb_levels_to_linear(levels):
    np = pytest.importorskip("numpy")
    v = np.asarray(levels, float) / 255
    return np.where(v <= 0.04045, v / 12.92, ((v + 0.055) / 1.055) ** 2.4)


def linear_to_unrounded_srgb_levels(linear):
    np = pytest.importorskip("numpy")
    v = np.clip(linear, 0, 1)
    return 255 * np.where(v <= 0.0031308, v * 12.92,
                          1.055 * v ** (1 / 2.4) - 0.055)


def box_downscale(pixels, width, height):
    np = pytest.importorskip("numpy")
    h, w, _ = pixels.shape
    rows, cols = np.arange(h) * height // h, np.arange(w) * width // w
    first_row_of_each_box = np.searchsorted(rows, np.arange(height))
    first_col_of_each_box = np.searchsorted(cols, np.arange(width))
    box = np.add.reduceat(np.add.reduceat(pixels, first_row_of_each_box,
                                          axis=0),
                          first_col_of_each_box, axis=1)
    return box / (np.bincount(rows)[:, None, None] *
                  np.bincount(cols)[None, :, None])


THUMB_MEAN_MAX = 3.5
THUMB_P99_MAX = 12.0


@needs_cc
def test_engine_quick_thumb_is_the_jpeg_box_averaged_in_linear_light(
        tools, synthetic_share_window_scan, tmp_path):
    np = pytest.importorskip("numpy")
    Image = pytest.importorskip("PIL.Image")
    import io
    pv = write_synthetic_preview(tmp_path / "pv",
        PREVIEW_FRAMES_START_LENGTH_MM[:3], lines=2480)
    wins = three_window_scans(tmp_path / "w", synthetic_share_window_scan)[:2]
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
        want = linear_to_unrounded_srgb_levels(
            box_downscale(srgb_levels_to_linear(big), tw, th))
        d = np.abs(want - small)
        assert d.mean() <= THUMB_MEAN_MAX and \
            np.percentile(d, 99) <= THUMB_P99_MAX, \
            (n, d.mean(), np.percentile(d, 99))
    whole, _, r = quick_run(tools, pv, tmp_path, wins[:1], 0, "--thumb",
                            5000, name="whole")
    assert r.returncode == 0, r.stderr
    assert jpeg_size((whole / "quick_frame01.thumb.jpg").read_bytes()) == \
        jpeg_size((whole / "quick_frame01.jpg").read_bytes())
    assert (whole / "quick_frame01.jpg").read_bytes() == \
        (out / "quick_frame01.jpg").read_bytes()


def stream_preview(cli, base, path):
    r = subprocess.run([str(cli), "--stream", str(base), "--chunk", "99999",
                        "--preview", str(path)], capture_output=True, text=True)
    assert r.returncode == 0, r.stderr
    m = re.search(r"^preview (\d+) (\d+) ([\d.]+) (\d+)$", r.stdout, re.M)
    return int(m[1]), int(m[2]), float(m[3]), int(m[4])


def dng_ascii_tag(b, tag):
    typ, count, at = dng_tags(b)[tag]
    assert typ == TIFF_TYPE_ASCII
    return b[at:at + count].rstrip(b"\0").decode()


def realigned_flat_preview(raw, px):
    np = pytest.importorskip("numpy")
    flat = (np.frombuffer(raw, "<u2").reshape(-1, px, 3).astype(float) -
            PREVIEW_DARK) / (PREVIEW_WHITE - PREVIEW_DARK)
    return np.stack([flat[2:, :, 0], flat[1:-1, :, 1], flat[:-2, :, 2]],
                    axis=2)


FLOAT_FLATFIELD_ERROR_IN_DNG_LEVELS = 1


@needs_cc
@pytest.mark.parametrize("header_lines, ppi", [
    ("", 525), ("ppi=266.6667\nholder=3x6x6\n", 266.667)])
def test_engine_preview_dng_is_every_row_the_scanner_sent_in_16bit(
        tools, tmp_path, header_lines, ppi):
    np = pytest.importorskip("numpy")
    base = write_synthetic_preview(tmp_path / "pv",
        PREVIEW_FRAMES_START_LENGTH_MM[:3], lines=2480)
    header = Path(str(base) + ".raw.txt")
    header.write_text(header.read_text().replace("holder=24x217\n",
                                                 header_lines or
                                                 "holder=24x217\n"))
    Path(str(base) + ".raw.desc").write_text(
        "scan=2026-11-26_001 preview=strip\n2026:11:26 12:00:00\n")
    path = tmp_path / "preview.dng"
    said = stream_preview(tools, base, path)
    b = path.read_bytes()
    w, h, rows = dng_pixels(b)
    assert said == (w, h, ppi, len(b)) and (w, h) == (666, 2480 - 2)
    tags = dng_tags(b)
    assert tags[TIFF_ORIENTATION][2] == 5
    num, den = struct.unpack_from("<II", b, tags[TIFF_X_RESOLUTION][2])
    assert num / den == ppi
    assert dng_ascii_tag(b, TIFF_IMAGE_DESCRIPTION) == \
        "scan=2026-11-26_001 preview=strip"
    assert dng_ascii_tag(b, TIFF_DATE_TIME) == "2026:11:26 12:00:00"
    got = np.frombuffer(rows, "<u2").reshape(h, w, 3).astype(int)
    want = realigned_flat_preview(Path(str(base) + ".raw").read_bytes(), w)
    levels_off = np.abs(got - np.clip(want, 0, 1) * 65535)
    assert levels_off.max() <= FLOAT_FLATFIELD_ERROR_IN_DNG_LEVELS, \
        levels_off.max()


@needs_cc
def test_engine_preview_dng_without_strip_rows_is_refused(tools, tmp_path):
    base = write_synthetic_preview(tmp_path / "pv", (), lines=10)
    (tmp_path / "pv" / "strip.raw").write_bytes(b"")
    r = subprocess.run([str(tools), "--stream", str(base), "--preview",
                        str(tmp_path / "none.dng")], capture_output=True,
                       text=True)
    assert (r.returncode, r.stderr) == (1, "ftdev: preview: no strip rows\n")


REF_CALIBRATION_LINES = 250
REF_WHITE_FROM_LINE = 185
REF_PIXELS, REF_FIRST_PIXEL, REF_PPI = 48, 5, 3150
REF_CCD_LEAD_IN_PIXELS = 144
REF_FAULTY_TABLE_LEAD_IN_PIXELS = 143
REF_IMAGE_LINES_BY_BIN = {1: 60, 2: 40}
REF_DATE_TIME = "2026:11:17 12:00:00"
REF_ARCHIVE_DNG_SHA256_BY_BIN = {
    1: "e9f6374b75e590bc853d1b5baf0ac5a6142715b1aa454ccd89fcb8cb475bf514",
    2: "cf704548df766bd77474ce4885f2c10363b3f894deba744c45e96fa55b1a6be9",
}


def ref_calibration_value(line, index):
    dark = 300 + (index * 7) % 40 + (line & 1)
    white = 2700 + (index * 13) % 900 + (line % 3)
    if line == REF_WHITE_FROM_LINE:
        return dark + (white - dark) * 87 // 100
    return white if line > REF_WHITE_FROM_LINE else dark


def ref_image_value(line, index, b):
    return 250 + (line * 131 + index * 977 + b * 17) % 4000


def ref_lines(count, value):
    n = REF_PIXELS * 3
    return b"".join(struct.pack("<%dH" % n, *(value(l, i) for i in range(n)))
                    for l in range(count))


def write_ref_window(raw, b):
    lines = REF_IMAGE_LINES_BY_BIN[b]
    raw.write_bytes(ref_lines(lines, lambda l, i: ref_image_value(l, i, b)))
    Path(str(raw) + ".cal").write_bytes(
        ref_lines(REF_CALIBRATION_LINES, ref_calibration_value))
    faulty_red_then_blue = (4, 9, 10)
    ccd = [(p + REF_FIRST_PIXEL) * b + REF_FAULTY_TABLE_LEAD_IN_PIXELS
           for p in faulty_red_then_blue]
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


TIFF_TYPE_ASCII, TIFF_TYPE_SHORT = 2, 3
TIFF_IMAGE_WIDTH, TIFF_IMAGE_LENGTH = 256, 257
TIFF_IMAGE_DESCRIPTION = 270
TIFF_STRIP_OFFSETS = 273
TIFF_ORIENTATION = 274
TIFF_X_RESOLUTION = 282
TIFF_DATE_TIME = 306
TIFF_BITS_PER_SAMPLE = 258
TIFF_PHOTOMETRIC = 262
PHOTOMETRIC_LINEAR_RAW = 34892


def dng_tags(b):
    ifd = struct.unpack_from("<I", b, 4)[0]
    n = struct.unpack_from("<H", b, ifd)[0]
    tags = {}
    for i in range(n):
        tag, typ, cnt, val = struct.unpack_from("<HHII", b, ifd + 2 + 12 * i)
        one_short = typ == TIFF_TYPE_SHORT and cnt == 1
        tags[tag] = (typ, cnt, val & 0xFFFF if one_short else val)
    return tags


def dng_columns_and_rows(b):
    columns, rows, _ = dng_pixels(b)
    return {"columns": columns, "rows": rows}


def dng_pixels(b):
    t = dng_tags(b)
    w, h = t[TIFF_IMAGE_WIDTH][2], t[TIFF_IMAGE_LENGTH][2]
    offsets = t[TIFF_STRIP_OFFSETS]
    first = offsets[2] if offsets[1] == 1 else \
        struct.unpack_from("<I", b, offsets[2])[0]
    assert len(b) == first + w * h * 6
    return w, h, b[first:]


def dng_run(cli, d, wins, *args):
    out = d / "dng"
    out.mkdir(parents=True, exist_ok=True)
    r = subprocess.run([str(cli), "--dng", *map(str, args), "-o", str(out),
                        *map(str, wins)], capture_output=True, text=True)
    row_col_rows_cols = {int(m[0]): tuple(map(int, m[1:])) for m in re.findall(
        r"^dng (\d+): \d+ \d+ box=(\d+) (\d+) (\d+) (\d+) \{", r.stdout,
        re.M)}
    return out, row_col_rows_cols, r


def dng_digests(r):
    return {int(m[0]): json.loads(m[1]) for m in re.findall(
        r"^dng (\d+): \d+ \d+ box=\d+ \d+ \d+ \d+ (\{.*\})$", r.stdout, re.M)}


@needs_cc
@pytest.mark.parametrize("chunk", [1, 7, 0, 99999])
@pytest.mark.parametrize("b", [1, 2])
def test_engine_dng_window_is_the_archive_dng_whatever_the_chunking(
        tools, tmp_path, b, chunk):
    write_ref_window(tmp_path / "win.raw", b)
    out, boxes, r = dng_run(tools, tmp_path, [tmp_path / "win.raw"],
                            "--frame", 0, "--chunk", chunk)
    assert r.returncode == 0, r.stderr
    got = (out / "dng_frame00.dng").read_bytes()
    assert hashlib.sha256(got).hexdigest() == REF_ARCHIVE_DNG_SHA256_BY_BIN[b]
    assert boxes[0][:2] == (0, 0)
    assert dng_digests(r)[0] == {"sha256": REF_ARCHIVE_DNG_SHA256_BY_BIN[b],
                                 "bytes": len(got),
                                 **dng_columns_and_rows(got)}


@needs_cc
def test_engine_dng_whole_window_takes_one_window(
        tools, synthetic_share_window_scan, tmp_path):
    wins = three_window_scans(tmp_path / "w", synthetic_share_window_scan)
    out, _, r = dng_run(tools, tmp_path, wins[:2], "--frame", 0)
    assert r.returncode == 2 and "--frame 0 -o outdir window.raw\n" in \
        r.stderr
    assert list(out.iterdir()) == []


@needs_cc
def test_engine_dng_frames_are_window_crops(
        tools, synthetic_share_window_scan, tmp_path):
    wins = three_window_scans(tmp_path / "w", synthetic_share_window_scan)
    out0, _, r = dng_run(tools, tmp_path / "a", wins[:1], "--frame", 0)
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
    assert dng_tags(f1)[TIFF_ORIENTATION][2] == 5
    assert dng_tags((out1 / "dng_frame02.dng").read_bytes())[
        TIFF_ORIENTATION][2] == 2


@needs_cc
def test_engine_dng_is_the_jpeg_size(
        tools, synthetic_share_window_scan, tmp_path):
    cli = tools
    pv = write_synthetic_preview(tmp_path / "pv")
    wins = three_window_scans(tmp_path / "w", synthetic_share_window_scan)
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
def test_engine_dng_digest_is_the_files_whatever_the_chunking(
        tools, synthetic_share_window_scan, tmp_path, chunk):
    wins = three_window_scans(tmp_path / "w", synthetic_share_window_scan)
    out, _, r = dng_run(tools, tmp_path, wins, "--chunk", chunk, "--print",
                        wins[0].parent / "strip.print")
    assert r.returncode == 0, r.stderr
    digests = dng_digests(r)
    assert sorted(digests) == [1, 2, 3]
    for n, d in digests.items():
        b = (out / ("dng_frame%02d.dng" % n)).read_bytes()
        assert d == {"sha256": hashlib.sha256(b).hexdigest(),
                     "bytes": len(b), **dng_columns_and_rows(b)}


@needs_cc
def test_engine_dng_refuses_short_windows_and_frames_not_in_the_txt(
        tools, synthetic_share_window_scan, tmp_path):
    wins = three_window_scans(tmp_path / "w", synthetic_share_window_scan)
    raw = wins[0].read_bytes()
    px = int(re.search(r"^px=(\d+)$", Path(str(wins[0]) + ".txt")
                       .read_text(), re.M).group(1))
    rgb16_line_bytes = px * 6
    wins[0].write_bytes(raw[:len(raw) // 2 // rgb16_line_bytes *
                            rgb16_line_bytes])
    _, _, r = dng_run(tools, tmp_path / "s", wins[:1])
    assert r.returncode == 1 and "dng: " in r.stderr and " rows" in r.stderr
    _, _, r = dng_run(tools, tmp_path / "f", wins[1:2], "--frame", 9)
    assert r.returncode == 1 and r.stderr.startswith("ftdev: ")


SAME_MEAN_MAX = 0.25
SAME_P99_MAX = 2
SAME_WORST_MAX = 16


def same_picture(a, b):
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


def render_run(cli, raw, print_, frame, out, *args):
    out.mkdir(parents=True, exist_ok=True)
    r = subprocess.run([str(cli), "--render",
                        "--print", str(print_), "--frame", str(frame),
                        *map(str, args), "-o", str(out), str(raw)],
                       capture_output=True, text=True)
    jpg = out / ("render_frame%02d.jpg" % frame)
    return (jpg.read_bytes() if r.returncode == 0 else None), r


def made_scan(tools, d, scan):
    pv = write_synthetic_preview(d / "pv",
        PREVIEW_FRAMES_START_LENGTH_MM[:3], lines=2480)
    wins = three_window_scans(d / "w", scan)[:2]
    _, _, job = stream_run(tools, pv, "--chunk", 99999)
    (d / "job.txt").write_text(job)
    quick, _, q = quick_run(tools, pv, d, wins, 0, "--thumb", 160)
    assert q.returncode == 0, q.stderr
    dngs, _, r = dng_run(tools, d / "d", wins, "--print",
                         wins[0].parent / "strip.print")
    assert r.returncode == 0, r.stderr
    return d / "job.txt", quick, dngs, wins


@needs_cc
def test_engine_render_is_the_scan_jpeg(
        tools, synthetic_share_window_scan, tmp_path):
    job, quick, dngs, wins = made_scan(
        tools, tmp_path, synthetic_share_window_scan)
    pr = wins[0].parent / "strip.print"
    made = {}
    for n in (1, 2):
        raw = dngs / ("dng_frame%02d.dng" % n)
        runs = [render_run(tools, raw, pr, n, tmp_path / ("r%d_%d" % (
            n, chunk)), "--job", job, "--thumb", 160, "--chunk", chunk)
            for chunk in (1, 64, 0, 99999)]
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
    other = tmp_path / "other.print"
    other.write_text("emulsion = generic-neg\n\n[frame 1]\ncmyd = 0 0 0 4\n")
    jpg, r = render_run(tools, dngs / "dng_frame01.dng", other, 1,
                        tmp_path / "other", "--job", job)
    assert jpg is not None, r.stderr
    with pytest.raises(AssertionError):
        same_picture(jpg, made[1])


@needs_cc
def test_engine_render_refuses_bad_dngs_and_writes_nothing(
        tools, synthetic_share_window_scan, tmp_path):
    job, _, dngs, wins = made_scan(
        tools, tmp_path, synthetic_share_window_scan)
    pr = wins[0].parent / "strip.print"
    b = (dngs / "dng_frame01.dng").read_bytes()
    cut = tmp_path / "cut.dng"
    cut.write_bytes(b[:-1])
    jpg, r = render_run(tools, cut, pr, 1, tmp_path / "c")
    assert jpg is None and re.fullmatch(
        r"ftdev: dng: strip \d+ outside the file\n", r.stderr), r.stderr
    t = dng_tags(b)
    assert t[TIFF_STRIP_OFFSETS][1] > 2
    swapped = bytearray(b)
    at = t[TIFF_STRIP_OFFSETS][2]
    swapped[at + 4:at + 8], swapped[at + 8:at + 12] = \
        b[at + 8:at + 12], b[at + 4:at + 8]
    (tmp_path / "swapped.dng").write_bytes(bytes(swapped))
    jpg, r = render_run(tools, tmp_path / "swapped.dng", pr, 1,
                        tmp_path / "s")
    assert jpg is None and r.stderr == (
        "ftdev: dng: strip 1 not after strip 0 (the strips are not in one "
        "run)\n"), r.stderr
    junk = tmp_path / "junk.dng"
    junk.write_bytes(b"not a dng")
    jpg, r = render_run(tools, junk, pr, 1, tmp_path / "j")
    assert jpg is None and r.stderr == \
        "ftdev: dng: not a little-endian TIFF\n", r.stderr
    for d in ("c", "s", "j"):
        assert not list((tmp_path / d).iterdir())


@needs_cc
@pytest.mark.parametrize("chunk", [1, 7, 0, 65536])
def test_engine_sha256_in_pieces_is_hashlibs(
        tools, synthetic_share_window_scan, tmp_path, chunk):
    files = {"empty": b"", "abc": b"abc", "two": b"a" * 64 + b"b" * 65}
    for name, b in files.items():
        (tmp_path / name).write_bytes(b)
    wins = three_window_scans(tmp_path / "w", synthetic_share_window_scan)[:1]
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
    assert dng_digests(r)[1] == {
        **json.loads(cli_out(tools, "--sha256", dng)),
        **dng_columns_and_rows(dng.read_bytes())}


DOF95_K, LENS_P = 980.0, 3.4799e-4
LENS_2P = ("film = 1468601.0\nw = 268105.0\nfl = 317836.0\n"
           "p = 6.9598e-04\n")


def dof95(scale, b, p=LENS_P):
    m = p * scale
    return DOF95_K * (1 + m) / (m * m) * max(b, 1)


LISTED_PPIS = (1220, 1730, 2450, 3000, 3460, 4000, 4800, 6300)

DMAX_TXT = ("# scale dark_lines white_lines dark_r dark_g dark_b span_r"
            " span_g span_b sigma_r sigma_g sigma_b taken\n"
            "6300 185 53 330 345 345 3300 1990 2120 3.1 3.1 3.2 2026-11-16\n"
            "2000 185 53 333 347 347 11580 6915 7170 3.1 3.1 3.15"
            " 2026-11-17\n")


def write_preview_calibration_burst(base, checkerboard_noise=3,
                                    white_span=3000, px=64):
    dark_lines, white_lines = 200, 50
    values = []
    for line in range(dark_lines + white_lines):
        for pixel in range(px):
            for channel in range(3):
                v = 300 + channel * 10
                if line < dark_lines:
                    v += checkerboard_noise if (line + pixel) % 2 == 0 \
                        else -checkerboard_noise
                else:
                    v += white_span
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
def test_engine_dmax_is_measured_never_modelled(tools, tmp_path):
    run = lambda a: subprocess.run([str(tools), *map(str, a)],
                                   capture_output=True, text=True)
    res = cli_json(run, "--resolutions", *LISTED_PPIS)
    assert [r["ppi"] for r in res] == list(LISTED_PPIS)
    assert all(r["dmax"] is None for r in res)

    write_preview_calibration_burst(tmp_path / "pv")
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
    res = cli_json(run, "--resolutions", "--dmax", table, *LISTED_PPIS)
    for x in res:
        est = cli_json(run, "--dmax", table, x["ppi"])
        assert est is not None
        assert x["dmax"] == float("%.1f" % est)
        assert x["dmax_scale"] == 6300 and x["dmax_taken"] == "2026-11-17"
    assert res[0]["dmax"] > res[-1]["dmax"]
    assert cli_json(run, "--dmax", table, 6301) is None
    assert cli_json(run, "--dmax", table, 0) is None

    write_preview_calibration_burst(tmp_path / "bright", white_span=6000)
    r = run(["--dmax-measure", tmp_path / "bright", "2026-11-18", table])
    assert r.returncode == 0, r.stderr
    table.write_text(r.stdout)
    rows = [x.split() for x in r.stdout.splitlines() if x[:1] != "#"]
    assert len(rows) == 1 and rows[0][-1] == "2026-11-18"
    assert cli_json(run, "--dmax", table, 6300) - dmax == \
        pytest.approx(math.log10(2), abs=1e-3)

    write_preview_calibration_burst(tmp_path / "flat", checkerboard_noise=0)
    r = run(["--dmax-measure", tmp_path / "flat", "2026-11-18"])
    assert r.returncode == 1 and "no noise" in r.stderr
    cal = tmp_path / "pv.cal"
    cal.write_bytes(cal.read_bytes()[:64 * 6 * 30])
    r = run(["--dmax-measure", tmp_path / "pv", "2026-11-18"])
    assert r.returncode == 1 and "dark" in r.stderr


@needs_cc
def test_a_slowed_scan_is_not_measured_for_dmax(tools, tmp_path):
    write_preview_calibration_burst(tmp_path / "slowed")
    with (tmp_path / "slowed.txt").open("a") as header:
        header.write("line_period=167\n")
    r = subprocess.run([str(tools), "--dmax-measure", str(tmp_path / "slowed"),
                        "2026-12-27"], capture_output=True, text=True)
    assert r.returncode == 1 and "slowed" in r.stderr


@needs_cc
def test_engine_resolutions_on_3x6x6_are_the_five_it_can_scan(tools,
                                                              tmp_path):
    run = lambda a: subprocess.run([str(tools), *map(str, a)],
                                   capture_output=True, text=True)
    every = cli_json(run, "--resolutions", *LISTED_PPIS)
    wide = cli_json(run, "--resolutions", "--holder", "3x6x6",
                    *LISTED_PPIS)
    assert [r["ppi"] for r in wide] == [1220, 1730, 2450, 3000, 3460]
    assert [r["px"] for r in wide] == [r["px"] for r in every[:5]]
    table = tmp_path / "dmax.txt"
    table.write_text(DMAX_TXT)
    wide = cli_json(run, "--resolutions", "--holder", "3x6x6", "--dmax",
                    table, *LISTED_PPIS)
    for x in wide:
        est = cli_json(run, "--dmax", table, x["ppi"])
        assert x["dmax"] == float("%.1f" % est)
    r = run(["--resolutions", "--holder", "nope", 1730])
    assert r.returncode == 1 and "resolutions: no holder nope" in r.stderr


@needs_cc
def test_page_ppi_list_is_the_shared_list(tools):
    listed = cli_json(lambda a: subprocess.run(
        [str(tools), *map(str, a)], capture_output=True, text=True),
        "--listed-ppis")
    page = (ROOT / "quixote" / "www" / "index.html").read_text()
    on_the_page = re.search(r"PPI=\[([0-9,]+)\]", page).group(1)
    assert listed == list(LISTED_PPIS)
    assert [int(x) for x in on_the_page.split(",")] == listed


PX_WHOSE_6_BYTES_WRAP_A_64_BIT_SIZE_T_TO_2048 = (2 ** 64 + 2048) // 6
PX_WHOSE_6_BYTES_WRAP_A_32_BIT_SIZE_T_TO_2 = (2 ** 32 + 2) // 6
FT_CCD_PIXELS_READ = 7992


def write_calibration_burst_claiming_px(base, px, line_bytes):
    Path(str(base) + ".cal").write_bytes(bytes(line_bytes * 200))
    Path(str(base) + ".txt").write_text("px=%d\nppi=525\nbin=12\n" % px)


DMAX_PX_PAST_THE_CCD = (
    (PX_WHOSE_6_BYTES_WRAP_A_64_BIT_SIZE_T_TO_2048, 2048),
    (PX_WHOSE_6_BYTES_WRAP_A_32_BIT_SIZE_T_TO_2, 2),
    (FT_CCD_PIXELS_READ + 1, (FT_CCD_PIXELS_READ + 1) * 6),
)


@needs_cc
@pytest.mark.parametrize("px,line_bytes", DMAX_PX_PAST_THE_CCD)
def test_engine_dmax_refuses_a_px_past_the_ccd_before_reading(
        tools, tmp_path, px, line_bytes):
    write_calibration_burst_claiming_px(tmp_path / "pv", px, line_bytes)
    r = subprocess.run([str(tools), "--dmax-measure", str(tmp_path / "pv"),
                        "2026-11-18"], capture_output=True, text=True)
    assert r.returncode == 1, r.stderr
    assert "px, ppi and bin do not fit the .cal" in r.stderr



MOTOR_POSITIONS_FILE = (ROOT / "tests" / "fixtures" / "motor_positions" /
                        "FP00804010.txt")
FLEXCOLOR_FIT_K0_K1_K2_K3 = (5.5043335, 4.68534899, 3.22504366e-06,
                             3.22211304e-06)


def import_motor_positions(tools, path):
    return subprocess.run([str(tools), "--motor-positions-import", str(path)],
                          capture_output=True, text=True)


LENS_KEYS = {"film", "w", "fl", "flc", "p"}


def focus_txt_values(text):
    pairs = (line.split("=") for line in text.splitlines()
             if line and not line.startswith("#"))
    return {k.strip(): float(v) for k, v in pairs if k.strip() in LENS_KEYS}


@needs_cc
def test_engine_imports_flexcolors_fit_from_a_motor_positions_file(tools,
                                                                  tmp_path):
    r = import_motor_positions(tools, MOTOR_POSITIONS_FILE)
    assert r.returncode == 0, r.stderr
    imported = json.loads(r.stdout)
    assert imported["scanner_id"] == "FP00804010"
    k0, k1, k2, k3 = FLEXCOLOR_FIT_K0_K1_K2_K3
    lens = focus_txt_values(imported["focus_txt"])
    assert lens == {"film": pytest.approx(k1 / k3, abs=1),
                    "w": pytest.approx(k0 / k2 - k1 / k3, abs=1),
                    "fl": pytest.approx(1 / k3, abs=1),
                    "flc": pytest.approx(1 / k2, abs=1),
                    "p": pytest.approx(9e-4 / 2.54, rel=1e-12)}
    focus_txt = tmp_path / "focus.txt"
    focus_txt.write_text(imported["focus_txt"])
    r = subprocess.run([str(tools), "--resolutions", "--lens", str(focus_txt),
                        "3200"], capture_output=True, text=True)
    assert r.returncode == 0, r.stderr


@needs_cc
def test_engine_import_names_the_motor_positions_file_in_focus_txt(tools,
                                                                    tmp_path):
    r = import_motor_positions(tools, MOTOR_POSITIONS_FILE)
    assert r.returncode == 0, r.stderr
    focus_txt = json.loads(r.stdout)["focus_txt"]
    assert focus_txt.splitlines()[0] == "# motor positions file FP00804010"
    lens = tmp_path / "focus.txt"
    lens.write_text(focus_txt)
    r = subprocess.run([str(tools), "--resolutions", "--lens", str(lens),
                        "3200"], capture_output=True, text=True)
    assert r.returncode == 0, r.stderr


@needs_cc
def test_engine_import_keeps_the_files_slots_and_info_in_focus_txt(tools):
    imported = json.loads(import_motor_positions(tools,
                                                 MOTOR_POSITIONS_FILE).stdout)
    lines = imported["focus_txt"].splitlines()
    assert "slot = 1 462608 871470 25800" in lines
    assert "slot = 15 0 0 3995" in lines
    assert "info = 5 FP00804010" in lines
    assert len([x for x in lines if x.startswith("slot = ")]) == 20
    assert imported["focusmap"] is None


FOCUSMAP_TEXT = ("# focusmap 3\n"
                 "# holder scale peaks offset/date/crops/miss/width/top ...\n"
                 "# holder scale offset offset conf date\n"
                 "# holder scale edge strips blocks mean_nm m2_nm2\n"
                 "24x217 4000 offset -350 3 20261116\n"
                 "24x217 4000 edge 6 120 23000 1500000000\n"
                 "24x217 6300 peaks " +
                 " ".join("-78%d/2026112%d/5/370/312/66000" % (i, i)
                          for i in range(9)) + "\n")


def export_motor_positions(tools, *args):
    r = subprocess.run([str(tools), "--motor-positions-export",
                        *map(str, args)], capture_output=True, text=True)
    assert r.returncode == 0, r.stderr
    return json.loads(r.stdout)


@needs_cc
def test_engine_exports_kept_slots_or_flexcolors_defaults(tools, tmp_path):
    imported = json.loads(import_motor_positions(tools,
                                                 MOTOR_POSITIONS_FILE).stdout)
    focus_txt = tmp_path / "focus.txt"
    focus_txt.write_text(imported["focus_txt"])
    kept = export_motor_positions(tools, focus_txt, "-")
    assert kept["scanner_id"] == "FP00804010"
    assert "CCD1=462608\nOPTIC1=871470\nDRUM1=25800\n" in kept["file"]
    assert "DRUM3=576000\n" in kept["file"]
    defaults = export_motor_positions(tools, "-", "-", "FP00804011")
    assert defaults["scanner_id"] == "FP00804011"
    assert "CCD1=461200\nOPTIC1=875800\nDRUM1=25800\n" in defaults["file"]
    assert "INFO5=FP00804011\n" in defaults["file"]
    assert all(len(line) <= 250 for line in defaults["file"].splitlines())


@needs_cc
def test_engine_export_then_import_gives_back_focus_txt_and_focusmap(
        tools, tmp_path):
    imported = json.loads(import_motor_positions(tools,
                                                 MOTOR_POSITIONS_FILE).stdout)
    focus_txt = tmp_path / "focus.txt"
    focus_txt.write_text(imported["focus_txt"])
    focusmap = tmp_path / "focusmap.txt"
    focusmap.write_text(FOCUSMAP_TEXT)
    exported = tmp_path / "FP00804010.txt"
    exported.write_text(export_motor_positions(tools, focus_txt, focusmap,
                                               "FP00804010")["file"])
    r = import_motor_positions(tools, exported)
    assert r.returncode == 0, r.stderr
    assert json.loads(r.stdout) == {"focus_txt": focus_txt.read_text(),
                                    "scanner_id": "FP00804010",
                                    "focusmap": FOCUSMAP_TEXT}


@needs_cc
def test_engine_imports_a_crlf_motor_positions_file_like_lf(tools, tmp_path):
    crlf = tmp_path / "FP00804010.txt"
    crlf.write_bytes(MOTOR_POSITIONS_FILE.read_bytes().replace(b"\n",
                                                               b"\r\n"))
    lf = import_motor_positions(tools, MOTOR_POSITIONS_FILE)
    assert lf.returncode == 0, lf.stderr
    assert import_motor_positions(tools, crlf).stdout == lf.stdout


@needs_cc
@pytest.mark.parametrize("edit, reason", [
    (lambda t: t.replace("OPTIC7=530000\n", ""),
     "motor positions file: focus point 7 has no OPTIC"),
    (lambda t: t + "CCD16=466453\n",
     "motor positions file line 73: CCD16 twice"),
    (lambda t: t.replace("CCD18=57377", "CCD18=5000"),
     "motor positions file: focus point 18 (CCD 5000, OPTIC 217608) is"
     " outside the safe motor range"),
    (lambda t: "Hello\n", "motor positions file: focus point 3 has no CCD"),
])
def test_engine_refuses_a_motor_positions_file_with_a_reason(tools, tmp_path,
                                                             edit, reason):
    path = tmp_path / "FP00804010.txt"
    path.write_text(edit(MOTOR_POSITIONS_FILE.read_text()))
    r = import_motor_positions(tools, path)
    assert (r.returncode, r.stdout, r.stderr) == \
        (1, "", "ftdev: %s\n" % reason)



OLDEST_NODE_WHOSE_GC_SURVIVES_WASM_MEMORY_GROWTH = 22


def node_whose_gc_survives_wasm_memory_growth():
    for n in (os.environ.get("NODE"), shutil.which("node"), "/usr/bin/node"):
        if not n or not Path(n).exists():
            continue
        r = subprocess.run([n, "-p", "process.versions.node.split('.')[0]"],
                           capture_output=True, text=True)
        if r.returncode != 0:
            continue
        if int(r.stdout) >= OLDEST_NODE_WHOSE_GC_SURVIVES_WASM_MEMORY_GROWTH:
            return n
    return None


NODE = node_whose_gc_survives_wasm_memory_growth()
needs_wasm = pytest.mark.skipif(
    not (WASI_SDK / "bin" / "clang").exists() or NODE is None,
    reason="needs the wasi-sdk (WASI_SDK) and node >= 22 (NODE)")

WASI_IMPORTS_THE_PAGE_STUBS = {"clock_time_get", "fd_close", "fd_seek",
                               "fd_write"}
GPU_IMPORTS = {"reduce_noise", "quantise_jpeg_blocks", "net_buffer",
               "net_write", "net_bind", "net_dispatch", "net_copy",
               "net_submit", "net_read", "net_release", "develop_open",
               "develop_band", "develop_close"}


WasmBuilds = collections.namedtuple(
    "WasmBuilds", "page ftdev page_with_cpu_noise_reduction_for_node")


@pytest.fixture(scope="module")
def wasm(tools):
    make("-C", FTWEB, "wasm", "WASI_SDK=%s" % WASI_SDK)
    return WasmBuilds(FTWEB / "ftweb.wasm", FTWEB / "ftdev.wasm",
                      FTWEB / "ftweb_on_cpu_for_node_without_webgpu.wasm")


def test_page_links_the_gpu_backends_and_never_libfts_cpu_ones():
    r = run_make("-n", "-B", "-C", FTWEB, "WASI_SDK=%s" % WASI_SDK,
                 "ftweb.wasm", "ftweb_on_cpu_for_node_without_webgpu.wasm")
    assert r.returncode == 0, r.stdout + r.stderr
    commands = r.stdout.replace("\\\n", " ").splitlines()
    links = {line.split(" -o ")[1].split()[0]: line.split()
             for line in commands if "-mexec-model=reactor" in line}
    page = links["ftweb.wasm"]
    node = links["ftweb_on_cpu_for_node_without_webgpu.wasm"]
    for backend_on_cpu in ("wasm/ft_nr_cpu.o", "wasm/ft_jpeg_blocks_cpu.o",
                           "wasm/qx_develop_cpu.o"):
        assert backend_on_cpu not in page and backend_on_cpu in node
    assert "wasm/qx_gpu.o" in page and "wasm/qx_gpu.o" not in node
    assert "-Dft_" not in r.stdout


@needs_cc
@needs_wasm
def test_wasm_module_imports_and_exports(wasm):
    js = ("const m=new WebAssembly.Module(require('fs').readFileSync("
          "process.argv[1]));console.log(JSON.stringify([WebAssembly.Module"
          ".imports(m),WebAssembly.Module.exports(m).map(e=>e.name)]))")
    r = subprocess.run([NODE, "-e", js, str(wasm.page)], capture_output=True,
                       text=True)
    assert r.returncode == 0, r.stderr
    imports, exports = json.loads(r.stdout)
    assert {i["module"] for i in imports} == {"wasi_snapshot_preview1",
                                              "qx_gpu"}
    assert {i["name"] for i in imports
            if i["module"] == "wasi_snapshot_preview1"} == \
        WASI_IMPORTS_THE_PAGE_STUBS
    assert {i["name"] for i in imports if i["module"] == "qx_gpu"} == \
        GPU_IMPORTS
    for name in ("ftw_new", "ftw_alloc", "ftw_frame_add", "ftw_frame_split",
                 "ftw_frame_merge", "ftw_frames_set", "ftw_frames_redetect",
                 "ftw_jpeg_begin", "ftw_jpeg_lines", "ftw_jpeg_end",
                 "ftw_jpeg_abort", "ftw_dng_begin", "ftw_dng_lines",
                 "ftw_dng_end", "ftw_dng_abort", "ftw_decode_table",
                 "ftw_dark_offsets", "ftw_version", "ftw_preview_dng",
                 "ftw_preview_load", "ftw_out_release", "ftw_render_begin", "ftw_render_measure",
                 "ftw_render_rows",
                 "ftw_render_end", "ftw_render_abort", "ftw_sha256_begin",
                 "ftw_sha256_update", "ftw_sha256_end", "ftw_holders_load",
                 "ftw_scan_state", "ftw_scan_check", "memory"):
        assert name in exports


@needs_cc
@needs_wasm
def test_wasm_makes_the_native_bytes(
        wasm, tools, synthetic_share_window_scan, tmp_path):
    pv = write_synthetic_preview(tmp_path / "pv")
    wins = three_window_scans(tmp_path / "w", synthetic_share_window_scan)
    pr = str(wins[0].parent / "strip.print")
    wasi = [NODE, "--no-warnings", str(FTWEB / "wasi_run.mjs"),
            str(wasm.ftdev), str(tmp_path)]
    previews = []
    for name, cmd in (("native", [str(tools)]), ("wasm", wasi)):
        path = tmp_path / ("%s.dng" % name)
        r = subprocess.run([*cmd, "--stream", str(pv), "--chunk", "99999",
                            "--preview", str(path)], capture_output=True,
                           text=True)
        assert r.returncode == 0, r.stdout + r.stderr
        previews.append((r.stdout, path.read_bytes()))
    assert previews[0] == previews[1]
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
def test_wasm_and_native_refuse_a_frame_without_a_highlight_alike(
        wasm, tools, synthetic_share_window_scan, tmp_path):
    pv = write_synthetic_preview(tmp_path / "pv", scene_colour=(1, 0, 0.8))
    wins = three_window_scans(tmp_path / "w", synthetic_share_window_scan)
    wasi = [NODE, "--no-warnings", str(FTWEB / "wasi_run.mjs"),
            str(wasm.ftdev), str(tmp_path)]
    said = []
    for name, cmd in (("native", [str(tools)]), ("wasm", wasi)):
        out = tmp_path / name
        out.mkdir()
        r = subprocess.run([*cmd, "--quick", str(pv), "--print",
                            str(wins[0].parent / "strip.print"), "-o",
                            str(out), str(wins[0])], capture_output=True,
                           text=True)
        said.append((r.returncode, r.stderr, list(out.iterdir())))
    assert said[0] == said[1]
    assert said[0][0] == 1, said[0]
    assert "print: no green highlight above the film base" in said[0][1]


@needs_cc
@needs_wasm
def test_wasm_dmax_is_native(wasm, tools, tmp_path):
    lens = tmp_path / "focus.txt"
    lens.write_text(LENS_2P)
    dmax = tmp_path / "dmax.txt"
    dmax.write_text(DMAX_TXT)
    write_preview_calibration_burst(tmp_path / "pv")
    for args in (["--resolutions", *map(str, LISTED_PPIS)],
                 ["--resolutions", "--lens", str(lens), "--dmax", str(dmax),
                  *map(str, LISTED_PPIS)],
                 ["--dmax", str(dmax), "1220"],
                 ["--dmax-measure", str(tmp_path / "pv"), "2026-11-17",
                  str(dmax)]):
        n = subprocess.run([str(tools), *args], capture_output=True,
                           text=True)
        w = subprocess.run([NODE, "--no-warnings",
                            str(FTWEB / "wasi_run.mjs"), str(wasm.ftdev),
                            str(tmp_path), *args], capture_output=True,
                           text=True)
        assert n.returncode == 0 and w.returncode == 0, w.stderr
        assert w.stdout == n.stdout


@needs_cc
@needs_wasm
@pytest.mark.parametrize("px,line_bytes", DMAX_PX_PAST_THE_CCD)
def test_wasm_dmax_refuses_a_px_past_the_ccd_before_reading(
        wasm, tmp_path, px, line_bytes):
    write_calibration_burst_claiming_px(tmp_path / "pv", px, line_bytes)
    w = subprocess.run([NODE, "--no-warnings", str(FTWEB / "wasi_run.mjs"),
                        str(wasm.ftdev), str(tmp_path), "--dmax-measure",
                        str(tmp_path / "pv"), "2026-11-18"],
                       capture_output=True, text=True)
    assert w.returncode == 1, w.stderr
    assert "px, ppi and bin do not fit the .cal" in w.stderr


PAGE_WORKER_OPS_IN_NODE_JS = r'''
(async function inAFunctionSoTheWorkersTopLevelNamesStayItsOwn() {
  const fs = require("fs"), vm = require("vm");
  const [jsPath, wasmPath, pv, win, print, dir] = process.argv.slice(1);
  const bytes = f => new Uint8Array(fs.readFileSync(f));
  const read = f => fs.readFileSync(f, "utf8");
  globalThis.fetch = async () => new Response(fs.readFileSync(wasmPath),
    { headers: { "content-type": "application/wasm" } });
  const waits = new Map();
  let next = 1;
  globalThis.importScripts = () => {};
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
  ''' + LOAD_THE_SCAN_SERVERS_HOLDERS_JS + r'''  const version = await ft("version");
  await ft("printLoad", read(print));
  await ft("streamBegin", bytes(pv + ".raw.cal"), read(pv + ".raw.txt"),
           null, 0, "24x217");
  await ft("streamFeed", bytes(pv + ".raw"));
  await ft("streamEnd");
  const eq = (a, b) => a.length === b.length && a.every((x, i) => x === b[i]);
  const printBeforeDust = (await ft("previewPrint", 1, 200)).rgba;
  const fr = await ft("previewFrame", 1);
  await ft("previewDust", 1, fr.rows);
  const printWithItsOwnRowsBack = (await ft("previewPrint", 1, 200)).rgba;
  const dusted = await ft("previewDusted", 1);
  const rowsWithADarkBand = fr.rows.slice();
  for (let i = 0; i < rowsWithADarkBand.length; i++)
    if (Math.floor(i / 6) % fr.columns < 20) rowsWithADarkBand[i] = 0;
  await ft("previewDust", 1, rowsWithADarkBand);
  const printWithADarkBand = (await ft("previewPrint", 1, 200)).rgba;
  await ft("previewDust", 1, null);
  const printAsScannedAgain = (await ft("previewPrint", 1, 200)).rgba;
  const undusted = await ft("previewDusted", 1);
  const dust = { whole: fr.rows.length === fr.columns * fr.count * 6, dusted, undusted,
                 same: eq(printBeforeDust, printWithItsOwnRowsBack),
                 other: !eq(printBeforeDust, printWithADarkBand),
                 back: eq(printBeforeDust, printAsScannedAgain) };
  const preview = await ft("previewDng", "", "");
  fs.writeFileSync(dir + "/preview.dng", preview);
  await ft("previewLoad", preview);
  const cal = bytes(win + ".cal"), meta = read(win + ".txt");
  const j = await ft("jpegBegin", 1, cal, meta, null, 96);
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
})().then(() => process.stdout.write("", () => process.exit(0)), e => {
  console.error(e.stack || e.message);
  process.exit(1);
});
'''


@needs_cc
@needs_wasm
def test_wasm_worker_ops_are_ftdevs(
        wasm, tools, synthetic_share_window_scan, tmp_path):
    pv = write_synthetic_preview(tmp_path / "pv",
        PREVIEW_FRAMES_START_LENGTH_MM[:3], lines=2480)
    wins = three_window_scans(tmp_path / "w", synthetic_share_window_scan)[:1]
    pr = wins[0].parent / "strip.print"
    out = tmp_path / "worker"
    out.mkdir()
    r = subprocess.run([NODE, "-e", PAGE_WORKER_OPS_IN_NODE_JS,
                        str(ROOT / "quixote" / "www" / "ftweb.js"),
                        str(wasm.page_with_cpu_noise_reduction_for_node),
                        str(pv), str(wins[0]), str(pr),
                        str(out)], capture_output=True, text=True)
    assert r.returncode == 0, r.stderr
    said = json.loads(r.stdout)
    assert said["version"] == "1.0.0-alpha1"
    assert said["dust"] == {"whole": True, "dusted": 1, "undusted": 0,
                            "same": True, "other": True, "back": True}
    stream_preview(tools, pv, tmp_path / "preview.dng")
    assert (out / "preview.dng").read_bytes() == \
        (tmp_path / "preview.dng").read_bytes()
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
                              "bytes": len(b), **dng_columns_and_rows(b)}


VIEWER_RENDER_OPS_IN_NODE_JS = r"""
(async () => {
  const fs = require("fs"), vm = require("vm");
  const [jsPath, wasmPath, raw, job, dir] = process.argv.slice(1);
  const bytes = f => new Uint8Array(fs.readFileSync(f));
  globalThis.fetch = async () => new Response(fs.readFileSync(wasmPath),
    { headers: { "content-type": "application/wasm" } });
  const waits = new Map();
  let next = 1;
  globalThis.importScripts = () => {};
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
  """ + LOAD_THE_SCAN_SERVERS_HOLDERS_JS + r"""  const said = p => p.then(() => "ok", e => e.message);
  const newTheReviewsPrintOnTheMainEngine = () => ft("printNew", "generic-neg");
  await newTheReviewsPrintOnTheMainEngine();
  const b = bytes(raw);
  await ft("sha256Begin");
  for (let at = 0; at < b.length; at += 1 << 20)
    await ft("sha256Update", b.subarray(at, at + (1 << 20)));
  const digest = await ft("sha256End");
  const noneBegun = await said(ft("sha256Update", b.subarray(0, 4)));
  const head = b.subarray(0, Math.min(b.length, 262144));
  const r = await ft("renderBegin", { frame: 2, emulsion: "generic-neg", paper: "",
    cmyd: [3, -2, 0, 1], tone: [0, 0, 0, 0], rotate: 90, job: fs.readFileSync(job, "utf8"),
    thumb: 96 }, head, b.length);
  const parts = [r.jpg];
  let balanceBandsMeasuredBeforeTheJpeg = 0;
  for (let at = r.data; ; at += 64 * r.rowBytes) {
    const x = await ft("renderMeasure", b.subarray(at, at + 64 * r.rowBytes));
    parts.push(x.jpg);
    balanceBandsMeasuredBeforeTheJpeg++;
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
  console.log(JSON.stringify({ digest, noneBegun, text: e.text, bands,
    measured: balanceBandsMeasuredBeforeTheJpeg,
    layout: [r.rows, r.columns, r.data, r.rowBytes],
    after: await said(ft("renderRows", b.subarray(0, 6))),
    review: await ft("printGet", 2),
    bad: await said(ft("renderBegin", { frame: 1, emulsion: "generic-neg",
      paper: "", cmyd: [0, 0, 0, 0], tone: [0, 0, 0, 0], rotate: 0, job: null, thumb: 0 },
      new TextEncoder().encode("not a dng"), b.length)) }));
})().then(() => process.stdout.write("", () => process.exit(0)), e => {
  console.error(e.stack || e.message);
  process.exit(1);
});
"""


@needs_cc
@needs_wasm
def test_wasm_render_and_digest_are_native(
        wasm, tools, synthetic_share_window_scan, tmp_path):
    job, _, dngs, wins = made_scan(
        tools, tmp_path, synthetic_share_window_scan)
    pr = wins[0].parent / "strip.print"
    raw = dngs / "dng_frame02.dng"
    wasi = [NODE, "--no-warnings", str(FTWEB / "wasi_run.mjs"),
            str(wasm.ftdev), str(tmp_path)]
    got = []
    for name, cmd in (("native", [str(tools)]), ("wasm", wasi)):
        out = tmp_path / name
        out.mkdir()
        r = subprocess.run([*cmd, "--render", "--print",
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
    r = subprocess.run([NODE, "-e", VIEWER_RENDER_OPS_IN_NODE_JS,
                        str(ROOT / "quixote" / "www" / "ftweb.js"),
                        str(wasm.page_with_cpu_noise_reduction_for_node),
                        str(raw), str(job),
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


LOST_GPU_IN_NODE_JS = r"""
(async () => {
  const fs = require("fs"), vm = require("vm");
  const [jsPath, wasmPath, raw, job, win, print, pv] = process.argv.slice(1);
  const bytes = f => new Uint8Array(fs.readFileSync(f));
  const read = f => fs.readFileSync(f, "utf8");
  globalThis.fetch = async () => new Response(fs.readFileSync(wasmPath),
    { headers: { "content-type": "application/wasm" } });
  const waits = new Map();
  let next = 1, opened = 0, lossArmed = true, bandsSinceArmed = 0;
  const stillOpen = new Set();
  globalThis.importScripts = () => {};
  const noop = () => 0;
  const BAND_THE_GPU_DIES_ON_AS_A_DRIVER_RESET_DOES = 2;
  const widths = new Map();
  const bandsAtLoss = [];
  const answerZerosSoFramesDevelopedAfterwardsAreWellDefined =
    (memory, develop, rowCount, coefficients, thumbSums) => {
      const [width, thumbWidth] = widths.get(develop);
      const blocks = Math.ceil(width / 8) * Math.ceil(rowCount / 8);
      new Uint8Array(memory.buffer, coefficients, blocks * 3 * 64 * 2).fill(0);
      if (thumbWidth) new Uint8Array(memory.buffer, thumbSums, rowCount * thumbWidth * 3 * 4).fill(0);
    };
  const gpuThatDiesOnABandOfTheFrameItIsDeveloping = {
    open: async () => ({ gpu: {} }),
    networkImports: () => ({ net_buffer: noop, net_write: noop, net_bind: noop,
      net_dispatch: noop, net_copy: noop, net_submit: noop, net_read: noop,
      net_release: noop }),
    quantiseJpegBlocks: async () => 0,
    reduceNoise: async () => 0,
    openDevelop: async (gpu, memory, frame) => {
      const v = new DataView(memory.buffer);
      stillOpen.add(++opened);
      widths.set(opened, [v.getUint32(frame, true), v.getUint32(frame + 8, true)]);
      return opened;
    },
    developBand: async (gpu, memory, develop, rows, rowCount, firstRow, coefficients, thumbSums) => {
      if (lossArmed && ++bandsSinceArmed === BAND_THE_GPU_DIES_ON_AS_A_DRIVER_RESET_DOES) {
        lossArmed = false;
        bandsAtLoss.push(bandsSinceArmed);
        throw Object.assign(new Error("the graphics card stopped responding: try again"),
                            { detail: "device lost: reset" });
      }
      answerZerosSoFramesDevelopedAfterwardsAreWellDefined(
        memory, develop, rowCount, coefficients, thumbSums);
    },
    closeDevelop: (gpu, develop) => stillOpen.delete(develop),
  };
  globalThis.self = {
    QxGpu: gpuThatDiesOnABandOfTheFrameItIsDeveloping,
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
  """ + LOAD_THE_SCAN_SERVERS_HOLDERS_JS + r"""  const said = p => p.then(() => "ok", e => e.message);
  const b = bytes(raw);
  const head = b.subarray(0, Math.min(b.length, 262144));
  const develop = async () => {
    const r = await ft("renderBegin", { frame: 2, emulsion: "generic-neg", paper: "",
      cmyd: [3, -2, 0, 1], tone: [0, 0, 0, 0], rotate: 90, job: fs.readFileSync(job, "utf8"),
      thumb: 96 }, head, b.length);
    for (let at = r.data; ; at += 64 * r.rowBytes)
      if (!(await ft("renderMeasure", b.subarray(at, at + 64 * r.rowBytes))).left) break;
    for (let at = r.data; ; at += 64 * r.rowBytes)
      if (!(await ft("renderRows", b.subarray(at, at + 64 * r.rowBytes))).left) break;
    return ft("renderEnd");
  };
  const lost = await said(develop());
  await ft("renderAbort");
  const end = await develop();
  const renderEnds = Array.from(end.jpg.subarray(end.jpg.length - 2));
  await ft("printLoad", read(print));
  await ft("streamBegin", bytes(pv + ".raw.cal"), read(pv + ".raw.txt"), null, 0, "24x217");
  await ft("streamFeed", bytes(pv + ".raw"));
  await ft("streamEnd");
  const cal = bytes(win + ".cal"), meta = read(win + ".txt");
  const scanFrame = async () => {
    const j = await ft("jpegBegin", 1, cal, meta, null, 96);
    const d = await ft("dngBegin", 1, cal, meta, null, "", "");
    const f = await ft("feed", [d.handle], [j.handle], bytes(win));
    const dngEnd = f.dng[0].err ? null : await ft("dngEnd", d.handle);
    const dngSha256 = dngEnd && require("crypto").createHash("sha256")
      .update(Buffer.concat([d.head, f.dng[0].bytes])).digest("hex");
    return { j, jpegError: f.jpeg[0].err || null, dngSha256, dngBytes: dngEnd && dngEnd.bytes };
  };
  lossArmed = true;
  bandsSinceArmed = 0;
  const frameWhoseDevelopFailsAndDngFinishes = await scanFrame();
  const badBands = bandsSinceArmed;
  await ft("jpegAbort", frameWhoseDevelopFailsAndDngFinishes.j.handle);
  const nextFrameThatDevelops = await scanFrame();
  const goodEnd = await ft("jpegEnd", nextFrameThatDevelops.j.handle);
  console.log(JSON.stringify({ lost, renderEnds, opened, bandsAtLoss, badBands,
    stillOpen: stillOpen.size,
    jpegError: frameWhoseDevelopFailsAndDngFinishes.jpegError,
    dng: frameWhoseDevelopFailsAndDngFinishes.dngSha256,
    dngBytes: frameWhoseDevelopFailsAndDngFinishes.dngBytes,
    nextError: nextFrameThatDevelops.jpegError, nextDng: nextFrameThatDevelops.dngSha256,
    scanEnds: Array.from(goodEnd.jpg.subarray(goodEnd.jpg.length - 2)) }));
})().then(() => process.stdout.write("", () => process.exit(0)), e => {
  console.error(e.stack || e.message);
  process.exit(1);
});
"""


THE_PAGES_WORD_FOR_THE_GPU = "graphics card"
THE_BAND_THE_GPU_IS_LOST_ON_AFTER_ONE_DEVELOPED = 2


@needs_cc
@needs_wasm
def test_a_lost_gpu_fails_the_develop_and_the_next_frame_still_develops(
        wasm, tools, synthetic_share_window_scan, tmp_path):
    job, _, dngs, wins = made_scan(
        tools, tmp_path, synthetic_share_window_scan)
    assert dng_columns_and_rows((dngs / "dng_frame02.dng").read_bytes())["rows"] > 256
    r = subprocess.run([NODE, "--no-warnings", "-e", LOST_GPU_IN_NODE_JS,
                        str(ROOT / "quixote" / "www" / "ftweb.js"),
                        str(wasm.page), str(dngs / "dng_frame02.dng"),
                        str(job), str(wins[0]),
                        str(wins[0].parent / "strip.print"), str(tmp_path / "pv" / "strip")],
                       capture_output=True, text=True)
    assert r.returncode == 0, r.stderr
    said = json.loads(r.stdout)
    assert THE_PAGES_WORD_FOR_THE_GPU in said["lost"], said
    assert said["renderEnds"] == [0xFF, 0xD9]
    assert said["bandsAtLoss"] == [
        THE_BAND_THE_GPU_IS_LOST_ON_AFTER_ONE_DEVELOPED] * 2, said
    assert said["badBands"] == THE_BAND_THE_GPU_IS_LOST_ON_AFTER_ONE_DEVELOPED
    assert THE_PAGES_WORD_FOR_THE_GPU in said["jpegError"], said
    want = (dngs / "dng_frame01.dng").read_bytes()
    assert said["dngBytes"] == len(want)
    assert said["dng"] == said["nextDng"] == hashlib.sha256(want).hexdigest()
    assert said["nextError"] is None and said["scanEnds"] == [0xFF, 0xD9]
    assert said["opened"] == 4 and said["stillOpen"] == 0


A_PAGE_WORKER_ON_A_GPU_THAT_CAN_BE_LOST_JS = r"""
const fs = require("fs"), vm = require("vm"), path = require("path");
const [www, wasmPath] = process.argv.slice(1, 3);
const pageWorkerOnAGpuThatCanBeLost = () => {
  const limits = { maxStorageBufferBindingSize: 1 << 30, maxBufferSize: 1 << 30 };
  const devices = [];
  let adapterRequests = 0, adaptersToRefuse = 0, softwareAdaptersToOffer = 0, readbacksUntilTheLoss = 0;
  let readbacksUntilOneFailsBeforeTheLostEvent = 0, devicesWhosePipelinesThrow = 0;
  const requiredLimitsAsked = [];
  const lossHandlersOf = new Map();
  const lose = device => {
    device.isLost = true;
    lossHandlersOf.get(device).forEach(f => f({ reason: "unknown", message: "the driver reset" }));
  };
  class FakeBuffer {
    constructor(device, d) {
      this.device = device;
      this.data = new Uint8Array(d.size);
      device.buffersMade++;
    }
    async mapAsync() {
      if (readbacksUntilTheLoss > 0 && --readbacksUntilTheLoss === 0) lose(this.device);
      if (readbacksUntilOneFailsBeforeTheLostEvent > 0 && --readbacksUntilOneFailsBeforeTheLostEvent === 0)
        this.device.isLost = true;
      if (this.device.isLost) throw new Error("the device is lost");
    }
    getMappedRange(at, n) { return this.data.buffer.slice(at, at + n); }
    unmap() {}
    destroy() {}
  }
  const pipeline = { getBindGroupLayout: () => ({}) };
  const makeDevice = asked => {
    requiredLimitsAsked.push(asked.requiredLimits);
    const handlers = [];
    const pipelinesThrow = devicesWhosePipelinesThrow > 0 && devicesWhosePipelinesThrow-- > 0;
    const device = {
      isLost: false, isDestroyed: false, buffersMade: 0, bytesWritten: 0, limits,
      lost: { then: f => handlers.push(f) },
      createBuffer: d => new FakeBuffer(device, d),
      createShaderModule: d => ({ code: d.code, getCompilationInfo: async () => ({ messages: [] }) }),
      createComputePipelineAsync: async () => pipeline,
      createComputePipeline: () => {
        if (pipelinesThrow) throw new Error("the driver refused a pipeline");
        return pipeline;
      },
      createBindGroup: d => {
        if (!d.entries.every(e => e.resource.buffer instanceof FakeBuffer && e.resource.buffer.device === device))
          throw new Error("a bind group of buffers that are not this device's");
        return {};
      },
      createCommandEncoder: () => ({
        beginComputePass: () => ({ setPipeline() {}, setBindGroup() {}, dispatchWorkgroups() {}, end() {} }),
        copyBufferToBuffer() {},
        finish: () => ({}),
      }),
      queue: { writeBuffer(buffer) { buffer.device.bytesWritten++; }, submit() {} },
      pushErrorScope() {},
      popErrorScope: async () => null,
      destroy() { device.isDestroyed = true; },
    };
    lossHandlersOf.set(device, handlers);
    devices.push(device);
    return device;
  };
  Object.defineProperty(globalThis, "navigator", { configurable: true, value: { gpu: {
    requestAdapter: async () => {
      adapterRequests++;
      if (adaptersToRefuse > 0) {
        adaptersToRefuse--;
        return null;
      }
      if (softwareAdaptersToOffer > 0) {
        softwareAdaptersToOffer--;
        return { info: { vendor: "google", architecture: "swiftshader", isFallbackAdapter: true },
                 limits, requestDevice: async asked => makeDevice(asked) };
      }
      return { info: { vendor: "nvidia", architecture: "ampere", description: "a fake GPU" },
               limits, requestDevice: async asked => makeDevice(asked) };
    } } } });
  Object.assign(globalThis, { GPUBuffer: FakeBuffer, GPUMapMode: { READ: 1, WRITE: 2 },
    GPUBufferUsage: { MAP_READ: 1, MAP_WRITE: 2, COPY_SRC: 4, COPY_DST: 8, UNIFORM: 64, STORAGE: 128 } });
  const waits = new Map();
  let next = 1;
  globalThis.importScripts = name => vm.runInThisContext(fs.readFileSync(path.join(www, name), "utf8"));
  globalThis.fetch = async url => new Response(fs.readFileSync(url === "ftweb.wasm" ? wasmPath : path.join(www, url)),
    { headers: { "content-type": url === "ftweb.wasm" ? "application/wasm" : "application/octet-stream" } });
  globalThis.self = globalThis;
  globalThis.postMessage = m => {
    const [done, refused] = waits.get(m.id);
    waits.delete(m.id);
    if (m.err) refused(new Error(m.err));
    else done(m.r);
  };
  vm.runInThisContext(fs.readFileSync(path.join(www, "ftweb.js"), "utf8"));
  globalThis.ft = (op, ...a) => new Promise((done, refused) => {
    const id = next++;
    waits.set(id, [done, refused]);
    self.onmessage({ data: { id, op, a } });
  });
  """ + LOAD_THE_SCAN_SERVERS_HOLDERS_JS + r"""  return { devices, lose, lossHandlersOf,
           adapterRequests: () => adapterRequests,
           refuseAdapters: n => { adaptersToRefuse = n; },
           offerSoftwareAdapters: n => { softwareAdaptersToOffer = n; },
           failReadbackBeforeTheLostEvent: n => { readbacksUntilOneFailsBeforeTheLostEvent = n; },
           throwFromThePipelinesOfDevices: n => { devicesWhosePipelinesThrow = n; },
           requiredLimitsAsked, limits,
           loseOnReadback: n => { readbacksUntilTheLoss = n; } };
};
"""

REOPENED_GPU_IN_NODE_JS = A_PAGE_WORKER_ON_A_GPU_THAT_CAN_BE_LOST_JS + r"""
(async () => {
  const [raw, job, failedFramesInARow] = process.argv.slice(3);
  const gpu = pageWorkerOnAGpuThatCanBeLost(), { devices, lossHandlersOf, loseOnReadback } = gpu;
  const b = new Uint8Array(fs.readFileSync(raw));
  const head = b.subarray(0, Math.min(b.length, 262144));
  const developOnce = async () => {
    const r = await ft("renderBegin", { frame: 2, emulsion: "generic-neg", paper: "",
      cmyd: [3, -2, 0, 1], tone: [0, 0, 0, 0], rotate: 90, job: fs.readFileSync(job, "utf8"),
      thumb: 96 }, head, b.length);
    for (let at = r.data; ; at += 64 * r.rowBytes)
      if (!(await ft("renderMeasure", b.subarray(at, at + 64 * r.rowBytes))).left) break;
    for (let at = r.data; ; at += 64 * r.rowBytes)
      if (!(await ft("renderRows", b.subarray(at, at + 64 * r.rowBytes))).left) break;
    return ft("renderEnd");
  };
  const sha = bytes => require("crypto").createHash("sha256").update(bytes).digest("hex");
  const develop = () => developOnce().then(end => ({ jpg: sha(end.jpg) }),
    async e => {
      await ft("renderAbort");
      return { error: e.message };
    });
  const stackPointer = () => vm.runInThisContext("X").__stack_pointer.value;
  const said = {};
  said.first = await develop();
  said.devicesAfterTheFirst = devices.length;
  loseOnReadback(2);
  said.lost = await develop();
  const buffersOnTheLostDevice = devices[0].buffersMade;
  said.afterTheLoss = await develop();
  said.devicesAfterTheLoss = devices.length;
  said.buffersMadeOnTheLostDeviceAfterItWasLost = devices[0].buffersMade - buffersOnTheLostDevice;
  said.buffersMadeOnTheReopenedDevice = devices[1].buffersMade;
  lossHandlersOf.get(devices[0]).forEach(f => f({ reason: "unknown", message: "late" }));
  said.afterALateLossOfTheOldDevice = await develop();
  said.devicesAfterALateLoss = devices.length;
  loseOnReadback(2);
  said.lostAgain = await develop();
  gpu.refuseAdapters(1);
  const adapterRequestsBeforeTheRefusal = gpu.adapterRequests();
  said.reopeningRefused = await develop();
  said.adapterRequestsOnTheRefusal = gpu.adapterRequests() - adapterRequestsBeforeTheRefusal;
  said.afterTheRefusal = await develop();
  said.adapterRequestsAfterTheRefusal = gpu.adapterRequests() - adapterRequestsBeforeTheRefusal;
  said.devicesAfterTheRefusal = devices.length;
  loseOnReadback(2);
  said.lostOnceMore = await develop();
  gpu.offerSoftwareAdapters(1);
  said.reopenedOnSoftware = await develop();
  said.afterTheSoftwareAdapter = await develop();
  said.devicesAfterTheSoftwareAdapter = devices.length;
  said.buffersMadeOnTheSoftwareAdapter = devices[3].buffersMade;
  gpu.failReadbackBeforeTheLostEvent(2);
  said.readbackFailedBeforeTheLostEvent = await develop();
  said.afterTheReadbackFailure = await develop();
  said.theDeviceWhoseReadbackFailedIsDestroyed = devices[4].isDestroyed;
  said.devicesAfterTheReadbackFailure = devices.length;
  const stackPointerBeforeTheFailures = stackPointer();
  const failures = new Map();
  for (let frame = 0; frame < Number(failedFramesInARow); frame++) {
    loseOnReadback(1);
    const failed = await develop();
    failures.set(failed.error, (failures.get(failed.error) || 0) + 1);
  }
  said.failures = Object.fromEntries(failures);
  said.stackPointerMovedBy = stackPointerBeforeTheFailures - stackPointer();
  said.afterTheFailures = await develop();
  said.devicesAfterTheFailures = devices.length;
  said.requiredLimitsAsked = [...new Set(gpu.requiredLimitsAsked.map(l => JSON.stringify(l)))];
  said.adapterLimits = gpu.limits;
  console.log(JSON.stringify(said));
})().then(() => process.stdout.write("", () => process.exit(0)), e => {
  console.error(e.stack || e.message);
  process.exit(1);
});
"""

GPU_STOPPED_TEXT = "the graphics card stopped responding: try again"
LOST_FRAMES_IN_A_ROW = 8


def develop_through_a_gpu_that_is_lost_and_reopened(
        wasm, tools, scan, tmp_path):
    job, _, dngs, _ = made_scan(tools, tmp_path, scan)
    r = subprocess.run([NODE, "--no-warnings", "-e", REOPENED_GPU_IN_NODE_JS,
                        str(ROOT / "quixote" / "www"), str(wasm.page),
                        str(dngs / "dng_frame02.dng"), str(job),
                        str(LOST_FRAMES_IN_A_ROW)],
                       capture_output=True, text=True)
    assert r.returncode == 0, r.stderr
    return json.loads(r.stdout)


@pytest.fixture(scope="module")
def reopened(wasm, tools, synthetic_share_window_scan, tmp_path_factory):
    return develop_through_a_gpu_that_is_lost_and_reopened(
        wasm, tools, synthetic_share_window_scan, tmp_path_factory.mktemp("reopened"))


@needs_cc
@needs_wasm
def test_after_a_lost_gpu_the_next_frame_develops_on_a_new_device(reopened):
    said = reopened
    assert "jpg" in said["first"] and said["devicesAfterTheFirst"] == 1
    assert said["lost"] == {"error": GPU_STOPPED_TEXT}
    assert said["afterTheLoss"] == said["first"]
    assert said["devicesAfterTheLoss"] == 2
    assert said["buffersMadeOnTheLostDeviceAfterItWasLost"] == 0
    assert said["buffersMadeOnTheReopenedDevice"] > 0


@needs_cc
@needs_wasm
def test_a_late_loss_of_the_old_device_leaves_the_reopened_one_in_use(reopened):
    assert reopened["afterALateLossOfTheOldDevice"] == reopened["first"]
    assert reopened["devicesAfterALateLoss"] == 2


@needs_cc
@needs_wasm
def test_a_refused_reopening_fails_that_frame_and_the_next_tries_again(reopened):
    said = reopened
    assert said["lostAgain"] == {"error": GPU_STOPPED_TEXT}
    assert said["reopeningRefused"] == {"error": GPU_STOPPED_TEXT}
    assert said["adapterRequestsOnTheRefusal"] == 1
    assert said["afterTheRefusal"] == said["first"]
    assert said["adapterRequestsAfterTheRefusal"] == 2
    assert said["devicesAfterTheRefusal"] == 3


@needs_cc
@needs_wasm
def test_a_gpu_reopened_on_a_software_adapter_fails_that_frame(reopened):
    said = reopened
    assert said["lostOnceMore"] == {"error": GPU_STOPPED_TEXT}
    assert said["reopenedOnSoftware"] == {"error": GPU_STOPPED_TEXT}
    assert said["buffersMadeOnTheSoftwareAdapter"] == 0
    assert said["afterTheSoftwareAdapter"] == said["first"]
    assert said["devicesAfterTheSoftwareAdapter"] == 5


@needs_cc
@needs_wasm
def test_a_readback_that_fails_before_the_lost_event_fails_only_that_frame(reopened):
    said = reopened
    assert said["readbackFailedBeforeTheLostEvent"] == {"error": GPU_STOPPED_TEXT}
    assert said["afterTheReadbackFailure"] == said["first"]
    assert said["theDeviceWhoseReadbackFailedIsDestroyed"] is True
    assert said["devicesAfterTheReadbackFailure"] == 6


@needs_cc
@needs_wasm
def test_every_reopening_asks_for_the_limits_the_first_open_asked_for(reopened):
    assert [json.loads(limits) for limits in reopened["requiredLimitsAsked"]] == \
        [reopened["adapterLimits"]]


@needs_cc
@needs_wasm
def test_lost_frames_in_a_row_leave_the_stack_where_it_was(reopened):
    said = reopened
    frames = LOST_FRAMES_IN_A_ROW
    assert said["failures"] == {GPU_STOPPED_TEXT: frames}
    assert said["stackPointerMovedBy"] == 0
    assert said["afterTheFailures"] == said["first"]
    assert said["devicesAfterTheFailures"] == 6 + frames


DUST_ON_A_REOPENED_GPU_IN_NODE_JS = A_PAGE_WORKER_ON_A_GPU_THAT_CAN_BE_LOST_JS + r"""
(async () => {
  const { devices, lose } = pageWorkerOnAGpuThatCanBeLost();
  globalThis.logSay = () => {};
  globalThis.engineCallIsAbout = (scanId, answer) => answer;
  vm.runInThisContext(fs.readFileSync(path.join(www, "dust.js"), "utf8"));
  const dustCleaner = vm.runInThisContext("dustCleaner");
  const sha = bytes => require("crypto").createHash("sha256").update(bytes).digest("hex");
  const [columns, rows, ppi] = [65, 65, 525];
  const clean = async () => {
    const cleaner = await dustCleaner(columns, rows, ppi);
    try {
      const cleaned = await cleaner.pushCopyOf(new Uint8Array(columns * rows * 6).fill(7));
      await cleaner.end();
      return sha(cleaned);
    } finally {
      await cleaner.free();
    }
  };
  const said = {};
  said.first = await clean();
  said.bytesWrittenToTheFirstDevice = devices[0].bytesWritten;
  const cleanerInFlightAtTheLoss = await dustCleaner(columns, rows, ppi);
  lose(devices[0]);
  said.afterTheLoss = await clean().catch(e => e.message);
  said.inFlightAtTheLoss = await cleanerInFlightAtTheLoss.pushCopyOf(new Uint8Array(columns * rows * 6))
    .then(() => "cleaned", e => e.message);
  await cleanerInFlightAtTheLoss.free();
  said.afterTheInFlightFailure = await clean().catch(e => e.message);
  said.devices = devices.length;
  said.bytesWrittenToTheReopenedDevice = devices.length > 1 ? devices[1].bytesWritten : 0;
  console.log(JSON.stringify(said));
})().then(() => process.stdout.write("", () => process.exit(0)), e => {
  console.error(e.stack || e.message);
  process.exit(1);
});
"""


NOISE_AND_JPEG_ON_A_REOPENED_GPU_IN_NODE_JS = A_PAGE_WORKER_ON_A_GPU_THAT_CAN_BE_LOST_JS + r"""
(async () => {
  const { devices, lose, throwFromThePipelinesOfDevices } = pageWorkerOnAGpuThatCanBeLost();
  await ft("gpuState");
  const gpu = vm.runInThisContext("gpuOpened").gpu;
  const memory = { buffer: new ArrayBuffer(1 << 20) };
  const [width, height, noiseAt, rgbAt, tablesAt, coefficientsAt] = [64, 64, 0, 4096, 65536, 131072];
  const reduceNoise = () => QxGpu.reduceNoise(gpu, memory, rgbAt, width, height, noiseAt, 0)
    .then(() => "reduced", e => e.message);
  const quantise = () => QxGpu.quantiseJpegBlocks(gpu, memory, rgbAt, width, height / 8, tablesAt, coefficientsAt)
    .then(() => "quantised", e => e.message);
  const said = {};
  lose(devices[0]);
  said.noiseAfterTheLoss = await reduceNoise();
  said.devicesAfterTheNoise = devices.length;
  said.buffersMadeForTheNoiseOnTheReopenedDevice = devices[1].buffersMade;
  lose(devices[1]);
  said.jpegAfterTheLoss = await quantise();
  said.devicesAfterTheJpeg = devices.length;
  said.buffersMadeForTheJpegOnTheReopenedDevice = devices[2].buffersMade;
  lose(devices[2]);
  throwFromThePipelinesOfDevices(1);
  said.jpegWhenTheReopenedPipelinesThrow = await quantise();
  said.theDeviceWhosePipelinesThrewIsDestroyed = devices[3].isDestroyed;
  said.jpegAfterThat = await quantise();
  said.devices = devices.length;
  console.log(JSON.stringify(said));
})().then(() => process.stdout.write("", () => process.exit(0)), e => {
  console.error(e.stack || e.message);
  process.exit(1);
});
"""


@needs_cc
@needs_wasm
def test_noise_reduction_and_the_jpeg_blocks_reopen_a_lost_gpu(wasm):
    r = subprocess.run([NODE, "--no-warnings", "-e", NOISE_AND_JPEG_ON_A_REOPENED_GPU_IN_NODE_JS,
                        str(ROOT / "quixote" / "www"), str(wasm.page)],
                       capture_output=True, text=True)
    assert r.returncode == 0, r.stderr
    said = json.loads(r.stdout)
    assert said["noiseAfterTheLoss"] == "reduced"
    assert said["devicesAfterTheNoise"] == 2
    assert said["buffersMadeForTheNoiseOnTheReopenedDevice"] > 0
    assert said["jpegAfterTheLoss"] == "quantised"
    assert said["devicesAfterTheJpeg"] == 3
    assert said["buffersMadeForTheJpegOnTheReopenedDevice"] > 0
    assert said["jpegWhenTheReopenedPipelinesThrow"] == GPU_STOPPED_TEXT
    assert said["theDeviceWhosePipelinesThrewIsDestroyed"] is True
    assert said["jpegAfterThat"] == "quantised"
    assert said["devices"] == 5


@needs_cc
@needs_wasm
def test_dust_removal_loads_its_network_again_on_a_reopened_gpu(wasm):
    make("-C", FTWEB, "../www/dust_wgsl.js")
    r = subprocess.run([NODE, "--no-warnings", "-e", DUST_ON_A_REOPENED_GPU_IN_NODE_JS,
                        str(ROOT / "quixote" / "www"), str(wasm.page)],
                       capture_output=True, text=True)
    assert r.returncode == 0, r.stderr
    said = json.loads(r.stdout)
    assert said["afterTheLoss"] == said["first"]
    assert said["inFlightAtTheLoss"] == GPU_STOPPED_TEXT
    assert said["afterTheInFlightFailure"] == said["first"]
    assert said["devices"] == 2
    assert said["bytesWrittenToTheReopenedDevice"] >= \
        said["bytesWrittenToTheFirstDevice"] > 0


PREVIEW_JOB = ROOT / "tests" / "fixtures" / "ftwebd" / "preview.job"
PX_4MP, PX_6MP, SKIPPED = 2450, 3000, 0
REVIEW_SIZES_BY_FRAME = (PX_4MP, PX_4MP, PX_6MP, SKIPPED, PX_4MP, SKIPPED)
SCAN_KEYS_FRAMES_1_2 = (
    "film=negative\nholder=24x217\ntarget_px=2450\n"
    "every_frame_at_strip_ppi=0\n"
    "scan_frame=1 full 4.000 36.000 1.600 24.400\n"
    "scan_frame=2 full 42.000 36.000 1.600 24.400\n")
FT_CROP_REACH_ROUNDING_INSET_MM = 0.01
HOLDER_24X217_ACROSS_MM = 32.0
SHARE_MARGIN_MM = 2.0
FRAME1_START_MM, FRAME_LENGTH_MM = 4.0, 36.0
FRAME1_MIDDLE_MM = FRAME1_START_MM + FRAME_LENGTH_MM / 2
FOCUS_CROP_BAND_MM = 1.0


def half_dof95_down_to_50(ppi, b=1):
    return int(dof95(ppi, b) / 2) // 50 * 50


def cli_out(tools, *args):
    r = subprocess.run([str(tools), *map(str, args)], capture_output=True,
                       text=True)
    assert r.returncode == 0, r.stdout + r.stderr
    return r.stdout


def cli_tasks(tools, tmp_path, strip="webtest", fmap=None,
              holder="24x217", probing_frames=(), strip_focus_text=None,
              option="--tasks"):
    m = "-"
    if fmap is not None:
        m = map_file(tmp_path, fmap)
    f = "-"
    if strip_focus_text is not None:
        f = tmp_path / "strip.focus"
        f.write_text(strip_focus_text)
    sizes = ["%g%s" % (px, ":1" if i + 1 in probing_frames else "")
             for i, px in enumerate(REVIEW_SIZES_BY_FRAME)]
    return json.loads(cli_out(tools, option, PREVIEW_JOB, strip, "-", m,
                              holder, f, *sizes))


@needs_cc
def test_engine_tasks_are_the_queue_bodies(tools, tmp_path):
    got = cli_tasks(tools, tmp_path, probing_frames=(1, 2))
    assert [t["name"] for t in got] == \
        ["w01_h7c400a0d", "w02_ha240c957", "w03_hda0e3130", "w05_h42b00719"]
    um = 1000
    assert (round(FT_CROP_REACH_ROUNDING_INSET_MM * um),
            round((HOLDER_24X217_ACROSS_MM - 2 * FT_CROP_REACH_ROUNDING_INSET_MM) * um),
            round((FRAME1_START_MM - SHARE_MARGIN_MM) * um),
            round((FRAME_LENGTH_MM + 2 * SHARE_MARGIN_MM) * um)) == \
        (10, 31980, 2000, 40000)
    assert half_dof95_down_to_50(1729) == 2150
    assert round((FRAME1_MIDDLE_MM - FOCUS_CROP_BAND_MM / 2) * um) == 21500
    assert got[0]["task"] == {
        "strip": "webtest", "kind": "scan", "name": "w01_h7c400a0d",
        "window": {"x": 10, "y": 2000, "w": 31980, "h": 40000, "ppi": 1729,
                   "bin": 1},
        "focus": {"sweep": [-2150, 2150],
                  "crop": {"x": 1600, "y": 21500, "w": 24400, "h": 1000}},
        "frames": [1], "then": "wait", "holder": "24x217"}
    assert list(got[0]["task"]) == ["strip", "kind", "name", "window",
                                    "focus", "frames", "then", "holder"]
    assert (got[0]["step"], got[0]["n"], got[0]["source"], got[0]["scan"],
            got[0]["frame"], got[0]["band"]) == \
        (2150, 2, "probe", 0, 1, 22.0)
    assert (got[0]["base_source"], got[0]["width"], got[0]["reference"],
            got[0]["lean"]) == (3, 0.0, 0.0, 1)
    assert got[0]["keys"] == SCAN_KEYS_FRAMES_1_2.split("scan_frame=2")[0]
    assert got[1]["task"]["window"]["y"] == 40000
    assert got[1]["task"]["frames"] == [2]
    assert got[2]["task"]["window"]["ppi"] == 2117
    assert half_dof95_down_to_50(2117) == 1550
    assert (got[2]["step"], got[2]["n"], got[2]["source"]) == \
        (1550, 0, "offset")
    assert got[2]["task"]["focus"] == {"offset": 0}
    assert cli_tasks(tools, tmp_path, probing_frames=(1, 2)) == got


@needs_cc
def test_engine_single_pass_tasks_say_so_and_read_the_focus_three_times(
        tools, tmp_path):
    as_ever = cli_tasks(tools, tmp_path, probing_frames=(1, 2))
    got = cli_tasks(tools, tmp_path, probing_frames=(1, 2),
                    option="--single-pass-tasks")
    assert all(t["task"]["single_pass"] is True for t in got)
    assert not any("single_pass" in t["task"] for t in as_ever)
    step = half_dof95_down_to_50(1729)
    assert [t["task"]["focus"].get("sweep") for t in got] == \
        [[step, 0, -step]] * 2 + [None] * 2
    assert [t["task"]["window"] for t in got] == \
        [t["task"]["window"] for t in as_ever]


@needs_cc
def test_engine_only_single_pass_tasks_follow_the_measured_film_shift(
        tools, tmp_path):
    def starts(option, strip_focus_text=None):
        return [t["task"]["window"]["y"] for t in cli_tasks(
            tools, tmp_path, probing_frames=(1, 2), option=option,
            strip_focus_text=strip_focus_text)]
    shifted = "film_shift_mm = 0.500\n"
    assert starts("--tasks", shifted) == starts("--tasks")
    assert starts("--single-pass-tasks", shifted) == \
        [y + 500 for y in starts("--single-pass-tasks")]


@needs_cc
def test_engine_the_measured_film_shift_renames_no_single_pass_task(
        tools, tmp_path):
    def tasks(strip_focus_text=None):
        return cli_tasks(tools, tmp_path, option="--single-pass-tasks",
                         strip_focus_text=strip_focus_text)
    planned, shifted = tasks(), tasks("film_shift_mm = 0.500\n")
    assert [t["name"] for t in shifted] == [t["name"] for t in planned]
    assert [t["task"]["name"] for t in shifted] == \
        [t["name"] for t in planned]
    assert [t["keys"] for t in shifted] != [t["keys"] for t in planned]


def scan_frame_places(keys):
    return [[float(x) for x in line.split()[2:]]
            for line in keys.splitlines() if line.startswith("scan_frame=")]


def header_of_the_scan(task, calibration):
    window = task["task"]["window"]

    def lines(um):
        return round(um * window["ppi"] / 25400)
    return "ppi=%d\ny=%d\nlines=%d\n%s\n" % (
        window["ppi"], lines(window["y"]), lines(window["h"]), calibration)


@needs_cc
@pytest.mark.parametrize("calibration", ("cal_task=3", "cal_from=1"))
@pytest.mark.parametrize("shift_mm", (0, 0.5, -1.25))
def test_engine_scan_keys_follow_the_film_shift_the_scan_was_made_with(
        tools, tmp_path, shift_mm, calibration):
    for task in cli_tasks(tools, tmp_path, option="--single-pass-tasks",
                          strip_focus_text="film_shift_mm = %.3f\n" % shift_mm):
        keys = cli_out(tools, "--keys-of-scan",
                       header_of_the_scan(task, calibration),
                       PREVIEW_JOB, 2450, *task["task"]["frames"])
        got, want = (scan_frame_places(k) for k in (keys, task["keys"]))
        assert len(got) == len(want) > 0
        for frame_got, frame_want in zip(got, want):
            assert frame_got == pytest.approx(frame_want, abs=0.02)


@needs_cc
def test_engine_scan_keys_of_a_scan_without_a_shift_are_the_plans(tools):
    another_place = "ppi=1729\ny=1000\nlines=2700\n"
    assert cli_out(tools, "--keys-of-scan", another_place, PREVIEW_JOB, 2450,
                   1, 2) == SCAN_KEYS_FRAMES_1_2


@needs_cc
def test_engine_crop_band_at_high_ppi_is_the_grain_score_lines(tools):
    grain_score_lines, colour_rows_at_bin_1, one_line_each_side = 64, 12, 2
    band_lines = grain_score_lines + colour_rows_at_bin_1 + one_line_each_side
    hi = json.loads(cli_out(tools, "--tasks", PREVIEW_JOB, "webtest", "-",
                            "-", "24x217", "-", "8900:1", 0, 0, 0, 0, 0))[0]
    assert hi["task"]["window"]["ppi"] == 6280
    h = band_lines * 25.4 / 6280
    assert hi["task"]["focus"]["crop"]["h"] == round(h * 1000)
    assert hi["task"]["focus"]["crop"]["y"] == \
        round((FRAME1_MIDDLE_MM - h / 2) * 1000)


@needs_cc
def test_engine_tasks_without_a_probe_never_crop_and_scan_frames_together(
        tools, tmp_path):
    off = cli_tasks(tools, tmp_path)
    assert [t["name"] for t in off][0] == "w01.02_h7c3c0632"
    assert [(t["source"], t["n"], t["scan"]) for t in off] == \
        [("offset", 0, 0)] * 3
    assert [t["task"]["focus"] for t in off] == [{"offset": 0}] * 3


@needs_cc
def test_engine_scan_keys_by_frames(tools):
    assert cli_out(tools, "--keys", PREVIEW_JOB, 2450, 1, 2) == \
        SCAN_KEYS_FRAMES_1_2


def probe(tools, ppi, b, centre, width, reference, points, lean=1):
    return json.loads(cli_out(tools, "--probe", ppi, b, centre, width,
                              reference, lean,
                              *("%d=%s" % p for p in points)).splitlines()[-1])


def log_parabola_top_score_k(points):
    (x0, y0), (x1, y1), (x2, y2) = [(x, math.log(float(y))) for x, y in points]
    d1, d2 = (y1 - y0) / (x1 - x0), (y2 - y1) / (x2 - x1)
    q = (d2 - d1) / (x2 - x0)
    p = (x0 + x1) / 2 - d1 / (2 * q)
    return p, math.exp(y0 + d1 * (p - x0) + q * (p - x0) * (p - x1)), -q


def curve_k_at_1729():
    return math.log(1 / 0.95) / (dof95(1729, 1) / 2) ** 2


def pair_peak_at_1729(low, high):
    return math.log(high / low) / (4 * curve_k_at_1729() * 2150)


@needs_cc
def test_engine_probe_never_stops_on_two_crops(tools):
    for width in (0, 1):
        for high in ("0.26", "0.27"):
            r = probe(tools, 1729, 1, centre=0, width=width, reference=0,
                      points=[(-2150, "0.25"), (2150, high)])
            assert "next" in r and "peak" not in r, (width, high)
    r = probe(tools, 1729, 1, centre=0, width=0, reference=0,
              points=[(-2150, "0.25"), (2150, "0.27")])
    assert r["next"] == 4300


@needs_cc
def test_engine_probe_bracketed_takes_the_free_log_parabola(tools):
    pts = [(-2150, "0.20"), (0, "0.30"), (2150, "0.25")]
    top, score, kk = log_parabola_top_score_k(pts)
    r = probe(tools, 1729, 1, centre=0, width=0, reference=0, points=pts)
    assert r["peak"] == pytest.approx(top, abs=0.1)
    assert r["top"] == pytest.approx(score, abs=1e-6)
    assert r["width"] == pytest.approx(kk / curve_k_at_1729(), abs=1e-3)
    assert r["k"] == pytest.approx(kk, rel=1e-6)
    assert r["crops"] == 3


@needs_cc
def test_engine_probe_rising_toward_the_reach_is_an_edge(tools):
    r = probe(tools, 1729, 1, centre=3000, width=0, reference=0,
               points=[(850, "0.2"), (5150, "0.4")])
    assert r == {"none": "unable to determine focus, the sharpest place is "
                         "out of reach.", "edge": 1, "step": 2150}


@needs_cc
def test_engine_probe_flat_under_3_percent_over_2_dof95_is_no_texture(
        tools):
    r = probe(tools, 1729, 1, centre=0, width=0, reference=0,
               points=[(-4400, "0.300"), (0, "0.301"), (4400, "0.302")])
    assert (r["none"], r["edge"]) == \
        ("unable to determine focus, no suitable texture found.", 0)


@needs_cc
def test_engine_probe_one_crop_at_99_percent_of_the_reference_is_done(
        tools):
    r = probe(tools, 1729, 1, centre=-620, width=1, reference=0.30,
               points=[(-620, "0.299")])
    assert (r["peak"], r["crops"]) == (-620, 1)


@needs_cc
def test_engine_probe_short_of_the_reference_steps_to_the_lean_side(tools):
    r = probe(tools, 1729, 1, centre=-620, width=1, reference=0.30,
               points=[(-620, "0.27")], lean=-1)
    d = math.sqrt(math.log(0.30 / 0.27) / curve_k_at_1729())
    assert r["next"] == -620 - round(d)


def write_focus_crop(d, name, rows):
    import numpy as np
    px = 16
    raw = np.repeat(np.asarray(rows, "<u2")[:, :, None], 3, axis=2)
    assert raw.shape[1] == px
    (d / name).write_bytes(raw.astype("<u2").tobytes())
    fake_scanner_dark, fake_scanner_white = 300, 5000
    cal = np.concatenate([np.full((200, px, 3), fake_scanner_dark),
                          np.full((50, px, 3), fake_scanner_white)]
                         ).astype("<u2")
    (d / (name + ".cal")).write_bytes(cal.tobytes())
    (d / (name + ".txt")).write_text("preset=crop\npx=16\nx=0\nbin=1\n")
    return d / name


EVEN_CROP = [[3000] * 16] * 40
SHARP_EDGE_CROP = [[1000] * 8 + [4000] * 8] * 40


@needs_cc
def test_engine_probe_scores_even_0_and_a_sharp_edge_over_a_blurred_one(
        tools, tmp_path):
    pytest.importorskip("numpy")
    import numpy as np
    blurred = [list(np.linspace(1000, 4000, 16).round().astype(int))] * 40
    paths = [write_focus_crop(tmp_path, n, r) for n, r in
             (("e.raw", EVEN_CROP), ("s.raw", SHARP_EDGE_CROP),
              ("b.raw", blurred))]
    out = cli_out(tools, "--probe", 1729, 1, 0, 0, 0, 1, "-500@%s" % paths[0],
                  "0@%s" % paths[1], "500@%s" % paths[2]).splitlines()
    scores = [json.loads(l)["sharp"] for l in out[:3]]
    assert scores[0] == 0 and scores[1] > scores[2] > 0


@needs_cc
def test_engine_probe_three_even_crops_over_2_dof95_are_flat(tools,
                                                             tmp_path):
    pytest.importorskip("numpy")
    even = write_focus_crop(tmp_path, "e.raw", EVEN_CROP)
    out = cli_out(tools, "--probe", 1729, 1, 0, 0, 0, 1,
                  *("%d@%s" % (o, even) for o in (-4400, 0, 4400)))
    assert json.loads(out.splitlines()[-1])["none"] == \
        "unable to determine focus, no suitable texture found."


FOCUS_MAP_V2_1750_2100 = ("# focusmap 2\n"
                          "24x217 1750 offset -620 3 20261101\n"
                          "24x217 2100 offset 450 1 20261101\n")


def map_file(tmp_path, text, name="focusmap.txt"):
    p = tmp_path / name
    p.write_text(text)
    return p


def map_with_an_old_holder_id(tmp_path):
    return map_file(tmp_path, FOCUS_MAP_V2_1750_2100 +
                    "1 4000 offset 10 1 20261101\n")


@needs_cc
def test_engine_focusmap_keeps_and_reports_old_holder_ids(tools, tmp_path):
    m = map_with_an_old_holder_id(tmp_path)
    assert json.loads(cli_out(tools, "--focusmap", m, "24x217", "unknown")) \
        == ["1"]


@needs_cc
def test_engine_focusmap_peak_makes_the_old_offset_the_oldest_peak(
        tools, tmp_path):
    m = map_with_an_old_holder_id(tmp_path)
    assert cli_out(tools, "--focusmap", m, "24x217", "peak", 1750, -261.5,
                   3, 358.5, 0.55, 0.081, 20261125) == \
        ("24x217 1750 peaks -620/20261101/0/0/0/0 "
         "-262/20261125/3/359/550/81000\n")


@needs_cc
def test_engine_focusmap_peak_starts_a_new_bucket_refuses_a_bad_one(
        tools, tmp_path):
    m = map_with_an_old_holder_id(tmp_path)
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


@needs_cc
def test_engine_focusmap_refuses_non_holder_types_and_bad_headers(
        tools, tmp_path):
    for bad in ("a b", "1"):
        r = subprocess.run([str(tools), "--focusmap", "-", bad,
                            "unknown"], capture_output=True, text=True)
        assert r.stderr == "ftdev: focus map: not a holder type\n"
    bad = map_file(tmp_path, "garbage\n", "bad.txt")
    r = subprocess.run([str(tools), "--focusmap", str(bad), "24x217",
                        "unknown"], capture_output=True, text=True)
    assert (r.returncode, r.stderr) == \
        (1, "ftdev: focusmap: the first line is not # focusmap 3\n")


def focus_calibration(tools, tmp_path, offsets, extra=""):
    text = "# focusmap 3\n" + "".join(
        "%s 1750 peaks %s\n" % (h, " ".join(
            "%d/20261101/2/0/0" % o for o in offsets[i::2]))
        for i, h in enumerate("ab") if offsets[i::2]) + extra
    m = map_file(tmp_path, text, "c.txt")
    return json.loads(cli_out(tools, "--focusmap", m, "24x217", "calib",
                              1729, 1))


@needs_cc
def test_engine_focus_calibration_warns_at_3_results_median_over_dof95(
        tools, tmp_path):
    d = dof95(1750, 1)
    r = focus_calibration(tools, tmp_path,
                          [round(d) + 40, round(d) + 50, round(d) + 60])
    assert (r["bucket"], r["results"], r["median"], r["warn"]) == \
        (1750, 3, round(d) + 50, 1)
    assert r["dof95"] == pytest.approx(d, abs=0.05)
    r = focus_calibration(tools, tmp_path,
                          [round(d) - 60, round(d) - 50, round(d) - 40])
    assert (r["results"], r["warn"]) == (3, 0)
    r = focus_calibration(tools, tmp_path, [99000, 99000])
    assert (r["results"], r["warn"]) == (2, 0)


@needs_cc
def test_engine_focus_calibration_counts_old_offset_lines_never_cells(
        tools, tmp_path):
    r = focus_calibration(tools, tmp_path, [99000, 99000],
                          "c 1750 offset 99000 4 20261101\n"
                          "c 1750 3 99000 1 20261101\n")
    assert (r["results"], r["median"], r["warn"]) == (3, 99000, 1)


def bucket(ppi):
    return 50 * round(ppi / 50)


@needs_cc
def test_engine_tasks_scan_at_their_buckets_offset(tools, tmp_path):
    assert (bucket(1729), bucket(2117)) == (1750, 2100)
    got = cli_tasks(tools, tmp_path, fmap=FOCUS_MAP_V2_1750_2100)
    assert [t["task"]["focus"] for t in got] == \
        [{"offset": -620}, {"offset": 450}, {"offset": -620}]
    assert [(t["source"], t["bucket"], t["n"], t["scan"], t["base_source"])
            for t in got] == \
        [("offset", 1750, 0, -620, 0), ("offset", 2100, 0, 450, 0),
         ("offset", 1750, 0, -620, 0)]


@needs_cc
def test_engine_probe_windows_start_from_the_prior_on_the_middle_band(
        tools, tmp_path):
    got = cli_tasks(tools, tmp_path, fmap=FOCUS_MAP_V2_1750_2100,
                    probing_frames=(1, 2))
    assert got[0]["task"]["focus"] == {
        "sweep": [-2770, 1530],
        "crop": {"x": 1600, "y": 21500, "w": 24400, "h": 1000}}
    assert [(t["source"], t["n"], t["scan"]) for t in got] == \
        [("probe", 2, -620), ("probe", 2, -620), ("offset", 0, 450),
         ("offset", 0, -620)]


@needs_cc
def test_engine_prior_between_measured_buckets_by_scale_else_the_nearest(
        tools, tmp_path):
    got = cli_tasks(tools, tmp_path,
                    fmap="# focusmap 2\n24x217 1700 offset -900 1 "
                         "20261101\n24x217 1800 offset 300 1 20261101\n")
    assert [(t["scan"], t["base_source"]) for t in got] == \
        [(-300, 1), (300, 2), (-300, 1)]


@needs_cc
def test_engine_prior_of_a_holder_never_measured_is_the_curve(tools,
                                                              tmp_path):
    got = cli_tasks(tools, tmp_path,
                    fmap="# focusmap 2\n1 1750 offset -620 3 20261101\n")
    assert [(t["scan"], t["base_source"]) for t in got] == [(0, 3)] * 3


@needs_cc
def test_engine_prior_from_a_peaks_line_is_its_median(tools, tmp_path):
    got = cli_tasks(tools, tmp_path,
                    fmap="# focusmap 3\n24x217 1750 peaks "
                         "-700/20261120/2/0/0 -600/20261121/3/0/0 "
                         "-500/20261122/2/0/0\n")
    assert got[0]["scan"] == -600


@needs_cc
def test_engine_prior_drops_a_version_2_maps_old_cells(tools, tmp_path):
    got = cli_tasks(tools, tmp_path,
                    fmap="# focusmap 2\n24x217 1750 offset -400 1 20261101\n"
                         "24x217 1750 8 -620 3 20261101\n"
                         "24x217 1750 30 100 1 20261101\n")
    assert [t["task"]["focus"] for t in got] == [{"offset": -400}] * 3


@needs_cc
def test_engine_strip_deviation_moves_every_prior_and_sets_the_reference(
        tools, tmp_path):
    measured = cli_out(tools, "--strip-focus", "-", 1, 22.0, 1750, -420,
                       0.08)
    got = cli_tasks(tools, tmp_path, fmap=FOCUS_MAP_V2_1750_2100,
                    strip_focus_text=measured)
    assert [(t["scan"], t["scan"] - t["base"]) for t in got] == \
        [(-420, 200), (650, 200), (-420, 200)]
    got = cli_tasks(tools, tmp_path, fmap=FOCUS_MAP_V2_1750_2100,
                    strip_focus_text=measured, probing_frames=(1,))
    assert got[0]["task"]["focus"]["sweep"] == [-420]
    assert (got[0]["n"], got[0]["reference"]) == (1, 0.08)


@needs_cc
def test_engine_tasks_name_the_frames_a_focus_search_starts_from(
        tools, tmp_path):
    def started_from(tasks):
        return [(t.get("offset_from"), t.get("lean_from")) for t in tasks]
    first = cli_tasks(tools, tmp_path, probing_frames=(1, 2))
    assert started_from(first) == [(None, None)] * len(first)
    measured = "frame 1 = 22.0 1750 -420 0.08\nframe 2 = 60.0 1750 -300 0.08\n"
    again = cli_tasks(tools, tmp_path, probing_frames=(1, 2),
                      strip_focus_text=measured)
    one, two = ({"frame": 1, "offset": -420}, {"frame": 2, "offset": -300})
    assert started_from(again)[:3] == [(one, two), (two, one), (two, None)]
    assert again[0]["task"]["focus"]["sweep"] == [-420]


@needs_cc
def test_engine_eight_results_within_a_quarter_dof95_drop_the_probe(
        tools, tmp_path):
    assert round(dof95(1729, 1) / 4) == 1084
    quiet = ("# focusmap 3\n24x217 1750 peaks " +
             " ".join("0/202611%02d/2/100/0" % d for d in range(1, 9)) + "\n")
    got = cli_tasks(tools, tmp_path, fmap=quiet, probing_frames=(1, 2))
    assert [(t["source"], t["skipped"]) for t in got][:2] == \
        [("offset", 1), ("offset", 1)]
    assert got[0]["task"]["focus"] == {"offset": 0}


@needs_cc
def test_engine_tasks_refuse_auto_and_unsupported_holders(tools):
    for bad in ("a b", "auto", "36x24x5"):
        r = subprocess.run([str(tools), "--tasks", str(PREVIEW_JOB), "s",
                            "-", "-", bad, "-",
                            *map(str, REVIEW_SIZES_BY_FRAME)],
                           capture_output=True, text=True)
        assert (r.returncode, r.stderr) == \
            (1, "ftdev: focus map: not a holder type\n"), bad


@needs_cc
def test_engine_probe_without_room_for_a_crop_scans_at_the_prior(tools,
                                                                 tmp_path):
    narrower_than_ft_focus_w_min_mm = "1.000"
    job = tmp_path / "narrow.job"
    job.write_text(PREVIEW_JOB.read_text()
                   .replace("window = 4.000 1.600 36.000 24.400",
                            "window = 4.000 1.600 36.000 " +
                            narrower_than_ft_focus_w_min_mm)
                   .replace("window = 42.000 1.600 36.000 24.400",
                            "window = 42.000 1.600 36.000 " +
                            narrower_than_ft_focus_w_min_mm))

    def tasks(fmap, probing):
        m = map_file(tmp_path, fmap)
        sizes = ["%g%s" % (px, ":1" if i + 1 in probing else "")
                 for i, px in enumerate(REVIEW_SIZES_BY_FRAME)]
        return json.loads(cli_out(tools, "--tasks", job, "webtest", "-", m,
                                  "24x217", "-", *sizes))
    got = tasks(FOCUS_MAP_V2_1750_2100, (1, 2, 3))
    assert [(t["source"], t["n"], t["scan"]) for t in got] == \
        [("offset", 0, -620), ("offset", 0, -620), ("probe", 2, 450),
         ("offset", 0, -620)]
    assert got[0]["task"]["focus"] == {"offset": -620}
    got = tasks("# focusmap 3\n", (1, 2, 3))
    assert got[2]["task"]["focus"]["sweep"] == [-1550, 1550]


def write_edge_window(tmp_path, rises_px, lines, ppi=2540, px=64):
    def ramp(n, start, width):
        return [0.1 + 0.8 * min(1, 0 if i <= start else (i - start) / width)
                for i in range(n)]
    dark, white = 1000, 61000
    raw = b""
    for rise, n in zip(rises_px, lines):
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


def edge_history_line(strips, blocks, mean_um, sd_um):
    sum_of_squares_nm2 = (blocks - 1) * sd_um ** 2 * 10 ** 6
    return "24x217 2550 edge %d %d %d %d" % (strips, blocks, mean_um * 1000,
                                             sum_of_squares_nm2)


@needs_cc
def test_engine_edge_check_judges_each_5mm_block_against_the_history(
        tools, tmp_path):
    w = write_edge_window(tmp_path, [10, 15], [300, 600])
    m = map_file(tmp_path, "# focusmap 2\n" +
                 edge_history_line(strips=5, blocks=10, mean_um=80,
                                   sd_um=2) + "\n")
    out = cli_out(tools, "--edge", m, "24x217", 2550, 2.0, 1, w).splitlines()
    first, last = json.loads(out[0]), json.loads(out[1])
    assert [(b["block"], b["edges"], b["spread"], b["verdict"])
            for b in first["blocks"]] == \
        [(0, 2, 80.0, "in"), (1, 2, 120.0, "out")]
    assert (first["low"], first["high"], first["strips"]) == \
        (76.08, 83.92, 5)
    assert [(b["block"], b["spread"], b["verdict"])
            for b in last["blocks"]] == [(2, None, "none")]
    assert out[2] == "24x217 2550 edge 6 11 80000 36000000"


@needs_cc
def test_engine_edge_check_without_history_learns_every_block(tools,
                                                              tmp_path):
    w = write_edge_window(tmp_path, [10, 15], [300, 600])
    out = cli_out(tools, "--edge", "-", "24x217", 2550, 2.0, 0,
                  w).splitlines()
    assert json.loads(out[0])["low"] is None
    assert [b["verdict"] for b in json.loads(out[0])["blocks"]] == \
        ["learning", "learning"]
    assert out[2].startswith("24x217 2550 edge 0 2 100000 ")


@needs_cc
def test_engine_strip_focus_keeps_one_line_per_measured_frame(tools,
                                                              tmp_path):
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
def test_engine_region_scores_as_its_crop_and_an_even_half_0(tools,
                                                             tmp_path):
    pytest.importorskip("numpy")
    p = write_focus_crop(tmp_path, "s.raw", SHARP_EDGE_CROP)
    whole = json.loads(cli_out(tools, "--region", 0, 16, p))
    probed = json.loads(cli_out(tools, "--probe", 1729, 1, 0, 0, 0, 1,
                                "0@%s" % p, "1=0.1").splitlines()[0])
    assert whole == probed and whole["sharp"] > 0
    assert json.loads(cli_out(tools, "--region", 8, 8, p)) == \
        {"sharp": 0.0}
    r = subprocess.run([str(tools), "--region", "10", "8",
                        str(p)], capture_output=True, text=True)
    assert (r.returncode, r.stderr) == \
        (1, "ftdev: columns outside the scan\n")


def write_scan_with_its_own_calibration(path, rgb, calibration, first_pixel,
                                        faulty_columns):
    path.write_bytes(rgb.astype("<u2").tobytes())
    (path.parent / (path.name + ".cal")).write_bytes(
        calibration.astype("<u2").tobytes())
    (path.parent / (path.name + ".txt")).write_text(
        "preset=crop\npx=%d\nx=%d\nbin=1\n" % (rgb.shape[1], first_pixel))
    ccd = [c + REF_FAULTY_TABLE_LEAD_IN_PIXELS for c in faulty_columns]
    (path.parent / (path.name + ".faul")).write_bytes(
        ("Faul Pixs\n100\t0\n%d\t+999\n100\t0\n100\t0\n%d\t+999\n"
         "%d\t+999\n" % tuple(ccd)).encode())
    return path


@needs_cc
def test_engine_a_crop_scores_as_the_same_pixels_inside_its_frame_scan(
        tools, tmp_path):
    np = pytest.importorskip("numpy")
    rng = np.random.default_rng(2026_12_08)
    px, lines, first_pixel = 96, 120, 300
    dark = 250 + rng.integers(0, 80, size=(1, px, 3))
    white = 4200 + rng.integers(0, 900, size=(1, px, 3))
    calibration = np.concatenate([
        dark + rng.normal(0, 6, size=(200, px, 3)),
        white + rng.normal(0, 25, size=(50, px, 3))]).round()
    grain = rng.normal(0.45, 0.08, size=(lines, px, 1)).clip(0.05, 0.95)
    frame = (dark + grain * (white - dark) +
             rng.normal(0, 8, size=(lines, px, 3))).round()
    faulty_inside_the_crop = (first_pixel + 30, first_pixel + 41,
                              first_pixel + 57)
    whole = write_scan_with_its_own_calibration(
        tmp_path / "frame.raw", frame, calibration, first_pixel,
        faulty_inside_the_crop)
    y0, ny, x0, nx = 20, 80, 24, 48
    band = write_scan_with_its_own_calibration(
        tmp_path / "band.raw", frame[y0:y0 + ny], calibration, first_pixel,
        faulty_inside_the_crop)
    crop = write_scan_with_its_own_calibration(
        tmp_path / "crop.raw", frame[y0:y0 + ny, x0:x0 + nx],
        calibration[:, x0:x0 + nx], first_pixel + x0, faulty_inside_the_crop)
    in_frame = json.loads(cli_out(tools, "--region", x0, nx, band))["sharp"]
    as_crop = json.loads(cli_out(tools, "--probe", 1729, 1, 0, 0, 0, 1,
                                 "0@%s" % crop, "1=0.1").splitlines()[0])
    assert in_frame > 0
    assert as_crop["sharp"] == pytest.approx(in_frame, rel=1e-5)
    assert json.loads(cli_out(tools, "--region", x0, nx, whole))["sharp"] != \
        pytest.approx(in_frame, rel=1e-5)


def edit_preview_job(tmp, *args):
    meta = tmp / "preview.txt"
    meta.write_text("px=666\nx=2\nbin=12\n")
    return subprocess.run([str(FTWEB / "ftdev"), "--edit",
                           str(PREVIEW_JOB), str(meta),
                           *map(str, args)], capture_output=True, text=True)


def last_op_answer(r):
    assert r.returncode == 0, r.stderr
    return json.loads(r.stdout.splitlines()[-1])


def frame_numbers(text):
    return re.findall(r"^\[frame (\d+)\]", text, re.M)


def window_along_across_length_width_mm(text, number):
    block = text.split("[frame %d]" % number, 1)[1].split("[frame ", 1)[0]
    values = re.search(r"^window = ([\d.]+) ([\d.]+) ([\d.]+) ([\d.]+)",
                       block, re.M)
    return [float(v) for v in values.groups()]


FREE_BAND_BELOW_THE_FILM_PREVIEW_PX = (100, 560, 400, 70)


@needs_cc
def test_engine_frame_add_numbers_next_frame_in_strip_order(tools, tmp_path):
    r = edit_preview_job(tmp_path, "add", *FREE_BAND_BELOW_THE_FILM_PREVIEW_PX)
    out = last_op_answer(r)
    assert out["n"] == [7]
    assert "[frame 7]\ntype = user" in out["text"]
    assert frame_numbers(out["text"]) == ["1", "7", "2", "3", "4", "5", "6"]


@needs_cc
def test_engine_frame_add_refuses_10px_across(tools, tmp_path):
    r = edit_preview_job(tmp_path, "add", 100, 560, 10, 10)
    assert r.returncode == 1 and "under the minimum" in r.stderr


@needs_cc
def test_engine_frame_add_refuses_an_overlap(tools, tmp_path):
    r = edit_preview_job(tmp_path, "add", 100, 40, 400, 300)
    assert r.returncode == 1 and "overlaps frame 1" in r.stderr


@needs_cc
def test_engine_frame_split_keeps_the_number_and_the_parts_touch(tools,
                                                                tmp_path):
    r = edit_preview_job(tmp_path, "split", 3, 2025)
    out = last_op_answer(r)
    assert out["n"] == [3, 7]
    assert frame_numbers(out["text"]) == ["1", "2", "3", "7", "4", "5", "6"]
    left = window_along_across_length_width_mm(out["text"], 3)
    right = window_along_across_length_width_mm(out["text"], 7)
    assert left[0] == pytest.approx(80, abs=0.01)
    assert left[0] + left[2] == pytest.approx(right[0], abs=0.002)
    assert left[2] + right[2] == pytest.approx(36, abs=0.002)
    assert "[frame 3]\ntype = user" in out["text"]
    assert "[frame 7]\ntype = user" in out["text"]
    r = edit_preview_job(tmp_path, "split", 3, 100)
    assert r.returncode == 1 and "part under 3 mm along" in r.stderr


@needs_cc
def test_engine_frame_merge_takes_the_gap_and_numbers_go_on(tools,
                                                            tmp_path):
    r = edit_preview_job(tmp_path, "add", *FREE_BAND_BELOW_THE_FILM_PREVIEW_PX,
                         "merge", 5)
    assert r.returncode == 0, r.stderr
    lines = r.stdout.splitlines()
    assert json.loads(lines[0])["n"] == [7]
    merged = json.loads(lines[1])
    assert merged["n"] == [5]
    assert frame_numbers(merged["text"]) == ["1", "7", "2", "3", "4", "5"]
    assert "type = user" in merged["text"].split("[frame 5]", 1)[1]
    assert window_along_across_length_width_mm(merged["text"], 5) == \
        pytest.approx([156, 1.6, 58, 24.4], abs=0.002)
    r = edit_preview_job(tmp_path, "add", *FREE_BAND_BELOW_THE_FILM_PREVIEW_PX,
                         "merge", 5, "add", 520, 560, 400, 70)
    assert r.returncode == 0, r.stderr
    assert json.loads(r.stdout.splitlines()[-1])["n"] == [8]
    r = edit_preview_job(tmp_path, "merge", 6)
    assert r.returncode == 1 and "last frame in strip order" in r.stderr


@needs_cc
def test_engine_frames_set_restores_but_never_reuses_a_number(tools,
                                                              tmp_path):
    r = edit_preview_job(tmp_path, "add", *FREE_BAND_BELOW_THE_FILM_PREVIEW_PX,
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
def test_wasm_frames_redetect_keeps_user_frame_numbers(wasm, tmp_path):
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
  const gpuStepThatTheseCallsNeverReachSoItThrows =
    new Proxy({}, { get: () => () => { throw new Error("no GPU here"); } });
  const r = await WebAssembly.instantiate(fs.readFileSync(wasmPath), {
    wasi_snapshot_preview1: wasi, qx_gpu: gpuStepThatTheseCallsNeverReachSoItThrows });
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
  X.ftw_holders_load(w, ...put(''' + json.dumps(SCAN_SERVER_HOLDERS) + r'''));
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
    r = subprocess.run([NODE, "-e", js, str(wasm.page), str(job),
                        str(snapshot)], capture_output=True, text=True)
    assert r.returncode == 0, r.stderr
    result = json.loads(r.stdout)
    assert result["n"] == [9] and result["shift"] is not None
    assert frame_numbers(result["text"]) == ["1", "2", "3", "4", "5", "6", "9"]


@needs_cc
def test_engine_split_parts_touch_to_the_micrometre_after_a_reload(
        tools, tmp_path):
    r = edit_preview_job(tmp_path, "add", 100.173, 560, 400, 70,
                 "split", 7, 301.337)
    out = last_op_answer(r)
    assert out["n"] == [7, 8]
    left = window_along_across_length_width_mm(out["text"], 7)
    right = window_along_across_length_width_mm(out["text"], 8)
    assert round((left[0] + left[2]) * 1000) == round(right[0] * 1000)
    snapshot = tmp_path / "split.job"
    snapshot.write_text(out["text"])
    r = edit_preview_job(tmp_path, "add", 100.173, 560, 400, 70,
                         "split", 7, 301.337, "set", snapshot, "split", 8, 400)
    right_part_split_after_reload = last_op_answer(r)
    assert right_part_split_after_reload["n"] == [8, 9]
    r = edit_preview_job(tmp_path, "add", 100.173, 560, 400, 70,
                         "split", 7, 301.337, "set", snapshot, "split", 7, 200)
    left_part_split_after_reload = last_op_answer(r)
    assert left_part_split_after_reload["n"] == [7, 9]
    r = edit_preview_job(tmp_path, "add", 100.173, 560, 400, 70,
                         "split", 7, 301.337, "set", snapshot, "merge", 7)
    union = last_op_answer(r)
    snapshot.write_text(union["text"])
    r = edit_preview_job(tmp_path, "add", 100.173, 560, 400, 70, "set",
                         snapshot, "split", 7, 333.333)
    union_split_after_reload = last_op_answer(r)
    assert union_split_after_reload["n"] == [7, 9]


def edit_own_job(tmp, job_text, *args):
    job = tmp / "own.job"
    job.write_text(job_text)
    meta = tmp / "preview.txt"
    meta.write_text("px=666\nx=2\nbin=12\n")
    return subprocess.run([str(FTWEB / "ftdev"), "--edit", str(job),
                           str(meta), *map(str, args)],
                          capture_output=True, text=True)


def two_full_frames_in_file_order(frame1_along_mm, frame2_along_mm,
                                  confidence="high"):
    frame = ("\n[frame %d]\ntype = full\ninclude = yes\nppi = 1729\n"
             "bin = 1\nwindow = %.3f 1.600 36.000 24.400\n"
             "confidence = %s\n")
    return ("[strip]\nholder = 24x217\nfilm = negative\nfocus = shifted\n" +
            frame % (1, frame1_along_mm, confidence) +
            frame % (2, frame2_along_mm, confidence))


@needs_cc
def test_engine_merge_follows_strip_order_not_file_order(tools, tmp_path):
    r = edit_own_job(tmp_path, two_full_frames_in_file_order(100, 40),
                     "merge", 1)
    assert r.returncode == 1 and "last frame in strip order" in r.stderr
    out = last_op_answer(edit_own_job(
        tmp_path, two_full_frames_in_file_order(100, 40), "merge", 2))
    assert out["n"] == [1]
    assert window_along_across_length_width_mm(out["text"], 1) == \
        pytest.approx([40, 1.6, 96, 24.4], abs=0.002)


@needs_cc
def test_engine_crop_to_the_strip_start_reorders_the_job(tools, tmp_path):
    r = edit_preview_job(tmp_path, "box", 6, 10, 560, 400, 70)
    out = last_op_answer(r)
    assert frame_numbers(out["text"]) == ["6", "1", "2", "3", "4", "5"]
    r = edit_preview_job(tmp_path, "box", 6, 10, 560, 400, 70, "merge", 5)
    assert r.returncode == 1 and "last frame in strip order" in r.stderr


@needs_cc
def test_engine_user_split_and_merge_parts_are_high_confidence(tools,
                                                               tmp_path):
    def confidence(text, number):
        block = text.split("[frame %d]" % number, 1)[1].split("[frame ", 1)[0]
        return re.search(r"^confidence = (\w+)", block, re.M).group(1)
    job = two_full_frames_in_file_order(4, 42, "low")
    out = last_op_answer(edit_own_job(tmp_path, job, "split", 1, 400))
    assert out["n"] == [1, 3]
    assert confidence(out["text"], 1) == "high"
    assert confidence(out["text"], 3) == "high"
    out = last_op_answer(edit_own_job(tmp_path, job, "merge", 1))
    assert confidence(out["text"], 1) == "high"


def older_detection(shift_mm, drop=(), user=""):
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
def test_engine_redetect_moves_user_frames_numbers_new_from_next_frame(
        tools, tmp_path):
    old = tmp_path / "old.job"
    old.write_text(older_detection(2, drop=(6,), user=USER_FRAME % (9, 100)))
    out = last_op_answer(edit_preview_job(tmp_path, "redetect", old))
    assert out["n"] == [9]
    assert out["shift"] == pytest.approx([2, 0], abs=1e-3)
    assert sorted(map(int, frame_numbers(out["text"]))) == \
        [1, 2, 3, 4, 5, 9, 10]
    assert window_along_across_length_width_mm(out["text"], 9)[0] == \
        pytest.approx(102, abs=1e-3)
    assert window_along_across_length_width_mm(out["text"], 10)[0] == \
        pytest.approx(194, abs=1e-3)


@needs_cc
def test_engine_redetect_refuses_a_clamp_to_the_end_that_overlaps(
        tools, tmp_path):
    old = tmp_path / "old.job"
    old.write_text(older_detection(3, user=USER_FRAME % (8, 223) +
                                   USER_FRAME % (9, 227)))
    r = edit_preview_job(tmp_path, "redetect", old)
    assert r.returncode == 1 and "overlaps frame" in r.stderr, r.stderr


@needs_cc
def test_engine_64_frames_refuse_an_add_and_a_split_not_a_merge(tools,
                                                                 tmp_path):
    frame = ("\n[frame %d]\ntype = full\ninclude = yes\nppi = 1729\n"
             "bin = 1\nwindow = %.3f 1.600 3.200 24.400\n")
    job = ("[strip]\nholder = 24x217\nfilm = negative\nfocus = shifted\n" +
           "".join(frame % (n + 1, 4 + 3.3 * n) for n in range(64)))
    r = edit_own_job(tmp_path, job, "add",
                     *FREE_BAND_BELOW_THE_FILM_PREVIEW_PX)
    assert r.returncode == 1 and "64 at most" in r.stderr
    r = edit_own_job(tmp_path, job, "split", 1, 1000)
    assert r.returncode == 1 and "64 at most" in r.stderr
    assert last_op_answer(edit_own_job(tmp_path, job, "merge", 1))["n"] == [1]



PAGE_WORKER_CALLS_IN_NODE_JS = r"""
(async () => {
  const fs = require("fs"), vm = require("vm");
  const [jsPath, wasmPath, calls, pv] = process.argv.slice(1);
  globalThis.fetch = async () => new Response(fs.readFileSync(wasmPath),
    { headers: { "content-type": "application/wasm" } });
  const waits = new Map();
  let next = 1;
  globalThis.importScripts = () => {};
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
  """ + LOAD_THE_SCAN_SERVERS_HOLDERS_JS + r"""  if (pv) {
    const bytes = f => new Uint8Array(fs.readFileSync(f));
    await ft("streamBegin", bytes(pv + ".raw.cal"),
             fs.readFileSync(pv + ".raw.txt", "utf8"), null, 0, "24x217");
    await ft("streamFeed", bytes(pv + ".raw"));
    await ft("streamEnd");
  }
  const said = [];
  for (const [op, args] of JSON.parse(calls))
    said.push(await ft(op, ...args).catch(e => ({ error: e.message })));
  console.log(JSON.stringify(said));
})().then(() => process.stdout.write("", () => process.exit(0)), e => {
  console.error(e.stack || e.message);
  process.exit(1);
});
"""


def as_scan_write_writes_it(record):
    return json.dumps(record, indent=2) + "\n"


def worker_ops(wasm, calls, preview=None):
    r = subprocess.run([NODE, "-e", PAGE_WORKER_CALLS_IN_NODE_JS,
                        str(ROOT / "quixote" / "www" / "ftweb.js"),
                        str(wasm.page_with_cpu_noise_reduction_for_node),
                        json.dumps(calls),
                        *([str(preview)] if preview else [])],
                       capture_output=True, text=True)
    assert r.returncode == 0, r.stderr
    return json.loads(r.stdout)


@needs_cc
@needs_wasm
def test_wasm_scan_record_ops(wasm):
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
    renamed = {"stock": "emulsion", "look": "paper"}
    want = {renamed.get(k, k): v for k, v in v2.items()}
    want.update(schema=11, focus=None,
                frames=[dict(v2["frames"][0], tone=[0, 0, 0, 0], dust=False, earlier=[],
                             fastest=False, hdr=False, focus_probe=None,
                             detail={"nr_sensor": 0.5, "nr_chroma": 0})])
    del want["focus_checked"]
    del want["frames"][0]["peek"]
    del want["frames"][0]["emulsion"]
    ok, unfit, newer, broken, fits, why = worker_ops(wasm, [
        ["scanState", [json.dumps(v2)]],
        ["scanState", [json.dumps(dict(v2, ppi="x"))]],
        ["scanState", ['{"schema": 12}']],
        ["scanState", ["{"]],
        ["scanCheck", [as_scan_write_writes_it(want)]],
        ["scanCheck", ['{"schema": 11}']]])
    assert ok == {"state": "ok", "why": "", "scan": want}
    assert list(ok["scan"])[-1] == "focus", "v2 to v11 appends what it adds"
    assert unfit == {"state": "broken", "why": "scan.json ppi is not a "
                     "number", "scan": None}
    assert newer["state"] == "read-only" and newer["why"] == (
        "made by a newer version of this page (scan schema 12, this page "
        "knows 11)")
    assert broken["why"].startswith("scan.json is not JSON (")
    assert (fits, why) == ("", "created is missing")



@needs_cc
@needs_wasm
def test_wasm_job_text_ops(wasm):
    was = "[frame 1]\ntype = full\nwindow = 1 2 3 4\n\n[frame 2]\n" \
          "type = full\nfocus_probe = yes\n"
    now = "[frame 1]\ntype = full\nwindow = 1 2 3 5\n\n[frame 3]\n" \
          "type = user\nnext_frame = 4\n"
    assert worker_ops(wasm, [
        ["jobIsStructural", [was]], ["jobIsStructural", [now]],
        ["jobChanged", [was, now]],
        ["jobWithProbes", [was, [1, 1, 2, 0], 0]],
        ["jobWithProbes", [was, [], 1]]]) == [
        False, True, [1, 2, 3],
        "[frame 1]\nfocus_probe = yes\ntype = full\nwindow = 1 2 3 4\n\n"
        "[frame 2]\ntype = full\n",
        "[frame 1]\nfocus_probe = yes\ntype = full\nwindow = 1 2 3 4\n\n"
        "[frame 2]\nfocus_probe = yes\ntype = full\n"]



DUST_GPU_TRACE_IN_NODE_JS = r"""
globalThis.require = require;
""" + r"""const crypto = require("crypto");
const sha = b => crypto.createHash("sha256").update(b).digest("hex");
const trace = [], created = [], firstUse = new Map();
const idOf = o => (firstUse.has(o) ? firstUse.get(o) : (firstUse.set(o, firstUse.size), firstUse.size - 1));
let reads = 0, groups = 0;
class FakeBuffer {
  constructor(d) {
    this.data = new Uint8Array(d.size);
    created.push([d.size, d.usage]);
  }
  async mapAsync(mode, at, n) {
    trace.push(["map", idOf(this), at, n]);
    for (let i = 0; i < n; i++) this.data[at + i] = (reads * 31 + i * 7 + (i >> 8)) & 255;
    reads++;
  }
  getMappedRange(at, n) { return this.data.buffer.slice(at, at + n); }
  unmap() {}
  destroy() { trace.push(["destroy"]); }
}
const LAST_SAMPLE_PAD_BYTES = 2;
const bytesOf = (data, at, n) => (data instanceof ArrayBuffer
  ? new Uint8Array(data, at || 0, n === undefined ? data.byteLength - (at || 0) : n)
  : new Uint8Array(data.buffer, data.byteOffset + (at || 0) * data.BYTES_PER_ELEMENT,
                   (n === undefined ? data.length - (at || 0) : n) * data.BYTES_PER_ELEMENT));
const pipelineOf = module => ({ code: module.code, getBindGroupLayout: () => module.code });
const shaderNames = new Map();
const device = {
  limits: { maxStorageBufferBindingSize: 1 << 30, maxBufferSize: 1 << 30 },
  lost: new Promise(() => {}),
  createBuffer: d => new FakeBuffer(d),
  createShaderModule: d => ({ code: d.code, getCompilationInfo: async () => ({ messages: [] }) }),
  createComputePipelineAsync: async d => pipelineOf(d.compute.module),
  createComputePipeline: d => pipelineOf(d.compute.module),
  createBindGroup: d => {
    if (!shaderNames.has(d.layout)) shaderNames.set(d.layout, shaderNames.size);
    trace.push(["bind", shaderNames.get(d.layout), d.entries.map(e => [e.binding, idOf(e.resource.buffer),
                                                                      e.resource.offset || 0, e.resource.size || 0])]);
    return { n: groups++ };
  },
  createCommandEncoder: () => {
    const commands = [];
    return {
      beginComputePass: () => ({
        setPipeline: p => commands.push(["pipeline", shaderNames.get(p.code)]),
        setBindGroup: (i, g) => commands.push(["group", g.n]),
        dispatchWorkgroups: (x, y = 1, z = 1) => commands.push(["dispatch", x, y, z]),
        end: () => commands.push(["end"]),
      }),
      copyBufferToBuffer: (a, ao, b, bo, n) => commands.push(["copy", idOf(a), ao, idOf(b), bo, n]),
      finish: () => commands,
    };
  },
  queue: {
    writeBuffer(buffer, at, data, dataAt, n) {
      const b = bytesOf(data, dataAt, n);
      trace.push(["write", idOf(buffer), at, b.length, sha(b.subarray(0, b.length - LAST_SAMPLE_PAD_BYTES))]);
      buffer.data.set(b, at);
    },
    submit: list => list.forEach(c => trace.push(["submit", c])),
  },
  pushErrorScope() {},
  popErrorScope: async () => null,
};
Object.defineProperty(globalThis, "navigator", { configurable: true, value: { gpu: {
  requestAdapter: async () => ({ info: { vendor: "nvidia", architecture: "ampere", description: "a fake GPU" },
                                 limits: device.limits, requestDevice: async () => device }) } } });
Object.assign(globalThis, { GPUBuffer: FakeBuffer, GPUMapMode: { READ: 1, WRITE: 2 },
  GPUBufferUsage: { MAP_READ: 1, MAP_WRITE: 2, COPY_SRC: 4, COPY_DST: 8, UNIFORM: 64, STORAGE: 128 } });
const DUST_CASES = [[1100, 1300, 3000, 100], [65, 65, 525, 65]];
async function cleanTheCases(dustCleaner) {
  const outputs = [];
  for (const [n, [columns, rows, ppi, band]] of DUST_CASES.entries()) {
    const samples = new Uint16Array(columns * rows * 3);
    let x = n + 1;
    for (let i = 0; i < samples.length; i++) samples[i] = 2000 + ((x = (x * 1664525 + 1013904223) >>> 0) >>> 16) % 50000;
    const bytes = new Uint8Array(samples.buffer), rowBytes = columns * 6, cleaned = [];
    const cleaner = await dustCleaner(columns, rows, ppi);
    try {
      for (let row = 0; row < rows; row += band)
        cleaned.push(Buffer.from(await cleaner.pushCopyOf(bytes.slice(row * rowBytes, Math.min(rows, row + band) * rowBytes))));
      await cleaner.end();
    } finally {
      await cleaner.free();
    }
    outputs.push(sha(Buffer.concat(cleaned)));
  }
  created.sort((a, b) => a[0] - b[0] || a[1] - b[1]);
  return { trace: sha(JSON.stringify(trace)), created: sha(JSON.stringify(created)), outputs,
           submits: trace.filter(e => e[0] === "submit").length, binds: trace.filter(e => e[0] === "bind").length };
}
""" + r"""
(async () => {
  const fs = require("fs"), vm = require("vm"), path = require("path");
  const [www, wasmPath] = process.argv.slice(1);
  const waits = new Map();
  let next = 1;
  globalThis.importScripts = name => vm.runInThisContext(fs.readFileSync(path.join(www, name), "utf8"));
  globalThis.fetch = async url => new Response(fs.readFileSync(url === "ftweb.wasm" ? wasmPath : path.join(www, url)),
    { headers: { "content-type": url === "ftweb.wasm" ? "application/wasm" : "application/octet-stream" } });
  globalThis.self = globalThis;
  globalThis.postMessage = m => {
    const [done, refused] = waits.get(m.id);
    waits.delete(m.id);
    if (m.err) refused(new Error(m.err));
    else done(m.r);
  };
  vm.runInThisContext(fs.readFileSync(path.join(www, "ftweb.js"), "utf8"));
  globalThis.ft = (op, ...a) => new Promise((done, refused) => {
    const id = next++;
    waits.set(id, [done, refused]);
    self.onmessage({ data: { id, op, a } });
  });
  """ + LOAD_THE_SCAN_SERVERS_HOLDERS_JS + r"""  globalThis.logSay = () => {};
  globalThis.engineCallIsAbout = (scanId, answer) => answer;
  vm.runInThisContext(fs.readFileSync(path.join(www, "dust.js"), "utf8"));
  const said = await cleanTheCases(vm.runInThisContext("dustCleaner"));
  said.adapter = vm.runInThisContext("dustGpuAdapterName");
  console.log(JSON.stringify(said));
})().then(() => process.stdout.write("", () => process.exit(0)), e => {
  console.error(e.stack || e.message);
  process.exit(1);
});
"""
OLD_DUST_JS_GPU_TRACE_SHA256 = ("ca89fa8658b73f6371244feb6ba6cd3895c1c7fabe5a0d"
                                "42113aaa3cf1257ff4")
OLD_DUST_JS_GPU_BUFFERS_SHA256 = ("0e6af7925df751e42e8633a84eb852e71440a76016"
                                  "dc3845231a6ada7ea345f4")


@needs_cc
@needs_wasm
def test_wasm_dust_drives_the_gpu_as_dust_js_did_before_the_engine_held_it(
        wasm):
    make("-C", FTWEB, "../www/dust_wgsl.js")
    r = subprocess.run([NODE, "-e", DUST_GPU_TRACE_IN_NODE_JS,
                        str(ROOT / "quixote" / "www"), str(wasm.page)],
                       capture_output=True, text=True)
    assert r.returncode == 0, r.stderr
    said = json.loads(r.stdout)
    assert (said["trace"], said["created"]) == \
        (OLD_DUST_JS_GPU_TRACE_SHA256, OLD_DUST_JS_GPU_BUFFERS_SHA256)
    assert (said["submits"], said["binds"]) == (24, 84)
    assert said["adapter"] == "nvidia ampere a fake GPU"


@needs_cc
@needs_wasm
def test_wasm_dust_ops_refuse_a_frame_before_the_gpu_and_work_without_one(
        wasm):
    bin_path = json.dumps(str(ROOT / "quixote" / "www" / "dust.bin"))
    js = PAGE_WORKER_CALLS_IN_NODE_JS.replace(
        "for (const [op, args] of JSON.parse(calls))",
        "for (const [op, args] of JSON.parse(calls).map(([o, a]) => "
        "[o, a.map(x => x === 'DUST' ? new Uint8Array(fs.readFileSync("
        + bin_path + ")) : x === 'OTHER' ? new Uint8Array(fs.readFileSync("
        + bin_path + ")).map((b, i) => i === 99 ? b ^ 1 : b) : x)]))")
    r = subprocess.run([NODE, "-e", js,
                        str(ROOT / "quixote" / "www" / "ftweb.js"),
                        str(wasm.page_with_cpu_noise_reduction_for_node),
                        json.dumps([["dustBegin", [640, 480, 525, True]],
                                    ["dustBegin", [63, 900, 6300, True]],
                                    ["dustBegin", [640, 480, 1000, True]],
                                    ["dustBegin", [640, 480, 525, False]],
                                    ["dustOpen", ["OTHER"]],
                                    ["dustOpen", ["DUST"]],
                                    ["dustRows", [1, []]],
                                    ["dustEnd", [1]]])],
                       capture_output=True, text=True)
    assert r.returncode == 0, r.stderr
    taken, small, ppi, no_network, other, no_gpu, rows, end = \
        json.loads(r.stdout)
    assert taken == 0
    assert small == {"error": "a frame of 63 x 900 pixels is too small "
                              "for dust removal"}
    assert ppi == {"error": "dust removal is not measured at 1000 ppi "
                            "(only 525, 1220, 1730, 2450, 3000, 3460, "
                            "4000, 4800, 6300)"}
    assert no_network == {"error": "dust removal: the network is not on the "
                                   "GPU"}
    assert other["error"].startswith("dust.bin is not the dust network "
                                     "this page was measured with (SHA-256 ")
    assert no_gpu == {"error": "dust removal: the GPU gave no buffer of "
                               "1205008 bytes"}
    assert rows == end == {"error": "dust removal: this frame's cleaner is "
                                    "closed"}


@needs_cc
@needs_wasm
def test_wasm_keymaps_op(wasm):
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
def test_wasm_view_maps_are_plain_affines_in_the_pages_slots(wasm):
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
    assert view["toScreen"] == {"fromX": 0, "fromY": 0, "by": 1,
                                "m": [0, -k, k, 0], "scale": 1,
                                "toX": 330.5 - (0 * 1000 + -k * 490),
                                "toY": 500 - (k * 1000 + 0 * 490)}
    assert view["toStrip"] == {"fromX": 0, "fromY": 0, "by": 1,
                               "m": [0, 1 / k, -1 / k, 0], "scale": 1,
                               "toX": 1000 - (0 * 330.5 + 1 / k * 500),
                               "toY": 490 - (-1 / k * 330.5 + 0 * 500)}
    assert short == {"error": "the view takes 13 numbers"}


@needs_cc
@needs_wasm
def test_wasm_texts_ops(wasm):
    clock = [2026, 3, 7, 9, 5, 0]
    edge = {"blocks": [{"mm": [10, 12.5], "at": [1.5, 2], "spread": 12.25,
                        "verdict": "out"}, {"mm": [0, 5], "verdict": "in"}],
            "low": -0.04, "high": 9.96}
    dng, day, said, calib, note, boot, none, holder = worker_ops(wasm, [
        ["dngText", [{"holder": "35mm", "ppi": "3200", "bin": "", "scan": "s",
                      "emulsion": "e", "frame": 12}, clock]],
        ["day", [clock]],
        ["edgeSaid", ["frame 3", edge]],
        ["calibrationSaid", [{"bucket": 3200, "median": -120, "dof95": 42.5,
                              "warn": 1}, 0]],
        ["redetectSaid", [{"n": [4], "shift": [1.25, -0.75]}]],
        ["focusmapBoot", ["garbage", {"state": "corrupt"}]],
        ["holderDecideEnd", ["auto", "END lines=3"]],
        ["holderDecideEnd", ["auto", "END holder_code=zz"]]])
    assert dng == {"description": "holder=35mm ppi=3200 bin= scan=s "
                   "emulsion=e frame=12", "date": "2026:03:07 09:05:00"}
    assert day == 20260307
    assert said == {"said": ["frame 3: the edge looks softer than usual: "
                             "focus may have drifted"],
                    "marks": [[1.5, 2]]}
    assert calib == "focus has drifted: calibrate focus"
    assert note == "your frames were kept"
    assert boot == ("the scanner's focus settings were damaged: the next "
                    "scan rebuilds them")
    assert none is None
    assert holder == {"error": "holder_code: 4 hex digits, none or unclear"}



@needs_cc
@needs_wasm
def test_wasm_words_ops(wasm):
    end = list(b"crop=0 kept=1 wanted=1")
    tail = [5, 0, 0, 0, 0, len(end), 0, 0, 0] + end
    calls_with_bytes_as_uint8arrays_js = PAGE_WORKER_CALLS_IN_NODE_JS.replace(
        "for (const [op, args] of JSON.parse(calls))",
        "for (const [op, args] of JSON.parse(calls).map(([o, a]) => "
        "[o, a.map(x => x && x.bytes ? new Uint8Array(x.bytes) : x)]))")
    r = subprocess.run([NODE, "-e", calls_with_bytes_as_uint8arrays_js,
                        str(ROOT / "quixote" / "www" / "ftweb.js"),
                        str(wasm.page_with_cpu_noise_reduction_for_node),
                        json.dumps([
        ["microcodeStatus", ['{"scanner":"loader","stored":null,'
                             '"state":"idle","error":null}']],
        ["microcodeSent", [409, "{}"]],
        ["microcodePicked", [{"bytes": [1, 2]}, "a.bin"]],
        ["spoolEndsWhole", [{"bytes": tail}]],
        ["spoolEndsWhole", [{"bytes": tail[:-1]}]]])],
                       capture_output=True, text=True)
    assert r.returncode == 0, r.stderr
    mc, sent, picked, whole, torn = json.loads(r.stdout)
    assert (mc["needed"], mc["version"]) == (True, "none stored")
    assert sent["refusal"] == ("the scanner is busy (a scan): try again "
                               "when it is done")
    assert picked["result"] == "size"
    assert picked["refusal"].startswith("a.bin is 2 bytes, not 65536 ")
    assert (whole, torn) == (True, False)


SCAN_LOG_GOLDEN = bytes.fromhex(
    "76646c6f6700010a020701ccf6b1baaa34010a666f6375732e63726f7001056672616d65"
    "01066f6666736574010973686172706e65737303050003010203100f00008203850404f4"
    "6e2c280ccac43f010c666f6375732e63686f73656e030404020102110780050102820361"
    "020702a08db2baaa34010d6672616d652e6465636964656401056672616d650102746f01"
    "026f6b030500030102030109636f6e6669726d656410081301030282050402")
SCAN_LOG_GOLDEN_JSON_LINES = (
    '{"id":"1.1","t":1798103137100,"topic":"focus.crop","frame":2,'
    '"offset":-259,"sharpness":0.162416}\n'
    '{"id":"1.2","t":1798103137420,"topic":"focus.chosen","frame":2,'
    '"offset":-49,"cause":["1.1"]}\n'
    '{"id":"2.1","t":1798103139990,"topic":"frame.decided","frame":2,'
    '"to":"confirmed","ok":true,"cause":["1.2"]}\n')


@needs_cc
@needs_wasm
def test_worker_reads_a_scan_log(wasm):
    calls_with_bytes_as_uint8arrays_js = PAGE_WORKER_CALLS_IN_NODE_JS.replace(
        "for (const [op, args] of JSON.parse(calls))",
        "for (const [op, args] of JSON.parse(calls).map(([o, a]) => "
        "[o, a.map(x => x && x.bytes ? new Uint8Array(x.bytes) : x)]))")
    golden = {"bytes": list(SCAN_LOG_GOLDEN)}
    r = subprocess.run([NODE, "-e", calls_with_bytes_as_uint8arrays_js,
                        str(ROOT / "quixote" / "www" / "ftweb.js"),
                        str(wasm.page_with_cpu_noise_reduction_for_node),
                        json.dumps([
        ["logRead", [golden]],
        ["logIndex", [golden]],
        ["logRead", [{"bytes": list(b"not a log at all")}]]])],
                       capture_output=True, text=True)
    assert r.returncode == 0, r.stderr
    lines, index, refused = json.loads(r.stdout)
    assert lines == SCAN_LOG_GOLDEN_JSON_LINES
    assert index["whole_bytes"] == 175
    assert index["last_block"] == 2
    assert index["end"] == "whole"
    assert index["frames"]["2"] == {"focus.crop": "1.1",
                                    "focus.chosen": "1.2",
                                    "frame.decided": "2.1"}
    assert refused == {"error": "not a scan log"}



@needs_cc
@needs_wasm
def test_wasm_library_view_ops(wasm):
    scan = {"created": "2026-11-26T10:00:00", "emulsion": "generic-neg",
            "paper": "", "ppi": 1730, "proxy": "raw/strip.dng",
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
                                     "access, or Choose other location…")
    assert words["card"]["allow_hidden"] is False
    assert words["viewer"] == {"words": {"text": "lib: the browser refused "
                                         "access: Allow access",
                                         "bad": True}, "allow": True}
    lib_js = (ROOT / "quixote" / "www" / "library.js").read_text()
    m = re.search(r'const LIB_NO_API =((?:\s*"[^"]*"\s*\+?)+);', lib_js)
    assert no_api["card"]["text"] == "".join(
        json.loads(part) for part in re.findall(r'"[^"]*"', m[1]))
    assert look == {"proxy": "missing", "unknown": ["x"],
                    "frames": [{"n": 1, "raw": "ok", "out": "not rendered"}]}
    assert (frame["jpg_path"], frame["thumb_name"]) == ("out/01_2.jpg",
                                                        "01_2.jpg")
    assert "jpg" not in frame and "thumb" not in frame
    assert size["why"] == ("raw/01_2.dng is 8 bytes, scan.json recorded 9: "
                           "it changed since the scan")
    assert fit == {"width": 1600, "height": 1200, "edge": 1200}
    assert name == "2026-11-26_010"



FIRST_FRAME, OTHER_FRAME = 1, 3
SPEC = {"planned": [1, 2, 3, 4, 5, 6], "some": 1, "ppi": {},
        "scan_ppi": 2000, "px": [[2000, 2000]], "focus_probe": {},
        "focus_probe_on": 0}


@pytest.fixture(scope="module")
def preview(tmp_path_factory):
    return write_synthetic_preview(tmp_path_factory.mktemp("preview"))


def plan_worker_ops(wasm, preview, specs, then):
    calls = [["focusmapUse", ["24x217"]]]
    for spec in specs:
        calls += [["planFrames", [spec]], *then]
    return worker_ops(wasm, calls, preview=preview)[1:]


def task_of_frame(tasks, n):
    return next(t["task"] for t in tasks if n in t["task"]["frames"])


def plan_texts_and_tasks(wasm, preview, specs):
    said = plan_worker_ops(wasm, preview, specs, [["tasks", ["webtest"]]])
    return [(said[i]["text"], said[i + 1]) for i in range(0, len(said), 2)]


def estimates_of(wasm, preview, n, texts, before=()):
    calls = [["focusmapUse", ["24x217"]], *before]
    calls += [["frameEstimate", [text, n]] for text in texts]
    return worker_ops(wasm, calls, preview=preview)[len(calls) - len(texts):]


def frame_estimates(wasm, preview, n, *specs):
    planned = plan_texts_and_tasks(wasm, preview, specs)
    estimates = estimates_of(wasm, preview, n, [text for text, _ in planned])
    return [(e, tasks) for e, (_, tasks) in zip(estimates, planned)]


def spec_at(ppi, **choices):
    longest_mm = max(length for _, length in PREVIEW_FRAMES_START_LENGTH_MM)
    return dict(SPEC, scan_ppi=ppi, px=[[ppi, round(longest_mm / 25.4 * ppi)]],
                **choices)


@needs_cc
@needs_wasm
def test_tasks_at_1x_keep_their_names(wasm, preview):
    plain, fast = [tasks for _, tasks in plan_texts_and_tasks(
        wasm, preview, [SPEC, dict(SPEC, fastest={"3": 1})])]
    assert [t["name"] for t in plain] == ["w01.02.03.04.05.06_h79f0d17f"]
    assert [t["name"] for t in fast] == \
        ["w01.02_h6490e245", "w03_hc1885fc9", "w04.05.06_hb9eaadb0"]
    assert all("exposure" not in t["task"] for t in plain + fast)


@needs_cc
@needs_wasm
def test_dmax_at_3460_scans_at_1_7x_and_fast_as_before(wasm, preview):
    n = OTHER_FRAME
    [(_, dmax), (_, fast)] = plan_texts_and_tasks(
        wasm, preview, [spec_at(3460),
                        spec_at(3460, fastest={str(k): 1 for k in range(1, 7)})])
    slowed, stock = task_of_frame(dmax, n), task_of_frame(fast, n)
    assert (slowed["window"], slowed["window"]["bin"]) == (stock["window"], 1)
    assert slowed["frames"] == stock["frames"] and len(slowed["frames"]) > 1
    assert slowed["exposure"] == 170 and "exposure" not in stock
    assert slowed["name"] != stock["name"]
    assert list(slowed) == ["strip", "kind", "name", "window", "focus",
                            "frames", "then", "holder", "exposure"]


SECONDS_THE_EXPOSURE_LEAVES_ALONE = 10


@needs_cc
@needs_wasm
@pytest.mark.parametrize("ppi, exposure", [(2000, 100), (2450, 120),
                                           (3000, 145), (3460, 170),
                                           (4000, 157), (4800, 131)])
def test_the_estimate_is_of_the_exposure_in_the_task(wasm, preview, ppi,
                                                     exposure):
    n = OTHER_FRAME
    planned = plan_texts_and_tasks(wasm, preview, [spec_at(ppi)])
    [(text, tasks)] = planned
    task = task_of_frame(tasks, n)
    assert task["window"]["bin"] == 1
    assert task.get("exposure", 100) == exposure
    fast_text = text.replace("scan = ", "fastest = yes\nscan = ")
    [with_preview, stock] = estimates_of(wasm, preview, n, [text, fast_text])
    [without_preview] = estimates_of(wasm, None, n, [text])
    assert without_preview == with_preview
    slowed_part, stock_part = [e["seconds"] - SECONDS_THE_EXPOSURE_LEAVES_ALONE
                               for e in (with_preview, stock)]
    assert slowed_part / stock_part == pytest.approx(exposure / 100, abs=0.005)


@needs_cc
@needs_wasm
def test_frame_estimate_follows_the_switch(wasm, preview):
    [(dmax, _), (fast, _)] = frame_estimates(
        wasm, preview, FIRST_FRAME, SPEC, dict(SPEC, fastest={"1": 1}))
    assert list(dmax) == ["seconds"]
    assert 0 < fast["seconds"] < dmax["seconds"]


@needs_cc
@needs_wasm
def test_frame_estimate_reads_the_scans_plan_not_the_last_batch(
        wasm, preview):
    [(whole, _)] = plan_texts_and_tasks(wasm, preview, [SPEC])
    batch = ["planFrames", [dict(SPEC, planned=[FIRST_FRAME])]]
    alone, = estimates_of(wasm, preview, OTHER_FRAME, [whole])
    after_the_batch, = estimates_of(wasm, preview, OTHER_FRAME,
                                    [whole], before=[batch])
    assert alone["seconds"] > 0
    assert after_the_batch == alone


@needs_cc
@needs_wasm
def test_frame_estimate_unplanned_is_null(wasm, preview):
    [(skipped, _)] = frame_estimates(wasm, preview, 4,
                                     dict(SPEC, planned=[1, 2, 3, 5, 6]))
    assert skipped == {"seconds": None}


@pytest.fixture(scope="module")
def sancho(tmp_path_factory):
    r = run_make("-C", SANCHO_POSIX, "ftwebd_simulated")
    assert r.returncode == 0, r.stdout + r.stderr
    s = sancho_fake(SANCHO_POSIX / "ftwebd_simulated",
                    tmp_path_factory.mktemp("sancho"))
    s.claim()
    yield s
    s.close()


@needs_cc
@needs_wasm
def test_sancho_takes_the_slowed_dmax_tasks(wasm, preview, sancho):
    planned = plan_texts_and_tasks(
        wasm, preview, [spec_at(ppi) for ppi in (2450, 3000, 3460, 4000)])
    for _, tasks in planned:
        for task in tasks:
            assert task["task"]["exposure"] > 100
            code, said = sancho.req("POST", "/api/tasks", task["task"])
            assert code == 202, said


@needs_cc
@needs_wasm
def test_a_plan_past_every_bin_has_no_window(wasm, preview):
    [planned] = plan_worker_ops(wasm, preview, [SPEC], [])
    text = re.sub(r"\nppi = [\d.]+", "\nppi = 7000", planned["text"])
    text = re.sub(r"\nbin = \d+", "\nbin = 0", text)
    tasks, estimate = worker_ops(wasm, [
        ["focusmapUse", ["24x217"]], ["planLoad", [text]],
        ["tasks", ["webtest"]], ["frameEstimate", [text, FIRST_FRAME]]],
        preview=preview)[2:]
    assert tasks == {"error": "tasks: no bin for 7000 ppi"}
    assert estimate == {"seconds": None}


PLAN_AT_6300_HALF_A_MM_ACROSS = """[strip]
holder = 24x217
film = negative
focus = per-frame
target_px = 8929
every_frame_at_strip_ppi = no

[frame 1]
type = full
include = yes
ppi = 6300
bin = 1
window = 10.000 0.500 36.000 24.000
done = no
scan = 1
"""


@needs_cc
@needs_wasm
def test_a_frame_half_a_mm_across_at_6300_is_cut_to_the_ccd(wasm):
    text = PLAN_AT_6300_HALF_A_MM_ACROSS
    tasks = worker_ops(wasm, [
        ["focusmapUse", ["24x217"]], ["job", [text]], ["planLoad", [text]],
        ["tasks", ["webtest"]]])
    assert isinstance(tasks[3], list), tasks
    tasks = tasks[3]
    [task] = tasks
    window = task["task"]["window"]
    assert (window["ppi"], window["bin"]) == (6300, 1)
    assert window["x"] == pytest.approx(810, abs=5)
    assert task["cut"] == ["scan: frame 1 at 0.5..24.5 mm: 0.30 mm at the "
                           "near edge is past the CCD at 6300 ppi"]
    moved = text.replace("10.000 0.500", "10.000 4.000")
    [inside] = worker_ops(wasm, [
        ["focusmapUse", ["24x217"]], ["job", [moved]],
        ["planLoad", [moved]], ["tasks", ["webtest"]]])[3]
    assert "cut" not in inside


@needs_cc
@needs_wasm
def test_wasm_plan_ops(wasm):
    job = PREVIEW_JOB.read_text()
    spec = {"planned": [2, 1], "some": 1,
            "ppi": {}, "scan_ppi": 1000, "px": [[1000, 1500]],
            "focus_probe": {"2": 1}, "focus_probe_on": 0}
    (_, plan, frames, fast, none, dofs, band, replay, twice, names,
     prefixed_names, cut) = worker_ops(wasm, [
        ["job", [job]],
        ["plan", [[1500, 1500, 0, 0, 0, 0], [0, 1, 0, 0, 0, 0]]],
        ["planFrames", [spec]],
        ["planFrames", [dict(spec, fastest={"1": 1})]],
        ["planFrames", [dict(spec, planned=[])]],
        ["planDofs", [None]],
        ["probeBand", [1730, 2, 0, 0, 1000, 2000, 3000, 4000]],
        ["probeReplay", [[[0, 0.1], [10, None]]]],
        ["probeReplay", [[[0, 0.1], [0, 0.2]]]],
        ["frameNames", ["", 7]],
        ["frameNames", ["2_", 13]],
        ["splitCut", [10, 20, 0, 1, 12, 1]]])
    assert frames == plan and "text" in plan and none is None

    def frame_1(text):
        return text.split("[frame 1]")[1].split("[frame")[0]

    def bin_of(text):
        return int(re.search(r"\nbin = (\d+)", frame_1(text))[1])
    assert "fastest = yes" in frame_1(fast["text"])
    assert "fastest = " not in frame_1(plan["text"])
    assert bin_of(fast["text"]) > bin_of(plan["text"])
    assert band == {"y0": 129, "ny": 287, "x0": 68, "nx": 204}
    assert replay is None and twice == {"error": "focus probe: an offset twice"}
    assert names["names"][:2] == ["07", "07_2"] and len(names["names"]) == 999
    assert names["full"] == "library: too many 07 files"
    assert prefixed_names["names"][:3] == ["2_13", "2_13_2", "2_13_3"]
    assert prefixed_names["full"] == "library: too many 2_13 files"
    assert cut == 12
    task = {"name": "w01_h0badf00d", "source": "offset", "scan": 4,
            "skipped": 1, "keys": "k",
            "task": {"name": "w01_h0badf00d", "frames": [1],
                     "window": {"ppi": 1000, "bin": 2}}}
    [p, skip, step, waits, foreign] = worker_ops(wasm, [
        ["planTask", [{"task": task, "open": [], "wins": [task["name"]],
                       "rescan": 1, "dofs": {"1": 30}, "asked": [1]}]],
        ["planTask", [{"task": task, "open": [task["name"]], "wins": [],
                       "rescan": 0, "dofs": {}, "asked": [1]}]],
        ["probeStep", [json.dumps({"sweep": [-10, 10], "more": [30],
                                   "crops": 3, "measured": 1})]],
        ["probeStep", [json.dumps({"sweep": [-10, 10], "more": [],
                                   "crops": 2, "measured": 2})]],
        ["probeStep", [json.dumps({"sweep": None, "crops": 1,
                                   "measured": 0})]]])
    assert skip is None
    assert step == {"measure": [[2, 10], [3, 30]]}
    assert waits == {"measure": []}
    assert foreign["error"].startswith("its focus probe waits for an answer")
    assert p["record"]["name"] == p["record"]["body"]["name"] == \
        "w01_h0badf00d_g1"
    assert p["record"]["dof"] == 30 and p["record"]["lean"] == 1
    assert p["say"] == "frame 1: using focus map."
    assert p["focus"] == {"offset": 4, "scale": 2000, "source": "offset",
                          "ccd": None, "lens": None, "expected": 4,
                          "peak": None, "top": None, "crops": [],
                          "check": None}
    assert isinstance(dofs, dict)



@needs_cc
@needs_wasm
def test_wasm_scan_change_ops(wasm):
    new, raw, read, out, printed, state, unknown = worker_ops(wasm, [
        ["scanNew", [{"created": [2026, 12, 1, 9, 5, 0], "sancho": "0.9",
                      "holder": "auto", "ppi": 1730, "jpeg": True,
                      "emulsion": "generic-neg"}]],
        ["scanChange", [[{"n": 2, "raw": {"file": "raw/02.dng"},
                          "failed": "x"}],
                        {"op": "raw", "n": 2, "base": "02_2", "bytes": 9,
                         "sha256": "s", "task": 7, "boot": 1, "columns": 4,
                         "rows": 3}]],
        ["scanDecode", [[{"n": 2, "decision": "confirmed", "ppi": None,
                          "focus_probe": 1, "dust": True, "detail": {},
                          "raw": {"boot": 1, "task": 7},
                          "failed": None}]]],
        ["scanOut", [{"base": "02", "libft": "1", "emulsion": "s",
                      "paper": "", "cmyd": [0, 0, 0, 0], "rotate": 0,
                      "detail": {"nr_sensor": 1}}]],
        ["printFrom", [{"emulsion": "generic-neg", "paper": "", "frames": [
            {"n": 3, "cmyd": [0, 0, 0, 0], "tone": [1, -2, 3, -4],
             "rotate": 90, "name": "x"}]}]],
        ["printState", []],
        ["printFrom", [{"emulsion": "nope", "frames": []}]]])
    assert list(new) == ["schema", "created", "versions", "holder", "ppi",
                         "jpeg", "emulsion", "paper", "proxy", "detected",
                         "job", "focus", "frames"]
    assert (new["schema"], new["created"], new["versions"]["sancho"]) == \
        (11, "2026-12-01T09:05:00", "0.9")
    assert raw == {"frames": [{"n": 2, "raw": {
        "file": "raw/02_2.dng", "bytes": 9, "sha256": "s", "task": 7,
        "boot": 1, "columns": 4, "rows": 3}, "failed": None}],
        "gone": ["raw/02.dng"],
        "film": False}
    assert (read["dec"], read["focus_probe"], read["ledger"], read["landed"]) == \
        ({"2": "confirmed"}, {"2": 1}, [[1, 7, 2]], [2])
    assert (out["file"], out["thumb"], out["dust"]) == \
        ("out/02.jpg", "out/thumbs/02.jpg", False)
    assert printed is None
    assert state == [{"n": 3, "cmyd": [0, 0, 0, 0], "tone": [1, -2, 3, -4],
                      "rot": 90, "name": "x"}]
    assert unknown == {"error": "not an emulsion"}



@needs_cc
@needs_wasm
def test_wasm_queue_op(wasm):
    page = {"frames": [1, 2], "dec": {"1": "confirmed"}, "landed": [],
            "rescan": [], "scanning": [], "failed": [],
            "tasks": [{"id": 3, "kind": "scan", "state": "queued",
                       "closed": False, "frames": [1]}]}
    step = {"q": {"boot": 1, "rev": 2, "tasks": [
                {"id": 5, "strip": "t", "state": "running"}]},
            "last": {"boot": 1, "rev": 1}, "live": [3], "strip": "s",
            "review": True, "control": True, "reviewed": "s", "full": 1,
            "tasks": page["tasks"], "kept": [], "now": 5}
    post = dict(page, dec={"1": "confirmed", "2": "confirmed",
                           "3": "confirmed"}, rescan=[3], todo=[1, 2, 3])
    table, acts, refused, groups = worker_ops(wasm, [
        ["queue", ["table", json.dumps(page)]],
        ["queue", ["step", json.dumps(step)]],
        ["queue", ["nearest", '{"frames": [], "f": [0, 1]}']],
        ["queue", ["post", json.dumps(post)]]])
    assert groups == [{"frames": [3], "rescan": 1},
                      {"frames": [2], "rescan": 0}]
    assert table["state"] == {"1": "queued", "2": "pending"}
    assert table["job_left"] == "Scanning \u00b7 1 frame left"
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


@needs_cc
@needs_wasm
def test_wasm_writer_op(wasm):
    ended = [{"n": 1, "dng_done": 0, "done": 0, "dead": 0},
             {"n": 2, "dng_done": 1, "done": 0, "dead": 0},
             {"n": 3, "dng_done": 1, "done": 1, "dead": 0}]
    why = "the scan ended early"
    todo, chunk, end, stop, refused = worker_ops(wasm, [
        ["writer", ["todo", json.dumps({"frames": [3, 1, 2],
                                        "written": [1]})]],
        ["writer", ["chunk", json.dumps({"line_bytes": 1000})]],
        ["writer", ["end", json.dumps({"frames": ended})]],
        ["writer", ["stop", json.dumps({"halted": 0, "open": True,
                                        "frames_to_write": 1,
                                        "frames": [{"dead": 1}]})]],
        ["writer", ["chunk", "{}"]]])
    assert todo == [3, 2]
    assert chunk == {"bytes": 1048000}
    assert end == [{"act": "drop", "why": why},
                   {"act": "keep_dng", "why": why}, {"act": "leave"}]
    assert stop == {"stop": True}
    assert refused["error"].startswith("writer: line_bytes")


@needs_cc
@needs_wasm
def test_wasm_writer_fail_ops(wasm):
    stop, short, failed, said = worker_ops(wasm, [
        ["writer", ["fail", json.dumps({"said": "x", "stop_pressed": True})]],
        ["writer", ["fail", json.dumps({"said": "spool full"})]],
        ["writer", ["not_written", json.dumps({
            "short": True, "todo": [1, 2, 3], "begun": [1],
            "frames": [1, 2, 3], "why": "spool full"})]],
        ["writer", ["not_written", json.dumps({
            "short": True, "todo": [4, 5], "begun": [],
            "frames": [4, 5], "why": "spool full"})]]])
    assert stop == {"why": "stopped", "short": False}
    assert short == {"why": "spool full", "short": True}
    assert failed == {"failed": [2, 3], "say": ""}
    assert said == {"failed": [4, 5],
                    "say": "frames 4, 5: not written: spool full"}


@needs_cc
@needs_wasm
def test_wasm_scan_rules_op(wasm):
    sync = {"frames": [1, 2], "scan_ppi": 3200, "focus_probe_on": 1,
            "decision": {"2": "skipped"}, "ppi": {"2": 1600},
            "focus_probe": {"2": 0}, "fastest": {"2": True},
            "dust": {"1": True},
            "print": {"name": {"1": "a"}, "cmyd": {},
                      "tone": {"2": [0, 30, 0, 0]}, "rotate": {"2": 90}},
            "film": {"emulsion": "e", "paper": "p"}}
    facts, header, standard, proxy, synced, refused = worker_ops(wasm, [
        ["scanRules", ["facts", json.dumps({"scan": {
            "holder": {"choice": "120", "type": None}}})]],
        ["scanRules", ["header", json.dumps({
            "head": "px=800\nx=4\nbin=6\n", "px": 900})]],
        ["scanRules", ["header", json.dumps({"head": "cal_from=2\n",
                                             "px": 0})]],
        ["scanRules", ["proxy", json.dumps({"scan": {
            "holder": {"type": "35mm"}}, "id": "roll"})]],
        ["scanRules", ["sync", json.dumps(sync)]],
        ["scanRules", ["nothing", "{}"]]])
    assert facts["holder"] == "120" and facts["film"] == "neg"
    assert header == {"header": "px=800\nx=4\nbin=6\n"}
    assert standard == {"header": "px=666\nx=2\nbin=12\ncal_from=2\n"}
    assert proxy == {"words": {"holder": "35mm", "scan": "roll",
                               "emulsion": facts["emulsion"],
                               "preview": "strip"},
                     "file": "preview.dng", "proxy": "raw/preview.dng"}
    on = {"nr_sensor": 1, "nr_chroma": 2}
    assert synced == {"op": "sync", "frames": [
        {"n": 1, "ppi": 3200, "focus_probe": 1, "fastest": False,
         "hdr": False, "dust": True, "detail": on,
         "print": {"name": "a", "cmyd": [0, 0, 0, 0], "tone": [0, 0, 0, 0],
                   "rotate": 0}},
        {"n": 2, "decision": "skipped", "ppi": 1600, "focus_probe": 0,
         "fastest": True, "hdr": False, "dust": False, "detail": on,
         "print": {"cmyd": [0, 0, 0, 0], "tone": [0, 30, 0, 0], "rotate": 90}}],
        "film": {"emulsion": "e", "paper": "p"}}
    assert refused["error"] == "no scan rule nothing"


@needs_cc
@needs_wasm
def test_wasm_window_op(wasm):
    body = {"window": {"x": 100, "y": 2500, "w": 36000, "h": 24000,
                       "ppi": 3200, "bin": 1},
            "focus": {"sweep": [1, 2],
                      "crop": {"x": 200, "y": 3000, "w": 5000, "h": 800}}}
    probed = {"name": "w01.02_h0123abcd", "kind": "scan", "srv": "running",
              "bucket": 12, "src": "probe", "body": body}
    tasks = [{"name": "w01_h11111111", "task": {"frames": [1]}, "keys": "a"},
             {"name": "w02.03_h22222222", "task": {"frames": [2, 3]},
              "keys": "b"}]
    frames, none, follow, done, band, past, planned, refused = worker_ops(
        wasm, [
            ["window", ["frames", json.dumps({"name": "w02.05_h00000000"})]],
            ["window", ["frames", json.dumps({"name": "strip"})]],
            ["window", ["follow", json.dumps({"task": probed})]],
            ["window", ["follow", json.dumps({"task": dict(
                probed, name="w01_h0123abcd", srv="done")})]],
            ["window", ["band", json.dumps({
                "band": {"x0": 10, "nx": 200}, "px": 100, "bytes": 9600})]],
            ["window", ["band", json.dumps({
                "band": {"x0": 10, "nx": 20}, "px": 100, "bytes": 9000})]],
            ["window", ["planned", json.dumps({
                "name": "w02.03_h99999999_g1", "tasks": tasks})]],
            ["window", ["nothing", "{}"]]])
    assert frames == {"frames": [2, 5]} and none == {"frames": None}
    assert follow == {"frames": [1, 2],
                      "edge": {"bucket": 12, "along_mm": 2.5},
                      "probe_band": [3200, 1, 100, 2500, 200, 3000, 5000,
                                     800]}
    assert done == {"frames": [1], "edge": None, "probe_band": None}
    assert band == {"region": {"x0": 10, "nx": 90}}
    assert past == {"region": None}
    assert planned == {"planned": tasks[1], "same_name": False}
    assert refused["error"] == "no window call nothing"


WHITE_CLIPPED = ("White clipped, colours may be off. "
                 "Scan this frame again with Fast.")


@needs_cc
@needs_wasm
def test_the_white_check_of_a_slowed_scan(wasm):
    px = 4

    def calibration(white_dn):
        lines = [254] * 40 + [white_dn] * 30
        return list(struct.pack("<%dH" % (len(lines) * px * 3),
                                *(dn for dn in lines for _ in range(px * 3))))
    slowed, stock = ("px=%d\nppi=3460\nbin=1\nline_period=%d\n" % (px, byte)
                     for byte in (146, 2))
    clipped = calibration(15960)
    said = worker_ops(wasm, [
        ["whiteCheck", [calibration(9363), slowed]],
        ["whiteCheck", [calibration(15870), slowed]],
        ["whiteCheck", [clipped, slowed]],
        ["whiteCheck", [clipped, stock]],
        ["whiteCheck", [clipped, "px=4\n"]],
        ["whiteCheck", [clipped[:-1], slowed]],
        ["whiteCheck", [calibration(254), slowed]]])
    assert said[:5] == ["", "", WHITE_CLIPPED, "", ""]
    assert said[5] == {"error": "white check: the .txt's px does not fit "
                                "the .cal"}
    assert said[6] == {"error": "white check: 0 white lines (need 20)"}


@needs_cc
@needs_wasm
def test_wasm_page_rules_the_cli_shares(wasm):
    ended = [{"id": 1, "strip": "s", "name": "strip", "state": "done"},
             {"id": 2, "strip": "s", "name": "strip", "state": "running"},
             {"id": 3, "strip": "t", "name": "strip", "state": "failed"},
             {"id": 5, "strip": "s", "name": "strip", "state": "stopped"}]
    found = {"bucket": 7, "scan": -40,
             "found": {"peak": -25.5, "crops": 5, "width": None, "top": 0.8}}
    redo, thumb, opened, fell_back, film, no_cal, joined, found_line = \
        worker_ops(wasm, [
            ["queue", ["redo", json.dumps({"tasks": ended, "strip": "s",
                                           "name": "strip"})]],
            ["thumbPx", []],
            ["printOpen", [{"emulsion": "generic-neg", "frames": []}]],
            ["printOpen", [{"emulsion": "nope", "frames": []}]],
            ["printFilm", []],
            ["dmaxFresh", [[], "ppi=525\n", 0, "2026-12-09"]],
            ["edgeJoinStrip", ["s"]],
            ["focusmapFound", [found, 20261209]]])
    peak_line, emulsions = worker_ops(wasm, [
        ["focusmapPeak", [7, -25.5, 5, 14.5, 0, 0.8, 20261209]],
        ["emulsions", []]])
    quiet, = worker_ops(wasm, [
        ["dmaxFresh", [[], "ppi=3460\nbin=1\nline_period=146\n", 0,
                       "2026-12-09"]]])
    assert quiet == {"put": None, "why": ""}
    cal = [(index * 37) % 251 for index in range(666 * 6 * 4)]
    fresh, = worker_ops(wasm, [
        ["dmaxFresh", [cal, "ppi=525\n", 0, "2026-12-09"]]])
    measured, = worker_ops(wasm, [
        ["dmaxMeasure", [cal, "px=666\nx=2\nbin=12\nppi=525\n",
                         "2026-12-09"]]])
    if isinstance(measured, dict):
        assert fresh == {"put": None, "why": measured["error"]}
    else:
        assert fresh == {"put": measured, "why": ""}
    first_negative = next(e for e in emulsions if e["mode"] == "negative")
    assert redo == {"delete": [1, 5]}
    assert thumb == 512
    assert opened == {"why": "", "emulsion": None}
    assert fell_back == {"why": "not an emulsion",
                         "emulsion": first_negative["id"]}
    assert film["emulsion"] == first_negative["id"]
    assert no_cal == {"put": None, "why": "dmax: the .txt's px, ppi and "
                      "bin do not fit the .cal"}
    assert joined == {"error": "edge check: not begun"}
    assert found_line == peak_line


@needs_cc
@needs_wasm
def test_wasm_library_and_print_rules_the_cli_shares(wasm):
    scan = {"emulsion": "e", "frames": [
        {"n": 1, "cmyd": [1, 2, 3, 4], "tone": [5, 6, 7, 8], "rotate": 90,
         "raw": {"file": "raw/a.dng", "columns": None},
         "out": {"file": "out/old.jpg"}, "earlier": []}]}
    tasks = [{"strip": "s", "kind": "scan", "state": "done"},
             {"strip": "s", "kind": "preview", "state": "queued"}]
    (listed, missing, sizes, out, turn, refusal, free, detail_on,
     detail_off, reset, name, names, unknown) = worker_ops(wasm, [
        ["libraryRules", ["listed", json.dumps(
            {"names": ["a.jpg", "a.jpg.crswap", "scans"]})]],
        ["libraryRules", ["missing", "{}"]],
        ["libraryRules", ["sizes", "{}"]],
        ["libraryRules", ["out", json.dumps(
            {"scan": scan, "n": 1, "file": "out/a.jpg",
             "thumb": "out/thumbs/a.jpg", "libft": "v"})]],
        ["libraryRules", ["turn", json.dumps(
            {"orientation": 6, "width": 30, "height": 20})]],
        ["queue", ["deleteRefusal", json.dumps(
            {"strips": ["s"], "tasks": tasks})]],
        ["queue", ["deleteRefusal", json.dumps(
            {"strips": ["s"], "tasks": tasks[:1]})]],
        ["printRules", ["detail", json.dumps({"on": True})]],
        ["printRules", ["detail", json.dumps({"on": False})]],
        ["printRules", ["reset", "{}"]],
        ["printRules", ["name", json.dumps(
            {"strip": "roll", "n": 3, "typed": " roll_frame03 "})]],
        ["printRules", ["names", json.dumps(
            {"strip": "s", "frames": [1, 100]})]],
        ["printRules", ["nothing", "{}"]]])
    out_record = {"file": "out/a.jpg", "thumb": "out/thumbs/a.jpg",
                  "libft": "v", "emulsion": "e", "cmyd": [1, 2, 3, 4],
                  "tone": [5, 6, 7, 8], "rotate": 90, "detail": {}}
    recorded, = worker_ops(wasm, [
        ["libraryRules", ["record", json.dumps(
            {"read": {"state": "ok", "why": "", "scan": scan}, "n": 1,
             "out": out_record, "raw": {"columns": 30, "rows": 20},
             "review_holds": False})]]])
    assert listed == {"names": ["a.jpg", "scans"]}
    assert missing == {"state": "broken", "why": "no scan.json",
                       "scan": None}
    assert sizes == {"render_band_rows": 64, "look_band_rows": 256,
                     "look_long_side_px": 2048}
    assert out == out_record
    assert turn == {"transform": [0, 1, -1, 0, 20, 0]}
    assert refusal == {
        "why": "s has a preview queued: stop it first"}
    assert free == {"why": ""}
    assert detail_on == {"nr_sensor": 1, "nr_chroma": 2}
    assert detail_off == {"nr_sensor": 0, "nr_chroma": 0}
    assert reset == {"cmyd": [0, 0, 0, 0], "tone": [0, 0, 0, 0], "detail": detail_on,
                     "dust": False}
    assert name == {"name": "", "auto": "roll_frame03"}
    assert names == {"auto": ["s_frame01", "s_frame100"]}
    assert unknown["error"] == "no print rule nothing"
    frame = recorded["scan"]["frames"][0]
    assert recorded["why"] == "" and recorded["change"] is None
    assert frame["out"] == out_record and frame["earlier"] == ["out/old.jpg"]
    assert frame["raw"] == {"file": "raw/a.dng", "columns": 30, "rows": 20}


ENGINE_EXPORTS_IN_NODE_JS = r"""
(async () => {
  const fs = require("fs");
  const [wasmPath, body, data, holders] = process.argv.slice(1);
  let M;
  const enc = new TextEncoder(), dec = new TextDecoder();
  const wasi = {
    fd_write(fd, iov, n, nw) {
      const v = new DataView(M.buffer);
      let k = 0;
      for (let i = 0; i < n; i++) k += v.getUint32(iov + i * 8 + 4, true);
      v.setUint32(nw, k, true);
      return 0;
    },
    fd_close: () => 0,
    fd_seek: () => 70,
    clock_time_get(id, prec, at) {
      new DataView(M.buffer).setBigUint64(at, 0n, true);
      return 0;
    },
  };
  const { instance } = await WebAssembly.instantiate(
    fs.readFileSync(wasmPath), { wasi_snapshot_preview1: wasi });
  const X = instance.exports;
  M = X.memory;
  if (X._initialize) X._initialize();
  const w = X.ftw_new();
  const u8 = () => new Uint8Array(M.buffer);
  const bytes = (b) => {
    const p = X.ftw_alloc(b.length + 1);
    u8().set(b, p);
    u8()[p + b.length] = 0;
    return [p, b.length];
  };
  const s = (t) => bytes(enc.encode(t));
  const typed = (T, a) => {
    const p = X.ftw_alloc(Math.max(1, a.length) * T.BYTES_PER_ELEMENT);
    new T(M.buffer, p, a.length).set(a);
    return [p, a.length];
  };
  const f64 = (a) => typed(Float64Array, a);
  const i32 = (a) => typed(Int32Array, a);
  const u16 = (a) => typed(Uint16Array, a);
  const cstr = (p) => {
    const m = u8();
    let e = p;
    while (m[e]) e++;
    return dec.decode(m.subarray(p, e));
  };
  const err = () => cstr(X.ftw_error(w));
  if (holders && X.ftw_holders_load(w, ...s(holders)) < 0)
    throw new Error(err());
  const out = () => u8().slice(X.ftw_out(w),
                               X.ftw_out(w) + X.ftw_out_len(w));
  const text = () => dec.decode(out());
  const json = () => JSON.parse(text());
  const u16Out = () => Array.from(new Uint16Array(out().buffer));
  const file = (path) => bytes(fs.readFileSync(path));
  const ftwText = () => cstr(X.ftw_text(w));
  const fieldsJson = () => JSON.parse(cstr(X.ftw_fields(w)));
  const run = new Function("X", "w", "s", "f64", "i32", "u16", "err",
    "text", "json", "u16Out", "data", "out", "file", "ftwText",
    "fieldsJson", body);
  console.log(JSON.stringify(run(X, w, s, f64, i32, u16, err, text, json,
                                 u16Out, JSON.parse(data), out, file,
                                 ftwText, fieldsJson)));
})().then(() => process.stdout.write("", () => process.exit(0)), e => {
  console.error(e.stack || e.message);
  process.exit(1);
});
"""


def engine_exports(wasm, body_js, data=None, holders=SCAN_SERVER_HOLDERS):
    r = subprocess.run([NODE, "-e", ENGINE_EXPORTS_IN_NODE_JS,
                        str(wasm.page_with_cpu_noise_reduction_for_node),
                        body_js, json.dumps(data), holders],
                       capture_output=True, text=True)
    assert r.returncode == 0, r.stderr
    return json.loads(r.stdout)


REFUSED = -1


@needs_cc
@needs_wasm
def test_engine_a_refused_call_returns_minus_1_and_ftw_error_says_why(wasm):
    assert engine_exports(wasm, """
        return [X.ftw_print_new(w, s("no-such-stock")[0]), err()];""") == \
        [REFUSED, "not an emulsion"]


@needs_cc
@needs_wasm
def test_engine_out_is_valid_until_the_next_call_that_fills_it(wasm):
    after_version, after_refusal, after_int_answer, after_holders = \
        engine_exports(wasm, """
        X.ftw_version(w);
        const a = text();
        X.ftw_print_new(w, s("no-such-stock")[0]);
        const b = text();
        X.ftw_print_new(w, s("generic-neg")[0]);
        X.ftw_print_rotation(w, 1);
        const c = text();
        X.ftw_holders(w);
        return [a, b, c, json()[0].name];""")
    assert after_version == after_refusal == after_int_answer == \
        "1.0.0-alpha1"
    assert after_holders == "24x217"


@needs_cc
@needs_wasm
def test_engine_version_is_the_libft_release(wasm):
    assert engine_exports(wasm, "return [X.ftw_version(w), text()];") == \
        [0, "1.0.0-alpha1"]


@needs_cc
@needs_wasm
def test_engine_emulsions_and_papers_json_keys(wasm):
    emulsions, papers = engine_exports(wasm, """
        X.ftw_emulsions(w);
        const e = json();
        X.ftw_papers(w);
        return [e, json()];""")
    film_modes = {"negative", "slide", "bw"}
    assert all(list(e) == ["id", "name", "mode", "papers"]
               for e in emulsions)
    assert {e["mode"] for e in emulsions} == film_modes
    assert all(list(p) == ["id", "name", "modes"] for p in papers)
    assert {m for p in papers for m in p["modes"]} == film_modes


@needs_cc
@needs_wasm
def test_engine_an_emulsion_with_papers_prints_on_those_of_its_mode_only(
        wasm):
    own, on_its_mode, on_another, slide_on_paper = engine_exports(wasm, """
        X.ftw_print_new(w, s("kodak-portra-160")[0]);
        const own = [X.ftw_print_paper(w, s("")[0]), text()];
        const mine = [X.ftw_print_paper(w, s("kodak-endura")[0]), text()];
        const other = [X.ftw_print_paper(w, s("ilfochrome")[0]), err()];
        X.ftw_print_new(w, s("generic-slide")[0]);
        return [own, mine, other,
                [X.ftw_print_paper(w, s("kodak-endura")[0]), err()]];""")
    assert own == [0, ""]
    assert on_its_mode == [0, "kodak-endura"]
    assert on_another == [REFUSED, "Ilfochrome Classic prints slides; "
                          "kodak-portra-160 is colour negative"]
    assert slide_on_paper == [REFUSED, "generic-slide prints on its own "
                              "only (no papers)"]


@needs_cc
@needs_wasm
def test_engine_resolution_is_36_mm_at_its_ppi(wasm):
    rc, resolutions = engine_exports(wasm, """
        const [ppis] = f64([1730, 6300]);
        return [X.ftw_resolutions(w, ppis, 2), json()];""")
    assert rc == 0
    assert [r["px"] for r in resolutions] == \
        [round(36 / 25.4 * r["ppi"]) for r in resolutions]


@needs_cc
@needs_wasm
def test_engine_resolution_without_a_measurement_has_null_dmax(wasm):
    assert engine_exports(wasm, """
        const [ppis] = f64([1730]);
        X.ftw_resolutions(w, ppis, 1);
        return json();""") == [{"ppi": 1730, "px": 2452,
                                "dmax": None}]


@needs_cc
@needs_wasm
def test_engine_resolution_no_bin_reaches_is_refused(wasm):
    assert engine_exports(wasm, """
        const [ppis] = f64([100]);
        return [X.ftw_resolutions(w, ppis, 1), err()];""") == \
        [REFUSED, "100 ppi: out of the optics' range"]


@needs_cc
@needs_wasm
def test_engine_holders_json_keys(wasm):
    holders = engine_exports(wasm, """
        X.ftw_holders_load(w, ...s(data));
        X.ftw_holders(w);
        return json();""", SCAN_SERVER_HOLDERS, holders="")
    assert [list(h) for h in holders] == [["name", "label"], ["name", "label"]]
    assert [h["name"] for h in holders] == ["24x217", "3x6x6"]
    assert all(h["label"] for h in holders), holders


def holders_after_a_load_of(wasm, refused_text):
    return engine_exports(wasm, """
        const answer = [X.ftw_holders_load(w, ...s(data)), err()];
        X.ftw_holders(w);
        return [answer, json().map(h => h.name)];""", refused_text)


SERVED_24X217 = json.loads(SCAN_SERVER_HOLDERS)["24x217"]


@needs_cc
@needs_wasm
@pytest.mark.parametrize("text, reason", [
    ('{"24x217": %s, "24x217": %s}' % (json.dumps(SERVED_24X217),
                                       json.dumps(SERVED_24X217)),
     "holders: a holder named twice"),
    (json.dumps({"h%d" % n: SERVED_24X217 for n in range(17)}),
     "holders: 17 holders, 16 at most"),
    ("[]", "holders: not the scan server's holder list"),
    ('{"24x217": 7}', "holders: a holder is neither its file nor a text"),
    (json.dumps({"no such holder!": SERVED_24X217}),
     'holders: "no such holder!" is not a holder id'),
    (json.dumps({"h" * 40: SERVED_24X217}),
     'holders: "%s" is not a holder id' % ("h" * 40)),
], ids=["an-id-twice", "seventeen", "not-an-object", "a-number",
        "not-an-id", "an-id-too-long"])
def test_engine_holders_load_refused_keeps_the_holders_it_had(
        wasm, text, reason):
    answer, names = holders_after_a_load_of(wasm, text)
    assert answer == [REFUSED, reason]
    assert names == ["24x217", "3x6x6"]


@needs_cc
@needs_wasm
@pytest.mark.parametrize("text", ["{}", "{ }", "{\n}"])
def test_engine_holders_load_of_no_holders_leaves_none(wasm, text):
    answer, names = holders_after_a_load_of(wasm, text)
    assert (answer, names) == ([0, ""], [])


@needs_cc
@needs_wasm
def test_engine_holders_load_takes_a_holder_written_as_a_text(wasm):
    holders = engine_exports(wasm, """
        X.ftw_holders_load(w, ...s(data));
        X.ftw_holders(w);
        return json();""", json.dumps({"24x217": json.dumps(SERVED_24X217)}),
        holders="")
    assert holders == [{"name": "24x217", "label": SERVED_24X217["label"]}]


@needs_cc
@needs_wasm
def test_engine_dmax_load_of_empty_text_forgets_every_measurement(wasm):
    measured, forgotten = engine_exports(wasm, """
        const [ppis] = f64([6300]);
        X.ftw_dmax_load(w, ...s(data));
        X.ftw_resolutions(w, ppis, 1);
        const measured = json()[0];
        X.ftw_dmax_load(w, ...s(""));
        X.ftw_resolutions(w, ppis, 1);
        return [measured, json()[0]];""", DMAX_TXT)
    assert measured["dmax"] is not None
    assert (measured["dmax_scale"], measured["dmax_taken"]) == \
        (6300, "2026-11-16")
    assert forgotten["dmax"] is None and "dmax_scale" not in forgotten


@needs_cc
@needs_wasm
def test_engine_job_json_frames_unplanned_are_0_0_0_false_0(wasm):
    job = engine_exports(wasm, """
        X.ftw_job_load(w, ...s(data));
        X.ftw_job_json(w, 0, 0);
        return json();""", PREVIEW_JOB.read_text())
    assert list(job) == ["film", "holder", "windows", "frames"]
    assert (job["film"], job["holder"], job["windows"]) == \
        ("neg", "24x217", 0)
    for f in job["frames"]:
        assert list(f) == ["n", "type", "low", "x", "y", "w", "h", "px",
                           "ppi", "scan", "done", "dof"]
        assert (f["px"], f["ppi"], f["scan"], f["done"], f["dof"]) == \
            (0, 0, 0, False, 0)


@needs_cc
@needs_wasm
def test_engine_crop_answers_the_base_job_text_and_marks_the_frame_undone(
        wasm):
    rc, text = engine_exports(wasm, """
        X.ftw_job_load(w, ...s(data.replace("done = no", "done = yes")));
        const [box] = f64([100, 20, 200, 300]);
        return [X.ftw_frame_box(w, 1, box, 0, 0), text()];""",
                              PREVIEW_JOB.read_text())
    assert rc == 0 and text.startswith("[strip]\n")
    frame_1 = text.split("[frame 1]\n")[1].split("[frame 2]")[0]
    assert "done = no" in frame_1


@needs_cc
@needs_wasm
def test_engine_frame_edits_answer_n_and_text(wasm):
    answers = engine_exports(wasm, """
        X.ftw_job_load(w, ...s(data));
        X.ftw_frame_split(w, 2, 1200, 0, 0);
        const split = json();
        X.ftw_frame_merge(w, 2, 0, 0);
        const merge = json();
        X.ftw_job_text(w);
        X.ftw_frames_set(w, ...s(text()));
        return [split, merge, json()];""", PREVIEW_JOB.read_text())
    assert [list(a) for a in answers] == [["n", "text"]] * 3
    assert all(a["text"].startswith("[strip]\n") for a in answers)


@needs_cc
@needs_wasm
def test_engine_print_turn_is_0_90_180_or_270_clockwise(wasm):
    turns = engine_exports(wasm, """
        X.ftw_print_new(w, s("generic-neg")[0]);
        return [0, 90, 180, 270, 45, -90, 360].map(deg =>
            [X.ftw_print_rotate(w, 1, deg), X.ftw_print_rotation(w, 1)]);""")
    assert turns == [[0, 0], [0, 90], [0, 180], [0, 270],
                     [REFUSED, 270], [REFUSED, 270], [REFUSED, 270]]


@needs_cc
@needs_wasm
def test_engine_print_name_is_file_safe_and_empty_clears(wasm):
    named, bad, cleared = engine_exports(wasm, """
        X.ftw_print_new(w, s("generic-neg")[0]);
        X.ftw_print_set_name(w, 2, s("roll_7-a.b")[0]);
        X.ftw_print_state(w);
        const named = json()[0].name;
        const bad = [X.ftw_print_set_name(w, 2, s("a/b")[0]), err()];
        X.ftw_print_set_name(w, 2, s("")[0]);
        X.ftw_print_state(w);
        return [named, bad, json()];""")
    assert named == "roll_7-a.b"
    assert bad == [REFUSED, "name: 'a/b' is not 1..64 of A-Z a-z 0-9 . _ - "
                   "(not starting with .)"]
    assert cleared == []


@needs_cc
@needs_wasm
def test_engine_print_state_is_every_frame_by_number_returning_the_count(
        wasm):
    count, state, cmyd, tone = engine_exports(wasm, """
        X.ftw_print_new(w, s("generic-neg")[0]);
        X.ftw_print_clicks(w, 9, 3, -2, 0, 1);
        X.ftw_print_set_tone(w, 9, 0, 40, -100, 100);
        X.ftw_print_rotate(w, 2, 90);
        const n = X.ftw_print_state(w);
        const st = json();
        const [cmyd] = i32([0, 0, 0, 0]);
        X.ftw_print_get(w, 9, cmyd);
        const [tone] = i32([0, 0, 0, 0]);
        X.ftw_print_get_tone(w, 9, tone);
        const four = (p) => Array.from(new Int32Array(X.memory.buffer, p, 4));
        return [n, st, four(cmyd), four(tone)];""")
    assert count == 2
    assert state == [{"n": 2, "cmyd": [0, 0, 0, 0], "tone": [0, 0, 0, 0],
                      "rot": 90, "name": ""},
                     {"n": 9, "cmyd": [3, -2, 0, 1], "tone": [0, 40, -100, 100],
                      "rot": 0, "name": ""}]
    assert cmyd == [3, -2, 0, 1]
    assert tone == [0, 40, -100, 100]


@needs_cc
@needs_wasm
def test_engine_print_film_is_the_emulsion_and_paper_empty_for_none(wasm):
    assert engine_exports(wasm, """
        X.ftw_print_new(w, s("generic-neg")[0]);
        X.ftw_print_film(w);
        const own = json();
        X.ftw_print_emulsion(w, s("kodak-portra-160")[0]);
        const id = text();
        X.ftw_print_paper(w, s("kodak-endura")[0]);
        X.ftw_print_film(w);
        return [own, id, json()];""") == [
        {"emulsion": "generic-neg", "paper": ""}, "kodak-portra-160",
        {"emulsion": "kodak-portra-160", "paper": "kodak-endura"}]


@needs_cc
@needs_wasm
def test_engine_preview_steps_without_a_preview_are_refused(wasm):
    assert engine_exports(wasm, """
        return [X.ftw_preview_dusted(w, 1),
                X.ftw_preview_dng(w, 0, 0, 0, 0), err(),
                X.ftw_preview_load(w, ...s("not a dng")), err()];""") == [
        REFUSED, REFUSED, "preview: no strip rows",
        REFUSED, "dng: not a little-endian TIFF"]


@needs_cc
@needs_wasm
def test_engine_ending_a_handle_never_begun_is_refused(wasm):
    assert engine_exports(wasm, """
        return [[X.ftw_jpeg_end(w, 1), err()], [X.ftw_jpeg_abort(w, 7), err()],
                [X.ftw_dng_end(w, 1), err()], [X.ftw_dng_abort(w, 1), err()]];
        """) == [[REFUSED, "jpeg: no such handle"]] * 2 + \
        [[REFUSED, "dng: no such handle"]] * 2


@needs_cc
@needs_wasm
def test_engine_letting_go_of_no_render_or_look_is_0_any_other_step_refused(
        wasm):
    assert engine_exports(wasm, """
        const [size] = i32([0, 0]);
        return [X.ftw_render_abort(w), X.ftw_look_end(w),
                [X.ftw_render_rows(w, 0, 0), err()],
                [X.ftw_render_end(w), err()],
                [X.ftw_look_print(w, 0, 100, size, size + 4), err()]];""") == [
        0, 0, [REFUSED, "render: none begun"],
        [REFUSED, "render: none begun"], [REFUSED, "look: none begun"]]


@needs_cc
@needs_wasm
def test_engine_sha256_begin_drops_an_earlier_one_none_begun_is_refused(
        wasm):
    assert engine_exports(wasm, """
        const before = [X.ftw_sha256_update(w, ...s("abc")), err(),
                        X.ftw_sha256_end(w)];
        X.ftw_sha256_begin(w);
        X.ftw_sha256_update(w, ...s("dropped by the next begin"));
        X.ftw_sha256_begin(w);
        X.ftw_sha256_update(w, ...s("ab"));
        X.ftw_sha256_update(w, ...s("c"));
        X.ftw_sha256_end(w);
        return [before, json(), X.ftw_sha256_end(w)];""") == [
        [REFUSED, "sha256: none begun", REFUSED],
        {"sha256": hashlib.sha256(b"abc").hexdigest(), "bytes": 3}, REFUSED]


@needs_cc
@needs_wasm
def test_engine_detail_strengths_are_0_to_16(wasm):
    assert engine_exports(wasm, """
        return [[0, 0], [16, 16], [16.5, 0], [-1, 0], [1, 17]].map(
            ([sensor, chroma]) => X.ftw_detail(w, 1, sensor, chroma));""") == \
        [0, 0, REFUSED, REFUSED, REFUSED]


@needs_cc
@needs_wasm
def test_engine_decode_table_is_256_little_endian_samples_by_code(wasm):
    table, unknown = engine_exports(wasm, """
        X.ftw_decode_table(w, s("sqrt1")[0]);
        const table = u16Out();
        return [table, [X.ftw_decode_table(w, s("nope")[0]), err()]];""")
    assert len(table) == 256 and table == sorted(table)
    assert unknown == [REFUSED, "decode table: unknown encoding"]


@needs_cc
@needs_wasm
def test_engine_dark_offsets_are_each_channels_lowest_minus_8(wasm):
    offsets, ignored_partial_line, none, bad = engine_exports(wasm, """
        const [cal] = u16([10, 20, 30, 40, 50, 60, 9, 9]);
        X.ftw_dark_offsets(w, cal, 12, 3);
        const offsets = u16Out();
        X.ftw_dark_offsets(w, cal, 16, 3);
        const partial = u16Out();
        X.ftw_dark_offsets(w, cal, 0, 3);
        return [offsets, partial, u16Out(),
                [0, 4, -3].map(k => X.ftw_dark_offsets(w, cal, 12, k))];""")
    assert offsets == ignored_partial_line == [10 - 8, 20 - 8, 30 - 8]
    assert none == [0, 0, 0]
    assert bad == [REFUSED] * 3


@needs_cc
@needs_wasm
def test_engine_microcode_of_an_unknown_size_is_size_with_no_entry(wasm):
    image = "xx"
    assert engine_exports(wasm, """
        return [X.ftw_microcode_check(w, ...s(data)), json()];""", image) == [
        0, {"result": "size", "size": 2,
            "sha256": hashlib.sha256(image.encode()).hexdigest(),
            "entry": None}]


@needs_cc
@needs_wasm
def test_engine_focus_map_use_refuses_what_is_no_holder_type(wasm):
    assert engine_exports(wasm, """
        return [X.ftw_focusmap_use(w, s("auto")[0]), err(),
                X.ftw_focusmap_use(w, s("24x217")[0])];""") == [
        REFUSED, "focus map: not a holder type", 0]


@needs_cc
@needs_wasm
def test_engine_focus_map_of_no_text_is_empty(wasm):
    assert engine_exports(wasm, """
        return [X.ftw_focusmap_load(w, 0, 0), X.ftw_focusmap_unknown(w),
                json()];""") == [0, 0, []]


@needs_cc
@needs_wasm
def test_engine_edge_steps_before_a_begin_are_refused(wasm):
    assert engine_exports(wasm, """
        return [X.ftw_edge_lines(w, 0, 0), X.ftw_edge_end(w),
                X.ftw_edge_join(w, 1), err()];""") == [
        REFUSED, REFUSED, REFUSED, "edge check: not begun"]


@needs_cc
@needs_wasm
def test_engine_focus_calibration_json_keys(wasm):
    rc, calibration = engine_exports(wasm, """
        return [X.ftw_focus_calibration(w, 1730, 1), json()];""")
    assert rc == 0
    assert list(calibration) == ["bucket", "results", "median", "dof95",
                                 "warn"]
    assert (calibration["results"], calibration["warn"]) == (0, 0)


@needs_cc
@needs_wasm
def test_engine_strip_focus_put_answers_the_whole_text_load_its_count(wasm):
    rc, text, frames_read = engine_exports(wasm, """
        X.ftw_focus_strip_load(w, 0, 0);
        const rc = X.ftw_focus_strip_put(w, 1, 20, 3, -100, 0.5);
        const kept = text();
        return [rc, kept, X.ftw_focus_strip_load(w, ...s(kept))];""")
    assert rc == 0
    assert text.endswith("frame 1 = 20.000 3 -100 0.500000\n")
    assert frames_read == 1


@needs_cc
@needs_wasm
def test_engine_day_is_yyyymmdd_from_a_six_field_clock(wasm):
    assert engine_exports(wasm, """
        return [X.ftw_day(w, ...i32([2026, 3, 7, 9, 5, 0])),
                [X.ftw_day(w, ...i32([2026, 3, 7, 9, 5])), err()]];""") == [
        20260307, [REFUSED, "clock: year, month, day, hours, minutes, "
                   "seconds"]]


@needs_cc
@needs_wasm
def test_engine_view_takes_its_13_numbers_only(wasm):
    assert engine_exports(wasm, """
        return [X.ftw_view(w, ...f64([1, 2])), err()];""") == [
        REFUSED, "the view takes 13 numbers"]


@needs_cc
@needs_wasm
def test_engine_library_view_of_a_text_that_is_not_json_is_refused(wasm):
    assert engine_exports(wasm, """
        return ["words", "look", "tiles", "frame", "editor", "fit", "canvas",
                "merge", "name"].map(k =>
            X["ftw_library_view_" + k](w, ...s("{")));""") == [REFUSED] * 9


@needs_cc
@needs_wasm
def test_engine_frame_add_refuses_a_box_outside_the_holder(wasm):
    rc, why = engine_exports(wasm, """
        X.ftw_job_load(w, ...s(data));
        const [box] = f64([20000, 20, 400, 300]);
        return [X.ftw_frame_add(w, box, 0, 0), err()];""",
                             PREVIEW_JOB.read_text())
    assert rc == REFUSED and "holder" in why, why


@needs_cc
def test_engine_stream_answers_lines_grid_and_the_newly_sealed_frames(
        tools, tmp_path):
    base = write_synthetic_preview(tmp_path / "pv")
    feeds, end, _ = stream_run(tools, base, "--chunk", 99999)
    for answer in [j for _, j in feeds] + [end]:
        assert list(answer) == ["lines", "grid", "frames"]


PLANNED_SIZES_BY_FRAME = "[%s]" % ", ".join(map(str, REVIEW_SIZES_BY_FRAME))


@needs_cc
@needs_wasm
def test_engine_lens_is_libfts_curve_until_ftw_lens_loads_one(wasm):
    builtin, loaded = engine_exports(wasm, """
        X.ftw_job_load(w, ...s(data.job));
        X.ftw_plan(w, f64(%s)[0], 0, 6);
        X.ftw_job_json(w, 0, 0);
        const builtin = json().frames[0].dof;
        X.ftw_lens(w, ...s(data.lens));
        X.ftw_job_json(w, 0, 0);
        return [builtin, json().frames[0].dof];""" % PLANNED_SIZES_BY_FRAME,
        {"job": PREVIEW_JOB.read_text(), "lens": LENS_2P})
    frame_1_ppi, frame_1_bin = 1729, 1
    assert builtin == round(dof95(frame_1_ppi, frame_1_bin))
    assert loaded == round(dof95(frame_1_ppi, frame_1_bin, p=2 * LENS_P))


@needs_cc
@needs_wasm
def test_engine_plan_sizes_the_ith_frame_by_px_i_and_returns_the_windows(
        wasm):
    windows, frames = engine_exports(wasm, """
        X.ftw_job_load(w, ...s(data));
        const windows = X.ftw_plan(w, f64(%s)[0], 0, 6);
        X.ftw_job_json(w, 0, 0);
        return [windows, json().frames.map(f => [f.n, f.px, f.scan])];""" %
        PLANNED_SIZES_BY_FRAME, PREVIEW_JOB.read_text())
    assert [n for n, _, _ in frames] == [1, 2, 3, 4, 5, 6]
    assert [px for _, px, _ in frames] == list(REVIEW_SIZES_BY_FRAME)
    assert [g for _, px, g in frames if px == SKIPPED] == [0, 0]
    assert windows == len({g for _, _, g in frames if g})


@needs_cc
@needs_wasm
def test_engine_plan_frames_with_another_probe_never_share_a_window(wasm):
    without_probe, probe_on_frame_1 = engine_exports(wasm, """
        X.ftw_job_load(w, ...s(data));
        const sizes = f64(%s)[0];
        X.ftw_plan(w, sizes, 0, 6);
        X.ftw_job_json(w, 0, 0);
        const without = json().frames.map(f => f.scan);
        X.ftw_plan(w, sizes, i32([1, 0, 0, 0, 0, 0])[0], 6);
        X.ftw_job_json(w, 0, 0);
        return [without, json().frames.map(f => f.scan)];""" %
        PLANNED_SIZES_BY_FRAME, PREVIEW_JOB.read_text())
    assert without_probe[0] == without_probe[1]
    assert probe_on_frame_1[0] != probe_on_frame_1[1]


@needs_cc
@needs_wasm
def test_engine_plan_wants_one_size_per_frame_of_the_job(wasm):
    assert engine_exports(wasm, """
        X.ftw_job_load(w, ...s(data));
        return [X.ftw_plan(w, f64([2450])[0], 0, 1), err()];""",
                          PREVIEW_JOB.read_text()) == \
        [REFUSED, "plan: one size per frame of the job"]


@needs_cc
@needs_wasm
def test_engine_job_text_is_the_plan_once_planned_else_the_base(wasm):
    base, planned = engine_exports(wasm, """
        X.ftw_job_load(w, ...s(data));
        X.ftw_job_text(w);
        const base = text();
        X.ftw_plan(w, f64(%s)[0], 0, 6);
        X.ftw_job_text(w);
        return [base, text()];""" % PLANNED_SIZES_BY_FRAME,
        PREVIEW_JOB.read_text())
    scans = lambda t: set(re.findall(r"^scan = (\d+)", t, re.M))
    assert scans(base) == set() and "target_px = " not in base
    assert scans(planned) == {"0", "1", "2", "3"}


@needs_cc
@needs_wasm
def test_engine_job_load_keeps_the_base_a_plan_in_the_text_is_plan_loads(
        wasm):
    after_load, after_plan_load = engine_exports(wasm, """
        X.ftw_job_load(w, ...s(data));
        X.ftw_job_json(w, 0, 0);
        const afterLoad = json();
        X.ftw_plan_load(w, ...s(data));
        X.ftw_job_json(w, 0, 0);
        return [afterLoad, json()];""", PREVIEW_JOB.read_text())
    assert after_load["windows"] == 0
    assert {f["scan"] for f in after_load["frames"]} == {0}
    assert after_plan_load["windows"] > 0


@needs_cc
@needs_wasm
def test_engine_job_json_box_is_preview_lines_along_pixels_across_from_x(
        wasm):
    standard, two_more_pixels = engine_exports(wasm, """
        X.ftw_job_load(w, ...s(data));
        X.ftw_job_json(w, 0, 0);
        const standard = json().frames[0];
        X.ftw_job_json(w, ...s("px=666\\nx=4\\nbin=12\\n"));
        return [standard, json().frames[0]];""", PREVIEW_JOB.read_text())
    preview_mm_per_line = 25.4 / 525
    frame_1_length_mm = 36.0
    assert standard["w"] == pytest.approx(
        frame_1_length_mm / preview_mm_per_line, abs=0.1)
    assert two_more_pixels["x"] == standard["x"]
    assert two_more_pixels["y"] == pytest.approx(standard["y"] - 2)


@needs_cc
@needs_wasm
def test_engine_crop_replans_with_the_plans_sizes_at_once(wasm):
    after_crop, after_plan, outside = engine_exports(wasm, """
        X.ftw_job_load(w, ...s(data));
        const sizes = f64(%s)[0];
        X.ftw_plan(w, sizes, 0, 6);
        X.ftw_job_json(w, 0, 0);
        const before = json().frames.find(f => f.n === 3);
        const [box] = f64([before.x, before.y, before.w / 2, before.h]);
        X.ftw_frame_box(w, 3, box, 0, 0);
        X.ftw_job_json(w, 0, 0);
        const afterCrop = json().frames.find(f => f.n === 3);
        X.ftw_plan(w, sizes, 0, 6);
        X.ftw_job_json(w, 0, 0);
        const afterPlan = json().frames.find(f => f.n === 3);
        const [far] = f64([20000, 20, 100, 300]);
        return [afterCrop, afterPlan,
                [X.ftw_frame_box(w, 3, far, 0, 0), err()]];""" %
        PLANNED_SIZES_BY_FRAME, PREVIEW_JOB.read_text())
    assert after_crop == after_plan and after_crop["px"] == PX_6MP
    assert outside[0] == REFUSED and "holder" in outside[1], outside


@needs_cc
@needs_wasm
def test_engine_split_replans_the_frames_by_number_the_new_one_unplanned(
        wasm):
    planned, split, unplanned_edit = engine_exports(wasm, """
        X.ftw_job_load(w, ...s(data));
        X.ftw_frame_box(w, 1, f64([100, 20, 200, 300])[0], 0, 0);
        X.ftw_job_json(w, 0, 0);
        const unplanned = json().windows;
        X.ftw_plan(w, f64(%s)[0], 0, 6);
        X.ftw_job_json(w, 0, 0);
        const planned = json().frames;
        X.ftw_frame_split(w, 2, 1200, 0, 0);
        const made = json().n[1];
        X.ftw_job_json(w, 0, 0);
        return [planned, [made, json().frames], unplanned];""" %
        PLANNED_SIZES_BY_FRAME, PREVIEW_JOB.read_text())
    made, frames = split
    px = {f["n"]: f["px"] for f in frames}
    assert px[made] == 0
    assert all(px[f["n"]] == f["px"] for f in planned if f["n"] != 2)
    assert unplanned_edit == 0


@needs_cc
@needs_wasm
def test_engine_nothing_left_to_plan_drops_the_plan_and_edits_keep_none(
        wasm):
    planned, emptied, after_edit = engine_exports(wasm, """
        X.ftw_job_load(w, ...s(data));
        const spec = (planned) => s(JSON.stringify({planned, some: 1,
            ppi: {}, scan_ppi: 1000, px: [[1000, 1500]], focus_probe: {},
            focus_probe_on: 0}));
        X.ftw_plan_frames(w, ...spec([3, 1, 2]));
        X.ftw_job_json(w, 0, 0);
        const planned = json().windows;
        X.ftw_plan_frames(w, ...spec([]));
        X.ftw_job_json(w, 0, 0);
        const emptied = json().windows;
        X.ftw_frame_split(w, 2, 1200, 0, 0);
        X.ftw_job_json(w, 0, 0);
        return [planned, emptied, json().windows];""",
        PREVIEW_JOB.read_text())
    assert planned > 0 and emptied == 0 and after_edit == 0


@needs_cc
@needs_wasm
def test_engine_frames_set_answers_the_changed_frames_and_replans(wasm):
    unchanged, moved, windows, film = engine_exports(wasm, """
        X.ftw_job_load(w, ...s(data));
        const planned = X.ftw_plan(w, f64(%s)[0], 0, 6);
        X.ftw_frames_set(w, ...s(data));
        const unchanged = json().n;
        X.ftw_job_json(w, 0, 0);
        const windows = [planned, json().windows];
        const moved = data.replace("window = 42.000", "window = 42.500")
                          .replace("film = negative", "film = slide");
        X.ftw_frames_set(w, ...s(moved));
        const n = json().n;
        X.ftw_job_json(w, 0, 0);
        return [unchanged, n, windows, json().film];""" %
        PLANNED_SIZES_BY_FRAME, PREVIEW_JOB.read_text())
    assert unchanged == [] and moved == [2]
    assert windows[0] > 0 and windows[1] == windows[0]
    the_strip_section_stays = "neg"
    assert film == the_strip_section_stays


THREE_FRAMES_THE_THIRD_ACROSS_BETWEEN = (
    "[strip]\nholder = 24x217\nfilm = negative\nfocus = shifted\n"
    "\n[frame 1]\ntype = full\ninclude = yes\nppi = 1729\nbin = 1\n"
    "window = 4.000 1.000 16.000 7.000\n"
    "\n[frame 2]\ntype = full\ninclude = yes\nppi = 1729\nbin = 1\n"
    "window = 10.000 16.000 10.000 7.000\n"
    "\n[frame 3]\ntype = full\ninclude = yes\nppi = 1729\nbin = 1\n"
    "window = 12.000 10.000 6.000 4.000\n")


@needs_cc
@needs_wasm
def test_engine_merge_refuses_a_union_over_a_third_frame(wasm):
    rc, why = engine_exports(wasm, """
        X.ftw_job_load(w, ...s(data));
        return [X.ftw_frame_merge(w, 1, 0, 0), err()];""",
                             THREE_FRAMES_THE_THIRD_ACROSS_BETWEEN)
    assert rc == REFUSED and "3" in why, why


@needs_cc
@needs_wasm
def test_engine_print_emulsion_sends_clicks_it_refuses_back_to_auto(wasm):
    dropped, state = engine_exports(wasm, """
        X.ftw_print_new(w, s("generic-neg")[0]);
        X.ftw_print_clicks(w, 1, 2, 0, 0, 1);
        X.ftw_print_clicks(w, 2, 0, 0, 0, 3);
        X.ftw_print_clicks(w, 3, 0, -1, 0, 0);
        X.ftw_print_rotate(w, 3, 90);
        const dropped = X.ftw_print_emulsion(w, s("generic-bw")[0]);
        X.ftw_print_state(w);
        return [dropped, json()];""")
    colour_clicks_on_black_and_white = 2
    assert dropped == colour_clicks_on_black_and_white
    assert [(f["n"], f["cmyd"], f["rot"]) for f in state] == \
        [(2, [0, 0, 0, 3], 0), (3, [0, 0, 0, 0], 90)]


@needs_cc
@needs_wasm
def test_engine_tasks_are_refused_until_focusmap_use_picks_the_holder(wasm):
    refused, after_use = engine_exports(wasm, """
        X.ftw_job_load(w, ...s(data));
        X.ftw_plan(w, f64(%s)[0], 0, 6);
        const refused = [X.ftw_tasks(w, s("strip")[0]), err()];
        X.ftw_focusmap_use(w, s("24x217")[0]);
        return [refused, X.ftw_tasks(w, s("strip")[0])];""" %
        PLANNED_SIZES_BY_FRAME, PREVIEW_JOB.read_text())
    assert refused == [REFUSED,
                       "tasks: no holder picked (the focus map needs it)"]
    assert after_use == 3


FOCUS_MAP_THREE_PEAKS_AT_1750 = (
    "# focusmap 3\n24x217 1750 peaks 100/20261101/2/0/0 "
    "120/20261102/2/0/0 140/20261103/2/0/0\n")


@needs_cc
@needs_wasm
def test_engine_focus_map_load_counts_its_records_a_corrupt_one_empties_it(
        wasm):
    loaded, results, corrupt, results_after = engine_exports(wasm, """
        X.ftw_focusmap_use(w, s("24x217")[0]);
        const loaded = X.ftw_focusmap_load(w, ...s(data));
        X.ftw_focus_calibration(w, 1750, 1);
        const results = json().results;
        const corrupt = [X.ftw_focusmap_load(w, ...s("garbage\\n")), err()];
        X.ftw_focus_calibration(w, 1750, 1);
        return [loaded, results, corrupt, json().results];""",
        FOCUS_MAP_THREE_PEAKS_AT_1750)
    assert (loaded, results) == (1, 3)
    assert corrupt == [REFUSED, "focusmap: the first line is not # focusmap 3"]
    assert results_after == 0


@needs_cc
@needs_wasm
def test_engine_focus_calibration_buckets_ppi_times_bin_dof95_at_bin_1(wasm):
    at_bin_1, at_bin_2 = engine_exports(wasm, """
        X.ftw_focus_calibration(w, 1750, 1);
        const one = json();
        X.ftw_focus_calibration(w, 875, 2);
        return [one, json()];""")
    assert at_bin_1 == at_bin_2
    assert at_bin_2["bucket"] == 1750
    assert at_bin_2["dof95"] == pytest.approx(dof95(1750, 1), abs=0.05)


@needs_cc
@needs_wasm
def test_engine_microcode_of_64_kib_off_the_known_list_is_unknown(
        wasm, tmp_path):
    microcode_bytes = 16 * 4096
    image = tmp_path / "MICROCOD.3XX"
    image.write_bytes(b"\x02" * microcode_bytes)
    assert engine_exports(wasm, """
        return [X.ftw_microcode_check(w, ...file(data)), json()];""",
                          str(image)) == [
        0, {"result": "unknown", "size": microcode_bytes,
            "sha256": hashlib.sha256(image.read_bytes()).hexdigest(),
            "entry": None}]


@pytest.fixture(scope="module")
def three_frame_preview(tmp_path_factory):
    base = write_synthetic_preview(tmp_path_factory.mktemp("preview"),
                                   PREVIEW_FRAMES_START_LENGTH_MM[:3],
                                   lines=2480)
    return {"base": str(base),
            "meta": Path(str(base) + ".raw.txt").read_text()}


OPEN_THE_PREVIEW_JS = """
    const [cal, calBytes] = file(data.base + ".raw.cal");
    const [raw, rawBytes] = file(data.base + ".raw");
    const meta = s(data.meta);
    const previewLineBytes = Number(/^px=(\\d+)$/m.exec(data.meta)[1]) * 6;
    const [size] = i32([0, 0]);
    const printedSize = () =>
        Array.from(new Int32Array(X.memory.buffer, size, 2));
    X.ftw_print_new(w, s("generic-neg")[0]);
    X.ftw_stream_begin(w, cal, calBytes, 0, 0, meta[0], meta[1], ...s("24x217"), 0, 1);
"""
WITH_DARKER_SAMPLES_JS = """
    const withDarkerSamples = (dng) => {
        const samplesFrom = dng.length - (rawBytes - 2 * previewLineBytes);
        return dng.map((b, k) => k >= samplesFrom && k % 2 ? b >> 1 : b);
    };
"""
STREAM_THE_PREVIEW_JS = OPEN_THE_PREVIEW_JS + """
    X.ftw_stream_feed(w, raw, rawBytes);
    X.ftw_stream_end(w);
"""


@needs_cc
@needs_wasm
def test_engine_preview_print_is_rgba_rows_at_most_long_edge_turned(
        wasm, three_frame_preview):
    unturned, turned = engine_exports(wasm, STREAM_THE_PREVIEW_JS + """
        X.ftw_preview_print(w, 2, 200, size, size + 4);
        const unturned = [...printedSize(), out().length];
        X.ftw_print_rotate(w, 2, 90);
        X.ftw_preview_print(w, 2, 200, size, size + 4);
        return [unturned, [...printedSize(), out().length]];""",
        three_frame_preview)
    width, height, rgba_bytes = unturned
    assert max(width, height) == 200 and rgba_bytes == width * height * 4
    assert turned == [height, width, rgba_bytes]


@needs_cc
@needs_wasm
def test_engine_balance_is_keyed_on_the_emulsion_and_never_on_the_paper(
        wasm, three_frame_preview):
    portra, on_endura, portra_400, fresh_on_endura, fresh_400 = \
        engine_exports(wasm, STREAM_THE_PREVIEW_JS + """
        const digest = (engine) => {
            const b = new Uint8Array(X.memory.buffer, X.ftw_out(engine),
                                     X.ftw_out_len(engine));
            let h = 2166136261;
            for (const x of b) h = Math.imul(h ^ x, 16777619) >>> 0;
            return h;
        };
        const prints = (engine) => {
            X.ftw_preview_print(engine, 2, 200, size, size + 4);
            const frame = digest(engine);
            X.ftw_strip_print(engine, 300, size, size + 4);
            return [frame, digest(engine)];
        };
        const fresh = (emulsion, paper) => {
            const e = X.ftw_new();
            X.ftw_print_new(e, s(emulsion)[0]);
            X.ftw_print_paper(e, s(paper)[0]);
            X.ftw_stream_begin(e, cal, calBytes, 0, 0, meta[0], meta[1], ...s("24x217"), 0, 1);
            X.ftw_stream_feed(e, raw, rawBytes);
            X.ftw_stream_end(e);
            const made = prints(e);
            X.ftw_free(e);
            return made;
        };
        X.ftw_print_emulsion(w, s("kodak-portra-160")[0]);
        const portra = prints(w);
        X.ftw_print_paper(w, s("kodak-endura")[0]);
        const onEndura = prints(w);
        X.ftw_print_emulsion(w, s("kodak-portra-400")[0]);
        return [portra, onEndura, prints(w),
                fresh("kodak-portra-160", "kodak-endura"),
                fresh("kodak-portra-400", "kodak-endura")];""",
        three_frame_preview)
    assert portra[0] != on_endura[0] and portra[1] != on_endura[1]
    assert on_endura == fresh_on_endura
    assert portra_400 == fresh_400
    assert portra_400 != on_endura


@needs_cc
@needs_wasm
def test_engine_a_new_film_base_measures_the_balance_again(
        wasm, three_frame_preview):
    before, after, fresh, has_base = engine_exports(
        wasm, STREAM_THE_PREVIEW_JS + """
        const digest = (engine) => {
            X.ftw_preview_print(engine, 2, 200, size, size + 4);
            const b = new Uint8Array(X.memory.buffer, X.ftw_out(engine),
                                     X.ftw_out_len(engine));
            let h = 2166136261;
            for (const x of b) h = Math.imul(h ^ x, 16777619) >>> 0;
            return h;
        };
        X.ftw_job_text(w);
        const streamed = text();
        const base = "film_base = 0.3000 0.6000 0.9000";
        const job = /^film_base = .*$/m.test(streamed)
            ? streamed.replace(/^film_base = .*$/m, base)
            : streamed.replace("[strip]\\n", "[strip]\\n" + base + "\\n");
        const before = digest(w);
        X.ftw_job_load(w, ...s(job));
        const after = digest(w);
        const e = X.ftw_new();
        X.ftw_print_new(e, s("generic-neg")[0]);
        X.ftw_stream_begin(e, cal, calBytes, 0, 0, meta[0], meta[1], ...s("24x217"), 0, 1);
        X.ftw_stream_feed(e, raw, rawBytes);
        X.ftw_stream_end(e);
        X.ftw_job_load(e, ...s(job));
        const fresh = digest(e);
        X.ftw_job_text(w);
        return [before, after, fresh, text().includes(base)];""",
        three_frame_preview)
    assert has_base
    assert after != before
    assert after == fresh


@needs_cc
@needs_wasm
def test_engine_preview_print_balance_is_the_frames_own_not_the_strips(
        wasm, three_frame_preview):
    assert engine_exports(wasm, STREAM_THE_PREVIEW_JS +
                          WITH_DARKER_SAMPLES_JS + """
        X.ftw_preview_print(w, 1, 200, size, size + 4);
        const before = out().join();
        X.ftw_preview_dng(w, 0, 0, 0, 0);
        const darker = withDarkerSamples(out());
        const p = X.ftw_alloc(darker.length);
        new Uint8Array(X.memory.buffer).set(darker, p);
        X.ftw_preview_load(w, p, darker.length);
        X.ftw_preview_print(w, 1, 200, size, size + 4);
        return out().join() === before;""", three_frame_preview)


@needs_cc
@needs_wasm
def test_engine_preview_frame_is_16bit_little_endian_rgb_columns_by_rows(
        wasm, three_frame_preview):
    rgb16_bytes, said, fields = engine_exports(
        wasm, STREAM_THE_PREVIEW_JS + """
        X.ftw_preview_frame(w, 2);
        const bytes = out().length, said = ftwText();
        X.ftw_text_fields(w);
        return [bytes, said, fieldsJson()];""", three_frame_preview)
    columns, rows = map(int, re.fullmatch(r"columns=(\d+)\nrows=(\d+)\n",
                                          said).groups())
    assert rgb16_bytes == columns * rows * 3 * 2
    assert fields == {"columns": columns, "rows": rows}


@needs_cc
@needs_wasm
def test_engine_preview_dust_prints_from_the_cleaned_rows_until_none(
        wasm, three_frame_preview):
    dusted, own_rows_print_the_same, zeros_print_otherwise, undusted, \
        refused = engine_exports(wasm, STREAM_THE_PREVIEW_JS + """
        const printed = () => {
            X.ftw_preview_print(w, 2, 200, size, size + 4);
            return out().join();
        };
        const scanned = printed();
        X.ftw_preview_frame(w, 2);
        const own = out();
        const rows = X.ftw_alloc(own.length);
        new Uint8Array(X.memory.buffer).set(own, rows);
        const dusted = [X.ftw_preview_dusted(w, 2)];
        X.ftw_preview_dust(w, 2, rows, own.length);
        dusted.push(X.ftw_preview_dusted(w, 2));
        const same = printed() === scanned;
        new Uint8Array(X.memory.buffer).fill(0, rows, rows + own.length);
        X.ftw_preview_dust(w, 2, rows, own.length);
        const otherwise = printed() !== scanned;
        X.ftw_preview_dust(w, 2, 0, 0);
        const undusted = [X.ftw_preview_dusted(w, 2), printed() === scanned];
        return [dusted, same, otherwise, undusted,
                [X.ftw_preview_dust(w, 2, rows, own.length - 2), err(),
                 X.ftw_preview_dusted(w, 99)]];""", three_frame_preview)
    assert dusted == [0, 1]
    assert own_rows_print_the_same and zeros_print_otherwise
    assert undusted == [0, True]
    assert refused == [REFUSED, "dust: not the frame's rows", REFUSED]


LIVE_DARK, LIVE_WHITE = 1000, 9000
LIVE_PX = 4


def live_rgb(raw):
    t = min(1.0, max(0.0, (raw - LIVE_DARK) / (LIVE_WHITE - LIVE_DARK)))
    return math.floor(t ** (1 / 2.2) * 255 + 0.5)


@needs_cc
@needs_wasm
def test_engine_live_rows_are_raw_minus_dark_over_white_minus_dark_gamma_22(
        wasm):
    raw = [1000, 5000, 9000, 13000, 0, 3000, 1000, 1000, 1000, 2000, 4000,
           8000, 9000, 9000, 9000, 1000, 1000, 1000, 1500, 2500, 3500, 4500,
           5500, 6500]
    lines, rgba, in_two_calls = engine_exports(wasm, """
        const px = data.px, dark = data.dark, white = data.white;
        const cal = [];
        for (let line = 0; line < 250; line++)
            for (let i = 0; i < px * 3; i++)
                cal.push(line < 200 ? dark : white);
        const [c, samples] = u16(cal);
        X.ftw_live_begin(w, c, samples * 2, px);
        const [r, rawSamples] = u16(data.raw);
        const lines = X.ftw_live_rows(w, r, rawSamples, px);
        const all = Array.from(out());
        const parts = [];
        for (const half of [0, 1]) {
            X.ftw_live_rows(w, r + half * px * 6, px * 3, px);
            parts.push(...out());
        }
        return [lines, all, parts];""",
        {"px": LIVE_PX, "dark": LIVE_DARK, "white": LIVE_WHITE, "raw": raw})
    opaque = 255
    want = []
    for i in range(0, len(raw), 3):
        want += [live_rgb(v) for v in raw[i:i + 3]] + [opaque]
    assert lines == len(raw) // (LIVE_PX * 3)
    assert rgba == want and in_two_calls == want


@needs_cc
@needs_wasm
def test_engine_live_begin_takes_calibration_bytes_live_rows_take_samples(
        wasm):
    as_bytes_only_the_dark_half, as_samples_the_line_and_a_half = \
        engine_exports(wasm, """
        const px = data.px;
        const cal = [];
        for (let line = 0; line < 250; line++)
            for (let i = 0; i < px * 3; i++)
                cal.push(line < 200 ? data.dark : data.white);
        const [c, samples] = u16(cal);
        const [r] = u16(new Array(px * 3 * 2).fill(data.dark));
        const halfRead = [X.ftw_live_begin(w, c, samples, px), err()];
        X.ftw_live_begin(w, c, samples * 2, px);
        return [halfRead, [X.ftw_live_rows(w, r, px * 3, px),
                           X.ftw_live_rows(w, r, px * 3 * 3 / 2, px)]];""",
        {"px": LIVE_PX, "dark": LIVE_DARK, "white": LIVE_WHITE})
    assert as_bytes_only_the_dark_half[0] == REFUSED
    assert as_samples_the_line_and_a_half == [1, REFUSED]


@needs_cc
@needs_wasm
def test_engine_live_refuses_a_px_past_the_ccd(wasm):
    begun = engine_exports(wasm, """
        const px = data.px, cal = [];
        for (let line = 0; line < 20; line++)
            for (let i = 0; i < px * 3; i++)
                cal.push(line < 10 ? data.dark : data.white);
        const [c, samples] = u16(cal);
        return [X.ftw_live_begin(w, c, samples * 2, px), err()];""",
        {"px": 7993, "dark": LIVE_DARK, "white": LIVE_WHITE})
    assert begun[0] == REFUSED, begun


@needs_cc
@needs_wasm
def test_engine_strip_print_is_rgba_across_at_most_long_edge_along(
        wasm, three_frame_preview):
    rows, (across, along), rgba_bytes, raw_lines = engine_exports(
        wasm, STREAM_THE_PREVIEW_JS + """
        const rows = X.ftw_strip_print(w, 300, size, size + 4);
        return [rows, printedSize(), out().length,
                rawBytes / previewLineBytes];""", three_frame_preview)
    colour_rows_realigned_lines = 2
    assert rows == raw_lines - colour_rows_realigned_lines
    assert along == 300 and across < along
    assert rgba_bytes == across * along * 4


@needs_cc
@needs_wasm
def test_engine_strip_print_takes_no_clicks_and_no_turn(
        wasm, three_frame_preview):
    assert engine_exports(wasm, STREAM_THE_PREVIEW_JS + """
        X.ftw_strip_print(w, 300, size, size + 4);
        const plain = out().join();
        X.ftw_print_clicks(w, 1, 5, 5, 5, 5);
        X.ftw_print_rotate(w, 1, 90);
        X.ftw_strip_print(w, 300, size, size + 4);
        return out().join() === plain;""", three_frame_preview)


LOAD_THE_PREVIEW_AND_PRINT_THE_STRIP_JS = """
    const printTheStrip = () => {
        X.ftw_strip_print(w, 300, size, size + 4);
        return out().join();
    };
    const loadThenPrintTheStrip = (dng) => {
        const p = X.ftw_alloc(dng.length);
        new Uint8Array(X.memory.buffer).set(dng, p);
        const status = X.ftw_preview_load(w, p, dng.length);
        X.ftw_release(p);
        if (status) throw new Error(err());
        return printTheStrip();
    };
"""


@needs_cc
@needs_wasm
def test_engine_strip_prints_the_same_on_its_saved_preview_as_at_the_scan(
        wasm, three_frame_preview):
    own_preview_levels_off, darker_preview_prints_otherwise = \
        engine_exports(wasm, STREAM_THE_PREVIEW_JS + WITH_DARKER_SAMPLES_JS +
                       LOAD_THE_PREVIEW_AND_PRINT_THE_STRIP_JS + """
        const atTheScan = printTheStrip();
        X.ftw_preview_dng(w, 0, 0, 0, 0);
        const saved = out();
        const levelsOff = (reopened) => {
            const was = atTheScan.split(",");
            return Math.max(...reopened.split(",").map(
                (v, i) => Math.abs(v - was[i])));
        };
        return [levelsOff(loadThenPrintTheStrip(saved)),
                loadThenPrintTheStrip(withDarkerSamples(saved)) !== atTheScan];
        """, three_frame_preview)
    assert own_preview_levels_off <= 1 and darker_preview_prints_otherwise


OLDER_STRIP_DNG_COLUMNS, OLDER_STRIP_DNG_ROWS, OLDER_STRIP_DNG_PPI = 71, 512, 56
HOLDER_WITHOUT_FRAME_DETECTION = "plain"


def write_preview_shrunk_to_an_older_strip_dng(d, preview):
    np = pytest.importorskip("numpy")
    base = d / "older"
    for suffix, rows in ((".raw", OLDER_STRIP_DNG_ROWS + 2), (".raw.cal", 250)):
        samples = np.fromfile(preview["base"] + suffix, "<u2")
        small = box_downscale(samples.reshape(-1, 666, 3).astype(float),
                              OLDER_STRIP_DNG_COLUMNS, rows)
        Path(str(base) + suffix).write_bytes(
            small.round().astype("<u2").tobytes())
    meta = "px=%d\nx=2\nbin=12\nppi=%d\nholder=%s\n" % (
        OLDER_STRIP_DNG_COLUMNS, OLDER_STRIP_DNG_PPI,
        HOLDER_WITHOUT_FRAME_DETECTION)
    return {"olderBase": str(base), "olderMeta": meta}


@needs_cc
@needs_wasm
def test_engine_strip_prints_on_an_older_scans_71_by_512_strip_dng(
        wasm, three_frame_preview, tmp_path):
    older = write_preview_shrunk_to_an_older_strip_dng(
        tmp_path, three_frame_preview)
    older_strip_dng_bytes, mean_levels_off = engine_exports(
        wasm, STREAM_THE_PREVIEW_JS + LOAD_THE_PREVIEW_AND_PRINT_THE_STRIP_JS +
        """
        const other = X.ftw_new();
        X.ftw_holders_load(other, ...s(data.holders));
        const [olderCal, olderCalBytes] = file(data.olderBase + ".raw.cal");
        const olderStatus = [
            X.ftw_stream_begin(other, olderCal, olderCalBytes, 0, 0,
                               ...s(data.olderMeta), 0, 0, 0, 1),
            X.ftw_stream_feed(other, ...file(data.olderBase + ".raw")),
            X.ftw_preview_dng(other, 0, 0, 0, 0)];
        if (olderStatus.some((status) => status < 0))
            throw new Error("no older strip DNG: " + olderStatus);
        const olderStripDng = new Uint8Array(X.memory.buffer).slice(
            X.ftw_out(other), X.ftw_out(other) + X.ftw_out_len(other));
        const atTheScan = printTheStrip().split(",").map(Number);
        const reopened = loadThenPrintTheStrip(olderStripDng)
            .split(",").map(Number);
        const off = atTheScan.map((v, i) => Math.abs(v - reopened[i]));
        return [olderStripDng.length,
                off.reduce((a, b) => a + b, 0) / off.length];""",
        dict(three_frame_preview, holders=json.dumps(
            {HOLDER_WITHOUT_FRAME_DETECTION:
             json.loads(SCAN_SERVER_HOLDERS)["24x217"]}), **older))
    header_bytes = older_strip_dng_bytes - \
        OLDER_STRIP_DNG_COLUMNS * OLDER_STRIP_DNG_ROWS * 6
    assert 0 < header_bytes < 2048
    assert mean_levels_off < 2, mean_levels_off


@needs_cc
@needs_wasm
def test_engine_preview_load_refuses_a_frames_dng_wider_than_a_preview(
        wasm, tools, synthetic_share_window_scan, tmp_path):
    wins = three_window_scans(tmp_path / "w", synthetic_share_window_scan)[:1]
    dngs, _, r = dng_run(tools, tmp_path / "d", wins)
    assert r.returncode == 0, r.stderr
    assert engine_exports(wasm, """
        return [X.ftw_preview_load(w, ...file(data)), err()];""",
        str(dngs / "dng_frame01.dng")) == [
        REFUSED, "preview: not a strip's preview (705x1063 px: over 666 "
                 "across)"]


@needs_cc
@needs_wasm
def test_engine_out_release_hands_the_previews_memory_back(
        wasm, three_frame_preview):
    before_release, after_release, grown_by_a_second = engine_exports(
        wasm, STREAM_THE_PREVIEW_JS + """
        X.ftw_preview_dng(w, 0, 0, 0, 0);
        const before = X.ftw_out_len(w);
        const first = X.ftw_out(w);
        X.ftw_out_release(w);
        const after = [X.ftw_out(w), X.ftw_out_len(w)];
        const pages = X.memory.buffer.byteLength;
        const reused = X.ftw_alloc(before) === first;
        return [before, after, [reused, X.memory.buffer.byteLength - pages]];
        """, three_frame_preview)
    assert before_release > 666 * (2480 - 2) * 6
    assert after_release == [0, 0]
    assert grown_by_a_second == [True, 0]


@needs_cc
@needs_wasm
def test_engine_a_stopped_previews_dng_is_the_rows_so_far(
        wasm, three_frame_preview):
    half_way, whole, at_the_end = engine_exports(wasm, OPEN_THE_PREVIEW_JS + """
        const half = Math.floor(rawBytes / previewLineBytes / 2) *
                     previewLineBytes;
        X.ftw_stream_feed(w, raw, half);
        X.ftw_strip_print(w, 300, size, size + 4);
        X.ftw_preview_dng(w, 0, 0, 0, 0);
        const halfWay = ftwText();
        X.ftw_stream_feed(w, raw + half, rawBytes - half);
        X.ftw_preview_dng(w, 0, 0, 0, 0);
        const whole = ftwText();
        X.ftw_stream_end(w);
        X.ftw_preview_dng(w, 0, 0, 0, 0);
        return [halfWay, whole, ftwText()];""", three_frame_preview)
    assert half_way == "preview=666 %d\nppi=525\n" % (2480 // 2 - 2)
    assert whole == at_the_end == "preview=666 %d\nppi=525\n" % (2480 - 2)


@needs_cc
@needs_wasm
@pytest.mark.parametrize("starting_over", [
    'X.ftw_job_load(w, ...s(data.job));',
    'X.ftw_stream_begin(w, cal, calBytes, 0, 0, meta[0], meta[1], '
    '...s("24x217"), 0, 1);'])
def test_engine_a_loaded_job_and_a_new_stream_drop_the_preview(
        wasm, three_frame_preview, starting_over):
    kept, dropped = engine_exports(wasm, STREAM_THE_PREVIEW_JS + """
        const kept = X.ftw_preview_dng(w, 0, 0, 0, 0);
        """ + starting_over + """
        return [kept, [X.ftw_preview_dng(w, 0, 0, 0, 0), err()]];""",
        dict(three_frame_preview, job=PREVIEW_JOB.read_text()))
    assert kept == 0
    assert dropped == [REFUSED, "preview: no strip rows"]


@needs_cc
@needs_wasm
def test_engine_dng_description_is_511_bytes_at_most_and_date_exif_or_none(
        wasm, three_frame_preview):
    assert engine_exports(wasm, STREAM_THE_PREVIEW_JS + """
        return [X.ftw_preview_dng(w, ...s("d".repeat(511)), 0, 0),
                [X.ftw_preview_dng(w, ...s("d".repeat(512)), 0, 0), err()],
                X.ftw_preview_dng(w, 0, 0, ...s("2026:11:26 12:00:00")),
                [X.ftw_preview_dng(w, 0, 0, ...s("2026-11-26")), err()]];""",
        three_frame_preview) == [
        0, [REFUSED, "dng: description too long"], 0,
        [REFUSED, "dng: the date is YYYY:MM:DD HH:MM:SS"]]


@needs_cc
@needs_wasm
def test_engine_stream_begin_starts_an_empty_24x217_job_drops_the_preview(
        wasm, three_frame_preview):
    job, frame_1, negative, slide = engine_exports(
        wasm, STREAM_THE_PREVIEW_JS + """
        X.ftw_stream_begin(w, cal, calBytes, 0, 0, meta[0], meta[1], ...s("24x217"), 0, 1);
        X.ftw_job_json(w, 0, 0);
        const job = json();
        const frame1 = X.ftw_preview_dusted(w, 1);
        X.ftw_stream_begin(w, cal, calBytes, 0, 0, meta[0], meta[1], ...s("24x217"), 1, 1);
        X.ftw_job_json(w, 0, 0);
        return [job, frame1, job.film, json().film];""", three_frame_preview)
    assert (job["holder"], job["frames"]) == ("24x217", [])
    assert frame_1 == REFUSED
    assert (negative, slide) == ("neg", "slide")


@needs_cc
@needs_wasm
def test_engine_stream_numbers_frames_from_the_first_frame_given(
        wasm, three_frame_preview):
    numbers, kept, refused, first_error = engine_exports(
        wasm, OPEN_THE_PREVIEW_JS + """
        X.ftw_stream_begin(w, cal, calBytes, 0, 0, meta[0], meta[1], ...s("24x217"), 0, 13);
        X.ftw_stream_feed(w, raw, rawBytes);
        X.ftw_stream_end(w);
        X.ftw_job_json(w, 0, 0);
        const numbers = json().frames.map(f => f.n);
        const kept = numbers.map(n => X.ftw_preview_dusted(w, n) !== -1);
        const refused = [X.ftw_preview_dusted(w, 1)];
        const first = [0, -3, 100000].map(n =>
            [X.ftw_stream_begin(w, cal, calBytes, 0, 0, meta[0], meta[1], ...s("24x217"), 0, n), err()]);
        return [numbers, kept, refused, first];""", three_frame_preview)
    assert numbers == [13, 14, 15]
    assert kept == [True] * 3
    assert refused == [REFUSED]
    assert [e[0] for e in first_error] == [REFUSED] * 3
    assert all("first frame number" in e[1] for e in first_error)


@needs_cc
@needs_wasm
def test_engine_stream_on_3x6x6_finds_frames_at_the_headers_ppi(
        wasm, three_frame_preview):
    job, preview = engine_exports(wasm, """
        const [cal, calBytes] = file(data.base + ".raw.cal");
        const [raw, rawBytes] = file(data.base + ".raw");
        const meta = s(data.meta + "ppi=266.6667\\nholder=3x6x6\\n");
        X.ftw_print_new(w, s("generic-neg")[0]);
        X.ftw_stream_begin(w, cal, calBytes, 0, 0, meta[0], meta[1],
                           ...s("24x217"), 0, 1);
        X.ftw_stream_feed(w, raw, rawBytes);
        X.ftw_stream_end(w);
        X.ftw_job_json(w, 0, 0);
        const job = json();
        X.ftw_preview_dng(w, 0, 0, 0, 0);
        return [job, ftwText()];""", three_frame_preview)
    assert job["holder"] == "3x6x6"
    assert [f["n"] for f in job["frames"]] == [1, 2, 3]
    assert preview == "preview=666 %d\nppi=266.667\n" % (2480 - 2)


@needs_cc
@needs_wasm
def test_engine_stream_is_not_begun_then_open_then_ended(
        wasm, three_frame_preview):
    not_begun, while_open, ended = engine_exports(wasm, """
        const [cal, calBytes] = file(data.base + ".raw.cal");
        const [raw, rawBytes] = file(data.base + ".raw");
        const meta = s(data.meta);
        const notBegun = [[X.ftw_stream_feed(w, raw, 0), err()],
                          [X.ftw_stream_end(w), err()]];
        X.ftw_stream_begin(w, cal, calBytes, 0, 0, meta[0], meta[1], ...s("24x217"), 0, 1);
        X.ftw_job_text(w);
        const job = s(text());
        const whileOpen = [X.ftw_frames_set(w, ...job), err()];
        X.ftw_stream_feed(w, raw, rawBytes);
        X.ftw_stream_end(w);
        X.ftw_job_text(w);
        const sealed = s(text());
        return [notBegun, whileOpen,
                [[X.ftw_stream_feed(w, raw, 0), err()],
                 [X.ftw_stream_end(w), err()],
                 X.ftw_frames_set(w, ...sealed)]];""", three_frame_preview)
    assert not_begun == [[REFUSED, "stream: not begun"]] * 2
    assert while_open == [REFUSED, "the preview is still coming"]
    assert ended == [[REFUSED, "stream: already ended"]] * 2 + [0]


@needs_cc
@needs_wasm
def test_engine_stream_windows_moves_frames_of_the_same_number_only(
        wasm, three_frame_preview):
    moved, again, window = engine_exports(wasm, STREAM_THE_PREVIEW_JS + """
        X.ftw_job_text(w);
        const crops = text().replace(/^(window = )([\\d.]+)/m,
                                     (_, k, mm) => k + (Number(mm) + 1))
            + "\\n[frame 9]\\ntype = full\\ninclude = yes\\nppi = 1729\\n"
            + "bin = 1\\nwindow = 190.000 1.600 20.000 24.400\\n";
        const moved = X.ftw_stream_windows(w, ...s(crops));
        const again = X.ftw_stream_windows(w, ...s(crops));
        X.ftw_job_text(w);
        return [moved, again, /^window = .*$/m.exec(text())[0]];""",
        three_frame_preview)
    assert (moved, again) == (1, 0)
    assert window.startswith("window = 4.")


@needs_cc
@needs_wasm
def test_engine_page_plans_every_frame_at_strip_ppi_old_jobs_keep_no(
        wasm, three_frame_preview):
    streamed, reloaded = engine_exports(wasm, STREAM_THE_PREVIEW_JS + """
        const sizes = () => f64([2450, 2450, 2450])[0];
        const key = () => /^every_frame_at_strip_ppi = .*$/m.exec(text())[0];
        X.ftw_plan(w, sizes(), 0, 3);
        X.ftw_job_text(w);
        const streamed = key();
        X.ftw_job_load(w, ...s(text().replace(key(), "hf_half_res = no")));
        X.ftw_plan(w, sizes(), 0, 3);
        X.ftw_job_text(w);
        return [streamed, key()];""", three_frame_preview)
    assert (streamed, reloaded) == ("every_frame_at_strip_ppi = yes",
                                  "every_frame_at_strip_ppi = no")


def window_files(scan):
    return {"win": str(scan) + ".raw",
            "winMeta": Path(str(scan) + ".raw.txt").read_text()}


OPEN_THE_WINDOW_JS = """
    const [wcal, wcalBytes] = file(data.win + ".cal");
    const [wraw, wrawBytes] = file(data.win);
    const wmeta = s(data.winMeta);
    const windowLineBytes = Number(/^px=(\\d+)$/m.exec(data.winMeta)[1]) * 6;
    const faul = data.faul ? s(data.faul) : [0, 0];
    const jpegBegin = (frame, thumb) => X.ftw_jpeg_begin(
        w, frame, wcal, wcalBytes, ...faul, ...wmeta, thumb);
    const dngBegin = (frame) => X.ftw_dng_begin(
        w, frame, wcal, wcalBytes, ...faul, ...wmeta, 0, 0, 0, 0);
    const feed = (lines, handle) => {
        const left = [];
        for (let at = 0; at < wrawBytes; at += windowLineBytes * 100)
            left.push(lines(w, handle, wraw + at,
                            Math.min(windowLineBytes * 100, wrawBytes - at)));
        return left;
    };
"""
JPEG_SOI, JPEG_SOS, JPEG_EOI = b"\xff\xd8", b"\xff\xda", b"\xff\xd9"


@needs_cc
@needs_wasm
def test_engine_jpeg_handles_take_raw_lines_and_count_the_rows_to_come(
        wasm, three_frame_preview, synthetic_share_window_scan):
    handle, head, twice, not_in_window, left, after_last, jpeg_bytes, \
        tail = engine_exports(wasm, STREAM_THE_PREVIEW_JS +
                              OPEN_THE_WINDOW_JS + """
        const handle = jpegBegin(1, 64);
        const head = Array.from(out());
        const twice = [jpegBegin(1, 0), err()];
        const notInWindow = [jpegBegin(2, 0), err()];
        const left = feed(X.ftw_jpeg_lines, handle);
        const afterLast = [X.ftw_jpeg_lines(w, handle, wraw, windowLineBytes),
                           out().length];
        const jpegBytes = X.ftw_jpeg_end(w, handle);
        return [handle, head, twice, notInWindow, left, afterLast,
                jpegBytes, Array.from(out())];""",
        dict(three_frame_preview, **window_files(synthetic_share_window_scan)))
    head, tail = bytes(head), bytes(tail)
    sos = head.index(JPEG_SOS)
    sos_header_bytes = int.from_bytes(head[sos + 2:sos + 4], "big")
    assert handle == 1
    assert head.startswith(JPEG_SOI) and len(head) == sos + 2 + \
        sos_header_bytes
    assert twice == [REFUSED, "jpeg: that frame is open already"]
    assert not_in_window == [REFUSED, "scan: frame 2 is not in the window"]
    assert left == sorted(left, reverse=True) and left[-1] == 0
    assert after_last == [0, 0]
    assert tail[:jpeg_bytes].endswith(JPEG_EOI)
    thumb = tail[jpeg_bytes:]
    assert thumb.startswith(JPEG_SOI) and thumb.endswith(JPEG_EOI)
    assert max(jpeg_size(thumb)) == 64


@needs_cc
@needs_wasm
def test_engine_jpeg_end_before_the_last_row_refuses_and_ends_the_handle(
        wasm, three_frame_preview, synthetic_share_window_scan):
    early, again, aborted = engine_exports(wasm, STREAM_THE_PREVIEW_JS +
                                           OPEN_THE_WINDOW_JS + """
        const h = jpegBegin(1, 0);
        X.ftw_jpeg_lines(w, h, wraw, windowLineBytes);
        const early = [X.ftw_jpeg_end(w, h), err()];
        const again = [X.ftw_jpeg_end(w, h), err()];
        const a = jpegBegin(1, 0);
        const head = out().join();
        return [early, again, [X.ftw_jpeg_abort(w, a), out().join() === head,
                               X.ftw_jpeg_end(w, a)]];""",
        dict(three_frame_preview, **window_files(synthetic_share_window_scan)))
    assert early[0] == REFUSED and re.fullmatch(r"jpeg: \d+ of \d+ rows",
                                                early[1]), early
    assert again == [REFUSED, "jpeg: no such handle"]
    an_abort_adds_no_bytes = True
    assert aborted == [0, an_abort_adds_no_bytes, REFUSED]


@needs_cc
@needs_wasm
def test_engine_jpeg_orientation_is_5_2_7_4_for_a_turn_of_0_90_180_270(
        wasm, three_frame_preview, synthetic_share_window_scan):
    heads = engine_exports(wasm, STREAM_THE_PREVIEW_JS + OPEN_THE_WINDOW_JS +
                           """
        return [0, 90, 180, 270].map(degrees => {
            X.ftw_print_rotate(w, 1, degrees);
            const h = jpegBegin(1, 0);
            const head = Array.from(out());
            X.ftw_jpeg_abort(w, h);
            return head;
        });""",
        dict(three_frame_preview, **window_files(synthetic_share_window_scan)))
    assert [exif_orientation(bytes(h)) for h in heads] == [5, 2, 7, 4]


@needs_cc
@needs_wasm
def test_engine_detail_set_on_a_frame_is_its_next_jpegs_nr_sensor_chroma(
        wasm, three_frame_preview, synthetic_share_window_scan):
    never_set, set_before_begin = engine_exports(
        wasm, STREAM_THE_PREVIEW_JS + OPEN_THE_WINDOW_JS + """
        const nr = () => {
            const h = jpegBegin(1, 0);
            feed(X.ftw_jpeg_lines, h);
            X.ftw_jpeg_end(w, h);
            return ftwText().match(/^nr_(sensor|chroma)=.*$/gm);
        };
        const neverSet = nr();
        X.ftw_detail(w, 1, 3, 1.5);
        return [neverSet, nr()];""",
        dict(three_frame_preview, **window_files(synthetic_share_window_scan)))
    assert never_set == ["nr_sensor=1", "nr_chroma=2"]
    assert set_before_begin == ["nr_sensor=3", "nr_chroma=1.5"]


@needs_cc
@needs_wasm
def test_engine_dng_text_is_its_box_in_the_window_and_its_ppi(
        wasm, synthetic_share_window_scan):
    said = engine_exports(wasm, OPEN_THE_WINDOW_JS + """
        dngBegin(1);
        return ftwText();""", window_files(synthetic_share_window_scan))
    first_row, first_column, rows, columns, ppi = map(int, re.fullmatch(
        r"box=(\d+) (\d+) (\d+) (\d+)\nppi=(\d+)\n", said).groups())
    assert ppi == SHARE_WINDOW_PPI
    assert rows == round(36 / 25.4 * SHARE_WINDOW_PPI)
    assert first_row > 0 and first_column > 0 and columns < rows


@needs_cc
@needs_wasm
def test_engine_dng_of_the_whole_window_is_orientation_5_even_turned(
        wasm, synthetic_share_window_scan):
    whole, frame_1 = engine_exports(wasm, OPEN_THE_WINDOW_JS + """
        X.ftw_print_new(w, s("generic-neg")[0]);
        X.ftw_print_rotate(w, 0, 90);
        X.ftw_print_rotate(w, 1, 90);
        return [0, 1].map(frame => {
            const h = dngBegin(frame);
            const head = Array.from(out());
            X.ftw_dng_abort(w, h);
            return head;
        });""", window_files(synthetic_share_window_scan))
    assert dng_tags(bytes(whole))[TIFF_ORIENTATION][2] == 5
    assert dng_tags(bytes(frame_1))[TIFF_ORIENTATION][2] == 2


@needs_cc
@needs_wasm
def test_engine_dng_end_before_the_last_row_refuses_and_ends_the_handle(
        wasm, synthetic_share_window_scan):
    left, early, again = engine_exports(wasm, OPEN_THE_WINDOW_JS + """
        const h = dngBegin(1);
        const left = X.ftw_dng_lines(w, h, wraw, wrawBytes / 2 -
                                     (wrawBytes / 2) % windowLineBytes);
        return [left, [X.ftw_dng_end(w, h), err()],
                [X.ftw_dng_end(w, h), err()]];""",
        window_files(synthetic_share_window_scan))
    rows = round(36 / 25.4 * SHARE_WINDOW_PPI)
    assert early == [REFUSED, "dng: %d of %d rows" % (rows - left, rows)]
    assert again == [REFUSED, "dng: no such handle"]


@needs_cc
@needs_wasm
def test_engine_a_whole_window_dng_made_between_a_frames_lines_changes_neither(
        wasm, synthetic_share_window_scan):
    alone, together = engine_exports(wasm, OPEN_THE_WINDOW_JS + """
        const ended = (h) => (X.ftw_dng_end(w, h), JSON.parse(said()));
        const said = () => new TextDecoder().decode(out());
        const alone = [1, 0].map((frame) => {
            const h = dngBegin(frame);
            feed(X.ftw_dng_lines, h);
            return ended(h);
        });
        const frame = dngBegin(1);
        let whole = 0;
        feed((_, h, at, bytes) => {
            X.ftw_dng_lines(w, h, at, bytes);
            if (!whole) whole = dngBegin(0);
            return X.ftw_dng_lines(w, whole, at, bytes);
        }, frame);
        return [alone, [ended(frame), ended(whole)]];""",
        window_files(synthetic_share_window_scan))
    assert together == alone
    assert alone[0]["sha256"] != alone[1]["sha256"]


DARK_LINES_TO_LIGHT = range(3, 6)
LAMP_BLOCK_PX = 64


def scan_with_dark_lines_part_lit(scan, folder, lit_blocks_above_dark_dn):
    folder.mkdir()
    base = folder / "job_win01"
    for ending in (".raw", ".raw.txt"):
        shutil.copyfile(str(scan) + ending, str(base) + ending)
    calibration = array.array("H", Path(str(scan) + ".raw.cal").read_bytes())
    values_per_line = int(window_txt_keys(scan)["px"]) * 3
    for line in DARK_LINES_TO_LIGHT:
        for value in range(values_per_line):
            if value // 3 // LAMP_BLOCK_PX % 2 == 1:
                calibration[line * values_per_line + value] += \
                    lit_blocks_above_dark_dn
    Path(str(base) + ".raw.cal").write_bytes(calibration.tobytes())
    return base


@needs_cc
@needs_wasm
@pytest.mark.parametrize("begin, lines, end", [
    ("dngBegin(1)", "X.ftw_dng_lines", "X.ftw_dng_end"),
    ("jpegBegin(1, 0)", "X.ftw_jpeg_lines", "X.ftw_jpeg_end")])
def test_engine_leaves_faintly_lit_calibration_lines_out_like_brightly_lit(
        wasm, three_frame_preview, synthetic_share_window_scan, tmp_path,
        begin, lines, end):
    def file_with_lines_lit(name, lit_blocks_above_dark_dn):
        scan = scan_with_dark_lines_part_lit(
            synthetic_share_window_scan, tmp_path / name,
            lit_blocks_above_dark_dn)
        ended, pieces = engine_exports(
            wasm, STREAM_THE_PREVIEW_JS + OPEN_THE_WINDOW_JS + """
            const handle = %s;
            const hash = require("crypto").createHash("sha256");
            const pieces = [hash.copy().update(out()).digest("hex")];
            for (let at = 0; at < wrawBytes; at += windowLineBytes * 100) {
                %s(w, handle, wraw + at,
                   Math.min(windowLineBytes * 100, wrawBytes - at));
                pieces.push(hash.copy().update(out()).digest("hex"));
            }
            return [%s(w, handle), pieces];""" % (begin, lines, end),
            dict(three_frame_preview, **window_files(scan)))
        assert ended >= 0
        return pieces
    faint_enough_to_pass_for_dark, clearly_not_dark = 100, 1500
    assert file_with_lines_lit("faint", faint_enough_to_pass_for_dark) == \
        file_with_lines_lit("bright", clearly_not_dark)


STUCK_COLUMN, STUCK_GREEN_DN = 455, 25
CCD_AXIS_PIXEL = 4118


def scan_with_a_stuck_green_column(scan, folder, binning, stuck_dn):
    folder.mkdir()
    base = folder / "job_win01"
    keys = window_txt_keys(scan)
    values_per_line = int(keys["px"]) * 3
    left_neighbour = (STUCK_COLUMN - 1) * 3
    for ending in (".raw", ".raw.cal"):
        values = array.array("H", Path(str(scan) + ending).read_bytes())
        for line in range(0, len(values), values_per_line):
            at = line + left_neighbour
            values[at:at + 9] = values[at:at + 3] * 3
        if ending == ".raw":
            lines = len(values) // values_per_line
            for line in range(lines // 3, lines * 2 // 3):
                values[line * values_per_line + STUCK_COLUMN * 3 + 1] += \
                    stuck_dn
        Path(str(base) + ending).write_bytes(values.tobytes())
    axis_at_bin_1 = CCD_AXIS_PIXEL - REF_CCD_LEAD_IN_PIXELS
    first_pixel = max(0, int(keys["x"]) - axis_at_bin_1 +
                      axis_at_bin_1 // binning)
    Path(str(base) + ".raw.txt").write_text(re.sub(
        r"(?m)^bin=1$", "bin=%d" % binning, re.sub(
            r"(?m)^x=\d+$", "x=%d" % first_pixel,
            Path(str(scan) + ".raw.txt").read_text())))
    first_table_pixel = (first_pixel + STUCK_COLUMN) * binning + \
        REF_FAULTY_TABLE_LEAD_IN_PIXELS
    return base, first_table_pixel


def green_faulty_table(ccd_pixel):
    return "Faul Pixs\n100\t0\n100\t0\n%d\t+999\n100\t0\n" % ccd_pixel


@needs_cc
@needs_wasm
@pytest.mark.parametrize("binning", [1, 2, 12])
@pytest.mark.parametrize("begin, lines, end", [
    ("dngBegin(1)", "X.ftw_dng_lines", "X.ftw_dng_end"),
    ("jpegBegin(1, 0)", "X.ftw_jpeg_lines", "X.ftw_jpeg_end")])
def test_engine_a_listed_stuck_green_column_becomes_its_neighbours_mix(
        wasm, three_frame_preview, synthetic_share_window_scan, tmp_path,
        begin, lines, end, binning):
    def written(name, stuck_dn, table_from_ccd_pixel=lambda ccd: None):
        scan, ccd_pixel = scan_with_a_stuck_green_column(
            synthetic_share_window_scan, tmp_path / name, binning, stuck_dn)
        ended, sha256 = engine_exports(
            wasm, STREAM_THE_PREVIEW_JS + OPEN_THE_WINDOW_JS + """
            const handle = %s;
            if (handle < 0) return [handle, err()];
            const hash = require("crypto").createHash("sha256").update(out());
            for (let at = 0; at < wrawBytes; at += windowLineBytes * 100) {
                %s(w, handle, wraw + at,
                   Math.min(windowLineBytes * 100, wrawBytes - at));
                hash.update(out());
            }
            return [%s(w, handle), hash.update(out()).digest("hex")];""" % (
                begin, lines, end),
            dict(three_frame_preview, faul=table_from_ccd_pixel(ccd_pixel),
                 **window_files(scan)))
        assert ended >= 0, sha256
        return sha256
    neighbours_mix = written("even", 0)
    stuck = written("stuck", STUCK_GREEN_DN)
    assert stuck != neighbours_mix
    assert written("listed", STUCK_GREEN_DN,
                   green_faulty_table) == neighbours_mix
    assert written("last-of-its-bin", STUCK_GREEN_DN,
                   lambda ccd: green_faulty_table(ccd + binning - 1)) == \
        neighbours_mix
    columns_to_the_windows_end = int(
        window_txt_keys(synthetic_share_window_scan)["px"]) - STUCK_COLUMN
    assert written("outside", STUCK_GREEN_DN, lambda ccd: green_faulty_table(
        ccd + columns_to_the_windows_end * binning)) == stuck


@pytest.fixture(scope="module")
def frame_1_dng(tools, synthetic_share_window_scan, tmp_path_factory):
    out, _, r = dng_run(tools, tmp_path_factory.mktemp("frame_dng"),
                        [Path(str(synthetic_share_window_scan) + ".raw")])
    assert r.returncode == 0, r.stderr
    return str(out / "dng_frame01.dng")


OPEN_THE_DNG_JS = """
    X.ftw_print_new(w, s("generic-neg")[0]);
    const [dng, dngBytes] = file(data.dng);
    const headBytes = 256 * 1024;
    const fields = () => Object.fromEntries(
        ftwText().trim().split("\\n").map(l => l.split("=")).map(
            ([k, v]) => [k, Number(v)]));
    const [size] = i32([0, 0]);
    const printedSize = () =>
        Array.from(new Int32Array(X.memory.buffer, size, 2));
"""


@needs_cc
@needs_wasm
def test_engine_render_text_says_where_the_rows_are_6_bytes_a_column(
        wasm, frame_1_dng):
    said = engine_exports(wasm, OPEN_THE_DNG_JS + """
        X.ftw_render_begin(w, 1, dng, headBytes, dngBytes, 0);
        return fields();""", {"dng": frame_1_dng})
    b = Path(frame_1_dng).read_bytes()
    columns, rows, pixels = dng_pixels(b)
    assert said == {"rows": rows, "columns": columns,
                    "data": len(b) - len(pixels), "row_bytes": columns * 6}


@needs_cc
@needs_wasm
def test_engine_render_measures_every_row_before_it_prints_them(
        wasm, frame_1_dng):
    refused, left, head, fresh = engine_exports(wasm, OPEN_THE_DNG_JS + """
        X.ftw_render_begin(w, 1, dng, headBytes, dngBytes, 0);
        const f = fields(), first = dng + f.data;
        const refused = [X.ftw_render_rows(w, first, f.row_bytes), err()];
        const left = [X.ftw_render_measure(w, first, f.row_bytes * 10),
                      X.ftw_render_measure(w, first + f.row_bytes * 10,
                                           f.row_bytes * (f.rows - 10))];
        const head = Array.from(out().slice(0, 2));
        X.ftw_render_begin(w, 1, dng, headBytes, dngBytes, 0);
        return [refused, left, head,
                [X.ftw_render_rows(w, first, f.row_bytes), err()]];""",
        {"dng": frame_1_dng})
    rows = dng_pixels(Path(frame_1_dng).read_bytes())[1]
    assert refused == [REFUSED, "render: its rows measured first"]
    assert left == [rows - 10, 0]
    assert bytes(head) == JPEG_SOI
    a_begin_lets_the_open_render_go = refused
    assert fresh == a_begin_lets_the_open_render_go


def dng_at_ppi(dng_path, ppi, tmp_path):
    b = bytearray(Path(dng_path).read_bytes())
    struct.pack_into("<II", b, dng_tags(b)[TIFF_X_RESOLUTION][2], ppi, 1)
    out = tmp_path / ("at_%d_ppi.dng" % ppi)
    out.write_bytes(b)
    return str(out)


DEVELOP_THE_DNG_JS = """
    const [p, n] = s(data.print);
    if (X.ftw_print_load(w, p, n) ||
        (data.nrOff && X.ftw_detail(w, 1, 0, 0)))
        throw new Error(err());
    const [dng, dngBytes] = file(data.dng);
    if (X.ftw_render_begin(w, 1, dng, 256 * 1024, dngBytes, 256))
        throw new Error(err());
    const f = Object.fromEntries(ftwText().trim().split("\\n").map(
        l => l.split("=")).map(([k, v]) => [k, Number(v)]));
    const first = dng + f.data, all = f.row_bytes * f.rows;
    if (X.ftw_render_measure(w, first, all) !== 0) throw new Error(err());
    const jpeg = [out()];
    if (X.ftw_render_rows(w, first, all) !== 0) throw new Error(err());
    jpeg.push(out());
    const tail = X.ftw_render_end(w);
    if (tail < 0) throw new Error(err());
    const end = out(), fs = require("fs");
    fs.writeFileSync(data.jpeg, Buffer.concat([...jpeg, end.slice(0, tail)]));
    fs.writeFileSync(data.thumb, end.slice(tail));
    return null;
"""

DEVELOP_BAND_ROWS = 128
WINDOW_DUMP_1730_PPI_FRAME_DNG_COLUMNS_AND_ROWS = {"columns": 1626, "rows": 2452}
JPEG_AND_256_PX_THUMB_SHA256_ON_MAIN_30EE6F0_BEFORE_BANDS_NOISE_REDUCED = (
    "4c7f612b8eb08fc50b178d9a222f73daf16556d3db595d17e7de5183a7658a39",
    "54e2b9cdf3793eb4d9c497db62d808c70273b713af5aa65fb168216a2291b448")
JPEG_AND_256_PX_THUMB_SHA256_ON_MAIN_30EE6F0_BEFORE_BANDS_UNREDUCED = (
    "4a081f06c3cb19479e17e5597e2b37bf084f44095ad74d56598ca6fde95a97ca",
    "6c1d0383424d14faf4c86f26ecd43d07f955f1e787ac336d7984e7a2d1fa105f")
KEPT_FILES_LOG_LINE_START = "KEPT_TAR_XZ_BASE64:"
KEPT_FILES_LOG_LINE_BASE64_LENGTH = 500
UNPACK_KEPT_FILES_FROM_A_LOG = (
    "grep -oP '%s\\K[A-Za-z0-9+/=]+' LOG | base64 -d | tar -xJ"
    % KEPT_FILES_LOG_LINE_START)


def print_files_into_the_log_that_outlives_the_ci_container(paths):
    archive = io.BytesIO()
    with tarfile.open(fileobj=archive, mode="w:xz") as tar:
        for path in paths:
            tar.add(path, arcname=path.name)
    text = base64.b64encode(archive.getvalue()).decode("ascii")
    for at in range(0, len(text), KEPT_FILES_LOG_LINE_BASE64_LENGTH):
        print(KEPT_FILES_LOG_LINE_START +
              text[at:at + KEPT_FILES_LOG_LINE_BASE64_LENGTH])


def assert_develop_is_pinned_or_keep_its_files(dng, jpeg, thumb, want):
    got = tuple(hashlib.sha256(path.read_bytes()).hexdigest()
                for path in (jpeg, thumb))
    if got == want:
        return
    kept = [dng, jpeg, thumb]
    if os.environ.get("CI"):
        print_files_into_the_log_that_outlives_the_ci_container(kept)
        where = ("%s are in this job's whole log, LOG here: %s" % (
            ", ".join(path.name for path in kept),
            UNPACK_KEPT_FILES_FROM_A_LOG))
    else:
        where = "kept: " + " ".join(map(str, kept))
    pytest.fail("the JPEG and thumbnail SHA-256 are\n%s, pinned are\n%s\n%s"
                % (got, want, where))


@needs_cc
@needs_wasm
def test_develop_in_bands_keeps_the_jpeg_bytes_of_a_frame_whose_last_band_is_short(
        tools, wasm, tmp_path):
    run_make("-C", LIBFT, "test/window_dump")
    subprocess.run([str(LIBFT / "test" / "window_dump"),
                    str(tmp_path / "job_win01"), "1730"], check=True,
                   capture_output=True)
    strip_print = tmp_path / "strip.print"
    strip_print.write_text("emulsion = generic-neg\n\n[frame 1]\n"
                           "cmyd = 0 0 0 0\n")
    dngs, _, r = dng_run(tools, tmp_path, [tmp_path / "job_win01.raw"],
                         "--frame", 1, "--print", strip_print)
    assert r.returncode == 0, r.stderr
    dng = dngs / "dng_frame01.dng"
    size = dng_columns_and_rows(dng.read_bytes())
    assert size == WINDOW_DUMP_1730_PPI_FRAME_DNG_COLUMNS_AND_ROWS
    assert size["rows"] % DEVELOP_BAND_ROWS != 0
    jpg, r = render_run(tools, dng, strip_print, 1, tmp_path / "jpg",
                        "--thumb", 256)
    assert jpg is not None, r.stderr
    assert_develop_is_pinned_or_keep_its_files(
        dng, tmp_path / "jpg" / "render_frame01.jpg",
        tmp_path / "jpg" / "render_frame01.thumb.jpg",
        JPEG_AND_256_PX_THUMB_SHA256_ON_MAIN_30EE6F0_BEFORE_BANDS_NOISE_REDUCED)
    wasm_jpeg = tmp_path / "wasm_render_frame01.jpg"
    wasm_thumb = tmp_path / "wasm_render_frame01.thumb.jpg"
    for is_noise_reduction_off, want in (
            (False,
             JPEG_AND_256_PX_THUMB_SHA256_ON_MAIN_30EE6F0_BEFORE_BANDS_NOISE_REDUCED),
            (True,
             JPEG_AND_256_PX_THUMB_SHA256_ON_MAIN_30EE6F0_BEFORE_BANDS_UNREDUCED)):
        engine_exports(wasm, DEVELOP_THE_DNG_JS, {
            "print": strip_print.read_text(), "dng": str(dng),
            "nrOff": is_noise_reduction_off, "jpeg": str(wasm_jpeg),
            "thumb": str(wasm_thumb)})
        assert_develop_is_pinned_or_keep_its_files(
            dng, wasm_jpeg, wasm_thumb, want)


def every_kept_row(dng_path, tmp_path):
    columns, rows, pixels = dng_pixels(Path(dng_path).read_bytes())
    row_bytes = columns * 6
    step = rows // round(rows * 1220 / 3000)
    out = tmp_path / "kept_rows"
    out.write_bytes(b"".join(pixels[r * row_bytes:(r + 1) * row_bytes]
                             for r in range(0, rows, step)))
    return str(out)


@needs_cc
@needs_wasm
def test_engine_look_is_the_dng_at_full_res_when_it_fits(wasm, frame_1_dng):
    large = engine_exports(wasm, OPEN_THE_DNG_JS + """
        X.ftw_look_begin(w, 1, dng, headBytes, dngBytes, 5000);
        return fields();""", {"dng": frame_1_dng})
    columns, rows, _ = dng_pixels(Path(frame_1_dng).read_bytes())
    assert (large["rows"], large["columns"], large["row_bytes"]) == \
        (rows, columns, columns * 6)
    assert (large["width"], large["height"], large["row_step"]) == \
        (columns, rows, 1)


@needs_cc
@needs_wasm
def test_engine_look_bins_to_a_dust_measured_ppi_reading_one_row_in_a_step(
        wasm, frame_1_dng, tmp_path):
    dng = dng_at_ppi(frame_1_dng, 3000, tmp_path)
    look = engine_exports(wasm, OPEN_THE_DNG_JS + """
        X.ftw_look_begin(w, 1, dng, headBytes, dngBytes, 600);
        return fields();""", {"dng": dng})
    columns, rows, _ = dng_pixels(Path(dng).read_bytes())
    assert look["look_ppi"] == 1220
    assert look["height"] == round(rows * 1220 / 3000)
    assert look["width"] == round(columns * 1220 / 3000)
    assert look["row_step"] == rows // look["height"] == 2


@needs_cc
@needs_wasm
def test_engine_look_rows_count_down_per_copy_and_no_rows_start_it_again(
        wasm, frame_1_dng, tmp_path):
    dng = dng_at_ppi(frame_1_dng, 3000, tmp_path)
    left, restarted, cleaned_missing, printed, said, scanned, cleaned = \
        engine_exports(wasm, OPEN_THE_DNG_JS + """
        X.ftw_look_begin(w, 1, dng, headBytes, dngBytes, 600);
        const f = fields();
        const kept = Math.ceil(f.rows / f.row_step);
        const [keptRows] = file(data.kept);
        const left = [X.ftw_look_rows(w, 0, keptRows, f.row_bytes * 10)];
        const restarted = X.ftw_look_rows(w, 0, 0, 0);
        left.push(X.ftw_look_rows(w, 0, keptRows, f.row_bytes * kept));
        const missing = [X.ftw_look_print(w, 1, 300, size, size + 4), err()];
        X.ftw_print_rotate(w, 1, 270);
        const printed = [X.ftw_look_print(w, 0, 300, size, size + 4),
                         ...printedSize(), out().length];
        const said = ftwText();
        X.ftw_look_scanned_dng_rows(w);
        const scanned = fields(), look = out();
        const [lookAt] = u16(Array.from(new Uint16Array(look.buffer)));
        X.ftw_look_rows(w, 1, lookAt, look.length);
        X.ftw_look_print(w, 1, 300, size, size + 4);
        return [[left, kept], restarted, missing, printed, said,
                [scanned, look.length, f.width, f.height], printedSize()];""",
        {"dng": dng, "kept": every_kept_row(dng, tmp_path)})
    (counts, kept) = left
    assert counts == [kept - 10, 0] and restarted == kept
    assert cleaned_missing == [REFUSED, "look: the cleaned rows still to come"]
    rc, width, height, rgba_bytes = printed
    assert rc == 0 and height == 300 and rgba_bytes == width * height * 4
    assert said == "orientation=4\n"
    fields_of_scanned, look_bytes, look_width, look_height = scanned
    assert (fields_of_scanned["columns"], fields_of_scanned["rows"]) == \
        (look_width, look_height)
    assert look_bytes == look_width * look_height * 6
    assert cleaned == [width, height]


LONE_DNG_DESCRIPTION = ("holder=24x217 ppi=750 bin=2 scan=2026-12-05_001 "
                        "emulsion=fujichrome-velvia-100 frame=4")


@pytest.fixture(scope="module")
def lone_frame_dng(tools, synthetic_share_window_scan, tmp_path_factory):
    d = tmp_path_factory.mktemp("lone_dng")
    window = Path(str(synthetic_share_window_scan) + ".raw")
    for sibling in window.parent.iterdir():
        if sibling.name.startswith(window.name):
            shutil.copyfile(sibling, d / sibling.name)
    (d / (window.name + ".desc")).write_text(
        LONE_DNG_DESCRIPTION + "\n2026:12:05 12:00:00\n")
    out, _, r = dng_run(tools, d, [d / window.name])
    assert r.returncode == 0, r.stderr
    return str(out / "dng_frame01.dng")


LOOK_A_LONE_DNG_JS = """
    const [dng, dngBytes] = file(data.dng);
    const headBytes = Math.min(256 * 1024, dngBytes);
    const fields = () => Object.fromEntries(
        ftwText().trim().split("\\n").map(l => l.split("=")).map(
            ([k, v]) => [k, Number(v)]));
    const [size] = i32([0, 0]);
    const lone = () => {
        const rc = X.ftw_look_lone_dng(w, dng, headBytes, dngBytes, 5000);
        if (rc < 0) return [rc, err()];
        const said = json(), f = fields();
        X.ftw_look_rows(w, 0, dng + f.data, f.row_bytes * f.rows);
        return [rc, said, f.look_ppi, f.row_step];
    };
    const printWith = (stock, turn) => {
        X.ftw_print_new(w, s(stock)[0]);
        X.ftw_print_rotate(w, data.frame, turn || 0);
        const rc = X.ftw_look_print(w, 0, 300, size, size + 4);
        return rc < 0 ? [rc, err()] : [rc, ftwText()];
    };
"""


@needs_cc
@needs_wasm
def test_engine_look_of_a_lone_dng_takes_frame_and_film_from_its_words_at_a_dust_ppi(
        wasm, lone_frame_dng):
    assert dng_ascii_tag(Path(lone_frame_dng).read_bytes(),
                         TIFF_IMAGE_DESCRIPTION) == LONE_DNG_DESCRIPTION
    opened, slide, negative, turned, with_a_job = engine_exports(
        wasm, LOOK_A_LONE_DNG_JS + """
        const opened = lone();
        const slide = printWith("fujichrome-velvia-100");
        const negative = printWith("generic-neg");
        const turned = printWith("generic-neg", 90);
        X.ftw_print_new(w, s("fujichrome-velvia-100")[0]);
        X.ftw_look_begin(w, 4, dng, headBytes, dngBytes, 5000);
        const f = fields();
        X.ftw_look_rows(w, 0, dng + f.data, f.row_bytes * f.rows);
        X.ftw_print_rotate(w, 4, 0);
        return [opened, slide, negative, turned,
                [X.ftw_look_print(w, 0, 300, size, size + 4), err()]];""",
        {"dng": lone_frame_dng, "frame": 4})
    assert opened == [0, {"frame": 4, "emulsion": "fujichrome-velvia-100",
                          "scan": "2026-12-05_001"}, 525, 1]
    assert slide == [0, "orientation=5\n"]
    assert negative == [0, "orientation=5\n"]
    assert turned == [0, "orientation=2\n"]
    assert with_a_job == [REFUSED,
                          "the strip is negative film; the emulsion prints "
                          "slides"]


def dng_with_short_tag(dng_path, tag, value, tmp_path):
    b = bytearray(Path(dng_path).read_bytes())
    ifd = struct.unpack_from("<I", b, 4)[0]
    for i in range(struct.unpack_from("<H", b, ifd)[0]):
        at = ifd + 2 + 12 * i
        if struct.unpack_from("<H", b, at)[0] == tag:
            struct.pack_into("<H", b, at + 8, value)
    out = tmp_path / ("tag_%d_is_%d.dng" % (tag, value))
    out.write_bytes(b)
    return str(out)


@needs_cc
@needs_wasm
def test_engine_look_of_a_lone_dng_without_words_turns_from_its_orientation(
        wasm, frame_1_dng, tmp_path):
    upright = dng_with_short_tag(frame_1_dng, TIFF_ORIENTATION, 1, tmp_path)
    not_linear = dng_with_short_tag(frame_1_dng, TIFF_PHOTOMETRIC, 2,
                                    tmp_path)
    opened, printed, turned, refused, refused_again = engine_exports(
        wasm, LOOK_A_LONE_DNG_JS + """
        const opened = lone();
        const printed = printWith("generic-neg");
        const turned = printWith("generic-neg", 90);
        const [junk, junkBytes] = file(data.not_linear);
        return [opened, printed, turned,
                [X.ftw_look_lone_dng(w, junk, junkBytes, junkBytes, 5000),
                 err()],
                [X.ftw_look_print(w, 0, 300, size, size + 4), err()]];""",
        {"dng": upright, "not_linear": not_linear, "frame": 1})
    assert opened == [0, {"frame": 1, "emulsion": None, "scan": None}, 525,
                      1]
    assert printed == [0, "orientation=1\n"]
    assert turned == [0, "orientation=6\n"]
    assert refused == [REFUSED,
                       "dng: not LinearRaw (only this writer's DNGs)"]
    assert refused_again == [REFUSED, "look: none begun"]


@needs_cc
@needs_wasm
def test_engine_edge_answers_preview_lines_with_a_preview_and_join_ends_it(
        wasm, tmp_path):
    window = write_edge_window(tmp_path, [10, 15], [300, 600])
    no_preview, with_preview, joined, after_join = engine_exports(wasm, """
        const [cal, calBytes] = file(data.win + ".cal");
        const [raw, rawBytes] = file(data.win);
        const meta = s(data.meta);
        const scan = (preview) => {
            X.ftw_edge_begin(w, 2550, cal, calBytes, meta[0], meta[1], 2.0,
                             ...preview);
            X.ftw_edge_lines(w, raw, rawBytes);
            return json().blocks[0];
        };
        X.ftw_focusmap_use(w, s("24x217")[0]);
        const none = scan([0, 0]);
        const withPreview = scan(s("px=666\\nx=2\\nbin=12\\n"));
        X.ftw_edge_end(w);
        const joined = X.ftw_edge_join(w, 1);
        return [none, withPreview, joined,
                [X.ftw_edge_lines(w, raw, rawBytes), err()]];""",
        {"win": str(window), "meta": Path(str(window) + ".txt").read_text()})
    assert list(no_preview) == ["block", "mm", "edges", "spread", "verdict"]
    assert list(with_preview) == ["block", "mm", "at", "edges", "spread",
                                  "verdict"]
    assert joined == 2
    assert after_join == [REFUSED, "edge check: not begun"]


@needs_cc
@needs_wasm
def test_engine_text_fields_have_their_own_buffer_out_and_ftw_text_stay(
        wasm, synthetic_share_window_scan):
    said, fields, said_after, out_kept = engine_exports(
        wasm, OPEN_THE_WINDOW_JS + """
        dngBegin(1);
        const said = ftwText(), head = Array.from(out());
        X.ftw_text_fields(w);
        const kept = Array.from(out());
        return [said, fieldsJson(), ftwText(),
                kept.length > 0 && kept.every((b, i) => b === head[i]) &&
                kept.length === head.length];""",
        window_files(synthetic_share_window_scan))
    assert said_after == said and out_kept
    assert list(fields) == ["box", "ppi"]
    assert fields["ppi"] == SHARE_WINDOW_PPI
