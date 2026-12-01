# SPDX-License-Identifier: GPL-2.0-or-later
"""The web page (quixote/www) end to end in a headless Chromium against
ftwebd on its fake scanner (ftwebd_fake): the session, one task per
window, the focus sweeps the page answers, the viewer, take over and
restart from failed; each frame's DNG and JPEG written to the picked
folder while its window scans. One Chromium for the module
(page_e2e.mjs as a driver), each run in a fresh browser context; a
run serves every test whose steps fit one strip (a module fixture).
The runs the selected tests need all start with the module, JOBS at
once in the one Chromium (each its own ftwebd_fake, proxy and files);
each test waits for its run only. The
engine itself (and its wasm, byte for byte) is tests/test_ftweb.py's.
Skipped without the wasi-sdk, node >= 22 (and Chromium)."""
import base64
import hashlib
import json
import math
import os
import queue
import sys
import re
import shutil
import socket
import struct
import subprocess
import threading
import time
import urllib.request
from pathlib import Path

import pytest

from tests.conftest import ROOT, WASI_SDK, jpeg_size
from tests.test_ftweb import (FTWEB, NODE, PPIS, WIN_PPI, dng_pixels,
                               dng_tags, dof95, exif_orientation, made_scan,
                               make, render_run, same_picture)
from tests.test_ftwebd import Server

WWW = ROOT / "quixote" / "www"
FIX = ROOT / "tests" / "fixtures" / "ftwebd"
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
    return WWW / "ftweb.wasm"


def native_resolutions(dmax=None):
    """the native engine's landing-page resolutions (ftdev), on a
    measured Dmax table (a dmax.txt) when given"""
    make("-C", FTWEB)
    table = ["--dmax", str(dmax)] if dmax else []
    r = subprocess.run([str(FTWEB / "ftdev"), "--resolutions", *table,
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


def closing(data):
    """a request's bytes, its head's Connection made close"""
    head, sep, rest = data.partition(b"\r\n\r\n")
    lines = [line for line in head.split(b"\r\n")
             if not line.lower().startswith(b"connection:")]
    return b"\r\n".join(lines + [b"Connection: close"]) + sep + rest


class Proxy:
    """a TCP pipe in front of ftwebd, one request per connection (its
    rule is the request's: each goes up with Connection: close, so
    ftwebd, which keeps connections, closes after it and the browser
    opens the next), the box's slow Wi-Fi breaking. rule(proxy, head) ->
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
        u.sendall(closing(data))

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
    (crop_bytes, continued line to line), r["late"][k] s waited first;
    each crop's k onto r["seen"]; r["pace"] s
    waited a MB; emit(record bytes) passes one on. The gates (a file the
    driver removes once it has seen what it waits for; at most 60 s):
    r["gate"] holds the stream (crop 0, the preview or the window) once
    r["gate_at"] of its HEADER's lines came, r["end_gate"] its last
    line and END"""

    def __init__(self, r, emit):
        self.r, self.emit = r, emit
        self.amp, self.at, self.sent, self.mb = None, 0, 0, 0
        # end_gate: each image line held until the next record
        # shows whether it is its crop's last
        self.held = None
        # the gate: crop 0's image lines so far, and where it holds
        self.crop, self.lines, self.gate_line = 0, 0, None

    def out(self, rec):
        self.emit(rec)
        self.sent += len(rec)
        if self.r.get("pace") and self.sent >> 20 > self.mb:
            self.mb = self.sent >> 20
            time.sleep(self.r["pace"])

    def wait(self, f):
        t0 = time.time()
        while f and Path(f).exists() and time.time() - t0 < 60:
            time.sleep(0.02)

    def rec(self, t, i, body):
        r = self.r
        if t == 1:
            m = re.search(rb"(?m)^crop=(\d+)", body)
            crop = int(m.group(1)) if m else 0
            self.amp, self.at, self.crop = None, 0, crop
            n = re.search(rb"(?m)^lines=(\d+)", body)
            if crop == 0 and r.get("gate") and n:
                self.gate_line = int(int(n.group(1)) * r.get("gate_at", 0.5))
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
        elif t == 5 and r.get("end_gate"):
            m = re.match(rb"crop=(\d+)", body)
            k = int(m.group(1)) if m else 0
            if k == 0:
                self.wait(r["end_gate"])
        elif t == 4 and self.crop == 0 and self.gate_line is not None:
            self.lines += 1
            if self.lines == self.gate_line:
                self.wait(r["gate"])
        elif t == 4 and self.amp is not None:
            body = crop_bytes(len(body), self.amp, self.at)
            self.at += len(body) // 2
        rec = struct.pack("<BII", t, i, len(body)) + body
        if r.get("end_gate") and t == 4:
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
                "head": b.decode(), "cal": bytearray(), "faul": None,
                "raw": bytearray(), "lines": 0}
        elif t == 2:
            p["cal"] += b
        elif t == 3:
            p["faul"] = b
        elif t == 4:
            p["raw"] += b
            p["lines"] += 1
        elif t == 5:
            end = True
    for p in ps.values():
        p["cal"], p["raw"] = bytes(p["cal"]), bytes(p["raw"])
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


# a focus crop's amplitude by its number (spec 2026-11-25): crops 1 and
# 2 a step either side of the prior, 2 the sharper and far from agreeing,
# so crop 3 one step past it; 3 lower: the peak bracketed, the log-
# parabola through them at prior + PEAK_STEPS x step (SEARCH_PEAK)
AMP = {1: 300, 2: 400, 3: 350, 4: 300, 5: 300, 6: 300, 7: 300, 8: 300}


def search_peak(step):
    """the log-parabola's top (ft_focus_search) through crops 1, 2, 3 of
    AMP at -step, +step, +2 step (their scores in proportion to AMP: the
    crop's stripes), relative to the prior"""
    (x0, a), (x1, b), (x2, c) = [(-step, AMP[1]), (step, AMP[2]),
                                 (2 * step, AMP[3])]
    l0, l1, l2 = math.log(a), math.log(b), math.log(c)
    d1, d2 = (l1 - l0) / (x1 - x0), (l2 - l1) / (x2 - x1)
    q = (d2 - d1) / (x2 - x0)
    return (x0 + x1) / 2 - d1 / (2 * q)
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


def page_rule(rule, hold, crops, gate):
    """a test's own rule, then a data stream's records: a focus crop held
    while the hold file exists and (crops) given its known peak; gate
    (path, "preview" or "window", where, at the end): that stream held
    while the gate file exists (Shaper), at its lines' fraction where,
    or (at the end) before its last line"""
    def r(px, head):
        a = rule(px, head) if rule else None
        if a is not None and any(w == "status" for w, _ in a):
            return a
        if DATA.match(head):
            r0 = {"hold": hold, "amp": AMP if crops else None,
                  "seen": px.crops}
            if gate and (is_preview if gate[1] == "preview"
                         else is_window)(px, head):
                r0.update({"end_gate": gate[0]} if gate[3] else
                          {"gate": gate[0], "gate_at": gate[2]})
            own = [v for w, v in a or [] if w == "recs"]
            return [x for x in a or [] if x[0] != "recs"] + \
                [("recs", dict(r0, **own[0]) if own else r0)]
        return a
    return r


class Driver:
    """page_e2e.mjs as a driver: one Chromium for the module, a run per
    JSON line (each in a fresh browser context, several at once), its
    answer a line with the run's id"""

    def __init__(self, tmp):
        self.err = open(tmp / ("driver%d.err" % time.monotonic_ns()), "w+")
        self.p = subprocess.Popen(
            [NODE, "--no-warnings", str(FIX / "page_e2e.mjs"), CHROME],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=self.err,
            text=True)
        self.lock = threading.Lock()
        self.waits, self.n, self.dead = {}, 0, False
        threading.Thread(target=self.read, daemon=True).start()

    def read(self):
        for line in self.p.stdout:
            d = json.loads(line)
            with self.lock:
                q = self.waits.pop(d["id"], None)
            if q:
                q.put(d)
        with self.lock:
            self.dead = True
            for q in self.waits.values():
                q.put(None)
            self.waits.clear()

    def run(self, cmd, timeout=600):
        """one run's answer: {"out": ...} or {"err": ...}; None when the
        driver died (then the next run starts another) or the run hung"""
        q = queue.Queue()
        with self.lock:
            if self.dead:
                return None
            self.n += 1
            self.waits[self.n] = q
            try:
                self.p.stdin.write(json.dumps(dict(cmd, id=self.n)) + "\n")
                self.p.stdin.flush()
            except OSError:
                self.dead = True
                return None
        try:
            return q.get(timeout=timeout)
        except queue.Empty:
            return None

    def stderr(self):
        self.err.seek(0)
        return self.err.read()

    def close(self):
        try:
            self.p.stdin.close()
        except OSError:
            pass
        for stop in (lambda: None, self.p.terminate, self.p.kill):
            stop()
            try:
                self.p.wait(10)
                break
            except subprocess.TimeoutExpired:
                pass
        self.err.close()


# the runs at once in the one Chromium (each a browser context, its
# ftwebd_fake and proxy): 4 fits the 4 GB the suite is given
JOBS = int(os.environ.get("FT_PAGE_JOBS", "4"))
# a run by its fixture's name: run_page's mode and keywords
RUNS = {}


class Pages:
    """the module's runs: those the selected tests need, started at once
    in RUNS' order, JOBS at a time; get(name) waits for one"""

    def __init__(self, tmp_path_factory, names):
        self.tmp = tmp_path_factory.mktemp("page")
        self.raw = preview_raw(self.tmp)
        self.lock = threading.Lock()
        self.drivers = []
        self.tmps = {n: tmp_path_factory.mktemp(n) for n in RUNS
                     if n in names}
        self.done = {n: threading.Event() for n in self.tmps}
        self.res = {}
        self.todo = queue.Queue()
        for n in self.tmps:
            self.todo.put(n)
        self.threads = [threading.Thread(target=self.work, daemon=True)
                        for _ in range(min(JOBS, len(self.tmps)))]
        for t in self.threads:
            t.start()

    def driver(self):
        """the driver, another when the last one died"""
        with self.lock:
            if not self.drivers or self.drivers[-1].dead:
                self.drivers.append(Driver(self.tmp))
            return self.drivers[-1]

    def work(self):
        while True:
            try:
                n = self.todo.get_nowait()
            except queue.Empty:
                return
            try:
                self.res[n] = (True, run_page(self, self.tmps[n],
                                              **RUNS[n]))
            except BaseException as e:
                self.res[n] = (False, e)
            self.done[n].set()

    def get(self, name):
        self.done[name].wait()
        ok, r = self.res[name]
        if not ok:
            raise r
        return r

    def close(self):
        for t in self.threads:
            t.join()
        for d in self.drivers:
            d.close()


@pytest.fixture(scope="module")
def pages(built, tmp_path_factory, request):
    mod = sys.modules[__name__]
    names = {n for i in request.session.items
             if getattr(i, "module", None) is mod for n in i.fixturenames}
    ps = Pages(tmp_path_factory, names)
    yield ps
    ps.close()


def run_fixture(name, mode, **kw):
    """a run (RUNS) and its module fixture: (out, the box's root, the
    screenshot dir)"""
    RUNS[name] = dict(kw, mode=mode)

    @pytest.fixture(scope="module", name=name)
    def f(pages):
        return pages.get(name)
    return f


def preview_raw(tmp):
    """the synthetic preview of the preview job's frames (the fake
    scanner's dark 300 and white 5000)"""
    pytest.importorskip("numpy")
    meta = "px=666\nx=2\nbin=12\n"
    boxes = worker(tmp, [
        {"op": "job", "a": [(FIX / "preview.job").read_text()]},
        {"op": "jobJson", "a": [meta]}])[1]["r"]["frames"]
    (tmp / "pv").mkdir()
    return preview_files(tmp / "pv", boxes, dark=300.0, white=5000.0)[0]


def run_page(pages, tmp_path, mode, rule=None, crops=True, env=None,
             args=(), gate=None, gate_at=0.5, end_gate=False, lib=None):
    """the page in Chromium (page_e2e.mjs, mode) against ftwebd_fake,
    whose scans read the synthetic preview's raw (FTIO_FAKE_IMAGE), through
    the proxy: rule first, then the gate (gate: "preview" or "window": that stream held at gate_at of
    its lines, or with end_gate before its last line, until the driver
    removes the gate file: only where a test acts while it still
    streams) and (crops) the focus crops' peak; lib(tmp_path): a folder
    the mode puts in the page's OPFS as its library (libviewer)"""
    box = tmp_path / "box"
    box.mkdir()
    dl = tmp_path / "dl"
    dl.mkdir()
    hold = tmp_path / "hold"
    gf = tmp_path / "gate"
    if gate:
        gf.write_text("")
    srv = Server(ROOT / "sancho" / "server" / "ftwebd_fake", box,
                 env=dict(env or {}, FTIO_FAKE_IMAGE=str(pages.raw)),
                 alive_ms=30000, args=args)
    px = Proxy(srv.port, page_rule(rule, hold, crops,
                                   gate and (gf, gate, gate_at, end_gate)))
    cmd = {"url": "http://127.0.0.1:%d/" % px.port, "dl": str(dl),
           "mode": mode, "hold": str(hold), "gate": str(gf)}
    drv = pages.driver()
    try:
        if lib:
            cmd["lib"] = str(lib(tmp_path))
        r = drv.run(cmd)
    finally:
        px.close()
        hold.unlink(missing_ok=True)
        gf.unlink(missing_ok=True)
        srv.close()
    assert r and "out" in r, "HEADS " + "\n".join(
        h for h in px.heads if "ack" not in h)[-3000:] + "\n" + \
        (r["err"] if r else "driver gone or hung: " +
         drv.stderr()[-3000:]) + "\n---\n" + srv.output()[-1500:]
    out = r["out"]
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


needs_chrome = pytest.mark.skipif(CHROME is None, reason="needs Chromium")
# the library's own file (scan() creates the library): in every listing
# of its files beside the scans'
LIB = "library.json"


def scan_files(s, bases, jpeg=True):
    """the library's files once scan s wrote the frames named bases
    ("01", "01_2"): library.json, its scan.json and raw/strip.dng (the
    strip's proxy), each frame's raw/NN.dng and, with the JPEG box,
    out/NN.jpg and its thumb out/thumbs/NN.jpg"""
    at = "scans/%s/" % s
    files = [LIB, at + "scan.json", at + "raw/strip.dng"]
    for b in bases:
        files.append(at + "raw/%s.dng" % b)
        if jpeg:
            files += [at + "out/%s.jpg" % b, at + "out/thumbs/%s.jpg" % b]
    return sorted(files)


# scan.json's holder after the preview's END: the pick, 24x217, and the
# fake holder's barcode (ftio_fake: 770C, a 24x217) as its END record
# says it, decided by the page (ftw_holder_decide)
HOLDER_AFTER = {"choice": "24x217", "type": "24x217", "code": "770C",
                "note": ""}


def nn(ns):
    return ["%02d" % n for n in ns]


def by_frame(scan):
    """a scan.json's frames by number"""
    return {f["n"]: f for f in scan["frames"]}


def jpeg_comment(b):
    """a JPEG's COM segment text (the print's text), "" when none"""
    i = 2
    while i + 4 <= len(b) and b[i] == 0xFF and b[i + 1] != 0xDA:
        n = int.from_bytes(b[i + 2:i + 4], "big")
        if b[i + 1] == 0xFE:
            return b[i + 4:i + 2 + n].decode()
        i += 2 + n
    return ""


def broken(px, head):
    """the first window's first data GET (its stream from 0) cut after
    8 MB (past its focus crops, in the window's own lines), the next (the
    resume) dropped unanswered; the rest through"""
    if not is_window(px, head):
        return None
    px.n = getattr(px, "n", 0) + 1
    n = {1: 8 << 20, 2: 0}.get(px.n)
    return None if n is None else [("cut", n)]


# the preview held mid-stream (the review while it comes); the first
# window's transfer broken and resumed (test_page_resumes_a_broken_
# transfer): the rest of the run is the same as unbroken
RUNS["full"] = dict(mode="full", rule=broken, gate="preview")


@pytest.fixture(scope="module")
def full(pages):
    return (pages.tmps["full"],) + pages.get("full")


@needs_chrome
def test_page_end_to_end(full):
    check_end_to_end(*full[:3])


def bucket(window):
    """the focus map's bucket of a task's window (ft_get_focusmap_bucket)"""
    return int(window["ppi"] * window["bin"] / 50 + 0.5) * 50


@needs_chrome
def test_page_answers_a_search(full):
    """frames 1, 2 and 3 peek (nothing saved): each its own window and
    focus search (spec 2026-11-25): two crops a step either side of the
    prior, the third a step past the sharper, the peak bracketed; the
    window scans there. Each next window's prior is the last's result
    (the strip's deviation), so the three walk by the same amount;
    window {5, 6} (no peek) scans at its nearest measured frame's. The
    results go to the scan (each frame's focus; the strip's measured
    frames as its focus text) and the map's history"""
    _, out, box, _ = full
    searched = [t for t in out["tasks"] if t["src"] == "search"]
    assert [t["body"]["frames"] for t in searched] == [[1], [2], [3]]
    fr = by_frame(out["scanLanded"])
    found = []
    for t in searched:
        c, s = t["scan"], t["step"]
        assert t["body"]["focus"]["sweep"] == [c - s, c + s]
        assert t["more"] == [c + 2 * s]
        fo = fr[t["body"]["frames"][0]]["focus"]
        assert fo["source"] == "search"
        w = t["body"]["window"]
        assert fo["scale"] == w["ppi"] * w["bin"]
        assert abs(fo["offset"] - (c + search_peak(s))) <= 1, (fo, c, s)
        assert fo["sweep"] == [c - s, c + s, c + 2 * s]
        assert fo["stats"].startswith("sharp="), fo
        found.append(fo["offset"])
    # the next prior is the last result (as the scan's focus had it when
    # the next was planned: rule 7 may refine it once its window ended,
    # so within the crops' reach of it)
    assert searched[0]["scan"] == 0
    for t, f in zip(searched[1:], found):
        assert abs(t["scan"] - f) <= t["step"], (t["scan"], f)
    # {5, 6} at its nearest measured frame's (3's) focus, the prior
    w56 = [t for t in out["tasks"] if t["body"]["frames"] == [5, 6]][0]
    assert abs(w56["body"]["focus"]["offset"] - found[2]) <= \
        searched[2]["step"]
    assert fr[5]["focus"]["source"] == "offset" and \
        fr[5]["focus"] == fr[6]["focus"]
    # the scan's focus: a line per searched frame
    sf = out["scanLanded"]["focus"]
    for n in (1, 2, 3):
        assert re.search(r"(?m)^frame %d = " % n, sf), sf
    # the map: the holder + bucket's history (entries with 3 crops)
    w = searched[0]["body"]["window"]
    m = re.search(r"(?m)^24x217 %d peaks (.*)$" % bucket(w), out["map"])
    assert m and m.group(1).count("/3/") >= 1, out["map"]


@needs_chrome
def test_page_resumes_a_broken_transfer(full):
    """the box's Wi-Fi breaks while the page pulls a window (hundreds
    of MB at ~100 KB/s on the box): the page goes on from the records it
    has (GET from its count, none twice), and its prints are the CLI's as
    before (the full run's: check_end_to_end in test_page_end_to_end)"""
    _, out, _, _ = full
    assert [n for _, n in out["cut"]] == [8 << 20, 0]
    wid = str(sorted(t["id"] for t in out["tasks"])[0])
    gets = [h for h in out["heads"] if DATA.match(h) and
            DATA.match(h).group(1) == wid]
    assert len(gets) >= 3 and DATA.match(gets[0]).group(2) == "0"
    assert int(DATA.match(gets[-1]).group(2)) > 0


# the preview held mid-stream (the reload while it comes); then Preview
# again on the same strip (out["again"]), held mid-stream too
replayed = run_fixture("replayed", "replay", gate="preview")


@needs_chrome
def test_page_stream_replays(replayed):
    """frame 1 clicked and confirmed while the preview streams; the page
    reloaded meanwhile replays the raw from its start: the same frame 1,
    its decision and click matched again by number; the preview's end: six
    frames, the scan's job the page's, its detected frames the stream's
    (none before the end); Sancho keeps neither"""
    out, box, _ = replayed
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
    assert out["confirmedMid"] and out["pvJobMid"] is None
    assert out["f1After"] == out["f1Mid"] == out["f1End"]
    assert out["state1"] == "confirmed" and out["clicks1"] == [1, 0, 0, 0]
    assert out["nf"] == out["marksN"] == 6
    assert re.findall(r"^\[frame (\d+)\]", out["job"], re.M) == \
        [str(n) for n in range(1, 7)]
    assert re.findall(r"^\[frame (\d+)\]", out["pvJob"], re.M) == \
        [str(n) for n in range(1, 7)]
    # nothing was scanned: no window task; the box keeps no scan data
    # (no strips folder at all)
    assert not (box / "strips").exists()


# unpaced (the stall log); then the strip's data cleared from this
# browser (out["missing"])
reopened = run_fixture("reopened", "reopen")


@needs_chrome
def test_page_reopen_reads_opfs(reopened):
    """a strip opened again (from the landing, and a reload): its preview
    read from this browser's file (OPFS), its six frames; the box asked
    for none of its data again"""
    out, box, _ = reopened
    assert out["nfBefore"] == out["nf"] == out["nfReload"] == 6
    assert "another browser" not in out["said"]
    heads = out["heads"]
    # from the mark to the missing run's mark (its own reload after)
    marks = [i for i, h in enumerate(heads)
             if h == "GET /_proxy/mark HTTP/1.1"]
    after = heads[marks[0]:marks[1]]
    assert not [h for h in after if DATA.match(h)], after
    assert not (box / "strips").exists()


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


@needs_chrome
def test_page_socket_keeps_the_scanner_going(reopened):
    """the preview's records over the data socket (unpaced: as fast as
    the page takes them), each acked once written: the scanner hardly
    waits for the page (the stall log: no wait of 250 ms or more; the
    HTTPS acks gave 132 of 100-400 ms on the box)"""
    out, box, _ = reopened
    check_stream_once(out, "pvRecs", out["pvId"])
    log = (box / "ftwebd.out").read_text(errors="replace")
    m = re.search(r"read 4795 x \d+ B\n(?:.*\n)*?data: scanner waited for "
                  r"the page (\d+)x, (\d+) ms in all, longest (\d+) ms", log)
    assert m, log[-2000:]
    assert int(m.group(3)) < 250, m.group(0)


@needs_chrome
def test_page_missing_opfs_said(reopened):
    """the strip's data gone from this browser (another browser scanned
    it, or storage cleared): said, nothing read back from the box (it
    keeps none), no file left behind"""
    o, box, _ = reopened
    out = dict(o["missing"], strip=o["strip"])
    assert out["cleared"]
    assert out["said"] == "preview: scan data is on another browser: " \
        "rescan", out["said"]
    assert out["err"] and out["nf"] == 0
    assert out["opfs"] == []
    assert not (box / "strips").exists()


batchq = run_fixture("batchq", "batch")


@needs_chrome
def test_page_batch_queue(batchq):
    """one task per window: a sweep held waiting and stopped (its frame
    to retry); with a saved focus, windows carry it; frames confirmed
    while another task holds the queue's head queue up, each its own
    window; unconfirm drops a queued window and sends its other frames
    again (re-planned, another name); a reload rebuilds the queue from
    the box; Clear drops the queued ones (to retry); the rest lands"""
    out, box, dl = batchq
    s = out["strip"]
    # Stop on the waiting sweep: stopped, frame 1 to retry
    assert out["stopOn"] == [False, "scanning"]
    assert out["stopped"] == [["stopped", "deleted"]]
    q = out["queued"]
    assert [t[2] for t in q if t[1] == "queued"] == [[1], [2], [4, 5]]
    assert out["bodyQueued"]["focus"] == {"offset": -300}
    assert out["bodyQueued"]["then"] == "wait"
    assert out["badges"] == ["queued"] * 4
    # frame 6 (the strip's partial frame): too narrow on the bar at this
    # window for "pending", its number alone (review.js: the lines that fit)
    assert out["labelsQueued"] == ["1 queued", "2 queued", "3 pending",
                                   "4 queued", "5 queued", "6"]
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
                                    "4 retry", "5 pending", "6"]
    # 2 confirmed again lands once the head is free
    assert out["landed"] == [2]
    # the landed window's data in this browser (OPFS, named by Sancho's
    # run and the task id), none for the stopped sweep's window; none on
    # the box
    files = set(out["opfs"])
    assert any(re.fullmatch(r"w02_h[0-9a-f]{8}@\d+\.\d+\.rec", f)
               for f in files)
    assert not any(re.fullmatch(r"w01_h[0-9a-f]{8}@\d+\.\d+\.rec", f) and
                   f in out["opfsWhole"] for f in files)
    assert not (box / "strips").exists()
    # the scan: the stopped sweep wrote nothing; the landed window carried
    # the stored offset (no crops)
    fr = by_frame(out["scanEnd"])
    assert fr[1]["raw"] is None
    assert fr[2]["raw"]["file"] == "raw/02.dng"
    assert fr[2]["focus"]["offset"] == -300 and \
        fr[2]["focus"]["source"] == "offset" and fr[2]["focus"]["sweep"] == []
    # A4: the job list reads the page's names: no name call per snapshot
    assert "name" not in out["ops"], out["ops"]


def lost(px, head):
    """the window's data does not come at all until the page opens the
    proxy"""
    return [("cut", 0)] if is_window(px, head) and not px.open else None


lostwin = run_fixture("lostwin", "fail", rule=lost)


@needs_chrome
def test_page_lost_window_does_not_wedge(lostwin):
    """a window whose data cannot be pulled: its frames said not
    written, and how far it got; no rescan started for it; every retry
    gone, the task is left on the box (no DELETE: a reload goes on per
    record; the box fails it alone after SC_DATA_READER_TIMEOUT_MS)"""
    out, box, dl = lostwin
    assert out["cut"] and all(n == 0 for _, n in out["cut"])
    assert re.match(r"frame 1: not written: data stream lost at 0 MB after 10 "
                    r"retries: ", out["bad"]), out["bad"]
    assert out["landedFail"] == [] and out["landed"] == []
    assert not out["restarted"]
    assert out["said"].endswith(": reload to go on"), out["said"]
    assert [st for st, _ in out["state"]] in (["running"], ["waiting"])
    assert not any(h.startswith("DELETE /api/tasks/%d " % out["tid"])
                   for h in out["heads"])


@needs_chrome
def test_page_preview_again(replayed):
    """Preview again after a preview that ended: the ended task, which
    still holds the name, is dropped first (DELETE frees it), then a
    second preview runs and the page streams it"""
    out = replayed[0]["again"]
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


# the preview held mid-stream: Invert switched while it streams
livebar = run_fixture("livebar", "live", rule=not_yet, gate="preview")


@needs_chrome
def test_page_live_bar(livebar):
    """the live bar while the preview scans: its data socket dropped once
    at its open is only "not yet": rows still fill in as the records
    come (pulled, stream.js), sized from
    the image's lines (the calibration floods' events left out), the film
    as scanned (a frame's dense half darker than its thin half); Invert
    while it streams too: the strip in so far printed through the engine
    (stripPrint, the whole strip's balance), a positive, printed again as
    rows come and at the end; off again: the bar as scanned"""
    out, box, _ = livebar
    # dropped once, and the stream asked again from record 0
    gets = [h for h in out["heads"] if DATA.match(h) and
            DATA.match(h).group(1) == str(out["pvId"])]
    assert len(gets) >= 2 and DATA.match(gets[1]).group(2) == "0", gets
    d = out["during"]
    assert d["open"] and d["n"] > 0, d
    assert d["lit"] > 0.9 * d["px"], d        # drawn, not black
    # the header's lines: the 4795 kept (the box's progress counts the
    # holder barcode's 658 lead lines too; the bar is the image's)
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
    # the Print box: a b&w strip offers the b&w films; the generic one
    # has no papers, T-Max the b&w papers; both reach scan.json and the
    # print (the waits in the fixture)
    assert out["films"] == ["generic-bw", "kodak-t-max-100"], out["films"]
    assert out["paperOff"] is True
    assert out["papers"] == ["", "ilford-fb-grade-2", "ilford-fb-grade-3",
                             "ilford-fb-grade-4", "ilford-fb-warmtone",
                             "ilford-fb-selenium", "adox-mcc-110"], out
    assert out["paperPrints"] >= 1, out
    # B4: every live chunk moved to the worker (transferred), not copied
    feeds, moved = out["feeds"]
    assert feeds >= 1 and moved == feeds, out["feeds"]


# the half JPEG is out["halfJpeg"]
edits = run_fixture("edits", "edits")


@needs_chrome
def test_page_frames(built, edits):
    """the free-form edits end to end: draw, split and merge (both presets
    and the buttons), undo/redo before any scan, the cap, the own window, the
    half frame's JPEG, the reload (the stack was tab memory: plan Q3)"""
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
    # the undo over a later peek change: the scan's job and the engine
    # keep the scan's peek, not the entry's
    entry, rederived, job, engine, peek = out["undoPeek"]
    assert [rederived, job, engine] == [not entry] * 3, out["undoPeek"]
    assert peek == int(not entry), out["undoPeek"]
    # 51 pushes, 50 at most (the 192 KiB cap may trim further)
    assert 0 < out["cap"] <= 50, out
    assert out["capOldGone"] is True, out
    # a frame drawn inside frame 1's queued window: a task of its own
    assert out["own"]["one"] == [1], out["own"]
    assert out["own"]["frames"] == [out["own"]["num"]], out["own"]
    assert out["own"]["name2"] != out["own"]["name1"]
    # the half frame: ordinary, then its own size. Its JPEG, written while
    # its window scanned, is its DNG's pixel size (one-scan-path rule 3):
    # the frame's own long side (the planned box's, not the window's 32 mm
    # across where the fake scan's detection lands) at the window's ppi
    assert out["halfBefore"] == "pending" and out["halfState"] == "confirmed"
    w, h = jpeg_size(base64.b64decode(out["halfJpeg"]))
    block = out["halfJob"].split("[frame 6]", 1)[1].split("[frame ", 1)[0]
    along, across = map(float, re.search(
        r"^window = [\d.]+ [\d.]+ ([\d.]+) ([\d.]+)", block, re.M).groups())
    own = max(along, across)
    assert 23.5 <= own <= 25, (along, across)
    ppi = out["halfTask"]["body"]["window"]["ppi"]
    expected = round(own * ppi / 25.4)
    # the scan's pixel grid moves it by under a percent
    assert abs(max(w, h) - expected) <= max(2, round(expected / 100)), \
        (w, h, expected, along, across)
    # the reload keeps the frames (the scan's job); the stack was this
    # tab's memory (plan Q3): none, Undo off
    assert 7 in out["reload"]["frames"]
    assert out["reload"]["undo"] == "0/0" and out["reload"]["off"] is True


RUNS["speed"] = dict(mode="speed")


@pytest.fixture(scope="module")
def speed(pages):
    return pages.get("speed")[0]


@needs_chrome
def test_page_speed_clicks(speed):
    """A2: clicks show at once (before any print answer); the renders
    coalesce (the one in flight and the latest); the last one is a
    single +5 render; a turn is one rotate, no rotation read. A frame
    prints from the preview (no window is kept in the page: one-scan-path
    rule 10)"""
    out = speed
    assert out["clickKeys"] == "+5,0,0,0", out["clickKeys"]
    # each click to the engine
    assert out["clickOps"]["clicks"] == 5, out["clickOps"]
    assert 1 <= out["clickOps"].get("previewPrint", 0) <= 2, out["clickOps"]
    assert out["clickBig"] == out["singleBig"]
    assert out["turnOps"].get("rotate") == 1, out["turnOps"]
    assert "rotation" not in out["turnOps"], out["turnOps"]
    # a click and a turn while the print is read: dropped, the saved
    # clicks and turn kept (on screen and in scan.json)
    assert out["pickFresh"] == ["0,2,0,0/90", True], out["pickFresh"]
    # the print's read refused: frames stay closed, nothing from zero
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
    print; none once it is cached), no printGet/rotation"""
    ops = speed["pickOps"]
    assert not {"printGet", "rotation"} & set(ops), ops
    # frame 2's own print only (Task 9's prefetch adds neighbours' calls)
    assert ops.get("previewPrint:2", 0) <= 1, ops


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
    """B6: the selected frame's window written: no printGet/rotation
    reads, the controls left alone (a name being typed survives)"""
    ops = speed["land"]
    assert not {"printGet", "rotation"} & set(ops), ops
    assert speed["nameKept"] == "typing"


@needs_chrome
def test_page_speed_cache(speed):
    """B1: a frame seen again comes from the cache; a click prints anew
    (one print call, no neighbour prefetch), undoing it is cached (no
    print call)"""
    assert "previewPrint:2" not in speed["cacheBack"], speed["cacheBack"]
    assert speed["cacheClick"].get("previewPrint") == 1, speed["cacheClick"]
    assert speed["cacheClick"].get("previewPrint:2") == 1, \
        speed["cacheClick"]
    assert "previewPrint" not in speed["cacheUnclick"], speed["cacheUnclick"]


@needs_chrome
def test_page_speed_jump(speed):
    """A1: a quick call passes a queued heavy one (never the one running)"""
    assert speed["jump"] == ["<stripPrint", "<previewPrint",
                             "<stripPrint"], speed["jump"]


two = run_fixture("two", "viewer")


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
def test_page_take_over_queues_the_rest(two):
    """the ended job's frame (no DNG written: the scan.json the first tab
    left) queued again by the new controller (plan decision U13, no
    Restart button); its sweep answered there, its DNG written into that
    tab's library and recorded in its scan.json (both tabs here are one
    browser, so one library). Sancho's 4-task ledger, as the new
    controller reads it (its scan id's FNV-1a hash): the first tab's
    sweep stopped by the job's end, then the second's window done whole,
    both of this run (frames[].raw keys them by boot and id)"""
    out, box, _ = two
    s = out["strip"]
    again = [t for t in out["requeued"]
             if t[1] in ("queued", "running", "waiting")]
    assert again and again[-1][2] == [1], out["requeued"]
    last = out["bTasks"][-1]
    assert last[1] == "done" and last[2] == [1], out["bTasks"]
    raw = by_frame(out["bScan"])[1]["raw"]
    assert (raw["file"], raw["task"]) == ("raw/01.dng", last[0]), raw
    assert raw["boot"] == out["bBoot"], raw
    assert "scans/%s/raw/01.dng" % s in out["bFiles"], out["bFiles"]
    led = out["bLedger"]
    assert 2 <= len(led) <= 4, led
    assert all(r["boot"] == out["bBoot"] and r["scan"] == fnv1a(s)
               for r in led), led
    stopped = [r for r in led if r["result"] == "stopped"]
    assert [(r["kind"], r["frame"], r["reason"], r["whole"])
            for r in stopped] == [("share", 1, "job ended", False)], led
    assert led[-1] == {"boot": out["bBoot"], "id": last[0] & 0xffff,
                       "scan": fnv1a(s), "kind": "share",
                       "frame": 1, "result": "done", "reason": "",
                       "whole": True}, led


def fnv1a(text):
    """a scan id's 32-bit FNV-1a hash (Sancho's ledger, sc_ledger.h),
    from the published constants"""
    h = 0x811C9DC5
    for byte in text.encode():
        h = ((h ^ byte) * 0x01000193) & 0xFFFFFFFF
    return h


def check_end_to_end(tmp_path, out, box):
    s = out["strip"]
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
    assert out["holder"].startswith("Autodetect")
    # the library's recent scans (card E): an empty library has none
    assert out["recent"] == "no scans yet"
    assert re.fullmatch(r"[0-9a-f]{32}", out["token"])
    # the 1220 button picks 1220; the test then picks 525 (pickRes, the
    # optics' lowest, no button) so its windows scan fast
    assert out["picked"] == [1220, "1220"]
    # SCAN made the scan in the library: the day's first, its scan.json
    # the landing's choices (read while the preview streams: the holder's
    # type comes with the preview's END)
    assert re.fullmatch(r"\d{4}-\d\d-\d\d_001", s), s
    sf = out["scanFile"]
    assert sf["created"].startswith(s[:10] + "T"), sf
    assert (sf["holder"], sf["ppi"], sf["jpeg"], sf["stock"], sf["look"],
            sf["detected"], sf["job"]) == (
        {"choice": "24x217", "type": None, "code": None, "note": ""}, 525,
        True, "generic-neg", "", None, None), sf
    # Sancho keeps nothing of the scan: no strips folder, no ledger file
    assert not (box / "strips").exists()
    assert not (box / "ledger.txt").exists()
    # the streamed preview: frame 1 shown and confirmed while it came, the
    # same frame (locked) at its end; the scan's detected frames the
    # stream's
    assert out["mid"]["open"] and out["mid"]["frames"] < 6
    assert out["confirmedMid"]
    assert out["f1End"] == out["f1Mid"] and out["state1"] == "confirmed"
    # no thumbnail row: each frame's number and state drawn on its box on
    # the strip bar, as the page holds its state
    assert out["noThumbs"]
    assert out["statesEnd"] == ["confirmed", "confirmed", "pending",
                                "pending", "pending", "pending"]
    # frame 6 (the strip's partial frame): too narrow on the bar at this
    # window for "pending", its number alone (review.js: the lines that fit)
    assert out["labelsEnd"] == ["1 confirmed", "2 confirmed", "3 pending",
                                "4 pending", "5 pending", "6"]
    assert re.findall(r"^\[frame (\d+)\]", out["previewJob"], re.M) == \
        [str(n) for n in range(1, 7)]
    # the review: keys (qwerty, then dvorak), a name, decisions kept
    last = by_frame(out["scanLast"])
    assert (out["scanLast"]["stock"], out["scanLast"]["look"]) == \
        ("generic-neg", "")
    assert [(n, f["name"], f["cmyd"], f["rotate"]) for n, f in
            sorted(last.items())] == [
        (1, "", [2, -1, 0, 0], 90), (2, "dog", [0, 0, 0, 1], 90),
        (3, "", [0, 0, 0, 0], 0), (4, "", [0, 0, 0, 0], 0),
        (5, "", [0, 0, 0, 0], 0), (6, "", [0, 0, 0, 0], 0)]
    # each frame's own resolution and peek (rule 4): 5 and 6 without one
    fr = by_frame(out["scanLanded"])
    assert [(n, f["decision"], f["ppi"], f["peek"]) for n, f in
            sorted(fr.items())] == [
        (1, "confirmed", 525, 1), (2, "confirmed", 525, 1),
        (3, "confirmed", 525, 1), (4, "skipped", 525, 1),
        (5, "confirmed", 525, 0), (6, "confirmed", 525, 0)]
    # frame 5's panel before it was confirmed: its own, still open
    assert out["panel5"] == {"ppi": "525", "peek": False, "off": False}
    # the screen held while scanning, let go once nothing was left
    assert out["wakeScan"]["req"] >= 1 and out["wakeScan"]["held"] == 1
    assert out["wakeEnd"]["held"] == 0 and out["wakeEnd"]["rel"] >= 1
    # the half frame is an ordinary frame: pending, then confirmed
    assert out["halfBefore"] == "pending"
    assert out["halfState"] == "confirmed"
    # the crop: frame 3's window shorter, the rest as detected
    w0 = re.findall(r"window = (\S+) (\S+) (\S+)", out["before"])
    w1 = re.findall(r"window = (\S+) (\S+) (\S+)", out["after"])
    assert w1[:2] == w0[:2] and w1[3:] == w0[3:]
    assert float(w1[2][2]) < float(w0[2][2]) - 1
    # the scan started by itself, one task per window: 1, 2 and 3 each
    # their own (they peek: spec 2026-11-25 rule 8), {5, 6} together
    # (skipped out; the half frame is in), each as ftwebd takes it
    t1, t2 = out["tasks"][0], out["tasks"][3]
    assert [t["body"]["frames"] for t in out["tasks"][:4]] == \
        [[1], [2], [3], [5, 6]]
    for t in out["tasks"][:4]:
        b = t["body"]
        assert list(b) == ["strip", "kind", "name", "window", "focus",
                           "frames", "then"]
        assert (b["strip"], b["kind"], b["name"], b["then"]) == \
            (s, "share", t["name"], "wait")
        assert all(isinstance(v, int) for v in b["window"].values())
        assert re.fullmatch(r"w\d\d(\.\d\d)*_h[0-9a-f]{8}", t["name"])
    # every frame is priced at the strip's ppi: both windows share it
    assert t1["body"]["window"]["ppi"] == t2["body"]["window"]["ppi"] > 525
    # both windows landed: every confirmed frame done (the half frame too)
    assert sorted(out["landed1"]) == [1, 2, 3, 5, 6]
    assert out["states"] == ["done", "done", "done", "skipped", "done",
                             "done"]
    assert out["labelsLanded"] == ["1 done", "2 done", "3 done",
                                   "4 skipped", "5 done", "6 done"]
    seen = "\n".join(out["seen"])
    assert re.search(r"frame 1 · focusing · crop 2 at \+?-?\d+", seen), seen
    # the depth of field: the window's peak shaded +-DOF95/2 (the frame's
    # dof at its planned ppi and bin) and said
    w = t1["body"]["window"]
    m = re.search(r"frame 1 · focus \+?(-?\d+) \(3 crops\) · DOF ±(\d+)"
                  r" steps \|band (\d+)", seen)
    assert m and m.group(2) == m.group(3)
    assert abs(int(m.group(2)) - dof95(w["ppi"] * w["bin"], w["bin"]) / 2) \
        < 2
    assert out["plot"]
    # each confirmed frame's files written while its window scanned (three
    # frames of one window at once), in the scan's folder, named by
    # number (frame 2's name, dog, is the print's, not the file's: plan
    # decision U3); no file beside an image (the print's text is the
    # JPEG's comment)
    assert out["live"]["err"] is False, out["live"]["said"]
    assert out["live"]["files"] == scan_files(s, nn((1, 2, 3, 5, 6))), \
        out["live"]
    dng = base64.b64decode(out["dng1"])
    w, h, _ = dng_pixels(dng)
    jpg = base64.b64decode(out["jpg1"])
    assert (w, h) == jpeg_size(jpg)
    # frame 1 turned right: 90 (the JPEG's Orientation)
    assert dng_tags(dng)[274][2] == 2
    # scan.json: each written frame's DNG (its size and SHA-256, the
    # window's task), its JPEG and thumb with the recipe they printed
    # with; the skipped frame none
    # (each peeking frame its own window: spec 2026-11-25 rule 8)
    window_of = {n: t for t in out["tasks"][:4] for n in t["body"]["frames"]}
    for n in (1, 2, 3, 5, 6):
        raw, o = fr[n]["raw"], fr[n]["out"]
        assert (raw["file"], raw["task"], fr[n]["failed"]) == \
            ("raw/%02d.dng" % n, window_of[n]["id"], None), fr[n]
        assert raw["bytes"] > 0 and re.fullmatch(r"[0-9a-f]{64}",
                                                 raw["sha256"])
        assert (o["file"], o["thumb"]) == ("out/%02d.jpg" % n,
                                           "out/thumbs/%02d.jpg" % n)
        assert (o["stock"], o["look"], o["libft"]) == \
            ("generic-neg", "", sf["versions"]["libft"])
    assert (fr[1]["out"]["cmyd"], fr[1]["out"]["rotate"]) == \
        ([2, -1, 0, 0], 90)
    assert (fr[4]["raw"], fr[4]["out"]) == (None, None)
    assert (len(dng), hashlib.sha256(dng).hexdigest()) == \
        (fr[1]["raw"]["bytes"], fr[1]["raw"]["sha256"])
    assert "cmyd=2 -1 0 0\n" in jpeg_comment(jpg)
    # a crop on a scanned frame asked; R rescanned it in a window of its
    # own (another name), carrying the saved focus
    assert out["question"] == ("Frame 1 is already scanned. A new crop "
                               "needs a rescan.")
    r = out["rescanTask"]
    assert r["frames"] == [1] and r["name"] not in (t1["name"], t2["name"])
    # its peek off for the rescan: it scans at its prior, the map's base
    # plus the strip's deviation: its own search's result as the scan's
    # focus has it (rule 7's check after its window may have refined it)
    assert bucket(r["window"]) == bucket(t1["body"]["window"])
    one = int(re.search(r"(?m)^frame 1 = [\d.]+ \d+ (-?\d+) ",
                        out["focusFileEnd"]).group(1))
    assert r["focus"] == {"offset": one}
    assert 1 in out["landed"]
    # the rescan's files under the next free name, recorded, then the
    # older ones removed (plan Q6): no orphan raw listed unknown
    assert (last[1]["raw"]["file"], last[1]["out"]["file"]) == \
        ("raw/01_2.dng", "out/01_2.jpg"), last[1]
    assert last[1]["raw"]["task"] not in (t1["id"], t2["id"])
    assert out["filesLast"] == scan_files(s, ["01_2"] + nn((2, 3, 5, 6))), \
        out["filesLast"]
    # the rescan's data in this browser (OPFS), the box keeps none
    assert any(f.startswith(r["name"] + "@") for f in out["opfs"])
    assert not (box / "strips").exists()
    # the keymap overlay lists the dvorak keys
    assert "'" in out["keymapText"] and "turn right" in out["keymapText"]
    # the window's data as the page kept it: its spool (OPFS), every
    # record once, acked; its window part whole
    check_stream_once(out, "win1", t1["id"])
    ps, end = parts_of(opfs_bytes(out, "win1"))
    assert end and 0 in ps
    w0 = ps[0]
    assert w0["lines"] == int(re.search(r"(?m)^lines=(\d+)", w0["head"])
                              .group(1))


# the output rows, then the look: one page, each its own navigation
landing = run_fixture("landing", "landing")


def crop_amps(table):
    """the proxy passes focus crop k with amplitude table[k]"""
    def rule(px, head):
        return [("recs", {"amp": table})] if DATA.match(head) else None
    return rule


mapok = run_fixture("mapok", "mapok", rule=crop_amps({1: 400, 2: 400}))


@needs_chrome
def test_page_search_in_focus(mapok):
    """spec 2026-11-25: the peek switch on, the holder + bucket's history
    one search at 0 (in-focus score 0.17): a search from 0, two crops a
    step either side that agree and near that score: in focus at 0, two
    crops, the window scanned there; its result into the map's history
    and the scan's focus; a reload plans frame 1 again with its own band's
    reference: one crop"""
    out, box, _ = mapok
    seed, s = out["seed"], out["seed"]["step"]
    assert out["body"]["focus"]["sweep"] == [-s, s]
    assert out["more"] == []
    assert 2 in out["crops"] and 3 not in out["crops"]
    assert (out["found"]["peak"], out["found"]["crops"]) == (0, 2)
    f1 = by_frame(out["scanEnd"])[1]
    assert f1["raw"] and (f1["focus"]["offset"], f1["focus"]["source"],
                          f1["focus"]["sweep"]) == (0, "search", [-s, s]), \
        f1["focus"]
    assert re.search(r"(?m)^24x217 %d peaks 0/20261101/3/0/0/170000 "
                     r"0/\d{8}/2/0/" % seed["bucket"], out["map"]), out["map"]
    assert re.search(r"(?m)^frame 1 = [\d.]+ %d 0 [\d.]+$" % seed["bucket"],
                     out["scanEnd"]["focus"]), out["scanEnd"]["focus"]
    assert out["again"] == [["search", 1, True, 1]]


mapsearch = run_fixture("mapsearch", "mapsearch")


@needs_chrome
def test_page_search_brackets_the_peak(mapsearch):
    """the crops disagree: a third a step past the sharper (one crop at a
    time, never a question), the peak bracketed: the window scans at it;
    said and plotted with its +-DOF95/2"""
    out, box, _ = mapsearch
    seed, s = out["seed"], out["seed"]["step"]
    assert out["body"]["focus"]["sweep"] == [-s, s]
    assert out["more"] == [2 * s]
    peak = round(search_peak(s))
    assert abs(out["found"]["peak"] - search_peak(s)) < 1
    f1 = by_frame(out["scanEnd"])[1]
    assert f1["raw"] and (f1["focus"]["offset"], f1["focus"]["source"],
                          f1["focus"]["sweep"]) == \
        (peak, "search", [-s, s, 2 * s]), f1["focus"]
    seen = "\n".join(out["seen"])
    assert re.search(r"frame 1 · focus \+%d \(3 crops\) · DOF ±\d+ steps" %
                     peak, seen), seen
    assert out["plot"]
    assert "calibration" not in out["fmw"]


peekoff = run_fixture("peekoff", "peekoff")


@needs_chrome
def test_page_peek_off_takes_no_crops(peekoff):
    """the peek switch off, the holder never measured: frame 1's window
    scans at the built-in curve (offset 0), no focus crops, nothing
    stored"""
    out, box, _ = peekoff
    assert out["body"]["focus"] == {"offset": 0}
    assert out["crops"] == []
    assert not re.search(r"(?m)^24x217 \d+ (offset|peaks) ", out["map"] or "")
    f1 = by_frame(out["scanEnd"])[1]
    assert f1["raw"] and f1["focus"] == {
        "offset": 0, "scale": out["body"]["window"]["ppi"] *
        out["body"]["window"]["bin"], "source": "offset", "sweep": [],
        "stats": ""}, f1["focus"]
    assert out["scanEnd"]["focus"] is None


mapnear = run_fixture("mapnear", "mapnear",
                      rule=crop_amps({1: 400, 2: 400}))


@needs_chrome
def test_page_search_from_the_nearest_bucket(mapnear):
    """the window's bucket never measured, the bucket 50 above it is
    (offset 0, in-focus score 0.17): the search starts from that offset,
    its typical score the nearest's; its result stored at the window's
    own bucket, the other untouched"""
    out, box, _ = mapnear
    seed, s = out["seed"], out["seed"]["step"]
    assert out["body"]["focus"]["sweep"] == [-s, s]
    assert re.search(r"(?m)^24x217 %d peaks 0/\d{8}/2/0/" % seed["bucket"],
                     out["map"]), out["map"]
    assert re.search(r"(?m)^24x217 %d peaks 0/20261101/3/0/0/170000$" %
                     (seed["bucket"] + 50), out["map"]), out["map"]


@needs_chrome
def test_page_output_rows(landing):
    """card C, the library: none chosen (SCAN off); a cancel changes
    nothing; an empty folder is not a library until "Create library
    here" (library.json and scans/, nothing else); a re-pick wins; a
    folder gone, a newer and a broken library.json are said, SCAN off,
    nothing written; IndexedDB keeps the library's handle alone; a new
    tab finds the remembered library and asks its permission again
    (refused, then allowed); the folder's name in its own box; without the folder API (iOS, Firefox) there
    is no library, said, and no share sheet"""
    out = landing[0]["outrows"]
    off = dict(off=True, choose=True, create=False, allow=False)
    assert out["none"] == dict(off, path="no folder chosen",
                               say="no library chosen: Choose… a "
                               "folder (an empty one becomes a new library)",
                               err=False)
    assert out["cancel"] == dict(off, path="no folder chosen",
                                 say=out["none"]["say"] + " · choosing "
                                 "cancelled: nothing changed", err=False,
                                 kept=False)
    assert out["empty"] == dict(off, create=True, err=False, picked=1,
                                files={}, path="lib",
                                say="not a library yet (no "
                                "library.json in this folder): Create library "
                                "here makes one")
    made = out["made"]
    assert made["path"] == "lib" and made["off"] is False, made
    assert made["say"] == "library open: read and write allowed", made
    assert not made["err"] and not made["create"] and not made["allow"]
    marker = '{\n  "format": "flextight-library",\n  "schema": 1\n}\n'
    assert made["files"] == {"library.json": {"size": len(marker),
                                              "text": marker}}, made["files"]
    assert made["calls"] == {"library.json": 1} and made["scans"] is True
    assert out["repick"]["path"] == "lib2"
    assert out["repick"]["say"].startswith("not a library yet")
    assert out["repick"]["off"] is True and out["repick"]["picked"] == 2
    assert out["gone"] == dict(off, err=True, path="lib2",
                               say="the folder is gone "
                               "(moved, renamed or deleted outside this "
                               "page): choose it again")
    assert out["newer"] == dict(off, err=True, files={"library.json": {
        "size": len(out["newerText"]), "text": out["newerText"]}},
        path="lib3", say="made by a newer version of this page (library schema 2, "
            "this page knows 1): read only, nothing is written (update this "
            "page)")
    br = out["broken"]
    assert br["path"] == "lib4"
    assert br["say"].startswith("library.json is not JSON (") and \
        br["say"].endswith("): nothing is written or repaired"), br["say"]
    assert br["off"] is True and br["err"] is True and not br["create"]
    assert br["files"] == {"library.json": {"size": len(out["brokenText"]),
                                            "text": out["brokenText"]}}
    assert br["calls"] == {}
    assert out["back"]["say"] == "library open: read and write allowed"
    assert out["back"]["path"] == "lib" and not out["back"]["off"]
    assert out["back"]["db"] == ["library"] and out["back"]["same"] is True
    # a new tab: its own session (a viewer), the remembered library
    assert out["tab"] == dict(off, allow=True, err=False, path="lib",
                              say="remembered: the browser asks once more "
                              "after a restart: Allow access (Chrome: "
                              "\u201cAllow on every visit\u201d keeps it "
                              "allowed)")
    assert out["refused"] == dict(off, allow=True, err=True, path="lib",
                                  say="the browser refused access: Allow "
                                  "access, or Choose another… folder")
    al = out["allowed"]
    assert al["say"] == "library open: read and write allowed", al
    assert al["path"] == "lib" and al["off"] is False, al
    assert al["requested"] == 2
    # no folder API (iOS, Firefox): said, SCAN off, no picker, no share
    # sheet
    nd = out["noDir"]
    assert "no folder write API" in nd["say"], nd["say"]
    assert nd["off"] is True and nd["choose"] is False and nd["err"] is True
    assert nd["sheet"] == "undefined/undefined"


# library.js on libraries built in OPFS (no scan)
library = run_fixture("library", "library")
# the table's library: what is in each scan folder (tests' fixture)
TABLE_FRAMES = [
    {"n": 1, "raw": "ok", "out": "rendered"},
    {"n": 2, "raw": "missing", "out": "not rendered"},
    {"n": 3, "raw": "size changed", "out": "not rendered"},
    {"n": 4, "raw": "ok", "out": "not rendered"},
    {"n": 5, "raw": "ok", "out": "not rendered"},
    {"n": 6, "raw": "ok", "out": "rendered"},
    {"n": 7, "raw": "none", "out": "not rendered"}]


@needs_chrome
def test_page_library_table(library):
    """the spec's altered-folders table (a re-render checks no SHA-256:
    the viewer's test) on a library in OPFS, as libOpen and libScans
    read it: validated on open, reported, nothing repaired or written;
    then library.json's states, the handle in IndexedDB, Create, the
    scan.json v3 check, scanName and scanWrite"""
    out = library[0]
    assert out["open"] == {"state": "library", "why": "", "schema": 1}
    sc = out["scans"]
    by = {x["id"]: x for x in sc["scans"]}
    # scan folder removed: gone, no index to clean; non-scan entries in
    # the root ignored; a file in scans/ listed
    assert list(by) == ["2026-11-25_010", "2026-11-26_001", "2026-11-26_002",
                        "2026-11-26_003", "2026-11-26_004", "2026-11-26_006",
                        "2026-11-26_008", "renamed by hand"], list(by)
    assert sc["unknown"] == ["scans/stray.txt"]
    a = by["2026-11-26_001"]
    assert a["state"] == "ok" and a["why"] == "" and a["proxy"] == "ok"
    # referenced raw missing: flagged (recipe kept: scan.json as it was);
    # raw replaced: its size; out/ and thumbs/ a cache: either deleted,
    # not rendered; edited, still rendered (never written over)
    assert a["frames"] == TABLE_FRAMES, a["frames"]
    # unknown files in raw/ or out/ (and the scan folder): listed, never
    # adopted; Chrome's *.crswap ignored
    assert a["unknown"] == ["notes.txt", "old/x.dng", "out/stray.jpg",
                            "out/thumbs/stray.jpg", "raw/extra.dng"]
    # renamed or moved inside scans/: the same scan (paths relative)
    r = by["renamed by hand"]
    assert (r["state"], r["proxy"], r["frames"], r["unknown"]) == \
        ("ok", "none", [{"n": 1, "raw": "ok", "out": "not rendered"}], [])
    # scan.json missing or unparseable (or not v3): broken; newer: read
    # only; below v1: no such schema (v1 and v2 are read as v3)
    assert by["2026-11-25_010"]["why"] == "no scan.json"
    assert by["2026-11-26_002"]["why"].startswith("scan.json is not JSON (")
    assert by["2026-11-26_003"]["why"] == "scan.json rating is an unknown key"
    assert by["2026-11-26_004"]["why"] == "scan.json ppi is not a number"
    assert by["2026-11-26_008"]["why"] == \
        "scan.json has no schema (a whole number from 1)"
    for i in ("2026-11-25_010", "2026-11-26_002", "2026-11-26_003",
              "2026-11-26_004", "2026-11-26_008"):
        assert by[i]["state"] == "broken" and by[i]["frames"] == [], by[i]
    assert by["2026-11-26_006"]["state"] == "read-only"
    assert by["2026-11-26_006"]["why"] == (
        "made by a newer version of this page (scan schema 5, this page "
        "knows 4)")
    # nothing written, nothing changed by the open and the listing
    assert out["calls"] == {}
    assert out["after"] == out["before"]
    assert out["after"]["scans/2026-11-26_001/out/06.jpg"] == "edited by hand"
    # library.json: none (an empty folder, one of other things), newer,
    # broken (not JSON, another format, a key unknown, a type wrong, a
    # folder; scans a file); a folder gone throws
    st = out["states"]
    nl = {"state": "not-a-library", "why": "no library.json in this folder",
          "schema": 0}
    assert st["e"] == nl and st["j"] == nl
    assert st["n"]["state"] == "newer" and st["n"]["schema"] == 2
    assert st["b1"]["state"] == "broken" and \
        st["b1"]["why"].startswith("library.json is not JSON (")
    assert st["b2"]["why"] == 'library.json has no "format": "flextight-library"'
    assert st["b3"]["why"] == 'library.json has an unknown key "x"'
    assert st["b4"]["why"] == "library.json has no schema (a whole number " \
                              "from 1)"
    assert st["b5"]["why"] == "library.json is a folder, not a file"
    assert st["b6"]["why"] == "scans is a file, not a folder"
    assert all(st[k]["state"] == "broken" for k in
               ("b1", "b2", "b3", "b4", "b5", "b6"))
    assert st["g"]["thrown"] == "NotFoundError" and "gone" in st["g"]["said"]
    assert st["calls"] == {}
    # IndexedDB: the library's handle, nothing else (the old "share" gone)
    assert out["db"] == {"keys": ["library"], "same": True,
                         "state": "not-a-library"}
    # Create library here: scans/ and library.json; not twice, not in a
    # newer library
    cr = out["create"]
    assert cr["state"] == "library"
    assert cr["texts"] == {"library.json": '{\n  "format": '
                           '"flextight-library",\n  "schema": 1\n}\n'}
    assert cr["dirs"] == ["scans/"] and cr["calls"] == {"library.json": 1}
    assert cr["again"] == "this folder has a library.json already: " \
                          "nothing changed"
    assert cr["newer"] == cr["again"]
    assert cr["newerText"] == '{"format": "flextight-library", "schema": 2, ' \
                              '"more": 1}'
    # scan.json v4, strict: every key, none unknown, each of its type
    ck = out["check"]
    assert ck["valid"] == "" and ck["focus"] == "" and ck["codeNone"] == ""
    # v2 read as v4: main's (no dust: off everywhere) and the dust page's
    # own v2 (focus_checked: dropped, focus null, its dust kept)
    plain = [[False, False if n in (1, 4, 5, 6) else None]
             for n in range(1, 8)]
    assert json.loads(ck["fromV2"]) == [4, None, False, plain]
    assert json.loads(ck["fromDustV2"]) == [4, None, False,
                                            [[True, False]] + plain[1:]]
    # v3 read as v4: each JPEG's noise reduction its frame's (here none)
    off = {"nr_sensor": 0, "nr_chroma": 0, "nr_grain": 0, "sharpen": 0}
    assert json.loads(ck["fromV3"]) == [4, [off if n in (1, 4, 5, 6) else
                                            None for n in range(1, 8)]]
    assert ck["detail"] == "frames[0].out.detail.nr_chroma is missing"
    for k, v in {
        "missing": "frames[0].focus is missing",
        "unknown": "frames[0].raw.extra is an unknown key",
        "bytes": "frames[0].raw.bytes is not a whole number from 0",
        "up": "frames[0].raw.file is not a file in raw/",
        "hidden": "frames[0].raw.file is not a file in raw/",
        "sha": "frames[0].raw.sha256 is not 64 hex digits",
        "decision": 'frames[0].decision is not one of "pending", '
                    '"confirmed", "skipped"',
        "rotate": "frames[0].rotate is not one of 0, 90, 180, 270",
        "cmyd": "frames[0].cmyd does not hold 4",
        "created": "created is not a time YYYY-MM-DDTHH:MM:SS",
        "code": 'holder.code is not XXXX (hex), "none" or "unclear"',
        "twice": "frame 1 is there twice",
        "jpeg": "jpeg is not true or false",
        "frames": "frames is not a list",
        "thumb": "frames[0].out.thumb is not a file in out/thumbs/",
        "source": 'frames[0].focus.source is not one of "offset", '
                  '"check", "sweep", "search"'}.items():
        assert ck[k] == v, (k, ck[k])
    # scanName (Q1): one above the date's highest, any entry counted
    w = out["write"]
    assert w["state"] == "library"
    assert w["names"] == ["2026-11-26_009", "2026-11-25_011", "2026-11-27_001"]
    # never over a broken or newer scan.json, never an unfit scan
    assert w["broken"].startswith("scan 2026-11-26_002: not written: broken: "
                                  "scan.json is not JSON (")
    assert w["newer"] == ("scan 2026-11-26_006: not written: read only: made "
                          "by a newer version of this page (scan schema 5, "
                          "this page knows 4)")
    assert w["noJson"] == "scan 2026-11-25_010: not written: broken: no " \
                          "scan.json"
    assert w["unfit"] == "scan 2026-11-26_001: not written: ppi is not a " \
                         "number"
    assert w["untouched"] is True and w["refusedCalls"] == {}
    # a new scan: its folder with raw/ and out/thumbs/; the name not twice
    assert w["id"] == "2026-11-26_009" and w["made"] == "written"
    assert w["dirs"] == ["out/", "out/thumbs/", "raw/"]
    assert w["read"]["state"] == "ok" and w["read"]["scan"]["frames"][0]["n"] \
        == 1
    assert w["taken"] == "scan 2026-11-26_009: not written: the name is taken"
    # one chain: the five writes one after another, the last one's wins
    assert w["chain"] == ["written"] * 5 and w["last"] == "e"
    assert w["calls"] == 6 and w["peak"] == 1
    assert w["overBroken"].startswith("scan 2026-11-26_009: not written: "
                                      "broken: scan.json is not JSON (")
    assert w["brokenText"] == "{oops"
    assert w["closed"] == ("scan 2026-11-26_001: not written: no library "
                           "open for writing (card C)")


# the library's viewer (#lib, viewer.js) on a library made of ftdev's
# files: scan.json v3 as section 2 of the plan has it (+ the focus
# search, + dust removal), read as v4 (+ a JPEG's noise reduction)
def as_v1(scan):
    """a v3 scan as v1 wrote it (the peek's focus_checked, no strip focus,
    no dust removal): the page reads it as v3 (library.js scanFromV1,
    scanFromV2)"""
    s = json.loads(json.dumps(scan))
    s["schema"] = 1
    s["focus_checked"] = False
    del s["focus"]
    for f in s["frames"]:
        del f["dust"]
        if f["out"]:
            del f["out"]["dust"]
    return s


def v3_frame(n, **kw):
    f = {"n": n, "decision": "confirmed", "ppi": None, "peek": None,
         "name": "", "emulsion": None, "cmyd": [0, 0, 0, 0], "rotate": 0,
         "dust": False, "detail": dict(NR_ON),
         "focus": None, "raw": None, "failed": None, "out": None}
    f.update(kw)
    return f


def v3_raw(n, b, sha=None):
    return {"file": "raw/%02d.dng" % n, "bytes": len(b),
            "sha256": sha or hashlib.sha256(b).hexdigest(), "task": n,
            "boot": 1}


def v3_out(n, libft, cmyd=(0, 0, 0, 0), rotate=0):
    return {"file": "out/%02d.jpg" % n, "thumb": "out/thumbs/%02d.jpg" % n,
            "libft": libft, "stock": "generic-neg", "look": "",
            "cmyd": list(cmyd), "rotate": rotate, "dust": False}


# a frame's noise reduction on (libft ft_share_detail, scan.json's)
NR_ON = {"nr_sensor": 1, "nr_chroma": 2, "nr_grain": 0, "sharpen": 0}
# libft's version today (pinned: a wire literal, scan.json's)
LIBFT = "1.0.0-alpha1"
# the viewer's scans, newest first
VW_SCANS = ["2026-11-26_003", "2026-11-26_002", "2026-11-26_001"]


def viewer_library(tmp):
    """the libviewer run's library, made of ftdev's files (test_ftweb's
    made_scan in tmp/made: the preview's job and proxy, frames 1 and 2's
    DNGs and scan-time JPEGs; frame 2 clicked 3 -2 0 1 and turned 90)
    -> its folder:
      2026-11-26_001  frame 1 rendered by an older libft, 2 not rendered,
                      4 out of date (its JPEG's clicks), 5 raw missing, 6
                      raw changed (its size), 7 not scanned; a file it
                      does not name
      2026-11-26_002  frame 1 rendered, its raw one byte changed at the
                      same size; its scan.json v1 (read as v3)
      2026-11-26_003  a scan.json of schema 5 (newer)"""
    make("-C", FTWEB)
    make("-C", ROOT / "libft", "test/window_dump")
    made = tmp / "made"
    made.mkdir()
    base = made / "win" / "job_win01"
    base.parent.mkdir()
    subprocess.run([str(ROOT / "libft" / "test" / "window_dump"), str(base),
                    str(WIN_PPI)], check=True)
    job, proxy, quick, dngs, _ = made_scan(FTWEB / "ftdev", made, base)
    lib = tmp / "lib"
    put = {"library.json": b'{"format": "flextight-library", "schema": 1}\n'}
    d1, d2 = ((dngs / ("dng_frame%02d.dng" % n)).read_bytes() for n in (1, 2))
    q1 = (quick / "quick_frame01.jpg").read_bytes()
    t1 = (quick / "quick_frame01.thumb.jpg").read_bytes()
    text = job.read_text()

    def scan(frames):
        return {"schema": 3, "created": "2026-11-26T10:00:00",
                "versions": {"libft": "0.9.0", "sancho": "0.9.0"},
                "holder": {"choice": "auto", "type": "24x217",
                           "code": "770C", "note": ""},
                "ppi": 750, "jpeg": True, "stock": "generic-neg", "look": "",
                "proxy": "raw/strip.dng", "detected": text, "job": text,
                "focus": None, "frames": frames}
    a = "scans/2026-11-26_001/"
    put[a + "scan.json"] = json.dumps(scan([
        v3_frame(1, raw=v3_raw(1, d1), out=v3_out(1, "0.9.0")),
        v3_frame(2, cmyd=[3, -2, 0, 1], rotate=90, raw=v3_raw(2, d2)),
        v3_frame(4, raw=v3_raw(4, b"x" * 10),
                 out=v3_out(4, LIBFT, cmyd=(1, 0, 0, 0))),
        v3_frame(5, raw=v3_raw(5, b"x" * 10)),
        v3_frame(6, raw=v3_raw(6, b"x" * 10)),
        v3_frame(7, decision="pending")]), indent=2) + "\n"
    put.update({a + "raw/strip.dng": proxy.read_bytes(), a + "raw/01.dng": d1,
                a + "raw/02.dng": d2, a + "out/01.jpg": q1,
                a + "out/thumbs/01.jpg": t1, a + "raw/04.dng": b"x" * 10,
                a + "out/04.jpg": q1, a + "out/thumbs/04.jpg": t1,
                a + "raw/06.dng": b"x" * 12, a + "notes.txt": b"mine\n"})
    b = "scans/2026-11-26_002/"
    changed = bytearray(d1)
    changed[len(d1) // 2] ^= 0x01
    # its scan.json as v1 wrote it: read as v3 (library.js scanFromV1,
    # scanFromV2)
    put[b + "scan.json"] = json.dumps(as_v1(scan([
        v3_frame(1, raw=v3_raw(1, d1), out=v3_out(1, LIBFT))])), indent=2)
    put.update({b + "raw/strip.dng": proxy.read_bytes(),
                b + "raw/01.dng": bytes(changed), b + "out/01.jpg": q1,
                b + "out/thumbs/01.jpg": t1})
    c = "scans/2026-11-26_003/"
    put[c + "scan.json"] = json.dumps({"schema": 5, "anything": [1]})
    put[c + "out/thumbs/01.jpg"] = t1
    for path, data in put.items():
        f = lib / path
        f.parent.mkdir(parents=True, exist_ok=True)
        f.write_bytes(data.encode() if isinstance(data, str) else data)
    return lib


libviewer = run_fixture("libviewer", "libviewer", lib=viewer_library)


def frames_of(tiles, scan_id):
    """a viewer scan section's tiles by frame number"""
    return {f["n"]: f for f in next(t for t in tiles
                                    if t["id"] == scan_id)["frames"]}


def raw_reads(reads, path):
    """the reads of one library file (its path from the library) as
    (offset, bytes)"""
    return [(r[2], r[3]) for r in reads if r[1] == "lib/" + path]


@needs_chrome
def test_page_library_viewer(libviewer):
    """the library's viewer (#lib; plan C2): scans newest first, each
    frame's state from its files and recipe (rendered, not rendered, out
    of date, raw missing, raw changed, not scanned), thumbs only, no raw
    read to browse; Render: the raw twice, in bands of 64 rows (the
    frame's own balance measured, then printed) into out/ and scan.json
    (one render at a time): the picture ftdev --render makes; a raw
    edited at its size rendered as it is (no SHA-256 pass), a v1
    scan.json written back as v3; a deleted JPEG not rendered, rendered
    again: ftdev --render's picture; a newer scan.json read only,
    unchanged; a phone's width"""
    out, _, dl = libviewer
    made = dl.parent / "made"
    bw = out["browse"]
    assert bw["crumb"] == "library" and bw["nav"] == "03Library"
    assert [t["id"] for t in bw["tiles"]] == VW_SCANS
    f1 = frames_of(bw["tiles"], "2026-11-26_001")
    assert {n: (f["state"], f["act"], bool(f["img"]))
            for n, f in f1.items()} == {
        1: ("rendered", "Update look", True),
        2: ("not rendered", "Render", False),
        4: ("out of date", "Render", True),
        5: ("raw missing", "", False),
        6: ("raw changed", "", False),
        7: ("not scanned", "", False)}
    assert f1[1]["st"] == "rendered with libft 0.9.0 (today %s)" % LIBFT
    one = next(t for t in bw["tiles"] if t["id"] == "2026-11-26_001")
    assert "notes.txt" in one["unknown"]
    f2 = frames_of(bw["tiles"], "2026-11-26_002")
    assert (f2[1]["state"], f2[1]["act"]) == ("rendered", "Render again")
    newer = bw["tiles"][0]
    assert (newer["state"], newer["frames"]) == ("read-only", [])
    assert newer["note"] == ("read only: made by a newer version of this "
                             "page (scan schema 5, this page knows 4): "
                             "nothing is rendered or written here")
    # browsing reads library.json, the scan.json files and the thumbs
    # (shown), never a raw or a JPEG
    for how, path, _, _ in bw["reads"]:
        assert path.endswith(("/library.json", "/scan.json")) or \
            (how == "url" and "/out/thumbs/" in path), (how, path)
    assert sorted(r[1] for r in bw["reads"] if r[0] == "url") == [
        "lib/scans/2026-11-26_001/out/thumbs/01.jpg",
        "lib/scans/2026-11-26_001/out/thumbs/04.jpg",
        "lib/scans/2026-11-26_002/out/thumbs/01.jpg"]
    # a phone and a desk: no side scroll, tap targets
    for w in ("phone", "wide"):
        m = out["look"][w]
        assert m["sw"] <= m["iw"] and m["btn"] >= 44, (w, m)
    assert (dl / "library-390.png").stat().st_size > 0

    # Render frame 2: the buttons held while it runs (one at a time)
    r2 = out["r2"]
    assert r2["during"] == ["2026-11-26_001/2", True]
    t2 = frames_of(r2["tiles"], "2026-11-26_001")[2]
    assert (t2["state"], t2["act"]) == ("rendered", "Render again")
    assert t2["say"] == "rendered out/02.jpg with libft " + LIBFT
    jpg = base64.b64decode(r2["jpg"])
    thumb = base64.b64decode(r2["thumb"])
    assert t2["img"] == "%dx%d" % jpeg_size(thumb)
    want = json.loads((dl.parent / "lib" / "scans" / "2026-11-26_001" /
                       "scan.json").read_text())
    # read as v4 and written back as v4: each v3 JPEG's noise reduction
    # its frame's (library.js scanFromV3)
    want["schema"] = 4
    for f in want["frames"]:
        if f["out"] is not None:
            f["out"]["detail"] = dict(f["detail"])
    by_frame(want)[2]["out"] = {"file": "out/02.jpg",
                                "thumb": "out/thumbs/02.jpg",
                                "libft": LIBFT, "stock": "generic-neg",
                                "look": "", "cmyd": [3, -2, 0, 1],
                                "rotate": 90, "dust": False,
                                "detail": dict(NR_ON)}
    assert json.loads(r2["scan"]) == want
    # the picture ftdev --render makes of the same files and recipe
    pr = made / "viewer.print"
    pr.write_text("emulsion = generic-neg\n\n[frame 2]\ncmyd = 3 -2 0 1\n"
                  "rotate = 90\n")
    dng2 = made / "d" / "dng" / "dng_frame02.dng"
    ref, r = render_run(FTWEB / "ftdev", dng2, made / "strip.dng", pr, 2,
                        made / "ref", "--job", made / "job.txt", "--thumb",
                        512)
    assert ref is not None, r.stderr
    same_picture(jpg, ref)
    same_picture(thumb, (made / "ref" / "render_frame02.thumb.jpg")
                 .read_bytes())
    # (not the scan-time JPEG's pixels: its balance is its preview
    # crop's, and the fixture's preview frames are other pictures)
    # what it read: the raw's header, then its rows in bands of 64 from
    # the first, twice (measured, then printed); the proxy
    def header_and_bands(b):
        w, h, rows = dng_pixels(b)
        data, rb = len(b) - len(rows), w * 6
        bands = [(data + k, min(64 * rb, h * rb - k))
                 for k in range(0, h * rb, 64 * rb)]
        return [(0, 262144)] + bands + bands
    reads = raw_reads(r2["reads"], "scans/2026-11-26_001/raw/02.dng")
    assert reads == header_and_bands(dng2.read_bytes())
    assert raw_reads(r2["reads"], "scans/2026-11-26_001/raw/strip.dng") == \
        [(0, (made / "strip.dng").stat().st_size)]
    assert {r[1] for r in r2["reads"] if "/raw/" in r[1]} == {
        "lib/scans/2026-11-26_001/raw/02.dng",
        "lib/scans/2026-11-26_001/raw/strip.dng"}

    # a raw edited at its size (its scan.json v1): its bytes are not
    # checked, it renders as it is now; scan.json back as v3
    ed = out["edited"]
    t = frames_of(ed["tiles"], "2026-11-26_002")[1]
    assert (t["state"], t["act"]) == ("rendered", "Render again"), t
    assert t["say"] == "rendered out/01.jpg with libft " + LIBFT, t["say"]
    assert raw_reads(ed["reads"], "scans/2026-11-26_002/raw/01.dng") == \
        header_and_bands((made / "d" / "dng" / "dng_frame01.dng").read_bytes())
    sc2 = json.loads(ed["scan"])
    assert sc2["schema"] == 4 and by_frame(sc2)[1]["dust"] is False
    assert by_frame(sc2)[1]["out"]["dust"] is False
    assert by_frame(sc2)[1]["out"]["detail"] == NR_ON
    assert sorted(k for k in ed["calls"] if "2026-11-26_002" in k) == [
        "scans/2026-11-26_002/" + p
        for p in ("out/01.jpg", "out/thumbs/01.jpg", "scan.json")]

    # out/01.jpg deleted: not rendered; Render: back, ftdev --render's
    bk = out["back"]
    g = frames_of(bk["gone"], "2026-11-26_001")[1]
    assert (g["state"], g["act"], g["img"]) == ("not rendered", "Render", "")
    t = frames_of(bk["tiles"], "2026-11-26_001")[1]
    assert (t["state"], t["act"]) == ("rendered", "Render again") and t["img"]
    assert by_frame(json.loads(bk["scan"]))[1]["out"] == {
        "file": "out/01.jpg", "thumb": "out/thumbs/01.jpg", "libft": LIBFT,
        "stock": "generic-neg", "look": "", "cmyd": [0, 0, 0, 0],
        "rotate": 0, "dust": False, "detail": NR_ON}
    pr1 = made / "viewer1.print"
    pr1.write_text("emulsion = generic-neg\n")
    ref1, r = render_run(FTWEB / "ftdev", made / "d" / "dng" /
                         "dng_frame01.dng", made / "strip.dng", pr1, 1,
                         made / "ref1", "--job", made / "job.txt")
    assert ref1 is not None, r.stderr
    same_picture(base64.b64decode(bk["jpg"]), ref1)

    # the newer scan: unchanged; the run wrote 001's frame 1 and 2 and
    # 002's frame 1 (files and scan.json), nothing else
    assert out["newer"] == out["newerBefore"]
    assert sorted(out["calls"]) == ["scans/2026-11-26_001/" + p for p in (
        "out/01.jpg", "out/02.jpg", "out/thumbs/01.jpg", "out/thumbs/02.jpg",
        "scan.json")] + ["scans/2026-11-26_002/" + p for p in (
            "out/01.jpg", "out/thumbs/01.jpg", "scan.json")]


def check_live_jpeg(jpg):
    """a whole baseline JPEG with its EXIF Orientation (decision 17:
    rows in scan order, the turn in the tag)"""
    assert jpg[:2] == b"\xff\xd8" and jpg[-2:] == b"\xff\xd9"
    assert exif_orientation(jpg) in (2, 4, 5, 7)
    w, h = jpeg_size(jpg)
    assert w > 100 and h > 100


# dust removal on the preview (pytest -m dust, FT_TEST_GPU=1: on the GPU)
dustpv = run_fixture("dustpv", "dustpv")


@needs_chrome
@pytest.mark.dust
@pytest.mark.skipif(os.environ.get("FT_TEST_GPU") != "1",
                    reason="dust.js refuses a CPU adapter: FT_TEST_GPU=1")
def test_page_dust_preview(dustpv):
    """a frame's Dust removal box on the preview: ticked, the frame
    prints from its cleaned copy (dust.js on the GPU, the engine's
    previewDusted), the line under the boxes says on which GPU (never a
    CPU adapter) and scan.json's frames[].dust is true; unticked, it
    prints as scanned, the line empty, frames[].dust false"""
    out, _, _ = dustpv
    assert out["before"] is False
    print("dust on the preview:", out["on"]["ms"] - out["t0"], "ms on",
          out["on"]["gpu"])
    assert (out["on"]["box"], out["on"]["err"]) == (True, "")
    assert out["on"]["gpu"] and "swiftshader" not in out["on"]["gpu"].lower()
    assert out["on"]["said"].startswith("dust removal: off the preview on " +
                                        out["on"]["gpu"]), out["on"]["said"]
    assert out["off"] == {"box": False, "said": ""}


# the window's last line and END held back (the gate) until the live
# JPEG is written: its frames' JPEGs close while its data still comes
folder = run_fixture("folder", "folder", gate="window", end_gate=True)


@needs_chrome
def test_page_folder_writer(folder):
    """card C's library (one scan path): frame 1's raw/01.dng, out/01.jpg
    and its thumb out/thumbs/01.jpg written while its window scanned
    (there before its data ended, each in several writes), the DNG the
    JPEG's size and Orientation, linear 16-bit, its description; no file
    beside an image (the print's text is the JPEG's comment); the scan's
    scan.json checked against v3 field by field (the DNG's size and
    SHA-256 the file's), raw/strip.dng the strip's proxy (71 x 512); the
    window's lines through a small spool; without the folder API SCAN is
    off and said. No download anywhere."""
    out, box, dl = folder
    s = out["strip"]
    at = "scans/%s/" % s
    lv = out["live"]
    assert lv["said"] == "wrote %s/raw/01.dng, out/01.jpg and its thumb" % s, \
        lv["said"]
    assert list(lv["files"]) == scan_files(s, ["01"]), list(lv["files"])
    for f in ("raw/01.dng", "out/01.jpg"):
        assert lv["closed"][at + f] is True, lv["closed"]
        assert lv["calls"][at + f] > 2, lv["calls"]
    assert lv["aborts"] == 0
    live = base64.b64decode(out["liveJpeg"])
    check_live_jpeg(live)
    assert len(live) == lv["files"][at + "out/01.jpg"]["size"]
    assert "cmyd=" in jpeg_comment(live)
    # the thumb: the JPEG scaled to its long edge (512 px, never up), the
    # same Orientation, no comment
    thumb = base64.b64decode(out["liveThumb"])
    assert thumb[:2] == b"\xff\xd8" and thumb[-2:] == b"\xff\xd9"
    assert len(thumb) == lv["files"][at + "out/thumbs/01.jpg"]["size"]
    tw, th = jpeg_size(thumb)
    jw, jh = jpeg_size(live)
    assert max(tw, th) == min(512, max(jw, jh)) and (tw > th) == (jw > jh)
    assert exif_orientation(thumb) == exif_orientation(live)
    assert jpeg_comment(thumb) == ""
    # the DNG: the JPEG's pixel size and Orientation, linear 16-bit, the
    # description's frame (plan decisions U2, U4)
    dng = base64.b64decode(out["liveDng"])
    assert len(dng) == lv["files"][at + "raw/01.dng"]["size"]
    w, h, _ = dng_pixels(dng)
    assert (w, h) == jpeg_size(live)
    t = dng_tags(dng)
    assert t[274][2] == exif_orientation(live)
    assert t[262][2] == 34892 and t[258][1] == 3
    desc = dng[t[270][2]:t[270][2] + t[270][1] - 1].decode()
    assert desc.startswith("holder=24x217 ppi="), desc
    assert (" scan=%s " % s) in desc and desc.endswith(" frame=1"), desc
    # the strip's proxy: a linear 16-bit DNG, 512 along by 71 across
    proxy = base64.b64decode(out["proxy"])
    assert len(proxy) == lv["files"][at + "raw/strip.dng"]["size"]
    pt = dng_tags(proxy)
    assert pt[262][2] == 34892 and pt[258][1] == 3
    assert sorted(dng_pixels(proxy)[:2]) == [71, 512], dng_pixels(proxy)[:2]
    # scan.json as the page wrote it (plan section 2, v4), field by field
    sc = out["scan"]
    assert json.loads(lv["files"][at + "scan.json"]["text"]) == sc
    assert list(sc) == ["schema", "created", "versions", "holder", "ppi",
                        "jpeg", "stock", "look", "proxy", "detected", "job",
                        "focus", "frames"], list(sc)
    assert sc["schema"] == 4
    assert re.fullmatch(r"\d{4}-\d\d-\d\dT\d\d:\d\d:\d\d", sc["created"])
    assert sc["created"][:10] == s[:10]
    assert sc["versions"] == out["versions"]
    assert sc["holder"] == HOLDER_AFTER, sc["holder"]
    assert (sc["ppi"], sc["jpeg"], sc["stock"], sc["look"]) == \
        (525, True, "generic-neg", "")
    assert sc["proxy"] == "raw/strip.dng"
    assert re.findall(r"^\[frame (\d+)\]", sc["detected"], re.M) == \
        [str(n) for n in range(1, 7)]
    assert re.findall(r"^\[frame (\d+)\]", sc["job"], re.M) == \
        [str(n) for n in range(1, 7)]
    # the peek switch on, frame 1's window searched (nothing in the
    # map): the strip's measured frames hold it
    assert re.search(r"(?m)^frame 1 = ", sc["focus"]), sc["focus"]
    fr = by_frame(sc)
    assert sorted(fr) == [1, 2, 3, 4, 5, 6]
    win = out["task"]
    for n, f in fr.items():
        assert list(f) == ["n", "decision", "ppi", "peek", "name",
                           "emulsion", "cmyd", "rotate", "dust", "detail",
                           "focus", "raw", "failed", "out"], list(f)
        assert f["dust"] is False, f
        assert (f["decision"], f["ppi"], f["peek"], f["name"],
                f["emulsion"], f["cmyd"], f["rotate"], f["failed"]) == \
            ({1: "confirmed", 6: "pending"}.get(n, "skipped"), 525, 1, "",
             None, [0, 0, 0, 0], 0, None), f
        assert f["detail"] == NR_ON
        if n != 1:
            assert (f["focus"], f["raw"], f["out"]) == (None, None, None), f
    f1 = fr[1]
    fo = f1["focus"]
    assert (fo["offset"], fo["scale"], fo["source"]) == \
        (win["offset"], win["ppi"] * win["bin"], "search"), fo
    assert isinstance(fo["offset"], int) and fo["sweep"] == win["sweep"]
    assert re.match(r"sharp=", fo["stats"]), fo
    assert f1["raw"] == {"file": "raw/01.dng", "bytes": len(dng),
                         "sha256": hashlib.sha256(dng).hexdigest(),
                         "task": win["id"], "boot": win["boot"]}, f1["raw"]
    assert f1["out"] == {"file": "out/01.jpg", "thumb": "out/thumbs/01.jpg",
                         "libft": sc["versions"]["libft"],
                         "stock": "generic-neg", "look": "",
                         "cmyd": [0, 0, 0, 0], "rotate": 0,
                         "dust": False, "detail": NR_ON}, f1["out"]
    # the spool (stream.js, cap 64 KB here): the window's lines never
    # kept on the page; its acks held at the cap and the scan went on as
    # the writer drained (said in #qsw); its file gone once the frame
    # closed, the preview's kept
    sp = out["spool"]
    assert sp["keep"] == [False], sp["keep"]
    assert any(full for _, full in sp["said"]), sp["said"]
    assert any(b < 64 << 10 for b, _ in sp["said"]), sp["said"]
    assert any("spool full, the scanner waits on the folder" in t
               for t in sp["qsw"]), sp["qsw"]
    assert not any(f.startswith(sp["win"] + "@") for f in sp["opfs"]), sp
    assert any(f.startswith("strip@") for f in sp["opfs"]), sp["opfs"]
    # Firefox / iOS: no folder API -> SCAN off, said in card C
    assert "no folder write API" in out["noapi"]["said"], out["noapi"]
    assert out["noapi"]["disabled"] is True
    # no `<a download>` anywhere: the download directory stays empty
    assert list(dl.iterdir()) == []


# the window held a quarter in (the box's slow Wi-Fi): Stop lands
# mid-frame
livestop = run_fixture("livestop", "livestop", gate="window", gate_at=0.25)


@needs_chrome
def test_page_live_stop_leaves_no_file(livestop):
    """Stop while frame 1's files are being written into the library:
    the writables aborted, the entries removed, said (rule 9), the frame
    failed in scan.json; the scan's own files stay"""
    out, _, dl = livestop
    s = out["strip"]
    at = out["stopped"]["base"]
    assert at + "raw/01.dng" in out["mid"]["files"], out["mid"]
    assert at + "out/01.jpg" in out["mid"]["files"], out["mid"]
    assert "writing %s/raw/01.dng" % s in out["mid"]["said"]
    st = out["stopped"]
    assert "frame 1: stopped: nothing kept" in st["said"], st["said"]
    assert list(st["files"]) == scan_files(s, []), st["files"]
    f1 = by_frame(out["scan"])[1]
    assert (f1["raw"], f1["out"], f1["failed"]) == (None, None, "stopped")
    assert st["aborts"] >= 1
    assert all(t[1] != "done" for t in st["tasks"]), st["tasks"]
    assert list(dl.iterdir()) == []


qsswitch = run_fixture("qsswitch", "qsswitch", gate="window",
                      gate_at=0.25)


@needs_chrome
def test_page_live_switch_while_opening(qsswitch):
    """another strip opened while frame 1's files open (its dngBegin
    under way): no file left in the folder, and the engine's frame 1
    opens again later (the handle let go)"""
    out, _, dl = qsswitch
    # a frame's files: raw/ and out/ but the strip's proxy
    frame_files = lambda fs: [n for n in fs if re.search(
        r"/(raw/\d\d(_\d+)?\.dng|out/(thumbs/)?\d\d(_\d+)?\.jpg)$", n)]
    assert frame_files(out["away"]["files"]) == [], out["away"]
    assert frame_files(out["files"]) == [], out["files"]
    assert out["probe"] == "ok", out["probe"]
    assert list(dl.iterdir()) == []


def rgb(h):
    return "rgb(%d, %d, %d)" % tuple(int(h[i:i + 2], 16) for i in (1, 3, 5))


@needs_chrome
def test_page_look(landing):
    """the visual design at 1280 and 390 wide: no side scroll, paper
    shell, the rail a row on a phone, tap targets >= 44 px, the large
    view on the bed, the state tag in its state's colour, the stripes
    still under reduced motion; screenshots in the download dir"""
    o, _, dl = landing
    out = o["look"]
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


caledge = run_fixture("caledge", "edge",
                      rule=crop_amps({k: 100 * k for k in range(1, 9)}))


@needs_chrome
def test_page_calibration_edge(caledge):
    """rule (a), spec 10: a search still rising at the end of its reach:
    "focus calibration required at <scale>" (never blocking: the window
    is not scanned, frame 1 is to retry); nothing stored (the map's
    header alone: its four lines, no cell line since D5)"""
    out, box, _ = caledge
    b = bucket(out["body"]["window"])
    assert ("focus calibration required at %d: no peak inside the sweep's "
            "reach" % b) in out["fmw"]
    assert out["map"].count("\n") == 4
    assert out["state1"] == "retry"


RUNS["races"] = dict(mode="races")


@pytest.fixture(scope="module")
def races(pages):
    return pages.get("races")[0]


@needs_chrome
def test_page_frames_undo_races(races):
    """edits, undos and redos fired back to back (each scan.json write
    held 600 ms): one snapshot per edit, the scan.json written the job
    the last edit made, a double Ctrl+Z two steps, a save pending at a
    scan change kept to its scan, and flushed before review() reads the
    scan back (the stack itself tab memory: plan Q3)"""
    out = races
    up0 = out["up0"]
    # two quick adds: two entries, each its own snapshot
    assert out["adds"] == [up0 + 2, True], out
    # the save after the edits: scan.json has the second add's job
    assert out["addState"] == [True, up0 + 2], out
    # two undos: back to before both adds, both entries on the redo stack
    assert out["undo2"] == [out["s0"], "%d/2" % up0], out
    assert out["redo2"] == [out["s2"], "%d/0" % (up0 + 2)], out
    assert out["redoState"] == [True, up0 + 2], out
    # the pending save went to its own scan, none to the other
    assert out["other"] is None, out
    assert out["own"] == "%d/1" % (up0 + 1), out
    assert out["ownState"] == [True, up0 + 1], out
    # review() flushed the save first: the scan read back has the last
    # undo's frames; the stack starts empty
    assert out["flush"][0] is True and out["flush"][1] == "0/0", out


# the preview held mid-stream (and its first open dropped, not_yet): it
# is still open when the mode starts
RUNS["edits2"] = dict(mode="edits2", rule=not_yet, gate="preview")


@pytest.fixture(scope="module")
def edits2(pages):
    return pages.get("edits2")[0]


@needs_chrome
def test_page_frames_more(edits2):
    """the edits mode's gaps: every op refused while the preview streams;
    Ctrl-Z and Ctrl-Shift-Z in both presets; a split's new frame keeps its
    C+2 through undo and redo (page, engine, scan.json, #keys);
    the selection after an undo and a merge; after a reload nothing to
    undo (the stack was tab memory: plan Q3), then split and merge; a
    queued frame's split refused; an undo over a frame done since the
    entry refused, one over a frame done before it allowed"""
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
    assert r["shown"] == "+2,0,0,0", r
    assert r["file"]["cmyd"] == [2, 0, 0, 0], r["file"]
    # 7 merged into 4 (the lower number): the selection follows to 4
    assert out["mergeSel"] == 4, out
    # a gone selection: click, reset and turn sent nothing (7's C+2 kept)
    assert out["guard"] == [2, 0, 0, 0], out
    # the merged part's entry left the scan with it (no file of its own)
    assert made not in by_frame(out["merged"]), out["merged"]["frames"]
    # after the reload nothing to undo: the merge stays
    u = out["reloadUndo"]
    assert made not in u["n"] and len(u["n"]) == 6, u
    assert u["said"] == "nothing to undo" and u["stacks"] == "0/0", u
    e = out["reloadEdits"]
    assert e["made"] == 8 and 8 not in e["n"] and 5 in e["n"], e
    msg, count = out["queuedSplit"]
    assert "frame 1 is in the job" in msg and count == 6, out["queuedSplit"]
    assert out["doneRefused"] == \
        "frame 1 is done since: undo would change it", out
    assert out["doneAllowed"][1] is True, out["doneAllowed"]
    assert "since" not in out["doneAllowed"][0], out["doneAllowed"]


def stall_lines(box):
    """each scan's waits on the page (ftwebd's stall log), in order:
    [(count, total ms, longest ms)]"""
    log = (box / "ftwebd.out").read_text(errors="replace")
    return [tuple(map(int, m)) for m in re.findall(
        r"data: scanner waited for the page (\d+)x, (\d+) ms in all, "
        r"longest (\d+) ms", log)]


slowfolder = run_fixture("slowfolder", "slowfolder")


@needs_chrome
def test_page_spool_absorbs_a_slow_folder(slowfolder):
    """the spool (spec S2, rule 8): a folder taking 300 ms a write.
    Window {1} under the spool's cap: the scanner does not wait on the
    folder (the backlog grows, never full); window {6} with the cap at
    64 KB: the acks held at it, the scanner waits as the writer drains,
    said full. The JPEG box off: the DNGs alone (rule 3), whole"""
    out, box, _ = slowfolder
    s = out["strip"]
    assert out["files"] == scan_files(s, ["01", "06"], jpeg=False), \
        out["files"]
    assert all(out["sizes"][f] > 0 for f in out["files"])
    waits = stall_lines(box)
    # the preview, window {1}, window {6}
    assert len(waits) == 3, waits
    # (count, total ms, longest ms): window {1} only the page's usual
    # short waits (no ack held); window {6} held seconds on the folder
    assert waits[1][2] < 500, waits
    assert waits[2][2] >= 500 and waits[2][1] > 5 * waits[1][1], waits
    assert not any(full for _, full in out["spool1"]), out["spool1"]
    assert any(full for _, full in out["spool6"]), out["spool6"]


short = run_fixture("short", "short",
                    env={"FTWEBD_FAKE_SHORT_SCAN": "2:300"})


@needs_chrome
def test_page_short_scan_leaves_nothing(short):
    """rule 9: frame 1's window ends short (the scanner stopped after
    300 lines): its files aborted, none left in the library (the scan's
    own stay), failed in scan.json, the frame not written; its spool
    removed (S4)"""
    out, box, _ = short
    s = out["strip"]
    assert out["state"] == "failed", out["state"]
    assert list(out["files"]) == scan_files(s, []), out["files"]
    assert 1 not in out["landed"]
    fr = by_frame(out["scan"])
    assert (fr[1]["raw"], fr[1]["out"]) == (None, None), fr[1]
    assert fr[1]["failed"], fr[1]
    assert not [f for f in fr.values() if f["raw"] or f["out"]]
    assert not [f for f in out["opfs"] if f.startswith(out["win"] + "@")]


# window {6} held a quarter in: the reload lands while it scans
recover = run_fixture("recover", "recover", gate="window", gate_at=0.25)


@needs_chrome
def test_page_recovers_per_record_then_per_frame(recover):
    """rule 6: the page reloaded while window {6} scans goes on from
    that window's spool: the same task, pulled on from its count (no
    stop, no rescan), frame 6 written, frame 1 not written again (U12),
    only once the folder's permission is allowed again (U21).
    Then with the preview's spool gone and frame 3 confirmed but not
    queued, a reload scans the preview again for the screen, keeps the
    frames (raw/strip.dng not rewritten; frame 3's JPEG takes its own
    balance from that preview), and queues frame 3 alone (U11, U13).
    Frame 4, its DNG failed last in scan.json, stays on retry, not
    queued; frame 5, written in scan.json, is done"""
    out, box, _ = recover
    s = out["strip"]
    w6 = [t for t in out["before"]["tasks"] if t[2] == [6]]
    assert len(w6) == 1 and w6[0][1] == "running", out["before"]
    after = [t for t in out["after"]["tasks"] if t[2] == [6]]
    assert after == [[w6[0][0], "done", [6], w6[0][3]]], out["after"]
    # pulled on from the spool's count after the reload
    opens = [int(m.group(2)) for m in map(DATA.match, out["heads"])
             if m and m.group(1) == str(w6[0][0])]
    assert len(opens) >= 2 and opens[0] == 0 and opens[-1] > 0, opens
    # U21: nothing written before the folder's click, then all of it
    assert out["asked"] == [0, 0, 0], out["asked"]
    assert out["after"]["requested"] == 1 and out["after"]["alw"] is True
    # the library's files carried over the reload (frame 1's not written
    # again: only frame 6's since, and the scan's scan.json)
    at = "scans/%s/" % s
    frame = lambda b: [at + "raw/%s.dng" % b, at + "out/%s.jpg" % b,
                       at + "out/thumbs/%s.jpg" % b]
    assert out["after"]["files"] == scan_files(s, ["01", "06"]), out["after"]
    assert out["after"]["calls"] == sorted(frame("06") + [at + "scan.json"]), \
        out["after"]
    assert sorted(out["after"]["landed"]) == [1, 6]
    # per frame: a second preview, the frames kept, frame 3 alone
    a = out["again"]
    assert len(a["previews"]) == 1 and a["previews"][0][1] == "done"
    assert a["nf"] == 6
    assert re.findall(r"window = .*", a["job"]) == \
        re.findall(r"window = .*", out["before"]["job"])
    assert a["files"] == scan_files(s, ["01", "03", "06"]), a["files"]
    # frame 3's files and scan.json; raw/strip.dng not written again
    assert a["calls"] == sorted(frame("03") + [at + "scan.json"]), a["calls"]
    # frame 3's JPEG printed (its own balance, its frame line)
    assert "\nframe=3\n" in "\n" + jpeg_comment(base64.b64decode(a["jpg3"]))
    assert sorted(a["landed"]) == [1, 3, 5, 6]
    shares = [t[2] for t in a["tasks"]]
    assert shares.count([1]) == 1 and shares.count([6]) == 1 and \
        shares.count([3]) == 1, a["tasks"]
    assert a["st45"] == ["retry", "done"], a
    assert a["q45"] == [False, False], a
    assert not [t for t in shares if 4 in t or 5 in t], a["tasks"]
