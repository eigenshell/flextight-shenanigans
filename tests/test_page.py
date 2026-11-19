# SPDX-License-Identifier: GPL-2.0-or-later
"""The web page (quixote/www) end to end in a headless Chromium against
ftwebd on its fake scanner (ftwebd_fake): the session, one task per
window, the focus sweeps the page answers, the viewer, take over and
restart from failed; the JPEGs it writes to the picked folder are ftdev
cut + ftdev print --roll's, byte for byte. One Chromium for the module
(page_e2e.mjs as a driver), each run in a fresh browser context; a
run serves every test whose steps fit one strip (a module fixture).
The runs the selected tests need all start with the module, JOBS at
once in the one Chromium (each its own ftwebd_fake, proxy and files);
each test waits for its run only. The
engine itself (and its wasm, byte for byte) is tests/test_ftweb.py's.
Skipped without the wasi-sdk, node >= 22 (and Chromium)."""
import base64
import json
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

from tests.test_ftweb import (FTWEB, NODE, PPIS, WASI_SDK, dof95,
                               exif_orientation, jpeg_size, make)
from tests.test_ftwebd import Server

ROOT = Path(__file__).resolve().parent.parent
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
    waited a MB; emit(record bytes) passes one on. The gates (a file the
    driver removes once it has seen what it waits for; at most 60 s):
    r["gate"] holds the stream (crop 0, the preview or the window) once
    r["gate_at"] of its HEADER's lines came, r["end_gate"] its last
    line and END"""

    def __init__(self, r, emit):
        self.r, self.emit = r, emit
        self.amp, self.at, self.sent, self.mb = None, 0, 0, 0
        # late_end / end_gate: each image line held until the next record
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
        elif t == 5 and (r.get("late_end") or r.get("end_gate")):
            m = re.match(rb"crop=(\d+)", body)
            k = int(m.group(1)) if m else 0
            time.sleep((r.get("late_end") or {}).get(k, 0))
            if k == 0:
                self.wait(r.get("end_gate"))
        elif t == 4 and self.crop == 0 and self.gate_line is not None:
            self.lines += 1
            if self.lines == self.gate_line:
                self.wait(r["gate"])
        elif t == 4 and self.amp is not None:
            body = crop_bytes(len(body), self.amp, self.at)
            self.at += len(body) // 2
        rec = struct.pack("<BII", t, i, len(body)) + body
        if (r.get("late_end") or r.get("end_gate")) and t == 4:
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
             args=(), gate=None, gate_at=0.5, end_gate=False):
    """the page in Chromium (page_e2e.mjs, mode) against ftwebd_fake,
    whose scans read the synthetic preview's raw (FTIO_FAKE_IMAGE), through
    the proxy: rule first, then the gate (gate: "preview" or "window": that stream held at gate_at of
    its lines, or with end_gate before its last line, until the driver
    removes the gate file: only where a test acts while it still
    streams) and (crops) the focus crops' peak"""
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
    drv = pages.driver()
    try:
        r = drv.run({"url": "http://127.0.0.1:%d/" % px.port, "dl": str(dl),
                     "mode": mode, "hold": str(hold), "gate": str(gf)})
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


def ledger_line(ledger, name):
    return next(l for l in ledger.splitlines() if " name=%s " % name in l)


needs_chrome = pytest.mark.skipif(CHROME is None, reason="needs Chromium")


def broken(px, head):
    """the first window's first data GET (its stream from 0) cut after
    3 MB, the next (the resume) dropped unanswered; the rest through"""
    if not is_window(px, head):
        return None
    px.n = getattr(px, "n", 0) + 1
    n = {1: 3 << 20, 2: 0}.get(px.n)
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


@needs_chrome
def test_page_resumes_a_broken_transfer(full):
    """the box's Wi-Fi breaks while the page pulls a window (hundreds
    of MB at ~100 KB/s on the box): the page goes on from the records it
    has (GET from its count, none twice), and its prints are the CLI's as
    before (the full run's: check_end_to_end in test_page_end_to_end)"""
    _, out, _, _ = full
    assert [n for _, n in out["cut"]] == [3 << 20, 0]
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
    its decision and click re-attached by number; the preview's end: six
    frames, strip.job the page's, strip.preview.job the stream's (none
    before the end)"""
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
    assert not list((box / "strips" / out["strip"]).glob("*.raw*"))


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


lostwin = run_fixture("lostwin", "fail", rule=lost)


@needs_chrome
def test_page_lost_window_does_not_wedge(lostwin):
    """a window whose data cannot be pulled: said, by name and how far
    it got; no rescan started for it; every retry gone, the page stops
    its task (the box keeps no data for it to land later)"""
    out, box, dl = lostwin
    assert out["cut"] and all(n == 0 for _, n in out["cut"])
    assert re.match(r"w01_h[0-9a-f]{8}: data stream lost at 0 MB after 10 retries: ", out["bad"]), \
        out["bad"]
    assert out["landedFail"] == [] and out["landed"] == []
    assert not out["restarted"]
    assert out["said"].endswith(": the task is stopped"), out["said"]
    assert out["state"] == [["stopped", "deleted"]]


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
    # B4: every live chunk moved to the worker (detached), not copied
    feeds, detached = out["feeds"]
    assert feeds >= 1 and detached == feeds, out["feeds"]


# the half JPEG is out["halfJpeg"]
edits = run_fixture("edits", "edits")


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


RUNS["speed"] = dict(mode="speed")


@pytest.fixture(scope="module")
def speed(pages):
    return pages.get("speed")[0]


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
    assert out["holder"].startswith("Autodetect")
    assert out["recent"] == "coming soon"
    assert re.fullmatch(r"[0-9a-f]{32}", out["token"])
    # read while the preview streams: the holder still auto (strip.scan
    # gets the one the barcode names after the kept preview)
    # the 1220 button picks 1220; the test then picks 525 (pickRes, the
    # optics' lowest, no button) so its windows scan fast
    assert out["picked"] == [1220, "1220"]
    assert re.match(r"type = quick\nppi = 525\nholder = (auto|24x217)\n"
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
    assert t1["body"]["window"]["ppi"] == t2["body"]["window"]["ppi"] > 525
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


# the output rows, the landing without a holder, then the look: one
# page, each its own navigation
landing = run_fixture("landing", "landing")


@needs_chrome
def test_page_no_holder_blocks_planning(landing):
    """no holder id picked: SCAN refused, no strip made (spec: planning
    is blocked)"""
    out = landing[0]["noholder"]
    assert out["said"] == ("pick the holder id (the focus map needs it: "
                           "planning is blocked)")
    assert out["before"] == out["after"] == 0
    assert out["hash"] == ""


def crop_amps(table):
    """the proxy passes focus crop k with amplitude table[k]"""
    def rule(px, head):
        return [("recs", {"amp": table})] if DATA.match(head) else None
    return rule


mapok = run_fixture("mapok", "mapok",
                    rule=crop_amps({1: 100, 2: 300, 3: 100}))


@needs_chrome
def test_page_check_in_spec(mapok):
    """spec 2026-11-16 rule 2: the peek switch on, the strip's first
    window's holder + bucket has an offset (0): a 3-crop check around it;
    the peak in the middle: in spec: its peak the offset, conf + 1 (3 ->
    4), the window scanned there, no further crops"""
    out, box, _ = mapok
    seed, s = out["seed"], out["seed"]["step"]
    assert out["body"]["focus"]["sweep"] == [-s, 0, s]
    assert re.search(r"^24x217-a %d offset 0 4 \d{8}$" % seed["bucket"],
                     out["map"], re.M), out["map"]
    assert 3 in out["crops"] and 4 not in out["crops"]
    assert re.search(r" offset=0 .*result=done",
                     ledger_line(out["ledger"], out["body"]["name"]))
    assert "checked = 1\n" in out["focusFile"]
    assert "\nsource = check\n" in out["focusFile"]


mapsweep = run_fixture("mapsweep", "mapsweep")


@needs_chrome
def test_page_check_out_of_spec_sweeps(mapsweep):
    """the check's crops rise to its end: out of spec, the page asks;
    "Sweep and update": the 5-crop sweep's offsets not yet scanned (-2
    and +2 steps), then one follow-up past the end (+3, +4 steps: 7
    crops, 8 at most); the peak (crop 6, +3 steps) overwrites the offset
    with conf 1 and the window scans there"""
    out, box, _ = mapsweep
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


def late_check_end(px, head):
    """the check's last crop's (3) END 8 s late"""
    return [("recs", {"late_end": {3: 8}})] if DATA.match(head) else None


# "Sweep and update" with the offset off the zero grid, the check's last
# crop late (test_page_check_countdown_counts_from_the_wait)
sweepn = run_fixture("sweepn", "mapsweepn", rule=late_check_end)


@needs_chrome
def test_page_check_countdown_counts_from_the_wait(sweepn):
    """Sancho's 30 s answer timer runs from when the task began to wait,
    before the page fetched and scored its crops: the last crop's (3)
    END 8 s late (its records already in Sancho's ring, the task waits;
    an earlier crop late would hold the box too) leaves the dialog at
    most 30 - 8 - 3 = 19 s"""
    out = sweepn[0]
    assert 10 <= countdown(out) <= 19
    assert out["checked"] == 1


mapsweep2 = run_fixture("mapsweep2", "mapsweep2",
                        rule=crop_amps({1: 300, 2: 200, 3: 100,
                                        4: 250, 5: 50}))


@needs_chrome
def test_page_check_sweep_off_grid_cell(mapsweep2):
    """the offset at 2 steps (the check's crops clamped into the reach,
    or not): "Sweep and update" adds one step past each end of the
    check's crops, 5 crops on one grid; their peak inside: the offset
    overwritten (conf 1), the window scanned there, no calibration
    warning"""
    out, box, _ = mapsweep2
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
def test_page_check_sweep_cell_off_the_zero_grid(sweepn):
    """the offset at -350, off any 0-centred grid: the check's crops
    -350 +- s, the sweep's -350 +- 2s, then one follow-up past the end
    (-350 + 3s, + 4s: 7 crops); the peak (-350 + 3s) is the offset, conf
    1"""
    out = sweepn[0]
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


mapedge = run_fixture("mapedge", "mapedge",
                      rule=crop_amps({1: 100, 2: 200, 3: 300, 4: 50,
                                      5: 400, 6: 500, 7: 600}))


@needs_chrome
def test_page_check_failed_sweep_leaves_strip_unchecked(mapedge):
    """"Sweep and update" whose sweep and follow-up keep rising: no peak,
    not scanned; the strip stays unchecked (its next plan checks again),
    the offset untouched"""
    out, box, _ = mapedge
    seed = out["seed"]
    assert out["checked"] == 0
    assert "checked = 1" not in str(out["focusFile"])
    assert re.search(r"^24x217-a %d offset 0 3 20261101$" % seed["bucket"],
                     out["map"], re.M)


mapanyway = run_fixture("mapanyway", "mapanyway")


@needs_chrome
def test_page_check_out_of_spec_scan_anyway(mapanyway):
    """"Scan anyway": the window scans at the stored offset; the offset
    is as it was (no offset PUT but the seed: at most the live edge
    check's history line besides); no more crops"""
    out, box, _ = mapanyway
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


peekoff = run_fixture("peekoff", "peekoff")


@needs_chrome
def test_page_peek_off_takes_no_crops(peekoff):
    """decided 2026-11-16: the peek switch off, the holder never
    measured: frame 1's window scans at the built-in curve (offset 0),
    no focus crops, no offset stored"""
    out, box, _ = peekoff
    assert out["body"]["focus"] == {"offset": 0}
    assert out["crops"] == []
    assert not re.search(r"(?m)^24x217-a \d+ offset ", out["map"] or "")
    line = ledger_line(out["ledger"], out["body"]["name"])
    assert re.search(r" offset=0 .*result=done", line) and "sweep=" not in line
    assert "\nsource = offset\n" in out["focusFile"]


mapnear = run_fixture("mapnear", "mapnear",
                      rule=crop_amps({1: 100, 2: 300, 3: 100}))


@needs_chrome
def test_page_check_around_the_nearest_bucket(mapnear):
    """the peek on, the window's bucket never measured, the bucket 50
    above it is (offset 0): a 3-crop check around that offset; in spec:
    its peak stored at the window's own bucket, conf 1"""
    out, box, _ = mapnear
    seed, s = out["seed"], out["seed"]["step"]
    assert out["body"]["focus"]["sweep"] == [-s, 0, s]
    assert re.search(r"^24x217-a %d offset 0 1 \d{8}$" % seed["bucket"],
                     out["map"], re.M), out["map"]
    assert re.search(r"^24x217-a %d offset 0 3 20261101$" %
                     (seed["bucket"] + 50), out["map"], re.M), out["map"]
    assert 3 in out["crops"] and 4 not in out["crops"]
    assert "\nsource = check\n" in out["focusFile"]


@needs_chrome
def test_page_output_rows(landing):
    """the quick row, no default: SCAN follows its choice, a
    cancel changes nothing, a re-pick wins, a new tab starts empty (a
    viewer); without the folder API (iOS, Firefox) there is no output,
    said, and no share sheet (spec 9, 10)"""
    out = landing[0]["outrows"]
    assert out["rows"]["scan"] is True
    assert out["rows"]["quick"] == "no folder chosen"
    assert out["cancel"] == {"say": "output folder: cancelled", "off": True, "q": None}
    assert out["chosen"] == {"say": "folder: out", "picked": 1}
    assert out["repick"] == {"say": "folder: out2", "picked": 2}
    assert out["back"] == {"say": "folder: out2", "off": False}
    assert out["reset"]["q"] is None
    assert out["reset"]["off"] is True and out["reset"]["viewer"] is True
    # no folder API (iOS, Firefox): said, SCAN off, no picker, no share
    # sheet
    nd = out["noDir"]
    assert "no folder write API" in nd["say"], nd["say"]
    assert nd["off"] is True and nd["btn"] is True and nd["q"] == ""
    assert nd["sheet"] == "undefined/undefined"


def check_live_jpeg(jpg):
    """a whole baseline JPEG with its EXIF Orientation (decision 17:
    rows in scan order, the turn in the tag)"""
    assert jpg[:2] == b"\xff\xd8" and jpg[-2:] == b"\xff\xd9"
    assert exif_orientation(jpg) in (2, 4, 5, 7)
    w, h = jpeg_size(jpg)
    assert w > 100 and h > 100


# the window's last line and END held back (the gate) until the live
# JPEG is written: its frames' JPEGs close while its data still comes
folder = run_fixture("folder", "folder", gate="window", end_gate=True)


@needs_chrome
def test_page_folder_writer(folder):
    """share output: the quick scan's JPEG written into the picked folder
    while the window scans (decision 17: there before the window's data
    ended, in several writes, a valid JPEG with EXIF Orientation, its
    .jpg.txt beside it); the review's Write then writes _2 (the full
    pipeline); no directory API is the clear error (no share sheet); in
    a fresh folder a collision gets _2, a denial and a write error write
    nothing. No download anywhere."""
    out, box, dl = folder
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


# the window held a quarter in (the box's slow Wi-Fi): Stop lands
# mid-frame
livestop = run_fixture("livestop", "livestop", gate="window", gate_at=0.25)


@needs_chrome
def test_page_live_stop_leaves_no_file(livestop):
    """Stop while the quick scan's JPEG is being written into the folder
    (decision 17): the writable aborted, the entry removed, said"""
    out, _, dl = livestop
    base = out["stopped"]["base"]
    assert base + ".jpg" in out["mid"]["files"], out["mid"]
    assert "writing %s.jpg" % base in out["mid"]["said"]
    st = out["stopped"]
    assert "%s.jpg not kept" % base in st["said"], st["said"]
    assert st["files"] == {}, st["files"]
    assert st["aborts"] >= 1
    assert all(t[1] != "done" for t in st["tasks"]), st["tasks"]
    assert list(dl.iterdir()) == []


qsswitch = run_fixture("qsswitch", "qsswitch", gate="window",
                      gate_at=0.25)


@needs_chrome
def test_page_live_switch_while_opening(qsswitch):
    """another strip opened while frame 1's live JPEG opens (its
    jpegBegin under way): no file left in the folder, and the engine's
    frame 1 opens again later (the handle let go)"""
    out, _, dl = qsswitch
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
    """rule (a), spec 10: a sweep's peak still at the end of its reach
    after the follow-up: "focus calibration required at <scale>" (never
    blocking: the window is not scanned, frame 1 is to retry); nothing
    stored"""
    out, box, _ = caledge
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


RUNS["races"] = dict(mode="races")


@pytest.fixture(scope="module")
def races(pages):
    return pages.get("races")[0]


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
