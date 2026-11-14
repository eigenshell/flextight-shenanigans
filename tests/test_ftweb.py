# SPDX-License-Identifier: GPL-2.0-or-later
"""The web page's engine (quixote/engine) makes the CLI's JPEGs: ftweb_cli
(the engine driven from files) against ftdev cut + ftdev print --roll on
synthetic window scans, one frame a call (the engine balances each frame
on its own: per-frame balance); and the engine compiled to wasm32 makes
the same bytes as native (skipped without the wasi-sdk or node)."""
import types
import json
import os
import re
import shutil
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


@needs_cc
def test_version(tools):
    # pinned: the release name is a wire literal
    r = subprocess.run([str(tools[1]), "--version"], capture_output=True,
                       text=True)
    assert (r.returncode, r.stdout) == (0, "ftweb 1.0.0-alpha1\n")


def windows(d):
    """three window scans of the synthetic strip as frames 1, 2, 3; the
    third with another film base"""
    d.mkdir()
    subprocess.run([str(LIBFT / "test" / "window_dump"),
                    str(d / "job_win01")], check=True)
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
def both(tools, tmp_path_factory):
    """the CLI's and the engine's outputs for the same windows"""
    ftdev, cli = tools
    tmp = tmp_path_factory.mktemp("ftweb")
    a = windows(tmp / "cli")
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
    b = windows(tmp / "web")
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
def test_engine_balances_each_frame_alone(tools, tmp_path):
    """a frame's print does not depend on the other frames of the strip:
    frame 1 printed with frame 3 (another film base) beside it is frame 1
    printed alone"""
    _, cli = tools
    b = windows(tmp_path / "web")
    outs = []
    for k, wins in enumerate((b[:1], [b[0], b[2]])):
        out = tmp_path / ("out%d" % k)
        out.mkdir()
        r = subprocess.run([str(cli), "--print", str(tmp_path / "web" /
                                                     "strip.print"),
                            "-o", str(out), *map(str, wins)],
                           capture_output=True, text=True)
        assert r.returncode == 0, r.stderr
        outs.append(out)
    assert (outs[0] / "job_frame01.jpg").read_bytes() == \
        (outs[1] / "job_frame01.jpg").read_bytes()


@needs_cc
def test_engine_zip_names_frames(tools, tmp_path):
    """a frame's name (strip.print) names its prints in the zip; the
    others keep <base>_frameNN (ftdev's names); the bytes are the same"""
    _, cli = tools
    b = windows(tmp_path / "web")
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
            "dog.jpg", "dog.jpg.txt",
            "job_frame03.jpg", "job_frame03.jpg.txt"]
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


PPIS = (1220, 1730, 2450, 3000, 3460, 4000)     # the landing page's


def cli_json(run, *args):
    r = run(list(map(str, args)))
    assert r.returncode == 0, r.stdout + r.stderr
    return json.loads(r.stdout)


@needs_cc
def test_engine_resolutions_dmax_is_libft(tools):
    """the landing page's Dmax is libft's estimator (ft_estimate_dmax, on
    today's optics limits) to one decimal; null where it has none"""
    run = lambda a: subprocess.run([str(tools[1]), *a], capture_output=True,
                                   text=True)
    res = cli_json(run, "--resolutions", *PPIS)
    assert [r["ppi"] for r in res] == list(PPIS)
    for r in res:
        est = cli_json(run, "--dmax", r["ppi"])
        assert est is not None
        assert r["dmax"] == float("%.1f" % est)
    assert cli_json(run, "--dmax", 6301) is None
    assert cli_json(run, "--dmax", 0) is None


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
                 "memory"):
        assert name in exports
    assert wasm[0].stat().st_size < 400_000       # light: ~200 KB


@needs_cc
@needs_wasm
def test_wasm_makes_the_native_bytes(wasm, both, tmp_path):
    _, native, _, wr = both
    b = windows(tmp_path / "web")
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
    for args in (["--dof95", "1729", "1"], ["--dof95", "3150", "2"],
                 ["--lens", str(lens), "--dof95", "3000", "1"],
                 ["--resolutions", *map(str, PPIS)], ["--dmax", "1220"]):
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


def cli_tasks(tools, tmp_path, focus=None, kind="share", strip="webtest",
              fmap=None, holder="24x217-a", fill=0, checked=0):
    f = m = "-"
    if focus is not None:
        f = tmp_path / "strip.focus"
        f.write_text(focus)
    if fmap is not None:
        m = map_file(tmp_path, fmap)
    return json.loads(cli_out(tools, "--tasks", PREVIEW_JOB, strip, kind, f,
                              "-", m, holder, fill, checked, *SIZES))


@needs_cc
def test_engine_tasks_are_the_queue_bodies(tools, tmp_path):
    """the plan's windows as ftwebd's task bodies (body.c's keys, in
    body_write_task's order), integer um, a 5-crop sweep with nothing
    saved; names stable for the same window; the share keys for the cut"""
    got = cli_tasks(tools, tmp_path)
    assert [t["name"] for t in got] == \
        ["w01.02_h7c3c0632", "w03_hda0e3130", "w05_h42b00719"]
    # window 1: ft_make_share_request's mm x 1000: along from frame 1's
    # 4.0 - 2.0 margin to frame 2's 78.0 + 2.0 (2.000 + 78.000 mm), across
    # the CCD's reach at 1729 ppi clipped to the holder's 0..32 mm less
    # FT_JOB_EDGE_MM 0.01 each side (0.010 + 31.980 mm). ppi: the
    # planner's 1729.x rounded (test_page pins 1729). Focus: nothing
    # saved -> 5 crops centred on the curve, ft_get_share_focus_step at
    # scale 1729: DOF95 = 980 (1 + m) / m^2, m = 3.4799e-4 x 1729 =
    # 0.60167 -> 4336; / 2 = 2168 -> to 50: 2150. The crop: frame 1's
    # 1 mm band at its centre along (4 + 36 / 2 = 22.0 -> 21.5 + 1.0),
    # across its own 1.600 + 24.400 (inside 0.31..31.69)
    assert got[0]["task"] == {
        "strip": "webtest", "kind": "share", "name": "w01.02_h7c3c0632",
        "window": {"x": 10, "y": 2000, "w": 31980, "h": 78000, "ppi": 1729,
                   "bin": 1},
        "focus": {"sweep": [-4300, -2150, 0, 2150, 4300],
                  "crop": {"x": 1600, "y": 21500, "w": 24400, "h": 1000}},
        "frames": [1, 2], "then": "wait"}
    assert list(got[0]["task"]) == ["strip", "kind", "name", "window",
                                    "focus", "frames", "then"]
    assert (got[0]["step"], got[0]["n"], got[0]["keys"]) == \
        (2150, 5, KEYS_12)
    # frame 3 alone at 3000 px: 2117 ppi (test_page pins it); step at
    # 2117: m = 0.73669 -> DOF95 3136; / 2 = 1568 -> 1550
    assert got[1]["task"]["window"]["ppi"] == 2117
    assert got[1]["task"]["focus"]["sweep"] == [-3100, -1550, 0, 1550,
                                                3100]
    # the same plan again: the same names and bodies
    assert cli_tasks(tools, tmp_path) == got
    # archive: the same windows as archive tasks
    arc = cli_tasks(tools, tmp_path, kind="archive")
    assert [t["task"]["kind"] for t in arc] == ["archive"] * 3


@needs_cc
def test_engine_tasks_focus_from_strip_focus(tools, tmp_path):
    """cli_scan_share's rule on the strip's saved offset: carried as
    {offset} at a scale up to 1.25 x the saved one, a 3-crop sweep
    centred on it above, clamped inside +-4000 steps"""
    # saved at scale 1729: window 1 (1729) and window 2 (2117 <= 1.25 x
    # 1729 = 2161.25) carry -620, no crops
    got = cli_tasks(tools, tmp_path, "offset = -620\nscale = 1729\n"
                    "when = 2026-11-14T10:00:00\n")
    assert [t["task"]["focus"] for t in got] == [{"offset": -620}] * 3
    assert [t["n"] for t in got] == [0, 0, 0]
    # saved at 1600: 1.25 x 1600 = 2000; window 2 (2117) is above: 3
    # crops 1550 apart centred on -620: -2170, -620, 930
    got = cli_tasks(tools, tmp_path, "offset = -620\nscale = 1600\n")
    assert got[0]["task"]["focus"] == {"offset": -620}
    assert got[1]["task"]["focus"]["sweep"] == [-2170, -620, 930]
    assert got[1]["n"] == 3
    # centred on 3500 the sweep would end at 5050: moved inside +4000
    # (FT_BRACKET_MAX_STEPS; the span 3100 is less): 900, 2450, 4000
    got = cli_tasks(tools, tmp_path, "offset = 3500\nscale = 1600\n")
    assert got[1]["task"]["focus"]["sweep"] == [900, 2450, 4000]
    # half a saved focus is refused, not taken as none
    (tmp_path / "half").write_text("offset = -620\n")
    r = subprocess.run([str(tools[1]), "--tasks", str(PREVIEW_JOB), "s",
                        "share", str(tmp_path / "half"), "-", "-",
                        "24x217-a", "0", "0", *map(str, SIZES)],
                       capture_output=True, text=True)
    assert r.returncode == 1
    assert r.stderr == ("ftweb_cli: strip.focus: needs offset and scale "
                        "together\n")


@needs_cc
def test_engine_share_keys_by_frames(tools):
    """a landed window's keys from its frames (a reload): the text
    ft_write_share_metadata wrote for the same frames"""
    assert cli_out(tools, "--keys", PREVIEW_JOB, 2450, 1, 2) == KEYS_12


def sweep(tools, n, ppi, b, points):
    return json.loads(cli_out(tools, "--sweep", n, ppi, b,
                              *("%d=%s" % p for p in points)).splitlines()[-1])


STATS5 = "sharp=-4300:0.1000,-2150:0.2000,0:0.3000"


@needs_cc
def test_engine_sweep_rule(tools):
    """the page's answer to a sweep (cli_focus_bracket's rule, one
    follow-up): the parabola's top through the best crop and its
    neighbours; the peak at an end -> the sweep moved there (only the
    offsets not yet scanned); still at an end, or flat -> no peak.
    1729 ppi bin 1: step 2150 (test above)"""
    # ft_find_peak through (-2150, .20) (0, .30) (2150, .25): x1 - h (y2 -
    # y0) / (2 (y0 - 2 y1 + y2)) = 0 - 2150 x .05 / (2 x -.15) = 358.33
    r = sweep(tools, 5, 1729, 1, [(-4300, "0.10"), (-2150, "0.20"),
                                  (0, "0.30"), (2150, "0.25"),
                                  (4300, "0.15")])
    assert r == {"offset": 358, "peak": 358.333, "step": 2150,
                 "stats": STATS5 + ",2150:0.2500,4300:0.1500"}
    # rising to +4300: a sweep of 5 centred there, 0..8600 (inside its
    # own span 8600 > 4000), the two not scanned
    rise = [(-4300, "0.10"), (-2150, "0.20"), (0, "0.30"), (2150, "0.40"),
            (4300, "0.50")]
    r = sweep(tools, 5, 1729, 1, rise)
    assert r["sweep"] == [6450, 8600] and "offset" not in r
    # the follow-up's top at 6450 between .50 and .55: 6450 + 358.33
    r = sweep(tools, 5, 1729, 1, rise + [(6450, "0.60"), (8600, "0.55")])
    assert r["offset"] == 6808
    # still rising after the follow-up: no peak (no fallback)
    r = sweep(tools, 5, 1729, 1, rise + [(6450, "0.60"), (8600, "0.70")])
    assert r["none"] == ("peak still at the end of the sweep (+8600): no "
                         "usable peak")
    # a 3-crop check at 2117 (step 1550) falling to -2170: centred
    # there -> -3720, -2170, -620 (inside +-4000): -3720 is new
    r = sweep(tools, 3, 2117, 1, [(-2170, "0.5"), (-620, "0.4"),
                                  (930, "0.3")])
    assert r["sweep"] == [-3720] and r["step"] == 1550
    # (max - min) / max = .002 / .302 < 3 %: flat
    r = sweep(tools, 3, 2117, 1, [(-2170, "0.300"), (-620, "0.301"),
                                  (930, "0.302")])
    assert r["none"] == "flat response (0.3000..0.3020): no usable peak"
    # the top at -8600, the reach's end (+-8600 for 5 crops 2150 apart):
    # nothing new to scan there
    r = sweep(tools, 5, 1729, 1, [(-8600, "0.5"), (-6450, "0.4"),
                                  (-4300, "0.3"), (-2150, "0.2"),
                                  (0, "0.1")])
    assert r["none"] == ("peak at the end of the reach (-8600): no usable "
                         "peak")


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
def test_engine_sweep_scores_the_crops(tools, tmp_path):
    """a crop scored as ft's focus bracket scored it (flat field, rows
    realigned, green sharpness): an even crop scores 0 (no gradient), a
    sharp edge more than the same edge blurred; three even crops: flat"""
    pytest.importorskip("numpy")
    import numpy as np
    even = [[3000] * 16] * 40
    edge = [[1000] * 8 + [4000] * 8] * 40
    soft = [list(np.linspace(1000, 4000, 16).round().astype(int))] * 40
    paths = [crop_files(tmp_path, n, r) for n, r in
             (("e.raw", even), ("s.raw", edge), ("b.raw", soft))]
    out = cli_out(tools, "--sweep", 3, 1729, 1, "-500@%s" % paths[0],
                  "0@%s" % paths[1], "500@%s" % paths[2]).splitlines()
    scores = [json.loads(l)["sharp"] for l in out[:3]]
    assert scores[0] == 0 and scores[1] > scores[2] > 0
    out = cli_out(tools, "--sweep", 3, 1729, 1,
                  *("%d@%s" % (o, paths[0]) for o in (-500, 0, 500)))
    assert json.loads(out.splitlines()[-1])["none"] == \
        "flat response (0.0000..0.0000): no usable peak"


# --- the focus map (spec 2026-11-14): ftw_focusmap_*, through ftweb_cli.
# Cells: holder 24x217-a, bucket 1750 (1729 ppi) block 8 and bucket 2100
# (2117 ppi) block 19: windows 1 and 2 of preview.job (see below).
MAP_A = ("# focusmap 1\n"
         "24x217-a 1750 8 -620 3 20261101\n"
         "24x217-a 2100 19 450 1 20261101\n")


def map_file(tmp_path, text, name="focusmap.txt"):
    p = tmp_path / name
    p.write_text(text)
    return p


@needs_cc
def test_engine_focusmap_records(tools, tmp_path):
    """the holders in the map; a sweep's peak (conf 1, today) and a passed
    check (conf + 1) as the line the page PUTs; refusals"""
    m = map_file(tmp_path, MAP_A + "24x217-b 4000 3 10 1 20261101\n")
    assert json.loads(cli_out(tools, "--focusmap", m, "x", "holders")) == \
        ["24x217-a", "24x217-b"]
    assert cli_out(tools, "--focusmap", m, "24x217-a", "sweep", 1750, 34,
                   -410, 20261114) == "24x217-a 1750 34 -410 1 20261114\n"
    assert cli_out(tools, "--focusmap", m, "24x217-a", "pass", 1750, 8,
                   20261114) == "24x217-a 1750 8 -620 4 20261114\n"
    r = subprocess.run([str(tools[1]), "--focusmap", str(m), "24x217-a",
                        "pass", "1750", "9", "20261114"],
                       capture_output=True, text=True)
    assert (r.returncode, r.stderr) == \
        (1, "ftweb_cli: focus map: no measured cell there\n")
    r = subprocess.run([str(tools[1]), "--focusmap", "-", "a b", "holders"],
                       capture_output=True, text=True)
    assert r.stderr == ("ftweb_cli: focus map: a holder id is 1..31 of "
                        "A-Z a-z 0-9 . _ -\n")
    bad = map_file(tmp_path, "garbage\n", "bad.txt")
    r = subprocess.run([str(tools[1]), "--focusmap", str(bad), "a",
                        "holders"], capture_output=True, text=True)
    assert (r.returncode, r.stderr) == \
        (1, "ftweb_cli: focusmap: the first line is not # focusmap 1\n")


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
        return json.loads(cli_out(tools, "--focusmap", m, "a", "calib",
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
    """spec 2, 4, 5: a window's offset from the cell at its centre block
    (holder x bucket x block); the strip's first window a 3-crop check
    around its cell (once per strip); an empty or suspect cell a 5-crop
    sweep; a bucket where this holder has no cell: today's strip.focus
    rule (decision 4)"""
    got = cli_tasks(tools, tmp_path, fmap=MAP_A)
    # window 1 (frames 1, 2): 1729 ppi -> bucket 50 x round(34.58) =
    # 1750; along 2.0 + 78.0 mm -> centre 41.0 -> block 8 (40..45 mm).
    # Its crop sits in block 8 on an included frame, as near 41.0 as a
    # 1 mm band fits: frame 1 (4..40) misses the block, frame 2 (42..78)
    # covers 42..45 -> centre clamped to 42.5 -> y 42.000 + 1.000. Cell
    # -620: 3 crops 2150 apart around it (inside +-4300): -2770, -620,
    # 1530
    assert got[0]["task"]["focus"] == {
        "sweep": [-2770, -620, 1530],
        "crop": {"x": 1600, "y": 42000, "w": 24400, "h": 1000}}
    assert {k: got[0][k] for k in ("source", "bucket", "block", "crop_block",
                                    "n", "cell", "scan", "curl")} == \
        {"source": "check", "bucket": 1750, "block": 8, "crop_block": 8,
         "n": 3, "cell": -620, "scan": -620, "curl": 0}
    # window 2 (frame 3, 2117 ppi -> 2100): along 78 + 40 -> centre 98 ->
    # block 19: its cell, no crops
    assert got[1]["task"]["focus"] == {"offset": 450}
    assert (got[1]["source"], got[1]["bucket"], got[1]["block"],
            got[1]["n"], got[1]["scan"]) == ("map", 2100, 19, 0, 450)
    # window 3 (frame 5, 1729 -> 1750): centre 174 -> block 34, no cell:
    # the 5-crop sweep on the curve, its crop in block 34 (frame 5's
    # 156..192 holds 173.5 + 1.0)
    assert got[2]["task"]["focus"] == {
        "sweep": [-4300, -2150, 0, 2150, 4300],
        "crop": {"x": 1600, "y": 173500, "w": 24400, "h": 1000}}
    assert (got[2]["source"], got[2]["crop_block"], got[2]["n"]) == \
        ("sweep", 34, 5)
    # the strip already checked: window 1 carries its cell
    got = cli_tasks(tools, tmp_path, fmap=MAP_A, checked=1)
    assert got[0]["task"]["focus"] == {"offset": -620}
    assert got[0]["source"] == "map"
    # another holder has no cell anywhere: today's rule for every window
    # (nothing saved: 5-crop sweeps, the old crop at frame 1's centre)
    got = cli_tasks(tools, tmp_path, fmap=MAP_A, holder="24x217-b")
    assert [t["source"] for t in got] == ["sweep"] * 3
    assert got[0]["task"]["focus"]["crop"]["y"] == 21500
    # a cell at 2100 only: windows 1 and 3 (1750) carry strip.focus
    # (saved at 1729: within 1.25 x), window 2 its cell
    got = cli_tasks(tools, tmp_path, "offset = -300\nscale = 1729\n",
                    fmap="# focusmap 1\n24x217-a 2100 19 450 1 20261101\n")
    assert [t["source"] for t in got] == ["strip", "map", "strip"]
    assert [t["task"]["focus"] for t in got] == \
        [{"offset": -300}, {"offset": 450}, {"offset": -300}]
    # a suspect cell is empty: a sweep (in the centre block's crop)
    got = cli_tasks(tools, tmp_path,
                    fmap="# focusmap 1\n24x217-a 1750 8 -620 0 20261101\n")
    assert (got[0]["source"], got[0]["n"]) == ("sweep", 5)
    assert got[0]["task"]["focus"]["crop"]["y"] == 42000
    # a bad holder id: refused
    r = subprocess.run([str(tools[1]), "--tasks", str(PREVIEW_JOB), "s",
                        "share", "-", "-", "-", "a b", "0", "0",
                        *map(str, SIZES)], capture_output=True, text=True)
    assert (r.returncode, r.stderr) == \
        (1, "ftweb_cli: focus map: a holder id is 1..31 of A-Z a-z 0-9 . _ "
            "-\n")


MAP_BOW = ("# focusmap 1\n24x217-a 1750 2 124 1 20261101\n"
           "24x217-a 1750 20 -200 1 20261101\n"
           "24x217-a 1750 40 200 1 20261101\n")


@needs_cc
def test_engine_tasks_fill_gaps(tools, tmp_path):
    """the "fill gaps" setting (off by default): an empty block inside
    the measured span gets the bow fit, marked "fill"; never a check"""
    got = cli_tasks(tools, tmp_path, fmap=MAP_BOW)
    assert [t["source"] for t in got] == ["sweep", "sweep", "sweep"]
    got = cli_tasks(tools, tmp_path, fmap=MAP_BOW, fill=1)
    # y = (b - 20)^2 - 200 through blocks 2, 20, 40: block 8 -> -56,
    # block 34 -> -4; window 2 (bucket 2100, no cell): today's rule
    assert [t["source"] for t in got] == ["fill", "sweep", "fill"]
    assert got[0]["task"]["focus"] == {"offset": -56}
    assert got[2]["task"]["focus"] == {"offset": -4}


@needs_cc
def test_engine_tasks_curl(tools, tmp_path):
    """measured cells inside one window more than DOF95 / 2 apart: the
    curl warning; the centre cell still used. DOF95 at the bucket's scale,
    bin 1 (decision 6): 1750 -> 4252 / 2 = 2126, not the window's 1729
    (2168)"""
    got = cli_tasks(tools, tmp_path, checked=1,
                    fmap="# focusmap 1\n24x217-a 1750 1 -300 1 20261101\n"
                         "24x217-a 1750 8 -620 1 20261101\n"
                         "24x217-a 1750 15 1600 1 20261101\n")
    # window 1 covers blocks 0 (from 2.0 mm) .. 15 (to 80.0 mm): -620..1600
    assert got[0]["curl"] == 2220
    assert got[0]["task"]["focus"] == {"offset": -620}
    # window 3 (blocks 30..38) holds none of them
    assert got[2]["curl"] == 0
    # 2150 apart: past the bucket's 2126 (inside the window's 2168)
    assert dof95(1750, 1) / 2 < 2150 < dof95(1729, 1) / 2
    got = cli_tasks(tools, tmp_path, checked=1,
                    fmap="# focusmap 1\n24x217-a 1750 1 -620 1 20261101\n"
                         "24x217-a 1750 15 1530 1 20261101\n")
    assert got[0]["curl"] == 2150


def check(tools, cell, ppi, b, points):
    return json.loads(cli_out(tools, "--check", cell, ppi, b,
                              *("%d=%s" % p for p in points)))


CHECK3 = [(-2770, "0.20"), (-620, "0.30"), (1530, "0.25")]


@needs_cc
def test_engine_check_rule(tools):
    """the pre-scan check (spec 5, decision 8): in spec when the peak is
    inside the crops and within DOF95/2 of the cell; out of spec at an
    end crop, far from the cell, flat. 1729 ppi bin 1: DOF95 4336 ->
    2168"""
    # the parabola's top: -620 - 2150 x .05 / (2 x -.15) = -261.67
    r = check(tools, -620, 1729, 1, CHECK3)
    assert r == {"in_spec": 1, "peak": -261.667,
                 "stats": "sharp=-2770:0.2000,-620:0.3000,1530:0.2500"}
    r = check(tools, -620, 1729, 1, [(-2770, "0.30"), (-620, "0.20"),
                                     (1530, "0.10")])
    assert (r["in_spec"], r["why"], r["peak"]) == \
        (0, "peak at an end crop (-2770)", -2770)
    # the same crops judged against a cell at +2000: 2262 steps away
    r = check(tools, 2000, 1729, 1, CHECK3)
    assert r["in_spec"] == 0
    assert r["why"].startswith("peak -262 is 2262 steps from the map's "
                               "+2000 (more than DOF95/2 = 21")
    r = check(tools, -620, 1729, 1, [(-2770, "0.300"), (-620, "0.301"),
                                     (1530, "0.302")])
    assert r == {"in_spec": 0,
                 "why": "flat response (0.3000..0.3020): no usable peak",
                 "stats": "sharp=-2770:0.3000,-620:0.3010,1530:0.3020"}


@needs_cc
def test_engine_sweep_edge(tools):
    """rule (a), spec 10: a sweep whose peak stays at the clamp edge says
    so ("edge"), the page warns that calibration is needed; a flat one
    does not"""
    rise = [(-4300, "0.10"), (-2150, "0.20"), (0, "0.30"), (2150, "0.40"),
            (4300, "0.50")]
    r = sweep(tools, 5, 1729, 1, rise + [(6450, "0.60"), (8600, "0.70")])
    assert r["edge"] == 1 and "none" in r
    r = sweep(tools, 5, 1729, 1, [(-8600, "0.5"), (-6450, "0.4"),
                                  (-4300, "0.3"), (-2150, "0.2"),
                                  (0, "0.1")])
    assert r["edge"] == 1
    r = sweep(tools, 3, 2117, 1, [(-2170, "0.300"), (-620, "0.301"),
                                  (930, "0.302")])
    assert "edge" not in r


@needs_cc
def test_engine_region_sharpness(tools, tmp_path):
    """the in-scan reference (spec 7): a region of a window's raw scored
    as a crop is: the whole crop scores what ftw_sweep_add gives it; its
    even half scores 0"""
    pytest.importorskip("numpy")
    edge = [[1000] * 8 + [4000] * 8] * 40
    p = crop_files(tmp_path, "s.raw", edge)
    whole = json.loads(cli_out(tools, "--region", 0, 16, 0, 40, p))
    swept = json.loads(cli_out(tools, "--sweep", 3, 1729, 1, "0@%s" % p,
                               "1=0.1", "2=0.2").splitlines()[0])
    assert whole == swept and whole["sharp"] > 0
    assert json.loads(cli_out(tools, "--region", 8, 8, 0, 40, p)) == \
        {"sharp": 0.0}
    r = subprocess.run([str(tools[1]), "--region", "10", "8", "0", "40",
                        str(p)], capture_output=True, text=True)
    assert (r.returncode, r.stderr) == \
        (1, "ftweb_cli: region: outside the scan\n")
