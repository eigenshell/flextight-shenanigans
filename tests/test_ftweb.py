# SPDX-License-Identifier: GPL-2.0-or-later
"""The web page's engine (quixote/engine) makes the CLI's JPEGs: ftweb_cli
(the engine driven from files) against ftdev cut + ftdev print --roll on
synthetic window scans, one frame a call (the engine balances each frame
on its own: per-frame balance); and the engine compiled to wasm32 makes
the same bytes as native (skipped without the wasi-sdk or node)."""
import types
import hashlib
import json
import math
import os
import re
import shutil
import struct
import subprocess
import zipfile
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parent.parent
LIBFT = ROOT / "libft"
FTDEV = ROOT / "ftdev"
FTWEB = ROOT / "quixote" / "engine"
needs_cc = pytest.mark.skipif(
    shutil.which("make") is None or shutil.which("cc") is None,
    reason="needs make and a C compiler")

# frame 2 is turned: every byte check below covers the turn
PRINT = "emulsion = generic-neg\n\n[frame 2]\ncmyd = 3 -2 0 1\n" \
        "rotate = 90\n\n[frame 9]\ncmyd = 0 0 0 2\n"


def make(*args):
    r = subprocess.run(["make", "-s", *map(str, args)], capture_output=True,
                       text=True)
    assert r.returncode == 0, r.stdout + r.stderr


def jpeg_size(b):
    """(w, h) from the SOF0 marker"""
    i = b.index(b"\xff\xc0")
    return int.from_bytes(b[i + 7:i + 9], "big"), \
        int.from_bytes(b[i + 5:i + 7], "big")


@pytest.fixture(scope="module")
def tools():
    make("-C", FTDEV)
    make("-C", FTWEB)
    make("-C", LIBFT, "test/window_dump")
    return FTDEV / "ftdev", FTWEB / "ftweb_cli"


# the windows' ppi: half window_dump's 1500 (a quarter of the pixels;
# the share size halves with it, still a downscale)
WIN_PPI = 750


@pytest.fixture(scope="module")
def window_scan(tools, tmp_path_factory):
    """window_dump's scan, made once: windows() copies it"""
    base = tmp_path_factory.mktemp("window") / "job_win01"
    subprocess.run([str(LIBFT / "test" / "window_dump"), str(base),
                    str(WIN_PPI)], check=True)
    return base


@needs_cc
def test_version(tools):
    # pinned: the release name is a wire literal
    r = subprocess.run([str(tools[1]), "--version"], capture_output=True,
                       text=True)
    assert (r.returncode, r.stdout) == (0, "ftweb 1.0.0-alpha1\n")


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


@pytest.fixture(scope="module")
def both(tools, window_scan, tmp_path_factory):
    """the CLI's and the engine's outputs for the same windows"""
    ftdev, cli = tools
    tmp = tmp_path_factory.mktemp("ftweb")
    a = windows(tmp / "cli", window_scan)
    for w in a:
        r = subprocess.run([str(ftdev), "cut", str(w)], capture_output=True,
                           text=True)
        assert r.returncode == 0, r.stderr
    # per-frame balance: the CLI's reference prints each frame alone
    err = ""
    for n in (1, 2, 3):
        dng = str(tmp / "cli" / ("job_frame%02d.dng" % n))
        r = subprocess.run([str(ftdev), "print", dng, "--roll",
                            str(tmp / "cli" / "strip.print")],
                           capture_output=True, text=True)
        assert r.returncode == 0, r.stderr
        err += r.stderr
    pr = types.SimpleNamespace(stderr=err)
    b = windows(tmp / "web", window_scan)
    out = tmp / "web" / "out"
    out.mkdir()
    wr = subprocess.run([str(cli), "--print", str(tmp / "web" / "strip.print"),
                         "-o", str(out), "--display", "2", "400",
                         *map(str, b)], capture_output=True, text=True)
    assert wr.returncode == 0, wr.stderr
    return tmp / "cli", out, pr, wr


@needs_cc
def test_engine_makes_the_cli_jpegs(both):
    cli, web, _, _ = both
    for n in (1, 2, 3):
        name = "job_frame%02d.jpg" % n
        a, b = (cli / name).read_bytes(), (web / name).read_bytes()
        assert a[:2] == b"\xff\xd8" and len(a) > 10000
        assert a == b, name
        assert (cli / (name + ".txt")).read_bytes() == \
            (web / (name + ".txt")).read_bytes()
    # the clicks reached the prints
    t2 = (web / "job_frame02.jpg.txt").read_text()
    assert "\ncmyd=3 -2 0 1\n" in t2
    # the turn: frame 2 portrait, the others as scanned
    assert t2.endswith("\nrotate=90\n")
    assert "rotate=" not in (web / "job_frame01.jpg.txt").read_text()
    w1, h1 = jpeg_size((web / "job_frame01.jpg").read_bytes())
    w2, h2 = jpeg_size((web / "job_frame02.jpg").read_bytes())
    assert w1 > h1 and (w2, h2) == (h1, w1)
    assert (web / "job_frame01.jpg").read_bytes() != \
        (web / "job_frame02.jpg").read_bytes()


@needs_cc
def test_engine_notes_are_the_cli_warnings(both):
    _, _, pr, wr = both
    assert "[frame 9] is not in the job: ignored" in pr.stderr
    assert "warning: strip.print: [frame 9] is not in the job: ignored" \
        in wr.stderr
    # per-frame balance: one frame is the whole "roll", said by the CLI;
    # the engine balances every frame alone by design and says nothing
    assert "note: 1 frame: print a roll's frames together" in pr.stderr
    assert "print a roll's frames together" not in wr.stderr


@needs_cc
def test_engine_balances_each_frame_alone(tools, window_scan, both,
                                          tmp_path):
    """a frame's print does not depend on the other frames of the strip:
    frame 1 printed with frames 2 and 3 (3: another film base) beside it
    (both) is frame 1 printed alone"""
    _, cli = tools
    _, web, _, _ = both
    b = windows(tmp_path / "web", window_scan)
    out = tmp_path / "out"
    out.mkdir()
    r = subprocess.run([str(cli), "--print", str(tmp_path / "web" /
                                                 "strip.print"),
                        "-o", str(out), str(b[0])],
                       capture_output=True, text=True)
    assert r.returncode == 0, r.stderr
    assert (out / "job_frame01.jpg").read_bytes() == \
        (web / "job_frame01.jpg").read_bytes()


@needs_cc
def test_engine_zip_names_frames(tools, window_scan, tmp_path):
    """a frame's name (strip.print) names its prints in the zip; the
    others keep <base>_frameNN (ftdev's names); the bytes are the same"""
    _, cli = tools
    b = windows(tmp_path / "web", window_scan)[:2]
    pr = tmp_path / "web" / "strip.print"
    pr.write_text(PRINT.replace("[frame 2]\n", "[frame 2]\nname = dog\n"))
    out = tmp_path / "out"
    out.mkdir()
    r = subprocess.run([str(cli), "--print", str(pr), "-o", str(out),
                        *map(str, b)], capture_output=True, text=True)
    assert r.returncode == 0, r.stderr
    with zipfile.ZipFile(out / "job.zip") as z:
        assert z.namelist() == [
            "job_frame01.jpg", "job_frame01.jpg.txt",
            "dog.jpg", "dog.jpg.txt"]
        assert z.read("dog.jpg") == (out / "job_frame02.jpg").read_bytes()


@needs_cc
def test_engine_zip_holds_every_print(both):
    cli, web, _, _ = both
    with zipfile.ZipFile(web / "job.zip") as z:
        assert z.testzip() is None
        assert z.namelist() == [
            "job_frame01.jpg", "job_frame01.jpg.txt",
            "job_frame02.jpg", "job_frame02.jpg.txt",
            "job_frame03.jpg", "job_frame03.jpg.txt"]
        for name in z.namelist():
            assert z.read(name) == (cli / name).read_bytes(), name


@needs_cc
def test_engine_display_copy(both):
    _, web, _, wr = both
    line = [l for l in wr.stdout.splitlines() if l.startswith("display ")]
    w, h = map(int, line[0].split()[1].split("x"))
    assert max(w, h) == 400 and h > w             # frame 2 is turned
    data = (web / "display.rgba").read_bytes()
    assert len(data) == w * h * 4
    assert set(data[3::4]) == {255}               # opaque
    assert len(set(data[0::4])) > 20              # an image, not flat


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
    """ftweb_cli --stream: [(lines in, json)] per sealing call, the end's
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
    cli = tools[1]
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
    cli = tools[1]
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
    """ftweb_cli --stream <base> (all at once) --strip-print 1200: the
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
    generic = strip_print(tools[1], base, tmp_path)
    gold = strip_print(tools[1], base, tmp_path,
                       text="emulsion = kodak-gold-200\n")
    paper = strip_print(tools[1], base, tmp_path,
                        text="emulsion = kodak-gold-200\n"
                             "paper = kodak-ektacolor\n")
    assert generic.shape == gold.shape == paper.shape
    for a, b in ((generic, gold), (gold, paper)):
        assert print_difference(a, b)[0] > 1


@needs_cc
def test_engine_sqrt1_preview_prints_as_16bit(tools, tmp_path):
    """the synthetic preview sent as sqrt1 (Sancho's encoder, the
    engine's decode table: ftweb_cli --sqrt1) prints as the 16-bit one,
    within a level on average. Half a strip (its first three frames):
    the print's balance needs frames, not the whole strip."""
    base = preview_raw(tmp_path / "pv", PV_FRAMES[:3], lines=2480)
    check_sqrt1_print(tools[1], base, tmp_path)


@needs_cc
@pytest.mark.skipif(not REAL_PREVIEW.with_suffix(".raw").exists(),
                    reason="needs the recorded preview notes/hw/neg.raw")
def test_engine_sqrt1_real_preview_prints_as_16bit(tools, tmp_path):
    """the same on a recorded real preview (dark ~311, white R ~3165: the
    dense half of the negative low on the CCD)"""
    print(check_sqrt1_print(tools[1], REAL_PREVIEW, tmp_path))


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
    want = strip_print(tools[1], REAL_PREVIEW, tmp_path)
    for seed in (1, 2):
        d = tmp_path / ("noise%d" % seed)
        d.mkdir()
        for ext in (".raw.cal", ".raw.faul", ".raw.txt", ".job"):
            shutil.copy(str(REAL_PREVIEW) + ext, d / ("neg" + ext))
        noise = np.random.default_rng(seed).normal(size=raw.shape)
        noisy = raw + noise * sigma
        np.clip(np.round(noisy), 0, 65535).astype("<u2").tofile(d / "neg.raw")
        got = strip_print(tools[1], d / "neg", d)
        shift = (got[..., :3].astype(int) - want[..., :3]).reshape(-1, 3)
        shift = shift.mean(axis=0)
        assert (abs(shift) <= 1.0).all(), (seed, shift)


def quick_run(cli, pv, d, wins, chunk):
    """ftweb_cli --quick: the preview streamed, then the windows' frames
    written while their lines are fed chunk at a time -> (out dir,
    {frame: pieces}, the run)"""
    out = d / ("quick%d" % chunk)
    out.mkdir()
    r = subprocess.run([str(cli), "--quick", str(pv), "--print",
                        str(wins[0].parent / "strip.print"), "--chunk",
                        str(chunk), "-o", str(out), *map(str, wins)],
                       capture_output=True, text=True)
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


def dark_patch(img):
    """the black patch's box in an upright frame, as fractions of it"""
    np = pytest.importorskip("numpy")
    Image = pytest.importorskip("PIL.Image")
    # averaged over 8 x 8 px: the stripes' dark bits fade, the patch stays
    # black; the outer 10 % left out (the quick box is the preview's, not
    # the detected one: it may hold a sliver of the gap, black on a print)
    small = img.convert("L").resize((img.size[0] // 8, img.size[1] // 8),
                                    Image.BOX)
    a = np.asarray(small, float)
    h, w = a.shape
    inner = np.zeros(a.shape, bool)
    inner[h // 10:h - h // 10, w // 10:w - w // 10] = True
    ys, xs = np.nonzero((a < 50) & inner)
    h, w = a.shape
    return (xs.min() / w, ys.min() / h, xs.max() / w, ys.max() / h)


@needs_cc
def test_engine_quick_jpeg_while_scanning(tools, window_scan, both,
                                          tmp_path):
    """decision 17: each frame's JPEG written while its window's lines
    come, the print the live strip preview's (the streamed preview's
    balance, the frame's clicks): the same bytes however the lines are
    chunked; the bytes out while the lines come; rows in scan order with
    the EXIF Orientation that shows the review's frame (5; 2 for frame 2,
    turned 90); the .jpg.txt says no NR or sharpening. Not ft("jpeg")'s
    bytes: that one is balanced per frame, denoised, sharpened, resized,
    and encoded with optimal tables; the same picture, upright"""
    Image = pytest.importorskip("PIL.Image")
    ImageOps = pytest.importorskip("PIL.ImageOps")
    cli = tools[1]
    pv = preview_raw(tmp_path / "pv")
    wins = windows(tmp_path / "w", window_scan)
    runs = [quick_run(cli, pv, tmp_path, wins, c) for c in (1, 13, 0, 99999)]
    for _, _, r in runs:
        assert r.returncode == 0, r.stderr
    for n in (1, 2, 3):
        name = "quick_frame%02d.jpg" % n
        b = [(o / name).read_bytes() for o, _, _ in runs]
        assert all(x == b[0] for x in b[1:]), name
        assert b[0][:2] == b"\xff\xd8" and b[0][-2:] == b"\xff\xd9"
        assert [(o / (name + ".txt")).read_text() for o, _, _ in runs] == \
            [(runs[0][0] / (name + ".txt")).read_text()] * 4
    # one line a call: the bytes came in pieces as the rows filled; all
    # at once: the header, the rows, the end
    assert min(runs[0][1].values()) > 100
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
    assert "\nnr_sensor=0\nnr_chroma=0\nnr_grain=0\nsharpen=0\n" in t2
    assert "rotate=" not in (out / "quick_frame01.jpg.txt").read_text()
    # upright, the review JPEG's picture: the dark patch where it is
    # there, across; along, moved by the cut's shift (the quick box is the
    # preview's 36 mm, the review's the detected one)
    _, web, _, wr = both
    shift = {f["frame"]: f["shift_mm"]
             for line in wr.stdout.splitlines() if ".raw: {" in line
             for f in json.loads(line.split(": ", 1)[1])["frames"]}
    for n, along in ((1, (0, 2)), (2, (1, 3))):
        rev = Image.open(web / ("job_frame%02d.jpg" % n))
        up = ImageOps.exif_transpose(Image.open(out / ("quick_frame%02d.jpg"
                                                       % n)))
        assert (up.size[0] > up.size[1]) == (rev.size[0] > rev.size[1])
        a, b = dark_patch(up), dark_patch(rev)
        for k in range(4):
            moved = shift[n] / 36 if k in along else 0
            assert abs(a[k] - b[k] - moved) < 0.01, (n, k, a, b, shift)


@needs_cc
def test_engine_quick_jpeg_refusals(tools, window_scan, tmp_path):
    """a frame whose window ends before its last row: its end refused
    (the SOF0 height is fixed); no strip preview: no balance to print
    with"""
    cli = tools[1]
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
    assert re.fullmatch(r"ftweb_cli: frame 1: jpeg: \d+ of %d rows\n" % rows,
                        r.stderr), r.stderr
    # an empty preview: no rows to measure the strip's balance on
    (tmp_path / "pv" / "strip.raw").write_bytes(b"")
    _, _, r = quick_run(cli, pv, tmp_path / "pv", wins[1:2], 0)
    assert (r.returncode, r.stderr) == \
        (1, "ftweb_cli: jpeg: no strip preview rows (the strip's balance)\n")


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
# sha256 of the DNG sc_archive wrote for each set
REF_DNG_SHA256 = {
    1: "476a3edd7c7aa5a299cc686bee241d157ec34b4d28c6bf879d43c3bc4f3fcadb",
    2: "73c8f79d7c114921b1d9aab16fb21ec0459b9d797586063f98194e6652aaff9a",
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
    """ftweb_cli --dng into d/dng -> (out dir, {frame: (r0, c0, rows,
    cols)}, the run)"""
    out = d / "dng"
    out.mkdir(parents=True, exist_ok=True)
    r = subprocess.run([str(cli), "--dng", *map(str, args), "-o", str(out),
                        *map(str, wins)], capture_output=True, text=True)
    boxes = {int(m[0]): tuple(map(int, m[1:])) for m in re.findall(
        r"^dng (\d+): \d+ \d+ box=(\d+) (\d+) (\d+) (\d+)$", r.stdout, re.M)}
    return out, boxes, r


@needs_cc
@pytest.mark.parametrize("chunk", [1, 7, 0, 99999])
@pytest.mark.parametrize("b", [1, 2])
def test_engine_dng_window_is_the_archive_dng(tools, tmp_path, b, chunk):
    """frame 0 (the whole window) is, byte for byte, the DNG Sancho's
    archive wrote for the same synthetic lines (its sha256 pinned;
    one-scan-path plan A1), however the lines are chunked"""
    write_ref_window(tmp_path / "win.raw", b)
    out, boxes, r = dng_run(tools[1], tmp_path, [tmp_path / "win.raw"],
                            "--frame", 0, "--chunk", chunk)
    assert r.returncode == 0, r.stderr
    got = (out / "dng_frame00.dng").read_bytes()
    assert hashlib.sha256(got).hexdigest() == REF_DNG_SHA256[b]
    assert boxes[0][:2] == (0, 0)


@needs_cc
def test_engine_dng_frames_are_window_crops(tools, window_scan, tmp_path):
    """a share frame's DNG is its box cut out of the whole window's DNG
    (one flat field, realign and repair); its size is the box; its
    Orientation the print's turn (5; 2 for frame 2, turned 90), as the
    live JPEG's"""
    wins = windows(tmp_path / "w", window_scan)
    out0, _, r = dng_run(tools[1], tmp_path / "a", wins[:2], "--frame", 0)
    assert r.returncode == 0, r.stderr
    # --frame 0 over two windows: the second overwrites the first's file;
    # window 1's whole DNG is the one wanted, so run it alone
    out0, _, r = dng_run(tools[1], tmp_path / "a1", wins[:1], "--frame", 0)
    assert r.returncode == 0, r.stderr
    W, H, whole = dng_pixels((out0 / "dng_frame00.dng").read_bytes())
    out1, boxes, r = dng_run(tools[1], tmp_path / "b", wins[:2], "--print",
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
    cli = tools[1]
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
def test_engine_dng_refusals(tools, window_scan, tmp_path):
    """a short window fails its frame's end ("dng: R of N rows"); a
    frame the .txt does not hold is refused at its begin"""
    wins = windows(tmp_path / "w", window_scan)
    raw = wins[0].read_bytes()
    px = int(re.search(r"^px=(\d+)$", Path(str(wins[0]) + ".txt")
                       .read_text(), re.M).group(1))
    line = px * 6                         # 16-bit RGB
    wins[0].write_bytes(raw[:len(raw) // 2 // line * line])
    _, _, r = dng_run(tools[1], tmp_path / "s", wins[:1])
    assert r.returncode == 1 and "dng: " in r.stderr and " rows" in r.stderr
    _, _, r = dng_run(tools[1], tmp_path / "f", wins[1:2], "--frame", 9)
    assert r.returncode == 1 and r.stderr.startswith("ftweb_cli: ")


# libft's ft_estimate_depth_of_field95 (ft_focus.c, the focus survey 2026-10-15/16's
# fit): K (1+m)/m^2 x bin, m = p x scale; K and the default p pinned here
DOF95_K, LENS_P = 980.0, 3.4799e-4
LENS_2P = ("film = 1468601.0\nw = 268105.0\nfl = 317836.0\n"
           "p = 6.9598e-04\n")


def dof95(scale, b, p=LENS_P):
    m = p * scale
    return DOF95_K * (1 + m) / (m * m) * max(b, 1)


def cli_dof(run, *args):
    a = list(map(str, args))
    r = run(a[:-2] + ["--dof95"] + a[-2:])
    assert r.returncode == 0, r.stdout + r.stderr
    return float(r.stdout)


@needs_cc
def test_engine_dof95_is_libft(tools, tmp_path):
    """ftw_dof95 is libft's law on the page's lens (default: libft's),
    the survey's widths within 10 % at bin 1, bin 2 twice bin 1"""
    cli = tools[1]
    run = lambda a: subprocess.run([str(cli), *a], capture_output=True,
                                   text=True)
    for scale, b in ((6300, 1), (2000, 1), (1500, 1), (1729, 1), (3150, 2),
                     (3150, 0)):
        assert cli_dof(run, scale, b) == pytest.approx(dof95(scale, b),
                                                       abs=1e-5)
    for scale, measured in ((6300, 636), (2000, 3651), (1500, 5653)):
        assert cli_dof(run, scale, 1) == pytest.approx(measured, rel=0.10)
    assert cli_dof(run, 3150, 2) == pytest.approx(2 * cli_dof(run, 3150, 1),
                                                  abs=1e-5)
    lens = tmp_path / "focus.txt"
    lens.write_text(LENS_2P)
    assert cli_dof(run, "--lens", str(lens), 3000, 1) == \
        pytest.approx(dof95(3000, 1, 2 * LENS_P), abs=1e-5)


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
    run = lambda a: subprocess.run([str(tools[1]), *map(str, a)],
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


WASI_SDK = Path(os.environ.get(
    "WASI_SDK", Path.home() / ".local/opt/wasi-sdk-34.0-x86_64-linux"))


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


@pytest.fixture(scope="module")
def wasm(tools):
    make("-C", FTWEB, "wasm", "WASI_SDK=%s" % WASI_SDK)
    return FTWEB / "ftweb.wasm", FTWEB / "ftweb_cli.wasm"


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
    assert {i["module"] for i in imports} == {"wasi_snapshot_preview1"}
    assert {i["name"] for i in imports} == WASM_IMPORTS
    for name in ("ftw_new", "ftw_cut", "ftw_measure", "ftw_jpeg",
                 "ftw_display", "ftw_zip", "ftw_alloc", "ftw_dof95",
                 "ftw_frame_add", "ftw_frame_split", "ftw_frame_merge",
                 "ftw_frames_set", "ftw_frames_redetect", "ftw_jpeg_begin",
                 "ftw_jpeg_lines", "ftw_jpeg_end", "ftw_jpeg_abort",
                 "ftw_dng_begin", "ftw_dng_lines", "ftw_dng_end",
                 "ftw_dng_abort",
                 "ftw_decode_table", "ftw_dark_offsets", "memory"):
        assert name in exports
    # one scan path: the archive mode's planner and its cell writer gone
    for name in ("ftw_archive_sweeps", "ftw_archive_tasks",
                 "ftw_focusmap_sweep"):
        assert name not in exports
    assert wasm[0].stat().st_size < 400_000       # light: ~200 KB


@needs_cc
@needs_wasm
def test_wasm_makes_the_native_bytes(wasm, window_scan, both, tmp_path):
    _, native, _, wr = both
    b = windows(tmp_path / "web", window_scan)
    out = tmp_path / "web" / "out"
    out.mkdir()
    r = subprocess.run([NODE, "--no-warnings", str(FTWEB / "wasi_run.mjs"),
                        str(wasm[1]), str(tmp_path), "--print",
                        str(tmp_path / "web" / "strip.print"), "-o", str(out),
                        "--display", "2", "400", *map(str, b)],
                       capture_output=True, text=True)
    assert r.returncode == 0, r.stdout + r.stderr
    names = sorted(p.name for p in native.iterdir())
    assert names == sorted(p.name for p in out.iterdir())
    for name in names:
        assert (out / name).read_bytes() == (native / name).read_bytes(), \
            name
    assert r.stderr == wr.stderr


@needs_cc
@needs_wasm
def test_wasm_dof95_is_native(wasm, tools, tmp_path):
    lens = tmp_path / "focus.txt"
    lens.write_text(LENS_2P)
    dmax = tmp_path / "dmax.txt"
    dmax.write_text(DMAX_TXT)
    write_burst(tmp_path / "pv")
    for args in (["--dof95", "1729", "1"], ["--dof95", "3150", "2"],
                 ["--lens", str(lens), "--dof95", "3000", "1"],
                 ["--resolutions", *map(str, PPIS)],
                 ["--resolutions", "--lens", str(lens), "--dmax", str(dmax),
                  *map(str, PPIS)],
                 ["--dmax", str(dmax), "1220"],
                 ["--dmax-measure", str(tmp_path / "pv"), "2026-11-17",
                  str(dmax)]):
        n = subprocess.run([str(tools[1]), *args], capture_output=True,
                           text=True)
        w = subprocess.run([NODE, "--no-warnings",
                            str(FTWEB / "wasi_run.mjs"), str(wasm[1]),
                            str(tmp_path), *args], capture_output=True,
                           text=True)
        assert n.returncode == 0 and w.returncode == 0, w.stderr
        assert w.stdout == n.stdout


# --- the scanner queue's tasks and the page's focus sweep (sc_queue,
# spec section 10): ftw_tasks, ftw_share_keys, ftw_sweep_* through
# ftweb_cli. Every expected number below is derived by hand in the
# comment beside it, from the old CLI's rule (ft scan --job's
# cli_scan_share and cli_focus_bracket) and libft's formulas.

PREVIEW_JOB = ROOT / "tests" / "fixtures" / "ftwebd" / "preview.job"
# the review's sizes: frames 1, 2 and 5 at 4 MP (2450 px), 3 at 6 MP
# (3000 px), 4 skipped, 6 (partial) out: windows {1, 2}, {3}, {5}
SIZES = (2450, 2450, 3000, 0, 2450, 0)
# frames 1 and 2's keys, as ft scan --job appended them to the window's
# .txt (ft_write_share_metadata: the job's film and holder, the group's
# target px, hf_half_res, then each frame's preview box in holder mm:
# along start, length, across start, width; preview.job: frame 1 at
# 4.000 + 36.000 along, 1.600 + 24.400 across, frame 2 at 42.000)
KEYS_12 = ("film=negative\nholder=24x217\nshare=2450\nhf_half_res=0\n"
           "share_frame=1 full 4.000 36.000 1.600 24.400\n"
           "share_frame=2 full 42.000 36.000 1.600 24.400\n")


def cli_out(tools, *args):
    r = subprocess.run([str(tools[1]), *map(str, args)], capture_output=True,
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
    ft_write_share_metadata wrote for the same frames"""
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
# ftweb_cli. Offsets: holder 24x217 at bucket 1750 (1729 ppi: windows 1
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
    """the map's keys that are no holder type; a sweep's peak as its
    version-1 cell (conf 1, today); a share sweep's peak as the holder +
    bucket's offset (conf 1); a focus search's result into the history
    as the peaks line the page PUTs; refusals"""
    m = map_file(tmp_path, MAP_A + "1 4000 3 10 1 20261101\n")
    # an old holder id (no holder type): kept, reported
    assert json.loads(cli_out(tools, "--focusmap", m, "24x217", "unknown")) \
        == ["1"]
    assert cli_out(tools, "--focusmap", m, "24x217", "sweep", 6300, 34,
                   -410, 20261114) == "24x217 6300 34 -410 1 20261114\n"
    assert cli_out(tools, "--focusmap", m, "24x217", "offset", 1750,
                   -410, 20261116) == \
        "24x217 1750 offset -410 1 20261116\n"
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
    r = subprocess.run([str(tools[1]), "--focusmap", str(m), "24x217",
                        "peak", "3025", "100", "2", "40", "0", "0",
                        "20261125"],
                       capture_output=True, text=True)
    assert (r.returncode, r.stderr) == \
        (1, "ftweb_cli: focus map: a bad result (scale, offset, date, "
            "bounds)\n")
    # not a holder type: refused (an old id too)
    for bad in ("a b", "1"):
        r = subprocess.run([str(tools[1]), "--focusmap", "-", bad,
                            "unknown"], capture_output=True, text=True)
        assert r.stderr == "ftweb_cli: focus map: not a holder type\n"
    bad = map_file(tmp_path, "garbage\n", "bad.txt")
    r = subprocess.run([str(tools[1]), "--focusmap", str(bad), "24x217",
                        "unknown"], capture_output=True, text=True)
    assert (r.returncode, r.stderr) == \
        (1, "ftweb_cli: focusmap: the first line is not # focusmap 3\n")


@needs_cc
def test_engine_focus_calibration(tools, tmp_path):
    """rule (b), spec 10: >= 3 measured cells at the bucket (all holders)
    and |median| > DOF95 at the bucket's scale, bin 1"""
    d = dof95(1750, 1)

    def calib(offsets):
        text = "# focusmap 1\n" + "".join(
            "%s 1750 %d %d 1 20261101\n" % ("ab"[i % 2], i, o)
            for i, o in enumerate(offsets))
        m = map_file(tmp_path, text, "c.txt")
        return json.loads(cli_out(tools, "--focusmap", m, "24x217", "calib",
                                  1729, 1))
    r = calib([round(d) + 40, round(d) + 50, round(d) + 60])
    assert (r["bucket"], r["cells"], r["median"], r["warn"]) == \
        (1750, 3, round(d) + 50, 1)
    assert r["dof95"] == pytest.approx(d, abs=0.05)
    r = calib([round(d) - 60, round(d) - 50, round(d) - 40])
    assert (r["cells"], r["warn"]) == (3, 0)
    # two cells, however far: no warning
    r = calib([99000, 99000])
    assert (r["cells"], r["warn"]) == (2, 0)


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
    # a version 1 map: each holder + bucket's cells -> their median
    # (-620, -400, 100: -400; the suspect 9000 out)
    got = cli_tasks(tools, tmp_path,
                    fmap="# focusmap 1\n24x217 1750 8 -620 3 20261101\n"
                         "24x217 1750 20 -400 1 20261101\n"
                         "24x217 1750 30 100 1 20261101\n"
                         "24x217 1750 31 9000 0 20261101\n")
    assert [t["task"]["focus"] for t in got] == [{"offset": -400}] * 3
    # the strip's deviation: frame 1 measured at -420 against its base
    # -620 (+200): every window's prior moves with it, across buckets
    # (film height); the peek on frame 1 again: its own band's in-focus
    # score is the reference, one crop at the prior
    measured = cli_out(tools, "--strip-focus", "-", 1, 22.0, 1750, -420,
                       -620, 0.08)
    got = cli_tasks(tools, tmp_path, fmap=MAP_A, strip_focus=measured)
    assert [(t["scan"], t["deviation"]) for t in got] == \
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
    # not a holder type: refused
    r = subprocess.run([str(tools[1]), "--tasks", str(PREVIEW_JOB), "s",
                        "-", "-", "a b", "-", *map(str, SIZES)],
                       capture_output=True, text=True)
    assert (r.returncode, r.stderr) == \
        (1, "ftweb_cli: focus map: not a holder type\n")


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
    """strip.focus (rule 6): one line per measured frame (band, bucket,
    focus, deviation from its base, in-focus score); a frame measured
    again replaces its line; older keys are skipped"""
    one = cli_out(tools, "--strip-focus", "-", 3, 98.0, 2100, 650, 450, 0.12)
    assert one == ("# focus per frame (spec 2026-11-25): band_mm bucket "
                   "offset deviation top\n"
                   "frame 3 = 98.000 2100 650 200 0.120000\n")
    f = tmp_path / "strip.focus"
    f.write_text("checked = 1\noffset = -620\n" + one)
    two = cli_out(tools, "--strip-focus", f, 1, 22.0, 1750, -400, -620, 0.08)
    assert two.splitlines()[1:] == ["frame 3 = 98.000 2100 650 200 0.120000",
                                    "frame 1 = 22.000 1750 -400 220 0.080000"]
    f.write_text(two)
    again = cli_out(tools, "--strip-focus", f, 3, 98.0, 2100, 500, 450, 0.1)
    assert again.splitlines()[1] == "frame 3 = 98.000 2100 500 50 0.100000"


@needs_cc
def test_engine_region_sharpness(tools, tmp_path):
    """rule 7's window score: a region of a window's raw scored as a crop
    is: the whole crop scores what ftw_sweep_add gives it; its even half
    scores 0"""
    pytest.importorskip("numpy")
    edge = [[1000] * 8 + [4000] * 8] * 40
    p = crop_files(tmp_path, "s.raw", edge)
    whole = json.loads(cli_out(tools, "--region", 0, 16, 0, 40, p))
    swept = json.loads(cli_out(tools, "--search", 1729, 1, 0, 0, 0, 0, 1,
                               "0@%s" % p, "1=0.1").splitlines()[0])
    assert whole == swept and whole["sharp"] > 0
    assert json.loads(cli_out(tools, "--region", 8, 8, 0, 40, p)) == \
        {"sharp": 0.0}
    r = subprocess.run([str(tools[1]), "--region", "10", "8", "0", "40",
                        str(p)], capture_output=True, text=True)
    assert (r.returncode, r.stderr) == \
        (1, "ftweb_cli: region: outside the scan\n")


# --- the frame edits (spec: partial, half and free-form frames): the
# --edit CLI mode drives the four ops on the fixture job. The metadata is
# a file (the CLI loads it), one JSON line per op.

def edit_run(tmp, *args):
    """ftweb_cli --edit on the fixture job: the metadata is a file (the CLI
    loads it), one JSON line per op"""
    meta = tmp / "preview.txt"
    meta.write_text("px=666\nx=2\nbin=12\n")
    return subprocess.run([str(FTWEB / "ftweb_cli"), "--edit",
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
  const r = await WebAssembly.instantiate(fs.readFileSync(wasmPath),
                                          { wasi_snapshot_preview1: wasi });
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
    """ftweb_cli --edit on a job of the test's own (as edit_run)"""
    job = tmp / "own.job"
    job.write_text(job_text)
    meta = tmp / "preview.txt"
    meta.write_text("px=666\nx=2\nbin=12\n")
    return subprocess.run([str(FTWEB / "ftweb_cli"), "--edit", str(job),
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
