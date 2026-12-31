# SPDX-License-Identifier: GPL-2.0-or-later
import base64
import collections
import hashlib
import io
import itertools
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
from tests.page_clock import PageClock
from tests.test_ftweb import (FTWEB, LISTED_PPIS, NODE,
                               PHOTOMETRIC_LINEAR_RAW, SCAN_LOG_GOLDEN,
                               SCAN_LOG_GOLDEN_JSON_LINES,
                               SCAN_SERVER_HOLDERS, TIFF_BITS_PER_SAMPLE,
                               TIFF_IMAGE_DESCRIPTION, TIFF_ORIENTATION,
                               TIFF_PHOTOMETRIC, TIFF_X_RESOLUTION, SHARE_WINDOW_PPI, dng_pixels,
                               dng_tags, dof95, exif_orientation, made_scan,
                               make, render_run, same_picture)
from tests.test_ftwebd import (BARCODE_PASS_WINDOW, Server, broken_3x6x6_holders,
                               preview_set_windows, resolution_and_lines)

WWW = ROOT / "quixote" / "www"
FIX = ROOT / "tests" / "fixtures" / "ftwebd"
CHROME = next((c for c in (shutil.which(n) for n in (
    "chromium", "chromium-browser", "google-chrome", "google-chrome-stable"))
    if c), None)
PAGE_RUN_HUNG_AFTER_S = 240
A_TEST_WAITS_ON_EVERY_RUN_QUEUED_BEFORE_ITS_OWN_S = 1200
LAST_RESORT_ON_THE_WALL_CLOCK_FOR_A_HANG_OUTSIDE_THE_PAGE_S = 1800
HUNG_IS_LOOKED_FOR_EVERY_S = 1
pytestmark = [pytest.mark.skipif(
    shutil.which("make") is None or shutil.which("cc") is None or
    not (WASI_SDK / "bin" / "clang").exists() or NODE is None,
    reason="needs make, cc, the wasi-sdk (WASI_SDK) and node >= 22 (NODE)"),
    pytest.mark.timeout(
        LAST_RESORT_ON_THE_WALL_CLOCK_FOR_A_HANG_OUTSIDE_THE_PAGE_S)]


@pytest.fixture(scope="module")
def built():
    make("-C", ROOT / "quixote" / "engine", "www", "WASI_SDK=%s" % WASI_SDK)
    make("-C", ROOT / "sancho" / "posix", "ftwebd_simulated")
    return WWW / "ftweb.wasm"


def worker(tmp, calls):
    p = tmp / "calls.json"
    p.write_text(json.dumps(
        [{"op": "holdersLoad", "a": [SCAN_SERVER_HOLDERS]}] + calls))
    r = subprocess.run([NODE, "--no-warnings", str(FIX / "worker_run.mjs"),
                        str(WWW), str(p)], capture_output=True, text=True)
    assert r.returncode == 0, r.stdout + r.stderr
    loaded, *replies = json.loads(r.stdout)
    assert loaded == {"r": None}, loaded
    return replies


ORANGE_MASK_DENSITY_RGB = (0.21, 0.40, 0.60)
DENSE_HALF_D, THIN_HALF_D = 1.2, 0.3
FAKE_SCANNER_DARK, FAKE_SCANNER_WHITE = 300, 5000
PREVIEW_IMAGE_LINES = 4795
HOLD_UNDER_THE_SWEEP_TIMEOUT_S = 25
GATE_MAX_S = 60
GATED_LINE_EVERY_S = 0.02
REC_HEADER, REC_CAL, REC_FAUL, REC_IMAGE, REC_END = 1, 2, 3, 4, 5
REC_ERROR = 6
REC_PREFIX = "<BII"
REC_PREFIX_BYTES = struct.calcsize(REC_PREFIX)


def preview_files(d, boxes, px=666, lines=4797, dark=400.0, white=14000.0,
                  extra_density_by_frame=None):
    import numpy as np
    dens = np.zeros((lines, px, 3))
    dens[:] = ORANGE_MASK_DENSITY_RGB
    for b in boxes:
        l0, l1 = int(b["x"]), int(b["x"] + b["w"])
        c0, c1 = int(b["y"]), int(b["y"] + b["h"])
        mid = (l0 + l1) // 2
        dens[l0:mid, c0:c1] += DENSE_HALF_D
        dens[mid:l1, c0:c1] += THIN_HALF_D
        dens[l0:l1, c0:c1] += (extra_density_by_frame or {}).get(b["n"], 0)
    raw = dark + 10 ** -dens * (white - dark)
    cal = np.concatenate([np.full((200, px, 3), dark),
                          np.full((50, px, 3), white)])
    (d / "strip.raw").write_bytes(raw.round().astype("<u2").tobytes())
    (d / "strip.raw.cal").write_bytes(cal.astype("<u2").tobytes())
    (d / "strip.raw.txt").write_text("px=%d\nx=2\nbin=12\n" % px)
    return d / "strip.raw", d / "strip.raw.cal", d / "strip.raw.txt"


def one_request_per_connection_so_each_takes_its_own_rule(data):
    head, sep, rest = data.partition(b"\r\n\r\n")
    lines = [line for line in head.split(b"\r\n")
             if not line.lower().startswith(b"connection:")]
    return b"\r\n".join(lines + [b"Connection: close"]) + sep + rest


class Proxy:
    def __init__(self, port, rule, clock):
        self.up, self.rule, self.open, self.cut = port, rule, False, []
        self.clock = clock
        self.heads = []
        self.data_opened_at = []
        self.data_closed_with = []
        self.events_held = None
        self.trace = []
        self.tasks = {}
        self.crops = []
        self.crop_heights = []
        self.focus_answered_at = []
        self.ls = socket.create_server(("127.0.0.1", 0))
        self.port = self.ls.getsockname()[1]
        threading.Thread(target=self.loop, daemon=True).start()

    def note(self, what):
        self.trace.append((time.time(), what))

    def loop(self):
        while True:
            try:
                c, _ = self.ls.accept()
            except OSError:
                return
            threading.Thread(target=self.one, args=(c,), daemon=True).start()

    def hold(self, file, at_most_s):
        t0 = self.clock.now_s()
        while Path(file).exists() and self.clock.now_s() - t0 < at_most_s:
            time.sleep(min(0.05, at_most_s))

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
                self.hold(v, HOLD_UNDER_THE_SWEEP_TIMEOUT_S)
            elif what == "delay":
                self.clock.sleep(v)
            elif what == "crop":
                amp = v
            elif what == "cut":
                n = v
                self.cut.append((head.split("\r\n")[0], n))
            elif what == "status":
                status = v
            elif what == "reply":
                status, body = v
                c.sendall(b"HTTP/1.1 %d Refused\r\nContent-Type: "
                          b"application/json\r\nContent-Length: %d\r\n"
                          b"Connection: close\r\n\r\n%s" % (
                              status, len(body), body))
                return c.close()
        if status is not None:
            c.sendall(b"HTTP/1.1 %d Not There\r\nContent-Length: 0\r\n"
                      b"Connection: close\r\n\r\n" % status)
            return c.close()
        if n == 0:
            return c.close()
        u = socket.create_connection(("127.0.0.1", self.up))
        u.sendall(one_request_per_connection_so_each_takes_its_own_rule(data))

        def pipe_the_rest_of_the_request_up():
            try:
                while True:
                    d = c.recv(65536)
                    if not d:
                        break
                    u.sendall(d)
            except OSError:
                pass
        threading.Thread(target=pipe_the_rest_of_the_request_up,
                         daemon=True).start()
        sent, whole = 0, b""
        try:
            while True:
                d = u.recv(65536)
                if not d:
                    break
                if amp is not None:
                    whole += d
                    continue
                if FOCUS_ANSWER_PUT.match(head):
                    self.focus_answered_at.append(time.time())
                while head.startswith("GET /api/tasks/events") and \
                        self.events_held and self.events_held():
                    time.sleep(0.02)
                if head.startswith("GET /api/tasks/events") and \
                        b"failed" in d:
                    at = d.find(b"failed")
                    self.note("events: " + d[max(0, at - 160):at + 80]
                              .decode("latin-1").replace("\n", " "))
                if n is not None and sent + len(d) >= n:
                    c.sendall(d[:n - sent])
                    break
                c.sendall(d)
                sent += len(d)
            if amp is not None:
                h, _, body = whole.partition(b"\r\n\r\n")
                c.sendall(h + b"\r\n\r\n" + striped_focus_crop(len(body), amp))
        except OSError:
            pass
        for x in (u, c):
            try:
                x.shutdown(socket.SHUT_RDWR)
            except OSError:
                pass
            x.close()

    def ws_open(self, c, line):
        n, recs, cut_at_its_end = None, {}, False
        for what, v in self.rule(self, line) or []:
            if what == "hold":
                self.hold(v, HOLD_UNDER_THE_SWEEP_TIMEOUT_S)
            elif what == "delay":
                self.clock.sleep(v)
            elif what == "cut":
                n = v
                self.cut.append((line, n))
            elif what == "cut_at_its_end":
                cut_at_its_end = True
                self.cut.append((line, "end"))
            elif what == "status":
                n = 0
            elif what == "recs":
                recs = v
        if n == 0:
            return None
        if cut_at_its_end:
            recs = dict(recs, cut_at_its_end=True)
        box = {"sent": 0}

        def emit(rec):
            frame = server_websocket_frame(WS_BINARY, rec)
            if n is not None and box["sent"] + len(frame) >= n:
                c.sendall(frame[:n - box["sent"]])
                raise Cut
            c.sendall(frame)
            box["sent"] += len(frame)
        return Shaper(recs, emit, self.hold)

    def ws_pipe(self, c, data):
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
                        f = take_websocket_frame(buf)
                        if f is None:
                            break
                        op, payload, raw = f
                        line = "WS " + payload.decode("latin-1") \
                            if op == WS_TEXT else ""
                        if line.startswith("WS open "):
                            self.heads.append(line)
                            self.data_opened_at.append((time.time(), line))
                            self.note("data open: " + line)
                            shaper = self.ws_open(c, line)
                            if shaper is None:
                                return drop()
                            with lock:
                                cur["shaper"] = shaper
                                cur["line"] = line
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
                f = take_websocket_frame(buf)
                if f is None:
                    d = u.recv(65536)
                    if not d:
                        break
                    buf += d
                    continue
                op, payload, raw = f
                if op == WS_CLOSE and len(payload) >= 2:
                    code = struct.unpack_from(">H", payload)[0]
                    self.data_closed_with.append((self.clock.now_s(), code))
                    self.note("data close %d" % code)
                with lock:
                    shaper = cur["shaper"]
                if op == WS_BINARY and shaper is not None:
                    t, i, k = struct.unpack_from(REC_PREFIX, payload)
                    if t == REC_ERROR:
                        self.note("data ERROR on %s: %s" % (
                            cur.get("line", "?"),
                            payload[REC_PREFIX_BYTES:REC_PREFIX_BYTES + k]
                            .decode("latin-1")))
                    shaper.rec(t, i, payload[REC_PREFIX_BYTES:
                                             REC_PREFIX_BYTES + k])
                else:
                    c.sendall(raw)
        except (Cut, OSError):
            pass
        drop()
        u.close()
        c.close()

    def tasks_now(self):
        with urllib.request.urlopen(
                "http://127.0.0.1:%d/api/tasks" % self.up,
                timeout=PAGE_RUN_HUNG_AFTER_S) as r:
            return {t["id"]: t for t in json.load(r)["tasks"]}

    def task_snapshot(self, tid):
        if tid not in self.tasks:
            try:
                with urllib.request.urlopen(
                        "http://127.0.0.1:%d/api/tasks" % self.up,
                        timeout=PAGE_RUN_HUNG_AFTER_S) as r:
                    for t in json.load(r)["tasks"]:
                        self.tasks[t["id"]] = t
            except OSError:
                pass
        return self.tasks.get(tid)

    def close(self):
        self.ls.close()


class Cut(Exception):
    pass


WS_FIN, WS_TEXT, WS_BINARY, WS_CLOSE = 0x80, 1, 2, 8


def take_websocket_frame(buf):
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


def server_websocket_frame(op, payload):
    n = len(payload)
    if n < 126:
        head = struct.pack(">BB", WS_FIN | op, n)
    elif n < 65536:
        head = struct.pack(">BBH", WS_FIN | op, 126, n)
    else:
        head = struct.pack(">BBQ", WS_FIN | op, 127, n)
    return head + payload


class Shaper:

    def __init__(self, r, emit, hold):
        self.r, self.emit, self.hold = r, emit, hold
        self.amp, self.at, self.sent, self.mb = None, 0, 0, 0
        self.image_line_held_until_the_next_record = None
        self.crop, self.crop0_lines_so_far, self.gate_line = 0, 0, None
        self.lines_until_the_last = -1

    def out(self, rec):
        self.emit(rec)
        self.sent += len(rec)
        if self.r.get("pace") and self.sent >> 20 > self.mb:
            self.mb = self.sent >> 20
            time.sleep(self.r["pace"])

    def rec(self, t, i, body):
        r = self.r
        if t == REC_END and r.get("cut_at_its_end") and ends_task_data(body):
            raise Cut
        if t == REC_HEADER:
            m = re.search(rb"(?m)^crop=(\d+)", body)
            crop = int(m.group(1)) if m else 0
            self.amp, self.at, self.crop = None, 0, crop
            n = re.search(rb"(?m)^lines=(\d+)", body)
            if crop == 0 and r.get("gate") and n:
                self.gate_line = int(int(n.group(1)) * r.get("gate_at", 0.5))
            if crop:
                if r.get("seen") is not None:
                    r["seen"].append(crop)
                    r["heights"].append(aligned_height(body))
                time.sleep((r.get("late") or {}).get(crop, 0))
                self.lines_until_the_last = int(n.group(1)) - 1
                if r.get("amp"):
                    self.amp = r["amp"][crop]
        elif t == REC_END and r.get("end_gate"):
            m = re.match(rb"crop=(\d+)", body)
            k = int(m.group(1)) if m else 0
            if k == 0:
                self.hold(r["end_gate"], GATE_MAX_S)
        elif t == REC_IMAGE and self.crop == 0 and self.gate_line is not None:
            self.crop0_lines_so_far += 1
            if self.crop0_lines_so_far >= self.gate_line:
                if Path(r["gate"]).exists():
                    self.hold(r["gate"], GATED_LINE_EVERY_S)
                else:
                    self.gate_line = None
        elif t == REC_IMAGE and self.amp is not None:
            if self.lines_until_the_last == 0 and self.crop == 2 and \
                    r.get("second_crop_gate"):
                self.hold(r["second_crop_gate"], GATE_MAX_S)
            self.lines_until_the_last -= 1
            body = striped_focus_crop(len(body), self.amp, self.at)
            self.at += len(body) // 2
        rec = struct.pack(REC_PREFIX, t, i, len(body)) + body
        if r.get("end_gate") and t == REC_IMAGE:
            if self.image_line_held_until_the_next_record:
                self.out(self.image_line_held_until_the_next_record)
            self.image_line_held_until_the_next_record = rec
            return
        if self.image_line_held_until_the_next_record:
            self.out(self.image_line_held_until_the_next_record)
            self.image_line_held_until_the_next_record = None
        self.out(rec)


CCD_ROW_SPACING_LINES_AT_BIN_1 = 12


def aligned_height(head):
    lines, bin_ = (int(re.search(rb"(?m)^%s=(\d+)" % key, head).group(1))
                   for key in (b"lines", b"bin"))
    return lines - 2 * (CCD_ROW_SPACING_LINES_AT_BIN_1 // bin_)


def ends_task_data(end_body):
    m = re.match(rb"crop=(\d+)", end_body)
    return not m or int(m.group(1)) == 0


def records_without_a_torn_tail(data):
    out, at = [], 0
    while at + REC_PREFIX_BYTES <= len(data):
        t, i, k = struct.unpack_from(REC_PREFIX, data, at)
        body_at = at + REC_PREFIX_BYTES
        if body_at + k > len(data):
            break
        out.append((t, i, data[body_at:body_at + k]))
        at = body_at + k
    return out


def crop_parts_and_ended(data):
    ps, p, end = {}, None, False
    for t, _, b in records_without_a_torn_tail(data):
        if t == REC_HEADER:
            m = re.search(rb"(?m)^crop=(\d+)", b)
            p = ps[int(m.group(1)) if m else 0] = {
                "head": b.decode(), "cal": bytearray(), "faul": None,
                "raw": bytearray(), "lines": 0}
        elif t == REC_CAL:
            p["cal"] += b
        elif t == REC_FAUL:
            p["faul"] = b
        elif t == REC_IMAGE:
            p["raw"] += b
            p["lines"] += 1
        elif t == REC_END:
            end = True
    for p in ps.values():
        p["cal"], p["raw"] = bytes(p["cal"]), bytes(p["raw"])
    return ps, end


def opfs_bytes(out, key):
    return Path(out[key]).read_bytes() if out.get(key) else b""


def striped_focus_crop(n, amp, at=0):
    import numpy as np
    stripe_pixels = 4
    i = np.arange(at, at + n // 2)
    middle = (FAKE_SCANNER_DARK + FAKE_SCANNER_WHITE) // 2
    v = middle + amp * (2 * ((i // 3 // stripe_pixels) % 2) - 1)
    return v.astype("<u2").tobytes()


FOCUS_CROP_AMPLITUDE_BY_NUMBER = {1: 300, 2: 400, 3: 350, 4: 300, 5: 300,
                                  6: 300, 7: 300, 8: 300}


def bracketed_peak_of_crops_1_2_3(step):
    amp = FOCUS_CROP_AMPLITUDE_BY_NUMBER
    (x0, a), (x1, b), (x2, c) = [(-step, amp[1]), (step, amp[2]),
                                 (2 * step, amp[3])]
    l0, l1, l2 = math.log(a), math.log(b), math.log(c)
    d1, d2 = (l1 - l0) / (x1 - x0), (l2 - l1) / (x2 - x1)
    q = (d2 - d1) / (x2 - x0)
    return (x0 + x1) / 2 - d1 / (2 * q)


WS_OPEN_TASK_FROM = re.compile(r"WS open (\d+) (\d+)$")
WS_ACK_TASK_COUNT = re.compile(r"WS ack (\d+) (\d+)$")
FOCUS_ANSWER_PUT = re.compile(r"PUT /api/tasks/\d+/focus ")
WINDOW_TASK_NAME = re.compile(r"w[\d.]+_h[0-9a-f]{8}(_g\d+)?$")


def task_of_a_data_open(px, head):
    m = WS_OPEN_TASK_FROM.match(head)
    return px.task_snapshot(int(m.group(1))) if m else None


def is_preview(px, head):
    t = task_of_a_data_open(px, head)
    return bool(t) and t["kind"] == "preview"


def is_window(px, head):
    t = task_of_a_data_open(px, head)
    return bool(t) and t["kind"] == "scan" and \
        bool(WINDOW_TASK_NAME.match(t["name"]))


ORIENTATION_NETWORK_GET = "GET /orient.bin "
HTTP_NOT_FOUND = 404


def page_rule(rule, hold, crops, gate, is_orientation_served=False):
    def r(px, head):
        if head.startswith(ORIENTATION_NETWORK_GET) and \
                is_orientation_served is False:
            return [("status", HTTP_NOT_FOUND)]
        a = rule(px, head) if rule else None
        if a is not None and any(w == "status" for w, _ in a):
            return a
        if FOCUS_ANSWER_PUT.match(head):
            return (a or []) + [("hold", hold)]
        if WS_OPEN_TASK_FROM.match(head):
            r0 = {"amp": FOCUS_CROP_AMPLITUDE_BY_NUMBER if crops else None,
                  "seen": px.crops, "heights": px.crop_heights}
            if gate and gate[1] == "second crop":
                r0["second_crop_gate"] = gate[0]
            elif gate:
                gate_file, gated_stream, gate_at, at_the_end = gate
                if (is_preview if gated_stream == "preview"
                        else is_window)(px, head):
                    r0.update({"end_gate": gate_file} if at_the_end else
                              {"gate": gate_file, "gate_at": gate_at})
            own = [v for w, v in a or [] if w == "recs"]
            return [x for x in a or [] if x[0] != "recs"] + \
                [("recs", dict(r0, **own[0]) if own else r0)]
        return a
    return r


class Driver:

    def __init__(self, tmp, clock):
        self.clock = clock
        self.err = open(tmp / ("driver%d.err" % time.monotonic_ns()), "w+")
        self.p = subprocess.Popen(
            [NODE, "--no-warnings", str(FIX / "page_e2e.mjs"), CHROME,
             str(clock.path)],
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

    def run(self, cmd, timeout=PAGE_RUN_HUNG_AFTER_S):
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
        hung_at_s = self.clock.now_s() + timeout
        while self.clock.now_s() < hung_at_s:
            try:
                return q.get(timeout=HUNG_IS_LOOKED_FOR_EVERY_S)
            except queue.Empty:
                pass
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


RUNS_AT_ONCE_FITTING_THE_SUITE_S_4_GB_MEMORY_MAX = int(
    os.environ.get("FT_PAGE_JOBS", "4"))
RUN_PAGE_KEYWORDS_BY_FIXTURE = {}
RUNS_TIMING_THE_PAGE_AGAINST_THE_SCANNER_SO_RUN_ALONE = set()


class Pages:

    def __init__(self, tmp_path_factory, names):
        self.tmp = tmp_path_factory.mktemp("page")
        self.raw = fake_scanner_preview_raw(self.tmp)
        self.clock = PageClock(self.tmp / "page_clock")
        self.lock = threading.Lock()
        self.drivers = []
        self.tmps = {n: tmp_path_factory.mktemp(n)
                     for n in RUN_PAGE_KEYWORDS_BY_FIXTURE
                     if n in names}
        self.done = {n: threading.Event() for n in self.tmps}
        self.page_and_wall_s = {}
        self.res = {}
        self.todo = queue.Queue()
        alone = [n for n in self.tmps
                 if n in RUNS_TIMING_THE_PAGE_AGAINST_THE_SCANNER_SO_RUN_ALONE]
        for n in self.tmps:
            if n not in alone:
                self.todo.put(n)
        together = [
            threading.Thread(target=self.work, daemon=True)
            for _ in range(min(RUNS_AT_ONCE_FITTING_THE_SUITE_S_4_GB_MEMORY_MAX,
                               len(self.tmps) - len(alone)))]
        self.threads = together + [threading.Thread(
            target=self.work_alone_after, args=(together, alone), daemon=True)]
        for t in self.threads:
            t.start()

    def work_alone_after(self, together, alone):
        for t in together:
            t.join()
        for n in alone:
            self.todo.put(n)
            self.work()

    def live_driver(self):
        with self.lock:
            if not self.drivers or self.drivers[-1].dead:
                self.drivers.append(Driver(self.tmp, self.clock))
            return self.drivers[-1]

    def work(self):
        while True:
            try:
                n = self.todo.get_nowait()
            except queue.Empty:
                return
            page_s, wall_s = self.clock.now_s(), time.monotonic()
            try:
                self.res[n] = (True, run_page(self, self.tmps[n],
                                              **RUN_PAGE_KEYWORDS_BY_FIXTURE[
                                                  n]))
            except BaseException as e:
                self.res[n] = (False, e)
            self.page_and_wall_s[n] = (self.clock.now_s() - page_s,
                                       time.monotonic() - wall_s)
            self.done[n].set()

    def get(self, name):
        hung_at_s = self.clock.now_s() + \
            A_TEST_WAITS_ON_EVERY_RUN_QUEUED_BEFORE_ITS_OWN_S
        while not self.done[name].wait(HUNG_IS_LOOKED_FOR_EVERY_S):
            assert self.clock.now_s() < hung_at_s, "%s hung" % name
        ok, r = self.res[name]
        if not ok:
            raise r
        return r

    def close(self):
        for t in self.threads:
            t.join()
        for d in self.drivers:
            d.close()
        self.clock.close()


@pytest.fixture(scope="module")
def pages(built, tmp_path_factory, request):
    mod = sys.modules[__name__]
    names = {n for i in request.session.items
             if getattr(i, "module", None) is mod for n in i.fixturenames}
    ps = Pages(tmp_path_factory, names)
    yield ps
    ps.close()
    capture = request.config.pluginmanager.getplugin("capturemanager")
    with capture.global_and_fixture_disabled():
        print(table_of_page_time_against_wall_time(ps.page_and_wall_s))


def table_of_page_time_against_wall_time(page_and_wall_s):
    return "\npage time against wall time, a run a line:\n" + "".join(
        "%-20s %6.1f s of %6.1f s  %3.0f %%%s\n" % (
            name, page_s, wall_s, 100 * page_s / wall_s,
            "  alone" if name in
            RUNS_TIMING_THE_PAGE_AGAINST_THE_SCANNER_SO_RUN_ALONE else "")
        for name, (page_s, wall_s) in page_and_wall_s.items())


def run_fixture(name, mode, alone=False, **kw):
    RUN_PAGE_KEYWORDS_BY_FIXTURE[name] = dict(kw, mode=mode)
    if alone:
        RUNS_TIMING_THE_PAGE_AGAINST_THE_SCANNER_SO_RUN_ALONE.add(name)

    @pytest.fixture(scope="module", name=name)
    def f(pages):
        return pages.get(name)
    return f


def fake_scanner_preview_raw(tmp):
    pytest.importorskip("numpy")
    meta = "px=666\nx=2\nbin=12\n"
    boxes = worker(tmp, [
        {"op": "job", "a": [(FIX / "preview.job").read_text()]},
        {"op": "jobJson", "a": [meta]}])[1]["r"]["frames"]
    (tmp / "pv").mkdir()
    return preview_files(tmp / "pv", boxes, dark=float(FAKE_SCANNER_DARK),
                         white=float(FAKE_SCANNER_WHITE))[0]


def run_page(pages, tmp_path, mode, rule=None, crops=True, env=None,
             args=(), gate=None, gate_at=0.5, end_gate=False,
             make_library_in=None, is_orientation_served=False,
             holder="24x217", ppi=0, faulty_txt=None, faulty_table=None,
             is_film_blank=False, alive_ms=30000, devs="micro-scan"):
    box = tmp_path / "box"
    box.mkdir()
    if faulty_txt:
        (box / "faulty.txt").write_text(faulty_txt)
    if faulty_table:
        (box / "faulty.table").write_bytes(faulty_table)
        env = dict(env, FTIO_FAKE_FAULTY_TABLE=str(box / "faulty.table"))
    dl = tmp_path / "dl"
    dl.mkdir()
    raw = pages.raw
    if is_film_blank:
        raw = tmp_path / "blank.raw"
        raw.write_bytes(struct.pack("<H", FAKE_SCANNER_WHITE) *
                        (pages.raw.stat().st_size // 2))
    hold = tmp_path / "hold"
    gf = tmp_path / "gate"
    if gate:
        gf.write_text("")
    srv = Server(ROOT / "sancho" / "posix" / "ftwebd_simulated", box,
                 env=dict({"FTIO_FAKE_IMAGE": str(raw)}, **(env or {}),
                          FTWEBD_SIMULATED_PAGE_CLOCK=str(pages.clock.path)),
                 alive_ms=alive_ms, now_s=pages.clock.now_s, devs=devs,
                 args=args(tmp_path) if callable(args) else args)
    px = Proxy(srv.port, page_rule(rule, hold, crops,
                                   gate and (gf, gate, gate_at, end_gate),
                                   is_orientation_served), pages.clock)
    cmd = {"url": "http://127.0.0.1:%d/" % px.port, "dl": str(dl),
           "mode": mode, "hold": str(hold), "gate": str(gf),
           "holder": holder, "ppi": ppi}
    drv = pages.live_driver()
    try:
        if make_library_in:
            cmd["lib"] = str(make_library_in(tmp_path))
        r = drv.run(cmd)
        set_windows = preview_set_windows(srv)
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
    out["dataOpenedAt"] = px.data_opened_at
    out["dataClosedWith"] = px.data_closed_with
    out["crops"] = px.crops
    out["cropHeights"] = px.crop_heights
    out["focusAnsweredAt"] = px.focus_answered_at
    out["trace"] = px.trace
    out["previewSetWindows"] = resolution_and_lines(set_windows)
    out["serverOutput"] = srv.output()
    return out, box, dl


def check_every_record_once_in_order_and_acked(out, key, tid):
    rs = records_without_a_torn_tail(opfs_bytes(out, key))
    assert rs, key
    assert [i for _, i, _ in rs] == list(range(len(rs)))
    assert rs[-1][0] == REC_END
    acks = [int(m.group(2)) for m in map(WS_ACK_TASK_COUNT.match, out["heads"])
            if m and m.group(1) == str(tid)]
    assert acks and max(acks) == len(rs), (acks[-5:], len(rs))
    return rs


needs_chrome = pytest.mark.skipif(CHROME is None, reason="needs Chromium")
LIBRARY_JSON = "library.json"


def focus_crop_files(scan):
    return ["focus/%02d_%03d_%d.dng" % (f["n"], number, offset)
            for f in scan["frames"] if f["focus"]
            for number, (offset, _) in enumerate(f["focus"]["crops"], 1)]


def library_files_after_scan(s, bases, jpeg=True, crops=()):
    at = "scans/%s/" % s
    files = [LIBRARY_JSON, at + "preview1.json", at + "raw/preview1.dng"]
    files += [at + crop for crop in crops]
    for b in bases:
        files.append(at + "raw/%s.dng" % b)
        if jpeg:
            files += [at + "out/%s.jpg" % b, at + "out/thumbs/%s.jpg" % b]
    return sorted(files)


AUTODETECTED_24X217 = {"choice": "auto", "type": "24x217", "code": "770C",
                       "note": ""}
HOLDER_AFTER_THE_FAKE_PREVIEW_END = {
    "choice": "24x217", "type": "24x217", "code": "770C",
                "note": ""}


def nn(ns):
    return ["%02d" % n for n in ns]


def first_preview(ns):
    return ["1_" + b for b in nn(ns)]


def by_frame(scan):
    return {f["n"]: f for f in scan["frames"]}


def jpeg_comment(b):
    i = 2
    while i + 4 <= len(b) and b[i] == 0xFF and b[i + 1] != 0xDA:
        n = int.from_bytes(b[i + 2:i + 4], "big")
        if b[i + 1] == 0xFE:
            return b[i + 4:i + 2 + n].decode()
        i += 2 + n
    return ""


FIRST_WINDOW_CUT_BYTES = 8 << 20


def cut_the_first_window_then_drop_every_resume(px, head):
    if not is_window(px, head):
        return None
    px.n = getattr(px, "n", 0) + 1
    return [("cut", FIRST_WINDOW_CUT_BYTES if px.n == 1 else 0)]


RUN_PAGE_KEYWORDS_BY_FIXTURE["full"] = dict(mode="full", gate="preview",
                                            holder="auto")


@pytest.fixture(scope="module")
def full(pages):
    return (pages.tmps["full"],) + pages.get("full")


@needs_chrome
def test_page_end_to_end(full):
    check_end_to_end(*full[:3])


@needs_chrome
def test_page_end_to_end_posts_autodetect_then_the_detected_holder(full):
    posted = full[1]["tasksPosted"]
    assert [(t["kind"], t["holder"]) for t in posted[:2]] == \
        [("preview", "auto"), ("scan", "24x217")], posted


holderland = run_fixture("holderland", "holderland")


@needs_chrome
def test_page_lands_on_autodetect_every_time(holderland):
    out = holderland[0]
    assert out["first"] == ["auto", "Autodetect"]
    assert [v for v, _ in out["options"]] == ["auto", "24x217", "3x6x6"]
    assert all(text for _, text in out["options"]), out["options"]
    assert out["picked"][0] == "24x217"
    assert out["reloaded"] == ["auto", "Autodetect"]
    assert out["stored"] == []


unrecognized = run_fixture("unrecognized", "holderrefused", holder="auto",
                           env={"FTIO_FAKE_HOLDER_CODE": "7706"})


@needs_chrome
def test_page_says_only_unrecognized_holder(unrecognized):
    out = unrecognized[0]
    assert (out["said"], out["err"]) == ("unrecognized holder", True), \
        out["log"][-3000:]
    assert "holder code: 7706" in out["log"], out["log"][-3000:]


@needs_chrome
def test_page_previews_again_with_the_holder_picked_on_the_refusal(
        unrecognized):
    out = unrecognized[0]
    assert out["offered"][0] == ["auto", "Autodetect"]
    assert [v for v, _ in out["offered"]] == ["auto", "24x217", "3x6x6"]
    assert out["pickedFirst"] == "auto"
    assert out["pickedAfterAReload"] == "24x217"
    assert [t["holder"] for t in out["tasksPosted"]
            if t["kind"] == "preview"] == ["24x217"]
    assert out["isHolderOfferedAfterThePreview"] is False


@needs_chrome
def test_page_keeps_the_holder_picked_on_the_refusal(unrecognized):
    out = unrecognized[0]
    holder = out["scanFile"]["holder"]
    assert (holder["choice"], holder["type"]) == ("24x217", "24x217")
    assert out["scanFile"]["ppi"] == out["ppiOnTheRefusal"]
    assert out["focusMapHolder"] == "24x217"
    assert [(line["from"], line["to"])
            for line in lines_on(out["scanLog"], "holder.chosen")] == [
        ("auto", "24x217"), ("24x217", "3x6x6"), ("3x6x6", "24x217")]
    assert lines_on(out["scanLog"], "start.scan")[-1]["holder"] == "24x217"
    decided, = lines_on(out["scanLog"], "holder.decided")
    assert decided["choice"] == decided["type"] == "24x217"


invalid = run_fixture("invalid", "holderrefused", holder="3x6x6",
                      args=lambda tmp: ("--holders",
                                        str(broken_3x6x6_holders(tmp))))


@needs_chrome
def test_page_says_only_invalid_holder_definition(invalid):
    out = invalid[0]
    assert (out["said"], out["err"]) == ("invalid holder definition", True), \
        out["log"][-3000:]
    assert "holder definition 3x6x6: end_mm 1890 over 232" in out["log"], \
        out["log"][-3000:]
    assert out["isHolderOffered"] is False


RESOLUTIONS_ON_3X6X6 = [1220, 1730, 2450, 3000, 3460]


def frame_resolution_fixture(name, holder, code, ppi):
    return run_fixture(name, "frameresolution", holder=holder, ppi=ppi,
                       gate="preview", env={"FTIO_FAKE_HOLDER_CODE": code})


resauto3x6x6 = frame_resolution_fixture("resauto3x6x6", "auto", "770B", 4000)
respicked3x6x6 = frame_resolution_fixture("respicked3x6x6", "3x6x6", "770B",
                                          4000)
resauto24x217 = frame_resolution_fixture("resauto24x217", "auto", "770C", 4000)
resneverpicked = frame_resolution_fixture("resneverpicked", "auto", "770B",
                                          None)


def check_frames_start_at(out, ppi, offered, remembered):
    assert out["whilePreviewing"]["live"]
    for picker in (out["whilePreviewing"]["picker"], out["start"]["picker"]):
        assert picker["offered"] == offered
        assert picker["shown"] == "%d ppi" % ppi
        assert picker["disabled"] is False
    assert out["start"]["picker"]["title"].endswith("Dmax: not measured yet")
    assert out["measured"] == "Dmax 3.0, measured 2026-11-16 at 6300 optics"
    scan = out["start"]["scan"]
    assert scan["ppi"] == ppi
    assert {f["ppi"] for f in scan["frames"]} == {ppi}
    assert out["start"]["remembered"] == remembered
    preview = out["tasksPosted"][0]
    assert preview["kind"] == "preview" and "frame_ppi" not in preview


@needs_chrome
def test_page_frames_start_on_the_last_pick_the_3x6x6_scans(
        resauto3x6x6, respicked3x6x6):
    for run in (resauto3x6x6, respicked3x6x6):
        check_frames_start_at(run[0], 3460, RESOLUTIONS_ON_3X6X6, "4000")


@needs_chrome
def test_page_frames_start_on_the_last_pick_on_24x217(resauto24x217):
    check_frames_start_at(resauto24x217[0], 4000, list(LISTED_PPIS), "4000")


@needs_chrome
def test_page_frames_start_at_1730_before_any_pick(resneverpicked):
    check_frames_start_at(resneverpicked[0], 1730, RESOLUTIONS_ON_3X6X6, None)


@needs_chrome
def test_page_a_picked_resolution_is_that_frames_only(resauto3x6x6):
    picked = resauto3x6x6[0]["picked"]
    assert picked["frame2"]["shown"] == "1730 ppi"
    assert picked["frame1"]["shown"] == "3460 ppi"
    assert picked["scan"]["ppi"] == 3460
    assert {n: f["ppi"] for n, f in by_frame(picked["scan"]).items()} == \
        {1: 3460, 2: 1730, 3: 3460}


@needs_chrome
def test_page_never_lowers_a_frames_own_resolution(resauto3x6x6):
    out = resauto3x6x6[0]
    assert out["unscannable"]["shown"] == "8000 ppi (not on this holder)"
    assert out["unscannable"]["offered"] == RESOLUTIONS_ON_3X6X6 + [8000]
    assert out["refusal"] == "frame 1: this holder does not scan 8000 ppi: " \
        "pick another resolution, then Confirm"
    assert out["countdown"] is False
    assert [t["kind"] for t in out["tasksPosted"]] == ["preview"]


@needs_chrome
def test_page_forgets_the_resolutions_it_could_not_read(resauto3x6x6):
    unread = resauto3x6x6[0]["unread"]
    assert unread["picker"]["offered"] == [8000]
    assert unread["picker"]["shown"] == "8000 ppi"
    assert unread["px"] == 0
    assert unread["said"] == \
        "the frame sizes could not be worked out: reload the page"


dmaxoff1220 = run_fixture("dmaxoff1220", "dmaxoff", holder="3x6x6", ppi=4000,
                          gate="preview",
                          env={"FTIO_FAKE_HOLDER_CODE": "770B"})


@needs_chrome
def test_page_a_1220_ppi_frame_greys_out_dmax_and_runs_fastest(dmaxoff1220):
    out = dmaxoff1220[0]
    at = out["at1220"]
    assert at["fast"] is True and at["dmax"] is False, at
    assert at["switchOff"] == [False, True], at
    assert by_frame(out["scan"])[1]["fastest"] is True
    back = out["back"]
    assert back["fast"] is True and back["dmax"] is False, back
    assert back["switchOff"] == [False, False], back
    assert by_frame(out["scan2"])[1]["fastest"] is True


dmaxoffstart1220 = run_fixture(
    "dmaxoffstart1220", "dmaxoffstart", holder="3x6x6", ppi=1220,
    gate="preview", env={"FTIO_FAKE_HOLDER_CODE": "770B"})


@needs_chrome
def test_page_a_strip_that_starts_at_1220_moves_the_switch_and_the_record(
        dmaxoffstart1220):
    out = dmaxoffstart1220[0]
    at = out["atstart"]
    assert at["fast"] is True and at["dmax"] is False, at
    assert at["switchOff"] == [False, True], at
    frames = by_frame(out["scan"])
    assert frames and all(f["fastest"] for f in frames.values()), out["scan"]


wideframe = run_fixture("wideframe", "wideframe", holder="3x6x6", ppi=3000)


def frame_job_window_mm(job, number):
    window = re.search(r"^\[frame %d\]\n(?:.+\n)*?window = ([\d. ]+)" % number,
                       job, re.M)
    return [float(mm) for mm in window.group(1).split()]


def assert_the_one_window_ends_at_the_3x6x6_end(out):
    [task] = out["scanTasks"]
    assert task["srv"] == "done", task
    window = task["body"]["window"]
    assert window["y"] + window["h"] == 188500, window


@needs_chrome
def test_page_scans_a_whole_width_3x6x6_frame_at_the_holder_end(wideframe):
    out = wideframe[0]
    assert out["detected"] == [1, 2, 3]
    _, across_start_mm, _, across_width_mm = \
        frame_job_window_mm(out["scanFile"]["job"], 3)
    assert across_start_mm == pytest.approx(0, abs=0.1)
    assert across_width_mm == pytest.approx(57.6, abs=0.1)
    assert [(t["body"]["window"]["ppi"], t["body"]["window"]["bin"])
            for t in out["scanTasks"]] == [(3001, 1)]
    assert_the_one_window_ends_at_the_3x6x6_end(out)
    assert "past the CCD" not in out["log"]


wideframe3460 = run_fixture("wideframe3460", "wideframe", holder="3x6x6",
                            ppi=3460)


@needs_chrome
def test_page_scans_a_3x6x6_frame_at_the_holder_end_at_3460(wideframe3460):
    out = wideframe3460[0]
    assert [(t["body"]["window"]["ppi"], t["body"]["window"]["bin"])
            for t in out["scanTasks"]] == [(3461, 1)]
    assert_the_one_window_ends_at_the_3x6x6_end(out)
    assert re.search(r"engine: scan: frame 3 at 0\.0\.\.57\.6 mm: 0\.4\d mm "
                     r"at the near edge is past the CCD at 346\d ppi",
                     out["log"]), out["log"][-3000:]


landingasksnoresolution = run_fixture("landingasksnoresolution",
                                      "landingasksnoresolution", holder="auto")


@needs_chrome
def test_page_landing_asks_for_no_resolution(landingasksnoresolution):
    out = landingasksnoresolution[0]
    for text in (out["auto"], out["wide"]):
        assert "Autodetect" in text
        assert "SCAN" in text and "Add scan" not in text
        assert not re.search(r"resolution|ppi|\bMP\b|Dmax", text, re.I), text


def barcode_passes(out):
    return out["previewSetWindows"].count(BARCODE_PASS_WINDOW)


retryframes = run_fixture("retryframes", "retryframes")
retryfailed = run_fixture("retryfailed", "retryfailed",
                          rule=cut_the_first_window_then_drop_every_resume)
rescanframe = run_fixture("rescanframe", "rescanframe")
reloadmidrescan = run_fixture("reloadmidrescan", "reloadmidrescan")
previewretry = run_fixture("previewretry", "previewretry", gate="preview")
previewretrystopped = run_fixture("previewretrystopped", "previewretrystopped",
                                  gate="preview")
retrygreyed = run_fixture("retrygreyed", "retrygreyed")
OTHER_STRIP_MAY_BE_IN = (
    "this strip may no longer be in the scanner: press Add scan")


def row(frame, state, button="", off=False, title=""):
    return {"frame": frame, "state": state, "button": button, "off": off,
            "title": title}


@needs_chrome
def test_page_each_frame_to_retry_has_its_own_button(retryframes):
    out, _, _ = retryframes
    assert out["rows"] == [
        row(1, "retry", "Retry"), row(2, "retry", "Retry"),
        row(3, "retry", "Retry"), row(4, "pending"), row(5, "skipped"),
        row(6, "pending")]


@needs_chrome
def test_page_retry_all_failed_is_there_from_two_frames(retryframes):
    out, _, _ = retryframes
    assert (out["allBefore"], out["allWithOne"]) == (False, False)
    assert out["all"] == {"text": "Retry all failed", "off": False,
                          "title": "", "shown": True}


@needs_chrome
def test_page_retry_confirms_its_frame_without_selecting_it(retryframes):
    pressed = retryframes[0]["pressed"]
    assert pressed["row"] == row(2, "confirmed")
    assert pressed["todo"] == [2] and pressed["sel"] == 6
    assert "1 frame" in pressed["toast"]


@needs_chrome
def test_page_cancel_takes_a_retry_back(retryframes):
    assert retryframes[0]["confirmedAfterTheCancel"] == [4]


@needs_chrome
def test_page_retry_all_failed_scans_them_after_one_countdown(retryframes):
    out, _, _ = retryframes
    assert out["countdowns"] == 1 and out["posted"] == [1, 2, 3]
    assert [r["state"] for r in out["scannedRows"]] == \
        ["done", "done", "done", "pending", "skipped", "pending"]
    assert [r["button"] for r in out["scannedRows"]] == \
        ["Rescan", "Rescan", "Rescan", "", "", ""]
    assert out["decisions"] == [
        [1, "confirmed", True], [2, "confirmed", True],
        [3, "confirmed", True], [4, "pending", False],
        [5, "skipped", False], [6, "pending", False]]


@needs_chrome
def test_page_a_failed_frame_is_scanned_again_by_retry(retryfailed):
    out, _, _ = retryfailed
    assert out["failed"] is True and out["again"]["shown"] is False
    assert out["posted"] == [[1]]


def files_of_frame_2(files):
    return {name: sha for name, sha in files.items() if "1_02" in name}


@needs_chrome
def test_page_cancel_takes_a_rescan_back(rescanframe):
    out, _, _ = rescanframe
    assert out["first"]["row"] == row(2, "done", "Rescan")
    assert out["pressed"] == row(2, "confirmed")
    assert out["confirmedAfterTheCancel"] == [3]


@needs_chrome
def test_page_a_stopped_rescan_leaves_the_first_scan(rescanframe):
    out, _, _ = rescanframe
    first, stopped = out["first"], out["stopped"]
    assert set(files_of_frame_2(first["files"])) == {
        "raw/1_02.dng", "out/1_02.jpg", "out/thumbs/1_02.jpg"}
    assert files_of_frame_2(stopped["files"]) == \
        files_of_frame_2(first["files"])
    assert stopped["record"]["raw"] == first["record"]["raw"]
    assert out["afterAReload"] == {"row": row(2, "done", "Rescan"),
                                   "started": False}


@needs_chrome
def test_page_a_rescan_replaces_the_files_of_the_first_scan(rescanframe):
    rescanned = rescanframe[0]["rescanned"]
    assert rescanned["row"] == row(2, "done", "Rescan")
    assert set(files_of_frame_2(rescanned["files"])) == {
        "raw/1_02_2.dng", "out/1_02_2.jpg", "out/thumbs/1_02_2.jpg"}
    assert rescanned["record"]["raw"]["file"] == "raw/1_02_2.dng"


@needs_chrome
def test_page_a_reload_in_a_rescan_leaves_one_whole_scan(reloadmidrescan):
    before, after = (reloadmidrescan[0][k] for k in ("before", "after"))
    assert after["raw"] in after["files"]
    raws = [name for name in files_of_frame_2(after["files"])
            if name.startswith("raw/")]
    assert raws == [after["raw"]]
    assert after["row"] == row(2, "done", "Rescan")
    if after["raw"] == before["raw"]:
        assert after["files"][after["raw"]] == before["files"][before["raw"]]


@needs_chrome
def test_page_retry_preview_until_the_first_confirm(previewretry):
    out, _, _ = previewretry
    assert out["running"]["shown"] is False
    assert out["good"] == {"text": "Retry preview", "off": False,
                           "title": "", "shown": True}
    assert out["repeating"]["shown"] is False
    for when in ("confirmed", "cancelled", "confirmedThenReloaded",
                 "cleared"):
        assert out[when]["shown"] is False, when


@needs_chrome
def test_page_retry_preview_keeps_a_border_set_by_hand(previewretry):
    border = previewretry[0]["border"]
    assert border["now"] == pytest.approx(border["kept"], abs=0.11)


@needs_chrome
def test_page_retry_preview_after_a_stopped_preview(previewretrystopped):
    out, _, _ = previewretrystopped
    assert out["stopped"]["shown"] and not out["stopped"]["off"]
    assert out["frames"] == 6


@needs_chrome
def test_page_retry_preview_is_greyed_for_another_strip(retrygreyed):
    out, _, _ = retrygreyed
    for when in ("unconfirmedOtherStrip", "unconfirmedUnread"):
        assert (out[when]["shown"], out[when]["off"], out[when]["title"]) == \
            (True, True, OTHER_STRIP_MAY_BE_IN), when
    assert (out["unconfirmedNoPreview"]["shown"],
            out["unconfirmedNoPreview"]["off"]) == (True, False)


@needs_chrome
@pytest.mark.parametrize("when, why", [
    ("usable", ""), ("otherStrip", OTHER_STRIP_MAY_BE_IN),
    ("restartedServer", OTHER_STRIP_MAY_BE_IN),
    ("unread", OTHER_STRIP_MAY_BE_IN),
    ("noControl", "another device controls the scanner (Take over)")])
def test_page_retry_is_greyed_with_its_reason(retrygreyed, when, why):
    now = retrygreyed[0][when]
    assert [r["frame"] for r in now["rows"]] == [1, 2]
    for button in now["rows"] + [now["all"]]:
        assert (button["off"], button["title"]) == (bool(why), why)


@needs_chrome
def test_page_a_greyed_retry_scans_nothing(retrygreyed):
    assert retrygreyed[0]["pressedWhileGreyed"] == {
        "posted": 0, "said": OTHER_STRIP_MAY_BE_IN,
        "row": row(1, "retry", "Retry", True, OTHER_STRIP_MAY_BE_IN)}


@needs_chrome
def test_page_retry_buttons_can_be_pressed_on_a_phone(retrygreyed):
    out, _, _ = retrygreyed
    assert len(out["phone"]) == 3
    for button in out["phone"]:
        assert button["isShown"] and button["isInside"], button
        assert button["height"] >= 44, button


againpicked = run_fixture("againpicked", "again")
againauto = run_fixture("againauto", "again", holder="auto")


@needs_chrome
def test_page_preview_again_keeps_the_pick(againpicked, againauto):
    picked, auto = againpicked[0], againauto[0]
    assert [t["holder"] for t in picked["tasksPosted"]
            if t["kind"] == "preview"] == ["24x217", "24x217"]
    assert barcode_passes(picked) == 0, picked["previewSetWindows"]
    assert [t["holder"] for t in auto["tasksPosted"]
            if t["kind"] == "preview"] == ["auto", "auto"]
    assert barcode_passes(auto) == 2, auto["previewSetWindows"]
    assert auto["scanFile"]["holder"] == AUTODETECTED_24X217
    assert auto["nf"] == picked["nf"] == 6


@needs_chrome
def test_page_preview_again_keeps_the_earlier_preview(againpicked):
    out = againpicked[0]
    assert out["proxyBefore"] == "raw/preview1.dng"
    assert list(out["previewFilesBefore"]) == ["preview1.dng"]
    assert sorted(out["previewFilesAfter"]) == ["preview1.dng",
                                                "preview1_002.dng"]
    assert (out["previewFilesAfter"]["preview1.dng"]
            == out["previewFilesBefore"]["preview1.dng"])
    assert out["proxyAfter"] == "raw/preview1_002.dng"
    assert out["proxyReopened"] == "raw/preview1_002.dng"


@needs_chrome
def test_page_preview_again_names_both_pictures_in_the_log(againpicked):
    out = againpicked[0]
    saved = lines_on(out["scanLog"], "preview.saved")
    assert [(line["file"], line["preview"]) for line in saved] == [
        ("raw/preview1.dng", 1), ("raw/preview1_002.dng", 1)]
    assert {"raw/" + name for name in out["previewFilesAfter"]} == \
        {line["file"] for line in saved}
    assert lines_on(out["scanLog"], "preview.not_saved") == []


oldscan = run_fixture("oldscan", "oldscan")


@needs_chrome
def test_page_reopens_a_scan_from_before_holder_definitions(oldscan):
    out = oldscan[0]
    assert out["holderGiven"] == "24x217"
    assert (out["nf"], out["planned"]) == (6, 6)
    assert out["err"] is False, out["said"]


def answer_the_holders_with_not_found(px, head):
    if head.startswith("GET /api/holders "):
        return [("status", HTTP_NOT_FOUND)]
    return None


HTTP_UNPROCESSABLE = 422


def refuse_the_holder_key_of_the_preview(px, head):
    if head.startswith("POST /api/tasks "):
        return [("reply", (HTTP_UNPROCESSABLE,
                           b'{"error":"unknown key \\"holder\\""}'))]
    return None


oldserver = run_fixture("oldserver", "oldserver",
                        rule=answer_the_holders_with_not_found)
oldserverreview = run_fixture("oldserverreview", "oldserverreview",
                              rule=answer_the_holders_with_not_found)
oldpreview = run_fixture("oldpreview", "oldpreview",
                         rule=refuse_the_holder_key_of_the_preview)
SCAN_SERVER_TOO_OLD = "the scan server is older than this page: update it"


@needs_chrome
def test_page_says_the_scan_server_is_too_old(oldserver, oldserverreview,
                                             oldpreview):
    landed, posted = oldserver[0], oldpreview[0]
    reviewed = oldserverreview[0]
    assert (reviewed["said"], reviewed["err"]) == (SCAN_SERVER_TOO_OLD, True)
    assert (landed["said"], landed["err"]) == (SCAN_SERVER_TOO_OLD, True)
    assert landed["holder"] == ["", SCAN_SERVER_TOO_OLD]
    assert (posted["said"], posted["err"]) == (SCAN_SERVER_TOO_OLD, True)


def focus_map_bucket(window):
    return int(window["ppi"] * window["bin"] / 50 + 0.5) * 50


@needs_chrome
def test_page_each_probing_frame_starts_from_the_last_result(full):
    _, out, box, _ = full
    searched = [t for t in out["tasks"] if t["src"] == "probe"]
    assert [t["body"]["frames"] for t in searched] == [[1], [2], [3]]
    fr = by_frame(out["scanLanded"])
    found = []
    for t in searched:
        c, s = t["scan"], t["step"]
        assert t["body"]["focus"]["sweep"] == [c - s, c + s]
        assert t["more"] == [c + 2 * s]
        fo = fr[t["body"]["frames"][0]]["focus"]
        assert fo["source"] == "probe"
        w = t["body"]["window"]
        assert fo["scale"] == w["ppi"] * w["bin"]
        assert abs(fo["offset"] - (c + bracketed_peak_of_crops_1_2_3(s))) \
            <= 1, (fo, c, s)
        assert [o for o, _ in fo["crops"]] == [c - s, c + s, c + 2 * s]
        assert fo["expected"] == c and fo["peak"] is not None, fo
        found.append(fo["offset"])
    assert searched[0]["scan"] == 0
    for t, f in zip(searched[1:], found):
        assert abs(t["scan"] - f) <= t["step"], (t["scan"], f)
    w56 = [t for t in out["tasks"] if t["body"]["frames"] == [5, 6]][0]
    assert abs(w56["body"]["focus"]["offset"] - found[2]) <= \
        searched[2]["step"]
    assert fr[5]["focus"]["source"] == "offset" and \
        fr[5]["focus"] == fr[6]["focus"]
    sf = out["scanLanded"]["focus"]
    for n in (1, 2, 3):
        assert re.search(r"(?m)^frame %d = " % n, sf), sf
    w = searched[0]["body"]["window"]
    m = re.search(r"(?m)^24x217 %d peaks (.*)$" % focus_map_bucket(w),
                  out["map"])
    assert m and m.group(1).count("/3/") >= 1, out["map"]


broken = run_fixture("broken", "broken", alone=True,
                     rule=cut_the_first_window_then_drop_every_resume)


@needs_chrome
def test_page_a_transfer_broken_past_a_second_stops_the_scan_and_says_so(
        broken):
    out, box, _ = broken
    cuts = [n for _, n in out["cut"]]
    assert cuts[0] == FIRST_WINDOW_CUT_BYTES and not any(cuts[1:]), cuts
    [(wid, state, frames, _)] = out["tasks"]
    assert (state, frames) == ("failed", [1]), out["tasks"]
    opens = [int(m.group(2)) for m in map(WS_OPEN_TASK_FROM.match,
                                          out["heads"])
             if m and m.group(1) == str(wid)]
    assert opens[0] == 0 and all(o > 0 for o in opens[1:]) and \
        len(opens) == len(cuts), (opens, cuts)
    assert page_lag_failures(box) == [1000], page_lag_failures(box)
    assert out["status"] == "frame 1: this computer fell behind the scanner", \
        out["status"]
    assert out["said"] == "frame 1: this computer fell behind the scanner: nothing kept", \
        out["said"]
    assert out["landed"] == [] and out["retry"] == [1], out


def cut_the_first_windows_end_then_drop_its_first_resume(px, head):
    if not is_window(px, head):
        return None
    task = int(WS_OPEN_TASK_FROM.match(head).group(1))
    px.first_window = getattr(px, "first_window", task)
    if task != px.first_window:
        return None
    px.n = getattr(px, "n", 0) + 1
    return {1: [("cut_at_its_end", True)], 2: [("cut", 0)]}.get(px.n)


cutnext = run_fixture(
    "cutnext", "cutnext", alone=True,
    rule=cut_the_first_windows_end_then_drop_its_first_resume)
A_RUNNING_TASKS_DATA_SOCKET_OPENS_WITHIN_S = 1.0


def data_opens_of(out, task):
    return [(at, int(m.group(2))) for at, m in
            ((at, WS_OPEN_TASK_FROM.match(line))
             for at, line in out["dataOpenedAt"])
            if m and int(m.group(1)) == task]


@needs_chrome
def test_page_a_cut_transfer_never_holds_up_the_next_tasks_data(
        cutnext, pages):
    out, _, _ = cutnext
    [(first, *one), (second, *six)] = out["tasks"]
    assert (one[:2], six[:2]) == (["done", [1]], ["done", [6]]), out["tasks"]
    assert sorted(out["landed"]) == [1, 6], out
    assert [n for _, n in out["cut"]] == ["end", 0], out["cut"]
    firsts = [o for _, o in data_opens_of(out, first)]
    assert len(firsts) >= 3 and firsts[0] == 0 and \
        all(o > 0 for o in firsts[1:]), firsts
    second_ran_at_s = out["ranAtMs"][str(second)] / 1000
    second_opened_at_s = data_opens_of(out, second)[0][0]
    opened_after_s = pages.clock.at_s(second_opened_at_s) - \
        pages.clock.at_s(second_ran_at_s)
    assert opened_after_s < A_RUNNING_TASKS_DATA_SOCKET_OPENS_WITHIN_S, \
        (opened_after_s, out["dataOpenedAt"])
    assert second_opened_at_s < data_opens_of(out, first)[-1][0], \
        out["dataOpenedAt"]
    assert "nothing kept" not in out["said"], out["said"]


RECORDS_GONE = 4410
WINDOW_CUT_WELL_BEFORE_ITS_END_BYTES = 1 << 20
EVENTS_HELD_PAST_THE_RECORDS_GONE_CLOSE_S = 0.3
NEXT_TASK_BEGUN_AFTER_IT_RUNS_S = 0.3


def records_gone_closed_for(px, s):
    return any(code == RECORDS_GONE and px.clock.now_s() - at >= s
               for at, code in px.data_closed_with)


def cut_the_first_window_then_meet_its_failure_on_the_data_socket_first(
        px, head, is_the_page_ready_for_the_failure=lambda px: True):
    if not is_window(px, head):
        return None
    task = int(WS_OPEN_TASK_FROM.match(head).group(1))
    px.first_window = getattr(px, "first_window", task)
    if task != px.first_window:
        return None
    px.n = getattr(px, "n", 0) + 1
    if px.n == 1:
        return [("cut", WINDOW_CUT_WELL_BEFORE_ITS_END_BYTES)]
    px.events_held = lambda: not records_gone_closed_for(
        px, EVENTS_HELD_PAST_THE_RECORDS_GONE_CLOSE_S)
    try:
        tasks = px.tasks_now()
    except OSError:
        return [("cut", 0)]
    next_runs = any(t["state"] == "running" and t["id"] > task
                    for t in tasks.values())
    if tasks.get(task, {}).get("state") == "failed" and next_runs and \
            is_the_page_ready_for_the_failure(px):
        return [("delay", NEXT_TASK_BEGUN_AFTER_IT_RUNS_S)]
    return [("cut", 0)]


goneunseen = run_fixture(
    "goneunseen", "goneunseen", alone=True,
    rule=cut_the_first_window_then_meet_its_failure_on_the_data_socket_first)


@needs_chrome
def test_page_a_failed_tasks_records_gone_before_its_snapshot_still_say_why(
        goneunseen):
    out, box, _ = goneunseen
    assert RECORDS_GONE in [code for _, code in out["dataClosedWith"]], \
        out["dataClosedWith"]
    first = out["tasks"][0]
    assert (first[1], first[2]) == ("failed", [1]), out["tasks"]
    [said] = [line for line in out["said"].split(" \u00b7 ")
              if line.startswith("frame 1: ")]
    assert said in ("frame 1: not written: this computer fell behind the scanner",
                    "frame 1: this computer fell behind the scanner: nothing kept"), out["said"]
    assert page_lag_failures(box) == [2000], page_lag_failures(box)


EVENT_STREAM_BACKS_OFF_MARK = "GET /_proxy/events-backing-off HTTP/1.1"


def cut_the_first_window_then_meet_its_failure_while_the_events_back_off(
        px, head):
    return cut_the_first_window_then_meet_its_failure_on_the_data_socket_first(
        px, head, lambda px: EVENT_STREAM_BACKS_OFF_MARK in px.heads)


gonebackoff = run_fixture(
    "gonebackoff", "gonebackoff", alone=True,
    rule=cut_the_first_window_then_meet_its_failure_while_the_events_back_off)


@needs_chrome
def test_page_records_gone_while_the_event_stream_backs_off_ask_it_at_once(
        gonebackoff):
    out, box, _ = gonebackoff
    assert RECORDS_GONE in [code for _, code in out["dataClosedWith"]], \
        out["dataClosedWith"]
    heads = out["heads"]
    backing_off = heads.index(EVENT_STREAM_BACKS_OFF_MARK)
    assert any(h.startswith("GET /api/tasks/events")
               for h in heads[backing_off:]), heads[backing_off:]
    first = out["tasks"][0]
    assert (first[1], first[2]) == ("failed", [1]), out["tasks"]
    [said] = [line for line in out["said"].split(" \u00b7 ")
              if line.startswith("frame 1: ")]
    assert said in ("frame 1: not written: this computer fell behind the scanner",
                    "frame 1: this computer fell behind the scanner: nothing kept"), out["said"]


def page_lag_failures(box):
    log = (box / "ftwebd.out").read_text(errors="replace")
    return [int(ms) for ms in re.findall(
        r"data: the page let the scanner wait (\d+) ms at record \d+: "
        r"failing this scan now", log)]


def page_retry_waits_ms():
    r = subprocess.run(
        [NODE, "-e", "eval(require('fs').readFileSync(process.argv[1], 'utf8')"
         " + ';process.stdout.write(JSON.stringify(RETRY.waitsMs))')",
         str(WWW / "retry.js")], capture_output=True, text=True)
    assert r.returncode == 0, r.stderr
    return json.loads(r.stdout)


def sancho_reader_timeout_ms(tmp_path):
    src, exe = tmp_path / "reader_timeout.c", tmp_path / "reader_timeout"
    src.write_text('#include <stdio.h>\n#include "sc_data.h"\n'
                   "int main(void) {\n"
                   '  printf("%lu", (unsigned long)SC_DATA_READER_TIMEOUT_MS);\n'
                   "  return 0;\n}\n")
    subprocess.run(["cc", "-std=c99", "-I", str(ROOT / "sancho" / "core"),
                    str(src), "-o", str(exe)], check=True)
    return int(subprocess.run([str(exe)], capture_output=True, text=True,
                              check=True).stdout)


def test_page_data_stream_gives_up_before_sancho_fails_its_task_for_no_reader(
        tmp_path):
    assert sum(page_retry_waits_ms()) < sancho_reader_timeout_ms(tmp_path)


replayed = run_fixture("replayed", "replay", gate="preview", alone=True)


@needs_chrome
def test_page_reload_mid_preview_replays_from_the_records_kept(replayed):
    out, box, _ = replayed
    assert out["mid"]["open"] and out["mid"]["frames"] < 6
    rs = check_every_record_once_in_order_and_acked(out, "pvRecs", out["pvId"])
    assert out["linesEnd"] == PREVIEW_IMAGE_LINES == \
        sum(1 for t, _, _ in rs if t == REC_IMAGE)
    head = next(b for t, _, b in rs if t == REC_HEADER).decode()
    assert "\nbits=8\n" in head and "\nencoding=sqrt1\n" in head, head
    px, rgb, sqrt1_bytes, cal_bytes = 666, 3, 1, 2
    assert {len(b) for t, _, b in rs if t == REC_IMAGE} == \
        {px * rgb * sqrt1_bytes}
    assert {len(b) for t, _, b in rs if t == REC_CAL} == {px * rgb * cal_bytes}
    gets = [int(m.group(2)) for m in map(WS_OPEN_TASK_FROM.match,
                                         out["heads"])
            if m and m.group(1) == str(out["pvId"])]
    assert gets[0] == 0 and max(gets) > 0, gets
    assert 0 < out["linesMid"] < PREVIEW_IMAGE_LINES
    assert out["confirmedMid"] and out["pvJobMid"] is None
    assert out["f1After"] == out["f1Mid"] == out["f1End"]
    assert out["state1"] == "confirmed" and out["clicks1"] == [1, 0, 0, 0]
    assert out["nf"] == out["marksN"] == 6
    assert re.findall(r"^\[frame (\d+)\]", out["job"], re.M) == \
        [str(n) for n in range(1, 7)]
    assert re.findall(r"^\[frame (\d+)\]", out["pvJob"], re.M) == \
        [str(n) for n in range(1, 7)]
    assert not (box / "strips").exists()


reopened = run_fixture("reopened", "reopen", alone=True)


@needs_chrome
def test_page_reopened_strip_reads_opfs_not_the_box(reopened):
    out, box, _ = reopened
    assert out["nfBefore"] == out["nf"] == out["nfReload"] == 6
    assert "another browser" not in out["said"]
    heads = out["heads"]
    marks = [i for i, h in enumerate(heads)
             if h == "GET /_proxy/mark HTTP/1.1"]
    between_the_marks = heads[marks[0]:marks[1]]
    assert not [h for h in between_the_marks
                if WS_OPEN_TASK_FROM.match(h)], between_the_marks
    assert not (box / "strips").exists()


@needs_chrome
def test_page_acks_each_preview_record_once(reopened):
    out, _, _ = reopened
    rs = check_every_record_once_in_order_and_acked(out, "pvRecs", out["pvId"])
    acks = [h for h in out["heads"] if WS_ACK_TASK_COUNT.match(h) and
            WS_ACK_TASK_COUNT.match(h).group(1) == str(out["pvId"])]
    assert len(acks) > 1


@needs_chrome
def test_page_socket_keeps_the_scanner_going(reopened):
    out, box, _ = reopened
    check_every_record_once_in_order_and_acked(out, "pvRecs", out["pvId"])
    log = (box / "ftwebd.out").read_text(errors="replace")
    m = re.search(r"read 4795 x \d+ B\n(?:.*\n)*?ftwebd: data: scanner waited "
                  r"for the page (\d+)x, (\d+) ms in all, longest (\d+) ms",
                  log)
    assert m, log[-2000:]
    longest_wait_ms_allowed = 250
    assert int(m.group(3)) < longest_wait_ms_allowed, m.group(0)


@needs_chrome
def test_page_strip_missing_from_opfs_is_said_never_read_back(reopened):
    o, box, _ = reopened
    out = dict(o["missing"], strip=o["strip"])
    assert out["cleared"]
    assert out["said"] == "preview: scan data is on another browser: " \
        "rescan", out["said"]
    assert out["err"] and out["nf"] == 0
    assert out["opfs"] == []
    assert not (box / "strips").exists()


job_queue = run_fixture("job_queue", "jobQueue")


@needs_chrome
def test_page_one_task_per_window_queue(job_queue):
    out, box, dl = job_queue
    s = out["strip"]
    assert out["blockerBeforeDelete"] == "waiting", out["blockerBeforeDelete"]
    assert out["stopOn"] == [False, "scanning"]
    assert out["stopped"] == [["stopped", "deleted"]]
    q = out["queued"]
    assert [t[2] for t in q if t[1] == "queued"] == [[1], [2], [4, 5]]
    assert out["bodyQueued"]["focus"] == {"offset": -300}
    assert out["bodyQueued"]["then"] == "wait"
    assert out["badges"] == ["queued"] * 4
    assert out["labelsQueued"] == ["1 queued", "2 queued", "3 pending",
                                   "4 queued", "5 queued", "6 pending"]
    after = [t for t in out["afterOut"] if t[1] == "queued"]
    assert [t[2] for t in after] == [[1], [2], [4]]
    assert after[2][3] != q[-1][3] and after[2][3].startswith("w04_h")
    assert out["badge5"] == "pending"
    assert out["before"] == out["after"] == after
    assert out["badgesAfter"] == ["queued", "queued", "queued", "pending"]
    assert out["jobLeft"] == "Scanning · 3 frames left"
    assert out["cleared"] == ["retry", "retry", "retry"]
    assert out["labelsCleared"] == ["1 retry", "2 retry", "3 pending",
                                    "4 retry", "5 pending", "6 pending"]
    assert out["landed"] == [2]
    files = set(out["opfs"])
    assert any(re.fullmatch(r"w02_h[0-9a-f]{8}@\d+\.\d+\.rec", f)
               for f in files)
    assert not any(re.fullmatch(r"w01_h[0-9a-f]{8}@\d+\.\d+\.rec", f) and
                   f in out["opfsWhole"] for f in files)
    assert not (box / "strips").exists()
    fr = by_frame(out["scanEnd"])
    assert fr[1]["raw"] is None
    assert fr[2]["raw"]["file"] == "raw/1_02.dng"
    assert fr[2]["focus"]["offset"] == -300 and \
        fr[2]["focus"]["source"] == "offset" and fr[2]["focus"]["crops"] == []
    assert "name" not in out["ops"], out["ops"]


def withhold_window_data_until_proxy_opened(px, head):
    return [("cut", 0)] if is_window(px, head) and not px.open else None


lostwin = run_fixture("lostwin", "fail", alone=True,
                      rule=withhold_window_data_until_proxy_opened)


@needs_chrome
def test_page_lost_window_data_stops_the_scan_and_the_page_says_so(lostwin):
    out, box, dl = lostwin
    assert out["cut"] and all(n == 0 for _, n in out["cut"])
    assert out["bad"] == "frame 1: not written: lost touch with the scanner", \
        out["bad"]
    assert out["landedFail"] == [] and out["landed"] == []
    assert not out["restarted"]
    assert out["said"] == "frame 1: this computer fell behind the scanner", \
        out["said"]
    assert out["state"] == [["failed", "this computer fell behind the scanner"]], out["state"]
    assert page_lag_failures(box) == [2000], page_lag_failures(box)
    assert not any(h.startswith("DELETE /api/tasks/%d " % out["tid"])
                   for h in out["heads"])


@needs_chrome
def test_page_preview_again_drops_the_ended_task_first(replayed):
    out = replayed[0]["again"]
    assert len(out["first"]) == 1
    assert "exists" not in out["said"], out["said"]
    assert out["midOpen"]
    assert [p[1:] for p in out["previews"]] == [["strip", "done"]]
    assert out["previews"][0][0] != out["first"][0]
    assert out["nf"] == 6


def drop_the_first_preview_open(px, head):
    if not is_preview(px, head):
        return None
    px.n = getattr(px, "n", 0) + 1
    return [("cut", 0)] if px.n == 1 else None


livebar = run_fixture("livebar", "live", rule=drop_the_first_preview_open,
                      gate="preview")


@needs_chrome
def test_page_live_bar(livebar):
    out, box, _ = livebar
    gets = [h for h in out["heads"] if WS_OPEN_TASK_FROM.match(h) and
            WS_OPEN_TASK_FROM.match(h).group(1) == str(out["pvId"])]
    assert len(gets) >= 2 and \
        WS_OPEN_TASK_FROM.match(gets[1]).group(2) == "0", gets
    assert out["invDefault"] == 1
    d = out["during"]
    assert d["open"] and d["n"] > 0, d
    assert d["lit"] > 0.9 * d["px"], d
    assert d["w"] == out["lines"] == PREVIEW_IMAGE_LINES and d["h"] == 666, d
    assert out["invDuring"] is False
    refused = out["refusedWhileStreaming"]
    assert refused["isStillStreaming"]
    assert refused["atMs"]
    assert all(later - earlier > refused["reprintEveryMs"] / 2 for
               earlier, later in itertools.pairwise(refused["atMs"])), refused
    positive_so_far = out["invLive"]
    assert positive_so_far["open"] and \
        positive_so_far["pressed"] == "true", positive_so_far
    assert positive_so_far["dense"] > 1.5 * positive_so_far["thin"], \
        positive_so_far
    p = out["plainLive"]
    assert p["open"] and p["dense"] < p["thin"], p
    assert out["invAfter"] is False
    e = out["plain"]
    assert e["dense"] < e["thin"], e
    i = out["inverted"]
    assert out["stripPrints"] >= 2
    assert i["pressed"] == "true" and i["dense"] > 1.5 * i["thin"], i
    assert out["back"]["pressed"] == "false"
    assert out["back"]["sum"] == e["sum"]
    assert out["togglePrints"] == 0, out
    assert out["emulsionPrints"] == 1, out
    assert out["films"] == ["generic-bw", "kodak-t-max-100"], out["films"]
    assert out["paperOff"] is True
    assert out["papers"] == ["", "ilford-fb-grade-2", "ilford-fb-grade-3",
                             "ilford-fb-grade-4", "ilford-fb-warmtone",
                             "ilford-fb-selenium", "adox-mcc-110"], out
    assert out["paperPrints"] >= 1, out
    feeds, moved = out["feeds"]
    assert feeds >= 1 and moved == feeds, out["feeds"]


edits = run_fixture("edits", "edits")


@needs_chrome
def test_page_frame_edits_end_to_end(built, edits):
    out, _, _ = edits
    assert out["blockerBeforeDelete"] == "waiting", out["blockerBeforeDelete"]
    assert out["draw"]["n"] == 7 and out["draw"]["type"] == "user"
    assert "under the minimum" in out["draw"]["small"]
    not_drawn = "the frame could not be drawn: reload the page"
    assert out["draw"]["redrawFailsAfterRefusal"] == \
        [out["draw"]["small"], not_drawn], out["draw"]
    assert out["draw"]["cropOfUndrawableFrame"] == [1, "", not_drawn], \
        out["draw"]
    assert out["draw"]["pickedWhileUndrawableFrameDraws"] == [True, ""], \
        out["draw"]
    assert out["draw"]["noiseReductionRefusedOnce"] == \
        [True, "kept", "noise reduction on the preview: it could not run: "
         "the preview shows the frame without it", ""], out["draw"]
    assert out["split"]["n"] == 8 and out["split"]["type"] == "user"
    assert out["merge"] == [1, 2, 3, 4, 5, 6, 7], out["merge"]
    assert out["dvorak"] == out["merge"] and out["buttons"] == out["merge"]
    assert len(out["undone"]) == 8 and len(out["redone"]) == 7, out
    assert 10 in out["undone"] and 10 not in out["redone"], out
    entry, rederived, job, engine, probe = out["undoProbe"]
    assert [rederived, job, engine] == [not entry] * 3, out["undoProbe"]
    assert probe == int(not entry), out["undoProbe"]
    undo_stack_max = 50
    assert 0 < out["cap"] <= undo_stack_max, out
    assert out["capOldGone"] is True, out
    assert out["own"]["one"] == [1], out["own"]
    assert out["own"]["frames"] == [out["own"]["num"]], out["own"]
    assert out["own"]["name2"] != out["own"]["name1"]
    assert out["halfBefore"] == "pending" and out["halfState"] == "confirmed"
    w, h = jpeg_size(base64.b64decode(out["halfJpeg"]))
    block = out["halfJob"].split("[frame 6]", 1)[1].split("[frame ", 1)[0]
    along, across = map(float, re.search(
        r"^window = [\d.]+ [\d.]+ ([\d.]+) ([\d.]+)", block, re.M).groups())
    own = max(along, across)
    assert 23.5 <= own <= 25, (along, across)
    ppi = out["halfTask"]["body"]["window"]["ppi"]
    expected = round(own * ppi / 25.4)
    pixel_grid_slack = max(2, round(expected / 100))
    assert abs(max(w, h) - expected) <= pixel_grid_slack, \
        (w, h, expected, along, across)
    assert 7 in out["reload"]["frames"]
    assert out["reload"]["undo"] == "0/0" and out["reload"]["off"] is True


RUN_PAGE_KEYWORDS_BY_FIXTURE["sliders"] = dict(mode="sliders")


@pytest.fixture(scope="module")
def sliders(pages):
    return pages.get("sliders")[0]


@needs_chrome
def test_page_sliders_move_the_print_and_let_the_keys_go(sliders):
    out = sliders
    names = ["Cyan", "Magenta", "Yellow", "Density",
             "Blacks", "Shadows", "Highlights", "Whites"]
    at_rest = {name: ["0", 0] for name in names}
    assert out["atRest"] == at_rest and list(out["atRest"]) == names
    lifted = dict(at_rest, Shadows=["+100", 100])
    assert out["dragged"] == lifted
    assert out["bigDragged"][2] > out["bigAtRest"][2]
    assert out["focusAfterDrag"] == "BODY"
    assert out["other"] == at_rest
    assert out["afterArrow"] == lifted
    assert out["doubleClicked"] == at_rest
    assert out["bigDoubleClicked"] == out["bigAtRest"]


@needs_chrome
def test_page_sliders_show_a_value_past_their_end_until_moved(sliders):
    assert sliders["beyond"]["Cyan"] == ["+34", 15]
    assert sliders["steppedBeyond"]["Cyan"] == ["+35", 15]
    assert sliders["focusedBeyond"]["Cyan"] == ["+33", 15]
    text, thumb = sliders["movedFromBeyond"]["Cyan"]
    assert 5 <= thumb <= 10 and text == "+%d" % thumb


@needs_chrome
def test_page_slider_buttons_and_up_down_after_a_drag_move_one_step(sliders):
    assert sliders["stepped"]["Magenta"] == ["+2", 2]
    assert sliders["stepped"]["Blacks"] == ["-1", -1]
    text, dragged = sliders["yellowDragged"]["Yellow"]
    assert sliders["yellowUp"]["Yellow"][1] == dragged + 2
    assert sliders["yellowDown"]["Yellow"][1] == dragged + 1
    assert sliders["frameAfterUpAndDown"] == 1
    assert sliders["afterAPressElsewhere"] == sliders["yellowDown"]
    assert sliders["upAfterAButton"]["Magenta"] == ["+4", 4]
    assert sliders["upOnTheNextFrame"] == sliders["atRest"]
    assert sliders["toneEnd"]["Shadows"] == ["+100", 100]


@needs_chrome
def test_page_sliders_keep_tone_on_black_and_white_and_reset_it(sliders):
    names = ["Density", "Blacks", "Shadows", "Highlights", "Whites"]
    assert list(sliders["blackAndWhite"]) == names
    assert sliders["blackAndWhite"]["Whites"] == ["-100", -100]
    assert sliders["reset"] == {name: ["0", 0] for name in names}


RUN_PAGE_KEYWORDS_BY_FIXTURE["speed"] = dict(mode="speed")


@pytest.fixture(scope="module")
def speed(pages):
    return pages.get("speed")[0]


@needs_chrome
def test_page_clicks_show_at_once_and_renders_coalesce(speed):
    out = speed
    assert out["clickKeys"] == "+5,0,0,0", out["clickKeys"]
    assert out["clickOps"]["clicks"] == 5, out["clickOps"]
    assert 1 <= out["clickOps"].get("previewPrint", 0) <= 2, out["clickOps"]
    assert out["clickBig"] == out["singleBig"]
    assert out["turnOps"].get("rotate") == 1, out["turnOps"]
    assert "rotation" not in out["turnOps"], out["turnOps"]
    assert out["pickFresh"] == ["0,2,0,0/90", True], out["pickFresh"]
    assert out["readFail"] == [False, True], out["readFail"]
    assert out["readFailSaid"] == [
        "the frames' colour settings could not be read: reload the page",
        True], out["readFailSaid"]
    assert out["pickHeld"] == "1,2,0,0/90", out["pickHeld"]
    q = out["resyncSeq"]
    assert q.index(">clicks") < q.index("<printGet"), q
    assert q.index(">rotate") < q.index("<rotation"), q
    assert out["resync"] == ["2,2,0,0/180", True], out["resync"]
    assert out["split"] == "2,2,0,0/270", out["split"]
    assert out["oldStrip"] is False


@needs_chrome
def test_page_pick_reads_the_page_maps_one_print_at_most(speed):
    ops = speed["pickOps"]
    assert not {"printGet", "rotation"} & set(ops), ops
    assert ops.get("previewPrint:2", 0) <= 1, ops


@needs_chrome
def test_page_job_list_rows_survive_a_snapshot(speed):
    assert speed["rowSame"] is True


@needs_chrome
def test_page_picks_redraw_only_the_marks(speed):
    assert speed["liveSets"] == 0
    assert speed["ringed"] == [4]


@needs_chrome
def test_page_landed_window_leaves_the_controls_alone(speed):
    ops = speed["land"]
    assert not {"printGet", "rotation"} & set(ops), ops
    assert speed["nameKept"] == "typing"


@needs_chrome
def test_page_frame_seen_again_prints_from_the_cache(speed):
    assert "previewPrint:2" not in speed["cacheBack"], speed["cacheBack"]
    assert speed["cacheClick"].get("previewPrint") == 1, speed["cacheClick"]
    assert speed["cacheClick"].get("previewPrint:2") == 1, \
        speed["cacheClick"]
    assert "previewPrint" not in speed["cacheUnclick"], speed["cacheUnclick"]


@needs_chrome
def test_page_quick_call_passes_a_queued_heavy_one(speed):
    assert speed["jump"] == ["stripPrint", "previewPrint",
                             "stripPrint"], speed["jump"]


ONLY_WATCHES = ("another device took over the scanner: this page only watches "
                "(Confirm takes it back once it is free)")
two = run_fixture("two", "viewer")


@needs_chrome
def test_page_viewer_gets_no_image_data(two):
    out, _, _ = two
    assert out["viewerTko"]
    assert out["viewerSt"].startswith("another device controls the scanner")
    rows = out["viewerJobs"]
    assert rows[0] == ["Task", "Frames", "State"]
    assert any(r[1] == "1, 2" and r[2] == "waiting" for r in rows[1:]) or \
        any(r[1] == "1" and r[2] == "waiting" for r in rows[1:]), rows
    urls = out["viewerUrls"]
    assert "POST /api/session" in urls and "GET /api/tasks" in urls
    assert not [u for u in urls if "/api/strips/" in u or "focus.txt" in u
                or "dmax.txt" in u
                or "/data" in u or "/ack" in u]
    assert out["viewerScan"] == "no token: claim the session first"


@needs_chrome
def test_page_take_over_ends_the_first_devices_job(two):
    out, _, _ = two
    assert out["aTko"] and out["aSt"] == ONLY_WATCHES
    assert [x for x in out["aTasks"] if x[1] != "done"] == \
        [[out["aTasks"][-1][0], "stopped", "job ended"]]


@needs_chrome
def test_page_take_over_queues_the_rest(two):
    out, box, _ = two
    s = out["strip"]
    again = [t for t in out["requeued"]
             if t[1] in ("queued", "running", "waiting")]
    assert again and again[-1][2] == [1], out["requeued"]
    last = out["bTasks"][-1]
    assert last[1] == "done" and last[2] == [1], out["bTasks"]
    raw = by_frame(out["bScan"])[1]["raw"]
    assert (raw["file"], raw["task"]) == ("raw/1_01.dng", last[0]), raw
    assert raw["boot"] == out["bBoot"], raw
    assert "scans/%s/raw/1_01.dng" % out["folder"] in out["bFiles"], \
        out["bFiles"]
    led = out["bLedger"]
    sancho_ledger_tasks = 4
    assert 2 <= len(led) <= sancho_ledger_tasks, led
    assert all(r["boot"] == out["bBoot"] and r["scan"] == fnv1a_32(s)
               for r in led), led
    stopped = [r for r in led if r["result"] == "stopped"]
    assert [(r["kind"], r["frame"], r["reason"], r["whole"])
            for r in stopped] == [("scan", 1, "job ended", False)], led
    assert led[-1] == {"boot": out["bBoot"], "id": last[0] & 0xffff,
                       "scan": fnv1a_32(s), "kind": "scan",
                       "frame": 1, "result": "done", "reason": "",
                       "whole": True}, led


FNV1A_32_OFFSET_BASIS, FNV1A_32_PRIME = 0x811C9DC5, 0x01000193


def fnv1a_32(text):
    h = FNV1A_32_OFFSET_BASIS
    for byte in text.encode():
        h = ((h ^ byte) * FNV1A_32_PRIME) & 0xFFFFFFFF
    return h


def check_end_to_end(tmp_path, out, box):
    s = out["strip"]
    assert not (box / "dmax.txt").exists()
    assert out["holder"].startswith("Autodetect")
    assert out["recent"] == "no scans yet"
    assert re.fullmatch(r"[0-9a-f]{32}", out["token"])
    assert re.fullmatch(r"\d{4}-\d\d-\d\d_001", out["folder"]), out["folder"]
    assert s == out["folder"] + ".preview1"
    sf = out["scanFile"]
    assert sf["created"].startswith(s[:10] + "T"), sf
    assert (sf["holder"], sf["ppi"], sf["jpeg"], sf["emulsion"], sf["paper"],
            sf["detected"], sf["job"]) == (
        {"choice": "auto", "type": None, "code": None, "note": ""}, 525,
        True, "generic-neg", "", None, None), sf
    assert out["scanLast"]["holder"] == AUTODETECTED_24X217, \
        out["scanLast"]["holder"]
    assert not (box / "strips").exists()
    assert not (box / "ledger.txt").exists()
    assert out["mid"]["open"] and out["mid"]["frames"] < 6
    assert out["confirmedMid"]
    assert out["f1End"] == out["f1Mid"] and out["state1"] == "confirmed"
    assert out["noThumbs"]
    assert out["statesEnd"] == ["confirmed", "confirmed", "pending",
                                "pending", "pending", "pending"]
    assert out["labelsEnd"] == ["1 confirmed", "2 confirmed", "3 pending",
                                "4 pending", "5 pending", "6 pending"]
    assert re.findall(r"^\[frame (\d+)\]", out["previewJob"], re.M) == \
        [str(n) for n in range(1, 7)]
    last = by_frame(out["scanLast"])
    assert (out["scanLast"]["emulsion"], out["scanLast"]["paper"]) == \
        ("generic-neg", "")
    assert [(n, f["name"], f["cmyd"], f["rotate"]) for n, f in
            sorted(last.items())] == [
        (1, "", [2, -1, 0, 0], 90), (2, "dog", [0, 0, 0, 1], 90),
        (3, "", [0, 0, 0, 0], 0), (4, "", [0, 0, 0, 0], 0),
        (5, "", [0, 0, 0, 0], 0), (6, "", [0, 0, 0, 0], 0)]
    fr = by_frame(out["scanLanded"])
    assert [(n, f["decision"], f["ppi"], f["focus_probe"]) for n, f in
            sorted(fr.items())] == [
        (1, "confirmed", 525, 1), (2, "confirmed", 525, 1),
        (3, "confirmed", 525, 1), (4, "skipped", 525, 1),
        (5, "confirmed", 525, 0), (6, "confirmed", 525, 0)]
    assert out["panel5"] == {"ppi": "525", "probe": False, "off": False}
    assert out["wakeScan"]["req"] >= 1 and out["wakeScan"]["held"] == 1
    assert out["wakeEnd"]["held"] == 0 and out["wakeEnd"]["rel"] >= 1
    assert out["halfBefore"] == "pending"
    assert out["halfState"] == "confirmed"
    w0 = re.findall(r"window = (\S+) (\S+) (\S+)", out["before"])
    w1 = re.findall(r"window = (\S+) (\S+) (\S+)", out["after"])
    assert w1[:2] == w0[:2] and w1[3:] == w0[3:]
    assert float(w1[2][2]) < float(w0[2][2]) - 1
    assert out["keptHalfWhileDragged"] == out["keptHalfBeforeDrag"]
    t1, t2 = out["tasks"][0], out["tasks"][3]
    assert [t["body"]["frames"] for t in out["tasks"][:4]] == \
        [[1], [2], [3], [5, 6]]
    for t in out["tasks"][:4]:
        b = t["body"]
        assert list(b) == ["strip", "kind", "name", "window", "focus",
                           "frames", "then", "holder"]
        assert (b["strip"], b["kind"], b["name"], b["then"], b["holder"]) == \
            (s, "scan", t["name"], "wait", "24x217")
        assert all(isinstance(v, int) for v in b["window"].values())
        assert re.fullmatch(r"w\d\d(\.\d\d)*_h[0-9a-f]{8}", t["name"])
    assert t1["body"]["window"]["ppi"] == t2["body"]["window"]["ppi"] > 525
    assert sorted(out["landed1"]) == [1, 2, 3, 5, 6]
    assert out["states"] == ["done", "done", "done", "skipped", "done",
                             "done"]
    assert out["labelsLanded"] == ["1 done", "2 done", "3 done",
                                   "4 skipped", "5 done", "6 done"]
    seen = "\n".join(out["seen"])
    assert "frame 1 · finding focus" in seen, seen
    w = t1["body"]["window"]
    m = re.search(r"frame 1: focus found\. \|band (\d+)", seen)
    assert m, seen
    assert abs(int(m.group(1)) - dof95(w["ppi"] * w["bin"], w["bin"]) / 2) \
        < 2
    assert out["plot"]
    assert out["live"]["err"] is False, out["live"]["said"]
    assert out["live"]["files"] == \
        library_files_after_scan(
            out["folder"], first_preview((1, 2, 3, 5, 6)),
            crops=focus_crop_files(out["scanLanded"])), \
        out["live"]
    dng = base64.b64decode(out["dng1"])
    w, h, _ = dng_pixels(dng)
    jpg = base64.b64decode(out["jpg1"])
    assert (w, h) == jpeg_size(jpg)
    orientation_turned_90 = 2
    assert dng_tags(dng)[TIFF_ORIENTATION][2] == orientation_turned_90
    window_of = {n: t for t in out["tasks"][:4] for n in t["body"]["frames"]}
    for n in (1, 2, 3, 5, 6):
        raw, o = fr[n]["raw"], fr[n]["out"]
        assert (raw["file"], raw["task"], fr[n]["failed"]) == \
            ("raw/1_%02d.dng" % n, window_of[n]["id"], None), fr[n]
        assert raw["bytes"] > 0 and re.fullmatch(r"[0-9a-f]{64}",
                                                 raw["sha256"])
        assert (o["file"], o["thumb"]) == ("out/1_%02d.jpg" % n,
                                           "out/thumbs/1_%02d.jpg" % n)
        assert (o["emulsion"], o["paper"], o["libft"]) == \
            ("generic-neg", "", sf["versions"]["libft"])
    assert (fr[1]["out"]["cmyd"], fr[1]["out"]["rotate"]) == \
        ([2, -1, 0, 0], 90)
    assert (fr[4]["raw"], fr[4]["out"]) == (None, None)
    assert (len(dng), hashlib.sha256(dng).hexdigest()) == \
        (fr[1]["raw"]["bytes"], fr[1]["raw"]["sha256"])
    assert "cmyd=2 -1 0 0\n" in jpeg_comment(jpg)
    assert out["question"] == ("Frame 1 is already scanned. A new crop "
                               "needs a rescan.")
    r = out["rescanTask"]
    assert r["frames"] == [1] and r["name"] not in (t1["name"], t2["name"])
    assert focus_map_bucket(r["window"]) == \
        focus_map_bucket(t1["body"]["window"])
    one = int(re.search(r"(?m)^frame 1 = [\d.]+ \d+ (-?\d+) ",
                        out["focusFileEnd"]).group(1))
    assert r["focus"] == {"offset": one}
    assert 1 in out["landed"]
    assert (last[1]["raw"]["file"], last[1]["out"]["file"]) == \
        ("raw/1_01_2.dng", "out/1_01_2.jpg"), last[1]
    assert last[1]["raw"]["task"] not in (t1["id"], t2["id"])
    assert out["filesLast"] == \
        library_files_after_scan(
            out["folder"], ["1_01_2"] + first_preview((2, 3, 5, 6)),
            crops=focus_crop_files(out["scanLanded"])), \
        out["filesLast"]
    assert any(f.startswith(r["name"] + "@") for f in out["opfs"])
    assert not (box / "strips").exists()
    assert "'" in out["keymapText"] and "turn right" in out["keymapText"]
    check_every_record_once_in_order_and_acked(out, "win1", t1["id"])
    ps, end = crop_parts_and_ended(opfs_bytes(out, "win1"))
    assert end and 0 in ps
    w0 = ps[0]
    assert w0["lines"] == int(re.search(r"(?m)^lines=(\d+)", w0["head"])
                              .group(1))


landing = run_fixture("landing", "landing")

CONNECTED_SCANNER_ID = "FP00000001"
motorpositions = run_fixture(
    "motorpositions", "motorpositions",
    env={"FTIO_FAKE_SCANNER_ID": CONNECTED_SCANNER_ID})
SCANNER_MARK = "# scanner %s\n" % CONNECTED_SCANNER_ID
MOTOR_POSITIONS_FILE = (ROOT / "tests" / "fixtures" / "motor_positions" /
                        "FP00804010.txt")


@needs_chrome
def test_page_setup_imports_a_motor_positions_file_as_the_focus_curve(
        motorpositions):
    out, box, _ = motorpositions
    assert out["button"].lower() == "import motor positions file"
    assert out["sourceBefore"] == "In use: built-in."
    assert out["sourceFit"] == "In use: this scanner's fit."
    assert out["warning"] == "This overrides learned settings."
    assert out["seeded"] == {"ok": True, "changed": 1}
    assert out["refused"] == "motor positions file: focus point 3 has no CCD"
    out["cancelled"]["focusTxt"] = \
        out["cancelled"]["focusTxt"].removesuffix(SCANNER_MARK)
    assert out["cancelled"] == {
        "asked": "This motor positions file is for scanner FP00804010, but"
                 " scanner %s is connected. Import it anyway?"
                 % CONNECTED_SCANNER_ID,
        "said": "Import cancelled: the file is for scanner FP00804010.",
        "source": "In use: this scanner's fit.",
        "focusTxt": "film = 1468601\nw = 268105\nfl = 317836\n"
                    "p = 0.00034799\n"}
    assert out["imported"] == {"said": "Focus curve imported from FP00804010.",
                               "err": False}
    assert out["sourceAfter"] == \
        "In use: imported from motor positions file FP00804010."
    make("-C", FTWEB)
    r = subprocess.run([str(FTWEB / "ftdev"), "--motor-positions-import",
                        str(MOTOR_POSITIONS_FILE)], capture_output=True,
                       text=True)
    assert r.returncode == 0, r.stderr
    assert (box / "focus.txt").read_text() == \
        json.loads(r.stdout)["focus_txt"] + SCANNER_MARK
    assert out["focusmapAfter"].startswith("# focusmap 3\n")
    assert [line for line in out["focusmapAfter"].splitlines()
            if not line.startswith("#")] == []
    assert out["exportButton"] == "Export motor positions file"
    assert out["besideTheImport"] == "mp-export mp-warn"
    assert out["seededForExport"] == {"ok": True, "changed": 2}
    assert "24x217 6300 peaks" in out["before"]["focusmap"]
    assert out["exported"]["name"] == CONNECTED_SCANNER_ID + ".txt"
    assert "\nVDS export 1\n" in out["exported"]["text"]
    assert "INFO5=%s\n" % CONNECTED_SCANNER_ID in out["exported"]["text"]
    assert out["restored"] == {
        "said": "Focus curve and focus map restored from %s."
                % CONNECTED_SCANNER_ID,
        "err": False, "asked": None}
    assert out["after"] == out["before"]
    assert out["afterStatus"]["dirty"] is False
    assert out["afterStatus"]["store_failed"] is False
    assert (box / "focusmap.txt").read_text() == \
        out["after"]["focusmap"] + SCANNER_MARK


MICROCODE_LET_THROUGH_MARK = \
    "GET /_proxy/let-the-microcode-through HTTP/1.1"
SCANNER_TAKES_A_MICROCODE_MARK = \
    "GET /_proxy/scanner-takes-a-microcode HTTP/1.1"
SCANNER_TOOK_THE_MICROCODE_MARK = \
    "GET /_proxy/scanner-took-the-microcode HTTP/1.1"
SCANNER_TAKES_A_MICROCODE = (
    b'{"scanner":"loader","stored":null,"state":"uploading","error":null}')
MICROCODE_POST_HELD_AT_MOST_S = 60


def hold_the_pages_upload_and_say_when_the_scanner_takes_one(px, head):
    is_after_the_one_sent_past_the_lock = sum(
        h.startswith("POST /setup/microcode") for h in px.heads) > 1
    if head.startswith("POST /setup/microcode") and \
            is_after_the_one_sent_past_the_lock:
        held_since_s = px.clock.now_s()
        while MICROCODE_LET_THROUGH_MARK not in px.heads and \
                px.clock.now_s() - held_since_s < \
                MICROCODE_POST_HELD_AT_MOST_S:
            time.sleep(0.02)
    if head.startswith("GET /setup/microcode") and \
            SCANNER_TAKES_A_MICROCODE_MARK in px.heads and \
            SCANNER_TOOK_THE_MICROCODE_MARK not in px.heads:
        return [("reply", (200, SCANNER_TAKES_A_MICROCODE))]
    return None


microcodelock = run_fixture(
    "microcodelock", "microcodelock", devs="loader-up-scan",
    rule=hold_the_pages_upload_and_say_when_the_scanner_takes_one)
UPLOAD_FREE = {"locked": False, "why": "", "said": [""]}
JOB_LOCKS_THE_UPLOAD = (
    "A scan or another scanner job is queued or running: a microcode can be"
    " uploaded once none is left.")
UPLOAD_LOCKS_THE_UPLOAD = (
    "A microcode is being uploaded: another one can be uploaded once that"
    " ends.")


def upload_locked(why):
    return {"locked": True, "why": why, "said": [why]}


def button_and_words(shown):
    return {k: shown[k] for k in ("locked", "why", "said")}


@needs_chrome
def test_page_power_up_step_locks_the_upload_as_the_server_refuses_it(
        microcodelock):
    out, _, _ = microcodelock
    assert button_and_words(out["stepFree"]) == UPLOAD_FREE
    assert button_and_words(out["stepQueued"]) == \
        upload_locked(JOB_LOCKS_THE_UPLOAD)
    assert out["serverWhileQueued"] == {
        "status": 409, "error": "busy: a task is queued or running"}
    assert out["stepCleared"] == dict(UPLOAD_FREE, unverifiedOffered=None)
    assert out["riskFree"] == dict(UPLOAD_FREE, unverifiedOffered=True)
    assert out["riskQueued"] == dict(upload_locked(JOB_LOCKS_THE_UPLOAD),
                                     unverifiedOffered=False)
    assert button_and_words(out["sending"]) == \
        upload_locked(UPLOAD_LOCKS_THE_UPLOAD)


@needs_chrome
def test_page_setup_locks_the_microcode_upload_while_the_scanner_is_busy(
        microcodelock):
    out, _, _ = microcodelock
    assert button_and_words(out["setupFree"]) == UPLOAD_FREE
    assert button_and_words(out["setupScanning"]) == \
        upload_locked(JOB_LOCKS_THE_UPLOAD)
    assert button_and_words(out["setupScanned"]) == UPLOAD_FREE
    assert out["serverWhileFree"] == {"status": 202, "error": ""}
    assert button_and_words(out["setupUploading"]) == \
        upload_locked(UPLOAD_LOCKS_THE_UPLOAD)
    assert button_and_words(out["setupUploaded"]) == UPLOAD_FREE


FAKE_SHARPEST_CCD_OFFSET_STEPS = 700
determinefocus = run_fixture(
    "determinefocus", "determinefocus", crops=False,
    env={"FTIO_FAKE_SCANNER_ID": CONNECTED_SCANNER_ID,
         "FTIO_FAKE_IMAGE": "", "FTIO_FAKE_FILM": "strip",
         "FTIO_FAKE_FOCUS_STEPS": str(FAKE_SHARPEST_CCD_OFFSET_STEPS)})
BUILT_IN_CORRECTION_STEPS_BY_PPI = {
    1200: -11278, 1500: -4778, 2000: -1358, 3000: 0, 6300: 0}
DEPTH_OF_FIELD_STEPS_BY_PPI = {1500: 5474, 3000: 1838, 6300: 651}
NOTHING_LEFT_BEHIND = {"live": 0, "scans": 0, "spools": False, "library": []}


@needs_chrome
def test_page_determine_focus_that_stops_leaves_the_focus_curve(
        determinefocus):
    out, _, _ = determinefocus
    unchanged = out["before"]
    assert "24x217 4000" in unchanged["focusmap"]
    assert out["whileItRuns"] == {"start": True, "cancel": False,
                                  "mayQueue": False}
    assert out["cancelled"] == dict(
        unchanged, said="Cancelled: the focus curve is unchanged.",
        err=False, left=NOTHING_LEFT_BEHIND)
    assert out["failed"] == dict(
        unchanged, said="Focus not determined: refused by the test."
        " The focus curve is unchanged.",
        err=True, left=NOTHING_LEFT_BEHIND)


@needs_chrome
def test_page_determine_focus_corrects_the_focus_curve(determinefocus):
    out, _, _ = determinefocus
    determined = out["determined"]
    assert (determined["said"], determined["err"]) == (
        "Focus determined: the new focus curve is in use.", False)
    assert determined["left"] == NOTHING_LEFT_BEHIND
    assert "24x217 4000" not in determined["focusmap"]
    corrections = dict(
        tuple(map(float, line.split("=")[1].split()))
        for line in determined["focusTxt"].splitlines()
        if line.startswith("correct"))
    assert set(corrections) == set(BUILT_IN_CORRECTION_STEPS_BY_PPI)
    for ppi, depth_of_field_steps in DEPTH_OF_FIELD_STEPS_BY_PPI.items():
        sharpest = (BUILT_IN_CORRECTION_STEPS_BY_PPI[ppi] +
                    FAKE_SHARPEST_CCD_OFFSET_STEPS)
        off = abs(corrections[ppi] - sharpest)
        assert off < depth_of_field_steps / 4, corrections
    assert determined["focusTxt"].endswith(SCANNER_MARK)
    sweeps = [t for t in out["posted"] if t["kind"] == "scan"]
    assert [t["window"]["ppi"] for t in sweeps] == [1500, 3000, 6300]
    assert all(t["window"]["bin"] == 1 for t in sweeps)


FLICKERING_CCD_PIXEL = 2600
faultypixels = run_fixture(
    "faultypixels", "faultypixels",
    env={"FTIO_FAKE_SCANNER_ID": CONNECTED_SCANNER_ID,
         "FTIO_FAKE_FLICKERING_CCD_PIXEL": str(FLICKERING_CCD_PIXEL)},
    faulty_table=b"Faul Pixs\0  1\n  2\n  0\n100\t  0\n1884\t+999\n"
                 b"100\t  0\n1884\t+999\n5000\t+999\n 741\t -48\n100\t  0\n0\n")
FAULTY_PIXEL_SUGGESTION = (
    "Pixel %d green looks faulty: its dark level flickered or changed in two"
    " scans. Add it to the list?" % FLICKERING_CCD_PIXEL)


@needs_chrome
def test_page_setup_adds_and_removes_faulty_pixels(faultypixels):
    out, _, _ = faultypixels
    empty = out["empty"]
    assert (empty["added"], empty["suggested"], empty["marks"]) == ([], [], 0)
    assert empty["when"] == "Changes apply from the next scan."
    assert empty["disabled"] == []
    assert empty["own"].startswith("No pixels seen in it yet.")
    assert out["once"]["own"] == "1884 red, green · 5000 green"
    assert out["added"]["added"] == ["2709 green", "4630 red, blue"]
    assert out["addedText"].startswith("2709 g\n4630 rb\n")
    assert out["refused"]["said"] == \
        "a CCD pixel is a number from 143 to 8134"
    assert out["refused"]["added"] == out["added"]["added"]
    assert out["notANumber"]["said"] == "Type the number of a CCD pixel."
    assert out["notANumber"]["elementsMadeOfText"] == 0
    assert out["removed"]["added"] == ["2709 green"]


@needs_chrome
def test_page_setup_cannot_change_the_list_while_a_scan_runs(faultypixels):
    out, _, _ = faultypixels
    assert out["running"]["when"] == \
        "A scan is running: the list can be changed when it ends."
    assert out["running"]["enabled"] == []
    assert out["once"]["disabled"] == []


@needs_chrome
def test_page_suggests_a_pixel_seen_flickering_in_two_scans(faultypixels):
    out, box, _ = faultypixels
    assert out["levelsAfterTheBinnedScan"] == 0
    assert out["levelsStoredInTheScan"] == 0
    assert out["levelsAfterTheScan"] > 100
    assert (out["once"]["suggested"], out["once"]["marks"]) == ([], 0)
    assert out["suggested"]["suggested"] == [FAULTY_PIXEL_SUGGESTION]
    assert out["suggested"]["marks"] == 2
    assert out["suggested"]["added"] == ["2709 green"]
    for shown in (out["ignored"], out["ignoredAfterAReload"]):
        assert (shown["suggested"], shown["marks"]) == ([], 0)
        assert shown["added"] == ["2709 green"]
    assert out["suggestionAdded"]["added"] == ["2600 green"]
    assert out["suggestionAdded"]["suggested"] == []
    assert out["suggestionAddedText"] == \
        "2600 g\n# scanner %s\n" % CONNECTED_SCANNER_ID


@needs_chrome
def test_page_setup_says_whose_list_it_is_with_another_scanner(faultypixels):
    out, _, _ = faultypixels
    shown = out["ofAnother"]
    assert shown["other"] == (
        "This list belongs to scanner ZZ00000001. Scanner %s is connected, so"
        " neither the list nor its dark levels are used. Remove the pixels to"
        " start a list for this scanner." % CONNECTED_SCANNER_ID)
    assert shown["added"] == ["2709 green", "4630 green"]
    assert shown["enabled"] == ["Remove", "Remove"]


def answer_crops_with_amplitudes(table, focus_answer_delay_s=0):
    def rule(px, head):
        if FOCUS_ANSWER_PUT.match(head):
            return [("delay", focus_answer_delay_s)]
        return [("recs", {"amp": table})] \
            if WS_OPEN_TASK_FROM.match(head) else None
    return rule


mapok = run_fixture("mapok", "mapok",
                    rule=answer_crops_with_amplitudes(
                        {1: 400, 2: 400, 3: 300}, focus_answer_delay_s=0.5))
LATE_CROP_GAP_MS = 3000
SECOND_CROP_HELD_S = 3.5


def hold_the_second_crop(px, head):
    return [("recs", {"late": {2: SECOND_CROP_HELD_S}})] \
        if WS_OPEN_TASK_FROM.match(head) else None


cropheld = run_fixture("cropheld", "cropheld", rule=hold_the_second_crop)
crophalfheld = run_fixture("crophalfheld", "crophalfheld", gate="second crop")
cropleft = run_fixture("cropleft", "cropleft", gate="second crop")
cropsunsaved = run_fixture("cropsunsaved", "cropsunsaved",
                           rule=answer_crops_with_amplitudes(
                               {1: 400, 2: 400, 3: 300}))
deletedscan = run_fixture("deletedscan", "deletedscan")
probereload = run_fixture("probereload", "probereload")
HTTP_CONFLICT = 409


def refuse_the_second_focus_answer(px, head):
    if not FOCUS_ANSWER_PUT.match(head):
        return None
    px.focus_answers = getattr(px, "focus_answers", 0) + 1
    if px.focus_answers == 1:
        return []
    return [("reply", (HTTP_CONFLICT, b'{"error":"no such answer now"}'))]


answerrefused = run_fixture("answerrefused", "answerrefused",
                            rule=refuse_the_second_focus_answer)
failsafterthechoice = run_fixture("failsafterthechoice",
                                  "failsafterthechoice")
failsatthestream = run_fixture("failsatthestream", "failsatthestream")
probestoppedunseen = run_fixture("probestoppedunseen", "probestoppedunseen")
windowendedunseen = run_fixture("windowendedunseen", "windowendedunseen")
probelistunread = run_fixture("probelistunread", "probelistunread")
probelistunreadnopreview = run_fixture("probelistunreadnopreview",
                                       "probelistunreadnopreview")
stepfails = run_fixture("stepfails", "stepfails")
leftoverwindow = run_fixture("leftoverwindow", "leftoverwindow")
sweptwhileswitching = run_fixture("sweptwhileswitching",
                                  "sweptwhileswitching")
switchedwhiledeciding = run_fixture("switchedwhiledeciding",
                                    "switchedwhiledeciding")
numberusedagain = run_fixture("numberusedagain", "numberusedagain")
deleteasks = run_fixture("deleteasks", "deleteasks")
deletewhilestarting = run_fixture("deletewhilestarting",
                                  "deletewhilestarting")
deletewhilestarted = run_fixture("deletewhilestarted", "deletewhilestarted")
deletewhilesavingno = run_fixture("deletewhilesavingno",
                                  "deletewhilesavingno")
deletewhilesavingyes = run_fixture("deletewhilesavingyes",
                                   "deletewhilesavingyes")
deletewhilesavingfails = run_fixture("deletewhilesavingfails",
                                     "deletewhilesavingfails")
fileerror = run_fixture("fileerror", "fileerror")


def lines_on(lines, topic):
    return [line for line in lines if line["topic"] == topic]


def ids_of(lines):
    return [line["id"] for line in lines]


def dng_description(b):
    _, count, at = dng_tags(b)[TIFF_IMAGE_DESCRIPTION]
    return b[at:at + count].rstrip(b"\0").decode()


@needs_chrome
def test_page_every_focus_crop_is_scored_and_kept(mapok):
    out, _, _ = mapok
    [start] = lines_on(out["log"], "focus.start")
    [more] = lines_on(out["log"], "focus.more")
    [chosen] = lines_on(out["log"], "focus.chosen")
    crops = lines_on(out["log"], "focus.crop")
    step, focus = out["seed"]["step"], by_frame(out["scanEnd"])[1]["focus"]
    assert (start["frames"], start["expected"], start["source"],
            start["sweep"]) == ([1], 0, "probe", [-step, step])
    assert start["half_depth"] > 0 and start["reference"] == 0
    assert out["crops"][:len(crops)] == [1, 2, 3]
    assert [[c["offset"], c["sharpness"]] for c in crops] == focus["crops"]
    assert [c["cause"] for c in crops] == [[start["id"]]] * 3
    assert more["sweep"] == out["more"]
    assert more["cause"] == ids_of(crops[:2])
    assert chosen["cause"] == ids_of(crops)
    assert (chosen["frames"], chosen["frame"], chosen["offset"],
            chosen["crops"]) == ([1], 1, focus["offset"], 3)
    assert (chosen["peak"], chosen["top"], chosen["expected"]) == \
        (focus["peak"], focus["top"], focus["expected"])
    assert lines_on(out["log"], "focus.crop_not_kept") == []
    kept = lines_on(out["log"], "focus.crop_kept")
    assert [line["cause"] for line in kept] == [[c["id"]] for c in crops]
    for number, (crop, line, height) in enumerate(
            zip(crops, kept, out["cropHeights"]), 1):
        assert (crop["frame"], crop["frames"]) == (1, [1])
        assert (line["frames"], line["crop"], line["file"]) == (
            [1], number, "focus/01_%03d_%d.dng" % (number, crop["offset"]))
        dng = base64.b64decode(out["focusDngs"][line["file"]])
        assert dng_pixels(dng)[1] == height
        assert dng_description(dng) == "focus crop %d of frame 1 at %d" % (
            number, crop["offset"])
    assert len(out["focusFiles"]) == 3


@needs_chrome
def test_page_the_log_says_what_became_of_a_found_focus(mapok):
    out, _, _ = mapok
    [chosen] = lines_on(out["log"], "focus.chosen")
    [check] = lines_on(out["log"], "focus.finished_check")
    [calibration] = lines_on(out["log"], "focus.calibration")
    updated = [line for line in lines_on(out["log"], "focus.map_updated")
               if "cause" in line]
    assert check["cause"] == calibration["cause"] == [chosen["id"]]
    assert (check["frames"], check["result"]) == \
        ([1], by_frame(out["scanEnd"])[1]["focus"]["check"])
    assert calibration["result"]["bucket"] == out["seed"]["bucket"]
    assert calibration["said"] == ""
    [line] = updated
    assert line["cause"] == [chosen["id"]]
    assert line["line"].strip() in out["map"]


@needs_chrome
def test_page_a_rescan_keeps_the_first_scans_crops(mapok):
    out, _, _ = mapok
    first, both = out["focusFiles"], out["focusFilesAgain"]
    assert {name: both.get(name) for name in first} == first
    crops = lines_on(out["logAgain"], "focus.crop")
    kept = lines_on(out["logAgain"], "focus.crop_kept")
    assert len(crops) > 3 and len(crops) == len(kept) == len(out["crops"])
    assert [line["crop"] for line in kept] == list(range(1, len(kept) + 1))
    assert sorted(line["file"] for line in kept) == sorted(both)


@needs_chrome
def test_page_no_crop_is_written_before_the_focus_answer(mapok):
    out, _, _ = mapok
    more, chosen = out["focusAnsweredAt"][:2]
    begun = [at / 1000 for _, at in out["begun"]]
    dngs_begun = [at / 1000 for at in out["wholeDngsBegun"]]
    assert len(begun) == len(dngs_begun) == 3
    assert min(begun) > min(dngs_begun) > chosen > more


@needs_chrome
def test_page_a_reload_between_two_sweeps_loses_no_crop(probereload):
    out, _, _ = probereload
    planted = {"focus/01_001_-5.dng", "focus/01_002_5.dng"}
    assert set(out["focusFilesBefore"]) == planted
    crops = lines_on(out["log"], "focus.crop")
    offsets = [crop["offset"] for crop in crops]
    assert out["scoredBefore"] == offsets[:2]
    assert len(lines_on(out["logBefore"], "focus.crop")) == 2
    assert offsets == [
        o for o, _ in by_frame(out["scanEnd"])[1]["focus"]["crops"]]
    kept = lines_on(out["log"], "focus.crop_kept")
    assert [line["file"] for line in kept] == [
        "focus/01_%03d_%d.dng" % (n, o) for n, o in enumerate(offsets, 3)]
    assert [line.get("cause") for line in kept] == [
        None, None, [crops[2]["id"]]]
    assert set(out["focusFiles"]) == planted | {line["file"] for line in kept}
    assert {name: out["focusFiles"][name] for name in planted} == \
        out["focusFilesBefore"]
    assert out["leftScored"] == []


@needs_chrome
def test_page_a_reload_leaves_out_causes_it_cannot_name_in_full(probereload):
    log = probereload[0]["log"]
    [start], [more], [chosen] = (lines_on(log, "focus." + topic)
                                 for topic in ("start", "more", "chosen"))
    crops = lines_on(log, "focus.crop")
    assert more["cause"] == ids_of(crops[:2])
    assert chosen["crops"] == 3 and "cause" not in chosen
    assert [crop.get("cause") for crop in crops] == [
        [start["id"]], [start["id"]], None]


@needs_chrome
def test_page_a_crop_whose_picture_a_reload_lost_is_said(probereload):
    [line] = lines_on(probereload[0]["log"], "focus.crop_not_kept")
    assert (line["frames"], line["offset"], line["why"]) == (
        [2], 7, "its scan data was no longer in this browser")
    assert "file" not in line and "cause" not in line


def every_scored_crop_was_kept(out, count):
    offsets = [line["offset"] for line in lines_on(out["log"], "focus.crop")]
    assert len(offsets) == count
    assert not [line for line in lines_on(out["log"], "focus.crop_not_kept")
                if line["offset"] in offsets]
    files = ["focus/01_%03d_%d.dng" % (n, o) for n, o in enumerate(offsets, 1)]
    kept = lines_on(out["log"], "focus.crop_kept")
    assert [line["file"] for line in kept] == files
    assert sorted(out["focusFiles"]) == sorted(files)


@needs_chrome
def test_page_crops_of_a_probe_stopped_during_a_reload_are_kept(
        probestoppedunseen):
    out, _, _ = probestoppedunseen
    assert out["task"] == ["stopped", 1]
    every_scored_crop_was_kept(out, 2)
    [line] = lines_on(out["log"], "focus.crop_not_kept")
    assert (line["offset"], line["why"]) == (
        99, "crop 9 was not whole in its scan data: stopped")


@needs_chrome
def test_page_crops_of_a_window_that_ended_during_a_reload_are_kept(
        windowendedunseen):
    out, _, _ = windowendedunseen
    assert out["scored"] == 3 and out["task"] == ["done", 1]
    every_scored_crop_was_kept(out, 3)


@needs_chrome
@pytest.mark.parametrize("name", ["probelistunread",
                                  "probelistunreadnopreview"])
def test_page_crops_wait_for_a_task_list_that_was_not_read(
        name, probelistunread, probelistunreadnopreview):
    out, _, _ = {"probelistunread": probelistunread,
                 "probelistunreadnopreview": probelistunreadnopreview}[name]
    assert out["scoredUnread"] == 2
    assert not lines_on(out["logUnread"], "focus.crop_not_kept")
    assert not lines_on(out["logUnread"], "focus.crop_kept")
    assert not lines_on(out["log"], "focus.crop_not_kept")
    kept = lines_on(out["log"], "focus.crop_kept")
    crops = lines_on(out["log"], "focus.crop")
    assert [line["file"] for line in kept[:2]] == [
        "focus/01_%03d_%d.dng" % (n, crop["offset"])
        for n, crop in enumerate(crops[:2], 1)]


@needs_chrome
def test_page_a_lasting_probe_error_is_said_once_in_its_own_scan(stepfails):
    out, _, _ = stepfails
    assert out["asked"] >= 4 and out["isStillWaiting"]
    assert out["misfiled"] == []
    failed = lines_on(out["log"], "focus.failed")
    assert [(line["frames"], line["why"]) for line in failed] == [
        ([1], "no step to take"), ([1], "failed after the switch"),
        ([1], "the crops could not be read")]


@needs_chrome
def test_page_a_focus_failure_after_a_switch_is_told_in_its_own_scan(
        stepfails):
    out, _, _ = stepfails
    late = [
        "frame 1: failed after the switch",
        "frame 1: focus: the crops could not be read: not scanned",
        "frame 1: edge check: the scanner sent no calibration: scan again "
        "(not checked)",
        "frame 1: the edge looks softer than usual: focus may have drifted",
        "focus is out of reach: calibrate focus",
        "frame 1: focus map not updated: the peak could not be added",
        "focus map: the scanner kept its own"]
    said = [line["text"] for line in lines_on(out["log"], "message")]
    assert [said.count(text) for text in late] == [1] * len(late), said
    other = out["logOfTheOther"]
    assert "start.scan" in [line["topic"] for line in other]
    assert not [line for line in other if line["topic"].startswith("focus") or
                line.get("text") in late]


@needs_chrome
def test_page_a_leftover_window_never_holds_up_a_focus_answer(leftoverwindow):
    out, _, _ = leftoverwindow
    answered, leftover_read = out["order"]
    assert 0 <= answered < leftover_read, out["order"]
    assert out["before"][0] > 60 << 20
    assert out["after"] == out["before"]
    kept = lines_on(out["log"], "focus.crop_kept")
    assert "focus/02_001_33.dng" in [line["file"] for line in kept]
    assert not lines_on(out["log"], "focus.crop_not_kept")


@needs_chrome
def test_page_reading_stored_crops_stops_at_its_limit(leftoverwindow):
    assert leftoverwindow[0]["tooMuch"] == [
        "reading it on would pass the limit of 1000 bytes", 0]


@needs_chrome
def test_page_a_leftover_window_read_well_is_no_failure(leftoverwindow):
    assert leftoverwindow[0]["readSaid"].endswith(" end")


@needs_chrome
def test_page_a_discarded_crop_is_not_read_on(leftoverwindow):
    assert leftoverwindow[0]["discarded"] == {
        "waiting": ["0 waiting"], "reading": ["read", "0 waiting"],
        "finishing": ["read", "kept", "0 waiting"]}


@needs_chrome
def test_page_whole_crops_before_an_error_are_a_good_read(leftoverwindow):
    why = "the lamp went out"
    assert leftoverwindow[0]["beforeAnError"] == [
        [1, "", "end"], [0, why, "fail: " + why]]


@needs_chrome
def test_page_a_deleted_scans_window_is_never_saved_as_another_scans(
        numberusedagain):
    out, _, _ = numberusedagain
    assert out["newFolder"] == "2026-12-24_001"
    assert out["have"] == [] and out["saved"] == []


@needs_chrome
def test_page_deleting_a_scan_removes_its_browser_files_only(numberusedagain):
    out, _, _ = numberusedagain
    deleted = ["2026-12-24_001.preview1", "2026-12-24_001.preview2",
               "2026-12-24_001"]
    others = ["2026-12-24_0010.preview1", "2026-12-24_0010",
              "2026-12-24_001.preview7", "2026-12-24_001.preview2x"]
    assert out["refusedByTheUser"] == deleted + others
    assert out["deleteFailed"] == deleted + others
    assert out["deleted"] == others


@needs_chrome
def test_page_a_browser_file_left_by_a_delete_is_said(numberusedagain):
    [said] = numberusedagain[0]["removalSaid"]
    assert "2026-12-24_001.preview7" in said and "NotAllowedError" in said


@needs_chrome
def test_page_delete_asks_before_frames_not_saved_yet_go(deleteasks):
    out, _, _ = deleteasks
    end = " This cannot be undone."
    perhaps = (" This browser may hold frames of it that are not saved yet: "
               "they are deleted too.")
    assert out["asked"] == {
        "none": False,
        "new": "Delete new from the disk? This browser still has scans of "
               "frames 1, 2 that are not in the folder: they are deleted "
               "too." + end,
        "saved": "Delete saved and its 1 file from the disk?" + end,
        "again": "Delete again and its 1 file from the disk? This browser "
                 "still has a scan of frame 1 that is not in the folder: it "
                 "is deleted too." + end,
        "told": "Delete told, its log and 2 focus crops from the disk?" + end,
        "unread": "Delete unread from the disk?" + perhaps + end,
        "unlisted": "Delete unlisted from the disk?" + perhaps + end}
    assert out["unchangedByNo"] == dict.fromkeys(
        ["new", "saved", "again", "told", "unread", "unlisted"], True)
    assert out["left"] == []


@needs_chrome
def test_page_delete_waits_for_a_frame_being_developed(deleteasks):
    out, _, _ = deleteasks
    assert out["whileDeveloping"] == (
        "delete told: told has a frame being developed: wait until it is done")


@needs_chrome
def test_page_a_failed_delete_loses_no_line_and_no_crop(deleteasks):
    out, _, _ = deleteasks
    assert out["removalFailed"].startswith("delete told: ")
    after = out["toldAfterwards"]
    assert after["names"] == [
        "focus/01_001_9.dng", "focus/01_002_-7.dng", "focus/01_003_11.dng",
        "focus/01_004_12.dng", "preview1.json", "scan.log"]
    assert after["scored"] == []
    assert after["lines"] == [
        ["start.page", None], ["start.scan", None],
        ["scan.not_deleted",
         "told has a frame being developed: wait until it is done"],
        ["focus.crop", 11], ["focus.crop", 12],
        ["scan.not_deleted", "NoModificationAllowedError: no writing"],
        ["focus.crop_kept", "focus/01_003_11.dng"],
        ["focus.crop_kept", "focus/01_004_12.dng"]]


@needs_chrome
def test_page_a_delete_of_a_folder_already_gone_writes_no_line(deleteasks):
    out, _, _ = deleteasks
    assert out["notDeletedLinesOnceGone"] == 3


@needs_chrome
@pytest.mark.parametrize("topic", ["frames.undecided", "scan.not_deleted"])
def test_page_a_line_said_while_its_log_is_unread_keeps_its_time(
        deleteasks, topic):
    case = deleteasks[0]["saidWhileTheLogWasUnread"][topic]
    late, = case["lateMs"]
    assert 0 <= late < 1000
    assert case["topics"] == [topic]


@needs_chrome
@pytest.mark.parametrize("topic", ["frames.undecided", "scan.not_deleted"])
def test_page_a_later_page_writes_its_own_start_block(deleteasks, topic):
    case = deleteasks[0]["byALaterPage"][topic]
    assert "start.page" in topics_of(case["before"])
    assert topics_of(case["added"]) == ["start.page", "start.scan", topic]
    block, = {block_of(line) for line in case["added"]}
    assert block == 1 + max(block_of(line) for line in case["before"])


@needs_chrome
def test_page_a_line_after_its_log_was_given_up_reaches_the_file(deleteasks):
    assert topics_of(deleteasks[0]["afterTheLogWasGivenUp"]) == [
        "start.page", "start.scan", "frames.undecided"]


@needs_chrome
def test_page_delete_asks_again_when_a_crop_came_meanwhile(deleteasks):
    out, _, _ = deleteasks
    assert out["askedAboutMoreCrops"] == (
        "Delete told, its log and 3 focus crops from the disk? "
        "This cannot be undone.")


@needs_chrome
def test_page_a_scan_that_could_not_be_deleted_says_why(
        deletewhilesavingfails):
    out, _, _ = deletewhilesavingfails
    assert out["writersWhileAsking"] == 1
    assert out["said"] == "delete %s: the disk says no" % out["folder"]
    log = out["log"]
    assert [line["why"] for line in lines_on(log, "scan.not_deleted")] == [
        "NoModificationAllowedError: the disk says no"]
    assert "its scan is being deleted" in json.dumps(log)
    assert "its scan was deleted" not in json.dumps(log)


@needs_chrome
def test_page_delete_asks_again_when_more_came_meanwhile(deleteasks):
    out, _, _ = deleteasks
    first, second = out["grows"]
    assert "a scan of frame 1 that" in first
    assert second and "scans of frames 1, 2 that" in second
    assert out["stillThere"]
    assert out["grew"] == []


@needs_chrome
def test_page_delete_ends_a_countdown_only_after_yes(deletewhilestarting):
    out, _, _ = deletewhilestarting
    assert out["countdownAfterNo"] and out["countdownWhileAsking"]
    assert not out["countdownAfterYes"] and not out["mayStillQueue"]
    assert "deleted " + out["folder"] in out["said"]
    assert out["files"] == [] and out["scans"] == 0


@needs_chrome
def test_page_a_scan_that_started_meanwhile_is_not_deleted(
        deletewhilestarted):
    out, _, _ = deletewhilestarted
    assert out["countdownWhileAsking"]
    assert out["said"].startswith("delete " + out["folder"] + ": ")
    assert out["said"].endswith("stop it first")
    assert "scans/%s/preview1.json" % out["folder"] in out["files"]
    assert out["scans"] == 1


@needs_chrome
def test_page_a_frame_is_saved_whole_when_its_delete_is_refused(
        deletewhilesavingno):
    out, _, _ = deletewhilesavingno
    assert ("This browser still has a scan of frame 1 that is not in the "
            "folder: it is deleted too.") in out["asked"]
    assert out["writersWhileAsking"] == 1
    assert out["saved"]["recorded"] == out["saved"]["onDisk"]
    assert out["saved"]["onDisk"][0] > 0


@needs_chrome
def test_page_a_scan_deleted_while_saving_does_not_come_back(
        deletewhilesavingyes):
    out, _, _ = deletewhilesavingyes
    assert ("This browser still has a scan of frame 1 that is not in the "
            "folder: it is deleted too.") in out["asked"]
    assert out["writersWhileAsking"] == 1
    assert "deleted " + out["folder"] in out["said"]
    assert out["files"] == [] and out["folders"] == []
    assert out["windowsLeft"] == []


@needs_chrome
@pytest.mark.parametrize("name", ["sweptwhileswitching",
                                  "switchedwhiledeciding"])
def test_page_an_unsaved_window_outlives_a_switch_of_scans(
        name, sweptwhileswitching, switchedwhiledeciding):
    out, _, _ = {"sweptwhileswitching": sweptwhileswitching,
                 "switchedwhiledeciding": switchedwhiledeciding}[name]
    assert out["removed"] == []
    assert out["isThere"] and out["isSaved"]


@needs_chrome
def test_page_a_browser_file_error_is_logged_as_it_is(fileerror):
    [failed] = lines_on(fileerror[0]["log"], "focus.failed")
    assert failed["why"] == "crop 1: the disk went away"


@needs_chrome
def test_page_a_refused_focus_answer_is_no_missing_focus(answerrefused):
    log = answerrefused[0]["log"]
    crops = lines_on(log, "focus.crop")
    [failed] = lines_on(log, "focus.failed")
    assert failed["frames"] == [1]
    assert "no such answer now" in failed["why"]
    assert len(crops) == 3 and failed["cause"] == ids_of(crops)
    assert not lines_on(log, "focus.not_found")
    assert not lines_on(log, "focus.chosen")
    assert len(answerrefused[0]["focusFiles"]) == 3


@needs_chrome
def test_page_an_error_after_the_focus_was_chosen_is_said(failsafterthechoice):
    log = failsafterthechoice[0]["log"]
    [chosen] = lines_on(log, "focus.chosen")
    [failed] = lines_on(log, "focus.failed")
    assert (failed["frames"], failed["why"], failed["cause"]) == (
        [1], "no calibration to read", [chosen["id"]])
    assert not lines_on(log, "focus.not_found")


@needs_chrome
def test_page_crops_cut_off_on_the_way_are_no_missing_focus(failsatthestream):
    log = failsatthestream[0]["log"]
    [failed] = lines_on(log, "focus.failed")
    assert failed["why"] == "crop 1: the stream was cut"
    assert "cause" not in failed
    assert not lines_on(log, "focus.not_found")


@needs_chrome
def test_page_a_crop_of_two_frames_goes_on_from_their_own_number(deletedscan):
    out, _, _ = deletedscan
    kept = lines_on(out["logOfB"], "focus.crop_kept")
    assert [(line["frames"], line["crop"], line["file"]) for line in kept] == [
        ([5, 6], 3, "focus/05-06_003_-7.dng"),
        ([5, 6], 4, "focus/05-06_004_-7.dng")]
    assert dng_description(base64.b64decode(out["pairSaid"])) == \
        "focus crop 3 of frames 5, 6 at -7"


@needs_chrome
def test_page_crops_that_cannot_be_saved_do_not_stop_the_scan(cropsunsaved):
    out, _, _ = cropsunsaved
    assert by_frame(out["scanEnd"])[1]["raw"]
    crops = lines_on(out["log"], "focus.crop")
    assert len(crops) == len(out["crops"]) == 3
    assert [(line["file"], line["cause"], line["why"]) for line in
            lines_on(out["log"], "focus.crop_not_kept")] == [
        ("focus/01_001_%d.dng" % crop["offset"], [crop["id"]],
         "NotAllowedError: no access") for crop in crops]
    assert not lines_on(out["log"], "focus.crop_kept")
    assert out["focusFiles"] == {}
    assert out["status"]["isError"] is False, out["status"]


@needs_chrome
def test_page_a_crop_too_many_is_let_go_and_said(cropsunsaved):
    too_many = cropsunsaved[0]["tooMany"]
    assert too_many["waiting"] == 4
    [fifth] = [line for line in lines_on(too_many["lines"], "focus.crop")
               if line["offset"] == 5]
    [let_go] = [line for line in
                lines_on(too_many["lines"], "focus.crop_not_kept")
                if "limit" in line["why"]]
    mb = 1024 * 1024
    assert (let_go["frames"], let_go["offset"], let_go["cause"],
            let_go["why"]) == (
        [1], 5, [fifth["id"]],
        "crops of %d bytes wait to be written: %d more would pass the "
        "limit of %d" % (120 * mb, 20 * mb, 128 * mb))
    assert too_many["left"] == []


@needs_chrome
def test_page_a_preview_that_cannot_be_saved_is_said(cropsunsaved):
    log = cropsunsaved[0]["logOfAPreviewNotSaved"]
    [line] = lines_on(log, "preview.not_saved")
    assert (line["why"], line["preview"]) == ("disk full", 1)
    assert len(lines_on(log, "preview.saved")) == 1


@needs_chrome
def test_page_a_deleted_scan_stays_deleted(deletedscan):
    out, _, _ = deletedscan
    assert out["folders"] == ["B/"]
    assert out["files"] == [
        "B/focus/05-06_002_9.dng", "B/focus/05-06_003_-7.dng",
        "B/focus/05-06_004_-7.dng", "B/focus/05_007_9.dng",
        "B/focus/06_008_9.dng", "B/preview1.json", "B/raw/1_01.dng",
        "B/scan.log"]
    events = out["events"]
    assert sorted(events[:2]) == ["crop begun", "log begun"]
    assert events[2:6] == ["crop let go", "crop over", "log let go",
                           "log over"], events
    assert events[6] == "removal" and set(events[6:]) == {"removal"}, events
    assert out["scored"] == []


@needs_chrome
def test_page_two_agreeing_crops_never_stop_the_probe(mapok):
    out, box, _ = mapok
    seed, s = out["seed"], out["seed"]["step"]
    assert out["body"]["focus"]["sweep"] == [-s, s]
    assert len(out["more"]) == 1 and out["more"][0] in (-2 * s, 2 * s)
    assert 3 in out["crops"]
    assert out["found"]["crops"] == 3
    assert abs(out["found"]["peak"]) < s / 2, out["found"]
    f1 = by_frame(out["scanEnd"])[1]
    assert f1["raw"] and f1["focus"]["source"] == "probe", f1["focus"]
    assert [o for o, _ in f1["focus"]["crops"]] == [-s, s] + out["more"]
    assert f1["focus"]["offset"] == round(out["found"]["peak"]), f1["focus"]
    assert re.search(r"(?m)^24x217 %d peaks 0/20261101/3/0/0/170000 "
                     r"-?\d+/\d{8}/3/" % seed["bucket"], out["map"]), out["map"]
    assert re.search(r"(?m)^frame 1 = [\d.]+ %d -?\d+ [\d.]+$" %
                     seed["bucket"], out["scanEnd"]["focus"]), \
        out["scanEnd"]["focus"]
    assert out["again"] == [["probe", 1, True, 1]]


mapsearch = run_fixture("mapsearch", "mapsearch")


@needs_chrome
def test_page_probe_brackets_the_peak(mapsearch):
    out, box, _ = mapsearch
    seed, s = out["seed"], out["seed"]["step"]
    assert out["body"]["focus"]["sweep"] == [-s, s]
    assert out["more"] == [2 * s]
    peak = round(bracketed_peak_of_crops_1_2_3(s))
    assert abs(out["found"]["peak"] - bracketed_peak_of_crops_1_2_3(s)) < 1
    f1 = by_frame(out["scanEnd"])[1]
    assert f1["raw"] and (f1["focus"]["offset"], f1["focus"]["source"],
                          [o for o, _ in f1["focus"]["crops"]]) == \
        (peak, "probe", [-s, s, 2 * s]), f1["focus"]
    seen = "\n".join(out["seen"])
    assert "frame 1: focus found." in seen, seen
    assert not re.search(r"DOF|steps|\d\.\d{3}", seen), seen
    assert out["plot"]
    assert "calibration" not in out["fmw"]


probeoff = run_fixture("probeoff", "probeoff")


@needs_chrome
def test_page_probe_off_takes_no_crops(probeoff):
    out, box, _ = probeoff
    assert out["body"]["focus"] == {"offset": 0}
    assert out["crops"] == []
    assert not re.search(r"(?m)^24x217 \d+ (offset|peaks) ", out["map"] or "")
    f1 = by_frame(out["scanEnd"])[1]
    fo = f1["focus"]
    assert f1["raw"] and dict(fo, ccd=None, lens=None) == {
        "offset": 0, "scale": out["body"]["window"]["ppi"] *
        out["body"]["window"]["bin"], "source": "offset", "ccd": None,
        "lens": None, "expected": 0, "peak": None, "top": None, "crops": [],
        "check": None}, fo
    assert out["scanEnd"]["focus"] is None
    [line] = lines_on(out["log"], "focus.not_probed")
    assert (line["frames"], line["source"], line["offset"]) == \
        ([1], "offset", 0)
    assert not lines_on(out["log"], "focus.start")


mapnear = run_fixture("mapnear", "mapnear",
                      rule=answer_crops_with_amplitudes({1: 400, 2: 400, 3: 300}))


@needs_chrome
def test_page_probe_from_the_nearest_bucket(mapnear):
    out, box, _ = mapnear
    seed, s = out["seed"], out["seed"]["step"]
    assert out["body"]["focus"]["sweep"] == [-s, s]
    assert re.search(r"(?m)^24x217 %d peaks -?\d+/\d{8}/3/" %
                     seed["bucket"], out["map"]), out["map"]
    assert re.search(r"(?m)^24x217 %d peaks 0/20261101/3/0/0/170000$" %
                     (seed["bucket"] + 50), out["map"]), out["map"]


@needs_chrome
def test_page_library_card_choose_create_and_refusals(landing):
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
    assert out["tab"] == dict(off, allow=True, err=False, path="lib",
                              say="remembered: the browser asks once more "
                              "after a restart: Allow access (Chrome: "
                              "\u201cAllow on every visit\u201d keeps it "
                              "allowed)")
    assert out["refused"] == dict(off, allow=True, err=True, path="lib",
                                  say="the browser refused access: Allow "
                                  "access, or Choose other location…")
    al = out["allowed"]
    assert al["say"] == "library open: read and write allowed", al
    assert al["path"] == "lib" and al["off"] is False, al
    assert al["requested"] == 2
    nd = out["noDir"]
    assert "browser is not supported" in nd["say"], nd["say"]
    assert nd["off"] is True and nd["choose"] is False and nd["err"] is True
    assert nd["sheet"] == "undefined/undefined"


library = run_fixture("library", "library")
ALTERED_FOLDERS_TABLE_FRAMES = [
    {"n": 1, "raw": "ok", "out": "rendered"},
    {"n": 2, "raw": "missing", "out": "not rendered"},
    {"n": 3, "raw": "size changed", "out": "not rendered"},
    {"n": 4, "raw": "ok", "out": "not rendered"},
    {"n": 5, "raw": "ok", "out": "not rendered"},
    {"n": 6, "raw": "ok", "out": "rendered"},
    {"n": 7, "raw": "none", "out": "not rendered"}]


@needs_chrome
def test_page_a_failed_library_create_leaves_no_library_json(library):
    cr = library[0]["create"]
    assert cr["failedCreate"] == "failed"
    assert cr["failedCreateFiles"] == ["scans"], cr["failedCreateFiles"]


@needs_chrome
def test_page_a_failed_scan_json_save_keeps_the_older_dng(library):
    cr = library[0]["create"]
    assert cr["olderDngAfterAFailedSave"] == ["01.dng"]
    assert cr["olderDngAfterASave"] == []


@needs_chrome
def test_page_library_table_reports_altered_folders_never_repairs(
        library):
    out = library[0]
    assert out["open"] == {"state": "library", "why": "", "schema": 1}
    sc = out["scans"]
    by = {x["id"]: x for x in sc["scans"]}
    assert list(by) == ["renamed by hand", "2026-11-26_008", "2026-11-26_006",
                        "2026-11-26_004", "2026-11-26_003", "2026-11-26_002",
                        "2026-11-26_001", "2026-11-25_010"], list(by)
    assert sc["unknown"] == ["scans/stray.txt"]
    a = by["2026-11-26_001"]
    assert a["state"] == "ok" and a["why"] == "" and a["proxy"] == "ok"
    assert a["frames"] == ALTERED_FOLDERS_TABLE_FRAMES, a["frames"]
    assert a["unknown"] == ["notes.txt", "old/x.dng", "out/stray.jpg",
                            "out/thumbs/stray.jpg", "raw/extra.dng"]
    r = by["renamed by hand"]
    assert (r["state"], r["proxy"], r["frames"], r["unknown"]) == \
        ("ok", "none", [{"n": 1, "raw": "ok", "out": "not rendered"}], [])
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
        "made by a newer version of this page (scan schema 12, this page "
        "knows 11)")
    assert out["calls"] == {}
    assert out["after"] == out["before"]
    assert out["after"]["scans/2026-11-26_001/out/06.jpg"] == "edited by hand"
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
    assert out["db"] == {"keys": ["library"], "same": True,
                         "state": "not-a-library"}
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
    ck = out["check"]
    assert ck["valid"] == "" and ck["focus"] == "" and ck["codeNone"] == ""
    plain = [[False, False if n in (1, 4, 5, 6) else None]
             for n in range(1, 8)]
    assert json.loads(ck["fromV2"]) == [11, None, False, plain]
    assert json.loads(ck["fromDustV2"]) == [11, None, False,
                                            [[True, False]] + plain[1:]]
    off = {"nr_sensor": 0, "nr_chroma": 0}
    assert json.loads(ck["fromV3"]) == [11, [off if n in (1, 4, 5, 6) else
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
                  '"probe"'}.items():
        assert ck[k] == v, (k, ck[k])
    w = out["write"]
    assert w["state"] == "library"
    assert w["names"] == ["2026-11-26_009.preview1",
                          "2026-11-25_011.preview1",
                          "2026-11-27_001.preview1"]
    assert w["broken"].startswith("scan 2026-11-26_002: not written: broken: "
                                  "scan.json is not JSON (")
    assert w["newer"] == ("scan 2026-11-26_006: not written: read only: made "
                          "by a newer version of this page (scan schema 12, "
                          "this page knows 11)")
    assert w["noJson"] == "scan 2026-11-25_010: not written: broken: no " \
                          "scan.json"
    assert w["unfit"] == "scan 2026-11-26_001: not written: ppi is not a " \
                         "number"
    assert w["untouched"] is True and w["refusedCalls"] == {}
    assert w["id"] == "2026-11-26_009.preview1" and w["made"] == "written"
    assert w["dirs"] == ["out/", "out/thumbs/", "raw/"]
    assert w["read"]["state"] == "ok" and w["read"]["scan"]["frames"][0]["n"] \
        == 1
    assert w["taken"] == ("scan 2026-11-26_009 preview 1: not written: "
                          "the name is taken")
    assert w["chain"] == ["written"] * 5 and w["last"] == "e"
    assert w["calls"] == 6 and w["peak"] == 1
    assert w["overBroken"].startswith(
        "scan 2026-11-26_009 preview 1: not written: broken: "
        "preview1.json is not JSON (")
    assert w["brokenText"] == "{oops"
    assert w["closed"] == ("scan 2026-11-26_001: not written: no library "
                           "open for writing (the Library card)")


def as_written_by_v1(scan):
    s = json.loads(json.dumps(scan))
    s["schema"] = 1
    s["focus_checked"] = False
    del s["focus"]
    for f in s["frames"]:
        del f["dust"]
        if f["out"]:
            del f["out"]["dust"]
    return s


def as_brought_up_from_v3_to_v11(scan):
    renamed = {"stock": "emulsion", "look": "paper"}

    def print_keys_renamed(o):
        return {renamed.get(k, k): v for k, v in o.items()}

    def without_always_0(detail):
        return {k: v for k, v in detail.items()
                if k not in ("nr_grain", "sharpen")}
    s = print_keys_renamed(scan)
    s["schema"] = 11
    for f in s["frames"]:
        del f["emulsion"]
        f["tone"] = [0, 0, 0, 0]
        f["cmyd"] = [3 * clicks for clicks in f["cmyd"]]
        f["detail"] = without_always_0(f["detail"])
        if f["out"] is not None:
            f["out"] = dict(print_keys_renamed(f["out"]), tone=[0, 0, 0, 0],
                            cmyd=[3 * clicks for clicks in f["out"]["cmyd"]])
    return s


def v3_frame(n, **kw):
    f = {"n": n, "decision": "confirmed", "ppi": None, "peek": None,
         "name": "", "emulsion": None, "cmyd": [0, 0, 0, 0], "rotate": 0,
         "dust": False, "detail": dict(V3_DETAIL_NOISE_REDUCTION_ON),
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


SHARE_DETAIL_NOISE_REDUCTION_ON = {"nr_sensor": 1, "nr_chroma": 2}
V3_DETAIL_NOISE_REDUCTION_ON = dict(SHARE_DETAIL_NOISE_REDUCTION_ON,
                                    nr_grain=0, sharpen=0)
LIBFT_VERSION_LITERAL = "1.0.0-alpha1"
VIEWER_SCANS_NEWEST_FIRST = ["2026-11-26_003", "2026-11-26_002",
                             "2026-11-26_001"]


def viewer_library(tmp):
    make("-C", FTWEB)
    make("-C", ROOT / "libft", "test/window_dump")
    made = tmp / "made"
    made.mkdir()
    base = made / "win" / "job_win01"
    base.parent.mkdir()
    subprocess.run([str(ROOT / "libft" / "test" / "window_dump"), str(base),
                    str(SHARE_WINDOW_PPI)], check=True)
    job, quick, dngs, _ = made_scan(FTWEB / "ftdev", made, base)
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
                 out=v3_out(4, LIBFT_VERSION_LITERAL, cmyd=(1, 0, 0, 0))),
        v3_frame(5, raw=v3_raw(5, b"x" * 10)),
        v3_frame(6, raw=v3_raw(6, b"x" * 10)),
        v3_frame(7, decision="pending")]), indent=2) + "\n"
    put.update({a + "raw/strip.dng": b"never read", a + "raw/01.dng": d1,
                a + "raw/02.dng": d2, a + "out/01.jpg": q1,
                a + "out/thumbs/01.jpg": t1, a + "raw/04.dng": b"x" * 10,
                a + "out/04.jpg": q1, a + "out/thumbs/04.jpg": t1,
                a + "raw/06.dng": b"x" * 12, a + "notes.txt": b"mine\n"})
    b = "scans/2026-11-26_002/"
    changed = bytearray(d1)
    changed[len(d1) // 2] ^= 0x01
    put[b + "scan.json"] = json.dumps(as_written_by_v1(scan([
        v3_frame(1, raw=v3_raw(1, d1),
                 out=v3_out(1, LIBFT_VERSION_LITERAL, cmyd=(1, 0, 0, 0)))])),
        indent=2)
    put.update({b + "raw/strip.dng": b"never read",
                b + "raw/01.dng": bytes(changed), b + "out/01.jpg": q1,
                b + "out/thumbs/01.jpg": t1})
    c = "scans/2026-11-26_003/"
    put[c + "scan.json"] = json.dumps({"schema": 12, "anything": [1]})
    put[c + "out/thumbs/01.jpg"] = t1
    for path, data in put.items():
        f = lib / path
        f.parent.mkdir(parents=True, exist_ok=True)
        f.write_bytes(data.encode() if isinstance(data, str) else data)
    return lib


libviewer = run_fixture("libviewer", "libviewer",
                        make_library_in=viewer_library)


librarygrid = run_fixture("librarygrid", "librarygrid",
                          make_library_in=viewer_library)
recentorder = run_fixture("recentorder", "recentorder")
editorlog = run_fixture("editorlog", "editorlog", make_library_in=viewer_library)
editoroverlaps = run_fixture("editoroverlaps", "editoroverlaps",
                             make_library_in=viewer_library)


mixedfolder = run_fixture("mixedfolder", "mixedfolder")


@needs_chrome
def test_page_library_shows_every_preview_of_a_folder_once(mixedfolder):
    out, _, _ = mixedfolder
    one = out["sections"]["2026-12-24_001"]
    assert one["frames"] == [["2026-12-24_001", 1],
                             ["2026-12-24_001.preview2", 7]]
    assert any("broken" in note for note in one["notes"])
    assert "\n".join(one["notes"] + one["unknown"]).count("notes.txt") == 1
    assert len(one["notes"]) == 1
    assert "2_07.dng" not in " ".join(one["unknown"])
    assert out["sections"]["My film.preview2"]["frames"] == \
        [["My film.preview2", 1]]
    assert out["latest"] == "2026-12-24_001.preview2"
    assert out["recent"].count("2026-12-24_001") == 1
    assert out["recentRow"][1:] == ["35mm of preview 2",
                                    out["emulsionNames"]["generic-neg"]]
    assert out["deleteAsks"].startswith(
        "Delete 2026-12-24_001 and its 3 files")
    assert "2026-12-24_001" not in out["foldersAfterDelete"]
    assert "My film.preview2" in out["foldersAfterDelete"]


@needs_chrome
def test_page_library_names_the_broken_and_the_live_preview(mixedfolder):
    out, _, _ = mixedfolder
    notes = out["sections"]["2026-12-24_001"]["notes"]
    assert len(notes) == 1
    assert notes[0].startswith("broken: preview3.json is not JSON ("), notes
    assert out["said"] == [["2026-12-24_001.preview2", 7]]
    assert out["deleteRefused"] == (
        "delete 2026-12-24_001: 2026-12-24_001 has a scan queued: "
        "stop it first")


@needs_chrome
def test_page_a_folder_opens_its_latest_readable_preview(mixedfolder):
    out, _, _ = mixedfolder
    second = {"id": "2026-12-24_001.preview2", "last": "2026-12-24_001"}
    assert out["opened"] == {
        "2026-12-24_001": second,
        "2026-12-24_001.preview1": second,
        "My film.preview2": {"id": "My film.preview2",
                             "last": "My film.preview2"}}


@needs_chrome
def test_page_a_refused_next_preview_leaves_the_folder_as_it_was(mixedfolder):
    out, _, _ = mixedfolder
    n = out["numbers"]
    assert (n["next"]["id"], n["next"]["record"]) == \
        ("2026-12-24_001.preview4", "preview4.json")
    assert n["firsts"] == {"2026-12-24_001": 1, "2026-12-24_001.preview2": 2,
                           "2026-12-24_001.preview4": 8}
    assert n["refused"].startswith(
        "scan 2026-12-24_001 preview 4: not written: ")
    assert "preview4.json" not in n["names"]
    assert n["folders"] == []
    assert {"scan.json", "preview2.json", "raw/01.dng"} <= set(n["names"])
    assert out["filesUntouched"] is True


unreadablerecord = run_fixture("unreadablerecord", "unreadablerecord")


@needs_chrome
def test_page_one_record_that_cannot_be_read_hides_nothing_else(
        unreadablerecord):
    out, _, _ = unreadablerecord
    assert out["latest"] == "A.preview1"
    assert out["opened"] == ["A.preview1", "A.preview1"]
    assert out["first"] == 10
    assert sorted(out["sections"]) == ["A", "B", "C"]
    a = out["sections"]["A"]
    assert a["frames"] == [["A.preview1", 3]]
    assert a["notes"][0].startswith("broken: preview2.json: "), a["notes"]
    assert out["permissionLost"].startswith("NotAllowedError: ")


@needs_chrome
def test_page_delete_asks_for_the_files_of_a_lost_record(unreadablerecord):
    out, _, _ = unreadablerecord
    assert out["refused"] == "delete C: C has a scan queued: stop it first"
    raw_and_thumbnail = 2
    assert out["asked"] == ("Delete C and its %d files from the disk? "
                            "This cannot be undone." % raw_and_thumbnail)


@needs_chrome
def test_page_delete_asks_when_the_browser_hides_the_only_raw(
        unreadablerecord):
    out, _, _ = unreadablerecord
    assert out["hiddenShown"] == ["raw missing"]
    assert out["askedWithTheRawHidden"] == (
        "Delete D and its 1 file from the disk? This cannot be undone.")


@needs_chrome
def test_page_delete_asks_when_no_record_can_be_read(unreadablerecord):
    assert unreadablerecord[0]["askedWithNoReadableRecord"] == (
        "Delete E from the disk? A record in it cannot be read: it may hold "
        "scans this browser does not show. This cannot be undone.")


@needs_chrome
def test_page_header_names_the_preview_that_is_open(unreadablerecord):
    assert unreadablerecord[0]["crumb"] == "A preview 2"


@needs_chrome
def test_page_leaving_a_starting_preview_keeps_its_number_and_the_next_one(
        unreadablerecord):
    assert unreadablerecord[0]["leaving"] == {
        "begins": [4, 4], "failedDead": 1, "leftDead": 1, "nextDead": 0}


secondpreview = run_fixture("secondpreview", "secondpreview")


@needs_chrome
def test_page_a_second_preview_counts_on_and_reopens_with_its_numbers(
        secondpreview):
    out, _, _ = secondpreview
    s = out["folder"]
    assert out["numbers"] == out["numbersAfterReload"] == \
        [7, 8, 9, 10, 11, 12]
    assert out["idAfterReload"] == s + ".preview2"
    assert out["replayError"] is False
    assert out["autoName"] == s + "_frame07"
    f7 = by_frame(out["record"])[7]
    assert (f7["raw"]["file"], f7["out"]["file"], f7["out"]["thumb"]) == \
        ("raw/2_07.dng", "out/2_07.jpg", "out/thumbs/2_07.jpg")
    assert out["record"]["proxy"] == "raw/preview2.dng"
    at = "scans/%s/" % s
    first = [f[len(at):] for f in library_files_after_scan(
        s, first_preview([1])) if f.startswith(at)]
    crops = [f for f in out["files"] if f.startswith("focus/")]
    crops_of_7 = focus_crop_files(out["record"])
    assert crops_of_7 and set(crops_of_7) == {
        f for f in crops if not f.startswith("focus/01_")}
    assert out["files"] == sorted(first + crops + [
        "preview2.json", "raw/preview2.dng", "raw/2_07.dng", "out/2_07.jpg",
        "out/thumbs/2_07.jpg"])
    assert out["changed"] == []


@needs_chrome
def test_page_library_edits_and_develops_a_frame_of_an_added_preview(
        secondpreview):
    edited = secondpreview[0]["edited"]
    frame = edited["frame"]
    assert (frame["n"], frame["cmyd"], frame["out"]["cmyd"]) == \
        (7, [1, 0, 0, 0], [1, 0, 0, 0])
    assert (frame["raw"]["file"], frame["out"]["file"]) == \
        ("raw/2_07.dng", "out/2_07-2.jpg")
    assert edited["changed"] == ["out/2_07-2.jpg", "out/thumbs/2_07.jpg",
                                 "preview2.json"]
    assert edited["gone"] == []


addscan = run_fixture("addscan", "addscan", gate="preview", alone=True)


@needs_chrome
def test_page_add_scan_counts_on_in_the_same_folder(addscan):
    out, _, _ = addscan
    f = out["folder"]
    assert out["folders"] == [f]
    assert {"preview1.json", "preview2.json", "preview3.json",
            "raw/preview1.dng", "raw/preview2.dng", "raw/1_01.dng",
            "raw/2_07.dng"} <= set(out["files"])
    assert out["numbers2"] == out["numbers2AfterReload"] == \
        [7, 8, 9, 10, 11, 12]
    assert out["numbers3"][0] == 13
    assert out["autoName7"] == f + "_frame07"
    assert out["preview1Before"] == out["preview1After"]
    assert out["raw1Sha"] == out["raw1ShaAfter"]


@needs_chrome
def test_page_add_scan_waits_for_the_scanner_and_the_writer(addscan):
    out, _, _ = addscan
    for when in ("previewing", "countdown", "scanning", "saving"):
        assert out["disabled"][when] is True, when
    assert out["disabled"]["idle"] is False
    assert out["savingTitle"] == "this page is still saving a frame"


@needs_chrome
def test_page_frames_left_unscanned_never_start_by_themselves(addscan):
    out, _, _ = addscan
    assert out["decision3Before"] == "confirmed"
    assert out["decisions1"]["3"] == "pending"
    assert out["decisions1"]["1"] == "confirmed"
    assert out["decisions1"]["6"] == "skipped"
    assert out["decision8"] == "pending"
    assert out["dialogsShown"] == 0
    assert out["reopened"] == out["folder"] + ".preview3"
    assert out["postedAfterReopening"] == []
    assert out["reopenedFirst"] == out["folder"] + ".preview1"
    assert out["postedForPreview1"] == []


nextscan = run_fixture("nextscan", "nextscan", gate="window", gate_at=0.25)


@needs_chrome
def test_page_the_panel_is_empty_until_a_new_preview_has_a_frame(nextscan):
    out, _, _ = nextscan
    assert (out["withAFrame"]["number"], out["withAFrame"]["name"]) == \
        ("3", "dog")
    assert out["empty"] == {
        "number": "—", "tab": "—", "state": "", "name": "", "autoName": "",
        "clicks": "", "isConfirmGreen": False, "offered": [], "lit": []}
    assert out["keptWithoutAFrame"] == {
        "dec": {}, "nm": {}, "kk": {}, "turns": {},
        "frameProbeOverride": {}, "sel": 0}
    picked = out["picked"]
    assert picked["isConfirmGreen"] is True
    assert (picked["number"], picked["tab"], picked["state"],
            picked["autoName"]) == \
        ("7", "07", "pending", out["folder"] + "_frame07")
    assert {"ok", "skip", "prev", "next", "name", "fppi", "fdust", "tl",
            "tr"} <= set(picked["offered"])


@needs_chrome
def test_page_says_what_the_scanner_does_in_the_users_words(nextscan):
    out, _, _ = nextscan
    assert out["busyWithThePreview"]["title"] == "the scanner is busy: preview"
    assert out["busyWithAFrame"]["title"] == "the scanner is busy: frame 7"
    assert out["crumb"] == out["folder"] + " preview 2"


scanscreen = run_fixture("scanscreen", "scanscreen")
SCAN_IS_ON = {"text": "SCAN", "off": False, "title": ""}
SCAN_IS_OFF = {"text": "SCAN", "off": True, "title": ""}
ADD_IS_ON = {"text": "Add scan", "off": False, "title": ""}
STOP_IS_ON = {"text": "Stop", "off": False, "title": ""}
STOP_IS_OFF = {"text": "Stop", "off": True, "title": ""}
SCAN_BUTTON_ROW = (
    '<div class="goes"><div class="togs"><button class="tog" id="probe" '
    'aria-pressed="false">Probe focus</button><button class="tog" '
    'id="skipdev" aria-pressed="false" disabled>Skip development</button>'
    '<a id="webgpuhow" target="_blank" rel="noopener" hidden>how?</a></div>'
    '<button id="scan" class="go" disabled>SCAN</button></div>\n')


def add_is_off(why):
    return {"text": "Add scan", "off": True, "title": why}


def test_page_scan_screen_has_one_scan_button():
    page = (WWW / "index.html").read_text()
    assert SCAN_BUTTON_ROW in page
    assert page.count('class="go"') == 1


@needs_chrome
def test_page_scan_button_waits_for_the_library_only(scanscreen):
    out, _, _ = scanscreen
    assert out["goes"] == "60px 2"
    assert out["withoutALibrary"] == SCAN_IS_OFF
    assert out["idle"] == SCAN_IS_ON


@needs_chrome
@pytest.mark.parametrize("when, said", [
    ("withoutControl", "another device controls the scanner (Take over)"),
    ("withoutAHolder", "the holders are gone"),
    ("whileSaving", "this page is still saving a frame"),
    ("whileBusy", "the scanner is busy: frame 1 of zz-block")])
def test_page_scan_button_says_why_it_cannot_start(scanscreen, when, said):
    out, _, _ = scanscreen
    assert out[when] == {"whilePressed": SCAN_IS_OFF, "said": said,
                         "isError": True, "after": SCAN_IS_ON}
    assert out["posted"] == 0


@needs_chrome
def test_page_add_scan_shows_in_the_header_of_the_review_only(scanscreen):
    out, _, _ = scanscreen
    assert out["addShown"] == {"scan": False, "library": False,
                               "settings": False, "review": True}
    assert out["newScans"] == 1
    assert out["addWhileBusy"] == \
        add_is_off("the scanner is busy: frame 1 of zz-block")
    assert out["add"] == ADD_IS_ON


@needs_chrome
@pytest.mark.parametrize("width", ["1920", "1280", "1000", "390"])
def test_page_add_scan_looks_like_the_links_beside_it(scanscreen, width):
    header = scanscreen[0]["header"][width]
    assert header["words"] == ["new scan", "Add scan", "settings"]
    assert header["look"] == header["linkLook"]
    assert header["isClipped"] is False
    if width != "390":
        assert len(set(header["row"])) == 1, header
        assert header["withAdd"] == header["withoutAdd"], header


stopthenadd = run_fixture("stopthenadd", "stopthenadd", gate="window",
                          gate_at=0.25)
stopthenscan = run_fixture("stopthenscan", "stopthenscan", gate="window",
                           gate_at=0.25)
scanincountdown = run_fixture("scanincountdown", "scanincountdown")
stopsaving = run_fixture("stopsaving", "stopsaving", gate="window",
                         gate_at=0.25)
stopended = run_fixture("stopended", "stopended", gate="window", gate_at=0.5)
emptypreview = run_fixture("emptypreview", "emptypreview")


@needs_chrome
def test_page_add_scan_replaces_an_empty_preview(emptypreview):
    out, _, _ = emptypreview
    assert out["tasksBefore"] == [["preview", []], ["scan", [8]]]
    assert out["numbers"] == [7, 8, 9, 10, 11, 12]
    assert out["recordAfter"]["created"] != out["recordBefore"]["created"]
    assert all(" retry" not in label for label in out["labels"])
    assert all(" retry" not in label for label in out["labelsAfterAReload"])
    assert "8" not in out["said"]
    assert out["scansTheServerRemembers"] == [8]
    assert out["scansTheReviewCounts"] == []
    assert out["tasksAfter"] == [["preview", []]]
    assert out["streamsAfter"] in ([], ["strip"])
    assert sorted(out["after"]) == sorted(out["before"])
    untouched = ("preview1.json", "raw/1_01.dng", "raw/preview1.dng")
    for name in untouched:
        assert out["after"][name] == out["before"][name], name
    assert "preview.deleted" in out["log"]


@needs_chrome
def test_page_a_replaced_preview_is_never_written_again(emptypreview):
    refused = emptypreview[0]["oldRecordRefused"]
    assert "this preview was replaced: open the scan again" in refused


@needs_chrome
def test_page_a_failed_replacement_puts_an_older_record_back(emptypreview):
    assert emptypreview[0]["oldRecordPutBack"] == {
        "schema": 11, "isTheOldOne": True, "cmyd": [6, 0, -3, 12]}


@needs_chrome
def test_page_only_scan_deletes_the_empty_preview_last_open(emptypreview):
    out, _, _ = emptypreview
    first = out["folder"]
    reloaded = out["foldersAfterAReloadedScan"]
    assert len(reloaded) == 2 and first in reloaded
    kept = out["filesAfterAReloadedScan"]
    assert {name for name in out["before"]
            if kept.get(name) != out["before"][name]} == {"preview2.json"}
    assert out["foldersAfterLooking"] == reloaded
    assert "preview1.json" in out["firstAfterScan"]
    assert not [name for name in out["firstAfterScan"] if "preview2" in name]
    assert out["third"] not in out["foldersAtTheEnd"]
    assert set(reloaded) < set(out["foldersAtTheEnd"])


stoppreview = run_fixture("stoppreview", "stoppreview", gate="preview")
leftunread = run_fixture("leftunread", "leftunread")


@needs_chrome
def test_page_stopped_and_cleared_frames_never_scan_the_next_film(
        stopthenadd):
    out, _, _ = stopthenadd
    assert "queue cleared: its frames to retry (Confirm)" in out["said"]
    assert out["isClearShown"] is False
    assert out["labels"] == ["1 done", "2 retry", "3 retry"] + \
        [f"{n} pending" for n in (4, 5, 6)]
    assert out["decisionsAfterStop"]["2"] == "confirmed"
    assert out["decisionsAfterStop"]["3"] == "confirmed"
    assert out["decisions"] == {"1": "confirmed", **dict.fromkeys(
        ["2", "3", "4", "5", "6"], "pending")}
    assert out["raw1ShaBefore"] == out["raw1ShaAfter"]
    assert "raw/1_02.dng" not in out["files"]
    assert out["postedByPreview2"] == out["postedByPreview1"] == [0, False]


@needs_chrome
def test_page_stopped_and_cleared_frames_never_scan_after_a_new_scan(
        stopthenscan):
    out, _, _ = stopthenscan
    assert out["decisionsAfterStop"]["2"] == "confirmed"
    assert out["decisionsAfterStop"]["3"] == "confirmed"
    assert out["decisions"] == {"1": "confirmed", **{
        str(n): "pending" for n in range(2, 7)}}
    assert out["postedWhenOpenedAgain"] == [0, False]


@needs_chrome
def test_page_scan_ends_the_countdown_and_starts(scanincountdown):
    out, _, _ = scanincountdown
    assert out["addWhileCounting"] == add_is_off("a scan is about to start")
    assert out["isAnotherScan"] is True, out["said"]
    assert out["countdown"] == {"isCounting": False, "isToastShown": False}
    assert out["posted"] == ["preview"]
    assert set(out["decisions"].values()) == {"pending"}


@needs_chrome
def test_page_a_countdown_whose_table_fails_is_over(scanincountdown):
    out, _, _ = scanincountdown
    after = out["afterAFailure"]
    assert after["said"]
    assert (after["isCounting"], after["isToastShown"]) == (False, False)
    assert after["add"] == ADD_IS_ON


@needs_chrome
def test_page_scan_screen_names_the_folder_being_scanned(
        stoppreview, stopthenadd):
    for out in (stoppreview[0], stopthenadd[0]):
        folder = out["folder"]
        assert out["scanScreenLine"] == ["scanning " + folder, "#s=" + folder]


@needs_chrome
def test_page_add_scan_belongs_to_the_review_on_the_screen(scanscreen):
    out, _, _ = scanscreen
    assert out["inTheEditor"] == {
        "isShown": False, "posted": 0, "hash": "#lib",
        "filesOfA": out["inTheEditor"]["filesOfA"]}
    assert not [f for f in out["inTheEditor"]["filesOfA"] if "preview2" in f]
    assert out["whileBOpens"] == ["no scan is open", False]
    assert out["postedWhileBOpens"] == 0


@needs_chrome
def test_page_the_editor_names_the_preview_in_the_users_words(scanscreen):
    assert scanscreen[0]["editorTitle"].startswith("B preview 1 \u00b7 frame 01")


@needs_chrome
def test_page_stop_lets_a_scanned_frame_finish_saving(stopsaving):
    out, _, _ = stopsaving
    assert out["stopWhileOnlySaving"]["off"] is True
    assert out["whileSaving"] == {
        "stop": STOP_IS_OFF,
        "add": add_is_off("this page is still saving a frame")}
    assert out["frames"]["1"] == ["confirmed", True, True]
    assert out["frames"]["2"] == ["confirmed", False, False]
    assert {"raw/1_01.dng", "out/1_01.jpg", "out/thumbs/1_01.jpg"} <= \
        set(out["files"])
    assert not [f for f in out["files"] if "1_02" in f]


@needs_chrome
def test_page_stop_keeps_a_scan_that_ended_just_before(stopended):
    out, _, _ = stopended
    assert out["deleted"] == ["done", "dropped"]
    assert out["frame1"] == ["confirmed", True]
    assert out["isClosed"] is True, out
    assert out["add"] == ADD_IS_ON, out
    assert {"raw/1_01.dng", "out/1_01.jpg", "out/thumbs/1_01.jpg"} <= \
        set(out["files"])


@needs_chrome
def test_page_a_stopped_preview_does_not_block_add_scan(stoppreview):
    out, _, _ = stoppreview
    assert out["during"] == [
        STOP_IS_ON, add_is_off("the scanner is busy: preview")]
    assert set(out["decisions"].values()) == {"pending"}
    assert len(out["numbers2"]) == 6
    assert out["numbers2"][0] == len(out["decisions"]) + 1


@needs_chrome
def test_page_scan_remembers_a_scan_it_could_not_undecide(leftunread):
    out, _, _ = leftunread
    assert out["rememberedAtTheStart"] == ["U.preview1", "X.preview1"]
    assert out["posted"] == 0
    for name in ("U", "X"):
        assert out["decisions"][name] == {"1": "pending", "2": "confirmed",
                                          "3": "skipped"}, name
    assert out["remembered"] == "[]"


@needs_chrome
def test_page_a_scan_left_while_it_is_undecided_keeps_its_own_record(
        leftunread):
    out, _, _ = leftunread
    assert out["decisions"]["T"] == {"1": "pending", "2": "confirmed",
                                     "3": "skipped"}


@needs_chrome
def test_page_scan_undecides_a_record_after_its_pending_write(leftunread):
    out, _, _ = leftunread
    assert out["isWaitingForW"] is True
    assert out["decisionsW"] == {"1": "pending", "2": "confirmed",
                                 "3": "pending"}


addtoold = run_fixture("addtoold", "addtoold")


@needs_chrome
def test_page_add_scan_to_an_old_scan_leaves_its_files_alone(addtoold):
    out, _, _ = addtoold
    before = json.loads(out["recordBefore"])
    for frame in before["frames"]:
        if frame["raw"] is None and frame["decision"] == "confirmed":
            frame["decision"] = "pending"
    assert [f["n"] for f in before["frames"] if f["decision"] == "pending"] \
        == [3, 5]
    assert json.loads(out["recordAfter"]) == before
    assert out["changed"] == ["scan.json"]
    assert out["added"] == ["preview2.json", "raw/preview2.dng"]
    assert out["numbers"] == [7, 8, 9, 10, 11, 12]
    second = out["record2"]
    assert (second["holder"]["choice"], second["emulsion"],
            second["paper"]) == \
        ("24x217", "kodak-t-max-100", "ilford-fb-grade-4")


addrefused = run_fixture("addrefused", "addrefused")


@needs_chrome
def test_page_a_refused_preview_leaves_the_open_one(addrefused):
    out, _, _ = addrefused
    for refused, shown in (
            (out["addRefused"], [out["strip"], out["strip"],
                                 "#s=" + out["folder"]]),
            (out["newRefused"], ["", out["strip"], ""])):
        assert refused["said"] == "refused by the test"
        assert refused["cur"] == shown
        assert refused["folders"] == [out["folder"]]
        assert refused["files"] == ["preview1.json"]


@needs_chrome
def test_page_a_scanner_taken_while_the_record_is_made_gets_no_preview(
        addrefused):
    refused = addrefused[0]["takenMeanwhile"]
    assert refused["said"] == "the scanner is busy: preview of elsewhere"
    assert refused["files"] == ["preview1.json"]


@needs_chrome
def test_page_a_scan_that_cannot_be_saved_is_not_left(addrefused):
    out, _, _ = addrefused
    refused = out["notUndecided"]
    assert "no room" in refused["said"], refused
    assert refused["files"] == ["preview1.json"]
    assert refused["cur"][0] == out["strip"]


@needs_chrome
def test_page_nothing_is_queued_while_the_next_scan_starts(addrefused):
    out, _, _ = addrefused
    assert out["duringTheStart"] == {
        "decisions": ["pending", "pending"],
        "shown": ["1 pending", "2 pending"], "said": "refused by the test"}
    assert out["posted"] == 0


@needs_chrome
def test_page_two_clicks_and_a_lost_answer_make_one_new_scan(addrefused):
    out, _, _ = addrefused
    new = [f for f in out["after"]["folders"] if f != out["folder"]]
    assert len(new) == 1
    assert out["after"]["cur"] == new[0] + ".preview1"
    assert out["after"]["numbers"] == [1, 2, 3, 4, 5, 6]


folderfull = run_fixture("folderfull", "folderfull")
FOLDER_IS_FULL = "a folder holds 99 frames"


@needs_chrome
def test_page_a_folder_holds_99_frames(folderfull):
    out, _, _ = folderfull
    assert out["numbers"] == [98, 99, 100, 101, 102, 103]
    assert out["said"] == "frame 100: " + FOLDER_IS_FULL + ": press New scan"
    assert out["decided100"] == ["pending", False, True]
    assert out["posted"] == [[99]]
    assert out["add"] == add_is_off(FOLDER_IS_FULL)
    assert out["scan"] == SCAN_IS_ON


@needs_chrome
def test_page_no_other_way_confirms_or_scans_a_frame_past_99(folderfull):
    out, _, _ = folderfull
    split = dict(out["afterSplit"])
    assert split[99] == "confirmed" and split[104] == "pending", split
    assert out["postedPast99"] == 0
    assert out["decided101AfterReload"] == "pending"
    assert out["postedRescanOf100"] == [False, 1]
    assert out["crop100"] == {
        "said": "frame 100: " + FOLDER_IS_FULL + ": press New scan",
        "asked": 0, "moved": 0, "rescan": False}


refusedstart = run_fixture("refusedstart", "refusedstart")
NOTHING_STARTED = [False, False, 0]


@needs_chrome
@pytest.mark.parametrize("when, said", [
    ("beforeUndeciding", "the scanner is busy: preview of elsewhere"),
    ("saveFailed", "no room"),
    ("rescanWaiting", "refused by the test")])
def test_page_a_refused_start_starts_no_frame(refusedstart, when, said):
    out, _, _ = refusedstart
    assert out["decided2"] == "confirmed" and 1 in out["todoWithARescan"]
    assert said in out[when]["said"]
    assert out[when]["started"] == NOTHING_STARTED


@needs_chrome
def test_page_a_start_after_a_failed_save_undecides_on_the_disk(refusedstart):
    out, _, _ = refusedstart
    assert out["savedOnTheSecondTry"]["said"] == "refused by the test"
    assert out["onDisk2"] == "pending"


@needs_chrome
def test_page_preview_again_stops_when_a_scan_starts_meanwhile(refusedstart):
    assert refusedstart[0]["againDuringAStart"] == 0


@needs_chrome
def test_page_a_recovery_stops_when_a_scan_starts_meanwhile(refusedstart):
    assert refusedstart[0]["recoveredDuringAStart"] == 0


@needs_chrome
def test_page_add_scan_says_why_its_folder_was_not_found(refusedstart):
    assert refusedstart[0]["placeFailed"]["said"] == "the disk is gone"


unanswered = run_fixture("unanswered", "unanswered")


@needs_chrome
def test_page_a_preview_the_server_said_nothing_about_is_kept(unanswered):
    out, _, _ = unanswered
    silent = out["silent"]
    assert silent["cur"] == out["folder"] + ".preview1"
    assert silent["files"] == ["preview1.json"]
    assert silent["isReplaced"] is True
    assert silent["streams"] == []
    assert "did not answer" in silent["said"]


@needs_chrome
@pytest.mark.parametrize("posts, said", [
    ("neverArrived", "no answer"), ("refused", "refused by the test")])
def test_page_a_preview_not_started_leaves_the_empty_one(
        unanswered, posts, said):
    out, _, _ = unanswered
    assert out[posts] == {
        "cur": out["folder"] + ".preview1", "said": said, "isAsBefore": True}


@needs_chrome
def test_page_a_preview_that_ended_before_its_answer_is_kept(unanswered):
    out, _, _ = unanswered
    assert out["endedAlready"] == {
        "isOpen": True, "files": ["preview1.json"]}


twolibraries = run_fixture("twolibraries", "twolibraries")


@needs_chrome
def test_page_a_scan_of_one_library_never_writes_into_another(twolibraries):
    out, _, _ = twolibraries
    assert len(out["before"]) == 3
    assert out["afterASave"] == out["before"]
    assert out["dirsRefused"] != ""
    assert out["afterAPreviewWrite"] == out["before"]
    assert out["afterANewScan"] == out["before"]
    assert out["newScanIsSaved"] == "ok"


leftpreview = run_fixture("leftpreview", "leftpreview", gate="preview")


@needs_chrome
def test_page_add_scan_waits_until_the_preview_left_behind_is_saved(
        leftpreview):
    out, _, _ = leftpreview
    why = "preview 1 is not saved yet: open the scan first"
    assert out["scan"] == SCAN_IS_ON
    assert out["startedAnyway"] == {"said": why, "posted": 0, "cur": ""}
    assert out["numbers1"] == [1, 2, 3, 4, 5, 6]
    assert out["detected"] is True
    assert out["stoppedFirst"] == add_is_off(why)
    assert out["numbers2"] == [7, 8, 9, 10, 11, 12]


noframes = run_fixture("noframes", "noframes", is_film_blank=True)


@needs_chrome
def test_page_a_preview_without_frames_does_not_block_add_scan(noframes):
    out, _, _ = noframes
    assert out["record"]["detected"] is None and out["record"]["frames"] == 0
    assert out["add"] == out["addAfterAReload"] == ADD_IS_ON


passingfailure = run_fixture("passingfailure", "passingfailure")
recordsgone = run_fixture("recordsgone", "recordsgone")
unreadableheader = run_fixture("unreadableheader", "unreadableheader")
abandonedrun = run_fixture("abandonedrun", "abandonedrun", gate="preview")
tworuns = run_fixture("tworuns", "tworuns", gate="preview")
swappedpreview = run_fixture("swappedpreview", "swappedpreview",
                             gate="preview")


@needs_chrome
def test_page_a_passing_failure_keeps_add_scan_refused_until_reopened(
        passingfailure):
    out, _, _ = passingfailure
    assert out["failed"] == {"marks": 0, "add": add_is_off(
        "preview 1 is not saved yet: open the scan first")}
    assert out["reopened"] == {"detected": True,
                               "numbers": [1, 2, 3, 4, 5, 6]}


@needs_chrome
def test_page_a_preview_lost_for_good_does_not_block_add_scan(
        recordsgone, unreadableheader):
    assert recordsgone[0]["add"] == ADD_IS_ON
    assert unreadableheader[0]["add"] == ADD_IS_ON


@needs_chrome
def test_page_an_abandoned_run_marks_no_preview(abandonedrun):
    out, _, _ = abandonedrun
    assert out["marks"] == 0 and out["detected"] is True


@needs_chrome
def test_page_a_preview_reopened_at_its_end_is_ended_once(tworuns):
    out, _, _ = tworuns
    assert out["ends"] == [1, 1]
    assert out["numbers"] == [1, 2, 3, 4, 5, 6]


@needs_chrome
def test_page_a_preview_started_over_at_its_end_still_ends(swappedpreview):
    assert swappedpreview[0]["numbers"] == [1, 2, 3, 4, 5, 6]


latechunk = run_fixture("latechunk", "latechunk", gate="preview")
lateframes = run_fixture("lateframes", "lateframes", gate="preview")


@needs_chrome
def test_page_late_lines_of_a_preview_stay_out_of_the_next(latechunk):
    assert latechunk[0]["next"] == [0, 0, 0, 0, 0]


@needs_chrome
def test_page_late_frames_of_a_preview_stay_out_of_the_next(lateframes):
    assert lateframes[0]["next"] == [0, 0, 0]


watchfolder = run_fixture("watchfolder", "watchfolder")


@needs_chrome
def test_page_a_watcher_without_the_library_sees_the_newest_previews_tasks(
        watchfolder):
    out, _, _ = watchfolder
    first = out["folder"] + ".preview1"
    assert out["first"] == [False, first, out["folder"] + " preview 1",
                            ["preview"]]
    assert out["second"] == ["preview"]
    assert out["buttons"] == {
        "scan": SCAN_IS_OFF, "stop": STOP_IS_OFF,
        "add": add_is_off("no library open for writing (the Library card)")}


strandedsave = run_fixture("strandedsave", "strandedsave")
takeoverleft = run_fixture("takeoverleft", "takeoverleft", gate="window",
                           gate_at=0.25, alone=True)
leftforanother = run_fixture("leftforanother", "leftforanother")
newerunread = run_fixture("newerunread", "newerunread")


@needs_chrome
def test_page_add_scan_waits_for_a_scanned_frame_a_reload_left_unsaved(
        strandedsave):
    out, _, _ = strandedsave
    why = "preview 1 is not saved yet: open the scan first"
    assert out["started"] == {"said": why, "posted": 0}
    assert out["raw1"]["file"] == "raw/1_01.dng"
    assert out["startedAgain"] == {"said": why, "posted": 0}
    assert out["numbers2"] == [7, 8, 9, 10, 11, 12]


@needs_chrome
def test_page_frames_ended_by_a_take_over_never_scan_the_next_film(
        takeoverleft):
    out, _, _ = takeoverleft
    assert out["decisions"] == {"1": "confirmed", **dict.fromkeys(
        ["2", "3", "4", "5", "6"], "pending")}
    assert out["posted"] == []
    assert out["addWhileWatching"] == \
        add_is_off("another device controls the scanner (Take over)")


@needs_chrome
def test_page_a_device_back_in_control_writes_no_older_record(takeoverleft):
    assert takeoverleft[0]["isLeftAsTheOtherDeviceWroteIt"] is True


@needs_chrome
def test_page_frames_of_a_scan_left_for_another_never_scan_the_next_film(
        leftforanother):
    out, _, _ = leftforanother
    assert (out["decision2"], out["posted"]) == ("pending", [])


@needs_chrome
def test_page_newer_previews_that_cannot_be_read_are_undecided_later(
        newerunread):
    out, _, _ = newerunread
    assert out["remembered"] == ["L.preview2", "L.preview3"]
    assert out["decision1"] == out["decision3"] == "pending"


takeoverlibraries = run_fixture("takeoverlibraries", "takeoverlibraries",
                                gate="window", gate_at=0.25, alone=True)
olderrecent = run_fixture("olderrecent", "olderrecent")
reloadmidscan = run_fixture("reloadmidscan", "reloadmidscan", gate="window",
                            gate_at=0.25, alone=True)
REDRAW_HELD_FOR_S = 3


def hold_the_redraw_after_a_reload(px, head):
    is_reloaded = sum(h.startswith("GET / ") for h in px.heads) > 1
    if is_reloaded and head.startswith("GET /api/focusmap "):
        return [("delay", REDRAW_HELD_FOR_S)]


reloadslowredraw = run_fixture(
    "reloadslowredraw", "reloadmidscan", gate="window", gate_at=0.25,
    alone=True, rule=hold_the_redraw_after_a_reload)
reloadstepheld = run_fixture(
    "reloadstepheld", "reloadstepheld", gate="window", gate_at=0.25,
    alone=True, rule=hold_the_redraw_after_a_reload)


@needs_chrome
def test_page_a_new_scan_in_another_library_stops_the_frames_left_here(
        takeoverlibraries):
    out, _, _ = takeoverlibraries
    assert out["decisions"]["2"] == out["decisions"]["3"] == "confirmed"
    assert out["posted"] == []
    assert out["decisionsAfterwards"] == {"1": "confirmed", **dict.fromkeys(
        ["2", "3", "4", "5", "6"], "pending")}
    assert out["said"] == ("another film may be in the holder: "
                           "the frames not scanned yet are undecided again")


@needs_chrome
def test_page_an_older_scan_opened_after_a_new_preview_queues_nothing(
        olderrecent):
    out, _, _ = olderrecent
    assert (out["posted"], out["decision2"]) == ([], "pending")


def assert_both_frames_scanned_once_without_waiting_for_the_page(run):
    out, box, _ = run
    assert out["decisions"] == [
        ["pending", False], ["confirmed", True], ["confirmed", True],
        ["pending", False], ["pending", False], ["pending", False]]
    assert "the page let the scanner wait" not in \
        (box / "ftwebd.out").read_text(errors="replace")
    assert out["scanTasks"] == [[[2], "done"], [[3], "done"]]
    for task in (2, 3):
        states = [line["to"] for line in
                  lines_of(out["log"], "task.state", task=task)]
        assert states[-1] == "done" and states.count("done") == 1, states


@needs_chrome
def test_page_a_reload_in_the_middle_of_a_scan_goes_on(reloadmidscan):
    assert_both_frames_scanned_once_without_waiting_for_the_page(reloadmidscan)


@needs_chrome
def test_page_a_reload_in_the_middle_of_a_scan_goes_on_however_slow_the_redraw(
        reloadslowredraw):
    assert_both_frames_scanned_once_without_waiting_for_the_page(
        reloadslowredraw)


@needs_chrome
def test_page_a_scan_that_ends_as_a_reloaded_page_starts_to_follow_is_kept(
        reloadstepheld):
    assert reloadstepheld[0]["stepsHeld"] == 1
    assert_both_frames_scanned_once_without_waiting_for_the_page(
        reloadstepheld)


tasksunread = run_fixture("tasksunread", "tasksunread")
takenwhileopening = run_fixture("takenwhileopening", "takenwhileopening")
takeoversaving = run_fixture("takeoversaving", "takeoversaving")
idlecontrol = run_fixture("idlecontrol", "idlecontrol", alive_ms=4000)
readonlyscan = run_fixture("readonlyscan", "readonlyscan")


@needs_chrome
def test_page_an_unread_task_list_neither_undecides_nor_starts_a_frame(
        tasksunread):
    out, _, _ = tasksunread
    why = "the scan server's task list could not be read"
    assert out["unread"]["posted"] == []
    assert out["unread"]["decision2"] == "confirmed"
    assert why in out["unread"]["said"]
    assert out["afterwards"] == "confirmed"


@needs_chrome
def test_page_a_task_list_read_late_still_stops_frames_of_other_film(
        tasksunread):
    out, _, _ = tasksunread
    assert out["withoutItsPreview"]["posted"] == []
    assert out["otherFilm"] == {"posted": 0, "decision3": "pending"}


@needs_chrome
def test_page_a_scan_taken_over_while_it_opens_is_not_written(
        takenwhileopening):
    assert takenwhileopening[0]["isLeftAsItWas"] is True


@needs_chrome
def test_page_a_frame_being_saved_at_a_take_over_is_written_later(
        takeoversaving):
    out, _, _ = takeoversaving
    assert out["isKeptInTheBrowser"] is True
    assert out["raw2"]["file"] == "raw/1_02.dng"


NO_CONTROL = "another device controls the scanner (Take over)"


@needs_chrome
def test_page_an_idle_page_gives_control_to_who_asks_and_only_watches(
        idlecontrol):
    out, _, _ = idlecontrol
    assert out["saidOnceDisplaced"] == ONLY_WATCHES
    assert out["refused"] == {"ctl": False, "takeOver": True}
    assert out["isClickingAroundTakingControl"] is False


@needs_chrome
def test_page_keeps_control_from_confirm_until_the_frame_is_saved(
        idlecontrol):
    out, _, _ = idlecontrol
    assert out["duringTheCountdown"] == ["409 held"]
    assert out["whileSaving"] == ["409 held"]
    assert out["landed"] == [1, 2]


@needs_chrome
def test_page_says_again_that_its_work_is_over_when_that_was_lost(
        idlecontrol):
    out, _, _ = idlecontrol
    assert out["tellingsOfTheEnd"] >= 2


@needs_chrome
def test_page_scan_takes_control_back_once_the_other_device_is_idle(
        idlecontrol):
    out, _, _ = idlecontrol
    assert out["scanRefused"] == {"said": NO_CONTROL, "takeOver": True}
    assert out["isInControlOfTheNewPreview"] is True


@needs_chrome
def test_page_a_read_only_old_scan_blocks_no_new_scan(readonlyscan):
    out, _, _ = readonlyscan
    assert out["isStarted"] is True, out["said"]
    assert out["remembered"] == [out["folder"] + ".preview1"]


addbuttons = run_fixture("addbuttons", "addbuttons")


@needs_chrome
def test_page_add_scan_refuses_a_folder_the_scan_server_cannot_name(
        addbuttons):
    out, _, _ = addbuttons
    why = ("the scan server only takes folder names of up to 53 letters, "
           "digits, dots, _ and -")
    assert out["named"]["longest"]["off"] is False
    for folder in ("tooLong", "spaced"):
        named = out["named"][folder]
        assert (named["off"], named["title"]) == (True, why), folder
    assert out["startedAnyway"] == {
        "said": why + ": press New scan", "posted": 0,
        "files": ["preview1.json"]}


@needs_chrome
def test_page_a_late_answer_names_no_other_folder_to_add_to(addbuttons):
    assert addbuttons[0]["afterALateAnswer"] == ADD_IS_ON


@needs_chrome
def test_page_a_start_says_so_while_it_reads_the_folders(addbuttons):
    out, _, _ = addbuttons
    assert out["saidWhileItReads"] == "starting the preview"
    assert out["saidAfterwards"] != "starting the preview"


def tiles_by_frame(tiles, scan_id):
    return {f["n"]: f for f in next(t for t in tiles
                                    if t["id"] == scan_id)["frames"]}


def offsets_and_sizes_read(reads, path):
    return [(r[2], r[3]) for r in reads if r[1] == "lib/" + path]


@needs_chrome
def test_page_library_viewer_shows_each_frames_state_newest_scan_first(
        libviewer):
    out = libviewer[0]
    bw = out["browse"]
    assert bw["crumb"] == "library" and bw["nav"] == "03Library"
    assert [t["id"] for t in bw["tiles"]] == VIEWER_SCANS_NEWEST_FIRST
    f1 = tiles_by_frame(bw["tiles"], "2026-11-26_001")
    assert {n: (f["state"], f["buttons"], bool(f["img"]))
            for n, f in f1.items()} == {
        1: ("developed", ["View"], True),
        2: ("not developed", ["View"], False),
        4: ("developed", ["View"], True),
        5: ("raw missing", [], False),
        6: ("raw changed", [], False)}
    assert {n: f["st"] for n, f in f1.items()} == {
        1: "", 2: "", 4: "", 5: "raw missing", 6: "raw changed"}
    one = next(t for t in bw["tiles"] if t["id"] == "2026-11-26_001")
    assert "notes.txt" in one["unknown"]
    assert one["note"] == ""
    for gone in ("ppi", "MP", "developed", "2026-11-26T", "generic"):
        assert gone not in one["text"], one["text"]
    f2 = tiles_by_frame(bw["tiles"], "2026-11-26_002")
    assert (f2[1]["state"], f2[1]["buttons"]) == ("developed", ["View"])
    newer = bw["tiles"][0]
    assert (newer["state"], newer["frames"]) == ("read-only", [])
    assert newer["note"] == ("read only: made by a newer version of this "
                             "page (scan schema 12, this page knows 11): "
                             "nothing is developed or written here")


@needs_chrome
def test_page_library_viewer_browses_thumbs_never_a_raw_or_jpeg(libviewer):
    bw = libviewer[0]["browse"]
    for how, path, _, _ in bw["reads"]:
        assert path.endswith(("/library.json", "/scan.json")) or \
            (how == "url" and "/out/thumbs/" in path), (how, path)
    assert sorted({r[1] for r in bw["reads"] if r[0] == "url"}) == [
        "lib/scans/2026-11-26_001/out/thumbs/01.jpg",
        "lib/scans/2026-11-26_001/out/thumbs/04.jpg",
        "lib/scans/2026-11-26_002/out/thumbs/01.jpg"]


@needs_chrome
def test_page_library_says_its_progress_under_the_frame(libviewer):
    said = libviewer[0]["r2"]["said"]
    assert len(said) > 2
    assert all(re.fullmatch(r"developing \d+ %", word) for word in said), said


def covers_by_folder(librarygrid):
    return {c["id"]: c for c in librarygrid[0]["covers"]}


@needs_chrome
def test_page_the_library_grid_has_one_cover_per_folder_last_name_first(
        librarygrid):
    out, _, _ = librarygrid
    names = [c["id"] for c in out["covers"]]
    assert len(names) == 47
    assert names == sorted(names, reverse=True)
    assert [c["name"] for c in out["covers"]] == names
    assert "47 scans" in out["say"]
    assert out["say"].endswith(
        "not scans (left as they are): scans/stray.txt")


@needs_chrome
def test_page_a_cover_starts_a_new_row_for_each_preview(librarygrid):
    covers = covers_by_folder(librarygrid)
    assert covers["2026-12-24_001"]["strips"] == [
        {"perRow": 4, "columns": 4, "pictures": [True, True, False]},
        {"perRow": 3, "columns": 3, "pictures": [True]}]
    assert covers["2026-12-24_001"]["words"] == ""


@needs_chrome
def test_page_a_cover_without_pictures_says_why(librarygrid):
    covers = covers_by_folder(librarygrid)
    assert {folder: (covers[folder]["words"], covers[folder]["strips"])
            for folder in ("2026-12-25_001", "2026-12-23_001",
                           "2026-11-26_003")} == {
        "2026-12-25_001": ("nothing scanned", []),
        "2026-12-23_001": ("cannot be read", []),
        "2026-11-26_003": ("made by a newer version", [])}


@needs_chrome
def test_page_the_grid_reads_records_and_near_thumbnails_only(librarygrid):
    out, _, _ = librarygrid
    for how, path, _, _ in out["reads"]:
        assert path.endswith(".json") or (
            how == "url" and "/out/thumbs/" in path), (how, path)
    assert {path for path in out["listed"]
            if re.search(r"/(raw|out|focus)(/|$)", path)} == set()
    thumbs = {r[1].split("/")[2] for r in out["reads"] if r[0] == "url"}
    assert "2026-12-24_001" in thumbs
    assert not thumbs & {"2025-01-%02d far" % n for n in range(1, 21)}


@needs_chrome
def test_page_back_from_a_folder_returns_to_the_same_place(librarygrid):
    out, _, _ = librarygrid
    assert out["clicked"] == {"hash": "#lib=2025-01-21%20far", "scrollY": 0,
                              "heading": "2025-01-21 far"}
    assert out["back"]["hash"] == "#lib"
    assert out["back"]["scrolledTo"] > 0 and out["back"]["off"] <= 2


@needs_chrome
def test_page_a_folders_address_survives_a_reload(librarygrid):
    assert librarygrid[0]["reloaded"] == [
        ["My film #1 100% done", [1, 2, 3]]]


@needs_chrome
def test_page_an_unknown_folder_links_to_the_library(librarygrid):
    unknown = librarygrid[0]["unknown"]
    assert unknown["said"].startswith("not here is not in this library")
    assert (unknown["sections"], unknown["linkTo"]) == (0, "#lib")


@needs_chrome
@pytest.mark.parametrize("how, address", [
    ("close", "#lib=2026-11-26_001"), ("esc", "#lib=2026-11-26_001"),
    ("back", "#lib")])
def test_page_leaving_the_editor_keeps_the_change(librarygrid, how, address):
    assert librarygrid[0]["left"][how] == {
        "hash": address, "editorHidden": True, "added": 1}


@needs_chrome
def test_page_a_deleted_folder_leaves_the_grid_and_no_address(librarygrid):
    out, _, _ = librarygrid
    assert out["refused"] == {"hash": "#lib=2026-12-24_001", "isShown": True}
    assert out["deleted"]["hash"] == out["deleted"]["back"] == "#lib"
    assert out["deleted"]["said"].endswith("deleted 2026-12-24_001")


@needs_chrome
def test_page_recent_scans_follow_when_a_folder_was_last_scanned(recentorder):
    out, _, _ = recentorder
    last = ["2024 Lisbon"] + ["2026-12-%02d_001" % n
                              for n in range(10, 3, -1)]
    assert out["recent"] == last
    assert out["continues"] == "2024 Lisbon"
    assert out["editedRecord"] == 4
    assert out["recentAfterAnEdit"] == last
    assert out["withTheUnreadable"] == ["2024 Lisbon", "zz unreadable"]


@needs_chrome
def test_page_library_viewer_fits_a_phone_and_a_desk(libviewer):
    out, _, dl = libviewer
    for w in ("phone", "wide", "phoneFolder", "wideFolder"):
        m = out["look"][w]
        assert m["sw"] <= m["iw"] and m["btn"] >= 44, (w, m)
    assert (dl / "library-390.png").stat().st_size > 0


RENDER_HEADER_READ_BYTES = 262144


def header_then_bands_of_64_rows_twice(b):
    w, h, rows = dng_pixels(b)
    data, rb = len(b) - len(rows), w * 6
    bands = [(data + k, min(64 * rb, h * rb - k))
             for k in range(0, h * rb, 64 * rb)]
    return [(0, RENDER_HEADER_READ_BYTES)] + bands + bands


@needs_chrome
def test_page_library_viewer_renders_ftdev_renders_picture(libviewer):
    out, _, dl = libviewer
    made = dl.parent / "made"
    r2 = out["r2"]
    assert r2["during"] == "2026-11-26_001/2"
    t2 = tiles_by_frame(r2["tiles"], "2026-11-26_001")[2]
    assert (t2["state"], t2["buttons"]) == ("developed", ["View"])
    assert t2["say"] == "", t2["say"]
    jpg = base64.b64decode(r2["jpg"])
    thumb = base64.b64decode(r2["thumb"])
    assert t2["img"] == "%dx%d" % jpeg_size(thumb)
    want = json.loads((dl.parent / "lib" / "scans" / "2026-11-26_001" /
                       "scan.json").read_text())
    want = as_brought_up_from_v3_to_v11(want)
    for f in want["frames"]:
        f["focus_probe"] = f.pop("peek")
        f["earlier"] = []
        f["fastest"] = False
        f["hdr"] = False
        if f["raw"] is not None:
            f["raw"].update(columns=None, rows=None)
        if f["out"] is not None:
            f["out"]["detail"] = dict(f["detail"])
    w2, h2, _ = dng_pixels((made / "d" / "dng" / "dng_frame02.dng")
                           .read_bytes())
    by_frame(want)[2]["raw"].update(columns=w2, rows=h2)
    by_frame(want)[2]["out"] = {"file": "out/02.jpg",
                                "thumb": "out/thumbs/02.jpg",
                                "libft": LIBFT_VERSION_LITERAL,
                                "emulsion": "generic-neg",
                                "paper": "", "cmyd": [9, -6, 0, 3],
                                "tone": [0, 0, 0, 0], "rotate": 90, "dust": False,
                                "detail": dict(
                                    SHARE_DETAIL_NOISE_REDUCTION_ON)}
    assert json.loads(r2["scan"]) == want
    pr = made / "viewer.print"
    pr.write_text("emulsion = generic-neg\n\n[frame 2]\ncmyd = 9 -6 0 3\n"
                  "rotate = 90\n")
    dng2 = made / "d" / "dng" / "dng_frame02.dng"
    ref, r = render_run(FTWEB / "ftdev", dng2, pr, 2, made / "ref", "--job",
                        made / "job.txt", "--thumb", 512)
    assert ref is not None, r.stderr
    same_picture(jpg, ref)
    same_picture(thumb, (made / "ref" / "render_frame02.thumb.jpg")
                 .read_bytes())
    reads = offsets_and_sizes_read(r2["reads"],
                                   "scans/2026-11-26_001/raw/02.dng")
    assert reads == header_then_bands_of_64_rows_twice(dng2.read_bytes())
    assert {r[1] for r in r2["reads"] if "/raw/" in r[1]} == {
        "lib/scans/2026-11-26_001/raw/02.dng"}


@needs_chrome
def test_page_library_viewer_renders_an_edited_raw_as_it_is(libviewer):
    out, _, dl = libviewer
    made = dl.parent / "made"
    ed = out["edited"]
    t = tiles_by_frame(ed["tiles"], "2026-11-26_002")[1]
    assert (t["state"], t["buttons"]) == ("developed", ["View"]), t
    assert t["say"] == "", t["say"]
    assert offsets_and_sizes_read(
        ed["reads"], "scans/2026-11-26_002/raw/01.dng") == \
        header_then_bands_of_64_rows_twice(
            (made / "d" / "dng" / "dng_frame01.dng").read_bytes())
    sc2 = json.loads(ed["scan"])
    assert sc2["schema"] == 11 and by_frame(sc2)[1]["dust"] is False
    assert by_frame(sc2)[1]["earlier"] == ["out/01.jpg"]
    assert by_frame(sc2)[1]["out"]["file"] == "out/01-2.jpg"
    assert by_frame(sc2)[1]["out"]["dust"] is False
    assert by_frame(sc2)[1]["out"]["detail"] == SHARE_DETAIL_NOISE_REDUCTION_ON
    assert sorted(k for k in ed["calls"] if "2026-11-26_002" in k) == [
        "scans/2026-11-26_002/" + p
        for p in ("out/01-2.jpg", "out/thumbs/01.jpg", "scan.json")]


@needs_chrome
def test_page_library_viewer_renders_a_deleted_jpeg_again(libviewer):
    out, _, dl = libviewer
    made = dl.parent / "made"
    bk = out["back"]
    g = tiles_by_frame(bk["gone"], "2026-11-26_001")[1]
    assert (g["state"], g["buttons"], g["img"]) == ("not developed", ["View"], "")
    t = tiles_by_frame(bk["tiles"], "2026-11-26_001")[1]
    assert (t["state"], t["buttons"]) == ("developed", ["View"]) and t["img"]
    assert by_frame(json.loads(bk["scan"]))[1]["out"] == {
        "file": "out/01.jpg", "thumb": "out/thumbs/01.jpg",
        "libft": LIBFT_VERSION_LITERAL,
        "emulsion": "generic-neg", "paper": "", "cmyd": [0, 0, 0, 0],
        "tone": [0, 0, 0, 0], "rotate": 0, "dust": False,
        "detail": SHARE_DETAIL_NOISE_REDUCTION_ON}
    pr1 = made / "viewer1.print"
    pr1.write_text("emulsion = generic-neg\n")
    ref1, r = render_run(FTWEB / "ftdev", made / "d" / "dng" /
                         "dng_frame01.dng", pr1, 1,
                         made / "ref1", "--job", made / "job.txt")
    assert ref1 is not None, r.stderr
    same_picture(base64.b64decode(bk["jpg"]), ref1)


@needs_chrome
def test_page_library_viewer_leaves_a_newer_scan_and_the_rest_alone(libviewer):
    out = libviewer[0]
    assert out["newer"] == out["newerBefore"]
    assert sorted(out["calls"]) == ["scans/2026-11-26_001/" + p for p in (
        "out/01.jpg", "out/02.jpg", "out/thumbs/01.jpg", "out/thumbs/02.jpg",
        "scan.json")] + ["scans/2026-11-26_002/" + p for p in (
            "out/01-2.jpg", "out/thumbs/01.jpg", "scan.json")]


@needs_chrome
def test_page_library_editor_shows_base_beside_current_and_resets_to_it(
        libviewer):
    out, _, dl = libviewer
    e = out["editor"]
    w2, h2, _ = dng_pixels((dl.parent / "made" / "d" / "dng" /
                            "dng_frame02.dng").read_bytes())
    assert e["title"].endswith(" \u00b7 750 ppi \u00b7 %d \u00d7 %d px" %
                               (w2, h2)), e["title"]
    assert e["compare"] == {"pressed": "true",
                            "captions": ["base", "current"],
                            "differ": True}, e["compare"]
    assert e["toned"]["sliders"]["Highlights"] == ["-100", -100], e["toned"]
    assert e["toned"]["sliders"]["Cyan"] == ["+10", 10], e["toned"]
    assert e["toned"]["focus"] == "BODY", e["toned"]
    assert e["afterOverlappingRefusals"] == {
        "refused": [0, 0, -100, 0], "next": [0, 0, -100, 7]}, e
    r = e["reset"]
    assert r["tone"] == [0, 0, 0, 0], r
    assert (r["cmyd"], r["dust"], r["rotate"]) == ([0, 0, 0, 0], False, 90)
    assert r["detail"] == SHARE_DETAIL_NOISE_REDUCTION_ON
    done = e["rendered"]["frame"]
    assert (done["out"]["file"], done["out"]["cmyd"], done["earlier"]) == (
        "out/02-2.jpg", [0, 0, 0, 0], ["out/02.jpg"]), done
    assert e["rendered"]["said"] == "developed", e["rendered"]["said"]


@needs_chrome
def test_page_library_viewer_reads_raws_android_chrome_hides_via_the_older_picker(
        libviewer):
    a = libviewer[0]["android"]
    assert a["beforeRawsShown"] is False
    assert "see the raws" not in a["beforeSay"]
    hidden = tiles_by_frame(a["hidden"]["tiles"], "2026-11-26_001")
    assert {n: f["state"] for n, f in hidden.items()
            if f["state"] != "not scanned"} == {
        n: "raw missing" for n in (1, 2, 4, 5, 6)}
    assert "choose this library folder to see the raws" in a["hidden"]["say"]
    assert a["picked"]["tiles"] == a["before"]
    assert "see the raws" not in a["picked"]["say"]
    assert a["repicked"]["tiles"] == a["before"]
    assert a["repicked"]["say"] == ("nothing from this library in what was "
                                    "chosen (2 files): choose the library "
                                    "folder itself")
    f2 = tiles_by_frame(a["rendered"], "2026-11-26_001")[2]
    assert (f2["state"], f2["buttons"]) == ("developed", ["View"])
    assert f2["say"] == "", f2["say"]


def check_live_jpeg(jpg):
    assert jpg[:2] == b"\xff\xd8" and jpg[-2:] == b"\xff\xd9"
    assert exif_orientation(jpg) in (2, 4, 5, 7)
    w, h = jpeg_size(jpg)
    assert w > 100 and h > 100


panel = run_fixture("panel", "panel", gate="preview")
EST_TIME = r"\d+ s|\d+ m \d\d s"


def est_seconds(text):
    m = re.fullmatch(r"(?:(\d+) m )?(\d+) s", text)
    return int(m[1] or 0) * 60 + int(m[2])


@needs_chrome
def test_switch_picks_one_side(panel):
    out, _, _ = panel
    assert (out["dmaxSide"]["fast"], out["dmaxSide"]["dmax"]) == (False, True)
    assert (out["fastSide"]["fast"], out["fastSide"]["dmax"]) == (True, False)
    assert out["backToDmax"] == out["dmaxSide"]


@needs_chrome
def test_est_follows_the_switch(panel):
    out, _, _ = panel
    assert out["estMid"] == {"open": True, "est": "—"}
    dmax, fast = out["dmaxSide"]["est"], out["fastSide"]["est"]
    assert re.fullmatch(EST_TIME, dmax) and re.fullmatch(EST_TIME, fast)
    assert est_seconds(fast) < est_seconds(dmax)


@needs_chrome
def test_locked_frame_keeps_est(panel):
    out, _, _ = panel
    locked = out["locked"]
    assert locked["switchOff"] == [True, True]
    assert re.fullmatch(EST_TIME, locked["est"])


@needs_chrome
def test_est_after_confirm_for_pending_and_locked_frames(panel):
    out, _, _ = panel
    for n in ("2", "1"):
        assert re.fullmatch(EST_TIME, out["afterTheQueue"][n]["est"]), n
    assert out["afterTheQueue"]["1"]["switchOff"] == [True, True]
    assert out["afterTheQueue"]["2"]["switchOff"] == [False, False]


@needs_chrome
def test_est_says_nothing_while_the_frames_answer_is_pending(panel):
    out, _, _ = panel
    assert re.fullmatch(EST_TIME, out["estOfFrame2"])
    assert out["estWhileAsked"] == ""
    assert re.fullmatch(EST_TIME, out["estOnceLetGo"])


@needs_chrome
def test_est_for_another_frame_keeps_the_selected_frames_answer(panel):
    out, _, _ = panel
    assert re.fullmatch(EST_TIME, out["estAfterAnotherFramesAsk"])


@needs_chrome
def test_page_says_nothing_of_dmax_after_a_slowed_scan(panel):
    of_slowed, of_unmeasurable_at_1x = panel[0]["saidOfDmax"]
    assert of_slowed == []
    assert "dmax: not measured: " in of_unmeasurable_at_1x[0]


@needs_chrome
def test_est_is_redone_when_the_focus_map_or_dmax_change(panel):
    out, _, _ = panel
    assert out["estRedone"] == {"focusMap": True, "dmax": True}


@needs_chrome
def test_toggle_grid_is_square(panel):
    out, _, _ = panel
    b = out["boxes"]
    toggles = [b[k] for k in ("fprobe", "fdust", "fnr")]
    assert {x["pressed"] for x in toggles} == {True, False}, toggles
    assert all(x["fits"] for x in toggles), toggles
    cells = toggles + [b["fgap"]]
    assert max(x["width"] for x in cells) - min(x["width"] for x in cells) <= 1
    assert abs(b["fprobe"]["left"] - b["fdust"]["left"]) <= 1
    assert abs(b["fgap"]["left"] - b["fnr"]["left"]) <= 1
    for k in ("fgap", "fnr"):
        assert abs(b[k]["right"] - b["fppi"]["right"]) <= 1, (k, b)
    assert abs(b["fprobe"]["top"] - b["fgap"]["top"]) <= 1
    assert abs(b["fdust"]["top"] - b["fnr"]["top"]) <= 1
    assert {x["font"] for x in toggles} == {b["landingProbeFont"]}, b


dustpv = run_fixture("dustpv", "dustpv")


@needs_chrome
@pytest.mark.dust
@pytest.mark.skipif(os.environ.get("FT_TEST_GPU") != "1",
                    reason="dust.js refuses a CPU adapter: FT_TEST_GPU=1")
def test_page_dust_box_prints_the_cleaned_copy_on_a_gpu(dustpv):
    out, _, _ = dustpv
    assert out["before"] is False
    print("dust on the preview:", out["on"]["ms"] - out["t0"], "ms on",
          out["on"]["gpu"])
    assert (out["on"]["box"], out["on"]["err"]) == (True, "")
    assert out["on"]["gpu"] and "swiftshader" not in out["on"]["gpu"].lower()
    assert out["on"]["said"] == "", out["on"]["said"]
    assert any(line.endswith("dust: webgpu adapter: " + out["on"]["gpu"])
               for line in out["on"]["logged"]), out["on"]["logged"]
    assert out["off"] == {"box": False, "said": ""}


PREVIEW_LINES_AT_525_PPI = 4795
COMPANDING_ERROR_OF_FULL_SCALE_MAX = 0.006
COMPANDING_BIAS_OF_FULL_SCALE_MAX = 0.001


def check_preview_dng_is_the_image_the_fake_scanner_sent(dng, image):
    np = pytest.importorskip("numpy")
    columns, rows, samples = dng_pixels(dng)
    assert (columns, rows) == (666, PREVIEW_LINES_AT_525_PPI - 2)
    num, den = struct.unpack_from("<II", dng, dng_tags(dng)[
        TIFF_X_RESOLUTION][2])
    assert num / den == 525
    sent = np.fromfile(image, "<u2").reshape(-1, columns, 3)[
        :PREVIEW_LINES_AT_525_PPI].astype(float)
    flat = (sent - FAKE_SCANNER_DARK) / (FAKE_SCANNER_WHITE -
                                         FAKE_SCANNER_DARK)
    want = np.stack([flat[2:, :, 0], flat[1:-1, :, 1], flat[:-2, :, 2]], axis=2)
    off = np.frombuffer(samples, "<u2").reshape(rows, columns, 3) / 65535 - want
    assert np.abs(off).max() <= COMPANDING_ERROR_OF_FULL_SCALE_MAX
    assert abs(off.mean()) <= COMPANDING_BIAS_OF_FULL_SCALE_MAX


folder = run_fixture("folder", "folder", gate="window", end_gate=True)


@needs_chrome
def test_page_folder_writer_writes_while_the_window_scans(folder, pages):
    out, box, dl = folder
    s = out["strip"]
    at = "scans/%s/" % out["folder"]
    lv = out["live"]
    assert lv["said"] == "frame 1 saved", lv["said"]
    assert list(lv["files"]) == library_files_after_scan(
        out["folder"], first_preview([1]),
        crops=focus_crop_files(out["scan"])), \
        list(lv["files"])
    for f in ("raw/1_01.dng", "out/1_01.jpg"):
        assert lv["closed"][at + f] is True, lv["closed"]
        assert lv["calls"][at + f] > 2, lv["calls"]
    assert lv["aborts"] == 0
    live = base64.b64decode(out["liveJpeg"])
    check_live_jpeg(live)
    assert len(live) == lv["files"][at + "out/1_01.jpg"]["size"]
    assert "cmyd=" in jpeg_comment(live)
    thumb = base64.b64decode(out["liveThumb"])
    assert thumb[:2] == b"\xff\xd8" and thumb[-2:] == b"\xff\xd9"
    assert len(thumb) == lv["files"][at + "out/thumbs/1_01.jpg"]["size"]
    tw, th = jpeg_size(thumb)
    jw, jh = jpeg_size(live)
    assert max(tw, th) == min(512, max(jw, jh)) and (tw > th) == (jw > jh)
    assert exif_orientation(thumb) == exif_orientation(live)
    assert jpeg_comment(thumb) == ""
    dng = base64.b64decode(out["liveDng"])
    assert len(dng) == lv["files"][at + "raw/1_01.dng"]["size"]
    w, h, _ = dng_pixels(dng)
    assert (w, h) == jpeg_size(live)
    t = dng_tags(dng)
    assert t[TIFF_ORIENTATION][2] == exif_orientation(live)
    samples_per_pixel = 3
    assert t[TIFF_PHOTOMETRIC][2] == PHOTOMETRIC_LINEAR_RAW and \
        t[TIFF_BITS_PER_SAMPLE][1] == samples_per_pixel
    description = t[TIFF_IMAGE_DESCRIPTION]
    desc = dng[description[2]:description[2] + description[1] - 1].decode()
    assert desc.startswith("holder=24x217 ppi="), desc
    assert (" scan=%s " % s) in desc and desc.endswith(" frame=1"), desc
    preview = base64.b64decode(out["preview"])
    assert len(preview) == lv["files"][at + "raw/preview1.dng"]["size"]
    pt = dng_tags(preview)
    assert pt[TIFF_PHOTOMETRIC][2] == PHOTOMETRIC_LINEAR_RAW and \
        pt[TIFF_BITS_PER_SAMPLE][1] == samples_per_pixel
    check_preview_dng_is_the_image_the_fake_scanner_sent(preview, pages.raw)
    sc = out["scan"]
    assert json.loads(lv["files"][at + "preview1.json"]["text"]) == sc
    assert list(sc) == ["schema", "created", "versions", "holder", "ppi",
                        "jpeg", "emulsion", "paper", "proxy", "detected", "job",
                        "focus", "frames"], list(sc)
    assert sc["schema"] == 11
    assert re.fullmatch(r"\d{4}-\d\d-\d\dT\d\d:\d\d:\d\d", sc["created"])
    assert sc["created"][:10] == s[:10]
    assert sc["versions"] == out["versions"]
    assert sc["holder"] == HOLDER_AFTER_THE_FAKE_PREVIEW_END, sc["holder"]
    assert (sc["ppi"], sc["jpeg"], sc["emulsion"], sc["paper"]) == \
        (525, True, "generic-neg", "")
    assert sc["proxy"] == "raw/preview1.dng"
    assert re.findall(r"^\[frame (\d+)\]", sc["detected"], re.M) == \
        [str(n) for n in range(1, 7)]
    assert re.findall(r"^\[frame (\d+)\]", sc["job"], re.M) == \
        [str(n) for n in range(1, 7)]
    assert re.search(r"(?m)^frame 1 = ", sc["focus"]), sc["focus"]
    fr = by_frame(sc)
    assert sorted(fr) == [1, 2, 3, 4, 5, 6]
    win = out["task"]
    for n, f in fr.items():
        assert list(f) == ["n", "decision", "ppi", "focus_probe", "fastest",
                           "hdr",
                           "name", "cmyd", "tone", "rotate", "dust",
                           "detail", "focus", "raw", "failed", "out",
                           "earlier"], list(f)
        assert f["dust"] is False, f
        assert (f["decision"], f["ppi"], f["focus_probe"], f["name"],
                f["cmyd"], f["tone"], f["rotate"], f["failed"]) == \
            ({1: "confirmed", 6: "pending"}.get(n, "skipped"), 525, 1, "",
             [0, 0, 0, 0], [0, 0, 0, 0], 0, None), f
        assert f["detail"] == SHARE_DETAIL_NOISE_REDUCTION_ON
        if n != 1:
            assert (f["focus"], f["raw"], f["out"]) == (None, None, None), f
    f1 = fr[1]
    fo = f1["focus"]
    assert (fo["offset"], fo["scale"], fo["source"]) == \
        (win["offset"], win["ppi"] * win["bin"], "probe"), fo
    assert list(fo) == ["offset", "scale", "source", "ccd", "lens",
                        "expected", "peak", "top", "crops", "check"], fo
    assert isinstance(fo["offset"], int)
    assert sorted(c[0] for c in fo["crops"]) == sorted(win["sweep"]), fo
    assert all(c[1] > 0 for c in fo["crops"]), fo
    assert round(fo["peak"]) == fo["offset"] and fo["top"] > 0, fo
    assert f1["raw"] == {"file": "raw/1_01.dng", "bytes": len(dng),
                         "sha256": hashlib.sha256(dng).hexdigest(),
                         "task": win["id"], "boot": win["boot"],
                         "columns": f1["raw"]["columns"],
                         "rows": f1["raw"]["rows"]}, f1["raw"]
    assert (f1["raw"]["columns"], f1["raw"]["rows"]) == dng_pixels(dng)[:2]
    assert f1["out"] == {"file": "out/1_01.jpg", "thumb": "out/thumbs/1_01.jpg",
                         "libft": sc["versions"]["libft"],
                         "emulsion": "generic-neg", "paper": "",
                         "cmyd": [0, 0, 0, 0], "tone": [0, 0, 0, 0],
                         "rotate": 0, "dust": False,
                         "detail": SHARE_DETAIL_NOISE_REDUCTION_ON}, f1["out"]
    sp = out["spool"]
    assert sp["keep"] == [False], sp["keep"]
    assert any(full for _, full in sp["said"]), sp["said"]
    assert any(b < 64 << 10 for b, _ in sp["said"]), sp["said"]
    assert any("saving is slower than the scanner: it waits" in t
               for t in sp["qsw"]), sp["qsw"]
    assert not any(f.startswith(sp["win"] + "@") for f in sp["opfs"]), sp
    assert any(f.startswith("strip@") for f in sp["opfs"]), sp["opfs"]
    assert "browser is not supported" in out["noapi"]["said"], out["noapi"]
    assert out["noapi"]["disabled"] is True
    assert list(dl.iterdir()) == []


FAULTY_GREEN_CCD_PIXELS = range(4000, 4480, 12)
faulty = run_fixture(
    "faulty", "folder", gate="window", end_gate=True,
    faulty_txt="".join("%d g\n" % p for p in FAULTY_GREEN_CCD_PIXELS))


def page_dng_and_jpeg(run):
    np = pytest.importorskip("numpy")
    Image = pytest.importorskip("PIL.Image")
    width, height, samples = dng_pixels(base64.b64decode(run[0]["liveDng"]))
    jpeg = Image.open(io.BytesIO(base64.b64decode(run[0]["liveJpeg"])))
    return (np.frombuffer(samples, "<u2").reshape(height, width, 3)
            .astype(int), np.asarray(jpeg).astype(int))


JPEG_COLUMNS_A_CHANGE_MAY_SPREAD = 24


@needs_chrome
def test_page_scan_repairs_the_scan_servers_stored_pixels(folder, faulty):
    np = pytest.importorskip("numpy")
    dng_without, jpeg_without = page_dng_and_jpeg(folder)
    dng, jpeg = page_dng_and_jpeg(faulty)
    changed = (dng != dng_without).any(axis=0)
    columns = np.flatnonzero(changed[:, 1])
    output_pixels_apart = FAULTY_GREEN_CCD_PIXELS.step // \
        faulty[0]["task"]["bin"]
    assert len(columns) == len(FAULTY_GREEN_CCD_PIXELS)
    assert set(np.diff(columns)) == {output_pixels_apart}
    assert not changed[:, [0, 2]].any()
    green = dng[:, :, 1]
    neighbours_mix = (green[:, columns - 1] + green[:, columns + 1]) / 2
    assert np.abs(green[:, columns] - neighbours_mix).max() <= 1
    assert np.abs(green[:, columns - 1] - green[:, columns + 1]).max() > 1000
    in_the_jpeg = np.flatnonzero((jpeg != jpeg_without).any(axis=(0, 2)))
    assert in_the_jpeg.size > 0
    assert in_the_jpeg[0] >= columns[0] - JPEG_COLUMNS_A_CHANGE_MAY_SPREAD
    assert in_the_jpeg[-1] <= columns[-1] + JPEG_COLUMNS_A_CHANGE_MAY_SPREAD


livestop = run_fixture("livestop", "livestop", gate="window", gate_at=0.25)


@needs_chrome
def test_page_live_stop_leaves_no_file(livestop):
    out, _, dl = livestop
    at = out["stopped"]["base"]
    assert at + "raw/1_01.dng" in out["mid"]["files"], out["mid"]
    assert at + "out/1_01.jpg" in out["mid"]["files"], out["mid"]
    assert "frame 1: saving" in out["mid"]["said"], out["mid"]["said"]
    st = out["stopped"]
    assert "frame 1: stopped: nothing kept" in st["said"], st["said"]
    assert list(st["files"]) == library_files_after_scan(
        out["folder"], [], crops=focus_crop_files(out["scan"])), st["files"]
    f1 = by_frame(out["scan"])[1]
    assert (f1["raw"], f1["out"], f1["failed"]) == (None, None, "stopped")
    assert st["aborts"] >= 1
    assert all(t[1] != "done" for t in st["tasks"]), st["tasks"]
    assert list(dl.iterdir()) == []


qsswitch = run_fixture("qsswitch", "qsswitch", gate="window",
                      gate_at=0.25)


@needs_chrome
def test_page_live_switch_while_opening_leaves_no_file(qsswitch):
    out, _, dl = qsswitch
    frame_files_not_the_proxy = lambda fs: [n for n in fs if re.search(
        r"/(raw/1_\d\d(_\d+)?\.dng|out/(thumbs/)?1_\d\d(_\d+)?\.jpg)$", n)]
    assert frame_files_not_the_proxy(out["away"]["files"]) == [], out["away"]
    assert frame_files_not_the_proxy(out["files"]) == [], out["files"]
    assert out["probe"] == "ok", out["probe"]
    assert list(dl.iterdir()) == []


def rgb(h):
    return "rgb(%d, %d, %d)" % tuple(int(h[i:i + 2], 16) for i in (1, 3, 5))


@needs_chrome
def test_page_look(landing):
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
    for w in ("wide", "phone"):
        r = out["review"][w]
        assert r["big"] > 0 and r["bwh"] >= r["big"], (w, r)
    r = out["review"]["wide"]
    assert r["bw"] == rgb("#161616"), r
    assert r["fst"] == rgb(r["sc"][r["state"]]), r
    assert r["kbd"] == ("←,x,Enter,→,c,v,Ctrl+Z,Ctrl+Shift+Z"), r["kbd"]
    assert out["reduced"] == "none"


caledge = run_fixture("caledge", "edge",
                      rule=answer_crops_with_amplitudes(
                          {k: 100 * k for k in range(1, 9)}))


@needs_chrome
def test_page_probe_rising_at_the_reach_asks_for_calibration(caledge):
    out, box, _ = caledge
    assert "focus is out of reach: calibrate focus" in out["fmw"], out["fmw"]
    assert out["map"].count("\n") == 4
    assert out["state1"] == "retry"


@needs_chrome
def test_page_the_log_says_why_no_focus_was_found(caledge):
    out, _, _ = caledge
    crops = lines_on(out["log"], "focus.crop")
    [not_found] = lines_on(out["log"], "focus.not_found")
    [calibration] = lines_on(out["log"], "focus.calibration")
    assert not_found["frames"] == [1] and not_found["why"]
    assert not_found["cause"] == ids_of(crops)
    assert calibration["cause"] == [not_found["id"]]
    assert calibration["said"] == "focus is out of reach: calibrate focus"
    assert not lines_on(out["log"], "focus.chosen")
    assert len(crops) == len(out["crops"])
    kept = lines_on(out["log"], "focus.crop_kept")
    assert sorted(line["file"] for line in kept) == sorted(out["focusFiles"])


RUN_PAGE_KEYWORDS_BY_FIXTURE["races"] = dict(mode="races")


@pytest.fixture(scope="module")
def races(pages):
    return pages.get("races")[0]


@needs_chrome
def test_page_back_to_back_edits_save_the_last_job(races):
    out = races
    up0 = out["up0"]
    assert out["adds"] == [up0 + 2, True], out
    assert out["addState"] == [True, up0 + 2], out
    assert out["undo2"] == [out["s0"], "%d/2" % up0], out
    assert out["redo2"] == [out["s2"], "%d/0" % (up0 + 2)], out
    assert out["redoState"] == [True, up0 + 2], out
    assert out["other"] is None, out
    assert out["own"] == "%d/1" % (up0 + 1), out
    assert out["ownState"] == [True, up0 + 1], out
    assert out["flush"][0] is True and out["flush"][1] == "0/0", out


RUN_PAGE_KEYWORDS_BY_FIXTURE["edits2"] = dict(
    mode="edits2", rule=drop_the_first_preview_open, gate="preview")


@pytest.fixture(scope="module")
def edits2(pages):
    return pages.get("edits2")[0]


@needs_chrome
def test_page_frame_edits_refusals_and_undo_guards(edits2):
    out = edits2
    assert out["blockerBeforeDelete"] == "waiting", out["blockerBeforeDelete"]
    o = out["open"]
    for op in ("split", "merge", "add", "set"):
        assert o[op] == "the preview is still coming", (op, o)
    assert o["still"] is True, o
    assert out["ctrl"] == [["undo-edit", "redo-edit"]] * 2, out["ctrl"]
    made = out["made"]
    assert made == 7, out
    assert out["undoSel"][1] is True, out["undoSel"]
    r = out["redo"]
    assert r["k"] == [2, 0, 0, 0] and r["w"] == [2, 0, 0, 0], r
    assert r["shown"] == "+2,0,0,0", r
    assert r["file"]["cmyd"] == [2, 0, 0, 0], r["file"]
    assert out["mergeSel"] == 4, out
    assert out["guard"] == [2, 0, 0, 0], out
    assert made not in by_frame(out["merged"]), out["merged"]["frames"]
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


ScannerWaits = collections.namedtuple("ScannerWaits",
                                     "count total_ms longest_ms")


def scanner_waits_per_scan(box):
    log = (box / "ftwebd.out").read_text(errors="replace")
    return [ScannerWaits(*map(int, m)) for m in re.findall(
        r"data: scanner waited for the page (\d+)x, (\d+) ms in all, "
        r"longest (\d+) ms", log)]


stuckfolder = run_fixture("stuckfolder", "stuckfolder", alone=True)


def order_of_the_failure(out, box):
    trace = out.get("trace") or []
    t0 = trace[0][0] if trace else 0
    seen = ["%8.3f s  %s" % (t - t0, what) for t, what in trace]
    log = (box / "ftwebd.out").read_text(errors="replace").splitlines()
    told = [line for line in log
            if re.search(r"data:|fail|fell behind|task", line)]
    return ("\n--- the proxy saw, in order:\n" + "\n".join(seen[-40:]) +
            "\n--- Sancho logged:\n" + "\n".join(told[-40:]))


PAGE_FELL_BEHIND = ("crop 0: this computer fell behind the scanner: "
                    "this scan failed")


@needs_chrome
def test_page_a_stuck_folder_stops_the_scan_and_says_why(
        stuckfolder):
    out, box, _ = stuckfolder
    assert out["files"] == \
        library_files_after_scan(out["folder"], first_preview([1]),
                                 jpeg=False), out["files"]
    assert all(out["sizes"][f] > 0 for f in out["files"])
    assert out["landed"] == [1], out["landed"]
    assert out["said"].endswith(
        "frame 6: " + PAGE_FELL_BEHIND + ": nothing kept"), \
        out["said"] + order_of_the_failure(out, box)
    assert out["retry"] == [6], out["retry"]
    assert page_lag_failures(box) == [1000], page_lag_failures(box)
    waits = scanner_waits_per_scan(box)
    assert len(waits) == 3, waits
    _, window1, window6 = waits
    assert window1.longest_ms < 500, waits
    assert window6.longest_ms >= 1000, waits
    assert not any(full for _, full in out["spool1"]), out["spool1"]
    assert any(full for _, full in out["spool6"]), out["spool6"]


blocksitself = run_fixture("blocksitself", "blocksitself", alone=True)


@needs_chrome
def test_page_that_blocks_its_own_main_thread_fails_its_scan(blocksitself):
    out, box, _ = blocksitself
    assert page_lag_failures(box) == [1000], page_lag_failures(box)
    [(_, state, frames, _)] = out["tasks"]
    assert (state, frames) == ("failed", [1]), out["tasks"]


short = run_fixture("short", "short",
                    env={"FTWEBD_SIMULATED_SHORT_SCAN": "2:300"})


@needs_chrome
def test_page_short_scan_leaves_nothing(short):
    out, box, _ = short
    assert out["state"] == "failed", out["state"]
    assert list(out["files"]) == \
        library_files_after_scan(out["folder"], []), out["files"]
    assert 1 not in out["landed"]
    fr = by_frame(out["scan"])
    assert (fr[1]["raw"], fr[1]["out"]) == (None, None), fr[1]
    assert fr[1]["failed"], fr[1]
    assert not [f for f in fr.values() if f["raw"] or f["out"]]
    assert not [f for f in out["opfs"] if f.startswith(out["win"] + "@")]


orient = run_fixture("orient", "orient", is_orientation_served=True)
ROTATIONS = (0, 90, 180, 270)
SIMULATOR_FRAMES_THE_SHIPPED_V3_NETWORK_TURNS = {1: 90, 2: 90, 3: 90, 4: 90,
                                                 5: 90}


@needs_chrome
def test_page_preview_turns_frames_with_the_shipped_network(orient):
    out, _, _ = orient
    assert "fell behind" not in out["status"], out["status"]
    shown = {int(n): r for n, r in out["shown"].items()}
    assert sorted(shown) == [1, 2, 3, 4, 5, 6], shown
    assert all(r in ROTATIONS for r in shown.values()), shown
    assert {n: f["rotate"] for n, f in by_frame(out["scan"]).items()} == \
        shown
    turned = {n: r for n, r in shown.items() if r}
    assert turned, ("the shipped network turns none of the simulator's "
                    "frames now; it turned %s"
                    % SIMULATOR_FRAMES_THE_SHIPPED_V3_NETWORK_TURNS)


recover = run_fixture("recover", "recover", gate="window", gate_at=0.25,
                      alone=True)


@needs_chrome
def test_page_rescans_a_frame_whose_scan_a_reload_stopped_then_per_frame(
        recover):
    out, box, _ = recover
    w6 = [t for t in out["before"]["tasks"] if t[2] == [6]]
    assert len(w6) == 1 and w6[0][1] == "running", out["before"]
    stopped_id, _, _, name = w6[0]
    after = [t for t in out["after"]["tasks"] if t[2] == [6]]
    assert after == [[stopped_id, "failed", [6], name],
                     [stopped_id + 1, "done", [6], name]], out["after"]
    assert [[r["id"], r["result"], r["reason"]]
            for r in out["after"]["ledger"] if r["id"] == stopped_id] == \
        [[stopped_id, "failed", "this computer fell behind the scanner"]], out["after"]["ledger"]
    assert "while away: frame 6 failed (this computer fell behind the scanner)" in out["stSeen"], \
        out["stSeen"]
    assert page_lag_failures(box) == [1000], page_lag_failures(box)
    opens = [int(m.group(2)) for m in map(WS_OPEN_TASK_FROM.match,
                                          out["heads"])
             if m and int(m.group(1)) in (stopped_id, stopped_id + 1)]
    assert opens == [0, 0], opens
    shown = out["qswSeen"]
    first_word_on_frame_6 = next(
        (part for x in shown for part in x.split(" · ")
         if part.startswith("frame 6")), "")
    assert re.fullmatch(r"frame 6: saving \d+ %", first_word_on_frame_6), shown
    assert shown[-1] == "frame 6 saved", shown
    assert out["asked"] == [0, 0, 0], out["asked"]
    assert out["after"]["requested"] == 1 and out["after"]["alw"] is True
    at = "scans/%s/" % out["folder"]
    frame = lambda b: [at + "raw/%s.dng" % b, at + "out/%s.jpg" % b,
                       at + "out/thumbs/%s.jpg" % b]
    assert out["after"]["files"] == \
        library_files_after_scan(out["folder"], first_preview((1, 6))), \
        out["after"]
    assert out["after"]["calls"] == sorted(
        frame("1_06") + [at + "preview1.json"]), \
        out["after"]
    assert sorted(out["after"]["landed"]) == [1, 6]
    a = out["again"]
    assert len(a["previews"]) == 1 and a["previews"][0][1] == "done"
    assert a["nf"] == 6
    was, now = out["stripAtTheScan"], a["strip"]
    assert now["size"] == was["size"]
    assert now["size"][2] == PREVIEW_LINES_AT_525_PPI - 2
    assert max(abs(x - y) for x, y in zip(
        base64.b64decode(was["rgba"]), base64.b64decode(now["rgba"]),
        strict=True)) <= 1
    assert re.findall(r"window = .*", a["job"]) == \
        re.findall(r"window = .*", out["before"]["job"])
    assert a["files"] == \
        library_files_after_scan(out["folder"], first_preview((1, 3, 6))), \
        a["files"]
    assert a["calls"] == sorted(
        frame("1_03") + [at + "preview1.json"]), a["calls"]
    assert "\nframe=3\n" in "\n" + jpeg_comment(base64.b64decode(a["jpg3"]))
    assert sorted(a["landed"]) == [1, 3, 5, 6]
    shares = [t[2] for t in a["tasks"]]
    assert shares.count([1]) == 1 and shares.count([6]) == 1 and \
        shares.count([3]) == 1, a["tasks"]
    assert a["st45"] == ["retry", "done"], a
    assert a["q45"] == [False, False], a
    assert not [t for t in shares if 4 in t or 5 in t], a["tasks"]


@needs_chrome
def test_page_forgets_the_film_shift_once_a_new_preview_replaces_the_lost_one(
        recover):
    out, _, _ = recover
    focus = out["again"]["focus"]
    assert "film_shift_mm" not in focus
    assert "# focus per frame" in focus


WORKER_TRANSFER_LISTS_IN_NODE_JS = r"""
const fs = require("fs"), vm = require("vm"), path = require("path");
const [www, callsJson] = process.argv.slice(1);
const replies = new Map();
globalThis.self = globalThis;
globalThis.importScripts = () => {};
globalThis.postMessage = (m, transfer) => replies.get(m.id)({ m, transfer: transfer || [] });
globalThis.fetch = async () => new Response(fs.readFileSync(path.join(www, "ftweb.wasm")),
  { headers: { "content-type": "application/wasm" } });
vm.runInThisContext(fs.readFileSync(path.join(www, "ftweb.js"), "utf8"), { filename: "ftweb.js" });
(async () => {
  const said = [];
  let id = 0;
  for (const [op, a] of JSON.parse(callsJson)) {
    const { m, transfer } = await new Promise((y) => {
      replies.set(++id, y);
      self.onmessage({ data: { id, op, a } });
    });
    if (m.err != null) throw new Error(op + ": " + m.err);
    const r = m.r,
      fields = r && typeof r === "object" && !ArrayBuffer.isView(r) ? Object.values(r) : [],
      answerBuffers = new Set([r, ...fields].filter((b) => ArrayBuffer.isView(b)).map((b) => b.buffer));
    said.push({ op, transferred: transfer.map((t) => t instanceof ArrayBuffer && answerBuffers.has(t)),
                jpg: r && typeof r.jpg, jpg_path: r && typeof r.jpg_path });
  }
  console.log(JSON.stringify(said));
})().then(() => process.stdout.write("", () => process.exit(0)), (e) => {
  console.error(e.stack || e.message);
  process.exit(1);
});
"""


def test_worker_transfers_the_bytes_each_op_declares_never_a_file_name(
        built):
    frame_with_a_raw = {"read": {"state": "ok", "scan": {
        "proxy": "raw/strip.dng",
        "frames": [{"n": 1, "raw": {"file": "raw/01.dng", "bytes": 8}}]}},
        "n": 1, "size": None}
    calls = [["decodeTable", ["sqrt1"]],
             ["libraryFrame", [frame_with_a_raw]],
             ["version", []]]
    r = subprocess.run([NODE, "-e", WORKER_TRANSFER_LISTS_IN_NODE_JS,
                        str(WWW), json.dumps(calls)],
                       capture_output=True, text=True)
    assert r.returncode == 0, r.stderr
    said = {s["op"]: s for s in json.loads(r.stdout)}
    assert said["decodeTable"]["transferred"] == [True], said
    assert said["libraryFrame"]["jpg"] == "undefined", said
    assert said["libraryFrame"]["jpg_path"] == "string", said
    assert said["libraryFrame"]["transferred"] == [], said
    assert said["version"]["transferred"] == [], said


def test_worker_without_webgpu_says_it_cannot_develop(built, tmp_path):
    r = worker(tmp_path, [{"op": "gpuState"}])[0]["r"]
    assert r["canDevelop"] is False
    assert r["why"]


IS_SOFTWARE_ADAPTER_IN_NODE_JS = r"""
const fs = require("fs"), vm = require("vm"), path = require("path");
globalThis.self = globalThis;
vm.runInThisContext(fs.readFileSync(path.join(process.argv[1], "gpu.js"), "utf8"), { filename: "gpu.js" });
const [adapterName, isFallbackAdapter] = JSON.parse(process.argv[2]);
console.log(JSON.stringify(!!self.QxGpu.isSoftwareAdapter({ adapterName, isFallbackAdapter })));
"""


@pytest.mark.parametrize("name,fallback,software", [
    ("SwiftShader Device (Subzero)", False, True),
    ("llvmpipe (LLVM 19.1.7, 256 bits)", False, True),
    ("lavapipe", False, True),
    ("Intel(R) UHD Graphics 770", False, False),
    ("AMD Radeon RX 7900", False, False),
    ("Intel(R) UHD Graphics 770", True, True),
])
def test_software_adapters_are_not_a_gpu(name, fallback, software):
    r = subprocess.run([NODE, "-e", IS_SOFTWARE_ADAPTER_IN_NODE_JS,
                        str(WWW), json.dumps([name, fallback])],
                       capture_output=True, text=True)
    assert r.returncode == 0, r.stderr
    assert json.loads(r.stdout) is software


nogpu = run_fixture("nogpu", "nogpu")


@needs_chrome
def test_landing_without_webgpu_locks_skip_development_on(nogpu):
    out, _, _ = nogpu
    s = out["landingSkip"]
    assert s["pressed"] == "true" and s["disabled"] is True
    assert s["title"] == "Enable WebGPU to develop images"
    assert s["howHidden"] is False and s["howHref"].endswith("/docs/webgpu.md")
    assert s["stored"] == "0"


@needs_chrome
def test_review_without_webgpu_is_slim(nogpu):
    out, _, _ = nogpu
    assert out["slim"] is True
    hidden = {"pfilm", "keys", "fdust", "fnr"}
    assert {k for k, v in out["shown"].items() if not v} == hidden


@needs_chrome
def test_development_keys_do_nothing_when_slim(nogpu):
    out, _, _ = nogpu
    assert out["cKey"] and out["resetKey"]
    assert out["kAfterKey"] == out["kBeforeKey"]


@needs_chrome
def test_review_without_webgpu_reports_no_gpu_error(nogpu):
    out, _, _ = nogpu
    for said in (out["status"], out["dustSaid"]):
        assert "GPU" not in said and "error" not in said.lower()


@needs_chrome
def test_without_webgpu_only_the_dng_is_written(nogpu):
    out, _, _ = nogpu
    assert out["files"] == library_files_after_scan(
        out["folder"], first_preview([1]), jpeg=False,
        crops=focus_crop_files(out["scanEnd"]))


@needs_chrome
def test_a_developed_scan_opened_without_webgpu_writes_no_jpeg(nogpu):
    out, _, _ = nogpu
    assert out["jpegOnForcedScan"] is False


whiteclipped = run_fixture("whiteclipped", "whiteclipped")
WHITE_CLIPPED = ("White clipped, colours may be off. "
                 "Scan this frame again with Fast.")


@needs_chrome
def test_page_says_that_the_white_clipped_and_keeps_the_scan(whiteclipped):
    out = whiteclipped[0]["clipped"]
    [check] = out["checks"]
    assert check["calBytes"] > 0 and "line_period=" in check["head"]
    assert WHITE_CLIPPED in out["said"].split(" · ")
    assert out["isBad"] is True
    [said] = lines_of(out["log"], "scan.white_clipped")
    assert said["frames"] == [1] and said["said"] == WHITE_CLIPPED
    assert lines_of(out["log"], "file.closed", file="raw/1_01.dng")


@needs_chrome
def test_page_a_white_check_that_fails_or_is_late_stops_no_scan(whiteclipped):
    def dngs_written(at):
        return [line["file"] for line in lines_of(at["log"], "file.closed")
                if line["file"].endswith(".dng")]
    out = whiteclipped[0]
    refused, unanswered = out["refused"], out["unanswered"]
    assert refused["said"].count(WHITE_CLIPPED) == 1
    assert len(dngs_written(refused)) == 2
    assert [line for line in lines_of(refused["log"], "message")
            if "refused by the test" in line["text"]]
    assert WHITE_CLIPPED not in unanswered["said"]
    assert len(unanswered["checks"]) == len(dngs_written(unanswered)) == 3
    assert WHITE_CLIPPED in out["answeredLate"]["said"].split(" · ")


softgpu = run_fixture("softgpu", "softgpu")


@needs_chrome
@pytest.mark.skipif(os.environ.get("FT_TEST_GPU") == "1",
                    reason="the GPU tier's Chromium has the iGPU, not SwiftShader")
def test_landing_on_swiftshader_locks_skip_development_on(softgpu):
    out, _, _ = softgpu
    assert out["landingSkip"]["pressed"] == "true"
    assert out["landingSkip"]["disabled"] is True


@needs_chrome
def test_a_scan_started_without_webgpu_is_not_developed(nogpu):
    out, _, _ = nogpu
    assert out["scanFile"]["jpeg"] is False


scanlogwriter = run_fixture("scanlogwriter", "scanlogwriter")
scanlogtrouble = run_fixture("scanlogtrouble", "scanlogtrouble")


scanlogframes = run_fixture("scanlogframes", "scanlogframes")


def topics_of(lines):
    return [line["topic"] for line in lines]


def without_id_and_time(line):
    return {k: v for k, v in line.items() if k not in ("id", "t")}


@needs_chrome
def test_page_scan_log_writer_makes_the_reference_bytes(scanlogwriter):
    out, _, _ = scanlogwriter
    assert out["golden"] == SCAN_LOG_GOLDEN.hex()


@needs_chrome
def test_page_a_cause_that_is_not_earlier_is_never_written(scanlogwriter):
    out, _, _ = scanlogwriter
    assert out["causesNotEarlier"] == [
        ["first", None], ["itself", ["3.1"]], ["later", ["2.9"]],
        ["after", None]]


@needs_chrome
def test_page_scan_log_is_appended_and_its_causes_survive_reopening(
        scanlogwriter):
    out, _, _ = scanlogwriter
    lines = out["reopened"]["lines"]
    assert [(line["id"], line["topic"]) for line in lines] == [
        ("1.1", "a.first"), ("1.2", "a.second"),
        ("2.1", "a.second"), ("2.2", "a.third"), ("2.3", "a.fourth")]
    assert lines[3]["cause"] == ["1.1"] and lines[4]["cause"] == ["1.1"]
    assert out["reopened"]["isEarlyTheLatest"] is True
    assert out["reopened"]["none"] == [None, None]


@needs_chrome
def test_page_two_tabs_write_one_log(scanlogwriter):
    out, _, _ = scanlogwriter
    lines = out["tabs"]
    assert len(lines) == 100
    assert len({line["id"] for line in lines}) == 100
    for tab in (0, 1):
        own = [line for line in lines if line["tab"] == tab]
        assert [line["n"] for line in own] == list(range(50))
        assert [line.get("cause") for line in own] == [None] + [
            [line["id"]] for line in own[:-1]]


@needs_chrome
def test_page_scan_log_goes_on_after_failed_writes(scanlogwriter):
    out, _, _ = scanlogwriter
    *lines, failed = out["fails"]["lines"]
    assert [(line["topic"], line["n"]) for line in lines] == [
        (topic, n) for n in range(4) for topic in ("f.line", "f.next")]
    assert [line["cause"] for line in lines[1::2]] == [
        [line["id"]] for line in lines[::2]]
    assert without_id_and_time(failed) == {
        "topic": "log.write_failed", "times": 3, "why": "no room"}
    assert out["fails"]["sameText"] is True


@needs_chrome
def test_page_scan_log_never_holds_the_token(scanlogwriter):
    out, _, _ = scanlogwriter
    assert "s3cr3tt0ken" not in out["token"]["text"]
    assert without_id_and_time(out["token"]["lines"][0]) == {
        "topic": "t.line", "path": "/api/x?token=[token]&a=1",
        "said": "is [token]", "inside": {"deep": ["x [token]"]},
        "other": 'token=[token]" token=[token] end', "[token]": 1,
        "preview": 1}


@needs_chrome
def test_page_two_previews_of_a_folder_share_one_log(scanlogwriter):
    out, _, _ = scanlogwriter
    lines = out["previews"]["lines"]
    assert out["previews"]["names"] == ["preview1.json", "scan.log"]
    assert [(line["topic"], line.get("preview")) for line in lines] == [
        ("p.early", 1), ("p.starting", 2), ("p.one", None), ("p.two", 2),
        ("p.frames", None)]
    assert len({line["id"] for line in lines}) == 5
    assert lines[3]["cause"] == [lines[2]["id"], lines[1]["id"]]
    assert out["previews"]["latest"] is True


@needs_chrome
def test_page_a_removed_folder_is_not_made_again(scanlogwriter):
    out, _, _ = scanlogwriter
    assert "gone" not in out["gone"]["left"]
    assert "gone" not in out["gone"]["leftAfterDiscard"]
    assert "discarded" not in out["gone"]["leftAfterDiscard"]
    assert out["gone"]["latest"] is None


@needs_chrome
def test_page_scan_log_drops_a_cut_off_end(scanlogwriter):
    out, _, _ = scanlogwriter
    assert [(line["id"], line["topic"]) for line in out["cutOff"]["lines"]] == [
        ("1.1", "c.first"), ("2.1", "c.x")]
    assert out["cutOff"]["end"] == "whole"


@needs_chrome
def test_page_scan_log_knows_whether_a_failed_close_changed_the_file(
        scanlogtrouble):
    out, _, _ = scanlogtrouble
    lines = [line for line in out["closing"] if line["topic"] == "c.line"]
    assert [line["how"] for line in lines] == [
        "written", "unwritten", "written and unreadable",
        "unwritten and unreadable", ""]
    assert [line.get("cause") for line in lines] == [None] + [
        [line["id"]] for line in lines[:-1]]
    failed = [line for line in out["closing"]
              if line["topic"] == "log.write_failed"]
    assert sum(line["times"] for line in failed) == 3
    assert len(out["closing"]) == len(lines) + len(failed)


@needs_chrome
def test_page_scan_log_takes_any_value(scanlogtrouble):
    out, _, _ = scanlogtrouble
    first = out["values"]["first"]
    first["big"] = float(first["big"])
    assert {k: first[k] for k in (
        "nan", "infinite", "big", "edge", "minus", "small", "next", "below",
        "half", "call", "symbol", "bigint", "cycle", "bare", "holes",
        "error", "bytes", "lone", "longKey", "words", "text")} == {
        "nan": None, "infinite": None, "big": 2 ** 60, "edge": -2 ** 53,
        "minus": 0, "small": 127, "next": 128, "below": -1, "half": 0.5,
        "call": "() => 1", "symbol": "Symbol(s)", "bigint": "12",
        "cycle": {"name": "ring", "itself": "[object Object]"}, "bare": {},
        "holes": [None, None, 1], "error": "TypeError: why",
        "bytes": [1, 200], "lone": "\ufffd",
        "longKey": '{"%s":"v"}' % ("k" * 65), "words": "w" * 64,
        "text": "w" * 65}
    assert "left" not in first
    assert isinstance(first["thrown"], str)
    assert isinstance(first["revoked"], str)
    assert '{"i":1}' in json.dumps(first["nine"]).replace('\\"', '"')
    assert 65533 <= out["values"]["longBytes"] <= 65536
    long_name, nameless, *causes = out["values"]["rest"]
    assert long_name["topic"] == "v" * 64
    assert long_name["\u20ac" * 21] == 1
    assert nameless["topic"] == "null"
    assert [line.get("cause") for line in causes] == [None, None]
    assert out["values"]["words"] is True
    assert out["values"]["count"] == 5005


@needs_chrome
def test_page_frame_boxes_are_what_the_page_shows(scanlogframes):
    out, _, _ = scanlogframes
    assert out["boxes"] == {
        "all": {"2": [1.5, 2, 30, 40], "5": [50, 2, 30, 41]},
        "some": {"5": [50, 2, 30, 41]}, "none": {}}


@needs_chrome
def test_page_changed_boxes_holds_only_frames_that_differ(scanlogframes):
    out, _, _ = scanlogframes
    assert out["changed"] == {
        "differing": {
            "before": {"2": [20, 0, 10, 10], "3": [40, 0, 10, 10]},
            "after": {"2": [20, 0, 10, 11], "4": [60, 0, 10, 10]}},
        "same": {"before": {}, "after": {}}}


@needs_chrome
def test_page_knows_the_last_line_about_a_frames_box(scanlogframes):
    out, _, _ = scanlogframes
    assert out["latest"] == {"seen": [True] * 6, "unknown": None,
                             "elsewhere": None}


@needs_chrome
def test_page_knows_the_last_line_about_a_frames_box_after_a_reload(
        scanlogframes):
    out = scanlogframes[0]["reopened"]
    assert out["readBack"] == [None, None, "frame.detected", "frame.changed"]
    assert out["isNewerThanTheFile"] and out["isNewerOnceWritten"]
    topic_and_frame_by_id = {line["id"]: (line["topic"], line.get("frame"))
                             for line in out["lines"]}
    assert [topic_and_frame_by_id[i] for i in out["lines"][-1]["cause"]] == [
        ("frame.detected", 3), ("frame.changed", 4)]


@needs_chrome
def test_page_scan_log_leaves_a_refused_file_alone(scanlogtrouble):
    out, _, _ = scanlogtrouble
    refused = out["refused"]
    assert refused["names"] == ["scan.log", "scan_2.log", "scan_3.log"]
    assert refused["firstText"] == "not a log at all"
    assert refused["secondBytes"] == 10
    assert [without_id_and_time(line) for line in refused["lines"]] == [
        {"topic": "log.other_file", "file": "scan.log",
         "why": "not a scan log"},
        {"topic": "log.other_file", "file": "scan_2.log",
         "why": "malformed after 8 bytes"},
        {"topic": "r.line", "n": 1, "preview": 1},
        {"topic": "r.line", "n": 2, "preview": 1, "cause": ["1.3"]}]


@needs_chrome
def test_page_scan_log_writes_a_focus_map_once(scanlogwriter):
    out, _, _ = scanlogwriter
    lines = out["mapped"]
    same = "as in its cause"
    assert [line["map"] for line in lines] == [
        "map A", same, "unknown", same, "map B", same]
    first, other = lines[0]["id"], lines[4]["id"]
    assert [line["cause"] for line in lines] == [
        None, [first], None, [first], None, [other]]


@needs_chrome
def test_page_a_log_too_big_to_read_is_still_written_to(scanlogwriter):
    out, _, _ = scanlogwriter
    assert out["big"] == {"why": "this log holds too much to read",
                          "names": ["scan.log"], "lines": 25, "end": "whole"}


@needs_chrome
def test_page_lines_wait_for_a_hundred_scans_at_most(scanlogwriter):
    out, _, _ = scanlogwriter
    assert out["manyScans"] == {"count": 100, "last": "scan of long ago 149"}


@needs_chrome
def test_page_a_log_is_opened_with_the_lines_that_waited(scanlog):
    out, _, _ = scanlog
    assert out["flushed"] == {"works": 1, "fails": 1}


@needs_chrome
def test_page_the_writer_never_goes_back_to_a_lower_numbered_log(
        scanlogtrouble):
    out, _, _ = scanlogtrouble
    assert out["numbered"] == {
        "names": ["scan_10.log", "scan_11.log", "scan_2.log"],
        "second": [1, 2, 3], "eleventh": [4]}


@needs_chrome
def test_page_lines_of_a_scan_not_started_wait_in_memory(scanlogtrouble):
    out, _, _ = scanlogtrouble
    assert out["late"]["before"] == []
    *lines, dropped = out["late"]["lines"]
    assert [line["n"] for line in lines] == list(range(200, 1200))
    assert "cause" not in lines[0]
    assert lines[1]["cause"] == [lines[0]["id"]]
    assert without_id_and_time(dropped) == {
        "topic": "log.dropped", "lines": 200}


@needs_chrome
def test_page_another_library_never_gets_a_scans_lines(scanlogtrouble):
    out, _, _ = scanlogtrouble
    assert topics_of(out["twins"]["first"]) == ["w.first", "w.still first"]
    assert topics_of(out["twins"]["second"]) == ["w.second"]
    assert "cause" not in out["twins"]["second"][0]


@needs_chrome
def test_page_scan_log_never_asks_for_the_folder(scanlogtrouble):
    out, _, _ = scanlogtrouble
    assert out["denied"]["names"] == [] and out["denied"]["asked"] == 0
    assert topics_of(out["denied"]["lines"]) == ["d.line", "log.write_failed"]


@needs_chrome
def test_page_scan_log_is_written_where_there_are_no_locks(scanlogtrouble):
    out, _, _ = scanlogtrouble
    assert topics_of(out["nolocks"]["lines"]) == ["n.line"]
    assert out["nolocks"]["isBack"] is True


@needs_chrome
def test_page_a_folder_made_anew_gets_no_causes_of_the_old_one(scanlogtrouble):
    out, _, _ = scanlogtrouble
    assert [without_id_and_time(line) for line in out["replaced"]["lines"]] == [
        {"topic": "o.after", "preview": 1}]
    assert out["replaced"]["latest"] is None


@needs_chrome
def test_page_scan_log_says_how_many_lines_it_dropped(scanlogtrouble):
    out, _, _ = scanlogtrouble
    many = out["many"]
    assert many["count"] == 50002
    assert many["first"]["n"] == 11
    assert many["last"][0]["n"] == 50010
    assert "cause" not in many["last"][0]
    assert [without_id_and_time(line) for line in many["last"][1:]] == [
        {"topic": "log.write_failed", "times": 1, "why": "no writer"},
        {"topic": "log.dropped", "lines": 11}]


@needs_chrome
def test_page_a_discarded_log_is_written_no_more(scanlogtrouble):
    out, _, _ = scanlogtrouble
    assert out["deleting"]["over"] == ["written", "discarded"]
    assert out["deleting"]["sizes"] == [0]
    assert out["deleting"]["kept"] == 1


@needs_chrome
def test_page_scan_log_is_written_by_time_and_when_the_page_hides(
        scanlogtrouble):
    out, _, _ = scanlogtrouble
    assert out["timedMs"] >= 7500


@needs_chrome
def test_page_knows_who_acted(scanlogtrouble):
    out, _, _ = scanlogtrouble
    assert out["actors"] == ["button", "pagekey", "thrown", "button", None]


@needs_chrome
def test_page_two_tabs_keep_every_line_through_a_storm_of_failures(
        scanlogtrouble):
    out, _, _ = scanlogtrouble
    assert out["storm"]["names"] == ["preview1.json", "scan.log"]
    assert out["storm"]["end"] == "whole"
    lines = out["storm"]["lines"]
    assert len({line["id"] for line in lines}) == len(lines)
    said = [line for line in lines if line["topic"] == "s.line"]
    for tab in (0, 1):
        own = [line for line in said if line["tab"] == tab]
        assert [line["n"] for line in own] == list(range(150))
        assert [line["preview"] for line in own] == [1, 2] * 75
        assert [line.get("cause") for line in own] == [None] + [
            [line["id"]] for line in own[:-1]]
    assert {line["topic"] for line in lines} == {"s.line", "log.write_failed"}


scanlogdiscard = run_fixture("scanlogdiscard", "scanlogdiscard")
SCAN_LOG_DISCARD_WAITS_MOST_MS = 2000


@needs_chrome
def test_page_scan_log_discard_does_not_wait_for_another_tabs_lock(
        scanlogdiscard):
    out, _, _ = scanlogdiscard
    assert out["held"]["ms"] < SCAN_LOG_DISCARD_WAITS_MOST_MS
    assert out["held"]["names"] == []


@needs_chrome
@pytest.mark.parametrize("where", ["write", "closed"])
def test_page_scan_log_discard_gives_up_on_a_write_that_never_ends(
        scanlogdiscard, where):
    out, _, _ = scanlogdiscard
    stuck = out["stuck"][where]
    assert stuck["ms"] >= SCAN_LOG_DISCARD_WAITS_MOST_MS - 100
    assert stuck["whyNotRemoved"] == ""
    assert stuck["isBack"] is False
    assert stuck["names"] == []


@needs_chrome
def test_page_a_scan_log_written_after_the_discard_gave_up_is_removed(
        scanlogdiscard):
    out, _, _ = scanlogdiscard
    late = out["tooLate"]
    assert late["late"]["before"] == ["scan.log"]
    assert late["late"]["names"] == []


@needs_chrome
def test_page_a_late_write_only_removes_a_scan_log_it_made(scanlogdiscard):
    out, _, _ = scanlogdiscard
    late = out["tooLate"]
    assert late["newer"]["names"] == ["scan.log"]
    assert late["newer"]["topics"] == ["k.newer"]
    assert late["foreign"]["names"] == ["scan.log"]
    assert late["empty"]["names"] == ["scan.log"]


@needs_chrome
def test_page_scan_log_discard_while_a_close_succeeds(scanlogdiscard):
    out, _, _ = scanlogdiscard
    assert out["closing"] == {"topics": ["c.line"], "isSame": True}


@needs_chrome
def test_page_a_scan_log_started_right_after_its_discard_is_kept(
        scanlogdiscard):
    out, _, _ = scanlogdiscard
    assert out["again"] == [["a.new", n, n] for n in (1, 2, 3)]


@needs_chrome
def test_page_a_new_scan_gets_nothing_of_a_deleted_one_of_its_name(
        scanlogdiscard):
    out, _, _ = scanlogdiscard
    same_name = out["sameName"]
    assert same_name["kept"] == {
        "one": [False] * 7, "two": [False] * 7, "other": [True] * 7}
    assert same_name["known"] == [None, None]
    assert same_name["otherLines"] >= 3
    assert same_name["lines"] == [
        ["a.new", 1, 1], ["a.repeated", "new", 1], ["a.added", 2, 2]]


@needs_chrome
def test_page_scan_log_goes_on_after_a_failed_delete(scanlogdiscard):
    out, _, _ = scanlogdiscard
    assert out["stays"] == {
        "why": "NotAllowedError", "names": ["preview1.json", "scan.log"],
        "lines": [
            ["s.written", 1, 1], ["s.waiting", 2, 1], ["s.waiting", 3, 2],
            ["s.meanwhile", 4, 1], ["s.later", 5, 2]]}


@needs_chrome
def test_page_a_dropped_scan_log_never_comes_back_dead(scanlogdiscard):
    out, _, _ = scanlogdiscard
    assert out["dead"] == ["d.new"]


@needs_chrome
def test_page_scan_log_keeps_order_and_causes_through_a_restart(
        scanlogdiscard):
    out, _, _ = scanlogdiscard
    assert out["restart"]["isKnown"] is True
    lines = out["restart"]["lines"]
    assert topics_of(lines) == ["r.first", "r.one", "r.two"]
    assert [line.get("cause") for line in lines] == [
        None, [lines[0]["id"]], [lines[1]["id"]]]


@needs_chrome
def test_page_scan_log_keeps_order_when_a_preview_starts_during_a_write(
        scanlogdiscard):
    out, _, _ = scanlogdiscard
    lines = out["between"]["lines"]
    assert topics_of(lines) == ["b.one", "b.two", "b.three"]
    assert lines[2]["cause"] == [lines[1]["id"]]
    assert out["between"]["first"] == ["b.one"]


@needs_chrome
def test_page_scan_log_pauses_longer_while_writes_fail(scanlogdiscard):
    out, _, _ = scanlogdiscard
    assert out["paused"]["waits"] == [
        8000, 8000, 16000, 32000, 60000, 60000, 60000, 8000]
    assert out["paused"]["whileFailing"] == 0
    assert out["paused"]["topics"] == [
        "p.line", "log.write_failed", "p.line"]


@needs_chrome
def test_page_scan_log_limits_the_items_of_a_line(scanlogdiscard):
    out, _, _ = scanlogdiscard
    lists, typed, one_object, nested, shared, fields = out["sizes"]
    assert lists["numbers"] == list(range(1000)) + ["\u2026 500 more"]
    assert typed["long"] == "Float32Array(1001)"
    assert typed["short"] == [0] * 1000
    assert len(one_object["o"]) == 1001
    assert one_object["o"]["\u2026"] == "\u2026 500 more"
    assert nested["a"] == list(range(990))
    assert nested["b"] == {"c": [1, 2, 3],
                           "d": [0, 1, 2, 3, 4, "\u2026 15 more"],
                           "\u2026": "\u2026 1 more"}
    assert nested["frame"] == 4
    assert len(json.dumps(shared)) < 60000
    assert fields["f999"] == 999 and "f1000" not in fields
    assert fields["\u2026"] == "\u2026 500 more"


@needs_chrome
def test_page_scan_log_without_a_token_leaves_text_alone(scanlogdiscard):
    out, _, _ = scanlogdiscard
    assert without_id_and_time(out["notoken"][0]) == {
        "topic": "n.line", "said": "abc", "path": "?token=[token]&a",
        "preview": 1}
def log_varint(n):
    out = bytearray()
    while True:
        low = n & 127
        n >>= 7
        out.append(low | 128 if n else low)
        if not n:
            return bytes(out)


def log_record(opcode, payload):
    return log_varint(opcode) + log_varint(len(payload)) + payload


def log_value(v):
    if v is None:
        return b"\x00"
    if 0 <= v <= 127 if isinstance(v, int) else False:
        return bytes([128 + v])
    if isinstance(v, int):
        return b"\x03" + log_varint(2 * v if v >= 0 else -2 * v - 1)
    text = v.encode()
    return b"\x06" + log_varint(len(text)) + text


def log_file(blocks):
    out = bytearray(b"vdlog\x00\x01\n")
    for number, (start, lines) in enumerate(blocks, 1):
        out += log_record(2, log_varint(number) + log_varint(start))
        words, kinds = {}, {}

        def word(text):
            if text not in words:
                words[text] = len(words)
                out.extend(log_record(1, text.encode()))
            return words[text]
        for topic, fields, causes, ms in lines:
            key = (topic, tuple(fields))
            if key not in kinds:
                numbers = [word(topic)] + [word(f) for f in fields]
                kinds[key] = len(kinds)
                out.extend(log_record(3, log_varint(numbers[0]) + log_varint(
                    len(fields)) + b"".join(log_varint(n) for n in numbers[1:])))
            body = log_varint(2 * ms) + log_varint(len(causes))
            body += b"".join(b"".join(log_varint(n) for n in c)
                             for c in causes)
            body += b"".join(log_value(v) for v in fields.values())
            out.extend(log_record(16 + kinds[key], body))
    return bytes(out)


STRANGER_WORD = "<img src=x onerror=window.__ran=1>"
STRANGER_LOG = log_file([
    (1798103137000, [
        (STRANGER_WORD, {STRANGER_WORD: STRANGER_WORD, "frame": 1},
         [(5, 2)], 100),
        ("loop.two", {"frame": 1}, [(2,)], 100),
        ("loop.three", {"frame": 1}, [(19, 99), (2,)], 100)]),
    (1798103138000, [
        ("loop.four", {"frame": 2}, [(3, 2)], 100),
        ("loop.five", {"frame": 2}, [(3, 1), (2,)], 100)])])
LONG_LOG = log_file([(1798103137000, [
    ("scan.tick", {"n": 1}, [], 1)] + [
    ("scan.tick", {"n": n}, [(2,)], 1) for n in range(2, 50001)])])


def scan_log_library(tmp):
    lib = tmp / "lib"
    scan = json.dumps({"schema": 3, "created": "2026-11-26T10:00:00",
                       "versions": {"libft": "0.9.0", "sancho": "0.9.0"},
                       "holder": {"choice": "auto", "type": "24x217",
                                  "code": "770C", "note": ""},
                       "ppi": 750, "jpeg": True, "stock": "generic-neg",
                       "look": "", "proxy": "raw/strip.dng", "detected": "",
                       "job": "", "focus": None, "frames": []})
    logs = {"001": {"scan.log": SCAN_LOG_GOLDEN},
            "002": {},
            "003": {"scan.log": SCAN_LOG_GOLDEN, "scan_2.log": STRANGER_LOG},
            "004": {"scan.log": LONG_LOG},
            "005": {"scan.log": b"not a log at all"},
            "006": {"scan.log": log_file([(1798103137000, [
                ("scan.note", {"text": "x" * 1000000}, [], 1)])])}}
    (lib / "scans").mkdir(parents=True)
    (lib / "library.json").write_bytes(
        b'{"format": "flextight-library", "schema": 1}\n')
    for n, files in logs.items():
        folder = lib / "scans" / ("2026-12-25_" + n)
        folder.mkdir()
        (folder / "scan.json").write_text(scan)
        for name, data in files.items():
            (folder / name).write_bytes(data)
    return lib


scanlog = run_fixture("scanlog", "scanlog", make_library_in=scan_log_library)


@needs_chrome
def test_page_library_opens_a_scan_log(scanlog):
    out = scanlog[0]["golden"]
    assert out["title"] == "2026-12-25_001"
    assert [r["topic"] for r in out["rows"]] == [
        "focus.crop", "focus.chosen", "frame.decided"]
    assert out["rows"][0]["time"] == out["localTime"]
    assert out["rows"][0]["what"] == \
        "frame 2  offset -259  sharpness 0.162416"
    assert out["frames"] == ["", "2"]
    assert out["topics"] == ["", "focus.chosen", "focus.crop",
                             "frame.decided"]
    assert out["frame2"] == 3
    assert out["pickedAway"]["rows"] == 1
    assert out["pickedAway"]["hidden"] is False
    for word in ("focus.crop", "offset -259", "sharpness 0.162416",
                 out["localTime"]):
        assert word in out["pickedAway"]["text"]
    assert "focus.chosen" in out["byKey"]
    assert out["bySpace"] != out["byKey"]
    assert out["listTab"] is True
    assert out["released"] is True
    assert out["chosen"] == 1
    assert out["led"] == ["1.1", "1.2"]
    assert out["followed"] == []
    assert out["firstLed"] == []
    assert out["firstFollowed"] == ["1.2", "2.1"]
    assert out["closed"] is True


@needs_chrome
def test_page_library_exports_a_scan_log_as_json(scanlog):
    out = scanlog[0]["exported"]
    assert out["name"] == "2026-12-25_001.log.json"
    assert json.loads(out["text"]) == [
        json.loads(x) for x in SCAN_LOG_GOLDEN_JSON_LINES.splitlines()]
    assert out["text"].count("\n") >= 4
    assert out["laterName"] == "2026-12-25_003.log.json"
    assert json.loads(out["laterText"])[0]["topic"] == STRANGER_WORD
    assert len(json.loads(out["laterText"])) == 5


@needs_chrome
def test_page_a_log_from_a_stranger_runs_nothing(scanlog):
    out = scanlog[0]["stranger"]
    assert out["ran"] is None
    assert out["images"] == 0
    assert out["title"] == "2026-12-25_003"
    assert STRANGER_WORD in out["rows"][0]["topic"]
    assert STRANGER_WORD + " " + STRANGER_WORD in out["rows"][0]["what"]
    assert out["topics"][1:] == sorted(out["topics"][1:])
    assert out["led"] == ["1.2", "2.1", "2.2"]
    assert out["followed"] == ["1.2", "1.3", "2.1", "2.2"]
    assert out["ledOfThird"] == ["1.1", "1.2", "2.1", "2.2"]
    assert out["msSpent"] < 5000
    assert (out["frame1"], out["frame2"]) == (3, 2)
    assert out["ranAfter"] is None and out["imagesAfter"] == 0
    assert STRANGER_WORD in out["listsText"]
    assert out["listsText"].count(STRANGER_WORD) == 1


@needs_chrome
def test_page_a_scan_without_a_log_has_grey_buttons(scanlog):
    out = scanlog[0]["buttons"]
    assert out["2026-12-25_002"] == [
        {"text": "Open log", "disabled": True, "title": None},
        {"text": "Export log", "disabled": True, "title": None}]
    assert out["2026-12-25_001"] == [
        {"text": "Open log", "disabled": False, "title": None},
        {"text": "Export log", "disabled": False, "title": None}]
    assert out["fileButton"] == "Open a log file"
    assert ".log" not in out["notes"]
    assert out["besideAgain"] is True
    assert out["logFiles"] == {
        "2026-12-25_001": "scan.log", "2026-12-25_002": "",
        "2026-12-25_003": "scan_2.log", "2026-12-25_004": "scan.log",
        "2026-12-25_005": "scan.log", "2026-12-25_006": "scan.log"}


@needs_chrome
def test_page_a_long_log_shows_500_lines_at_a_time(scanlog):
    out = scanlog[0]["long"]
    assert out["first"] == 500
    assert out["more"] == 1000
    assert out["count"].startswith("1000 of 50000")
    assert out["ledCount"] == 49998
    assert out["ledShown"] == 500
    assert out["scrolled"] is True and out["scrollAfter"] == 0
    assert out["ledLast"] == "1.500"
    assert out["msSpent"] < 5000


@needs_chrome
def test_page_a_log_the_engine_refuses_says_so_in_the_library(scanlog):
    out = scanlog[0]["refused"]
    assert out["say"] == "2026-12-25_005: not a scan log"
    assert out["err"] is True
    assert out["dialogOpen"] is False
    assert out["picked"] == "sent.log: not a scan log"
    assert out["fileTitle"] == "sent.log"
    assert out["fileRows"] == 3


@needs_chrome
def test_page_a_log_says_when_its_end_is_missing(scanlog):
    ends = scanlog[0]["ends"]
    lines = [json.loads(x) for x in SCAN_LOG_GOLDEN_JSON_LINES.splitlines()]
    assert {name: seen["count"] for name, seen in ends.items()} == {
        "whole": "3 lines",
        "cut": "2 lines \u00b7 the end of the file is cut off",
        "damaged": "3 lines \u00b7 the rest of the file is damaged and "
                   "cannot be read"}
    assert {name: seen["rows"] for name, seen in ends.items()} == {
        "whole": 3, "cut": 2, "damaged": 3}
    assert {name: json.loads(seen["exported"])
            for name, seen in ends.items()} == {
        "whole": lines, "cut": lines[:2] + [{"end": "cut_off"}],
        "damaged": lines + [{"end": "malformed"}]}


@needs_chrome
def test_page_a_log_file_named_with_html_runs_nothing(scanlog):
    out = scanlog[0]["refused"]
    name = "<img src=x onerror=window.__ran=1>.log"
    assert out["htmlRefused"]["say"] == name + ": not a scan log"
    assert out["htmlRefused"]["ran"] is None
    assert out["htmlRefused"]["images"] == 0
    assert out["htmlAccepted"] == {"title": name, "ran": None, "images": 0}


@needs_chrome
def test_page_a_long_field_is_cut_in_the_table_not_in_the_picked_line(
        scanlog):
    out = scanlog[0]["capped"]
    assert out["cell"] == 2001
    assert out["end"] == "\u2026"
    assert out["full"] > 1000000
    assert out["box"] <= 0.3 * out["window"]
    assert out["listsShown"] is True
    assert out["boxTab"] == 0


@needs_chrome
def test_page_the_newest_log_asked_for_is_the_one_shown(scanlog):
    out = scanlog[0]["newest"]
    assert out["title"] == "2026-12-25_001" and out["rows"] == 3
    assert out["leftOpen"] is False


@needs_chrome
def test_page_a_log_removed_after_the_listing_says_so(scanlog):
    out = scanlog[0]["removed"]
    assert out["say"] == \
        "2026-12-25_001: scan.log is not in the scan's folder"
    assert out["open"] is False
    assert out["errAfter"] is False
    assert "not in the scan" not in out["sayAfter"]


@needs_chrome
def test_page_a_log_error_during_a_redraw_outlives_it(scanlog):
    redrawn = scanlog[0]["removed"]["redrawn"]
    assert redrawn["afterIt"] == [
        "2026-12-25_001: scan.log is not in the scan's folder", True]
    said, is_error = redrawn["afterTheNext"]
    assert said == "" and is_error is False


scanlogstart = run_fixture("scanlogstart", "scanlogstart", gate="preview")


def of_topic(lines, topic):
    return [without_id_and_time(line) for line in lines
            if line["topic"] == topic]


def block_of(line):
    return int(line["id"].split(".")[0])


@needs_chrome
def test_page_scan_log_starts_with_scan(scanlogstart):
    out, _, _ = scanlogstart
    assert out["isPreviewRunning"]
    page, scan = out["started"][:2]
    assert (page["topic"], scan["topic"]) == ("start.page", "start.scan")
    assert [page["id"], scan["id"]] == ["1.1", "1.2"]
    assert topics_of(out["started"]).count("start.page") == 1
    assert page["page"] == out["version"]
    assert page["scan_server"] not in ("", "unknown")
    assert "Chrome" in page["browser"]
    assert page["gpu"] and page["can_develop"] is True
    assert page["can_develop_why"] == "" and page["in_control"] is True
    assert set(page) >= {"scanner_id", "system", "memory_gb", "time_zone"}
    assert scan["scan"] == out["folder"] and scan["preview"] == 1
    assert (scan["library"], scan["holder"], scan["film"]) == \
        ("lib", "24x217", out["film"])
    assert scan["ppi"] == 525 and scan["jpeg"] is True
    assert scan["probe_focus"] is True and scan["skip_development"] is False
    assert scan["focus_map"] == out["map"]
    assert scan["paper"] == "" and isinstance(scan["microcode"], dict)


@needs_chrome
def test_page_a_refused_scan_leaves_no_log(scanlogstart):
    out, _, _ = scanlogstart
    assert "another device controls the scanner" in out["watching"]["said"]
    assert out["watching"]["folders"] == []


@needs_chrome
def test_page_a_scan_whose_preview_is_refused_leaves_no_folder(scanlogstart):
    out, _, _ = scanlogstart
    assert out["refused"] == {"said": "refused by the test", "folders": []}


@needs_chrome
def test_page_errors_reach_the_scan_log(scanlogstart):
    out, _, _ = scanlogstart
    errors = of_topic(out["errors"], "page.error")
    assert [(e["where"], e["text"]) for e in errors] == [
        ("error", "Error: boom"), ("unhandledrejection", "Error: lost"),
        ("engine worker", "worker broke")]
    assert "boom" in errors[0]["stack"] and "lost" in errors[1]["stack"]
    assert errors[2]["stack"] == "ftweb.js:3:4"
    assert of_topic(out["errors"], "request.failed") == [
        {"topic": "request.failed", "method": "GET", "path": "/api/ledger",
         "status": 500, "why": "no ledger", "preview": 1},
        {"topic": "request.failed", "method": "PUT", "path": "/api/gone",
         "status": 0, "why": "Failed to fetch", "preview": 1}]
    assert out["shownAfter"] == out["shownBefore"]


@needs_chrome
def test_page_a_repeating_error_is_counted_once_a_second(scanlogstart):
    out, _, _ = scanlogstart
    first, *counts = [e for e in of_topic(out["repeated"], "page.error")
                      if e["text"] == "Error: again and again"]
    assert "times" not in first
    assert 1 <= len(counts) <= 5
    assert 1 + sum(e["times"] for e in counts) >= 500
    assert sum(e["times"] for e in counts) % 50 == 49


@needs_chrome
def test_page_a_slow_engine_call_is_logged(scanlogstart):
    out, _, _ = scanlogstart
    first, second = [e for e in of_topic(out["repeated"], "engine.slow")
                     if e["op"] == "version"]
    assert first["ms"] >= 700 and second["ms"] >= 700
    assert second["waiting"] >= 1 and second["times"] == 1


@needs_chrome
def test_page_what_it_says_reaches_the_scan_log(scanlogstart):
    out, _, _ = scanlogstart
    said = of_topic(out["repeated"], "message")
    ours = [m for m in said if m["source"] == "test" or
            m["text"].endswith(" said") or "sentence" in m["text"] or
            "said on" in m["text"] or "raw reason" in m["text"]]
    assert [(m["source"], m["text"], m.get("error")) for m in ours] == [
        ("page", "said on the page", None), ("focus map", "focus said", None),
        ("writer", "writer said", None), ("test", "one\ntwo", None),
        ("engine", "someOp: raw reason", None),
        ("page", "plain sentence", "raw reason")]
    texts = [m["text"] for m in said]
    assert not [t for t in texts if t.strip() == "" or t.endswith("%")]
    assert not [t for t in texts if "the log's own question" in t]


@needs_chrome
def test_page_a_changed_setting_repeats_the_scans_start_line(scanlogstart):
    out, _, _ = scanlogstart
    assert len(out["settingsSame"]) == 1
    first, changed = out["settingsChanged"]
    assert first["film"] == out["film"]
    assert changed["film"] == out["otherFilm"]


@needs_chrome
def test_page_a_refused_add_scan_is_logged_in_the_folders_log(scanlogstart):
    out, _, _ = scanlogstart
    lines = out["addRefused"]["lines"]
    assert of_topic(lines, "scan.start_failed") == [
        {"topic": "scan.start_failed", "why": "refused by the test",
         "preview": 2}]
    assert "preview2.json" not in out["addRefused"]["names"]
    refused = of_topic(lines, "request.failed")[-1]
    assert (refused["path"], refused["preview"]) == ("/api/tasks", 2)


@needs_chrome
@pytest.mark.parametrize("left, preview, record", [
    ("addLeft", 2, "preview2.json"), ("newLeft", 1, "preview1.json")])
def test_page_a_refused_scan_left_in_the_library_says_so_in_its_log(
        scanlogstart, left, preview, record):
    out, _, _ = scanlogstart
    lines = out[left]
    assert of_topic(lines, "scan.start_failed")[-1] == {
        "topic": "scan.start_failed", "why": "refused by the test",
        "preview": preview}
    assert of_topic(lines, "scan.not_deleted") == [
        {"topic": "scan.not_deleted", "file": record, "preview": preview,
         "why": "NoModificationAllowedError: the disk says no"}]


@needs_chrome
def test_page_reopening_a_scan_starts_its_log_again(scanlogstart):
    out, _, _ = scanlogstart
    again = [line["topic"] for line in out["reopened"]
             if block_of(line) == 2 and line["topic"].startswith("start.")]
    assert again == ["start.page", "start.scan"]


def box_of(frame):
    return [frame[side] for side in "xywh"]


@needs_chrome
def test_page_scan_log_says_where_each_frame_was_detected(scanlogstart):
    previewed = scanlogstart[0]["previewed"]
    detected = of_topic(previewed["lines"], "frame.detected")
    assert len(detected) == 6
    assert [{k: v for k, v in line.items() if k not in ("grid", "cause")}
            for line in detected] == [
        {"topic": "frame.detected", "frame": f["n"], "box": box_of(f),
         "type": f["type"]} for f in previewed["frames"]]
    assert {type(line["grid"]) for line in detected} == {bool}


@needs_chrome
def test_page_a_detected_box_is_logged_before_the_kept_one_replaces_it(
        scanlogstart):
    out = scanlogstart[0]
    first = of_topic(out["previewed"]["lines"], "frame.detected")
    again = out["previewedAgain"]
    detected = of_topic(again["lines"], "frame.detected")
    assert [{**line, "cause": None} for line in detected[-6:]] == [
        {**line, "cause": None} for line in first]
    assert len(detected) == 12
    dragged_width = box_of(again["dragged"])[2]
    assert dragged_width < first[1]["box"][2] - 1
    assert abs(box_of(again["kept"])[2] - dragged_width) < 1


def said_by(lines, source):
    return [(m["scanId"], m["text"], m.get("error")) for m in lines
            if m["topic"] == "message" and m["source"] == source]


@needs_chrome
def test_page_two_overlapping_failures_keep_their_own_errors(scanlogstart):
    out, _, _ = scanlogstart
    words = [m for m in said_by(out["overlapping"], "writer")
             if "dropped" not in m[1]]
    assert sorted(words) == [
        ("elsewhere", "frame 1: saving failed: scan it again", "bad row A"),
        ("elsewhere", "frame 2: saving failed: scan it again", "disk B"),
        ("elsewhere", "frame 3: the disk holding the library folder is full"
         ": nothing kept", "no room left")]


@needs_chrome
def test_page_an_error_is_told_once_and_only_with_its_own_sentence(
        scanlogstart):
    out, _, _ = scanlogstart
    assert [m[1:] for m in said_by(out["stalePairing"], "page")] == [
        ("it could not run on this frame", None), ("it could not run", None),
        ("a plain sentence", "said once")]


@needs_chrome
def test_page_requests_made_without_api_are_logged_when_they_fail(
        scanlogstart):
    out, _, _ = scanlogstart
    failed = [(r["method"], r["path"], r["status"], r["why"])
              for r in out["fetchedDirectly"]
              if r["topic"] == "request.failed"]
    assert failed == [("GET", "/api/focusmap", 500, "500 Broken"),
                      ("DELETE", "/api/tasks/77", 500, "held"),
                      ("GET", "/api/focusmap", 0, "Failed to fetch")]


@needs_chrome
def test_page_a_request_never_answered_costs_only_its_own_value(scanlogstart):
    hanging = scanlogstart[0]["hanging"]
    known = {"holder": "24x217", "film": scanlogstart[0]["otherFilm"],
             "ppi": 525, "jpeg": True, "library": "lib"}
    for scan in (hanging["atOnce"], hanging["later"]):
        assert {name: scan[name] for name in known} == known
        assert scan["paper"] != "unknown"
        assert scan["focus_map"] == "unknown"
    assert hanging["isStarted"] and hanging["isChangeSaid"]
    assert hanging["later"]["scan"] == scanlogstart[0]["folder"]
    assert hanging["changed"]["paper"] == "another paper"


@needs_chrome
def test_page_a_failing_status_leaves_its_values_unknown(scanlogstart):
    out, _, _ = scanlogstart
    page = out["hanging"]["page"]
    assert (page["scan_server"], page["scanner_id"]) == ("unknown", "unknown")
    assert page["page"] == out["version"] and page["can_develop"] is True


@needs_chrome
def test_page_values_that_come_after_the_line_give_a_second_line(
        scanlogstart):
    out, _, _ = scanlogstart
    first, second = of_topic(out["late"], "start.scan")
    assert (first["focus_map"], second["focus_map"]) == \
        ("unknown", "a late map")
    assert first["holder"] == second["holder"] == "24x217"


@needs_chrome
def test_page_a_line_goes_to_the_scan_it_is_about(scanlogstart):
    out, _, _ = scanlogstart
    older = out["older"]
    assert [m[:2] for m in said_by(out["review"], "page")] == [
        (older, "in the review")]
    assert out["home"] == []
    engine = [(m[0], m[1] if m[1].startswith("someOp") else
               m[1].split(" ")[0] + " ")
              for m in said_by(out["homeAtWork"], "engine")]
    assert sorted(engine) == sorted([
        (older, "someOp: saving at home"),
        (older, "someOp: saving beside the editor"),
        ("edited", "lookRows: "), ("developed", "window: "),
        (older, "window: ")])
    assert [m[:2] for m in said_by(out["homeAtWork"], "page")] == [
        (older, "frames 1, 2 \u00b7 calibrating"),
        ("starting", "on its way"), ("starting", "its review opens")]
    assert [m[:2] for m in said_by(out["homeAtWork"], "editor")] == [
        ("edited", "the editor's own words")]
    assert sorted(m["scanId"] for m in out["homeAtWork"]
                  if m["topic"] == "request.failed") == sorted(
        ["edited", older])


@needs_chrome
def test_page_a_refused_scan_is_not_told_in_an_older_scans_log(scanlogstart):
    out, _, _ = scanlogstart
    refused = out["refusedBesideOlder"]
    assert refused["said"] == "refused by the test"
    assert refused["folders"] == [out["folder"]]
    assert [g for g in refused["given"] if g["topic"] == "request.failed"]
    assert out["older"] not in {g["scanId"] for g in refused["given"]}
    assert said_by(refused["given"], "page") == []


@needs_chrome
def test_page_a_failed_save_of_the_scan_left_is_told_in_its_own_log(
        scanlogstart):
    out, _, _ = scanlogstart
    older, leaving = out["older"], out["leaving"]
    assert leaving["open"] == older
    not_kept = "the change to this scan could not be saved: reload the page"
    given = leaving["given"]
    assert [m for m in said_by(given, "page") if "refused" in str(m)] == [
        (older, not_kept, "the step was refused"),
        (older, "the write was refused", None)]
    assert ("scanChange: the step was refused", older) in [
        (m[1], m[0]) for m in said_by(given, "engine")]
    assert [g["scanId"] for g in given if g["topic"] == "request.failed"
            and g["path"] == "/api/none"] == [older]


def held_lines(log):
    return [line["text"] for line in log["lines"]]


@needs_chrome
def test_page_a_line_during_add_scan_goes_to_the_new_preview(scanlogstart):
    out, _, _ = scanlogstart
    assert [(m["scanId"], m["topic"], m["text"])
            for m in out["scannerLines"]] == [
        ("being.added", "message", "while Add scan opens it"),
        (out["next"], "scanner.line", "of no task")]


@needs_chrome
def test_page_a_scanner_line_waits_until_its_task_is_listed(scanlogstart):
    held = scanlogstart[0]["held"]
    assert held["beforeAnyQueue"] is None
    assert held["afterAQueueWithoutIt"] is None
    listed = held["listed"]
    assert held_lines(listed) == [
        "held first", "held second", "after it is listed"]
    assert {line["task"] for line in listed["lines"]} == {4322}
    for line in listed["lines"][:2]:
        assert held["arrivedAfter"] <= line["t"] <= held["arrivedBefore"]
    assert listed["lines"][2]["t"] >= held["arrivedBefore"] + 50
    assert listed["dropped"] == 0


@needs_chrome
def test_page_scanner_lines_over_the_limit_are_counted(scanlogstart):
    held = scanlogstart[0]["held"]
    flooded, first = held["flooded"], held["beforeTheFlood"]
    assert held_lines(flooded) == [f"line {n}" for n in range(999)]
    assert flooded["dropped"] == 6
    assert held_lines(first) == ["another task's settings"]
    assert first["dropped"] == 0


@needs_chrome
def test_page_scanner_lines_after_a_network_drop_reach_the_log(scanlogstart):
    held = scanlogstart[0]["held"]
    known = ["after one drop"]
    assert held["afterOneDrop"] == known
    known += ["between two drops", "after two drops"]
    assert held["afterTwoDrops"] == held["whileRefused"] == known
    assert held["afterTheNextQueue"] == [*known, "while the list is refused"]


@needs_chrome
def test_page_a_held_line_never_goes_to_a_later_boots_task(scanlogstart):
    held = scanlogstart[0]["held"]
    assert held_lines(held["running"]) == ["of its own task"]
    assert [held_lines(log) for log in held["later"]] == [
        ["of the later boot"], ["of the later boot"]]


@needs_chrome
def test_page_lines_held_as_control_is_lost_are_counted(scanlogstart):
    held = scanlogstart[0]["held"]
    assert held["whileWatching"] is None
    assert held["takenBack"] == {"dropped": 1, "lines": []}


@needs_chrome
def test_page_the_scanners_first_lines_of_a_scan_are_in_its_log(
        scanlogstart):
    out, _, _ = scanlogstart
    lines = [m["text"] for m in of_topic(out["errors"], "scanner.line")
             if m["task"] == 1]
    settings = [text for text in lines if "CCD/lens" in text]
    assert len(settings) == 1 and "lamp" in settings[0]


@needs_chrome
def test_page_a_watching_page_writes_no_log(two):
    out, _, _ = two
    before = out["logWhileWatching"]
    assert {block_of(line) for line in before} == {1}
    after = out["logAfterTakingOver"]
    assert "while watching" not in json.dumps(after)
    bs = [line for line in after if block_of(line) == 2]
    page = of_topic(bs, "start.page")
    assert len(page) == 1 and page[0]["in_control"] is True


@needs_chrome
def test_page_the_editor_starts_the_log_of_the_scan_it_opens(libviewer):
    editor = libviewer[0]["editor"]
    topics = topics_of(editor["log"])
    assert topics.count("start.page") == topics.count("start.scan") == 1
    scan = editor["log"][topics.index("start.scan")]
    opened = [line.get("text") for line in editor["log"]].index(
        "open 2026-11-26_001 frame 2")
    assert topics.index("start.page") < topics.index("start.scan") < opened
    assert scan["scan"] == "2026-11-26_001" and scan["preview"] == 1
    assert scan["film"] != "unknown" and scan["ppi"] != "unknown"
    said = [(m["source"], m["text"]) for m in of_topic(editor["log"],
                                                       "message")]
    assert ("library", "developed") in said
    assert "scan.log" not in editor["otherNames"]


scanlogscan = run_fixture("scanlogscan", "scanlogscan")


def lines_of(lines, topic, **fields):
    return [line for line in lines if line["topic"] == topic and
            all(line.get(k) == v for k, v in fields.items())]


def about_frame(line, n):
    return n in (line.get("frames") or [line.get("frame")])


def scan_tasks_of(lines):
    return {line["task"]: line["frames"] for line in lines
            if line["topic"] == "scan.queued"}


def lines_behind(lines, line):
    by_id = {one["id"]: one for one in lines}
    found, left = [], list(line.get("cause", []))
    while left:
        cause = by_id[left.pop()]
        found.append(cause)
        left += cause.get("cause", [])
    return found


@needs_chrome
def test_page_scan_log_says_what_happened_to_each_frame(scanlogscan):
    out = scanlogscan[0]["scanned"]
    lines = out["lines"]
    raw_by_frame = {f["n"]: f["raw"] for f in out["scan"]["frames"]}
    for n in (1, 2):
        def at(topic, **fields):
            return next(i for i, line in enumerate(lines)
                        if about_frame(line, n) and
                        line in lines_of(lines, topic, **fields))
        assert at("frame.detected") < at("frame.decided") < \
            at("scan.queued") < \
            at("task.state", to="running") < at("file.opened") < \
            at("file.closed")
        done = lines[at("task.state", to="done")]
        assert at("task.state", to="running") < lines.index(done)
        assert done["kind"] == "scan" and done["frames"] == [n]
        dng = lines[at("file.closed")]
        raw = raw_by_frame[n]
        assert {k: dng[k] for k in (
            "file", "bytes", "columns", "rows", "sha256")} == \
            {k: raw[k] for k in ("file", "bytes", "columns", "rows",
                                 "sha256")}
        jpeg = lines_of(lines, "file.closed", file="out/1_%02d.jpg" % n)
        assert len(jpeg) == 1 and jpeg[0]["bytes"] > 0


@needs_chrome
def test_page_causes_lead_from_the_finished_frame_to_its_detection(
        scanlogscan):
    lines = scanlogscan[0]["fed"]
    place = {line["id"]: i for i, line in enumerate(lines)}
    for i, line in enumerate(lines):
        assert all(place[cause] < i for cause in line.get("cause", [])), line
    dng = lines_of(lines, "file.closed", file="raw/1_01.dng")[0]
    behind = lines_behind(lines, dng)
    assert {line["topic"] for line in behind if about_frame(line, 1)} >= {
        "task.state", "scan.queued", "scan.planned", "frame.decided",
        "frame.detected"}
    detected = lines_of(behind, "frame.detected", frame=1)[0]
    previewing = lines_behind(lines, detected)
    assert previewing[0]["topic"] == "task.state"
    assert (previewing[0]["kind"], previewing[0]["to"]) == \
        ("preview", "running")


def box_before_and_after(line, n):
    topic, before = line["topic"], line.get("before", {})
    if line.get("changed") is False or topic == "frames.matched":
        return None
    if topic == "frame.detected" and line["frame"] == n:
        return None, line["box"]
    if topic in ("frame.moved", "frame.changed", "frame.added") and \
            line["frame"] == n:
        return line.get("from"), line.get("kept", line["to"])
    if str(n) in before or str(n) in line.get("after", {}):
        return before.get(str(n)), line["after"].get(str(n))
    return None


def boxes_in_job(tmp_path, job):
    frames = worker(tmp_path, [
        {"op": "job", "a": [job]},
        {"op": "jobJson", "a": ["px=666\nx=2\nbin=12\n"]}])[1]["r"]["frames"]
    return {f["n"]: [f[side] for side in "xywh"] for f in frames}


def direct_cause(lines, line, topic):
    one, = [cause for cause in lines if cause["topic"] == topic and
            cause["id"] in line.get("cause", [])]
    return one


def changes_of_each_box(tmp_path, log, record):
    boxes = boxes_in_job(tmp_path, record["job"])
    changes = {}
    for n in boxes:
        box, topics = None, []
        for line in log:
            change = box_before_and_after(line, n)
            if change is None:
                continue
            before, after = change
            if before is None:
                assert line["topic"] in ("frame.detected", "frame.added"), line
            else:
                assert before == pytest.approx(box, abs=0.11), line
            box = after
            topics.append(line["topic"])
        changes[n] = topics
        assert box == pytest.approx(boxes[n], abs=0.11), n
    return changes


@needs_chrome
def test_page_from_the_log_alone_a_repeated_preview_can_be_explained(
        scanlogagain, tmp_path):
    whole = scanlogagain[0]["whole"]
    log, record = json.loads(whole["exported"]), whole["record"]
    matched, = lines_of(log, "frames.matched")
    assert matched["result"]["text"] == record["detected"]
    detected_boxes = boxes_in_job(tmp_path, record["detected"])
    assert sorted(detected_boxes) == [1, 2, 3, 4, 5, 6]
    for n, detected_box in detected_boxes.items():
        detected = lines_of(log, "frame.detected", frame=n)[-1]
        assert detected["box"] == pytest.approx(
            matched["before"][str(n)], abs=0.11)
        assert matched["after"][str(n)] == pytest.approx(
            detected_box, abs=0.11)
    assert changes_of_each_box(tmp_path, log, record) == {
        **{n: ["frame.detected"] * 2 for n in (1, 3, 4, 5, 6)},
        2: ["frame.detected", "frame.moved", "frame.detected",
            "frame.changed"]}


@needs_chrome
def test_page_from_the_log_alone_each_frame_can_be_explained(
        scanlogscan, tmp_path):
    whole = scanlogscan[0]["whole"]
    log, record = json.loads(whole["exported"]), whole["record"]
    listed = {task["id"]: task for task in whole["queue"]["tasks"]}
    boot = whole["queue"]["boot"]
    detected_boxes = boxes_in_job(tmp_path, record["detected"])
    for f in record["frames"]:
        n = f["n"]
        detected, = lines_of(log, "frame.detected", frame=n)
        assert detected["box"] == pytest.approx(detected_boxes[n], abs=0.11)

        decided = [line["to"] for line in
                   lines_of(log, "frame.decided", frame=n)
                   if line.get("changed") is not False]
        assert f["decision"] == (decided[-1] if decided else "pending"), n

        files = lines_of(log, "file.closed", frame=n)
        dngs = [line for line in files if line["file"].startswith("raw/")]
        if f["raw"] is None:
            assert not files and not lines_of(log, "focus.chosen", frame=n)
            continue
        saved = dngs[-1]
        assert saved["file"] == f["raw"]["file"]
        ran = direct_cause(log, saved, "task.state")
        queued, = lines_of(log, "scan.queued", task=ran["task"])
        assert queued in lines_behind(log, ran)
        assert (boot, queued["task"]) == (f["raw"]["boot"], f["raw"]["task"])
        task = listed[queued["task"]]
        assert (task["name"], task["kind"], task["frames"], task["state"]) \
            == (queued["name"], "scan", queued["frames"], "done")
        assert n in queued["frames"]

        chosen = direct_cause(log, saved, "focus.chosen")
        crops = [line for line in log if line["id"] in chosen["cause"]]
        assert chosen["frame"] == n and chosen["offset"] == \
            f["focus"]["offset"]
        assert (chosen["peak"], chosen["top"], chosen["expected"]) == (
            f["focus"]["peak"], f["focus"]["top"], f["focus"]["expected"])
        assert [[c["offset"], c["sharpness"]] for c in crops] == \
            f["focus"]["crops"]
        for crop in crops:
            assert crop["topic"] == "focus.crop"
            start = direct_cause(log, crop, "focus.start")
            assert direct_cause(log, start, "scan.queued") == queued
    assert changes_of_each_box(tmp_path, log, record) == {
        1: ["frame.detected"],
        2: ["frame.detected", "frame.moved"],
        3: ["frame.detected"],
        4: ["frame.detected", "frame.moved", "edit.undone"],
        5: ["frame.detected", "frame.moved", "frame.moved"],
        6: ["frame.detected"]}


@needs_chrome
def test_page_a_full_log_holds_no_token(scanlogscan):
    out = scanlogscan[0]
    token, whole = out["token"], out["whole"]
    assert len(token) >= 8
    assert token not in whole["file"] and token not in whole["exported"]
    failed = lines_of(json.loads(whole["exported"]), "request.failed")
    assert "/api/not-there/[token]" in [line["path"] for line in failed]


@needs_chrome
def test_page_the_first_frames_settings_line_is_in_the_log(scanlogscan):
    lines = scanlogscan[0]["scanned"]["lines"]
    first = lines_of(lines, "scan.queued")[0]
    before = lines[:lines.index(first)]
    assert not [line for line in before if line["topic"] == "task.state"
                and line["kind"] != "preview"]
    assert lines_of(before, "task.state", kind="preview")[-1]["to"] == "done"
    said = [line["text"] for line in
            lines_of(lines, "scanner.line", task=first["task"])]
    settings = [text for text in said if "CCD/lens" in text]
    assert settings and all("lamp" in text for text in settings)
    assert first["frames"] == [1]


@needs_chrome
def test_page_logs_which_frames_a_focus_search_started_from(scanlogscan):
    lines = scanlogscan[0]["rescanned"]
    first, again = lines_of(lines, "scan.queued", frames=[1])
    second, = lines_of(lines, "scan.queued", frames=[2])
    chosen = {n: lines_of(lines, "focus.chosen", frame=n)[0]
              for n in (1, 2)}

    def started_from(line):
        return line.get("offset_from_frame"), line.get("lean_from_frame")
    assert started_from(first) == (None, None)
    assert started_from(second) == (1, None)
    assert started_from(again) == (1, 2)
    assert chosen[1]["id"] in second["cause"]
    assert again["cause"][-2:] == [chosen[1]["id"], chosen[2]["id"]]
    assert "offset_from_frame" not in first
    start = lines_of(lines, "focus.start", frames=[2])[0]
    assert start["expected"] == round(chosen[1]["peak"])
    assert start["cause"] == [second["id"]]


@needs_chrome
def test_page_a_page_that_falls_behind_a_focus_crop_leaves_its_times(
        crophalfheld):
    log = crophalfheld[0]["log"]
    received = lines_of(log, "focus.crop_received")[:2]
    scored = lines_of(log, "focus.crop")[:2]
    assert [line["task_crop"] for line in received] == [1, 2]
    assert [line["task_crop"] for line in scored] == [1, 2]
    assert [line["cause"] for line in scored] == \
        [line["cause"] for line in received]
    first, second = scored
    assert received[0]["t"] <= first["t"]
    assert received[1]["t"] - first["t"] >= LATE_CROP_GAP_MS
    assert received[1]["t"] <= second["t"]


@needs_chrome
def test_page_a_return_to_the_scan_logs_no_focus_crop_received_twice(cropleft):
    out = cropleft[0]
    received = lines_of(out["log"], "focus.crop_received")
    crops = [line["task_crop"] for line in received]
    assert len(crops) >= 2 and crops == list(range(1, len(crops) + 1))
    assert received[0]["t"] <= out["leftAt"]
    assert out["returnedAt"] <= received[1]["t"]


@needs_chrome
def test_page_a_scan_failed_by_a_late_focus_crop_leaves_its_times(cropheld):
    out = cropheld[0]
    lines = out["log"]
    assert out["state"] == "failed"
    received, = lines_of(lines, "focus.crop_received")
    start, = lines_of(lines, "focus.start")
    assert (received["frames"], received["task_crop"], received["cause"]) == (
        [1], 1, [start["id"]])
    assert not lines_of(lines, "focus.crop")
    failed, = lines_of(lines, "task.state", kind="scan", to="failed")
    assert failed["reason"] == "this computer fell behind the scanner"
    said, = [line for line in lines_of(lines, "scanner.line",
                                       task=failed["task"])
             if "the page let the scanner wait 1000 ms" in line["text"]]
    assert received["t"] < said["t"] <= failed["t"]
    stream_over, = [line for line in lines_of(lines, "message")
                    if line["source"].startswith("stream[") and
                    line["text"].startswith("fail: crop 2: ")]
    assert stream_over["t"] - received["t"] >= LATE_CROP_GAP_MS


@needs_chrome
def test_page_logs_the_plan_with_its_estimates(scanlogscan):
    out = scanlogscan[0]["planned"]
    planned = lines_of(out["lines"], "scan.planned", frames=[1, 2, 3, 4, 5, 6])
    assert planned and planned[-1]["windows"] >= 1
    assert planned[-1]["estimate_s"] == out["estimates"]
    assert planned[-1]["estimate_s"]["1"] > 0


@needs_chrome
def test_page_logs_the_posted_task(scanlogscan):
    lines = scanlogscan[0]["scanned"]["lines"]
    first = lines_of(lines, "scan.queued", frames=[1])[0]
    assert first["rescan"] is False
    assert first["body"]["name"] == first["name"]
    assert first["body"]["frames"] == [1] and "focus" in first["body"]
    states = [(s.get("from"), s["to"]) for s in
              lines_of(lines, "task.state", task=first["task"])]
    assert states[0][0] == "queued" and states[-1][1] == "done"
    assert all(a != b for a, b in states)
    assert [a for a, _ in states[1:]] == [b for _, b in states[:-1]]


@needs_chrome
def test_page_preview_again_is_logged_before_and_after_matching(scanlogagain):
    again = scanlogagain[0]["again"]
    lines, kept = again["lines"], again["kept"]
    matched = lines_of(lines, "frames.matched")
    assert len(matched) == 1
    matched = matched[0]
    at = lines.index(matched)
    asked = lines_of(lines, "preview.again")[0]
    detected = [line for line in lines[lines.index(asked):]
                if line["topic"] == "frame.detected"]
    assert len(detected) == 6
    assert all(lines.index(line) < at for line in detected)
    assert sorted(matched["cause"]) == sorted(
        [line["id"] for line in detected] + [asked["id"]])
    assert matched["result"]["text"] and "n" in matched["result"]
    assert matched["before"] == {str(d["frame"]): d["box"] for d in detected}
    assert matched["after"]["2"] == pytest.approx(kept["2"], abs=0.11)
    changed = lines_of(lines, "frame.changed")
    assert {line["frame"]: (line["from"], line["to"]) for line in changed} == {
        int(n): (matched["before"][n], box)
        for n, box in matched["after"].items() if matched["before"][n] != box}
    assert 2 in [line["frame"] for line in changed]
    assert all(line["cause"] == [matched["id"]] for line in changed)


@needs_chrome
def test_page_the_line_of_a_full_strip_is_whole(scanlogagain):
    line = scanlogagain[0]["fullStrip"]
    assert line["causes"] == 64 + 1
    for boxes in ("before", "after"):
        assert sorted(map(int, line["fields"][boxes])) == list(range(1, 65))
        assert {len(box) for box in line["fields"][boxes].values()} == {4}
    assert len(line["fields"]["result"]["n"]) == 64
    assert "more" not in json.dumps(line["fields"])


@needs_chrome
def test_page_scan_log_volume(scanlogscan):
    lines = scanlogscan[0]["scanned"]["lines"]
    tenths = collections.defaultdict(list)
    for line in lines_of(lines, "task.progress"):
        tenths[line["task"], line["step"]].append(line["tenth"])
    assert {step for _, step in tenths} >= {"lines"}
    for of_a_step in tenths.values():
        assert len(of_a_step) <= 11
        assert of_a_step == sorted(set(of_a_step))
        assert set(of_a_step) <= set(range(11))
    of_a_task = collections.Counter(
        line["task"] for line in lines if line.get("task"))
    for task, frames in scan_tasks_of(lines).items():
        own = lines_of(lines, "file.opened") + lines_of(lines, "file.closed")
        of_a_task[task] += sum(1 for line in own if line["frame"] in frames)
    assert len(of_a_task) == 3
    assert max(of_a_task.values()) < 110, of_a_task


@needs_chrome
def test_page_progress_is_logged_once_a_tenth(scanlogscan):
    lines = scanlogscan[0]["fed"]
    assert [line["tenth"] for line in lines_of(
        lines, "task.progress", task=9001, step="lines")] == list(range(11))
    said = lines_of(lines, "scanner.line")
    assert all(line["from"] == "scan server" for line in said)
    assert [(line.get("task"), line["text"], line.get("times"))
            for line in said if line.get("task", 9001) == 9001] == [
        (9001, "the same words", None),
        (9001, "progress focus 3 frame 2 at +500", None),
        (None, "no task's words", None), (9001, "last words", None),
        (9001, "the same words", 49)]


@needs_chrome
def test_page_scanner_lines_from_before_their_task_was_listed(scanlogscan):
    assert not lines_of(scanlogscan[0]["fed"], "scanner.line", task=9999)
    later = scanlogscan[0]["listedLater"]
    lines = [line for line in later["lines"] if line.get("task") == 9999]
    assert [(line["topic"], line.get("text"), line.get("tenth"))
            for line in lines] == [
        ("scanner.line", "words before their task", None),
        *[("task.progress", None, tenth) for tenth in range(6)]]
    assert all(line["t"] <= later["saidBefore"] for line in lines)


@needs_chrome
def test_page_logs_nothing_twice(scanlogscan):
    out = scanlogscan[0]["scanned"]
    page = "\n".join(out["pageLog"])
    for words in ("progress lines ", "writer: frame 1: open ",
                  "writer: frame 1: closed ", "writer: frame 1: done "):
        assert words in page, words
    messages = [m["text"] for m in lines_of(out["lines"], "message")]
    assert not [t for t in messages if re.search(
        r"^progress |: (open|closed|done) .*/raw/", t)]
    assert not [m for m in lines_of(out["lines"], "message")
                if m["source"].startswith("scanner")]


@needs_chrome
def test_page_a_rescan_names_the_decision_and_the_focus_it_used(scanlogscan):
    lines = scanlogscan[0]["rescanned"]
    first, again = lines_of(lines, "scan.queued", frames=[1])
    chosen = lines_of(lines, "focus.chosen", frame=1)[0]
    decided, = lines_of(lines, "frame.decided", frame=1)
    planned = lines_of(lines, "scan.planned", frames=[1])[-1]
    assert again["rescan"] is True
    assert again["cause"][:3] == [planned["id"], decided["id"], chosen["id"]]
    assert planned["cause"] == [decided["id"]]
    assert chosen["id"] not in first["cause"]


@needs_chrome
def test_page_only_what_was_used_is_a_cause(scanlogscan):
    lines = scanlogscan[0]["fed"]
    planned = lines_of(lines, "scan.planned", frames=[1, 2, 3, 4, 5, 6])[-1]
    decided = {n: lines_of(lines, "frame.decided", frame=n)
               for n in range(1, 7)}
    assert [line["to"] for line in decided[4]] == [
        "confirmed", "skipped", "pending"]
    assert "refused" in decided[3][1] and decided[5][1]["changed"] is False
    in_use = [decided[n][0]["id"] for n in (1, 2, 4)]
    assert planned["cause"] == in_use
    chosen = lines_of(lines, "focus.chosen", frame=1)[-1]["id"]
    used = [planned["id"], decided[4][0]["id"]]
    by_task = {line["task"]: line["cause"] for line in
               lines_of(lines, "scan.queued") if line["task"] > 9000}
    assert by_task == {9001: [*used, chosen], 9002: used, 9003: used}


@needs_chrome
def test_page_a_tasks_lines_go_to_the_scan_it_belongs_to(scanlogscan):
    out = scanlogscan[0]
    task = {"topic": "task.state", "task": 9100, "kind": "scan",
            "frames": [7]}
    assert out["otherScan"] == [
        {**task, "to": "running", "hasCause": False},
        {"topic": "task.progress", "task": 9100, "step": "lines", "tenth": 5,
         "hasCause": False},
        {"topic": "scanner.line", "task": 9100, "from": "scan server",
         "text": "words of the other scan", "hasCause": False},
        {**task, "from": "running", "to": "failed",
         "reason": "the lamp is cold", "hasCause": True}]
    assert "words of the other scan" not in json.dumps(out["afterRestart"])


@needs_chrome
def test_page_logs_once_why_no_scan_starts(scanlogscan):
    out = scanlogscan[0]
    why = "no confirmed frame waits to be scanned"
    assert out["notStarted"] == {"first": [why], "isSaidOnce": True}
    whys = [line["why"] for line in lines_of(
        out["scanned"]["lines"], "scan.not_started")]
    assert "the preview is running" not in whys[1:]
    assert all(a != b for a, b in zip(whys, whys[1:]))


@needs_chrome
def test_page_stop_without_a_task_logs_nothing(scanlogscan):
    assert scanlogscan[0]["stopWithoutATask"] == {
        "isLogged": False, "isSaid": False}


@needs_chrome
def test_page_follows_the_queue_when_logging_throws(scanlogscan):
    assert scanlogscan[0]["loggingThrows"] == {
        "isHeard": True, "thrown": []}


@needs_chrome
def test_page_logs_a_restarted_scan_server(scanlogscan):
    out = scanlogscan[0]
    lines, restarted = out["afterRestart"], out["restarted"]
    line, = lines_of(lines, "server.restarted")
    assert (line["from"], line["to"]) == (restarted["from"], restarted["to"])
    unknown = [s for s in lines_of(lines, "task.state", to="unknown")
               if s["task"] not in (9007, 9008, 9011, 9013)]
    cleared, = lines_of(lines, "task.state", task=9014)
    assert cleared["to"] == "dropped" and line["id"] not in cleared["cause"]
    assert {s["task"] for s in unknown} >= {9006}
    ended = {s["task"] for s in lines[:lines.index(line)]
             if s["topic"] == "task.state" and
             s["to"] in ("done", "failed", "stopped", "dropped")}
    assert not ended & {s["task"] for s in unknown}
    assert all(line["id"] in s["cause"] for s in unknown)
    assert restarted["other"] == [
        {"topic": "server.restarted", "to": restarted["to"],
         "isCausedByTheRestart": False},
        {"topic": "task.state", "to": "unknown", "task": 9101,
         "isCausedByTheRestart": True}]
    assert restarted["sibling"] == [
        {"topic": "task.state", "to": "running",
         "isCausedByTheRestart": False},
        {"topic": "task.state", "to": "unknown",
         "isCausedByTheRestart": True}]


@needs_chrome
def test_page_without_control_logs_only_lines_of_no_task(scanlogscan):
    assert scanlogscan[0]["withoutControl"] == [
        ["scanner.line", "control taken over: the job ends"]]


@needs_chrome
def test_page_logs_the_holder_it_decided_on(scanlogscan):
    out = scanlogscan[0]["scanned"]
    holder = out["scan"]["holder"]
    assert of_topic(out["lines"], "holder.decided") == [
        {"topic": "holder.decided", "choice": holder["choice"],
         "type": holder["type"], "code": holder["code"],
         "note": holder["note"], "preview": 1}]


@needs_chrome
def test_page_logs_the_rotation_it_chose(orient):
    out, _, _ = orient
    chosen = lines_of(out["log"], "frame.rotation_chosen")
    assert {str(line["frame"]): line["to"] for line in chosen} == out["shown"]
    detected = {line["id"]: line["frame"] for line in
                lines_of(out["log"], "frame.detected")}
    assert all(detected[line["cause"][0]] == line["frame"] for line in chosen)


@needs_chrome
def test_page_logs_that_no_rotation_was_chosen(scanlogscan):
    lines = scanlogscan[0]["scanned"]["lines"]
    chosen = lines_of(lines, "frame.rotation_chosen")
    assert [(line["frame"], line["ran"]) for line in chosen] == [
        (n, False) for n in range(1, 7)]
    assert not [line for line in chosen if "to" in line]


@needs_chrome
def test_page_logs_a_slow_folder_and_the_file_it_dropped(stuckfolder):
    out, _, _ = stuckfolder
    waiting = lines_of(out["log"], "writer.waiting")
    assert waiting and waiting[0]["full"] is True
    assert all(a["full"] != b["full"] for a, b in zip(waiting, waiting[1:]))
    assert len(waiting) < 60
    dropped = lines_of(out["log"], "file.dropped")
    assert [(d["frame"], d["file"]) for d in dropped] == [
        (6, "raw/1_06.dng")]
    assert "fell behind" in dropped[0]["why"]
    cause = next(line for line in out["log"]
                 if line["id"] == dropped[0]["cause"][0])
    assert cause["topic"] == "task.state" and cause["frames"] == [6]


@needs_chrome
def test_page_logs_the_edge_check(probeoff):
    check, = lines_of(probeoff[0]["log"], "focus.edge_check")
    assert check["frames"] == [1]
    cause, = [line for line in probeoff[0]["log"]
              if line["id"] in check["cause"]]
    assert cause["topic"] == "task.state" and cause["frames"] == [1]
    assert isinstance(check["result"]["blocks"], list)


@needs_chrome
def test_page_logs_frames_it_undecided_and_the_rule(
        leftunread, stopthenadd, leftforanother):
    undecided = {"topic": "frames.undecided", "from": "confirmed",
                 "to": "pending"}
    for folder, rule in (("T", "undecideAsItOpens"),
                         ("U", "undecideAsItOpens"),
                         ("W", "undecideOnDiskOrOnceOpened"),
                         ("X", "undecideAsItOpens")):
        lines = leftunread[0]["logs"][folder]
        assert of_topic(lines, "frames.undecided") == [
            {**undecided, "frames": [1], "rule": rule}], folder
        topics = topics_of(lines)
        assert topics.index("start.page") < topics.index("frames.undecided")
    assert of_topic(stopthenadd[0]["log"], "frames.undecided") == [
        {**undecided, "frames": [2, 3], "rule": "undecideInTheReview"}]
    assert of_topic(leftforanother[0]["log"], "frames.undecided") == [
        {**undecided, "frames": [2], "rule": "undecideOnDiskOrOnceOpened"}]


@needs_chrome
def test_page_logs_the_frames_it_recovers(recover):
    recovered = lines_of(recover[0]["log"], "queue.recovered")
    assert [line["frames"] for line in recovered] == [[6], [3]], recovered


@needs_chrome
def test_page_marks_the_states_it_found_when_it_loaded(recover, scanlogscan):
    assert scanlogscan[0]["firstLook"] == [False, True]
    known, found_once = set(), 0
    of_a_page = collections.defaultdict(dict)
    for line in lines_of(recover[0]["log"], "task.state"):
        of_a_page[block_of(line)].setdefault(line["task"], []).append(line)
    for states_by_task in of_a_page.values():
        for task, states in states_by_task.items():
            marks = [line.get("found", False) for line in states]
            assert marks == [task in known] + [False] * (len(states) - 1), \
                (states, known)
            found_once += marks[0]
        known |= set(states_by_task)
    assert found_once >= 2


@needs_chrome
def test_page_logs_the_end_of_tasks_the_user_removed(scanlogscan,
                                                     stopthenadd):
    ends = {}
    for line in lines_of(scanlogscan[0]["removed"], "task.state"):
        ends[line["task"]] = line["to"]
    assert {task: ends.get(task) for task in range(9005, 9014)
            if task != 9012} == {
        9005: "dropped", 9006: "running", 9007: "unknown", 9008: "running",
        9009: "dropped", 9010: "done", 9011: "unknown", 9013: "unknown"}
    assert scanlogscan[0]["goneAtOnce"] == {
        "unlisted": "unknown", "stillListed": "queued"}
    lines = stopthenadd[0]["log"]
    cleared, = [task for task, frames in scan_tasks_of(lines).items()
                if frames == [3]]
    assert lines_of(lines, "task.state", task=cleared)[-1]["to"] == "dropped"


@needs_chrome
def test_page_logs_a_start_that_failed_once_and_in_its_own_scan(scanlogscan):
    starts = scanlogscan[0]["starts"]
    failed = "the table fails"
    assert starts["elsewhere"] == []
    assert len(starts["leftWhileAsking"]["here"]) == 1
    assert failed in starts["leftWhileAsking"]["here"][0]
    assert starts["cancelled"]["here"] == []
    assert len(starts["failed"]["here"]) == 1
    assert failed in starts["failed"]["here"][0]
    assert starts["failedAgain"]["here"] == starts["failed"]["here"]
    assert starts["failedTwiceAtOnce"]["here"] == starts["failed"]["here"] * 2
    assert starts["timesAtOnce"] == 1
    nothing = "no confirmed frame waits to be scanned"
    assert starts["silentTwice"]["here"] == [nothing]
    assert starts["silentAfterConfirm"]["here"] == [nothing]
    assert starts["noFramesYet"]["here"] == ["the preview is running"]
    told = {moment: len([text for text in starts[moment]["messages"]
                         if failed in text])
            for moment in ("leftWhileAsking", "cancelled", "failed",
                           "failedAgain", "failedTwiceAtOnce", "noFramesYet")}
    assert told == {**dict.fromkeys(told, 0), "cancelled": 1}


@needs_chrome
def test_page_a_dropped_file_is_logged_after_its_removal(scanlogscan):
    drops = scanlogscan[0]["drops"]
    assert drops["removals"] == [0, 1, 2, 3, 4, 5]
    assert drops["said"] == [[1, True], [3, True], [5, True],
                             [2, False], [4, False], [6, False]]


@needs_chrome
def test_page_matching_is_logged_only_for_the_preview_it_is_about(
        scanlogagain):
    out = scanlogagain[0]
    assert out["fullStrip"]["isThePressRefused"] is True
    assert out["fullStrip"]["namesAPressThatDidNothing"] is False
    assert out["fullStrip"]["isLoggedAfterMovingOn"] is False


@needs_chrome
def test_page_undeciding_with_no_scan_open_does_nothing(scanlogscan):
    assert scanlogscan[0]["nothingOpen"] == {"isChanged": False, "said": []}


@needs_chrome
def test_page_logs_that_it_lost_control(two):
    lost, = lines_of(two[0]["logOfTheOneTakenOver"], "control.lost")
    assert lost["to"] == lost["from"] + 1


TOPIC_BY_COLOUR_SLIDER = dict.fromkeys(
    ("Cyan", "Magenta", "Yellow", "Density"), "frame.colour")
TOPIC_BY_TONE_SLIDER = dict.fromkeys(
    ("Blacks", "Shadows", "Highlights", "Whites"), "frame.tone")
TOPIC_BY_SLIDER_CONTROL = {
    name + part: topic
    for name, topic in {**TOPIC_BY_COLOUR_SLIDER,
                        **TOPIC_BY_TONE_SLIDER}.items()
    for part in ("", " up", " down")}
TOPIC_BY_EDITOR_CONTROL = {
    "ed-film": "film.chosen", "ed-paper": "paper.chosen",
    "ed-tl": "frame.turned", "ed-tr": "frame.turned",
    "ed-cmp": "editor.compare", "ed-reset": "frame.colour",
    "ed-dust": "frame.dust", "ed-nr": "frame.noise_reduction",
    "ed-prev": "frame.picked", "ed-next": "frame.picked",
    "ed-close": "editor.closed", "ed-render": "develop.asked",
    **TOPIC_BY_SLIDER_CONTROL}
TOPIC_BY_EDITOR_KEY = {
    "left": "frame.turned", "right": "frame.turned", "prev": "frame.picked",
    "next": "frame.picked", "esc": "editor.closed", "reset": "frame.colour",
    **{f"{c}{sign}": "frame.colour" for c in "cmyd" for sign in "+-"}}


@needs_chrome
def test_page_every_editor_control_leaves_a_line(editorlog):
    out = editorlog[0]
    assert set(out["controls"]) <= set(TOPIC_BY_EDITOR_CONTROL)
    assert set(TOPIC_BY_EDITOR_CONTROL) <= set(out["controls"])
    used = {use["name"]: use for use in out["used"]}
    assert set(used) == set(TOPIC_BY_EDITOR_CONTROL)
    for name, topic in TOPIC_BY_EDITOR_CONTROL.items():
        assert topic in used[name]["topics"], name
        line = [x for x in used[name]["lines"] if x["topic"] == topic][0]
        assert line["by"] == "button" and line["screen"] == "editor", name
    keys = {use["name"].split()[0]: use for use in out["byKey"]}
    assert set(keys) == set(TOPIC_BY_EDITOR_KEY)
    for action, topic in TOPIC_BY_EDITOR_KEY.items():
        line = [x for x in keys[action]["lines"] if x["topic"] == topic]
        assert line and line[0]["by"] == "key", action


SETTING_BY_TOPIC = {
    "film.chosen": "film", "paper.chosen": "paper", "frame.colour": "cmyd",
    "frame.tone": "tone", "frame.turned": "rotate", "frame.dust": "dust",
    "frame.noise_reduction": "noise"}


@needs_chrome
def test_page_an_edit_has_from_to_and_no_cause(editorlog):
    out = editorlog[0]
    used = {use["name"]: use for use in out["used"]}
    checked = set()
    for use in out["used"]:
        for line in use["lines"]:
            setting = SETTING_BY_TOPIC.get(line["topic"])
            if setting is None:
                continue
            checked.add(setting)
            assert line["from"] == use["was"][setting], use["name"]
            assert line["to"] == use["is"][setting], use["name"]
            assert ("changed" in line) == (line["from"] == line["to"])
            assert "cause" not in line
            assert line.get("frame", 2) == 2
    assert checked == set(SETTING_BY_TOPIC.values())
    for name in ("ed-film", "ed-paper", "ed-dust", "ed-nr"):
        line = used[name]["lines"][0]
        assert line["from"] != line["to"], name
    assert [used[name]["lines"][0]["frames_losing_clicks"]
            for name in ("ed-film", "ed-paper")] == [0, 0]
    compare = used["ed-cmp"]["lines"][0]
    assert (compare["from"], compare["to"]) == (False, True)
    picked = used["ed-prev"]["lines"]
    assert [(x["from"], x["to"]) for x in picked
            if x["topic"] == "frame.picked"] == [(2, 1)]
    assert "editor.opened" in used["ed-prev"]["topics"]


@needs_chrome
def test_page_a_render_from_the_editor_logs_started_and_done(editorlog):
    lines = [x for x in editorlog[0]["used"] if x["name"] == "ed-render"]
    asked, started, done = [x for x in lines[0]["lines"]
                            if x["topic"].startswith("develop.")]
    assert [x["topic"] for x in (asked, started, done)] == [
        "develop.asked", "develop.started", "develop.done"]
    assert set(started) >= {"frame", "file", "columns", "rows", "dust",
                            "noise_reduction", "cause"}
    reset, = [x for x in editorlog[0]["used"] if x["name"] == "ed-reset"]
    assert started["colour"] == started["tone"] == [0, 0, 0, 0]
    assert started["cause"] == [asked["id"], *(
        the_one(reset["lines"], topic)["id"]
        for topic in ("frame.colour", "frame.tone"))]
    assert done["cause"] == [started["id"]]
    assert done["ms"] >= 0 and done["file"] == started["file"]


@needs_chrome
def test_page_editing_one_scan_never_writes_in_another(editorlog):
    out = editorlog[0]
    assert "frame.detected" in topics_of(out["reviewLinesBefore"])
    assert out["reviewLinesAfter"] == out["reviewLinesBefore"]
    topics = topics_of(out["otherLines"])
    assert "editor.opened" in topics and "frame.colour" in topics
    assert all(line.get("scan", "2026-11-26_002") == "2026-11-26_002"
               for line in out["otherLines"])


def edits_of(case):
    assert case["unhandled"] == []
    return [(x["topic"], x.get("from"), x.get("to"), x.get("changed"))
            for x in case["lines"]]


@needs_chrome
def test_page_overlapping_edits_each_log_what_they_changed(editoroverlaps):
    out = editoroverlaps[0]
    three, none, one, two = ([c, 0, 0, 0] for c in (3, 0, 1, 2))
    assert edits_of(out["resetThenColour"]) == [
        ("frame.colour", three, none, None),
        ("frame.colour", none, one, None)]
    assert edits_of(out["plusThenMinus"]) == [
        ("frame.colour", one, two, None), ("frame.colour", two, one, None)]
    a, b, c = out["films"]
    assert len({a, b, c}) == 3
    assert edits_of(out["filmTwice"]) == [("film.chosen", a, b, None),
                                          ("film.chosen", b, c, None)]
    was = out["noiseWas"]
    assert edits_of(out["noiseTwice"]) == [
        ("frame.noise_reduction", was, not was, None),
        ("frame.noise_reduction", not was, was, None)]


@needs_chrome
def test_page_a_refused_edit_logs_what_was_asked_and_why(editoroverlaps):
    out = editoroverlaps[0]
    most, over = [297, 0, 0, 0], [298, 0, 0, 0]
    refused = out["refused"]
    assert edits_of(refused) == [("frame.colour", most, over, False)]
    assert "nothing changed" in refused["lines"][0]["refused"]
    assert refused["settings"]["cmyd"] == most
    both = out["refusedThenColour"]
    assert edits_of(both) == [("frame.colour", most, over, False),
                              ("frame.colour", most, most, False)]
    assert ["refused" in x for x in both["lines"]] == [True, False]


@needs_chrome
def test_page_a_refused_value_never_stays_in_the_record(editoroverlaps):
    out = editoroverlaps[0]
    begin, most, over = [296, 0, 0, 0], [297, 0, 0, 0], [298, 0, 0, 0]
    made = ("frame.colour", begin, most, None)
    refused = ("frame.colour", most, over, False)
    assert out["secondRefusedBetween"]["cmyd"] == over
    assert edits_of(out["secondRefused"]) == [made, refused]
    assert out["secondRefused"]["record"]["cmyd"] == most
    assert out["closedBeforeTheRefusalBetween"]["cmyd"] == over
    closed = out["closedBeforeTheRefusal"]
    assert edits_of(closed) == [
        made, ("editor.closed", None, None, None), refused]
    assert "refused" in closed["lines"][2]
    assert closed["record"]["cmyd"] == most
    film = out["filmRefusedOnAnotherFrame"]
    assert out["filmRefusedOnAnotherFrameBetween"]["film"] == \
        out["blackAndWhite"]
    line, = [x for x in film["lines"] if x["topic"] == "film.chosen"]
    assert line["refused"] and line["changed"] is False
    assert line["to"] == out["blackAndWhite"] != line["from"]
    assert film["record"]["film"] == line["from"]


@needs_chrome
def test_page_a_kept_value_that_cannot_be_saved_again_is_said(editoroverlaps):
    case = editoroverlaps[0]["secondRefusedAndNotSaved"]
    said = [x["text"] for x in of_topic(case["all"], "message")]
    assert "not kept: the disk is full" in said
    assert case["said"] == "not kept: the disk is full"


@needs_chrome
def test_page_a_refused_reset_says_what_it_did_to_noise_reduction(
        editoroverlaps):
    out = editoroverlaps[0]
    was = out["noiseBeforeTheRefusedReset"]
    noise, colour = out["resetRefused"]["lines"][:2]
    assert (noise["topic"], noise["from"], noise["to"]) == (
        "frame.noise_reduction", was, not was)
    assert "changed" not in noise
    assert colour["topic"] == "frame.colour" and colour["refused"]
    assert out["resetRefused"]["record"]["noise"] is not was


@needs_chrome
def test_page_two_presses_on_edit_start_the_log_once(editoroverlaps):
    case = editoroverlaps[0]["editPressedTwice"]
    topics = topics_of(case["all"])
    assert topics.count("start.page") == topics.count("start.scan") == 1
    assert topics.count("editor.opened") == 2


@needs_chrome
def test_page_an_edit_left_before_it_was_made_is_not_logged_as_made(
        editoroverlaps):
    out = editoroverlaps[0]
    none, one = [0, 0, 0, 0], [1, 0, 0, 0]
    closed = out["closedDuringAnEdit"]
    assert edits_of(closed) == [("editor.closed", None, None, None),
                                ("frame.colour", none, one, False)]
    assert closed["saved"] == none
    twice = out["closedDuringTwoEdits"]
    assert edits_of(twice)[1:] == [
        ("frame.colour", none, one, False),
        ("frame.colour", none, [2, 0, 0, 0], False)]
    assert twice["saved"] == none
    left = out["anotherFrameDuringAnEdit"]
    assert edits_of(left) == [("frame.picked", 2, 1, None),
                              ("editor.opened", None, None, None),
                              ("frame.colour", none, one, False)]
    assert left["lines"][2]["frame"] == 2 and left["saved"] == none
    kept = out["savedWithAnotherEditThenClosed"]
    assert [x[0] for x in edits_of(kept)] == [
        "frame.dust", "editor.closed", "frame.colour"]
    assert edits_of(kept)[2] == ("frame.colour", none, one, None)
    assert kept["saved"] == one
    reset = edits_of(out["closedDuringAReset"])
    assert reset[0][0] == "editor.closed"
    assert {x[0] for x in reset[1:]} == {
        "frame.noise_reduction", "frame.colour", "frame.dust"}
    assert all(x[3] is False for x in reset[1:])
    assert ("frame.colour", one, none, False) in reset


@needs_chrome
def test_page_editor_actions_that_do_nothing_are_logged(editoroverlaps):
    out = editoroverlaps[0]
    opening = out["whileOpening"]
    assert edits_of(opening)[:5] == [
        ("editor.opened", None, None, None),
        ("frame.colour", None, None, False),
        ("frame.picked", 1, None, False),
        ("frame.turned", None, None, False),
        ("frame.colour", [0, 0, 0, 0], [1, 0, 0, 0], False)]
    assert [(x[0], x[3]) for x in edits_of(opening)[5:]] == [
        ("frame.turned", False), ("frame.colour", False),
        ("frame.dust", False), ("frame.noise_reduction", False)]
    assert opening["lines"][1]["clicks"] == [1, 0, 0, 0]
    assert opening["lines"][3]["degrees"] == 90
    assert not any("clicks" in x or "degrees" in x
                   for x in opening["lines"][4:])
    failed = out["afterAFailedOpening"]
    assert edits_of(failed) == [
        ("editor.opened", None, None, None),
        ("frame.colour", [0, 0, 0, 0], [0, 1, 0, 0], False)]


@needs_chrome
def test_page_an_opening_that_was_overtaken_is_logged(editoroverlaps):
    out = editoroverlaps[0]
    assert edits_of(out["overtaken"]) == [
        ("frame.picked", 1, 2, None), ("frame.picked", 1, 2, None),
        ("editor.opened", None, None, False),
        ("editor.opened", None, None, None)]
    closed = out["closedWhileOpening"]
    assert edits_of(closed) == [("frame.picked", 2, 1, None),
                                ("editor.closed", None, None, None),
                                ("editor.opened", None, None, False)]
    assert [x.get("frame") for x in closed["lines"]] == [None, 2, 1]
    assert closed["settings"] is None


@needs_chrome
def test_page_a_develop_whose_edit_could_not_be_saved_has_failed(
        editoroverlaps):
    dust, asked, failed = editoroverlaps[0]["notSaved"]["lines"]
    assert (dust["topic"], asked["topic"]) == ("frame.dust", "develop.asked")
    assert failed["topic"] == "develop.failed" and failed["frame"] == 2
    assert failed["why"] == "the disk is full"
    assert failed["cause"] == [asked["id"]]


@needs_chrome
def test_page_each_render_names_the_press_that_asked_for_it(editoroverlaps):
    out = editoroverlaps[0]
    lines = out["developedByTheReviewAndTheEditor"]["lines"]
    colour = the_one(out["resetBoth"]["lines"], "frame.colour")
    tone = the_one(out["developedDuringADrag"]["lines"], "frame.tone")
    of_frame_2 = [colour["id"], tone["id"]]
    asked, = [x for x in lines if x["topic"] == "develop.asked"]
    started = [x for x in lines if x["topic"] == "develop.started"]
    assert [x.get("cause") for x in started] == [
        None, of_frame_2, [asked["id"], *of_frame_2]]
    assert [x["frame"] for x in started] == [1, 2, 2]
    assert [x["tone"] for x in started][1:] == [tone["to"]] * 2


NONE = [0, 0, 0, 0]


@needs_chrome
def test_page_a_drag_in_the_editor_is_one_line(editoroverlaps):
    out = editoroverlaps[0]
    for name, topic, setting, at in [
            ("dragged", "frame.tone", "tone", 1),
            ("draggedAColour", "frame.colour", "cmyd", 0)]:
        line, = out[name]["lines"]
        reached = out[name]["settings"][setting]
        assert edits_of(out[name]) == [(topic, NONE, reached, None)]
        assert reached[at] > 5 and reached.count(0) == 3
        assert (line["by"], line["frame"], line["screen"]) == (
            "pointer", 2, "editor")
    dragged = out["dragged"]["settings"]["tone"]
    assert edits_of(out["draggedBack"]) == [
        ("frame.tone", dragged, dragged, False)]
    lifted = [0, 100, 0, 0]
    assert edits_of(out["doubleClicked"]) == [
        ("frame.tone", dragged, lifted, None),
        ("frame.tone", lifted, NONE, None)]
    assert edits_of(out["pressedOnASlider"]) == [
        ("frame.tone", NONE, [1, 0, 0, 0], None),
        ("frame.tone", [1, 0, 0, 0], [2, 0, 0, 0], None)]
    assert [x["by"] for x in out["pressedOnASlider"]["lines"]] == ["key"] * 2


@needs_chrome
def test_page_a_refused_drag_in_the_editor_says_what_was_kept(editoroverlaps):
    out = editoroverlaps[0]
    before, kept = [2, 0, 0, 0], [40, 0, 0, 0]
    refused, = out["dragRefused"]["lines"]
    assert edits_of(out["dragRefused"]) == [
        ("frame.tone", before, [30, 0, 0, 0], False)]
    assert refused["refused"] and out["dragRefused"]["settings"][
        "tone"] == before
    last, = out["lastStepOfADragRefused"]["lines"]
    assert edits_of(out["lastStepOfADragRefused"]) == [
        ("frame.tone", before, [50, 0, 0, 0], None)]
    assert last["refused"] and last["kept"] == kept
    assert out["lastStepOfADragRefused"]["settings"]["tone"] == kept


@needs_chrome
def test_page_a_reset_in_the_editor_logs_what_it_changed(editoroverlaps):
    out = editoroverlaps[0]
    colour, tone = out["resetBoth"]["lines"]
    assert (colour["topic"], colour["to"]) == ("frame.colour", NONE)
    assert colour["from"][0] > 5 and "changed" not in colour
    assert (tone["topic"], tone["from"], tone["to"]) == (
        "frame.tone", [40, 0, 0, 0], NONE)
    assert edits_of(out["resetTheToneAlone"]) == [
        ("frame.tone", NONE, [10, 0, 0, 0], None),
        ("frame.tone", [10, 0, 0, 0], NONE, None)]


@needs_chrome
def test_page_a_drag_left_held_in_the_editor_is_logged(editoroverlaps):
    out = editoroverlaps[0]
    assert edits_of(out["greyedDuringADrag"]) == [
        ("frame.tone", NONE, [5, 0, 0, 0], None)]
    tone, film = edits_of(out["filmDuringADrag"])
    assert tone == ("frame.tone", [5, 0, 0, 0], [9, 0, 0, 0], None)
    assert film[0] == "film.chosen"


@needs_chrome
def test_page_a_drag_the_editor_was_left_in_keeps_its_line(editoroverlaps):
    out = editoroverlaps[0]
    left, at_the_close = [20, 0, 0, 0], [25, 0, 0, 0]
    moved = out["anotherFrameDuringADrag"]
    assert edits_of(moved)[0] == ("frame.tone", NONE, left, None)
    assert moved["lines"][0]["frame"] == 2
    assert [x[0] for x in edits_of(moved)[1:]] == [
        "frame.picked", "editor.opened"]
    closed = out["closedDuringADrag"]
    assert edits_of(closed) == [("frame.tone", left, at_the_close, None),
                                ("editor.closed", None, None, None)]
    assert closed["saved"] == at_the_close
    assert edits_of(out["closedBeforeADragWasMade"]) == [
        ("editor.closed", None, None, None),
        ("frame.tone", at_the_close, [27, 0, 0, 0], False)]


@needs_chrome
def test_page_a_develop_names_the_tone_and_the_line_that_set_it(
        editoroverlaps):
    out = editoroverlaps[0]
    tone, asked, started, _ = out["developedDuringADrag"]["lines"]
    before = out["closedDuringADrag"]["saved"]
    assert (tone["topic"], tone["from"], tone["to"]) == (
        "frame.tone", before, [*before[:3], 6])
    colour = the_one(out["resetBoth"]["lines"], "frame.colour")
    assert started["topic"] == "develop.started"
    assert (started["colour"], started["tone"]) == (NONE, tone["to"])
    assert started["cause"] == [asked["id"], colour["id"], tone["id"]]


@needs_chrome
def test_page_closing_the_editor_with_back_is_not_a_button(editoroverlaps):
    line, = editoroverlaps[0]["back"]["lines"]
    assert (line["topic"], line["by"]) == ("editor.closed", "page")


scanlogagain = run_fixture("scanlogagain", "scanlogagain")
scanlogcontrols = run_fixture("scanlogcontrols", "scanlogcontrols")
TOPIC_BY_CONTROL = {
    **TOPIC_BY_SLIDER_CONTROL,
    "dr": "rescan.answered", "dk": "rescan.answered", "dx": "rescan.answered",
    "sp": "frame.split", "mg": "frame.merged",
    "un": "edit.undone", "rd": "edit.redone",
    "ok": "frame.decided", "skip": "frame.decided",
    "tl": "frame.turned", "tr": "frame.turned", "name": "frame.named",
    "pfilm": "film.chosen", "ppaper": "paper.chosen",
    "fppi": "frame.resolution", "fprobe": "frame.probe",
    "ffast": "frame.fastest", "fdmax": "frame.fastest",
    "fdust": "frame.dust", "fnr": "frame.noise_reduction",
    "prev": "frame.picked", "next": "frame.picked", "zm": "view.zoom",
    "kh": "keys.shown", "kx": "keys.shown", "kp": "keys.layout",
    "stop": "scan.stop", "tc": "scan.start_cancelled",
    "clr": "queue.cleared", "dsc": "retry.cancelled",
    "retryall": "frame.decided",
    "againholder": "holder.chosen",
    "again": "preview.again", "add": "preview.added",
    "alw": "folder.allow", "tko": "control.taken"}
TOPIC_BY_KEY_ACTION = {
    **{colour + step: "frame.colour" for colour in "cmyd" for step in "+-"},
    "reset": "frame.colour", "left": "frame.turned", "right": "frame.turned",
    "name": "frame.named", "zoom": "view.zoom", "invert": "view.invert",
    "prev": "frame.picked", "next": "frame.picked",
    "first": "frame.picked", "last": "frame.picked",
    "confirm": "frame.decided", "skip": "frame.decided",
    "undo": "frame.decided", "split-here": "frame.split",
    "merge-next": "frame.merged", "res+": "frame.resolution",
    "res-": "frame.resolution", "probe-focus": "frame.probe",
    "keys": "keys.shown", "esc": "keys.shown",
    "undo-edit": "edit.undone", "redo-edit": "edit.redone"}


def the_one(lines, topic):
    line, = [x for x in lines if x["topic"] == topic]
    return line


ANSWERS_THAT_MOVE_NOTHING = {"dx", "dk", "answer by key k"}
TOPICS_BESIDE_THE_CONTROLS_OWN = {
    **{name: ["frame.moved"] for name in
       ("dr", "dk", "dx", "answer by key k", "answer by key r")},
    **{name: ["frame.fastest"] for name in ("fppi", "key u")},
    "stop": ["scan.start_cancelled"],
    "retryall": ["frame.decided"]}
CONTROLS_USED_OFTEN = {"un": 5}


@needs_chrome
def test_page_every_review_control_leaves_one_line(scanlogcontrols):
    out, _, _ = scanlogcontrols
    assert set(out["controls"]) == set(TOPIC_BY_CONTROL)
    actions = {"key " + k: a for k, a in out["keys"].items()} | \
        {"ctrl " + k: a for k, a in out["ctrlKeys"].items()}
    assert set(actions.values()) == set(TOPIC_BY_KEY_ACTION)
    wanted = {
        **{name: (topic, "button") for name, topic in TOPIC_BY_CONTROL.items()},
        **{name: (TOPIC_BY_KEY_ACTION[a], "key") for name, a in actions.items()},
        "frame label": ("frame.picked", "button"),
        "tap on the strip": ("frame.picked", "pointer"),
        "drag on the strip": ("frame.added", "pointer"),
        "answer by key k": ("rescan.answered", "key"),
        "answer by key r": ("rescan.answered", "key")}
    wrong = {}
    for name, (topic, by) in wanted.items():
        beside = TOPICS_BESIDE_THE_CONTROLS_OWN.get(name, [])
        uses = out["linesOfEachUse"][name]
        if len(uses) != CONTROLS_USED_OFTEN.get(name, 1):
            wrong[name] = uses
        for lines in uses:
            if name == "alw":
                lines = lines[1:]
            is_as_wanted = [x["topic"] for x in lines] == [topic, *beside] \
                and lines[0]["by"] == by \
                and not any("changed" in x for x in lines[:-1]) \
                and ("changed" in lines[-1]) == \
                (name in ANSWERS_THAT_MOVE_NOTHING)
            if not is_as_wanted:
                wrong[name] = [(x["topic"], x["by"], x.get("changed"))
                               for x in lines]
    assert wrong == {}


@needs_chrome
def test_page_a_dragged_border_is_logged_from_and_to(scanlogcontrols):
    out, _, _ = scanlogcontrols
    line, = out["used"]["drag right edge"]
    assert (line["topic"], line["frame"]) == ("frame.moved", 1)
    assert (line["edge"], line["by"]) == ("right", "pointer")
    assert line["from"] == out["boxesFirst"]["1"]
    assert line["to"][2] < line["from"][2]
    assert "kept" not in line and "changed" not in line
    box_line, = [x for x in out["lines"] if x["id"] in line["cause"]]
    assert box_line["topic"] in ("frame.detected", "frame.changed")
    assert box_line["frame"] == 1
    turned, = out["used"]["drag right edge of a turned frame"]
    assert turned["edge"] == "top"
    assert turned["to"][1] > turned["from"][1] + 1
    assert turned["to"][2] == pytest.approx(turned["from"][2], abs=0.5)


@needs_chrome
def test_page_a_moved_box_is_logged_as_asked_and_as_kept(scanlogcontrols):
    used = scanlogcontrols[0]["used"]
    outside, = used["crop outside the holder"]
    assert outside["to"][1] == -60 and outside["kept"][1] > -60
    refused, = used["crop refused"]
    assert refused["refused"] and "kept" not in refused
    assert refused["changed"] is False
    assert refused["to"][2] == -5 and refused["from"][2] > 0


@needs_chrome
def test_page_key_and_button_log_the_same_action(scanlogcontrols):
    used = scanlogcontrols[0]["used"]
    button, = used["Cyan"]
    key, = used["w"]
    assert button["by"] == "button" and key["by"] == "key"
    assert button["to"] == [button["from"][0] + 1, *button["from"][1:]]
    assert key["to"] == [key["from"][0] + 1, *key["from"][1:]]
    differing = {"by", "from", "to", "id", "t", "cause"}
    assert {k: v for k, v in button.items() if k not in differing} == \
        {k: v for k, v in key.items() if k not in differing}


@needs_chrome
def test_page_refused_actions_are_logged(scanlogcontrols):
    used = scanlogcontrols[0]["used"]
    merge, = used["merge the last"]
    assert (merge["topic"], merge["by"]) == ("frame.merged", "key")
    assert merge["refused"] == "frame 6 is the last frame: nothing to merge"
    assert merge["changed"] is False
    pick, = used["next on the last"]
    assert (pick["topic"], pick["from"], pick["to"], pick["changed"]) == \
        ("frame.picked", 6, 6, False)
    split, = used["split a queued frame"]
    assert "is in the job" in split["refused"] and split["frames"] == [1]
    assert split["changed"] is False
    adding, = used["add while a scan starts"]
    assert adding["refused"] == "a scan is starting"
    assert adding["changed"] is False and adding["holder"]


@needs_chrome
def test_page_edits_are_logged_with_the_boxes_they_changed(scanlogcontrols):
    out = scanlogcontrols[0]
    used = out["used"]
    split = the_one(used["sp"], "frame.split")
    old, new = split["frames"]
    assert set(split["before"]) == {str(old)}
    assert set(split["after"]) == {str(old), str(new)}
    left, right = sorted(split["after"].values())
    assert left[0] + left[2] <= split["at"] + 1 and right[0] >= split["at"] - 1
    merge = the_one(used["mg"], "frame.merged")
    assert set(merge["before"]) == {str(old), str(new)}
    assert len(merge["after"]) == 1
    undone, redone = used["un"][0], used["rd"][0]
    assert (undone["edit"], redone["edit"]) == ("crop", "crop")
    assert set(redone["before"]) == set(redone["after"]) == {"1"}
    assert max(abs(a - b) for a, b in zip(
        redone["before"]["1"], redone["after"]["1"])) > 1
    for n, box in out["boxesUndone"].items():
        assert box == pytest.approx(out["boxesFirst"][n], abs=0.11)
    added = used["drag on the strip"][0]
    assert added["frame"] > new
    assert added["to"][2] == pytest.approx(150, abs=3)


@needs_chrome
def test_page_a_question_answered_leads_to_the_move_it_was_about(
        scanlogcontrols):
    used = scanlogcontrols[0]["used"]
    for name, answer in [("dx", "cancel"), ("dk", "keep"), ("dr", "rescan"),
                         ("answer by key k", "keep"),
                         ("answer by key r", "rescan")]:
        answered, moved = used[name]
        assert (answered["topic"], answered["answer"]) == \
            ("rescan.answered", answer)
        assert (moved["topic"], moved["by"]) == ("frame.moved", "pointer")
        assert answered["id"] in moved["cause"]
        assert ("changed" in moved) == (answer != "rescan")


@needs_chrome
def test_page_actions_say_what_they_were_about(scanlogcontrols):
    used = scanlogcontrols[0]["used"]
    typed, = used["name typed by key"]
    assert (typed["from"], typed["to"], typed["by"]) == ("dog", "cat", "key")
    stop = the_one(used["stop"], "scan.stop")
    assert stop["frames"] == [1] and isinstance(stop["task"], int)
    cleared, = used["clr"]
    assert cleared["frames"] == [1] and len(cleared["task"]) == 1
    cancelled, = used["tc"]
    assert cancelled["frames"] == [1]
    decided, = used["ok"]
    assert (decided["frame"], decided["from"], decided["to"]) == \
        (1, "skipped", "confirmed")
    assert len(decided["box"]) == 4 and decided["cause"]
    retry, = used["dsc"]
    assert (retry["task"], retry["frames"]) == (999, [4])
    again, = used["again"]
    assert set(again["boxes"]) == set("123456")
    added, = used["add"]
    assert (added["from"], added["to"]) == (1, 2)
    assert used["alw"][1]["answer"] == "granted"
    assert used["tko"][0]["answer"] == "take over"
    declined, = used["take over refused"]
    assert (declined["answer"], declined["changed"]) == ("cancel", False)
    denied = used["alw"][0]
    assert (denied["answer"], denied["changed"]) == ("denied", False)
    film, = used["pfilm"]
    assert film["frames_losing_clicks"] == 0 and film["from"] != film["to"]


scanlogactions = run_fixture("scanlogactions", "scanlogactions")
REFUSED_BY_THE_TEST = "refused by the test"


def choices(lines):
    return [(x["topic"], x["from"], x["to"]) for x in lines]


def caused_by(out, line):
    by_id = {x["id"]: x for x in out["lines"]}
    return [(by_id[i]["topic"], by_id[i].get("frame"))
            for i in line.get("cause", [])]


@needs_chrome
def test_page_two_choices_at_once_each_start_from_the_one_before(
        scanlogactions):
    out, _, _ = scanlogactions
    did = out["did"]
    film_a = out["others"]["filmFirst"]
    film_b, film_c = out["others"]["film"][:2]
    assert choices(did["two films at once"]) == [
        ("film.chosen", film_a, film_b), ("film.chosen", film_b, film_c)]
    paper_b, paper_c = out["papers"][:2]
    assert choices(did["two papers at once"]) == [
        ("paper.chosen", out["paperFirst"], paper_b),
        ("paper.chosen", paper_b, paper_c)]
    assert choices(did["two names at once"]) == [
        ("frame.named", "", "one"), ("frame.named", "one", "two")]
    named = the_one(did["a name during a film choice"], "frame.named")
    assert (named["from"], named["to"]) == ("two", "three")
    dropping, = did["a film that drops clicks"]
    assert dropping["frames_losing_clicks"] == 2


@needs_chrome
def test_page_a_move_queued_behind_an_undo_starts_from_the_box_undone_to(
        scanlogactions):
    did = scanlogactions[0]["did"]
    dragged, = did["a drag"]
    undone, moved = did["an undo and a move at once"]
    assert undone["topic"] == "edit.undone"
    assert moved["from"] == pytest.approx(dragged["from"], abs=0.11)
    assert moved["from"] == undone["after"]["1"]
    assert moved["cause"] == [undone["id"]]


@needs_chrome
def test_page_a_decision_names_the_line_that_set_its_box(scanlogactions):
    out, _, _ = scanlogactions
    did = out["did"]
    refused, = did["a refused move"]
    assert refused["refused"] and refused["changed"] is False
    moved = did["an undo and a move at once"][1]
    for name, cause in [
            ("confirm after a move", moved),
            ("confirm after a refused move", moved),
            ("skip after an undo", did["undo the move"][0]),
            ("confirm after a redo", did["redo the move"][0]),
            ("confirm the kept box", did["a drag out of the holder"][0]),
            ("confirm a split frame", did["split another frame"][0]),
            ("skip a merged frame", did["merge it again"][0])]:
        decided, = did[name]
        assert decided["topic"] == "frame.decided"
        assert decided["cause"] == [cause["id"]], name


@needs_chrome
def test_page_a_box_the_engine_kept_is_the_one_logged_afterwards(
        scanlogactions):
    out, _, _ = scanlogactions
    did = out["did"]
    dragged, = did["a drag out of the holder"]
    assert dragged["to"][1] == -60
    assert dragged["kept"] == out["engineBox2"] != out["pageBox2"]
    assert did["confirm the kept box"][0]["box"] == dragged["kept"]
    split, = did["split another frame"]
    assert set(split["before"]) == {"5"} and "2" not in split["after"]
    same, = did["a move to the same box"]
    assert same["changed"] is False and "refused" not in same
    unread, = did["a move whose box cannot be read"]
    assert unread["kept"] == "unknown" and "changed" not in unread
    split, = did["a split after a box that could not be read"]
    assert set(split["before"]) == {"5"}
    assert len(split["after"]) == 2 and "3" not in split["after"]
    decided, = did["skip the frame whose box could not be read"]
    assert decided["cause"] == [unread["id"]]


@needs_chrome
def test_page_a_split_leaves_a_line_when_its_frames_cannot_be_read(
        scanlogactions):
    did = scanlogactions[0]["did"]
    split, = did["a split whose frames cannot be read"]
    assert split["topic"] == "frame.split" and "changed" not in split
    assert split["after"] == "unknown" and len(split["frames"]) == 2
    merged, = did["merge that one"]
    assert merged["cause"] == [split["id"]]
    drawn, = did["a drawn frame that cannot be read"]
    assert (drawn["topic"], drawn["frame"]) == ("frame.added", 3)
    assert drawn["kept"] == "unknown" and "changed" not in drawn


@needs_chrome
def test_page_colour_and_turn_say_what_the_engine_took(scanlogactions):
    did = scanlogactions[0]["did"]
    one, = did["a refused colour"]
    assert (one["from"], one["to"]) == ([0, 0, 0, 0], [1, 0, 0, 0])
    assert one["changed"] is False and "nothing changed" in one["refused"]
    first, second = did["a refused colour and another at once"]
    assert first["refused"] and first["from"] == second["from"] == [0] * 4
    assert second["to"] == [2, 0, 0, 0] and "changed" not in second
    turned, = did["a refused turn"]
    assert (turned["from"], turned["to"]) == (0, 90)
    assert turned["changed"] is False and turned["refused"]
    refused, taken = did["a colour while the refused one is read back"]
    assert refused["refused"] and refused["from"] == [2, 0, 0, 0]
    assert (taken["from"], taken["to"]) == ([2, 0, 0, 0], [4, 0, 0, 0])
    refused, = did["a refused colour not read back"]
    assert refused["refused"] and refused["from"] == [4, 0, 0, 0]
    taken, = did["a colour after that"]
    assert (taken["from"], taken["to"]) == ([4, 0, 0, 0], [6, 0, 0, 0])


@needs_chrome
def test_page_a_value_being_read_is_logged_as_unknown(scanlogactions):
    did = scanlogactions[0]["did"]
    lines = did["colour while the print is read"]
    assert choices(lines) == [
        ("frame.colour", "unknown", "unknown"),
        ("frame.turned", "unknown", "unknown"),
        ("frame.named", "unknown", "four")]
    assert [x.get("step") for x in lines] == ["magenta +1", 90, None]
    assert [x["changed"] for x in lines] == [False] * 3


@needs_chrome
def test_page_an_action_not_taken_says_what_was_asked(scanlogactions):
    out, _, _ = scanlogactions
    did = out["did"]
    early, = did["reset before its settings load"]
    assert early["to"] == "reset" and out["resetThrew"] == ""
    key, reset = did["a colour key without JPEGs"]
    assert key["to"] == [7, 0, 0, 0] and reset["to"] == [0, 0, 0, 0]
    step, = did["no higher resolution"]
    assert (step["from"], step["to"]) == (99999, "higher")
    nameless, = did["a name with no frame"]
    assert nameless["to"] == "lost" and "frame" not in nameless
    picked, = did["a pick that fails"]
    assert (picked["from"], picked["to"]) == (1, 3)
    for line in (early, key, reset, step, nameless, picked):
        assert line["changed"] is False and "refused" not in line


@needs_chrome
def test_page_a_resolution_says_that_it_forces_fast(scanlogactions):
    did = scanlogactions[0]["did"]
    resolution, fast = did["a resolution that forces fast"]
    assert (resolution["topic"], resolution["to"]) == ("frame.resolution", 1220)
    assert (fast["topic"], fast["from"], fast["to"]) == \
        ("frame.fastest", False, True)
    assert fast["cause"] == [resolution["id"]]


@needs_chrome
def test_page_the_strip_is_logged_as_it_is_shown(scanlogactions):
    did = scanlogactions[0]["did"]
    plain, = did["strip as scanned"]
    assert (plain["from"], plain["to"]) == ("printed", "as scanned")
    refused, = did["strip printed, refused"]
    assert (refused["from"], refused["to"]) == ("as scanned", "printed")
    assert refused["changed"] is False and refused["refused"]
    again, = did["strip after the refusal"]
    assert again["from"] == again["to"] == "as scanned"
    assert again["changed"] is False
    printed, = did["strip printed"]
    assert (printed["from"], printed["to"]) == ("as scanned", "printed")
    assert "changed" not in printed


@needs_chrome
def test_page_taking_back_a_queued_frame_is_logged_once_it_is_known(
        scanlogactions):
    did = scanlogactions[0]["did"]
    skipped, undone = did["skip then undo a queued frame"]
    assert (skipped["from"], skipped["to"]) == ("confirmed", "skipped")
    assert undone["to"] == "pending" and "changed" not in undone
    assert undone["from"] == \
        ("skipped" if "changed" not in skipped else "confirmed")
    skipped, undone = did["skip then undo before the queue is free"]
    assert (skipped["from"], skipped["to"], skipped["changed"]) == \
        ("confirmed", "skipped", False)
    assert (undone["from"], undone["to"]) == ("confirmed", "pending")
    assert "changed" not in undone
    refused, = did["a refused take back"]
    assert (refused["from"], refused["to"]) == ("confirmed", "skipped")
    assert REFUSED_BY_THE_TEST in refused["refused"]
    assert refused["changed"] is False
    left, = did["a take back left while it is sent"]
    assert (left["from"], left["to"]) == ("confirmed", "skipped")
    assert left["changed"] is False
    assert left["dropped"] == scanlogactions[0]["takenBackTask"]
    assert not any("dropped" in line for line in (skipped, undone, refused))
    unread, = did["a decision whose queue read fails"]
    assert unread["topic"] == "frame.decided" and unread["to"] == "skipped"
    assert unread["refused"] and unread["changed"] is False


@needs_chrome
def test_page_refused_requests_are_logged_as_refused(scanlogactions):
    did = scanlogactions[0]["did"]
    refused_stop, stop = did["a refused stop, then a stop"]
    assert "refused" not in stop and "changed" not in stop
    for name, topic, lines in [
            ("a refused clear queue", "queue.cleared",
             did["a refused clear queue"]),
            ("a refused stop", "scan.stop", [refused_stop]),
            ("a refused preview again", "preview.again",
             did["a refused preview again"])]:
        line, = lines
        assert line["topic"] == topic
        assert REFUSED_BY_THE_TEST in line["refused"], name
        assert line["changed"] is False
    cleared, again = did["clear queue twice"]
    assert cleared["frames"] == [1] and "changed" not in cleared
    assert again["frames"] == [] and again["changed"] is False
    ended, = did["a stop of a task that had ended"]
    assert ended["changed"] is False and "refused" not in ended
    assert did["a refused clear queue"][0]["task"] == cleared["task"]


scanlogsliders = run_fixture("scanlogsliders", "scanlogsliders")


@needs_chrome
def test_page_a_drag_in_the_review_is_one_line(scanlogsliders):
    did = scanlogsliders[0]["did"]
    for name, kind, at in [("a colour drag", "colour", 0),
                           ("a tone drag", "tone", 1)]:
        line, = did[name]["lines"]
        reached = did[name]["values"][0][kind]
        assert reached[at] > 5 and reached.count(0) == 3
        assert choices([line]) == [("frame." + kind, NONE, reached)]
        assert (line["frame"], line["by"]) == (1, "pointer")
        assert "changed" not in line
    clicked, = did["a double-click"]["lines"]
    assert choices([clicked]) == [("frame.tone", [0, 100, 0, 0], NONE)]
    assert clicked["by"] == "pointer"
    back, = did["a drag back to where it began"]["lines"]
    assert choices([back]) == [("frame.tone", NONE, NONE)]
    assert back["changed"] is False and "refused" not in back
    first, second = did["two key presses on a slider"]["lines"]
    assert choices([first, second]) == [
        ("frame.tone", NONE, [0, 0, 0, 1]),
        ("frame.tone", [0, 0, 0, 1], [0, 0, 0, 2])]
    assert first["by"] == second["by"] == "key"


@needs_chrome
def test_page_no_drag_in_the_review_is_lost(scanlogsliders):
    did = scanlogsliders[0]["did"]
    cancelled, = did["a cancelled drag"]["lines"]
    assert choices([cancelled]) == [
        ("frame.tone", [0, 0, 0, 2], [9, 0, 0, 2])]
    cyan = did["a colour drag"]["values"][0]["colour"][0]
    lines = did["a colour key during a drag"]["lines"]
    assert choices(lines) == [
        ("frame.colour", [cyan, 0, 0, 0], [cyan, 5, 0, 0]),
        ("frame.colour", [cyan, 5, 0, 0], [cyan, 6, 0, 0]),
        ("frame.colour", [cyan, 6, 0, 0], [cyan, 9, 0, 0])]
    assert [x["by"] for x in lines] == ["pointer", "key", "pointer"]
    lines = did["another frame during a drag"]["lines"]
    assert choices(lines) == [
        ("frame.tone", [9, 0, 0, 2], [30, 0, 0, 2]),
        ("frame.tone", NONE, [7, 0, 0, 0])]
    assert [x["frame"] for x in lines] == [1, 2]
    hidden, = did["a page hidden during a drag"]["lines"]
    assert choices([hidden]) == [("frame.colour", NONE, [0, 0, 0, 6])]
    left, = did["the scan left during a drag"]["lines"]
    assert choices([left]) == [
        ("frame.colour", [0, 0, 0, 6], [0, 0, 4, 6])]


@needs_chrome
@pytest.mark.parametrize("name, before, after", [
    ("a drag begun while the print is read", 0, 6),
    ("a drag ended while the print is read", 6, 8)])
def test_page_a_drag_over_a_reading_of_the_print_says_what_was_made(
        scanlogsliders, name, before, after):
    case = scanlogsliders[0]["did"][name]
    line, = case["lines"]
    assert choices([line]) == [
        ("frame.tone", [before, 0, 0, 0], [after, 0, 0, 0])]
    assert case["values"][0]["tone"] == line["to"]
    assert not {"kept", "refused", "changed", "step"} & set(line)


@needs_chrome
@pytest.mark.parametrize("name, before, after, other", [
    ("the tab hidden during a drag", 8, 10, []),
    ("a paper chosen during a drag", 10, 15, ["paper.chosen"]),
    ("a film chosen during a drag", 15, 20, ["film.chosen"])])
def test_page_a_drag_left_held_in_the_review_is_logged(
        scanlogsliders, name, before, after, other):
    lines = scanlogsliders[0]["did"][name]["lines"]
    assert sorted(topics_of(lines)) == sorted([*other, "frame.tone"])
    assert choices([the_one(lines, "frame.tone")]) == [
        ("frame.tone", [before, 0, 0, 0], [after, 0, 0, 0])]


@needs_chrome
def test_page_a_refused_drag_says_what_the_engine_kept(scanlogsliders):
    did = scanlogsliders[0]["did"]
    refused, = did["a refused drag"]["lines"]
    assert choices([refused]) == [
        ("frame.tone", [30, 0, 0, 2], [44, 0, 0, 2])]
    assert refused["changed"] is False
    assert "nothing changed" in refused["refused"]
    last, = did["a drag whose last step is refused"]["lines"]
    assert choices([last]) == [("frame.tone", [30, 0, 0, 2], [70, 0, 0, 2])]
    assert last["refused"] and last["kept"] == [60, 0, 0, 2]
    assert "changed" not in last
    way, = did["a drag with a refused step on the way"]["lines"]
    assert choices([way]) == [("frame.tone", [60, 0, 0, 2], [63, 0, 0, 2])]
    assert "refused" not in way and "kept" not in way
    lines = did["a drag while the print is read"]["lines"]
    assert choices(lines) == [("frame.colour", "unknown", "unknown"),
                              ("frame.tone", "unknown", "unknown")]
    assert [x["step"] for x in lines] == ["cyan to 12", "whites to -3"]
    assert [x["changed"] for x in lines] == [False, False]


@needs_chrome
def test_page_a_reset_logs_the_colour_and_the_tone_it_changed(scanlogsliders):
    did = scanlogsliders[0]["did"]
    nothing, = did["reset of a frame at 0"]["lines"]
    assert choices([nothing]) == [("frame.colour", NONE, NONE)]
    assert nothing["changed"] is False
    colour, tone = did["a reset of both"]["lines"]
    assert (colour["topic"], colour["to"]) == ("frame.colour", NONE)
    assert colour["from"][1] == 9 and "changed" not in colour
    assert choices([tone]) == [("frame.tone", [63, 0, 0, 2], NONE)]
    alone, = did["a reset of the tone alone"]["lines"]
    assert choices([alone]) == [("frame.tone", [1, 2, 3, 4], NONE)]


@needs_chrome
def test_page_an_action_stays_with_the_scan_it_was_taken_in(scanlogactions):
    out, _, _ = scanlogactions
    assert out["inTheSecond"] == []
    before = out["stateAtTheLeave"]
    left = {line["topic"]: line for line in out["leftBehind"]}
    assert len(left) == len(out["leftBehind"]) == 5
    assert left["frame.decided"]["changed"] is False
    assert left["frame.decided"]["from"] == before["dec"]
    assert left["film.chosen"]["from"] == before["film"]
    assert left["frame.named"]["from"] == before["name"]
    assert left["frame.colour"]["from"] == before["cmyd"]
    moved = left["frame.moved"]
    assert moved["frame"] == 1 and moved["kept"] == "unknown"
    assert "changed" not in moved
    reopened, = out["did"]["a decision waiting while its scan is reopened"]
    assert reopened["frame"] == 1 and "changed" not in reopened


FRAME_2_Y_UM = 39598
SINGLE_PASS_CROPS = answer_crops_with_amplitudes({1: 300, 2: 400, 3: 300})
singlepass = run_fixture("singlepass", "singlepass", rule=SINGLE_PASS_CROPS)
singlepassreload = run_fixture("singlepassreload", "singlepassreload",
                               rule=SINGLE_PASS_CROPS)


@needs_chrome
def test_page_single_pass_tick_is_off_and_kept_once_pressed(singlepass):
    out, _, _ = singlepass
    first = out["tickAtFirst"]
    assert (first["pressed"], first["stored"]) == ("false", None)
    assert first["isInSettings"]
    assert first["section"] == [
        ["H2", "Experimental features"],
        ["BUTTON", "Single-pass multi-frame scanning"]]
    assert first["title"] == ""
    for later in (out["tickPressed"], out["tickAfterTheReload"]):
        assert (later["pressed"], later["stored"]) == ("true", "1")
    assert (out["tickAtTheEnd"]["pressed"],
            out["tickAtTheEnd"]["stored"]) == ("false", None)


@needs_chrome
def test_page_asks_for_a_single_pass_until_the_tick_is_taken_away(singlepass):
    out, _, _ = singlepass
    one, two, three = out["tasksPosted"]
    first = out["tasks"][0]["id"]
    assert [t["frames"] for t in (one, two, three)] == [[1], [2], [3]]
    assert one["single_pass"] is True and "calibration" not in one
    assert two["single_pass"] is True and two["calibration"] == first
    assert "single_pass" not in three and "calibration" not in three
    assert (len(one["focus"]["sweep"]), len(three["focus"]["sweep"])) == (3, 2)
    assert out["tasksOpenAtEachPost"] == [0, 0, 0]


def spool_part_of_the_frame(out, key):
    parts, ended = crop_parts_and_ended(opfs_bytes(out, key))
    assert ended, key
    return parts


def check_frame_2_has_frame_1s_calibration(out):
    first = out["tasks"][0]["id"]
    one, two = (spool_part_of_the_frame(out, k) for k in ("win1", "win2"))
    assert "cal_lines=250\n" in one[1]["head"]
    assert "cal_lines=0\n" in two[1]["head"]
    assert "cal_task=%d\n" % first in one[1]["head"] + "\n"
    assert "cal_task=%d\n" % first in two[1]["head"] + "\n"
    assert len(one[1]["cal"]) > 0 and two[1]["cal"] == one[1]["cal"]


@needs_chrome
def test_page_gives_frame_2_the_calibration_of_frame_1(singlepass):
    out, _, _ = singlepass
    check_frame_2_has_frame_1s_calibration(out)
    three = spool_part_of_the_frame(out, "win3")
    assert "cal_task" not in three[1]["head"] and len(three[1]["cal"]) > 0


@needs_chrome
def test_page_gives_frame_2_the_calibration_after_a_reload(singlepassreload):
    out, _, _ = singlepassreload
    check_frame_2_has_frame_1s_calibration(out)


@needs_chrome
def test_page_reads_the_keys_of_a_shifted_scan_from_its_header(
        singlepassreload):
    out, _, _ = singlepassreload
    assert out["framesQueuedBeforeTheReload"] == [1]
    assert out["tasks"][-1]["body"]["window"]["y"] == FRAME_2_Y_UM + 500
    keys = out["keysOfFrame2"]
    assert "film_shift_mm" not in keys["focus"]

    def place(text):
        line, = [k for k in text.splitlines() if k.startswith("scan_frame=")]
        return [float(x) for x in line.split()[2:]]
    assert place(keys["fromItsHeader"]) == \
        pytest.approx(place(keys["queued"]), abs=0.02)


singlepassolder = run_fixture("singlepassolder", "singlepassolder",
                              rule=SINGLE_PASS_CROPS)
singlepassstop = run_fixture("singlepassstop", "singlepassstop",
                             rule=SINGLE_PASS_CROPS, gate="window")
singlepasscancel = run_fixture("singlepasscancel", "singlepasscancel",
                               rule=SINGLE_PASS_CROPS, gate="window")
singlepassfails = run_fixture("singlepassfails", "singlepassfails",
                              rule=SINGLE_PASS_CROPS, gate="window",
                              gate_at=0.05)
singlepassjoined = run_fixture("singlepassjoined", "singlepassjoined",
                               rule=SINGLE_PASS_CROPS, gate="window")


@needs_chrome
def test_page_an_older_calibration_replayed_keeps_the_newer_one(
        singlepassolder):
    out, _, _ = singlepassolder
    assert out["keptFirst"] == out["first"] and out["isReplayed"]
    assert out["keptAfterTheReplay"] == out["first"] + 5


@needs_chrome
def test_page_stop_in_a_single_pass_stops_the_frames_after_it(singlepassstop):
    out, _, _ = singlepassstop
    assert out["stopped"] == {"tasks": [[1]], "states": ["retry"] * 3,
                              "posted": [[1], [2]]}


@needs_chrome
def test_page_cancel_in_a_single_pass_leaves_the_frames_to_the_user(
        singlepasscancel):
    out, _, _ = singlepasscancel
    assert out["said"] == "scan not started: its frames to retry (Confirm)"
    assert out["cancelled"] == {"tasks": [[1]],
                                "states": ["done", "retry", "retry"],
                                "posted": [[1]]}
    assert out["confirmedAgain"] == {"tasks": [[1], [2]],
                                     "states": ["done", "done", "retry"],
                                     "posted": [[1], [2]]}


@needs_chrome
def test_page_a_single_pass_frame_that_ends_early_starts_no_other_unsaid(
        singlepassfails):
    out, _, _ = singlepassfails
    assert out["failed"]["posted"] == [[1]]
    assert out["toast"] == "starting the scan of 2 frames \u2026"


@needs_chrome
def test_page_measures_no_film_shift_from_the_middle_of_a_frame(
        singlepassjoined):
    out, _, _ = singlepassjoined
    assert out["linesBefore"] > 0
    assert out["measured"] == 1


@needs_chrome
def test_page_without_the_tick_asks_for_no_single_pass(full):
    _, out, _, _ = full
    assert out["tasksPosted"]
    assert not [t for t in out["tasksPosted"]
                if "single_pass" in t or "calibration" in t]
