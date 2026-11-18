# SPDX-License-Identifier: GPL-2.0-or-later
"""The web page (quixote/www): its worker (ftweb.js, the engine's
wasm behind messages) under node, and the whole page end to end in a
headless Chromium against ftwebd on its fake scanner (ftwebd_fake): the
session, one task per window, the focus sweeps the page answers, the
viewer, take over and restart from failed; the JPEGs it writes to the
picked folder are ftdev cut + ftdev print --roll's, byte for byte.
Skipped without the wasi-sdk, node >= 22 (and Chromium for the
end-to-end)."""
import base64
import json
import re
import shutil
import socket
import struct
import subprocess
import sys
import threading
import time
import urllib.request
from pathlib import Path

import pytest

from tests.test_ftweb import (DMAX_TXT, FTWEB, LENS_2P, LENS_P, MAP_A, NODE,
                               PPIS, SIZES, WASI_SDK, dof95, exif_orientation,
                               jpeg_size, make)
from tests.test_ftwebd import Server

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tests" / "fixtures"))
from webdav_fake import Dav  # noqa: E402
WWW = ROOT / "quixote" / "www"
FIX = ROOT / "tests" / "fixtures" / "ftwebd"
FTDEV = ROOT / "ftdev" / "ftdev"
CHROME = next((c for c in (shutil.which(n) for n in (
    "chromium", "chromium-browser", "google-chrome", "google-chrome-stable"))
    if c), None)
pytestmark = pytest.mark.skipif(
    shutil.which("make") is None or shutil.which("cc") is None or
    not (WASI_SDK / "bin" / "clang").exists() or NODE is None,
    reason="needs make, cc, the wasi-sdk (WASI_SDK) and node >= 22 (NODE)")


@pytest.fixture(scope="module")
def built():
    make("-C", ROOT / "quixote" / "engine", "www", "WASI_SDK=%s" % WASI_SDK)
    make("-C", ROOT / "sancho" / "server", "ftwebd_fake")
    make("-C", ROOT / "ftdev")
    make("-C", ROOT / "libft", "test/window_dump")
    return WWW / "ftweb.wasm"


def native_resolutions(dmax=None):
    """the native engine's landing-page resolutions (ftweb_cli), on a
    measured Dmax table (a dmax.txt) when given"""
    make("-C", FTWEB)
    table = ["--dmax", str(dmax)] if dmax else []
    r = subprocess.run([str(FTWEB / "ftweb_cli"), "--resolutions", *table,
                        *map(str, PPIS)], capture_output=True, text=True)
    assert r.returncode == 0, r.stdout + r.stderr
    return json.loads(r.stdout)


def worker(tmp, calls):
    """the page's worker runs calls (worker_run.mjs) -> one reply each"""
    p = tmp / "calls.json"
    p.write_text(json.dumps(calls))
    r = subprocess.run([NODE, "--no-warnings", str(FIX / "worker_run.mjs"),
                        str(WWW), str(p)], capture_output=True, text=True)
    assert r.returncode == 0, r.stdout + r.stderr
    return json.loads(r.stdout)


def test_worker_plans_as_ftdev(built, tmp_path):
    """the page's planner (ftw_plan through the worker) writes ftdev
    plan's job; every plan starts again from the preview's job"""
    pv = (FIX / "preview.job").read_text()
    sizes = [2450, 2450, 3000, 0, 2450, 0]
    rep = worker(tmp_path, [
        {"op": "job", "a": [pv]},
        {"op": "plan", "a": [sizes]},
        {"op": "plan", "a": [[0, 0, 0, 3000, 0, 0]]},
        {"op": "plan", "a": [sizes]},
        {"op": "jobJson", "a": ["px=666\nx=2\nbin=12\n"]},
    ])
    assert all("r" in x for x in rep), rep
    first, again = rep[1]["r"], rep[3]["r"]
    assert first == again                     # from the base, not the plan
    assert rep[2]["r"]["windows"] == 1
    shutil.copy(FIX / "preview.job", tmp_path / "strip.job")
    r = subprocess.run([str(FTDEV), "plan", str(tmp_path / "strip.job"),
                        "--size", "4mp:1-2,5", "--size", "6mp:3"],
                       capture_output=True, text=True)
    assert r.returncode == 0, r.stderr
    assert first["text"] == (tmp_path / "strip.job").read_text()
    assert first["windows"] == int(r.stdout.split("\n")[-2].split()[0])
    j = rep[4]["r"]
    assert j["film"] == "neg" and j["holder"] == "24x217"
    fr = j["frames"]
    assert [f["n"] for f in fr] == [1, 2, 3, 4, 5, 6]
    assert [f["px"] for f in fr] == [2450, 2450, 3000, 0, 2450, 0]
    # each frame's planned ppi (the review says when a frame raises it)
    assert [f["ppi"] for f in fr] == [1729, 1729, 2117, 0, 1729, 0]
    assert fr[0]["group"] == fr[1]["group"] != fr[2]["group"]
    assert fr[5]["type"] == "partial" and not any(f["done"] for f in fr)
    # boxes in strip.png pixels (525 ppi), along the strip in order
    assert all(a["x"] < b["x"] for a, b in zip(fr, fr[1:]))
    assert fr[0]["w"] == pytest.approx(36 / 25.4 * 525, rel=0.02)


def test_worker_job_from_the_box(built, tmp_path):
    """strip.job as the box keeps it (planLoad): its sizes and done
    frames show; without one, no sizes"""
    pv = (FIX / "preview.job").read_text()
    done = pv.replace("done = no", "done = yes", 1)
    rep = worker(tmp_path, [
        {"op": "job", "a": [pv]},
        {"op": "jobJson", "a": [None]},
        {"op": "planLoad", "a": [done]},
        {"op": "jobJson", "a": [None]},
        {"op": "planLoad", "a": ["[strip]\nbogus = 1\n"]},
    ])
    assert [f["px"] for f in rep[1]["r"]["frames"]] == [0] * 6
    fr = rep[3]["r"]["frames"]
    assert fr[0]["done"] and not fr[1]["done"]
    assert fr[0]["px"] == 2450
    assert "bogus" in rep[4]["err"]


def test_worker_frame_box(built, tmp_path):
    """a crop: the frame's box in the preview's pixels (as jobJson gives
    it) moves the base job's window; the base job's text comes back for
    strip.preview.job; plans start from the new box; a box outside the
    holder and an unknown frame are refused"""
    pv = (FIX / "preview.job").read_text()
    meta = "px=666\nx=2\nbin=12\n"
    rep = worker(tmp_path, [
        {"op": "job", "a": [pv]},
        {"op": "jobJson", "a": [meta]},
    ])
    f1 = rep[1]["r"]["frames"][0]
    box = [f1["x"] + 10, f1["y"] + 5, f1["w"] - 20, f1["h"] - 10]
    rep = worker(tmp_path, [
        {"op": "job", "a": [pv]},
        {"op": "frameBox", "a": [1, box, meta]},
        {"op": "jobJson", "a": [meta]},
        {"op": "plan", "a": [[2452, 0, 0, 0, 0, 0]]},
        {"op": "frameBox", "a": [1, [box[0], -500, box[2], box[3]], meta]},
        {"op": "frameBox", "a": [42, box, meta]},
    ])
    assert "[frame 1]" in rep[1]["r"] and "window = " in rep[1]["r"]
    assert "window = 4.000 1.600" not in rep[1]["r"]
    g = rep[2]["r"]["frames"][0]
    assert [round(g[k], 1) for k in "xywh"] == [round(v, 1) for v in box]
    assert rep[3]["r"]["windows"] == 1
    assert "window outside the holder" in rep[4]["err"]
    assert rep[5] == {"err": "frame 42 is not in the job"}


def test_worker_frame_add(built, tmp_path):
    """a drawn frame: number 7, in strip order, 1..6 untouched; a box under
    3 mm and one over frame 1 refused"""
    pv = (FIX / "preview.job").read_text()
    meta = "px=666\nx=2\nbin=12\n"
    rep = worker(tmp_path, [
        {"op": "job", "a": [pv]},
        {"op": "jobJson", "a": [meta]},
    ])
    f1 = rep[1]["r"]["frames"][0]
    band = [f1["x"] + 5, f1["y"] + f1["h"] + 6, 400, 70]
    rep = worker(tmp_path, [
        {"op": "job", "a": [pv]},
        {"op": "frameAdd", "a": [band, meta]},
        {"op": "frameAdd", "a": [[band[0], band[1], 8, 8], meta]},
        {"op": "frameAdd", "a": [[f1["x"] + 20, f1["y"] + 20, 400, 300], meta]},
        {"op": "jobJson", "a": [meta]},
    ])
    assert rep[1]["r"]["n"] == [7]
    assert "under the minimum" in rep[2]["err"]
    assert "overlaps frame 1" in rep[3]["err"]
    # 7 is drawn under frame 1 but starts a little further along: strip order
    # is by along_start_mm, so it comes second, not last
    assert [f["n"] for f in rep[4]["r"]["frames"]] == [1, 7, 2, 3, 4, 5, 6]


def test_worker_frame_split(built, tmp_path):
    """frame 3 split at its middle: 3 keeps the number, 7 takes next_frame,
    the two touch and keep the across extent; a part under 3 mm refused"""
    pv = (FIX / "preview.job").read_text()
    meta = "px=666\nx=2\nbin=12\n"
    rep = worker(tmp_path, [
        {"op": "job", "a": [pv]},
        {"op": "jobJson", "a": [meta]},
    ])
    f3 = rep[1]["r"]["frames"][2]
    rep = worker(tmp_path, [
        {"op": "job", "a": [pv]},
        {"op": "frameSplit", "a": [3, f3["x"] + f3["w"] / 2, meta]},
        {"op": "jobJson", "a": [meta]},
        {"op": "frameSplit", "a": [3, f3["x"] + 1, meta]},
    ])
    assert rep[1]["r"]["n"] == [3, 7]
    frames = rep[2]["r"]["frames"]
    assert [f["n"] for f in frames] == [1, 2, 3, 7, 4, 5, 6]
    left, right = frames[2], frames[3]
    assert left["type"] == right["type"] == "user"
    assert left["x"] + left["w"] == pytest.approx(right["x"], abs=0.2)
    assert left["w"] + right["w"] == pytest.approx(f3["w"], abs=0.2)
    assert left["y"] == pytest.approx(f3["y"], abs=0.2)
    assert left["h"] == pytest.approx(f3["h"], abs=0.2)
    assert "part under 3 mm along" in rep[3]["err"]


def test_worker_frame_merge(built, tmp_path):
    """frame 5 merged with the next in strip order: one USER frame, their
    union with the gap included, the lower number kept; the last frame
    refused"""
    pv = (FIX / "preview.job").read_text()
    meta = "px=666\nx=2\nbin=12\n"
    rep = worker(tmp_path, [
        {"op": "job", "a": [pv]},
        {"op": "jobJson", "a": [meta]},
    ])
    f5, f6 = rep[1]["r"]["frames"][4:6]
    rep = worker(tmp_path, [
        {"op": "job", "a": [pv]},
        {"op": "frameMerge", "a": [5, meta]},
        {"op": "jobJson", "a": [meta]},
        {"op": "frameMerge", "a": [5, meta]},
    ])
    assert rep[1]["r"]["n"] == [5]
    frames = rep[2]["r"]["frames"]
    assert [f["n"] for f in frames] == [1, 2, 3, 4, 5]
    merged = frames[4]
    assert merged["type"] == "user"
    assert merged["x"] == pytest.approx(f5["x"], abs=0.2)
    assert merged["x"] + merged["w"] == \
        pytest.approx(f6["x"] + f6["w"], abs=0.2)
    assert merged["y"] == pytest.approx(f5["y"], abs=0.2)
    assert merged["h"] == pytest.approx(f5["h"], abs=0.2)
    assert "last frame in strip order" in rep[3]["err"]


def job_with(pv, strip_extra="", drop=(), append=""):
    """the fixture job with a line added to [strip], the last frames dropped
    and sections appended: a [strip] key must never land inside a frame (the
    parser reads it as a frame key and refuses it)"""
    head, rest = pv.split("\n\n[frame 1]", 1)
    job = head + strip_extra + "\n\n[frame 1]" + rest
    for n in drop:
        job = job.split("\n\n[frame %d]" % n)[0]
    return job + append


def test_worker_frames_set(built, tmp_path):
    """a snapshot's frames and next_frame go in, the strip section stays, a
    removed number keeps its strip.print entry (an undo or redo brings it
    back, its clicks with it), the changed frames are the ones the op
    reports"""
    pv = (FIX / "preview.job").read_text()
    meta = "px=666\nx=2\nbin=12\n"
    # the snapshot: frames 1..5 only (6 retired), next_frame 9. The key goes
    # into [strip]: appending it after a frame section makes it a frame key
    snap = job_with(pv, "\nnext_frame = 9", drop=(6,))
    rep = worker(tmp_path, [
        {"op": "job", "a": [pv]},
        {"op": "printLoad", "a": ["emulsion = generic-neg\n\n[frame 6]\ncmyd = 1 0 0 0\n"]},
        {"op": "framesSet", "a": [snap]},
        {"op": "jobJson", "a": [meta]},
        {"op": "printText"},
    ])
    r = rep[2]["r"]
    assert [f["n"] for f in rep[3]["r"]["frames"]] == [1, 2, 3, 4, 5]
    # 6 is gone from the job, not from strip.print: a redo brings it back
    assert "[frame 6]\ncmyd = 1 0 0 0" in rep[4]["r"]
    # the snapshot's own boxes are the base job's already: nothing changed,
    # so the op reports no number
    assert r["n"] == []
    # an older snapshot (the same job before the edit) changes them back
    rep = worker(tmp_path, [
        {"op": "job", "a": [pv]},
        {"op": "printLoad", "a": ["emulsion = generic-neg\n\n[frame 6]\ncmyd = 1 0 0 0\n"]},
        {"op": "framesSet", "a": [snap]},
        {"op": "framesSet", "a": [pv]},
        {"op": "printGet", "a": [6]},
    ])
    assert rep[3]["r"]["n"] == [6]
    assert list(rep[4]["r"].values() if isinstance(rep[4]["r"], dict)
                else rep[4]["r"]) == [1, 0, 0, 0], rep[4]


def test_worker_plan_order(built, tmp_path):
    """the sizes go by position: after a merge the page's order (from
    jobJson) is the engine's, and ftw_plan takes one size per frame"""
    pv = (FIX / "preview.job").read_text()
    meta = "px=666\nx=2\nbin=12\n"
    rep = worker(tmp_path, [
        {"op": "job", "a": [pv]},
        {"op": "frameMerge", "a": [5, meta]},
        {"op": "jobJson", "a": [meta]},
        {"op": "plan", "a": [[2450, 2450, 2450, 2450, 2450]]},
    ])
    assert [f["n"] for f in rep[2]["r"]["frames"]] == [1, 2, 3, 4, 5]
    assert rep[3]["r"]["windows"] >= 1
    assert "one size per frame" not in rep[3].get("err", "")


def test_worker_frames_redetect(built, tmp_path):
    """re-detect: the detector's numbers kept by overlap, a user frame kept
    with its number and moved by the median shift, a fresh frame numbered
    from next_frame; a detected frame under a user frame is dropped"""

    def old_with_user(window):
        """the fixture job plus a user frame 9 and next_frame = 10"""
        head, rest = pv.split("\n[frame 1]", 1)
        return (head + "\nnext_frame = 10\n[frame 1]" + rest +
                "\n\n[frame 9]\ntype = user\ninclude = yes\n"
                "ppi = 1729\nwindow = " + window + "\n")

    pv = (FIX / "preview.job").read_text()
    meta = "px=666\nx=2\nbin=12\n"
    # the user frame sits below the film (27..30 mm across) and after the
    # last frame along: no detected frame matches or drops it
    old = old_with_user("210.000 27.000 3.000 3.000")
    rep = worker(tmp_path, [
        {"op": "job", "a": [pv]},
        {"op": "framesRedetect", "a": [old, meta]},
        {"op": "jobJson", "a": [meta]},
    ])
    r = rep[1]["r"]
    assert r["n"] == [9] and r["shift"] is not None
    assert [f["n"] for f in rep[2]["r"]["frames"]] == [1, 2, 3, 4, 5, 6, 9]
    # a user frame over frame 1: the detected frame is dropped, the user's
    # number stays (the job is still valid without frame 1)
    over = old_with_user("4.000 1.600 36.000 24.400")
    rep = worker(tmp_path, [
        {"op": "job", "a": [pv]},
        {"op": "framesRedetect", "a": [over, meta]},
        {"op": "jobJson", "a": [meta]},
    ])
    assert rep[1]["r"]["n"] == [9]
    assert [f["n"] for f in rep[2]["r"]["frames"]] == [9, 2, 3, 4, 5, 6]


def test_worker_live_rows(built, tmp_path):
    """the live bar: strip.raw.cal first (its dark and white lines told
    apart by level, wherever they sit), then raw preview lines as they
    arrive -> RGBA rows: the film as scanned (never inverted), per column
    (raw - dark) / (white - dark), clamped, gamma 1/2.2; the same whatever
    the chunking; whole lines of the calibration's px only"""
    import numpy as np
    px = 2
    dark = np.array([[100, 200, 300], [50, 50, 50]])
    white = np.array([[1100, 2200, 3300], [450, 850, 1250]])
    # white lines first, one half-lit (the lamp's turn: neither), dark
    # after: classified by level, not by position
    cal = np.concatenate([np.repeat(white[None], 12, 0),
                          ((dark + white) // 2)[None],
                          np.repeat(dark[None], 15, 0)]).astype("<u2")
    raw = np.array([[[350, 700, 1050], [50, 2000, 0]],      # 1/4; 0, >1, <0
                    [[1100, 2200, 3300], [250, 450, 650]]],  # 1; 1/2
                   "<u2")
    (tmp_path / "cal").write_bytes(cal.tobytes())
    (tmp_path / "raw").write_bytes(raw.tobytes())
    (tmp_path / "r0").write_bytes(raw[:1].tobytes())
    (tmp_path / "r1").write_bytes(raw[1:].tobytes())
    (tmp_path / "few").write_bytes(np.concatenate(
        [np.repeat(white[None], 9, 0),
         np.repeat(dark[None], 9, 0)]).astype("<u2").tobytes())
    f = lambda n: {"file": str(tmp_path / n)}
    rep = worker(tmp_path, [
        {"op": "liveRows", "a": [f("raw"), px]},
        {"op": "liveBegin", "a": [f("cal"), px]},
        {"op": "liveRows", "a": [f("raw"), px], "out": str(tmp_path / "a")},
        {"op": "liveRows", "a": [f("r0"), px], "out": str(tmp_path / "b0")},
        {"op": "liveRows", "a": [f("r1"), px], "out": str(tmp_path / "b1")},
        {"op": "liveRows", "a": [f("raw"), 4]},
        {"op": "liveRows", "a": [f("raw"), 5]},
        {"op": "liveBegin", "a": [f("few"), px]},
        {"op": "liveRows", "a": [f("raw"), px]},
    ])
    assert rep[0] == {"err": "live: no calibration for these lines"}
    assert rep[1] == {"r": None}
    assert rep[2]["r"]["h"] == 2 and rep[2]["r"]["w"] == px
    a = np.frombuffer((tmp_path / "a").read_bytes(), "u1").reshape(2, px, 4)
    # by hand: 0.25 ** (1 / 2.2) = 0.5325 -> 136; 0.5 -> 0.7297 -> 186
    assert a[0].tolist() == [[136, 136, 136, 255], [0, 255, 0, 255]]
    assert a[1].tolist() == [[255, 255, 255, 255], [186, 186, 186, 255]]
    b = (tmp_path / "b0").read_bytes() + (tmp_path / "b1").read_bytes()
    assert b == (tmp_path / "a").read_bytes()
    assert rep[5] == {"err": "live: no calibration for these lines"}
    assert rep[6] == {"err": "live: not whole lines of 5 px"}
    # too few reference lines: refused, and the old calibration dropped
    assert rep[7] == {"err": "calibration: 9 dark / 9 white lines"}
    assert rep[8] == {"err": "live: no calibration for these lines"}


def test_worker_strip_print(built, tmp_path):
    """Invert: the streamed strip printed whole through the preview's
    science (strip.print's emulsion, the whole strip's own balance): a
    positive (a frame's dense half prints lighter than its thin half),
    where the live bar shows the negative (the dense half darker); none
    before the stream has rows or below 16 px"""
    pytest.importorskip("numpy")
    import numpy as np
    pv = (FIX / "preview.job").read_text()
    meta = "px=666\nx=2\nbin=12\n"
    boxes = worker(tmp_path, [{"op": "job", "a": [pv]},
                              {"op": "jobJson", "a": [meta]}])[1]["r"]["frames"]
    raw, cal, txt = preview_files(tmp_path, boxes)
    f = lambda p: {"file": str(p)}
    rep = worker(tmp_path, [
        {"op": "printNew", "a": ["generic-neg"]},
        {"op": "stripPrint", "a": [4795]},
        {"op": "streamBegin", "a": [f(cal), meta, None, False]},
        {"op": "streamFeed", "a": [f(raw)]},
        {"op": "streamEnd"},
        {"op": "stripPrint", "a": [8000], "out": str(tmp_path / "inv")},
        {"op": "stripPrint", "a": [8]},
        {"op": "liveBegin", "a": [f(cal), 666]},
        {"op": "liveRows", "a": [f(raw), 666], "out": str(tmp_path / "live")},
        {"op": "stripPrint", "a": [1600]},
    ])
    assert rep[1] == {"err": "strip: no preview rows"}
    d = rep[5]["r"]
    # never up: every stream row (2 fewer than the raw's: the RGB lines
    # realigned), px wide
    assert (d["w"], d["h"], d["rows"]) == (666, 4795, 4795)
    assert rep[6] == {"err": "display: too small"}
    s = rep[9]["r"]                            # the screen's: at most 1600
    assert s["h"] == 1600 and s["rows"] == 4795 and abs(s["w"] - 222) <= 1
    inv = np.frombuffer((tmp_path / "inv").read_bytes(), "u1") \
        .reshape(d["h"], d["w"], 4)[..., :3].astype(float).sum(2)
    live = np.frombuffer((tmp_path / "live").read_bytes(), "u1") \
        .reshape(4797, 666, 4)[..., :3].astype(float).sum(2)
    b = boxes[0]                              # x along (rows), y across
    l0, l1 = int(b["x"]), int(b["x"] + b["w"])
    c0, c1 = int(b["y"]) + 10, int(b["y"] + b["h"]) - 10
    q = (l1 - l0) // 4
    dense = slice(l0 + q // 2, l0 + q)
    thin = slice(l1 - q, l1 - q // 2)
    assert inv[dense, c0:c1].mean() > 1.5 * inv[thin, c0:c1].mean()
    assert live[dense, c0:c1].mean() < live[thin, c0:c1].mean()


def test_worker_strip_print_whole_strip(built, tmp_path):
    """Invert's balance is the whole strip's, not one frame's: a later
    frame (6) made denser changes how frame 1 prints (with frame 1's own
    balance it would not); while the stream is half in, the rows so far
    alone (frame 1 prints as on a strip without the dense frame 6), and
    measured again as the rest comes"""
    pytest.importorskip("numpy")
    import numpy as np
    pv = (FIX / "preview.job").read_text()
    meta = "px=666\nx=2\nbin=12\n"
    boxes = worker(tmp_path, [{"op": "job", "a": [pv]},
                              {"op": "jobJson", "a": [meta]}])[1]["r"]["frames"]
    b1 = next(b for b in boxes if b["n"] == 1)
    b6 = next(b for b in boxes if b["n"] == 6)
    row = 666 * 6
    # the half: past frame 1, before frame 6
    half = (int(b1["x"] + b1["w"]) + int(b6["x"])) // 2 * row
    f = lambda p: {"file": str(p)}
    prints = {}
    for name, more in (("a", None), ("b", {6: 0.8})):
        d = tmp_path / name
        d.mkdir()
        raw, cal, _ = preview_files(d, boxes, more=more)
        r = raw.read_bytes()
        (d / "r0").write_bytes(r[:half])
        (d / "r1").write_bytes(r[half:])
        rep = worker(d, [
            {"op": "printNew", "a": ["generic-neg"]},
            {"op": "streamBegin", "a": [f(cal), meta, None, False]},
            {"op": "streamFeed", "a": [f(d / "r0")]},
            {"op": "stripPrint", "a": [8000], "out": str(d / "half")},
            {"op": "streamFeed", "a": [f(d / "r1")]},
            {"op": "streamEnd"},
            {"op": "stripPrint", "a": [8000], "out": str(d / "full")},
        ])
        for k, i in (("half", 3), ("full", 6)):
            s = rep[i]["r"]
            im = np.frombuffer((d / k).read_bytes(), "u1") \
                .reshape(s["h"], s["w"], 4)[..., :3].astype(float)
            l0, l1 = int(b1["x"]) + 10, int(b1["x"] + b1["w"]) - 10
            c0, c1 = int(b1["y"]) + 10, int(b1["y"] + b1["h"]) - 10
            prints[name, k] = im[l0:l1, c0:c1]
    # the rows so far: frame 6 not in yet, frame 1 the same either way
    assert np.array_equal(prints["a", "half"], prints["b", "half"])
    # the whole strip: frame 6's density moves frame 1's print
    diff = np.abs(prints["a", "full"] - prints["b", "full"]).mean()
    assert diff > 3, diff
    # measured again once the rest came: the half's balance not kept
    moved = max(np.abs(prints[n, "full"] - prints[n, "half"]).mean()
                for n in "ab")
    assert moved > 2, moved


def test_worker_lens(built, tmp_path):
    """the box's focus.txt reaches the planner, checked by C"""
    rep = worker(tmp_path, [
        {"op": "lens", "a": ["film = 1\nw = 2\n"]},
        {"op": "lens", "a": ["# fit\nfilm = 1468601.0\nw = 268105.0\n"
                             "fl = 317836.0\np = 3.4799e-04\n"]},
    ])
    assert rep[0] == {"err": "focus file: needs film, w, fl and p"}
    assert rep[1] == {"r": None}


def test_worker_dof95(built, tmp_path):
    """the depth of field the page shows: ftw_dof95 (libft's law) on the
    box's lens; jobJson's dof per planned frame at its ppi and bin"""
    pv = (FIX / "preview.job").read_text()
    rep = worker(tmp_path, [
        {"op": "dof95", "a": [6300, 1]},
        {"op": "dof95", "a": [3150, 2]},
        {"op": "job", "a": [pv]},
        {"op": "plan", "a": [[2450, 2450, 3000, 0, 0, 0]]},
        {"op": "jobJson", "a": [None]},
        {"op": "lens", "a": [LENS_2P]},
        {"op": "dof95", "a": [3000, 1]},
    ])
    assert rep[0]["r"] == pytest.approx(dof95(6300, 1), abs=1e-9)
    assert rep[1]["r"] == pytest.approx(dof95(3150, 2), abs=1e-9)
    assert rep[6]["r"] == pytest.approx(dof95(3000, 1, 2 * LENS_P),
                                        abs=1e-9)
    text = rep[3]["r"]["text"]
    secs = text.split("\n[frame ")[1:]
    fr = rep[4]["r"]["frames"]
    for f, s in zip(fr, secs):
        ppi = float(s.split("\nppi = ")[1].split()[0])
        b = int(s.split("\nbin = ")[1].split()[0])
        want = round(dof95(ppi * b, b)) if f["px"] else 0
        assert f["dof"] == want, (f, ppi, b)
    assert [f["dof"] > 0 for f in fr] == [True] * 3 + [False] * 3


def test_worker_print_file(built, tmp_path):
    """strip.print through the worker: clicks read and set, the emulsion
    changed (clicks that fit stay), the file text"""
    rep = worker(tmp_path, [
        {"op": "emulsions"},
        {"op": "printLoad", "a": ["emulsion = generic-neg\n\n[frame 2]\n"
                                  "cmyd = 3 -2 0 1\n"]},
        {"op": "printGet", "a": [2]},
        {"op": "printGet", "a": [5]},
        {"op": "clicks", "a": [5, [0, 1, 0, -1]]},
        {"op": "printText"},
        {"op": "printEmulsion", "a": ["generic-neg"]},
        {"op": "printEmulsion", "a": ["nope"]},
        {"op": "clicks", "a": [5, [100, 0, 0, 0]]},
        {"op": "rotate", "a": [2, 270]},
        {"op": "rotation", "a": [2]},
        {"op": "rotation", "a": [7]},
        {"op": "rotate", "a": [7, 45]},
        {"op": "printEmulsion", "a": ["generic-bw"]},
        {"op": "printText"},
    ])
    ems = rep[0]["r"]
    assert {"id", "name", "mode"} <= set(ems[0])
    assert any(e["id"] == "generic-neg" for e in ems)
    assert rep[2]["r"] == [3, -2, 0, 1]
    assert rep[3]["r"] == [0, 0, 0, 0]
    assert rep[5]["r"] == ("emulsion = generic-neg\n\n[frame 2]\n"
                           "cmyd = 3 -2 0 1\n\n[frame 5]\ncmyd = 0 1 0 -1\n")
    assert rep[6]["r"] == 0                   # nothing dropped
    assert rep[7] == {"err": "not an emulsion"}
    assert rep[8] == {"err": "cmyd: C 100 is out of range (-99..99)"}
    # the turn: read and set; it stays when the emulsion drops the clicks
    assert rep[10]["r"] == 270 and rep[11]["r"] == 0
    assert rep[12] == {"err": "rotate: 45 is not 0, 90, 180 or 270"}
    assert rep[13]["r"] == 2                  # both frames' clicks dropped
    assert rep[14]["r"] == ("emulsion = generic-bw\n\n[frame 2]\n"
                            "rotate = 270\n")


def test_worker_frame_names(built, tmp_path):
    """a frame's name through the worker: set, read, cleared, refused"""
    rep = worker(tmp_path, [
        {"op": "printNew", "a": ["generic-neg"]},
        {"op": "name", "a": [3]},
        {"op": "setName", "a": [3, "2026-10-18_a_03"]},
        {"op": "name", "a": [3]},
        {"op": "printText"},
        {"op": "setName", "a": [3, "no way"]},
        {"op": "setName", "a": [3, ""]},
        {"op": "printText"},
    ])
    assert rep[1]["r"] == ""
    assert rep[3]["r"] == "2026-10-18_a_03"
    assert rep[4]["r"] == ("emulsion = generic-neg\n\n[frame 3]\n"
                           "name = 2026-10-18_a_03\n")
    assert rep[5] == {"err": "name: 'no way' is not 1..64 of A-Z a-z 0-9 "
                             ". _ - (not starting with .)"}
    assert rep[7]["r"] == "emulsion = generic-neg\n"


def test_worker_print_state(built, tmp_path):
    """every frame of strip.print in one call: its number, clicks, turn
    and name (the page's maps; no per-frame reads)"""
    rep = worker(tmp_path, [
        {"op": "printNew", "a": ["generic-neg"]},
        {"op": "printState"},
        {"op": "clicks", "a": [3, [2, -1, 0, 4]]},
        {"op": "rotate", "a": [3, 90]},
        {"op": "setName", "a": [5, "dog"]},
        {"op": "printState"},
    ])
    assert rep[1]["r"] == []
    assert rep[5]["r"] == [
        {"n": 3, "cmyd": [2, -1, 0, 4], "rot": 90, "name": ""},
        {"n": 5, "cmyd": [0, 0, 0, 0], "rot": 0, "name": "dog"}]


def test_worker_resolutions_and_holders(built, tmp_path):
    """the landing page's choices come from C: MP and the planner's px per
    ppi (36x24 geometry), Dmax the native engine's from the scanner's
    dmax.txt (none before it: null), a ppi no bin reaches refused; the
    holders with their labels"""
    rep = worker(tmp_path, [
        {"op": "resolutions", "a": [list(PPIS)]},
        {"op": "resolutions", "a": [[500]]},
        {"op": "holders"},
        {"op": "dmaxLoad", "a": [DMAX_TXT]},
        {"op": "resolutions", "a": [list(PPIS)]},
        {"op": "dmaxLoad", "a": ["junk\n"]},
    ])
    assert [{k: v for k, v in r.items() if k != "dmax"}
            for r in rep[0]["r"]] == [
        {"ppi": 1220, "mp": 2.0, "px": 1729},
        {"ppi": 1730, "mp": 4.0, "px": 2452},
        {"ppi": 2450, "mp": 8.0, "px": 3472},
        {"ppi": 3000, "mp": 12.1, "px": 4252},
        {"ppi": 3460, "mp": 16.0, "px": 4904},
        {"ppi": 4000, "mp": 21.4, "px": 5669}]
    assert rep[0]["r"] == native_resolutions()
    assert all(r["dmax"] is None for r in rep[0]["r"])
    table = tmp_path / "dmax.txt"
    table.write_text(DMAX_TXT)
    assert rep[4]["r"] == native_resolutions(table)
    assert all(r["dmax"] is not None for r in rep[4]["r"])
    assert rep[5] == {"err": "dmax file line 1: expected scale, 2 line "
                             "counts, 9 numbers and a date"}
    assert rep[1] == {"err": "500 ppi: out of the optics' range"}
    assert rep[2]["r"] == [{
        "name": "24x217", "frames": 6,
        "label": "Filmchrome 24x36x6 (25.2 x 226.8 mm), 6 frames 35 mm "
                 "with borders"}]


BASE_D = (0.21, 0.40, 0.60)          # an orange mask: D r g b


def preview_files(d, boxes, px=666, lines=4797, dark=400.0, white=14000.0,
                  more=None):
    """a synthetic standard preview (strip.raw, .cal, .txt) of the
    preview job's frames: film base outside, each frame dense (a
    negative's highlight) along its first half, thin along its second.
    dark, white: the calibration's counts (the fake scanner's: 300,
    5000); more: frame number -> density added over its whole box"""
    import numpy as np
    dens = np.zeros((lines, px, 3))
    dens[:] = BASE_D
    for b in boxes:
        l0, l1 = int(b["x"]), int(b["x"] + b["w"])
        c0, c1 = int(b["y"]), int(b["y"] + b["h"])
        mid = (l0 + l1) // 2
        dens[l0:mid, c0:c1] += 1.2
        dens[mid:l1, c0:c1] += 0.3
        dens[l0:l1, c0:c1] += (more or {}).get(b["n"], 0)
    raw = dark + 10 ** -dens * (white - dark)
    cal = np.concatenate([np.full((200, px, 3), dark),
                          np.full((50, px, 3), white)])
    (d / "strip.raw").write_bytes(raw.round().astype("<u2").tobytes())
    (d / "strip.raw.cal").write_bytes(cal.astype("<u2").tobytes())
    (d / "strip.raw.txt").write_text("px=%d\nx=2\nbin=12\n" % px)
    return d / "strip.raw", d / "strip.raw.cal", d / "strip.raw.txt"


def test_worker_positive_preview(built, tmp_path):
    """the preview's own raw printed (no clicks): every frame of the
    preview's job, its box's size, a positive (the dense half of the
    negative prints light); the film base from the job or estimated;
    an emulsion of the other film refused"""
    pytest.importorskip("numpy")
    pv = (FIX / "preview.job").read_text()
    meta = "px=666\nx=2\nbin=12\n"
    boxes = worker(tmp_path, [{"op": "job", "a": [pv]},
                              {"op": "jobJson", "a": [meta]}])[1]["r"]["frames"]
    raw, cal, txt = preview_files(tmp_path, boxes)
    based = pv.replace("hf_half_res = no\n", "hf_half_res = no\nfilm_base = "
                       "%.4f %.4f %.4f\n" % BASE_D)
    files = [{"file": str(raw)}, {"file": str(cal)}, meta, None]
    rep = worker(tmp_path, [
        {"op": "printNew", "a": ["generic-neg"]},
        {"op": "job", "a": [pv]},
        {"op": "previewLoad", "a": files},
        {"op": "previewDisplay", "a": [1, 2000],
         "out": str(tmp_path / "f1.rgba")},
        {"op": "previewDisplay", "a": [3, 120]},
        {"op": "previewDisplay", "a": [9, 120]},
        {"op": "job", "a": [based]},
        {"op": "previewLoad", "a": files},
        {"op": "previewDisplay", "a": [1, 2000],
         "out": str(tmp_path / "b1.rgba")},
        {"op": "printNew", "a": ["generic-slide"]},
        {"op": "previewDisplay", "a": [1, 120]},
        {"op": "previewLoad", "a": [files[0], files[1], "px=666\nx=2\nbin=6\n",
                                    None]},
    ])
    assert rep[2]["r"] == 6
    d = rep[3]["r"]
    b = boxes[0]
    assert abs(d["w"] - b["w"]) <= 2 and abs(d["h"] - b["h"]) <= 2
    assert d["w"] > d["h"]                    # along the strip, as shown
    assert max(rep[4]["r"]["w"], rep[4]["r"]["h"]) == 120
    assert rep[5] == {"err": "no such frame in the preview"}
    for name in ("f1.rgba", "b1.rgba"):
        px = (tmp_path / name).read_bytes()
        assert len(px) == d["w"] * d["h"] * 4
        row = d["w"] * 4
        y = d["h"] // 2
        line = px[y * row:(y + 1) * row]
        lum = [sum(line[i:i + 3]) for i in range(0, row, 4)]
        q = d["w"] // 4
        dense, thin = sum(lum[q // 2:q]), sum(lum[3 * q:3 * q + q // 2])
        assert dense > thin * 1.5, name      # a positive: dense prints light
    assert rep[7]["r"] == 6
    assert "slide" in rep[10]["err"]
    assert "standard preview" in rep[11]["err"]


def test_worker_preview_print(built, tmp_path):
    """the review shows a frame as it will print before it is scanned:
    the preview frame with strip.print's clicks and turn (previewDisplay
    stays without them); the standard preview's px for the live bar"""
    pytest.importorskip("numpy")
    pv = (FIX / "preview.job").read_text()
    meta = "px=666\nx=2\nbin=12\n"
    boxes = worker(tmp_path, [{"op": "job", "a": [pv]},
                              {"op": "jobJson", "a": [meta]}])[1]["r"]["frames"]
    raw, cal, txt = preview_files(tmp_path, boxes)
    files = [{"file": str(raw)}, {"file": str(cal)}, meta, None]
    rep = worker(tmp_path, [
        {"op": "printNew", "a": ["generic-neg"]},
        {"op": "job", "a": [pv]},
        {"op": "previewLoad", "a": files},
        {"op": "previewPrint", "a": [1, 300], "out": str(tmp_path / "a")},
        {"op": "clicks", "a": [1, [0, 0, 0, 6]]},
        {"op": "previewPrint", "a": [1, 300], "out": str(tmp_path / "b")},
        {"op": "previewDisplay", "a": [1, 300], "out": str(tmp_path / "c")},
        {"op": "rotate", "a": [1, 90]},
        {"op": "previewPrint", "a": [1, 300]},
        {"op": "previewPx"},
    ])
    a, b, c = ((tmp_path / n).read_bytes() for n in "abc")
    assert a == c                             # no clicks yet: the same
    assert b != a and sum(b) < sum(a)         # D + 6: a darker print
    w, h = rep[3]["r"]["w"], rep[3]["r"]["h"]
    assert (rep[8]["r"]["w"], rep[8]["r"]["h"]) == (h, w)
    assert rep[9]["r"] == 666


def test_worker_stream(built, tmp_path):
    """the streamed preview through the worker: strip.raw.cal first, then
    the raw in whole-line chunks as the live bar reads them: each frame as
    its gap shows (the base job grows, its preview prints), the strip's
    end; a crop cuts the frame again; the page's job puts its windows
    back; plans start from the stream's frames"""
    pytest.importorskip("numpy")
    pv = (FIX / "preview.job").read_text()
    meta = "px=666\nx=2\nbin=12\n"
    boxes = worker(tmp_path, [{"op": "job", "a": [pv]},
                              {"op": "jobJson", "a": [meta]}])[1]["r"]["frames"]
    raw, cal, txt = preview_files(tmp_path, boxes)
    data, row = raw.read_bytes(), 666 * 6
    cuts = [0, 1000 * row, 2500 * row, len(data)]
    for i in range(3):
        (tmp_path / ("c%d" % i)).write_bytes(data[cuts[i]:cuts[i + 1]])
    (tmp_path / "odd").write_bytes(data[:row + 3])
    f = lambda n: {"file": str(tmp_path / n)}
    moved = pv.replace("window = 80.000 1.600 36.000 24.400",
                       "window = 81.000 2.000 34.000 23.000")
    rep = worker(tmp_path, [
        {"op": "printNew", "a": ["generic-neg"]},
        {"op": "streamFeed", "a": [f("c0")]},
        {"op": "streamBegin", "a": [None, meta, None, False]},
        {"op": "streamBegin", "a": [{"file": str(cal)}, meta, None, False]},
        {"op": "streamFeed", "a": [f("c0")]},                       # 4
        {"op": "jobJson", "a": [meta]},
        {"op": "previewPrint", "a": [1, 200]},
        {"op": "streamFeed", "a": [f("odd")]},
        {"op": "streamFeed", "a": [f("c1")]},                       # 8
        {"op": "streamFeed", "a": [f("c2")]},
        {"op": "streamEnd"},
        {"op": "jobJson", "a": [meta]},                             # 11
        {"op": "previewPrint", "a": [2, 2000]},
        {"op": "frameBox", "a": [2, [boxes[1]["x"] + 40, boxes[1]["y"] + 10,
                                     boxes[1]["w"] - 80, boxes[1]["h"] - 20],
                                 meta]},
        {"op": "previewPrint", "a": [2, 2000]},                     # 14
        {"op": "streamWindows", "a": [moved]},
        {"op": "jobJson", "a": [meta]},
        {"op": "plan", "a": [[2452, 2452, 2452, 0, 0, 0]]},         # 17
    ])
    assert rep[1] == {"err": "stream: not begun"}
    assert rep[2] == {"err": "stream: no calibration yet"}
    one = rep[4]["r"]
    assert [x["n"] for x in one["frames"]] == [1] and not one["grid"]
    assert [x["n"] for x in rep[5]["r"]["frames"]] == [1]
    assert rep[6]["r"]["w"] == 200 and rep[6]["r"]["h"] < 200
    assert rep[7] == {"err": "stream: not whole lines"}
    got = one["frames"] + rep[8]["r"]["frames"] + rep[9]["r"]["frames"] + \
        rep[10]["r"]["frames"]
    fr = rep[11]["r"]["frames"]
    assert got == fr
    assert [x["type"] for x in fr] == ["full"] * 5 + ["half"]
    assert rep[10]["r"]["frames"] == [] and rep[10]["r"]["lines"] == 4795
    for g, b in zip(fr, boxes):               # the box: padded 0.3 mm
        assert abs(g["x"] - (b["x"] - 6.2)) < 4 and abs(g["y"] - b["y"]) < 8
    a, b = rep[12]["r"], rep[14]["r"]
    assert b["w"] < a["w"] - 70 and b["h"] < a["h"] - 15   # cut again
    assert rep[15]["r"] == 6                  # every frame's window moved
    f3 = rep[16]["r"]["frames"][2]
    assert abs(f3["w"] - 34 / (25.4 / 525)) < 0.2
    assert rep[17]["r"]["windows"] >= 1


def test_worker_stream_grid(built, tmp_path):
    """frames touching (no gap on the strip): the holder grid cuts them
    every 36 mm, said ("grid") so the page can tell; flagged low"""
    pytest.importorskip("numpy")
    pv = (FIX / "preview.job").read_text()
    for a, b in (("42.000", "40.000"), ("80.000", "76.000"),
                 ("118.000", "112.000"), ("156.000", "148.000"),
                 ("194.000 1.600 20.000", "184.000 1.600 36.000")):
        pv = pv.replace("window = " + a, "window = " + b)
    meta = "px=666\nx=2\nbin=12\n"
    boxes = worker(tmp_path, [{"op": "job", "a": [pv]},
                              {"op": "jobJson", "a": [meta]}])[1]["r"]["frames"]
    raw, cal, txt = preview_files(tmp_path, boxes)
    rep = worker(tmp_path, [
        {"op": "streamBegin", "a": [{"file": str(cal)}, meta, None, False]},
        {"op": "streamFeed", "a": [{"file": str(raw)}]},
        {"op": "streamEnd"},
    ])
    r = rep[1]["r"]
    assert r["grid"] and rep[2]["r"]["grid"]
    fr = r["frames"] + rep[2]["r"]["frames"]
    assert [f["type"] for f in fr] == ["full"] * 6
    assert [f["low"] for f in fr] == [True] * 5 + [False]
    for f, b in zip(fr, boxes):
        assert abs(f["x"] - (b["x"] - 6.2)) < 4


def test_worker_tasks_and_sweep(built, tmp_path):
    """the queue's tasks, a landed window's keys and a sweep's answer
    through the page's worker (the wasm) are the native engine's
    (tests/test_ftweb.py pins those)"""
    pv = (FIX / "preview.job").read_text()
    rep = worker(tmp_path, [
        {"op": "job", "a": [pv]},
        {"op": "plan", "a": [list(SIZES)]},
        {"op": "focusmapUse", "a": ["24x217-a", 0, 0]},
        {"op": "tasks", "a": ["webtest", "share"]},
        {"op": "tasks", "a": ["webtest", "archive"]},
        {"op": "tasks", "a": ["webtest", "scan"]},
        {"op": "shareKeys", "a": [[1, 2], 2450]},
        {"op": "sweepReset"},
        {"op": "sweepPoint", "a": [-4300, 0.10]},
        {"op": "sweepPoint", "a": [-2150, 0.20]},
        {"op": "sweepPoint", "a": [0, 0.30]},
        {"op": "sweepPoint", "a": [2150, 0.25]},
        {"op": "sweepPoint", "a": [4300, 0.15]},
        {"op": "sweepDecide", "a": [5, 1729, 1]},
    ])
    run = lambda *a: subprocess.run([str(FTWEB / "ftweb_cli"), *map(str, a)],
                                    capture_output=True, text=True).stdout
    job = FIX / "preview.job"
    assert rep[3]["r"] == json.loads(run("--tasks", job, "webtest", "share",
                                         "-", "-", "24x217-a", 0, 0,
                                         *SIZES))
    assert rep[4]["r"] == json.loads(run("--tasks", job, "webtest",
                                         "archive", "-", "-", "24x217-a", 0,
                                         0, *SIZES))
    assert rep[5] == {"err": "tasks: kind is share or archive"}
    assert rep[6]["r"] == run("--keys", job, 2450, 1, 2)
    assert rep[13]["r"] == {"offset": 358, "peak": 358.333, "step": 2150,
                            "stats": "sharp=-4300:0.1000,-2150:0.2000,"
                                     "0:0.3000,2150:0.2500,4300:0.1500"}


def test_worker_focusmap(built, tmp_path):
    """the focus map's calls through the page's worker (the wasm) are the
    native engine's (tests/test_ftweb.py pins those); no holder: no plan"""
    pv = (FIX / "preview.job").read_text()
    rep = worker(tmp_path, [
        {"op": "job", "a": [pv]},
        {"op": "plan", "a": [list(SIZES)]},
        {"op": "focusmapLoad", "a": [MAP_A]},                        # 2
        {"op": "tasks", "a": ["webtest", "share"]},                 # 3
        {"op": "focusmapUse", "a": ["24x217-a", 1, 0]},
        {"op": "tasks", "a": ["webtest", "share"]},                 # 5
        {"op": "focusmapHolders"},                                   # 6
        {"op": "focusmapSweep", "a": [1750, 34, -410, 20261114]},    # 7
        {"op": "focusmapCheck", "a": [1750, -261.5, 20261116]},     # 8
        {"op": "focusCalibration", "a": [1729, 1]},                  # 9
        {"op": "sweepReset"},
        {"op": "sweepPoint", "a": [-2770, 0.2]},
        {"op": "sweepPoint", "a": [-620, 0.3]},
        {"op": "sweepPoint", "a": [1530, 0.25]},
        {"op": "checkDecide", "a": [-620, 1729, 1]},                 # 14
        {"op": "focusmapLoad", "a": ["garbage"]},                    # 15
    ])
    m = tmp_path / "focusmap.txt"
    m.write_text(MAP_A)
    run = lambda *a: subprocess.run([str(FTWEB / "ftweb_cli"), *map(str, a)],
                                    capture_output=True, text=True).stdout
    assert rep[2]["r"] == 2
    assert rep[3] == {"err": "tasks: no holder picked (the focus map needs "
                             "it)"}
    assert rep[5]["r"] == json.loads(run("--tasks", FIX / "preview.job",
                                         "webtest", "share", "-", m,
                                         "24x217-a", 1, 0, *SIZES))
    assert rep[6]["r"] == ["24x217-a"]
    assert rep[7]["r"] == "24x217-a 1750 34 -410 1 20261114\n"
    assert rep[8]["r"] == "24x217-a 1750 offset -262 4 20261116\n"
    # the calibration median counts cells: the sweep's one
    assert (rep[9]["r"]["bucket"], rep[9]["r"]["cells"]) == (1750, 1)
    assert rep[14]["r"] == json.loads(run("--check", -620, 1729, 1,
                                          "-2770=0.2", "-620=0.3",
                                          "1530=0.25"))
    assert rep[15] == {"err": "focusmap: the first line is not # focusmap 2"}


class Proxy:
    """a TCP pipe in front of ftwebd (one request per connection, as
    ftwebd answers), the box's slow Wi-Fi breaking. rule(proxy, head) ->
    None (passed) or a list of what to do first, in order: ("hold", path)
    waits while the file exists (at most 25 s: the box fails a sweep
    after 30 s without an answer), ("delay", s) waits s, ("crop", a)
    answers with the upstream's bytes replaced by a focus crop of
    amplitude a (its sharpness grows with a), ("cut", n) the answer cut
    after n bytes (0: the connection dropped unanswered), ("status", k)
    answered k (no body) without asking the upstream. The data socket
    (GET /api/data) is piped frame by frame (ws_pipe): the rule is put
    to each "open" the page says (its head "WS open <id> <from>"), and
    ("recs", r) shapes that task's records (Shaper). GET /_proxy/open
    (from the page) sets .open; GET /_proxy/mark is only its head (a
    mark in .heads)"""
    def __init__(self, port, rule):
        self.up, self.rule, self.open, self.cut = port, rule, False, []
        self.heads = []
        self.tasks = {}
        self.crops = []
        self.ls = socket.create_server(("127.0.0.1", 0))
        self.port = self.ls.getsockname()[1]
        threading.Thread(target=self.loop, daemon=True).start()

    def loop(self):
        while True:
            try:
                c, _ = self.ls.accept()
            except OSError:
                return
            threading.Thread(target=self.one, args=(c,), daemon=True).start()

    def one(self, c):
        data = b""
        while b"\r\n\r\n" not in data:
            d = c.recv(65536)
            if not d:
                return c.close()
            data += d
        head = data.split(b"\r\n\r\n")[0].decode("latin-1")
        self.heads.append(head.split("\r\n")[0])
        if head.startswith("GET /_proxy/"):
            if head.startswith("GET /_proxy/open "):
                self.open = True
            c.sendall(b"HTTP/1.1 204 No Content\r\nConnection: close\r\n\r\n")
            return c.close()
        if head.startswith("GET /api/data "):
            return self.ws_pipe(c, data)
        n, amp, status = None, None, None
        for what, v in self.rule(self, head) or []:
            if what == "hold":
                t0 = time.time()
                while Path(v).exists() and time.time() - t0 < 25:
                    time.sleep(0.05)
            elif what == "delay":
                time.sleep(v)
            elif what == "crop":
                amp = v
            elif what == "cut":
                n = v
                self.cut.append((head.split("\r\n")[0], n))
            elif what == "status":
                status = v
        if status is not None:
            c.sendall(b"HTTP/1.1 %d Not There\r\nContent-Length: 0\r\n"
                      b"Connection: close\r\n\r\n" % status)
            return c.close()
        if n == 0:
            return c.close()
        u = socket.create_connection(("127.0.0.1", self.up))
        u.sendall(data)

        def up():                    # the rest of the request, if any
            try:
                while True:
                    d = c.recv(65536)
                    if not d:
                        break
                    u.sendall(d)
            except OSError:
                pass
        threading.Thread(target=up, daemon=True).start()
        sent, whole = 0, b""
        try:
            while True:
                d = u.recv(65536)
                if not d:
                    break
                if amp is not None:
                    whole += d
                    continue
                if n is not None and sent + len(d) >= n:
                    c.sendall(d[:n - sent])
                    break
                c.sendall(d)
                sent += len(d)
            if amp is not None:
                h, _, body = whole.partition(b"\r\n\r\n")
                c.sendall(h + b"\r\n\r\n" + crop_bytes(len(body), amp))
        except OSError:
            pass
        for x in (u, c):
            try:
                x.shutdown(socket.SHUT_RDWR)
            except OSError:
                pass
            x.close()

    def ws_open(self, c, line):
        """one open's rule (its head the "WS open" line): "hold" and
        "delay" wait before the open goes up; "cut" 0 or "status" drop
        the connection there (None); "cut" n after n bytes of the
        records that follow; "recs" r shapes them. The Shaper, else
        None"""
        n, recs = None, {}
        for what, v in self.rule(self, line) or []:
            if what == "hold":
                t0 = time.time()
                while Path(v).exists() and time.time() - t0 < 25:
                    time.sleep(0.05)
            elif what == "delay":
                time.sleep(v)
            elif what == "cut":
                n = v
                self.cut.append((line, n))
            elif what == "status":
                n = 0
            elif what == "recs":
                recs = v
        if n == 0:
            return None
        box = {"sent": 0}

        def emit(rec):
            frame = ws_frame(2, rec)
            if n is not None and box["sent"] + len(frame) >= n:
                c.sendall(frame[:n - box["sent"]])
                raise Cut
            c.sendall(frame)
            box["sent"] += len(frame)
        return Shaper(recs, emit)

    def ws_pipe(self, c, data):
        """the data socket (GET /api/data, a WebSocket) piped frame by
        frame: the page's "open" and "ack" words into .heads ("WS open
        <id> <from>", "WS ack <id> <n>"; hello, with its token, left
        out), each open put to the rule first (ws_open); the box's
        records then shaped (Shaper), its other frames passed"""
        u = socket.create_connection(("127.0.0.1", self.up))
        u.sendall(data)
        lock = threading.Lock()
        cur = {"shaper": None}

        def drop():
            for x in (u, c):
                try:
                    x.shutdown(socket.SHUT_RDWR)
                except OSError:
                    pass

        def up():
            buf = bytearray()
            try:
                while True:
                    d = c.recv(65536)
                    if not d:
                        break
                    buf += d
                    while True:
                        f = ws_take(buf)
                        if f is None:
                            break
                        op, payload, raw = f
                        line = "WS " + payload.decode("latin-1") \
                            if op == 1 else ""
                        if line.startswith("WS open "):
                            self.heads.append(line)
                            shaper = self.ws_open(c, line)
                            if shaper is None:
                                return drop()
                            with lock:
                                cur["shaper"] = shaper
                        elif line.startswith("WS ack "):
                            self.heads.append(line)
                        u.sendall(raw)
            except OSError:
                pass
            drop()
        threading.Thread(target=up, daemon=True).start()
        try:
            head = b""
            while b"\r\n\r\n" not in head:
                d = u.recv(65536)
                if not d:
                    raise OSError("no answer")
                head += d
            h, _, rest = head.partition(b"\r\n\r\n")
            c.sendall(h + b"\r\n\r\n")
            buf = bytearray(rest)
            while True:
                f = ws_take(buf)
                if f is None:
                    d = u.recv(65536)
                    if not d:
                        break
                    buf += d
                    continue
                op, payload, raw = f
                with lock:
                    shaper = cur["shaper"]
                if op == 2 and shaper is not None:
                    t, i, k = struct.unpack_from("<BII", payload)
                    shaper.rec(t, i, payload[9:9 + k])
                else:
                    c.sendall(raw)
        except (Cut, OSError):
            pass
        drop()
        u.close()
        c.close()

    def task(self, tid):
        """the box's task tid (its snapshot's line: kind, name, strip)"""
        if tid not in self.tasks:
            try:
                with urllib.request.urlopen(
                        "http://127.0.0.1:%d/api/tasks" % self.up,
                        timeout=5) as r:
                    for t in json.load(r)["tasks"]:
                        self.tasks[t["id"]] = t
            except OSError:
                pass
        return self.tasks.get(tid)

    def close(self):
        self.ls.close()


class Cut(Exception):
    pass


def ws_take(buf):
    """one whole WebSocket frame off the front of buf (a bytearray):
    (opcode, payload unmasked, its raw bytes), or None for more"""
    if len(buf) < 2:
        return None
    op, n, at = buf[0] & 0x0F, buf[1] & 0x7F, 2
    if n == 126:
        if len(buf) < 4:
            return None
        n, at = struct.unpack_from(">H", buf, 2)[0], 4
    elif n == 127:
        if len(buf) < 10:
            return None
        n, at = struct.unpack_from(">Q", buf, 2)[0], 10
    key = b""
    if buf[1] & 0x80:
        if len(buf) < at + 4:
            return None
        key, at = bytes(buf[at:at + 4]), at + 4
    if len(buf) < at + n:
        return None
    payload = bytes(buf[at:at + n])
    if key:
        payload = bytes(b ^ key[i % 4] for i, b in enumerate(payload))
    raw = bytes(buf[:at + n])
    del buf[:at + n]
    return op, payload, raw


def ws_frame(op, payload):
    """a server's frame: unmasked, FIN set"""
    n = len(payload)
    if n < 126:
        head = struct.pack(">BB", 0x80 | op, n)
    elif n < 65536:
        head = struct.pack(">BBH", 0x80 | op, 126, n)
    else:
        head = struct.pack(">BBQ", 0x80 | op, 127, n)
    return head + payload


class Shaper:
    """a task's records on their way to the page, one at a time
    (rec(type, index, body)): a focus crop's part (its HEADER has
    crop=k, k > 0) held while r["hold"] exists (at most 25 s) and, with
    r["amp"], its image lines a crop of amplitude r["amp"][k]
    (crop_bytes, continued line to line), r["late"][k] s waited first,
    r["late_end"][k] s before its last line and END (the page holds a
    crop whole once its lines came; the box, its records in the ring,
    goes on meanwhile); each crop's k onto r["seen"]; r["pace"] s
    waited a MB; emit(record bytes) passes one on"""

    def __init__(self, r, emit):
        self.r, self.emit = r, emit
        self.amp, self.at, self.sent, self.mb = None, 0, 0, 0
        # late_end: each image line held until the next record shows
        # whether it is its crop's last
        self.held = None

    def out(self, rec):
        self.emit(rec)
        self.sent += len(rec)
        if self.r.get("pace") and self.sent >> 20 > self.mb:
            self.mb = self.sent >> 20
            time.sleep(self.r["pace"])

    def rec(self, t, i, body):
        r = self.r
        if t == 1:
            m = re.search(rb"(?m)^crop=(\d+)", body)
            crop = int(m.group(1)) if m else 0
            self.amp, self.at = None, 0
            if crop:
                if r.get("seen") is not None:
                    r["seen"].append(crop)
                time.sleep((r.get("late") or {}).get(crop, 0))
                t0 = time.time()
                while r.get("hold") and Path(r["hold"]).exists() \
                        and time.time() - t0 < 25:
                    time.sleep(0.05)
                if r.get("amp"):
                    self.amp = r["amp"][crop]
        elif t == 5 and r.get("late_end"):
            m = re.match(rb"crop=(\d+)", body)
            time.sleep(r["late_end"].get(int(m.group(1)) if m else 0, 0))
        elif t == 4 and self.amp is not None:
            body = crop_bytes(len(body), self.amp, self.at)
            self.at += len(body) // 2
        rec = struct.pack("<BII", t, i, len(body)) + body
        if r.get("late_end") and t == 4:
            if self.held:
                self.out(self.held)
            self.held = rec
            return
        if self.held:
            self.out(self.held)
            self.held = None
        self.out(rec)


def recs_of(data):
    """a task's records as stream.js keeps them in OPFS (the wire's
    format): [(type, index, body)]; a torn tail left out"""
    out, at = [], 0
    while at + 9 <= len(data):
        t, i, k = struct.unpack_from("<BII", data, at)
        if at + 9 + k > len(data):
            break
        out.append((t, i, data[at + 9:at + 9 + k]))
        at += 9 + k
    return out


def parts_of(data):
    """a task's OPFS file -> {crop: {head, cal, faul, raw, lines}} (the old
    .raw.txt, .raw.cal, .raw.faul, .raw), whether it ended (END)"""
    ps, p, end = {}, None, False
    for t, _, b in recs_of(data):
        if t == 1:
            m = re.search(rb"(?m)^crop=(\d+)", b)
            p = ps[int(m.group(1)) if m else 0] = {
                "head": b.decode(), "cal": b"", "faul": None, "raw": b"",
                "lines": 0}
        elif t == 2:
            p["cal"] += b
        elif t == 3:
            p["faul"] = b
        elif t == 4:
            p["raw"] += b
            p["lines"] += 1
        elif t == 5:
            end = True
    return ps, end


def opfs_bytes(out, key):
    """a task's file the driver saved from the page's OPFS (b"": none)"""
    return Path(out[key]).read_bytes() if out.get(key) else b""


def crop_bytes(n, amp, at=0):
    """a focus crop's raw (n bytes of 16-bit RGB, from its sample at) as
    the box would send it: stripes 4 samples wide, 2650 +- amp counts
    (the fake scanner's dark 300 and white 5000 around them): the larger
    amp, the sharper"""
    import numpy as np
    i = np.arange(at, at + n // 2)
    v = 2650 + amp * (2 * ((i // 3 // 4) % 2) - 1)
    return v.astype("<u2").tobytes()


# the preview's data paced: each MB of its stream waits this long (the
# fake scanner scans it in a moment; the page pulls it as the box's Wi-Fi
# would)
PACE = 0.3
# a focus crop's amplitude by its number: the first sweep (5 crops)
# rising to its end, the follow-up (crops 6, 7) peaking at 6 between two
# equal ones: the parabola's top is crop 6's offset exactly
AMP = {1: 100, 2: 200, 3: 300, 4: 400, 5: 500, 6: 600, 7: 500, 8: 400}
# a task's data over the data socket: the page's words as the proxy
# notes them (Proxy.ws_pipe)
DATA = re.compile(r"WS open (\d+) (\d+)$")
ACK = re.compile(r"WS ack (\d+) (\d+)$")
WINNAME = re.compile(r"w[\d.]+_h[0-9a-f]{8}(_g\d+)?$")


def data_of(px, head):
    """a data GET's task (its snapshot line), else None"""
    m = DATA.match(head)
    return px.task(int(m.group(1))) if m else None


def is_preview(px, head):
    t = data_of(px, head)
    return bool(t) and t["kind"] == "preview"


def is_window(px, head):
    t = data_of(px, head)
    return bool(t) and t["kind"] == "share" and \
        bool(WINNAME.match(t["name"]))


def page_rule(rule, hold, crops):
    """a test's own rule, then a data stream's records: the preview
    paced, a focus crop held while the hold file exists and (crops) given
    its known peak"""
    def r(px, head):
        a = rule(px, head) if rule else None
        if a is not None and any(w == "status" for w, _ in a):
            return a
        if DATA.match(head):
            t = data_of(px, head) or {}
            r0 = {"pace": PACE if t.get("kind") == "preview" else 0,
                  "hold": hold, "amp": AMP if crops else None,
                  "seen": px.crops}
            own = [v for w, v in a or [] if w == "recs"]
            return [x for x in a or [] if x[0] != "recs"] + \
                [("recs", dict(r0, **own[0]) if own else r0)]
        return a
    return r


def run_page(built, tmp_path, mode, rule=None, crops=True, env=None,
             args=(), dav_url=""):
    """the page in Chromium (page_e2e.mjs, mode) against ftwebd_fake,
    whose scans read the synthetic preview's raw (FTIO_FAKE_IMAGE), through
    the proxy: rule first, then the pacing and (crops) the focus crops'
    peak; dav_url goes to the mode as the fake DAV's URL"""
    pytest.importorskip("numpy")
    meta = "px=666\nx=2\nbin=12\n"
    boxes = worker(tmp_path, [
        {"op": "job", "a": [(FIX / "preview.job").read_text()]},
        {"op": "jobJson", "a": [meta]}])[1]["r"]["frames"]
    (tmp_path / "pv").mkdir()
    raw, _, _ = preview_files(tmp_path / "pv", boxes, dark=300.0,
                              white=5000.0)
    box = tmp_path / "box"
    box.mkdir()
    dl = tmp_path / "dl"
    dl.mkdir()
    hold = tmp_path / "hold"
    srv = Server(ROOT / "sancho" / "server" / "ftwebd_fake", box,
                 env=dict(env or {}, FTIO_FAKE_IMAGE=str(raw)),
                 alive_ms=30000, args=args)
    px = Proxy(srv.port, page_rule(rule, hold, crops))
    try:
        r = subprocess.run([NODE, "--no-warnings", str(FIX / "page_e2e.mjs"),
                            CHROME, "http://127.0.0.1:%d/" % px.port,
                            str(dl), mode, str(hold), dav_url],
                           capture_output=True, text=True, timeout=600)
    finally:
        px.close()
        hold.unlink(missing_ok=True)
        srv.close()
    assert r.returncode == 0, "HEADS " + "\n".join(h for h in px.heads if "ack" not in h)[-3000:] + r.stderr[-3000:] + "\n---\n" + \
        srv.output()[-1500:]
    out = json.loads(r.stdout)
    out["cut"] = px.cut
    out["heads"] = px.heads
    out["crops"] = px.crops
    return out, box, dl


def check_stream_once(out, key, tid):
    """task tid's data as the page kept it (OPFS, out[key]): every record
    once, in order, to its END; the page acked them all"""
    rs = recs_of(opfs_bytes(out, key))
    assert rs, key
    assert [i for _, i, _ in rs] == list(range(len(rs)))
    assert rs[-1][0] == 5
    acks = [int(m.group(2)) for m in map(ACK.match, out["heads"])
            if m and m.group(1) == str(tid)]
    assert acks and max(acks) == len(rs), (acks[-5:], len(rs))
    return rs


def ledger_line(ledger, name):
    return next(l for l in ledger.splitlines() if " name=%s " % name in l)


needs_chrome = pytest.mark.skipif(CHROME is None, reason="needs Chromium")


@pytest.fixture(scope="module")
def full(built, tmp_path_factory):
    tmp = tmp_path_factory.mktemp("full")
    return (tmp,) + run_page(built, tmp, "full")


@needs_chrome
def test_page_end_to_end(full):
    check_end_to_end(*full[:3])


def bucket(window):
    """the focus map's bucket of a task's window (ft_get_focusmap_bucket)"""
    return int(window["ppi"] * window["bin"] / 50 + 0.5) * 50


@needs_chrome
def test_page_answers_a_sweep(full):
    """window {1, 2, 3} with nothing saved: a 5-crop sweep; the crops rise
    to its end, so the page asks one more sweep beyond it (crops 6 and
    7), whose top (crop 6, between two equal ones) is the offset it
    answers; then strip.focus and the scores on the task's ledger line;
    the peak is the holder + bucket's offset in the map (spec 2026-11-16);
    window {5} waited for that answer: it carries the offset at the same
    bucket, else sweeps its own (never measured)"""
    _, out, box, _ = full
    t1, t2 = out["tasks"][:2]
    sweep = t1["body"]["focus"]["sweep"]
    assert len(sweep) == 5 and t1["body"]["frames"] == [1, 2, 3]
    step = sweep[1] - sweep[0]
    six = sweep[4] + step
    line = ledger_line(out["ledger"], t1["name"])
    assert " offset=%d " % six in line
    assert " sweep=%s,%d,%d " % (",".join(map(str, sweep)), six,
                                 six + step) in line
    st = re.search(r' stats="sharp=([^"]+)"', line).group(1).split(",")
    assert [int(x.split(":")[0]) for x in st] == sweep + [six, six + step]
    w = t1["body"]["window"]
    # the sweep's peak is the holder + bucket's offset (rule 1): bucket
    # 50 x round(ppi x bin / 50)
    assert re.search(r"^24x217-a %d offset %d 1 \d{8}$" %
                     (bucket(w), six), out["map"], re.M), out["map"]
    w2 = t2["body"]["window"]
    assert t2["body"]["frames"] == [5, 6]
    if bucket(w2) == bucket(w):
        # the same bucket, measured now: window {5, 6} carries the offset
        assert t2["body"]["focus"] == {"offset": six}
        last, lw, src = six, w2, "offset"
    else:
        # another bucket, never measured: its own sweep, the same rise to
        # its follow-up
        s2 = t2["body"]["focus"]["sweep"]
        assert len(s2) == 5
        last, lw, src = s2[4] + (s2[1] - s2[0]), w2, "sweep"
    # strip.focus: the holder, checked, what the last window used
    assert re.fullmatch(r"holder = 24x217-a\nchecked = 1\noffset = -?\d+\n"
                        r"scale = \d+\nsource = %s\nwhen = "
                        r"\d{4}-\d\d-\d\dT\d\d:\d\d:\d\dZ\n" % src,
                        out["focusFile"])
    assert "\noffset = %d\nscale = %d\n" % (last, lw["ppi"] * lw["bin"]) in \
        out["focusFile"]
    # crop 8 never came (at most 8 a task; 7 here)
    ps, _ = parts_of(opfs_bytes(out, "win1"))
    assert 7 in ps and 8 not in ps


def broken(px, head):
    """the first window's first data GET (its stream from 0) cut after
    3 MB, the next (the resume) dropped unanswered; the rest through"""
    if not is_window(px, head):
        return None
    px.n = getattr(px, "n", 0) + 1
    n = {1: 3 << 20, 2: 0}.get(px.n)
    return None if n is None else [("cut", n)]


@needs_chrome
def test_page_resumes_a_broken_transfer(built, tmp_path):
    """the box's Wi-Fi breaks while the page pulls a window (hundreds
    of MB at ~100 KB/s on the box): the page goes on from the records it
    has (GET from its count, none twice), and its prints are the CLI's as
    before"""
    out, box, _ = run_page(built, tmp_path, "full", broken)
    assert [n for _, n in out["cut"]] == [3 << 20, 0]
    wid = str(sorted(t["id"] for t in out["tasks"])[0])
    gets = [h for h in out["heads"] if DATA.match(h) and
            DATA.match(h).group(1) == wid]
    assert len(gets) >= 3 and DATA.match(gets[0]).group(2) == "0"
    assert int(DATA.match(gets[-1]).group(2)) > 0
    check_end_to_end(tmp_path, out, box)


@needs_chrome
def test_page_stream_replays(built, tmp_path):
    """frame 1 clicked and confirmed while the preview streams; the page
    reloaded meanwhile replays the raw from its start: the same frame 1,
    its decision and click re-attached by number; the preview's end: six
    frames, strip.job the page's, strip.preview.job the stream's (none
    before the end)"""
    out, box, _ = run_page(built, tmp_path, "replay")
    assert out["mid"]["open"] and out["mid"]["frames"] < 6
    # the reload went on from the records it held (OPFS), none twice
    rs = check_stream_once(out, "pvRecs", out["pvId"])
    assert out["linesEnd"] == 4795 == sum(1 for t, _, _ in rs if t == 4)
    # the preview came 8-bit (sqrt1) and was widened here: its HEADER
    # says so, its IMAGE records are 666 px x 3 x 1 B; the CAL lines stay
    # 16-bit; the six frames below were found through the widening
    head = next(b for t, _, b in rs if t == 1).decode()
    assert "\nbits=8\n" in head and "\nencoding=sqrt1\n" in head, head
    assert {len(b) for t, _, b in rs if t == 4} == {1998}
    assert {len(b) for t, _, b in rs if t == 2} == {3996}
    # pulled on from the reload's count, not from the start again
    gets = [int(m.group(2)) for m in map(DATA.match, out["heads"])
            if m and m.group(1) == str(out["pvId"])]
    assert gets[0] == 0 and max(gets) > 0, gets
    assert 0 < out["linesMid"] < 4795
    assert out["confirmedMid"] and out["pvJobMid"] == 404
    assert out["f1After"] == out["f1Mid"] == out["f1End"]
    assert out["state1"] == "confirmed" and out["clicks1"] == [1, 0, 0, 0]
    assert out["nf"] == out["marksN"] == 6
    assert re.findall(r"^\[frame (\d+)\]", out["job"], re.M) == \
        [str(n) for n in range(1, 7)]
    assert re.findall(r"^\[frame (\d+)\]", out["pvJob"], re.M) == \
        [str(n) for n in range(1, 7)]
    assert (box / "strips" / out["strip"] / "strip.preview.job").read_text() \
        == out["pvJob"]
    # nothing was scanned: no window task; the box keeps no scan data
    assert not list((box / "strips" / out["strip"]).glob("*.raw*"))


@pytest.fixture(scope="module")
def reopened(built, tmp_path_factory):
    return run_page(built, tmp_path_factory.mktemp("reopen"), "reopen")


@needs_chrome
def test_page_reopen_reads_opfs(reopened):
    """a strip opened again (from the landing, and a reload): its preview
    read from this browser's file (OPFS), its six frames; the box asked
    for none of its data again"""
    out, box, _ = reopened
    assert out["nfBefore"] == out["nf"] == out["nfReload"] == 6
    assert "another browser" not in out["said"]
    heads = out["heads"]
    after = heads[heads.index("GET /_proxy/mark HTTP/1.1"):]
    assert not [h for h in after if DATA.match(h)], after
    assert not list((box / "strips" / out["strip"]).glob("*.raw*"))


@needs_chrome
def test_page_acks_sent(reopened):
    """each record of the preview acked once written (one ack per
    turn of the page's event loop over the socket), the last ack its
    whole count"""
    out, _, _ = reopened
    rs = check_stream_once(out, "pvRecs", out["pvId"])
    acks = [h for h in out["heads"] if ACK.match(h) and
            ACK.match(h).group(1) == str(out["pvId"])]
    assert len(acks) > 1


def no_pace(px, head):
    """the preview's data as fast as the page takes it"""
    return [("recs", {"pace": 0})] if is_preview(px, head) else None


@needs_chrome
def test_page_socket_keeps_the_scanner_going(built, tmp_path):
    """the preview's records over the data socket, each acked once
    written: the scanner hardly waits for the page (the stall log: no
    wait of 250 ms or more; the HTTPS acks gave 132 of 100-400 ms on
    the box)"""
    out, box, _ = run_page(built, tmp_path, "reopen", no_pace)
    check_stream_once(out, "pvRecs", out["pvId"])
    log = (box / "ftwebd.out").read_text(errors="replace")
    m = re.search(r"read 4795 x \d+ B\n(?:.*\n)*?data: scanner waited for "
                  r"the page (\d+)x, (\d+) ms in all, longest (\d+) ms", log)
    assert m, log[-2000:]
    assert int(m.group(3)) < 250, m.group(0)


@needs_chrome
def test_page_missing_opfs_said(built, tmp_path):
    """the strip's data gone from this browser (another browser scanned
    it, or storage cleared): said, nothing read back from the box (it
    keeps none), no file left behind"""
    out, box, _ = run_page(built, tmp_path, "missing")
    assert out["cleared"]
    assert out["said"] == "preview: scan data is on another browser: " \
        "rescan", out["said"]
    assert out["err"] and out["nf"] == 0
    assert out["opfs"] == []
    assert not list((box / "strips" / out["strip"]).glob("*.raw*"))


@needs_chrome
def test_page_batch_queue(built, tmp_path):
    """one task per window: a sweep held waiting and stopped (its frame
    to retry); with a saved focus, windows carry it; frames confirmed
    while another task holds the queue's head queue up, each its own
    window; unconfirm drops a queued window and sends its other frames
    again (re-planned, another name); a reload rebuilds the queue from
    the box; Clear drops the queued ones (to retry); the rest lands"""
    out, box, dl = run_page(built, tmp_path, "batch")
    s = out["strip"]
    # Stop on the waiting sweep: stopped, frame 1 to retry
    assert out["stopOn"] == [False, "scanning"]
    assert out["stopped"] == [["stopped", "deleted"]]
    q = out["queued"]
    assert [t[2] for t in q if t[1] == "queued"] == [[1], [2], [4, 5]]
    assert out["bodyQueued"]["focus"] == {"offset": -300}
    assert out["bodyQueued"]["then"] == "wait"
    assert out["badges"] == ["queued"] * 4
    assert out["labelsQueued"] == ["1 queued", "2 queued", "3 pending",
                                   "4 queued", "5 queued",
                                   "6 pending"]
    # 5 out: {4, 5} dropped, {4} again under another name
    after = [t for t in out["afterOut"] if t[1] == "queued"]
    assert [t[2] for t in after] == [[1], [2], [4]]
    assert after[2][3] != q[-1][3] and after[2][3].startswith("w04_h")
    assert out["badge5"] == "pending"
    # the reload: the same queued tasks, rebuilt from the box's snapshot
    assert out["before"] == out["after"] == after
    assert out["badgesAfter"] == ["queued", "queued", "queued", "pending"]
    assert out["bat"] == "Scanning · 3 frames left"
    # Clear: queued tasks dropped, their frames to retry
    assert out["cleared"] == ["retry", "retry", "retry"]
    assert out["labelsCleared"] == ["1 retry", "2 retry", "3 pending",
                                    "4 retry", "5 pending",
                                    "6 pending"]
    # 2 confirmed again lands once the head is free
    assert out["landed"] == [2]
    # the landed window's data in this browser (OPFS), none for the
    # stopped sweep's window; none on the box
    files = set(out["opfs"])
    assert any(re.fullmatch(r"w02_h[0-9a-f]{8}@\d+\.rec", f) for f in files)
    assert not any(re.fullmatch(r"w01_h[0-9a-f]{8}@\d+\.rec", f) and
                   f in out["opfsWhole"] for f in files)
    assert not list((box / "strips" / s).glob("*.raw*"))
    # the ledger: the stopped sweep, the cleared ones, the landed window
    led = out["ledger"]
    assert re.search(r"name=w01_h\S+ .* result=stopped reason=\"deleted\"",
                     led)
    assert re.search(r"name=w02_h\S+ .* offset=-300 .*result=done", led)
    # A4: the job list reads the page's names: no name call per snapshot
    assert "name" not in out["ops"], out["ops"]


def lost(px, head):
    """the window's data does not come at all until the page opens the
    proxy"""
    return [("cut", 0)] if is_window(px, head) and not px.open else None


@needs_chrome
def test_page_lost_window_does_not_wedge(built, tmp_path):
    """a window whose data cannot be pulled: said, by name and how far
    it got; no rescan started for it; every retry gone, the page stops
    its task (the box keeps no data for it to land later)"""
    out, box, dl = run_page(built, tmp_path, "fail", lost)
    assert out["cut"] and all(n == 0 for _, n in out["cut"])
    assert re.match(r"w01_h[0-9a-f]{8}: data stream lost at 0 MB after 10 retries: ", out["bad"]), \
        out["bad"]
    assert out["landedFail"] == [] and out["landed"] == []
    assert not out["restarted"]
    assert out["said"].endswith(": the task is stopped"), out["said"]
    assert out["state"] == [["stopped", "deleted"]]


@needs_chrome
def test_page_preview_again(built, tmp_path):
    """Preview again after a preview that ended: the ended task, which
    still holds the name, is dropped first (DELETE frees it), then a
    second preview runs and the page streams it"""
    out, box, _ = run_page(built, tmp_path, "again")
    assert len(out["first"]) == 1
    assert "exists" not in out["said"], out["said"]
    assert out["midOpen"]
    assert [p[1:] for p in out["previews"]] == [["strip", "done"]]
    assert out["previews"][0][0] != out["first"][0]
    assert out["nf"] == 6


def not_yet(px, head):
    """the preview's first data socket dropped at its open (the box
    busy a moment): only "not yet", the page asks again from the same
    record"""
    if not is_preview(px, head):
        return None
    px.n = getattr(px, "n", 0) + 1
    return [("cut", 0)] if px.n == 1 else None


def slow_not_yet(px, head):
    """not_yet, and the preview's stream paced slower: time to switch
    Invert on and off while the preview streams"""
    r = not_yet(px, head)
    if r is None and is_preview(px, head):
        return [("delay", 1.0), ("recs", {"pace": 1.0})]
    return r


@needs_chrome
def test_page_live_bar(built, tmp_path):
    """the live bar while the preview scans: its data socket dropped once
    at its open is only "not yet": rows still fill in as the records
    come (pulled, stream.js), sized from
    the image's lines (the calibration floods' events left out), the film
    as scanned (a frame's dense half darker than its thin half); Invert
    while it streams too: the strip in so far printed through the engine
    (stripPrint, the whole strip's balance), a positive, printed again as
    rows come and at the end; off again: the bar as scanned"""
    out, box, _ = run_page(built, tmp_path, "live", slow_not_yet)
    # dropped once, and the stream asked again from record 0
    gets = [h for h in out["heads"] if DATA.match(h) and
            DATA.match(h).group(1) == str(out["pvId"])]
    assert len(gets) >= 2 and DATA.match(gets[1]).group(2) == "0", gets
    d = out["during"]
    assert d["open"] and d["n"] > 0, d
    assert d["lit"] > 0.9 * d["px"], d        # drawn, not black
    assert d["w"] == out["lines"] == 4795 and d["h"] == 666, d
    assert out["invDuring"] is False          # while it streams
    v = out["invLive"]
    assert v["open"] and v["pressed"] == "true", v
    assert v["dense"] > 1.5 * v["thin"], v   # the positive, so far
    p = out["plainLive"]
    assert p["open"] and p["dense"] < p["thin"], p
    assert out["invAfter"] is False
    e = out["plain"]
    assert e["dense"] < e["thin"], e         # the negative, as scanned
    i = out["inverted"]
    assert out["stripPrints"] >= 2            # so far, and the end
    assert i["pressed"] == "true" and i["dense"] > 1.5 * i["thin"], i
    assert out["back"]["pressed"] == "false"
    assert out["back"]["sum"] == e["sum"]
    # B2: toggling after the end reuses the end's print; a new emulsion
    # prints once
    assert out["togglePrints"] == 0, out
    assert out["emulsionPrints"] == 1, out
    # B4: every live chunk moved to the worker (detached), not copied
    feeds, detached = out["feeds"]
    assert feeds >= 1 and detached == feeds, out["feeds"]


@pytest.fixture(scope="module")
def edits(built, tmp_path_factory):
    # (out, the box's root, the screenshot dir): the half JPEG is out["halfJpeg"]
    return run_page(built, tmp_path_factory.mktemp("edits"), "edits")


@needs_chrome
def test_page_frames(built, edits):
    """the free-form edits end to end: draw, split and merge (both presets
    and the buttons), undo/redo before any scan, the cap, the own window, the
    half frame's JPEG, the reload and the dropped stack"""
    out, _, _ = edits
    assert out["draw"]["n"] == 7 and out["draw"]["type"] == "user"
    assert "under the minimum" in out["draw"]["small"]
    assert out["split"]["n"] == 8 and out["split"]["type"] == "user"
    # 7 is drawn after frame 6: strip order puts it last, and merge keeps it
    # (the lower number of 7 and 10)
    assert out["merge"] == [1, 2, 3, 4, 5, 6, 7], out["merge"]
    assert out["dvorak"] == out["merge"] and out["buttons"] == out["merge"]
    # the round trip over the merge: undo brings the split's 10 back, redo
    # the merged 7
    assert len(out["undone"]) == 8 and len(out["redone"]) == 7, out
    assert 10 in out["undone"] and 10 not in out["redone"], out
    # 51 pushes, 50 at most (the 192 KiB cap may trim further)
    assert 0 < out["cap"] <= 50, out
    assert out["capOldGone"] is True, out
    # a frame drawn inside frame 1's queued window: a task of its own
    assert out["own"]["one"] == [1], out["own"]
    assert out["own"]["frames"] == [out["own"]["num"]], out["own"]
    assert out["own"]["name2"] != out["own"]["name1"]
    # the half frame: ordinary, then its own size at the strip's ppi. The
    # JPEG's long side is the share px x the frame's own long side / 36:
    # a half frame is 24 x 18 mm, so px x 24/36 (the planned box's, not
    # the window's 32 mm across where the fake scan's detection lands)
    assert out["halfBefore"] == "pending" and out["halfState"] == "confirmed"
    w, h = jpeg_size(base64.b64decode(out["halfJpeg"]))
    block = out["halfJob"].split("[frame 6]", 1)[1].split("[frame ", 1)[0]
    along, across = map(float, re.search(
        r"^window = [\d.]+ [\d.]+ ([\d.]+) ([\d.]+)", block, re.M).groups())
    own = max(along, across)
    assert 23.5 <= own <= 25, (along, across)
    expected = round(out["scanPx"] * own / 36)
    # the cut's pixel grid moves it by under a percent
    assert abs(max(w, h) - expected) <= max(2, round(expected / 100)), \
        (w, h, expected, along, across)
    # the reload keeps the frames and the stack; a changed strip.job drops it
    assert 7 in out["reload"]["frames"] and out["reload"]["undo"] > 0
    assert out["dropped"] == "undo history dropped: strip.job changed"


@pytest.fixture(scope="module")
def speed(built, tmp_path_factory):
    tmp = tmp_path_factory.mktemp("speed")
    return run_page(built, tmp, "speed")[0]


@needs_chrome
def test_page_speed_clicks(speed):
    """A2: clicks show at once (before any display answer); the renders
    coalesce (the one in flight and the latest); the last one is a
    single +5 render; a turn is one rotate (to each engine), no
    rotation read"""
    out = speed
    assert out["clickKeys"] == "+5,0,0,0", out["clickKeys"]
    # each click to both engines (each lane holds strip.print)
    assert out["clickOps"]["clicks"] == 10, out["clickOps"]
    assert 1 <= out["clickOps"].get("display", 0) <= 2, out["clickOps"]
    assert out["clickBig"] == out["singleBig"]
    assert out["turnOps"].get("rotate") == 2, out["turnOps"]
    assert "rotation" not in out["turnOps"], out["turnOps"]
    # a click and a turn while strip.print is read: dropped, the saved
    # clicks and turn kept (on screen and in strip.print)
    assert out["pickFresh"] == ["0,2,0,0/90", True], out["pickFresh"]
    # strip.print's read refused: frames stay closed, nothing from zero
    assert out["readFail"] == [False, True], out["readFail"]
    # a click once pick has sent printGet: not overwritten by the read
    assert out["pickHeld"] == "1,2,0,0/90", out["pickHeld"]
    # resync: the click sent while printGet was in flight, the turn while
    # rotation was; both kept
    q = out["resyncSeq"]
    assert q.index(">clicks") < q.index("<printGet"), q
    assert q.index(">rotate") < q.index("<rotation"), q
    assert out["resync"] == ["2,2,0,0/180", True], out["resync"]
    # a turn during resync: its clicks' answer still applied
    assert out["split"] == "2,2,0,0/270", out["split"]
    # a read for a strip left behind writes nothing into the new one
    assert out["oldStrip"] is False


@needs_chrome
def test_page_speed_pick(speed):
    """A3: a pick reads the page's maps: one worker call at most (the
    print; none once it is cached), no name/printGet/rotation"""
    ops = speed["pickOps"]
    assert not {"name", "printGet", "rotation"} & set(ops), ops
    # frame 2's own print only (Task 9's prefetch adds neighbours' calls)
    assert ops.get("display:2", 0) + ops.get("previewPrint:2", 0) <= 1, ops


@needs_chrome
def test_page_speed_jobs(speed):
    """A4: the job list's rows survive a snapshot (updated, not rebuilt)"""
    assert speed["rowSame"] is True


@needs_chrome
def test_page_speed_strip(speed):
    """B5: picks redraw only the marks, not the strip bar"""
    assert speed["liveSets"] == 0
    assert speed["ringed"] == [4]


@needs_chrome
def test_page_speed_land(speed):
    """B6: the selected frame's window lands: its print redrawn once
    (display), no name/printGet/rotation reads, the controls left alone
    (a name being typed survives)"""
    ops = speed["land"]
    assert not {"name", "printGet", "rotation"} & set(ops), ops
    assert ops.get("display:1") == 1, ops
    assert speed["nameKept"] == "typing"


@needs_chrome
def test_page_speed_cache(speed):
    """B1: a frame seen again comes from the cache; a click prints anew
    (one display call, no neighbour prefetch), undoing it is cached (no
    display call); a landing moves the keys (eg)"""
    assert "display:2" not in speed["cacheBack"], speed["cacheBack"]
    assert speed["cacheClick"].get("display") == 1, speed["cacheClick"]
    assert speed["cacheClick"].get("display:2") == 1, speed["cacheClick"]
    assert "display" not in speed["cacheUnclick"], speed["cacheUnclick"]
    assert speed["landMovedKey"] is True


@needs_chrome
def test_page_speed_jump(speed):
    """A1: a quick call passes a queued heavy one (never the one running)"""
    assert speed["jump"] == ["<stripPrint", "<previewPrint",
                             "<stripPrint"], speed["jump"]


@needs_chrome
def test_page_speed_lanes(speed):
    """A1: the strip lane's print does not hold a click's render"""
    assert speed["laneKeys"] == "0,0,0,+1"
    seq = speed["laneSeq"]
    assert seq.index("<display") < seq.index("<stripPrint"), seq


@needs_chrome
def test_page_speed_late_print(speed):
    """A1: a print asked before the frame landed (the strip lane's, late)
    never draws over the landing's display (the frames lane's)"""
    assert speed["lateBig"] == speed["lateFresh"]


@needs_chrome
def test_page_speed_both_lanes(speed):
    """A1: a call to both lanes answers with the frames lane's (not held
    by the strip lane's stripPrint); a lane that refuses it is given the
    frames lane's strip.print again"""
    assert speed["bothFast"] == 0
    assert speed["bothRefused"] == "ok", speed["bothRefused"]
    assert speed["bothSame"] is True

@pytest.fixture(scope="module")
def two(built, tmp_path_factory):
    tmp = tmp_path_factory.mktemp("viewer")
    return run_page(built, tmp, "viewer")


@needs_chrome
def test_page_viewer_gets_no_image_data(two):
    """a second device while the first controls: a viewer; its queue
    and state shown, Take over offered; it never asks for a strip's files
    (no image data, no preview lines), and a change it tries is refused"""
    out, _, _ = two
    assert out["viewerTko"]
    assert out["viewerSt"].startswith("another device controls the scanner")
    rows = out["viewerJobs"]
    assert rows[0] == ["Task", "Frames", "State"]
    # the sweep's crops held, unread: it stays running (Sancho's ring)
    assert any(r[1] == "1, 2" and r[2] == "running" for r in rows[1:]) or \
        any(r[1] == "1" and r[2] == "running" for r in rows[1:])
    urls = out["viewerUrls"]
    assert "POST /api/session" in urls and "GET /api/tasks" in urls
    assert not [u for u in urls if "/api/strips/" in u or "focus.txt" in u
                or "dmax.txt" in u
                or "/data" in u or "/ack" in u]
    assert out["viewerScan"] == "no token: claim the session first"


@needs_chrome
def test_page_take_over(two):
    """Take over (confirmed): the job of the first device ends (its
    held sweep stopped, "job ended"), the first device watches from
    then on"""
    out, _, _ = two
    assert out["aTko"] and out["aSt"] == ("another device took over the "
                                          "scanner: this page only watches")
    assert [x for x in out["aTasks"] if x[1] != "done"] == \
        [[out["aTasks"][-1][0], "stopped", "job ended"]]


@needs_chrome
def test_page_restart_from_failed(two):
    """the ended job's task (strip.resume) offered on the new controller;
    Restart sends it again as it was, deletes the file; its sweep is
    answered there and the window lands"""
    out, box, _ = two
    assert out["resumeText"] == "Restart from failed (1)"
    body = json.loads(out["resume"])
    assert body["kind"] == "share" and body["focus"]["sweep"]
    assert out["resumeAfter"] == 404
    t = [x for x in out["bTasks"] if x[3] == body["name"]]
    assert t and t[-1][1] == "done"
    assert not (box / "strips" / out["strip"] / "strip.resume").exists()
    assert re.search(r"name=%s .* result=done" % re.escape(body["name"]),
                     out["ledger"])


def check_end_to_end(tmp_path, out, box):
    s = out["strip"]
    strip = box / "strips" / s
    # the landing page: the engine's numbers, Dmax measured (one decimal;
    # #N/A where it has none: this box has no dmax.txt yet)
    want = ["%dppi · %.1f MPDmax%s" % (
        r["ppi"], r["mp"],
        ": #N/A" if r["dmax"] is None else " %.1f" % r["dmax"])
        for r in native_resolutions()]
    assert out["res"] == want
    assert out["res"][2] == "2450ppi · 8.0 MPDmax: #N/A"
    # the fake scanner's dark lines have no noise: nothing measured, so
    # nothing kept (a real burst is test_ftweb's)
    assert not (box / "dmax.txt").exists()
    assert out["holder"].startswith("Filmchrome 24x36x6")
    assert out["recent"] == "coming soon"
    assert re.fullmatch(r"[0-9a-f]{32}", out["token"])
    assert re.match(r"type = quick\nppi = 1220\nholder = 24x217\n"
                    r"emulsion = generic-neg\ncreated = ", out["scanFile"])
    # the streamed preview: frame 1 shown and confirmed while it came, the
    # same frame (locked) at its end; strip.preview.job the page's PUT of
    # the stream's frames
    assert out["mid"]["open"] and out["mid"]["frames"] < 6
    assert out["confirmedMid"]
    assert out["f1End"] == out["f1Mid"] and out["state1"] == "confirmed"
    # no thumbnail row: each frame's number and state drawn on its box on
    # the strip bar, as the page holds its state
    assert out["noThumbs"]
    assert out["statesEnd"] == ["confirmed", "confirmed", "pending",
                                "pending", "pending", "pending"]
    assert out["labelsEnd"] == ["1 confirmed", "2 confirmed", "3 pending",
                                "4 pending", "5 pending", "6 pending"]
    assert re.findall(r"^\[frame (\d+)\]", out["previewJob"], re.M) == \
        [str(n) for n in range(1, 7)]
    assert (strip / "strip.preview.job").read_text() == out["previewJob"]
    # the review: keys (qwerty, then dvorak), a name, decisions kept
    assert out["print"] == ("emulsion = generic-neg\n\n[frame 1]\n"
                            "cmyd = 2 -1 0 0\nrotate = 90\n\n[frame 2]\n"
                            "name = dog\ncmyd = 0 0 0 1\nrotate = 90\n")
    assert out["review"] == ("1 confirmed\n2 confirmed\n3 confirmed\n"
                             "4 skipped\n5 confirmed\n6 confirmed\n")
    # the half frame is an ordinary frame: pending, then confirmed
    assert out["halfBefore"] == "pending"
    assert out["halfState"] == "confirmed"
    # the crop: frame 3's window shorter, the rest as detected
    w0 = re.findall(r"window = (\S+) (\S+) (\S+)", out["before"])
    w1 = re.findall(r"window = (\S+) (\S+) (\S+)", out["after"])
    assert w1[:2] == w0[:2] and w1[3:] == w0[3:]
    assert float(w1[2][2]) < float(w0[2][2]) - 1
    # the scan started by itself, one task per window: {1, 2, 3} and {5, 6}
    # (skipped out; the half frame is in), each as ftwebd takes it
    t1, t2 = out["tasks"][:2]
    assert [t1["body"]["frames"], t2["body"]["frames"]] == [[1, 2, 3], [5, 6]]
    for t in (t1, t2):
        b = t["body"]
        assert list(b) == ["strip", "kind", "name", "window", "focus",
                           "frames", "then"]
        assert (b["strip"], b["kind"], b["name"], b["then"]) == \
            (s, "share", t["name"], "wait")
        assert all(isinstance(v, int) for v in b["window"].values())
        assert re.fullmatch(r"w\d\d(\.\d\d)*_h[0-9a-f]{8}", t["name"])
    # every frame is priced at the strip's ppi: both windows share it
    assert t1["body"]["window"]["ppi"] == t2["body"]["window"]["ppi"] > 1220
    # both windows landed: every confirmed frame done (the half frame too)
    assert sorted(out["landed1"]) == [1, 2, 3, 5, 6]
    assert out["states"] == ["done", "done", "done", "skipped", "done",
                             "done"]
    assert out["labelsLanded"] == ["1 done", "2 done", "3 done",
                                   "4 skipped", "5 done", "6 done"]
    seen = "\n".join(out["seen"])
    assert re.search(r"frames 1, 2, 3 · focusing · crop 2 at -\d+", seen), seen
    # the depth of field: the window's peak shaded +-DOF95/2 (the frame's
    # dof at its planned ppi and bin) and said
    w = t1["body"]["window"]
    m = re.search(r"frames 1, 2, 3 · focus \+?(-?\d+) \(measured\) · DOF ±(\d+)"
                  r" steps \|band (\d+)", seen)
    assert m and m.group(2) == m.group(3)
    assert abs(int(m.group(2)) - dof95(w["ppi"] * w["bin"], w["bin"]) / 2) \
        < 2
    assert out["plot"]
    # each frame's JPEG written while its window scanned (decision 17),
    # three frames of one window at once
    assert out["live"]["err"] is False, out["live"]["said"]
    # (frame 2 under its name, dog)
    assert out["live"]["files"] == sorted(
        ("dog" if n == 2 else "%s_frame%02d" % (s, n)) + ".jpg" + x
        for n in (1, 2, 3, 5, 6) for x in ("", ".txt")), out["live"]
    # a crop on a scanned frame asked; R rescanned it in a window of its
    # own (another name), carrying the saved focus
    assert out["question"] == ("Frame 1 is already scanned. A new crop "
                               "needs a rescan.")
    r = out["rescanTask"]
    assert r["frames"] == [1] and r["name"] not in (t1["name"], t2["name"])
    assert "offset" in r["focus"]
    assert 1 in out["landed"]
    # the rescan's data in this browser (OPFS), the box keeps none
    assert any(f.startswith(r["name"] + "@") for f in out["opfs"])
    assert not list(strip.glob("*.raw*"))
    # the keymap overlay lists the dvorak keys
    assert "'" in out["keymapText"] and "turn right" in out["keymapText"]
    # the write (after the first run) is the CLI's print of it:
    # ftdev cut on the window with the share keys the page appended (the
    # box writes the scan's own keys only)
    # (the window's data as the page kept it: its OPFS file, every record
    # once, acked; its window part as the old files)
    check_stream_once(out, "win1", t1["id"])
    ps, end = parts_of(opfs_bytes(out, "win1"))
    assert end and 0 in ps
    w0 = ps[0]
    assert w0["lines"] == int(re.search(r"(?m)^lines=(\d+)", w0["head"])
                              .group(1))
    cli = tmp_path / "cli"
    cli.mkdir()
    (cli / "strip_win01.raw").write_bytes(w0["raw"])
    (cli / "strip_win01.raw.cal").write_bytes(w0["cal"])
    if w0["faul"] is not None:
        (cli / "strip_win01.raw.faul").write_bytes(w0["faul"])
    (cli / "strip_win01.raw.txt").write_text(w0["head"] + t1["keys"])
    subprocess.run([str(FTDEV), "cut", str(cli / "strip_win01.raw")],
                   check=True, capture_output=True)
    shutil.copy(strip / "strip.job", cli / "strip.job")
    r = subprocess.run([str(FTDEV), "print", str(cli / "strip_frame01.dng"),
                        "--roll", str(strip / "strip.print"), "--job",
                        str(cli / "strip.job")], capture_output=True,
                       text=True)
    assert r.returncode == 0, r.stderr
    assert base64.b64decode(out["jpeg1"]) == \
        (cli / "strip_frame01.jpg").read_bytes()
    assert out["txt1"] == (cli / "strip_frame01.jpg.txt").read_text()
    assert "\ncmyd=2 -1 0 0\n" in out["txt1"]
    assert "\nrotate=90\n" in out["txt1"]


@needs_chrome
def test_page_no_holder_blocks_planning(built, tmp_path):
    """no holder id picked: SCAN refused, no strip made (spec: planning
    is blocked)"""
    out, box, _ = run_page(built, tmp_path, "noholder")
    assert out["said"] == ("pick the holder id (the focus map needs it: "
                           "planning is blocked)")
    assert out["before"] == out["after"] == 0
    assert out["hash"] == ""


def crop_amps(table):
    """the proxy passes focus crop k with amplitude table[k]"""
    def rule(px, head):
        return [("recs", {"amp": table})] if DATA.match(head) else None
    return rule


@needs_chrome
def test_page_check_in_spec(built, tmp_path):
    """spec 2026-11-16 rule 2: the peek switch on, the strip's first
    window's holder + bucket has an offset (0): a 3-crop check around it;
    the peak in the middle: in spec: its peak the offset, conf + 1 (3 ->
    4), the window scanned there, no further crops"""
    out, box, _ = run_page(built, tmp_path, "mapok",
                           rule=crop_amps({1: 100, 2: 300, 3: 100}))
    seed, s = out["seed"], out["seed"]["step"]
    assert out["body"]["focus"]["sweep"] == [-s, 0, s]
    assert re.search(r"^24x217-a %d offset 0 4 \d{8}$" % seed["bucket"],
                     out["map"], re.M), out["map"]
    assert 3 in out["crops"] and 4 not in out["crops"]
    assert re.search(r" offset=0 .*result=done",
                     ledger_line(out["ledger"], out["body"]["name"]))
    assert "checked = 1\n" in out["focusFile"]
    assert "\nsource = check\n" in out["focusFile"]


@needs_chrome
def test_page_check_out_of_spec_sweeps(built, tmp_path):
    """the check's crops rise to its end: out of spec, the page asks;
    "Sweep and update": the 5-crop sweep's offsets not yet scanned (-2
    and +2 steps), then one follow-up past the end (+3, +4 steps: 7
    crops, 8 at most); the peak (crop 6, +3 steps) overwrites the offset
    with conf 1 and the window scans there"""
    out, box, _ = run_page(built, tmp_path, "mapsweep")
    seed, s = out["seed"], out["seed"]["step"]
    assert out["asked"].startswith(
        "frame 1: the focus check is out of spec (peak at an end crop "
        "(+%d))." % s)
    # 30 s from the wait, 3 s kept for the answer's way back
    assert 20 <= countdown(out) <= 27
    assert out["more"] == [-2 * s, 2 * s, 3 * s, 4 * s]
    assert re.search(r"^24x217-a %d offset %d 1 \d{8}$" %
                     (seed["bucket"], 3 * s), out["map"], re.M), out["map"]
    assert re.search(r" offset=%d .*result=done" % (3 * s),
                     ledger_line(out["ledger"], out["body"]["name"]))


def countdown(out):
    """the out-of-spec dialog's seconds left when it opened"""
    return int(re.search(r" Choose within (\d+) s\.$", out["asked"]).group(1))


@needs_chrome
def test_page_check_countdown_counts_from_the_wait(built, tmp_path):
    """Sancho's 30 s answer timer runs from when the task began to wait,
    before the page fetched and scored its crops: the last crop's (3)
    END 8 s late (its records already in Sancho's ring, the task waits;
    an earlier crop late would hold the box too) leaves the dialog at
    most 30 - 8 - 3 = 19 s"""
    def rule(px, head):
        return [("recs", {"late_end": {3: 8}})] if DATA.match(head) \
            else None
    out, box, _ = run_page(built, tmp_path, "mapsweep", rule=rule)
    assert 10 <= countdown(out) <= 19
    assert out["checked"] == 1


@needs_chrome
def test_page_check_sweep_off_grid_cell(built, tmp_path):
    """the offset at 2 steps (the check's crops clamped into the reach,
    or not): "Sweep and update" adds one step past each end of the
    check's crops, 5 crops on one grid; their peak inside: the offset
    overwritten (conf 1), the window scanned there, no calibration
    warning"""
    out, box, _ = run_page(built, tmp_path, "mapsweep2",
                           rule=crop_amps({1: 300, 2: 200, 3: 100, 4: 250,
                                           5: 50}))
    seed, s = out["seed"], out["seed"]["step"]
    sw = out["body"]["focus"]["sweep"]
    assert seed["cell"] == 2 * s and seed["cell"] in sw
    assert out["more"] == [sw[0] - s, sw[-1] + s]
    m = re.search(r"^24x217-a %d offset (-?\d+) 1 \d{8}$" % seed["bucket"],
                  out["map"], re.M)
    assert m, out["map"]
    assert re.search(r" offset=%s .*result=done" % m.group(1),
                     ledger_line(out["ledger"], out["body"]["name"]))
    assert "calibration" not in out["fmw"]
    assert out["checked"] == 1


@needs_chrome
def test_page_check_sweep_cell_off_the_zero_grid(built, tmp_path):
    """the offset at -350, off any 0-centred grid: the check's crops
    -350 +- s, the sweep's -350 +- 2s, then one follow-up past the end
    (-350 + 3s, + 4s: 7 crops); the peak (-350 + 3s) is the offset, conf
    1"""
    out, box, _ = run_page(built, tmp_path, "mapsweepn")
    seed, s = out["seed"], out["seed"]["step"]
    assert out["body"]["focus"]["sweep"] == [-350 - s, -350, -350 + s]
    assert out["more"] == [-350 - 2 * s, -350 + 2 * s, -350 + 3 * s,
                           -350 + 4 * s]
    assert re.search(r"^24x217-a %d offset %d 1 \d{8}$" %
                     (seed["bucket"], -350 + 3 * s), out["map"], re.M), \
        out["map"]
    assert re.search(r" offset=%d .*result=done" % (-350 + 3 * s),
                     ledger_line(out["ledger"], out["body"]["name"]))
    assert "calibration" not in out["fmw"]


@needs_chrome
def test_page_check_failed_sweep_leaves_strip_unchecked(built, tmp_path):
    """"Sweep and update" whose sweep and follow-up keep rising: no peak,
    not scanned; the strip stays unchecked (its next plan checks again),
    the offset untouched"""
    out, box, _ = run_page(built, tmp_path, "mapedge",
                           rule=crop_amps({1: 100, 2: 200, 3: 300, 4: 50,
                                           5: 400, 6: 500, 7: 600}))
    seed = out["seed"]
    assert out["checked"] == 0
    assert "checked = 1" not in str(out["focusFile"])
    assert re.search(r"^24x217-a %d offset 0 3 20261101$" % seed["bucket"],
                     out["map"], re.M)


@needs_chrome
def test_page_check_out_of_spec_scan_anyway(built, tmp_path):
    """"Scan anyway": the window scans at the stored offset; the offset
    is as it was (no offset PUT but the seed: at most the live edge
    check's history line besides); no more crops"""
    out, box, _ = run_page(built, tmp_path, "mapanyway")
    seed = out["seed"]
    assert re.search(r"^24x217-a %d offset 0 3 20261101$" % seed["bucket"],
                     out["map"], re.M)
    assert len([h for h in out["heads"]
                if h.startswith("PUT /api/focusmap ")]) <= 2
    assert 3 in out["crops"] and 4 not in out["crops"]
    assert out["more"] == []
    assert out["checked"] == 1
    assert re.search(r" offset=0 .*result=done",
                     ledger_line(out["ledger"], out["body"]["name"]))


@needs_chrome
def test_page_peek_off_takes_no_crops(built, tmp_path):
    """decided 2026-11-16: the peek switch off, the holder never
    measured: frame 1's window scans at the built-in curve (offset 0),
    no focus crops, no offset stored"""
    out, box, _ = run_page(built, tmp_path, "peekoff")
    assert out["body"]["focus"] == {"offset": 0}
    assert out["crops"] == []
    assert not re.search(r"(?m)^24x217-a \d+ offset ", out["map"] or "")
    line = ledger_line(out["ledger"], out["body"]["name"])
    assert re.search(r" offset=0 .*result=done", line) and "sweep=" not in line
    assert "\nsource = offset\n" in out["focusFile"]


@needs_chrome
def test_page_check_around_the_nearest_bucket(built, tmp_path):
    """the peek on, the window's bucket never measured, the bucket 50
    above it is (offset 0): a 3-crop check around that offset; in spec:
    its peak stored at the window's own bucket, conf 1"""
    out, box, _ = run_page(built, tmp_path, "mapnear",
                           rule=crop_amps({1: 100, 2: 300, 3: 100}))
    seed, s = out["seed"], out["seed"]["step"]
    assert out["body"]["focus"]["sweep"] == [-s, 0, s]
    assert re.search(r"^24x217-a %d offset 0 1 \d{8}$" % seed["bucket"],
                     out["map"], re.M), out["map"]
    assert re.search(r"^24x217-a %d offset 0 3 20261101$" %
                     (seed["bucket"] + 50), out["map"], re.M), out["map"]
    assert 3 in out["crops"] and 4 not in out["crops"]
    assert "\nsource = check\n" in out["focusFile"]


@needs_chrome
def test_page_output_rows(built, tmp_path):
    """one row per mode, no default: SCAN follows the shown row, a
    cancel changes nothing, a re-pick wins, a new tab starts empty, a
    viewer sees the note; a resume=none connection cannot take the live
    JPEG (SCAN off, said); without the folder API (iOS, Firefox) the row
    is connections only and there is no share sheet (spec 9, 10, 17)"""
    dav = Dav("none", auth=("u", "p"))
    try:
        out, _, _ = run_page(built, tmp_path, "outrows", dav_url=dav.url)
    finally:
        dav.close()
    assert out["rows"]["scan"] is True
    assert out["rows"]["quick"] == "no folder chosen"
    assert out["cancel"] == {"say": "output folder: cancelled", "off": True, "q": None}
    assert out["chosen"] == {"say": "folder: out", "picked": 1}
    assert out["repick"] == {"say": "folder: out2", "picked": 2}
    assert out["archive"]["quickHidden"] is True and out["archive"]["archHidden"] is False
    assert out["archive"]["off"] is True and out["archive"]["q"] == "folder"
    assert "no connections" in out["archive"]["say"]
    assert out["back"] == {"say": "folder: out2", "off": False}
    assert out["reset"]["q"] is None and out["reset"]["a"] is None
    assert out["reset"]["off"] is True and out["reset"]["viewer"] is True
    # resume=none: tested, chosen, and SCAN still off with the reason
    assert out["none"]["resume"] == "none"
    assert out["none"]["off"] is True and out["none"]["ready"] is False
    assert "this connection can't take partial uploads; choose another" in \
        out["none"]["say"], out["none"]["say"]
    # no folder API: connections only, SCAN off until one is chosen; the
    # share sheet is gone from the page
    nd = out["noDir"]
    assert nd["say"].startswith("choose a connection"), nd["say"]
    assert nd["off"] is True and nd["btn"] is True and nd["q"] == ""
    assert nd["options"] == ["choose a connection…", "One"]
    assert not any("share" in o.lower() for o in nd["options"])
    assert nd["sheet"] == "undefined/undefined"


@needs_chrome
def test_page_connections_panel(built, tmp_path):
    """Setup's connection list against webdav_fake.py via /api/connections:
    create (id from the name, write-only password), Test, edit keeps the
    id, Clear, the Output select, 409s, a reload keeps the list visible
    (the 2026-11-15 bug), a viewer sees the note, delete empties it."""
    dav = Dav("content-range", auth=("u", "Pw-7f3k9q"))
    try:
        out, box, _ = run_page(built, tmp_path, "conns", dav_url=dav.url)
    finally:
        dav.close()
    # no connections: the empty note is shown and the form is usable
    assert out["empty"] is False and "No connections" in out["emptyText"]
    # v4 inputs: 4px borders from the stylesheet, no inline style=
    assert out["inputs"] == [["4px", False]] * 4, out["inputs"]
    assert out["bad"] == \
        "url: http(s)://host[:port]/path, printable, no spaces"
    assert "conn=home-nas\n" in out["saved"]["get"]
    assert "password=set\n" in out["saved"]["get"]
    assert "resume=untested\n" in out["saved"]["get"]
    assert out["tested"].startswith("tested: content-range"), out["tested"]
    assert "resume=content-range\n" in out["testedGet"]
    assert "password=set\n" in out["testedGet"]
    # the password field is blank after Save and Test; the password is in
    # no localStorage value, DOM text or markup, or status line
    for leak in (out["leakSave"], out["leakTest"]):
        assert leak == {"pass": "", "ls": False, "dom": False,
                        "say": False}, leak
    assert "conn=home-nas\n" in out["edited"]
    assert "name=Home NAS 2\n" in out["edited"]
    assert "password=set\n" in out["edited"]
    assert "password=unset\n" in out["cleared"]
    assert ["home-nas", "Home NAS 2"] in out["select"]
    assert out["oa"] == "home-nas"
    assert out["busySave"] == "busy: a job is in progress"
    assert out["busyTest"] == "busy: a job is in progress"
    assert out["busyDelete"] == "busy: a job is in progress"
    # the regression: after a reload the list still shows the connection
    assert out["reload"]["name"] == "Home NAS 2"
    assert out["reload"]["emptyHidden"] is True
    assert out["reload"]["stateHidden"] is True
    # a second tab (a viewer) is the note, not an empty form
    assert out["viewer"]["note"].startswith("Not the controller")
    assert out["viewer"]["listHidden"] is True
    assert out["viewer"]["formHidden"] is True
    assert out["deleted"] is True
    assert out["oaCleared"] is True
    assert out["archScanOff"] is True
    # the store on Sancho: 0600, and the password is not in the file
    store = box / "connections.txt"
    if store.exists():
        assert store.stat().st_mode & 0o777 == 0o600
        assert "Pw-7f3k9q" not in store.read_text()


def make_cert(tmp_path, san, name="cert"):
    """a self-signed cert/key pair for san ("IP:127.0.0.1", ...); the same
    helper as tests/test_archive.py:169-179"""
    if shutil.which("openssl") is None:
        pytest.skip("no openssl to make a certificate")
    cert, key = tmp_path / (name + ".pem"), tmp_path / (name + ".key")
    subprocess.run(["openssl", "req", "-x509", "-newkey", "rsa:2048",
                    "-nodes", "-days", "1", "-subj", "/CN=sancho-test",
                    "-addext", "subjectAltName=" + san,
                    "-keyout", str(key), "-out", str(cert)],
                   check=True, capture_output=True)
    return cert, key


@needs_chrome
def test_page_output_cloud_over_https(built, tmp_path):
    """https with the cert in --ca-file: the probe's dialect is stored and
    the panel notes the pinned CA (output spec 4)."""
    cert, key = make_cert(tmp_path, "IP:127.0.0.1")
    dav = Dav("content-range", cert=(str(cert), str(key)))
    d = tmp_path / "ok"
    d.mkdir()
    try:
        out, _, _ = run_page(built, d, "outtls",
                             args=("--ca-file", cert), dav_url=dav.url)
    finally:
        dav.close()
    assert out["said"].startswith("tested: content-range"), out["said"]
    assert "pinned CA" in out["note"], out["note"]


@needs_chrome
def test_page_target_tls_failure_is_said(built, tmp_path):
    """a self-signed cert that --ca-file does not hold: the panel says the
    probe's TLS reason and names the pinned CA."""
    cert, key = make_cert(tmp_path, "IP:127.0.0.1")
    dav = Dav("content-range", cert=(str(cert), str(key)))
    d = tmp_path / "bad"
    d.mkdir()
    try:
        out, _, _ = run_page(built, d, "outtls", dav_url=dav.url)
    finally:
        dav.close()
    assert out["said"].startswith("target: TLS: "), out["said"]
    assert "--ca-file" in out["said"]


def late_window_end(px, head):
    """a window's last line and END held back: its frames' JPEGs close
    while its data is still coming"""
    return [("recs", {"late_end": {0: 8}})] if is_window(px, head) else None


def check_live_jpeg(jpg):
    """a whole baseline JPEG with its EXIF Orientation (decision 17:
    rows in scan order, the turn in the tag)"""
    assert jpg[:2] == b"\xff\xd8" and jpg[-2:] == b"\xff\xd9"
    assert exif_orientation(jpg) in (2, 4, 5, 7)
    w, h = jpeg_size(jpg)
    assert w > 100 and h > 100


@needs_chrome
def test_page_folder_writer(built, tmp_path):
    """share output: the quick scan's JPEG written into the picked folder
    while the window scans (decision 17: there before the window's data
    ended, in several writes, a valid JPEG with EXIF Orientation, its
    .jpg.txt beside it); the review's Write then writes _2 (the full
    pipeline); no directory API is the clear error (no share sheet); in
    a fresh folder a collision gets _2, a denial and a write error write
    nothing. No download anywhere."""
    out, box, dl = run_page(built, tmp_path, "folder", rule=late_window_end)
    base = out["strip"] + "_frame01"
    # 0. the live pair
    lv = out["live"]
    assert lv["said"] == "wrote %s.jpg to out" % base, lv["said"]
    assert set(lv["files"]) == {base + ".jpg", base + ".jpg.txt"}
    assert lv["closed"][base + ".jpg"] is True, lv["closed"]
    assert lv["calls"][base + ".jpg"] > 2, lv["calls"]
    assert lv["aborts"] == 0
    live = base64.b64decode(out["liveJpeg"])
    check_live_jpeg(live)
    assert len(live) == lv["files"][base + ".jpg"]["size"]
    assert "cmyd=" in lv["files"][base + ".jpg.txt"]["text"]
    # the Write after it: _2, the full pipeline (another JPEG)
    assert out["after"]["said"] == \
        "wrote %s_2.jpg and %s_2.jpg.txt to the output folder" % (base, base)
    assert set(out["after"]["files"]) == set(lv["files"]) | {
        base + "_2.jpg", base + "_2.jpg.txt"}
    assert base64.b64decode(out["afterJpeg"]) != live
    # 1. Firefox / iOS: no folder API -> the error, nothing written, no
    # share sheet in the page
    assert "cannot write to a folder" in out["noapi"]["said"]
    assert "Firefox" in out["noapi"]["said"]
    assert out["noapi"]["writes"] == 0
    assert out["noapi"]["shared"] == "undefined"
    # 3. a fresh folder: the pair there
    assert out["folder"]["picked"] == 1
    assert set(out["folder"]["files"]) == {base + ".jpg", base + ".jpg.txt"}
    assert out["folder"]["files"][base + ".jpg"]["size"] > 1000
    assert "cmyd=" in out["folder"]["files"][base + ".jpg.txt"]["text"]
    # 4. a second write: the remembered folder (no picker); its "prompt"
    # asks requestPermission again; _2 for both, the first pair kept
    assert out["second"]["picked"] == 1
    assert out["second"]["queried"] >= 2
    assert out["second"]["requested"] == out["folder"]["requested"] + 1
    assert set(out["second"]["files"]) == {base + ".jpg", base + ".jpg.txt",
                                           base + "_2.jpg",
                                           base + "_2.jpg.txt"}
    assert out["second"]["files"][base + ".jpg"] == \
        out["folder"]["files"][base + ".jpg"]
    # 5/6. neither error writes or shares
    assert out["denied"]["said"] == "output folder: permission denied"
    assert out["denied"]["files"] == out["second"]["files"]
    # the denial was the stored handle's: no picker, one more ask
    assert out["denied"]["picked"] == 1
    assert out["denied"]["requested"] == out["second"]["requested"] + 1
    # 6. a failed write: aborted, and the 0-byte entry it created removed
    assert out["writebad"]["said"].startswith("output folder: ")
    assert "disk full" in out["writebad"]["said"]
    assert out["writebad"]["files"] == out["second"]["files"]
    assert out["writebad"]["aborts"] >= 1
    # 7. the .txt failed after the .jpg landed: the pair goes as a unit
    assert "txt refused" in out["txtbad"]["said"]
    assert out["txtbad"]["files"] == out["second"]["files"]
    # 8. two quick taps: one pair written (two writes), nothing raced
    assert out["double"]["writes"] == 2, out["double"]
    assert set(out["double"]["files"]) == set(out["second"]["files"]) | {
        base + "_3.jpg", base + "_3.jpg.txt"}
    assert out["double"]["dl"] is False
    # no `<a download>` anywhere: the download directory stays empty
    assert list(dl.iterdir()) == []


@needs_chrome
def test_page_quick_to_connection(built, tmp_path):
    """quick scan to a connection (decisions 16, 17): frame 1's JPEG
    relayed through POST /api/connections/{id}/upload to webdav_fake.py
    while its window scans (segments during the scan, size= on the last
    only), a valid JPEG with EXIF Orientation and its .jpg.txt; the
    review's Write then writes _2 in segments, byte for byte, a 502
    retried on the same offset; a second write gets _3; a retry's Cancel
    ends it with nothing more written."""
    dav = Dav("content-range", auth=("u", "p"))
    try:
        out, _, dl = run_page(built, tmp_path, "quickconn",
                              rule=late_window_end, dav_url=dav.url)
        files = {k: bytes(v) for k, v in dav.files.items()}
    finally:
        dav.close()
    base = out["strip"] + "_frame01"
    assert out["say"].startswith("connection: Home · "), out["say"]
    # the live JPEG: its segments sent while the window's data came
    assert out["live"]["said"] == "wrote %s.jpg to Home" % base
    up = [u for u in out["live"]["up"] if "name=%s.jpg&" % base in u[0]
          or "name=%s.jpg&" % base.replace(" ", "%20") in u[0]]
    assert len(up) > 2, out["live"]["up"][:4]
    assert sum(1 for u in up if u[1]) > 1, up
    assert all("size=" not in u[0] for u in up[:-1]), up
    assert "size=" in up[-1][0] and "offset=0" in up[0][0]
    live = files["/dav/%s.jpg" % base]
    check_live_jpeg(live)
    assert b"cmyd=" in files["/dav/%s.jpg.txt" % base]
    # the Write after it
    assert out["first"]["said"] == \
        "wrote %s_2.jpg and %s_2.jpg.txt to Home" % (base, base)
    assert out["second"]["said"] == \
        "wrote %s_3.jpg and %s_3.jpg.txt to Home" % (base, base)
    want = {"/dav/%s%s" % (base, x)
            for x in (".jpg", ".jpg.txt", "_2.jpg", "_2.jpg.txt", "_3.jpg",
                      "_3.jpg.txt")}
    assert set(f for f in files if not f.endswith(".sancho-probe")) == want
    jpg = files["/dav/%s_2.jpg" % base]
    assert jpg[:2] == b"\xff\xd8" and jpg[-2:] == b"\xff\xd9"
    assert len(jpg) > 1024        # more than one segment
    assert files["/dav/%s_3.jpg" % base] == jpg
    assert jpg != live
    assert b"cmyd=" in files["/dav/%s_2.jpg.txt" % base]
    # the second request (502 once) sent again at the same offset
    up = out["first"]["up"]
    assert up[1] == up[2] and "offset=1024" in up[1], up[:3]
    assert "exact=1" in up[-1] and ".jpg.txt" in up[-1]
    assert "retry 1/1" in out["retry"], out["retry"]
    assert "upload cancelled" in out["cancel"]["said"]
    assert out["cancel"]["hidden"] is True and out["cancel"]["dl"] is False
    assert list(dl.iterdir()) == []


@needs_chrome
def test_page_quick_to_tus(built, tmp_path):
    """quick scan to a resume=tus connection (decision 18, as OpenCloud):
    the Test finds tus; frame 1's JPEG lands during the scan, created
    with its size (POST to the collection, the upload URL under /data/,
    outside the WebDAV path), PATCHed in segments that carry the upload
    URL, then its .jpg.txt"""
    dav = Dav("tus", auth=("u", "p"))
    try:
        out, _, _ = run_page(built, tmp_path, "quicktus",
                             rule=late_window_end, dav_url=dav.url)
        files = {k: bytes(v) for k, v in dav.files.items()}
        reqs = list(dav.requests)
        ups = dict(dav.uploads)
    finally:
        dav.close()
    base = out["strip"] + "_frame01"
    assert out["test"] == {"ok": True, "resume": "tus"}, out["test"]
    assert "· tus" in out["say"], out["say"]
    assert out["live"]["said"] == "wrote %s.jpg to Cloud" % base
    up = [u for u in out["live"]["up"] if "name=%s.jpg&" % base in u[0]]
    # several segments, all while the window's data still came; size= on
    # every one, the upload URL on all but the first
    assert len(up) > 2, out["live"]["up"][:4]
    assert all(u[1] for u in up), up
    assert all("size=" in u[0] for u in up), up
    assert "upload=" not in up[0][0]
    assert all("upload=http%3A%2F%2F127.0.0.1%3A" in u[0] and
               "%2Fdata%2F" in u[0] for u in up[1:]), up
    live = files["/dav/%s.jpg" % base]
    check_live_jpeg(live)
    assert b"cmyd=" in files["/dav/%s.jpg.txt" % base]
    assert [m for m, p in reqs if m == "POST"] == ["POST", "POST"]
    assert any(m == "PATCH" and p.startswith("/data/") for m, p in reqs)
    assert not any(m == "PUT" and "frame01" in p for m, p in reqs)
    assert sorted(u[0] for u in ups.values()) == \
        ["/dav/%s.jpg" % base, "/dav/%s.jpg.txt" % base]


def paced_window(px, head):
    """a window's data slow (the box's Wi-Fi): Stop lands mid-frame"""
    return [("recs", {"pace": 1.5})] if is_window(px, head) else None


@needs_chrome
def test_page_live_stop_leaves_no_file(built, tmp_path):
    """Stop while the quick scan's JPEG is being written into the folder
    (decision 17): the writable aborted, the entry removed, said"""
    out, _, dl = run_page(built, tmp_path, "livestop", rule=paced_window)
    base = out["stopped"]["base"]
    assert base + ".jpg" in out["mid"]["files"], out["mid"]
    assert "writing %s.jpg" % base in out["mid"]["said"]
    st = out["stopped"]
    assert "%s.jpg not kept" % base in st["said"], st["said"]
    assert st["files"] == {}, st["files"]
    assert st["aborts"] >= 1
    assert all(t[1] != "done" for t in st["tasks"]), st["tasks"]
    assert list(dl.iterdir()) == []


@needs_chrome
def test_page_quick_stall_bounded(built, tmp_path):
    """a connection's segment in its retry waits (decision 17): the
    window's lines coming meanwhile wait in its part, not as copies on
    the write chain (one drain, the lines behind it counted); the file
    completes after the stall, whole"""
    dav = Dav("content-range", auth=("u", "p"))
    try:
        out, _, dl = run_page(built, tmp_path, "qsstall",
                              rule=paced_window, dav_url=dav.url)
        files = {k: bytes(v) for k, v in dav.files.items()}
    finally:
        dav.close()
    base = out["strip"] + "_frame01"
    sm = out["samples"]
    assert sm, out
    assert max(x["jobs"] for x in sm) <= 2, sm
    # lines came during the stall while the feed waited
    assert sm[-1]["got"] > sm[0]["got"], (sm[0], sm[-1])
    assert max(x["got"] - x["fed"] for x in sm) > 0, sm
    assert out["said"] == "wrote %s.jpg to Home" % base, out["said"]
    check_live_jpeg(files["/dav/%s.jpg" % base])
    assert b"cmyd=" in files["/dav/%s.jpg.txt" % base]
    assert list(dl.iterdir()) == []


@needs_chrome
def test_page_live_switch_while_opening(built, tmp_path):
    """another strip opened while frame 1's live JPEG opens (its
    jpegBegin under way): no file left in the folder, and the engine's
    frame 1 opens again later (the handle let go)"""
    out, _, dl = run_page(built, tmp_path, "qsswitch", rule=paced_window)
    jpgs = [n for n in out["away"]["files"] if n.endswith(".jpg")]
    assert jpgs == [], out["away"]
    assert [n for n in out["files"] if n.endswith(".jpg")] == [], out["files"]
    assert out["probe"] == "ok", out["probe"]
    assert list(dl.iterdir()) == []


def test_page_fits_the_first_packet():
    """index.html (the landing and its CSS, loaded first) in one TCP
    initial window; its <style> within the visual design's budget"""
    page = (ROOT / "quixote" / "www" / "index.html").read_bytes()
    assert len(page) <= 13941, len(page)
    css = page[page.index(b"<style>"):page.index(b"</style>") + 8]
    assert len(css) <= 4300, len(css)


@pytest.fixture(scope="module")
def look(built, tmp_path_factory):
    return run_page(built, tmp_path_factory.mktemp("look"), "look")


def rgb(h):
    return "rgb(%d, %d, %d)" % tuple(int(h[i:i + 2], 16) for i in (1, 3, 5))


@needs_chrome
def test_page_look(look):
    """the visual design at 1280 and 390 wide: no side scroll, paper
    shell, the rail a row on a phone, tap targets >= 44 px, the large
    view on the bed, the state tag in its state's colour, the stripes
    still under reduced motion; screenshots in the download dir"""
    out, _, dl = look
    for scr in ("landing", "review"):
        for w, px in (("wide", 1280), ("phone", 390)):
            m = out[scr][w]
            assert m["sw"] <= m["iw"], (scr, w, m)
            assert m["body"] == rgb("#f1ebdd"), (scr, w, m)
            assert (dl / ("%s-%d.png" % (scr, px))).stat().st_size > 0
        p = out[scr]["phone"]
        assert p["nav"] < 100 and p["btn"] >= 44, (scr, p)
    r = out["review"]["wide"]
    assert r["bw"] == rgb("#161616"), r
    assert r["fst"] == rgb(r["sc"][r["state"]]), r
    # the hints: the active preset's keys (qwerty), plus then minus
    assert r["kbd"] == ("w,s,e,d,r,f,q,a,←,x,Enter,→,"
                        "c,v,Ctrl+Z,Ctrl+Shift+Z"), r["kbd"]
    assert out["reduced"] == "none"


@needs_chrome
def test_page_calibration_edge(built, tmp_path):
    """rule (a), spec 10: a sweep's peak still at the end of its reach
    after the follow-up: "focus calibration required at <scale>" (never
    blocking: the window is not scanned, frame 1 is to retry); nothing
    stored"""
    out, box, _ = run_page(built, tmp_path, "edge",
                           rule=crop_amps({k: 100 * k for k in range(1, 9)}))
    b = bucket(out["body"]["window"])
    assert ("focus calibration required at %d: no peak inside the sweep's "
            "reach" % b) in out["fmw"]
    assert out["map"].count("\n") == 4
    assert out["state1"] == "retry"


@needs_chrome
def test_page_in_scan_watch(full):
    """spec 7: every landed window watched by its band ratio against the
    strip's median, no extra moves; advisory and untuned: said, nothing
    done"""
    _, out, _, _ = full
    assert re.fullmatch(r"focus watch \(advisory, untuned\): 2 windows "
                        r"watched, (none soft|soft: .+)", out["fadv"]), \
        out["fadv"]


MAP_ARC = ("# focusmap 1\n"
           "24x217-a 6300 1 -300 1 20261114\n"
           "24x217-a 6300 2 -320 1 20261114\n")


def test_worker_archive_builder(built, tmp_path):
    """the archive builder (archive spec decisions 2, 3, 7; What the page
    posts): the missing 6300 blocks under the frames with their sweeps and
    the estimate; then one task per frame at the film's ppi/bin, its
    window the frame + 1 mm (clamped), the median offset of its blocks,
    names 01.., the last one home, a frame with no cell left out"""
    pv = (FIX / "preview.job").read_text()
    rep = worker(tmp_path, [
        {"op": "job", "a": [pv]},
        {"op": "planLoad", "a": [pv]},                               # 1
        {"op": "focusmapLoad", "a": [MAP_ARC]},                      # 2
        {"op": "focusmapUse", "a": ["24x217-a", 0, 1]},              # 3
        {"op": "archiveSweeps", "a": ["webtest", "bw", None]},       # 4
        {"op": "archiveSweeps", "a": ["webtest", "colour", None]},   # 5
        {"op": "archiveTasks", "a": ["webtest", "bw", "home", None]},  # 6
        {"op": "archiveTasks", "a": ["webtest", "colour", "home",
                                     [1]]},                          # 7
        {"op": "archiveSweeps", "a": ["webtest", "sepia", None]},    # 8
        {"op": "archiveTasks", "a": ["webtest", "bw", "Home", None]},  # 9
        # (an invalid id: "cloud" is a legal id, so it would post)
    ])
    assert all("r" in x for x in rep[:8]), rep
    bw, colour = rep[4]["r"], rep[5]["r"]
    assert (bw["ppi"], bw["bin"], bw["bucket"]) == (6300, 1, 6300)
    assert (colour["ppi"], colour["bin"], colour["bucket"]) == (3150, 2, 6300)
    # 10 mm blocks (gap 7): area a covers map cells 2a, 2a + 1; areas 0
    # (cell 1) and 1 (cell 2) are measured, so not swept
    areas = [s["area"] for s in bw["sweeps"]]
    assert 0 not in areas and 1 not in areas
    assert areas == sorted(set(areas))                  # once each
    assert all(s["block"] // 2 == s["area"] for s in bw["sweeps"])
    # at most one sweep per 10 mm of the 217 mm holder (5 mm: 44)
    assert 0 < len(areas) <= 22
    # frame 1 (along 4..40, across 1.6 + 24.4): area 2's band is the
    # middle of 20..30 (y 24.5), its cell block 5
    first = bw["sweeps"][0]
    assert (first["area"], first["block"], first["frame"]) == (2, 5, 1)
    s0 = first["task"]
    assert s0["kind"] == "focus" and s0["then"] == "wait"
    assert s0["name"] == "b005" and s0["frames"] == [1]
    assert s0["window"] == {"x": 1600, "y": 24500, "w": 24400, "h": 1000,
                            "ppi": 6300, "bin": 1}
    assert s0["focus"]["crop"] == {"x": 1600, "y": 24500, "w": 24400,
                                   "h": 1000}
    assert len(s0["focus"]["sweep"]) == 5
    assert first["step"] > 0
    assert s0["focus"]["sweep"] == [k * first["step"] for k in
                                    (-2, -1, 0, 1, 2)]
    # the estimate: ft_estimate_scan_seconds x 5 crops per sweep
    assert bw["sweep_s"] > len(areas) * 5 * 50
    assert colour["sweep_s"] < bw["sweep_s"]
    assert colour["scan_s"] < bw["scan_s"]
    tasks = rep[6]["r"]["tasks"]
    names = [t["task"]["name"] for t in tasks]
    assert names == sorted(names) and names[0] == "01"
    assert all(t["task"]["then"] == "wait" for t in tasks[:-1])
    assert tasks[-1]["task"]["then"] == "home"
    t1 = tasks[0]["task"]
    assert t1["kind"] == "archive" and t1["dir"] == "webtest"
    assert t1["strip"] == "webtest" and t1["frames"] == [1]
    assert t1["focus"] == {"offset": -310}              # 2 cells: their mean
    assert tasks[0]["cells"] == 2
    # frame 1 + 1 mm a side: y 3, 38 mm; across clamped to what the CCD
    # reaches at 6300 (0.801 mm on, 1 um inside): x 0.803, to 27 mm
    assert t1["window"] == {"x": 803, "y": 3000, "w": 26197, "h": 38000,
                            "ppi": 6300, "bin": 1}
    assert t1["note"] == "frame=1 tilt=0.000"
    assert t1["conn"] == "home" and "out" not in t1
    # frames without a measured block: not posted, said
    nones = rep[6]["r"]["none"]
    assert nones and {n["why"] for n in nones} == {"no focus cell under it"}
    assert 1 not in [n["frame"] for n in nones]
    t7 = rep[7]["r"]["tasks"]
    assert [t["task"]["name"] for t in t7] == ["01"]
    assert t7[0]["task"]["conn"] == "home" and "out" not in t7[0]["task"]
    assert t7[0]["task"]["then"] == "home"
    assert t7[0]["task"]["window"]["bin"] == 2
    assert t7[0]["task"]["window"]["ppi"] == 3150
    assert rep[7]["r"]["none"] == []
    assert rep[8] == {"err": "archive: film is bw or colour"}
    assert rep[9] == {"err": "archive: connection id"}
    # one measured cell under frame 1: its offset is that cell
    one = worker(tmp_path, [
        {"op": "job", "a": [pv]},
        {"op": "planLoad", "a": [pv]},
        {"op": "focusmapLoad", "a": [MAP_ARC.splitlines()[0] + "\n" +
                                     MAP_ARC.splitlines()[1] + "\n"]},
        {"op": "focusmapUse", "a": ["24x217-a", 0, 1]},
        {"op": "archiveTasks", "a": ["webtest", "bw", "home", [1]]},
        {"op": "archiveSweeps", "a": ["webtest", "bw", [1]]}])
    assert one[4]["r"]["tasks"][0]["task"]["focus"] == {"offset": -300}
    assert one[4]["r"]["tasks"][0]["cells"] == 1
    # area 0 measured by cell 1 alone: frame 1 sweeps areas 1..3
    assert [s["area"] for s in one[5]["r"]["sweeps"]] == [1, 2, 3]
    # no holder picked: refused
    none = worker(tmp_path, [
        {"op": "job", "a": [pv]},
        {"op": "planLoad", "a": [pv]},
        {"op": "archiveTasks", "a": ["webtest", "bw", "home", None]}])
    assert none[2] == {"err": "archive: no holder picked"}


def test_page_archive_landing(built, tmp_path):
    """the archive card: the film toggle instead of #res, preset by the
    emulsion, a hand pick sticks; no connection means SCAN is off, and a
    tested one turns it on; SCAN makes an archive strip"""
    dav = Dav("content-range")
    try:
        out, box, _ = run_page(built, tmp_path, "arcland", dav_url=dav.url)
    finally:
        dav.close()
    assert out["noConn"] is True
    assert out["resHidden"] is True and out["film"] is True
    assert set(out["presets"].values()) <= {"bw", "colour"}
    assert out["presets"].get("bw") == "bw"
    assert out["presets"].get("negative") == "colour"
    assert out["picked"] == "colour" and out["scanOk"] is True
    assert "type = archive\nppi = 3150\n" in out["scan"]
    assert "film = colour\nholder_id = 24x217-a\n" in out["scan"]
    assert out["resBack"] is True


@needs_chrome
def test_page_archive_end_to_end(built, tmp_path):
    """the estimate, one focus task per missing block, one archive task
    per frame (01, 02, ...) on the tested connection, the detach; the job
    runs on and ends, the map has the 6300 cells, the DNGs are on the DAV
    and none in --archive's local dir"""
    dav = Dav("content-range")
    try:
        out, box, _ = run_page(built, tmp_path, "archive",
                               env={"FTWEBD_FAKE_KEEP_LINES": "40"},
                               args=("--archive", "arc"), dav_url=dav.url)
    finally:
        dav.close()
    assert re.match(r"\d+ blocks to measure, ~\d+ min; scan ~\d+ min",
                    out["estimate"])
    kinds = [k for k, _, _ in out["tasks"]]
    assert kinds.count("focus") >= 1
    names = [n for k, n, _ in out["tasks"] if k == "archive"]
    assert names == ["%02d" % n for n in range(1, len(names) + 1)]
    assert all(s == "done" for k, _, s in out["tasks"] if k == "focus")
    assert "you can close this page" in out["status"]
    # detached (the job may be over by the time the page looks again)
    assert any(h.startswith("POST /api/session/detach ") for h in out["heads"])
    assert "the job is detached" in (box / "ftwebd.out").read_text()
    assert out["ctlAfter"] is False
    assert all(s == "done" for _, s, _ in out["end"]), out["end"]
    assert " 6300 " in out["map"]
    # the tasks carry the connection; the DNGs are the fake DAV's, not local
    assert set(out["conns"]) == {"home"}
    assert not (box / "arc").exists() or not list((box / "arc").rglob("*.dng"))
    for n in names:
        assert "/dav/%s/%s.dng" % (out["strip"], n) in dav.files, dav.files


@needs_chrome
def test_page_archive_cancel_posts_nothing(built, tmp_path):
    dav = Dav("content-range")
    try:
        out, _, _ = run_page(built, tmp_path, "arccancel", dav_url=dav.url)
    finally:
        dav.close()
    assert out["tasks"] == 0 and "nothing posted" in out["status"]


@needs_chrome
def test_page_archive_scan_posts_archive_not_share(built, tmp_path):
    """2026-11-17_d: SCAN in archive mode posts archive tasks only, also
    when the frames are confirmed in the review (the quick countdown run
    out); each carries the archive row's connection. Quick scan: share"""
    (tmp_path / "a").mkdir()
    (tmp_path / "q").mkdir()
    dav = Dav("content-range")
    try:
        out, _, _ = run_page(built, tmp_path / "a", "arcconfirm",
                             args=("--archive", "arc"), dav_url=dav.url)
    finally:
        dav.close()
    assert out["confirmed"] >= 1
    assert "share" not in out["kindsBefore"], out["kindsBefore"]
    assert "share" not in out["kinds"], out["kinds"]
    assert out["kinds"].count("archive") >= 1
    assert set(out["bodies"]) == {"home"}
    q, _, _ = run_page(built, tmp_path / "q", "quickkind")
    assert "share" in q["kinds"] and "archive" not in q["kinds"]
    assert q["body"]["kind"] == "share" and "conn" not in q["body"]


@needs_chrome
def test_page_archive_viewer_and_stop(built, tmp_path):
    """a second device during the detached job: the progress line, Take
    over asks first, Stop archive attaches and stops; the failed frames
    offered again"""
    dav = Dav("content-range")
    try:
        out, _, _ = run_page(built, tmp_path, "arcview",
                             env={"FTWEBD_FAKE_KEEP_LINES": "40",
                                  "FTWEBD_FAKE_ROW_DELAY_MS": "50"},
                             args=("--archive", "arc"), dav_url=dav.url)
    finally:
        dav.close()
    assert re.match(r"Archive \S+: frame \d+ of \d+ (scanning|queued)",
                    out["line"])
    assert out["viewer"] is True
    assert out["asked"] is True and out["stillDetached"] is True
    assert "stopped" in out["after"]
    assert out["again"] is True


@pytest.fixture(scope="module")
def races(built, tmp_path_factory):
    return run_page(built, tmp_path_factory.mktemp("races"), "races")[0]


@needs_chrome
def test_page_frames_undo_races(races):
    """edits, undos and redos fired back to back (strip.job's PUT held
    600 ms): one snapshot per edit, @state the strip.job the edit PUT, a
    double Ctrl+Z two steps, a save pending at a strip change kept to its
    strip and flushed before review() reads the stack back"""
    out = races
    up0 = out["up0"]
    # two quick adds: two entries, each its own snapshot
    assert out["adds"] == [up0 + 2, True], out
    # the save after the PUT: a reload keeps the stack
    assert out["addState"] == [True, up0 + 2], out
    # two undos: back to before both adds, both entries on the redo stack
    assert out["undo2"] == [out["s0"], "%d/2" % up0], out
    assert out["redo2"] == [out["s2"], "%d/0" % (up0 + 2)], out
    assert out["redoState"] == [True, up0 + 2], out
    # the pending save went to its own strip, not the new one
    assert out["other"] is None, out
    assert out["own"] == "%d/1" % (up0 + 1), out
    assert out["ownState"] == [True, up0 + 2], out
    # review() flushed the save: the stack read back has the last undo
    assert out["flush"][0] == "%d/2" % up0, out
    assert "dropped" not in out["flush"][1], out


@pytest.fixture(scope="module")
def edits2(built, tmp_path_factory):
    # the raw's reads paced (slow_not_yet): the preview is still open when
    # the mode starts
    return run_page(built, tmp_path_factory.mktemp("edits2"), "edits2",
                    slow_not_yet)[0]


@needs_chrome
def test_page_frames_more(edits2):
    """the edits mode's gaps: every op refused while the preview streams;
    Ctrl-Z and Ctrl-Shift-Z in both presets; a split's new frame keeps its
    C+2 through undo and redo (page, both engines, strip.print, #keys);
    the selection after an undo and a merge; Ctrl-Z, split and merge after
    a reload; a queued frame's split refused; an undo over a frame done
    since the entry refused, one over a frame done before it allowed"""
    out = edits2
    o = out["open"]
    for op in ("split", "merge", "add", "set"):
        assert o[op] == "the preview is still coming", (op, o)
    assert o["still"] is True, o
    assert out["ctrl"] == [["undo-edit", "redo-edit"]] * 2, out["ctrl"]
    made = out["made"]
    assert made == 7, out
    # the undone split's part was selected: the selection is a frame again
    assert out["undoSel"][1] is True, out["undoSel"]
    r = out["redo"]
    assert r["k"] == [2, 0, 0, 0] and r["w"] == [2, 0, 0, 0], r
    assert r["ws"] == [2, 0, 0, 0] and r["shown"] == "+2,0,0,0", r
    block = r["file"].split("[frame %d]" % made, 1)[1].split("[frame ", 1)[0]
    assert "cmyd = 2 0 0 0" in block, r["file"]
    # 7 merged into 4 (the lower number): the selection follows to 4
    assert out["mergeSel"] == 4, out
    # a gone selection: click, reset and turn sent nothing (7's C+2 kept)
    assert out["guard"] == [2, 0, 0, 0], out
    # after the reload Ctrl-Z undid the merge: 7 and its C+2 are back
    assert made in out["reloadUndo"]["n"], out["reloadUndo"]
    assert out["reloadUndo"]["k"] == [2, 0, 0, 0], out["reloadUndo"]
    e = out["reloadEdits"]
    assert e["made"] == 8 and 8 not in e["n"] and 5 in e["n"], e
    msg, count = out["queuedSplit"]
    assert "frame 1 is in the job" in msg and count == 7, out["queuedSplit"]
    assert out["doneRefused"] == \
        "frame 1 is done since: undo would change it", out
    assert out["doneAllowed"][1] is True, out["doneAllowed"]
    assert "since" not in out["doneAllowed"][0], out["doneAllowed"]
