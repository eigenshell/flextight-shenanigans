# SPDX-License-Identifier: GPL-2.0-or-later
import base64
import hashlib
import itertools
import json
import math
import os
import re
import shutil
import signal
import socket
import ssl
import statistics
import struct
import subprocess
import sys
import time
import urllib.error
import urllib.parse
import urllib.request
from pathlib import Path

import pytest

from tests.conftest import run_make

ROOT = Path(__file__).resolve().parent.parent
SRC = ROOT / "sancho" / "posix"
FIX = ROOT / "tests" / "fixtures" / "ftwebd"
pytestmark = pytest.mark.skipif(
    shutil.which("make") is None or shutil.which("cc") is None or
    sys.platform == "win32", reason="needs make, a C compiler and POSIX")

FLEXCOLOR_SHUTDOWN_SET_WINDOW_AS_LOGGED = ("0 80 84 24000000000000540000 "
        "000000000000004c00000225510000000000000000000000000000000000"
        "00000000000000000000000000000000000000000001000200010006b731"
        "000da8e400005fb40000000200001e0001010000000000b4")
SCANNER_READY_POLL_AS_LOGGED = "0 40 2 df0000000200"
SHORT_SESSION_ALIVE_MS = 600
QUICK_WINDOW = {"x": 5000, "y": 5000, "w": 2000, "h": 1000, "ppi": 1000, "bin": 0}
PREVIEW_LINES_WITH_BARCODE_LEAD = 4795 + 658
TASK_RING_EVENTS = 64
QUEUE_SLOTS = 32
STRIPS_WITH_TASKS_MOST = 8
SET_WINDOW_RESOLUTION_AT = 10
SET_WINDOW_FIRST_LINE_AT = 18
SET_WINDOW_LINES_AT = 26
SET_WINDOW_DRUM_POSITION_AT = 64
CALIBRATION_TOTAL_HEX_THAT_SKIPS_CALIBRATION = "000a"
CROP = {"x": 5000, "y": 5000, "w": 2000, "h": 500}
SYNTHETIC_MICROCODE_ON_THE_FAKES_LIST = bytes(
    (((i * 7 + 3) ^ (i >> 8)) & 0xff) for i in range(65536))


@pytest.fixture(scope="module")
def binary():
    r = run_make("-C", SRC, "ftwebd_simulated")
    assert r.returncode == 0, r.stdout + r.stderr
    return SRC / "ftwebd_simulated"


def fake_line_after_its_stale_or_lead_marker_byte(line):
    return line[1:]


def set_window_field_hex(set_window_hex, byte_offset):
    return set_window_hex[byte_offset * 2:(byte_offset + 4) * 2]


def tls_context_taking_self_signed_certificate():
    ctx = ssl.create_default_context()
    ctx.check_hostname = False
    ctx.verify_mode = ssl.CERT_NONE
    return ctx


class Server:

    def __init__(self, binary, cwd, args=(), devs="micro-scan", env=None,
                 alive_ms=SHORT_SESSION_ALIVE_MS, ack_each_record_as_pushed=False,
                 now_s=time.monotonic):
        self.cwd = Path(cwd)
        self.now_s = now_s
        self.log = self.cwd / "cdb.log"
        env = dict(os.environ, FTIO_FAKE_DEVS=devs,
                   FTIO_FAKE_LOG=str(self.log), **(env or {}))
        env.setdefault("FTIO_FAKE_IMAGE", "")
        if ack_each_record_as_pushed:
            env.setdefault("FTWEBD_SIMULATED_AUTO_ACK", "1")
        self.token = ""
        self.scheme = "https" if "--tls" in [str(a) for a in args] \
            else "http"
        self.out = open(self.cwd / "ftwebd.out", "wb")
        self.p = subprocess.Popen(
            [str(binary), "--port", "0",
             "--www", str(ROOT / "quixote" / "www"),
             "--session-alive-ms", str(alive_ms), *map(str, args)],
            cwd=self.cwd, env=env, stdout=self.out, stderr=subprocess.STDOUT)
        self.port = self.port_it_bound()

    def port_it_bound(self):
        bound = re.compile(r"^ftwebd: https?://.*:(\d+)/$", re.M)
        t0 = self.now_s()
        while self.now_s() - t0 < 10:
            m = bound.search(self.output())
            if m:
                return int(m.group(1))
            if self.p.poll() is not None:
                self.out.close()
                raise RuntimeError("ftwebd exited: " + self.output())
            time.sleep(0.02)
        raise RuntimeError("ftwebd did not start")

    def output(self):
        return (self.cwd / "ftwebd.out").read_text(errors="replace")

    def req(self, method, path, body=None, raw=False, token=None,
            headers=None):
        data = None
        if isinstance(body, dict):
            data = json.dumps(body).encode()
        elif isinstance(body, str):
            data = body.encode()
        elif isinstance(body, bytes):
            data = body
        r = urllib.request.Request("%s://127.0.0.1:%d%s"
                                   % (self.scheme, self.port, path),
                                   data=data, method=method)
        token = self.token if token is None else token
        if token:
            r.add_header("X-Scanner-Token", token)
        for k, v in (headers or {}).items():
            r.add_header(k, v)
        try:
            with urllib.request.urlopen(
                    r, timeout=10,
                    context=tls_context_taking_self_signed_certificate() if self.scheme == "https"
                    else None) as f:
                code, text = f.status, f.read()
        except urllib.error.HTTPError as e:
            code, text = e.code, e.read()
        return code, text if raw else json.loads(text)

    def claim(self, force=False):
        code, b = self.req("POST", "/api/session" + ("?force=1" if force
                                                      else ""), token="")
        assert code == 200, b
        self.token = b["token"]
        return b

    def add(self, task, code=202):
        c, b = self.req("POST", "/api/tasks", task)
        assert c == code, b
        return b.get("id")

    def tasks(self):
        return self.req("GET", "/api/tasks", token="")[1]

    def task(self, tid):
        return next(t for t in self.tasks()["tasks"] if t["id"] == tid)

    def wait(self, tid, states=("done", "failed", "stopped"), secs=20):
        t0 = time.time()
        while time.time() - t0 < secs:
            t = self.task(tid)
            if t["state"] in states:
                return t
            time.sleep(0.02)
        raise RuntimeError("task %d stayed %s" % (tid, self.task(tid)))

    def wait_for(self, ok, secs=10):
        t0 = time.time()
        while time.time() - t0 < secs:
            v = ok()
            if v:
                return v
            time.sleep(0.02)
        raise RuntimeError("never happened")

    def cdb(self):
        return self.log.read_text().splitlines() if self.log.exists() else []

    def __enter__(self):
        return self

    def __exit__(self, *exception):
        self.close()

    def close(self):
        if self.p.poll() is None:
            self.p.kill()
        self.p.wait()
        self.out.close()


def fake(binary, cwd, **kw):
    kw.setdefault("ack_each_record_as_pushed", True)
    return Server(binary, cwd, **kw)


def preview(name="pv", strip="a", then="home", holder="24x217"):
    return {"strip": strip, "kind": "preview", "name": name, "then": then,
            "holder": holder}


def scan_task(name="w01", strip="a", offset=0, then="home", frames=(3, 4),
          window=QUICK_WINDOW, holder="24x217"):
    return {"strip": strip, "kind": "scan", "name": name, "window": window,
            "focus": {"offset": offset}, "frames": list(frames),
            "then": then, "holder": holder}


def sweep(name="w01", strip="a", offsets=(-500, 0, 500), then="home",
          holder="24x217"):
    return {"strip": strip, "kind": "scan", "name": name, "window": QUICK_WINDOW,
            "focus": {"sweep": list(offsets), "crop": CROP},
            "frames": [2], "then": then, "holder": holder}


def has_the_first_open_sent_its_inquiry(s):
    return len(s.cdb()) > 0


@pytest.fixture
def srv(binary, tmp_path):
    s = fake(binary, tmp_path)
    s.wait_for(lambda: has_the_first_open_sent_its_inquiry(s))
    yield s
    s.close()


@pytest.fixture
def ctl(srv):
    srv.claim()
    return srv


class EventStream:

    def __init__(self, s, query=""):
        self.c = socket.create_connection(("127.0.0.1", s.port), 5)
        self.c.sendall(b"GET /api/tasks/events%s HTTP/1.1\r\n\r\n"
                       % query.encode())
        self.buf = b""
        self.c.settimeout(0.2)
        head = self.read_until(b"\r\n\r\n")
        assert head.startswith(b"HTTP/1.1 200 "), head
        assert b"Content-Type: text/event-stream" in head

    def read_until(self, mark, secs=10):
        t0 = time.time()
        while mark not in self.buf:
            if time.time() - t0 > secs:
                raise RuntimeError("no %r in %r" % (mark, self.buf[-300:]))
            try:
                d = self.c.recv(65536)
            except socket.timeout:
                continue
            if not d:
                raise RuntimeError("stream closed")
            self.buf += d
        head, _, self.buf = self.buf.partition(mark)
        return head

    def event(self, secs=10):
        t_end = time.time() + secs
        while True:
            left = t_end - time.time()
            if left <= 0:
                raise RuntimeError("no event in %g s" % secs)
            block = self.read_until(b"\n\n", left).decode()
            if block.startswith(":"):
                continue
            f = dict(l.split(": ", 1) for l in block.split("\n"))
            return int(f["id"]), f["event"], json.loads(f["data"])

    def until(self, ok, secs=10):
        seen = []
        t0 = time.time()
        while time.time() - t0 < secs:
            e = self.event(max(0.01, secs - (time.time() - t0)))
            seen.append(e)
            if ok(e):
                return seen
        raise RuntimeError("not seen")

    def set_linger_zero_so_close_sends_rst(self):
        self.c.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER,
                          struct.pack("ii", 1, 0))

    def close(self, reset=False):
        if reset:
            self.set_linger_zero_so_close_sends_rst()
        self.c.close()


def controller_stream_keeping_the_session_alive(s):
    return EventStream(s, "?token=" + s.token)


HEADER, CAL, FAUL, IMAGE, END, ERROR = 1, 2, 3, 4, 5, 6

WEBSOCKET_ACCEPT_GUID_RFC_6455 = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11"
CLOSE_NORMAL, CLOSE_PROTOCOL, CLOSE_UNSUPPORTED, CLOSE_TOO_BIG = \
    1000, 1002, 1003, 1009
CLOSE_REPLACED, CLOSE_BAD, CLOSE_NO_TOKEN, CLOSE_NOT_CONTROLLER = \
    4000, 4400, 4401, 4403
CLOSE_NO_TASK, CLOSE_GONE, CLOSE_BUSY = 4404, 4410, 4503


class DataSocket:

    def __init__(self, s, token=None, hello=True, tls=False):
        self.c = socket.create_connection(("127.0.0.1", s.port), 5)
        if tls:
            self.c = tls_context_taking_self_signed_certificate().wrap_socket(self.c,
                                            server_hostname="127.0.0.1")
        key = base64.b64encode(os.urandom(16)).decode()
        self.c.sendall(("GET /api/data HTTP/1.1\r\nHost: 127.0.0.1\r\n"
                        "Upgrade: websocket\r\nConnection: Upgrade\r\n"
                        "Sec-WebSocket-Key: %s\r\n"
                        "Sec-WebSocket-Version: 13\r\n\r\n" % key).encode())
        self.c.settimeout(0.2)
        self.received = bytearray()
        self.unread_at = 0
        self.eof = False
        self.close_code_and_reason = None
        self.pings_heard = 0
        self.answer_pings = True
        head = self.take_until(b"\r\n\r\n")
        self.status = int(head.split()[1])
        self.head = head
        if self.status != 101:
            return
        want = base64.b64encode(hashlib.sha1(
            (key + WEBSOCKET_ACCEPT_GUID_RFC_6455).encode()).digest())
        assert b"Sec-WebSocket-Accept: " + want in head, head
        if hello:
            self.text("hello " + (s.token if token is None else token))

    def fill(self, secs):
        t0 = time.time()
        while time.time() - t0 < secs:
            try:
                d = self.c.recv(1 << 20)
            except socket.timeout:
                continue
            except (ssl.SSLError, OSError):
                d = b""
            if not d:
                self.eof = True
            self.received += d
            return d
        return None

    def take_until(self, mark, secs=10):
        t0 = time.time()
        while self.received.find(mark, self.unread_at) < 0:
            if time.time() - t0 > secs or self.fill(secs) == b"":
                raise RuntimeError("no %r in %r" % (mark, self.received[-300:]))
        end = self.received.find(mark, self.unread_at)
        head = bytes(self.received[self.unread_at:end])
        self.unread_at = end + len(mark)
        return head

    def send_frame(self, op, payload, mask=True, fin=True):
        n = len(payload)
        first = (0x80 if fin else 0) | op
        bit = 0x80 if mask else 0
        if n < 126:
            head = struct.pack(">BB", first, bit | n)
        elif n < 65536:
            head = struct.pack(">BBH", first, bit | 126, n)
        else:
            head = struct.pack(">BBQ", first, bit | 127, n)
        if mask:
            key = os.urandom(4)
            payload = bytes(b ^ key[i % 4] for i, b in enumerate(payload))
            head += key
        self.c.sendall(head + payload)

    def text(self, t):
        self.send_frame(1, t.encode())

    def open(self, tid, frm=0):
        self.text("open %d %d" % (tid, frm))

    def ack(self, tid, n):
        self.text("ack %d %d" % (tid, n))

    def parse_one_whole_frame(self):
        b, o = self.received, self.unread_at
        if len(b) - o < 2:
            return None
        n, at = b[o + 1] & 0x7F, o + 2
        if n == 126:
            if len(b) - o < 4:
                return None
            n, at = struct.unpack_from(">H", b, o + 2)[0], o + 4
        elif n == 127:
            if len(b) - o < 10:
                return None
            n, at = struct.unpack_from(">Q", b, o + 2)[0], o + 10
        if len(b) < at + n:
            return None
        assert not b[o + 1] & 0x80, "a server frame is not masked"
        assert b[o] & 0x80, "Sancho sends no fragments"
        op, payload = b[o] & 0x0F, bytes(b[at:at + n])
        self.unread_at = at + n
        if self.unread_at > 1 << 20:
            del self.received[:self.unread_at]
            self.unread_at = 0
        return op, payload

    def frame(self, secs=10):
        t_end = time.time() + secs
        while True:
            f = self.parse_one_whole_frame()
            if f is not None:
                return f
            if self.eof:
                return None
            if time.time() > t_end:
                raise RuntimeError("no frame")
            self.fill(0.2)

    def record(self, secs=10):
        t_end = time.time() + secs
        while True:
            f = self.frame(max(0.0, t_end - time.time()))
            if f is None:
                return None
            op, p = f
            if op == 2:
                kind, index, length = struct.unpack("<BII", p[:9])
                assert len(p) == 9 + length
                return kind, index, p[9:]
            if op == 9:
                self.pings_heard += 1
                if self.answer_pings:
                    self.send_frame(10, p)
            elif op == 8:
                code = struct.unpack(">H", p[:2])[0] if len(p) >= 2 else None
                self.close_code_and_reason = (code, p[2:].decode())
                return None
            else:
                assert op == 10, op

    def no_record_for(self, secs):
        try:
            self.record(secs)
        except RuntimeError:
            return True
        return False

    def close_code(self, secs=10):
        while self.record(secs) is not None:
            pass
        return self.close_code_and_reason[0] if self.close_code_and_reason else None

    def closing_handshake(self):
        self.send_frame(8, struct.pack(">H", CLOSE_NORMAL))
        assert self.close_code(5) == CLOSE_NORMAL
        self.c.close()

    def close(self):
        self.c.close()


def is_last_record_of_task(r):
    if r[0] == ERROR:
        return True
    m = re.match(rb"crop=(\d+)", r[2])
    return r[0] == END and (m is None or int(m.group(1)) == 0)


def sock_all(s, tid, frm=0, ack_every=16, secs=60, tls=False):
    d = DataSocket(s, tls=tls)
    assert d.status == 101, d.head
    d.open(tid, frm)
    got = []
    t_end = time.time() + secs
    while True:
        assert time.time() < t_end, "the task never ended"
        r = d.record(secs)
        assert r is not None, d.close_code_and_reason
        got.append(r)
        if len(got) % ack_every == 0 or is_last_record_of_task(r):
            d.ack(tid, r[1] + 1)
        if is_last_record_of_task(r):
            break
    d.closing_handshake()
    return got


def text(payload):
    return payload.decode()


def keys(payload):
    return dict(l.split("=", 1) for l in text(payload).splitlines())


def logged_set_window_data_hex(s):
    return [l.split()[-1] for l in s.log.read_text().splitlines()
            if l.split()[3].startswith("24")]


def records_per_scan(records):
    out = {}
    cur = None
    for kind, index, payload in records:
        if kind == HEADER:
            cur = {"header": keys(payload), "faul": None, "cal": [],
                   "image": [], "end": None, "first": index}
            out[int(cur["header"]["crop"])] = cur
        elif kind == FAUL:
            assert cur["faul"] is None and index == cur["first"] + 1
            cur["faul"] = payload
        elif kind == CAL:
            assert index == cur["first"] + 2 + len(cur["cal"])
            cur["cal"].append(payload)
        elif kind == IMAGE:
            base = int(cur["header"]["image_base"])
            assert index - base == len(cur["image"])
            cur["image"].append(payload)
        elif kind == END:
            cur["end"] = keys(payload.replace(b" ", b"\n"))
        else:
            raise AssertionError("unexpected record %r" % ((kind, index),))
    return out


def scan_as_ft_files(scan):
    h = scan["header"]
    txt = "".join("%s=%s\n" % (k, h[k] if k != "kept" else scan["end"]["kept"])
                  for k in ("preset", "ppi", "px", "x", "lines", "y", "bin",
                            "blklen", "kept", "cal_lines", "ccd", "optic",
                            "lamp"))
    return {".raw": b"".join(scan["image"]), ".raw.cal": b"".join(scan["cal"]),
            ".raw.faul": scan["faul"], ".raw.txt": txt.encode()}


def assert_sancho_keeps_no_scan_file(s):
    assert not (s.cwd / "strips").exists()
    assert not (s.cwd / "ledger.txt").exists()
    assert not list(s.cwd.rglob("*.raw*"))


def scan_label_fnv1a_32(text):
    h = 0x811C9DC5
    for byte in text.encode():
        h = ((h ^ byte) * 0x01000193) & 0xFFFFFFFF
    return h


def ledger_as_viewer(s):
    code, body = s.req("GET", "/api/ledger", token="")
    assert code == 200, body
    return body


def server_keeping_data_until_acked(binary, tmp_path, **kw):
    s = Server(binary, tmp_path, ack_each_record_as_pushed=False, alive_ms=5000, **kw)
    s.claim()
    return s


PAGE_LAG_FAILS_THE_SCAN_WITHIN_S = 4
LONGER_THAN_THE_SCANNER_EVER_WAITS_FOR_THE_PAGE_S = 2.5


def test_data_a_page_that_stops_acking_mid_scan_fails_the_scan(
        binary, tmp_path):
    s = server_keeping_data_until_acked(binary, tmp_path)
    try:
        tid = s.add(scan_task(window=dict(QUICK_WINDOW, w=20000, h=4000)))
        d = DataSocket(s)
        d.open(tid)
        got = []
        while not got or got[-1][0] != IMAGE:
            r = d.record()
            assert r is not None, d.close_code_and_reason
            got.append(r)
            d.ack(tid, r[1] + 1)
        stopped_acking = time.time()
        s.wait_for(lambda: "the page let the scanner wait" in s.output(),
                   secs=PAGE_LAG_FAILS_THE_SCAN_WITHIN_S + 1)
        assert time.time() - stopped_acking < PAGE_LAG_FAILS_THE_SCAN_WITHIN_S
        assert re.search(r"^ftwebd: data: the page let the scanner wait "
                         r"(1000|2000) ms at record \d+: failing this scan now",
                         s.output(), re.M), s.output()[-2000:]
        while not is_last_record_of_task(got[-1]):
            r = d.record()
            assert r is not None, d.close_code_and_reason
            got.append(r)
            d.ack(tid, r[1] + 1)
        assert got[-1][0] == ERROR
        assert text(got[-1][2]).startswith(
            "crop 0: this computer fell behind the scanner: this scan failed")
        d.close()
        t = s.wait(tid)
        fell_behind = "this computer fell behind the scanner"
        assert (t["state"], t["reason"]) == ("failed", fell_behind), t
        output = s.output()
        after_failure = output[output.index("failing this scan now"):]
        assert "progress lines" not in after_failure, after_failure[-2000:]
        assert [(r["id"], r["result"], r["reason"], r["whole"])
                for r in ledger_as_viewer(s)] == [
            (tid, "failed", fell_behind, False)]
    finally:
        s.close()


def test_data_the_simulated_scanner_waits_by_the_page_clock_it_is_given(
        binary, tmp_path):
    clock = tmp_path / "page_clock"
    record = struct.Struct("=QQ")
    clock.write_bytes(record.pack(0, 0))
    s = server_keeping_data_until_acked(
        binary, tmp_path, env={"FTWEBD_SIMULATED_PAGE_CLOCK": str(clock)})
    try:
        tid = s.add(scan_task(window=dict(QUICK_WINDOW, w=20000, h=4000)))
        d = DataSocket(s)
        d.open(tid)
        s.wait_for(lambda: s.task(tid)["state"] == "running")
        time.sleep(LONGER_THAN_THE_SCANNER_EVER_WAITS_FOR_THE_PAGE_S)
        assert "the page let the scanner wait" not in s.output()
        page_ms = itertools.count(2100, 2100)

        def fell_behind_once_the_page_clock_goes_on():
            with open(clock, "ab") as f:
                f.write(record.pack(0, next(page_ms)))
            assert s.req("GET", "/api/tasks")[0] == 200
            return "the page let the scanner wait" in s.output()
        s.wait_for(fell_behind_once_the_page_clock_goes_on)
        d.close()
        assert s.wait(tid)["state"] == "failed"
    finally:
        s.close()


def sqrt1(sample, offset=0):
    above = min(max(sample - offset, 0), 16383)
    return min(255, math.floor(255 * math.sqrt(above / 16383) + 0.5))


DARK_BAND_SHARE_OF_LEVEL_RANGE = 0.02


def dark_lines_by_level(cal):
    lines = [struct.unpack("<%dH" % (len(line) // 2), line) for line in cal]
    means = [sum(v) / len(v) for v in lines]
    low, high = min(means), max(means)
    band = low + (high - low) * DARK_BAND_SHARE_OF_LEVEL_RANGE
    return [v for v, mean in zip(lines, means) if mean <= band]


def dark_offsets(cal):
    lowest = [None] * 3
    for v in dark_lines_by_level(cal):
        for c in range(3):
            m = min(v[c::3])
            lowest[c] = m if lowest[c] is None else min(lowest[c], m)
    return [max(m - 8, 0) if m is not None else 0 for m in lowest]


def test_preview_image_lines_are_sqrt1(binary, tmp_path):
    per_line = 666 * 3
    samples = [(i * 37) % 16384 for i in range(5 * per_line)]
    samples[3], samples[4] = 40000, 65535
    image = tmp_path / "image.bin"
    image.write_bytes(struct.pack("<%dH" % len(samples), *samples))
    s = server_keeping_data_until_acked(binary, tmp_path, env={"FTIO_FAKE_IMAGE": str(image)})
    try:
        pv = s.add(preview(then="wait"))
        sc = records_per_scan(sock_all(s, pv))[0]
        assert s.wait(pv)["state"] == "done"
        h = sc["header"]
        assert (h["preset"], h["px"], h["blklen"], h["bits"],
                h["encoding"]) == ("preview", "666", "3996", "8", "sqrt1")
        assert len(sc["image"]) == 4795
        assert all(len(l) == 1998 for l in sc["image"])
        offsets = dark_offsets(sc["cal"])
        assert any(offsets), offsets
        want = [bytes(sqrt1(v, offsets[i % 3]) for i, v in
                      enumerate(samples[k * per_line:(k + 1) * per_line]))
                for k in range(5)]
        assert all(l in want for l in sc["image"])
        assert {want.index(l) for l in sc["image"]} == set(range(5))
        assert want[0][3:5] == b"\xff\xff"
        assert all(len(l) == 3996 for l in sc["cal"])
        assert len(sc["cal"]) == 250
        assert sc["faul"] == SIMULATED_FAULTY_TABLE
        sh = s.add(scan_task())
        hs = records_per_scan(sock_all(s, sh))[0]["header"]
        assert s.wait(sh)["state"] == "done"
        assert (hs["bits"], hs["encoding"]) == ("16", "linear")
    finally:
        s.close()


PHOTO_FRAME_COLOURS = [(230, 120, 60), (40, 90, 200)]
PHOTO_DENSEST_TRANSMISSION = 10 ** -3.0
PHOTO_WIDTH, PHOTO_HEIGHT = 36, 24
PREVIEW_PIXELS_PER_FRAME = 744 * 496


def film_transmission_of_a_photo_value(value):
    encoded = value / 255
    linear = encoded / 12.92 if encoded <= 0.04045 else \
        ((encoded + 0.055) / 1.055) ** 2.4
    return PHOTO_DENSEST_TRANSMISSION + \
        linear * (1 - PHOTO_DENSEST_TRANSMISSION)


def photo_frames_file(colours):
    out = b"VDF1" + struct.pack("<I", len(colours))
    out += struct.pack("<II", PHOTO_WIDTH, PHOTO_HEIGHT) * len(colours)
    for colour in colours:
        out += bytes(colour) * (PHOTO_WIDTH * PHOTO_HEIGHT)
    return out


def test_preview_of_photo_frames_shows_each_photo_in_its_frame(binary, tmp_path):
    frames = tmp_path / "frames.vdf"
    frames.write_bytes(photo_frames_file(PHOTO_FRAME_COLOURS))
    s = server_keeping_data_until_acked(binary, tmp_path, env={
        "FTIO_FAKE_FILM": "strip", "FTIO_FAKE_FILM_FRAMES": str(frames)})
    try:
        pv = s.add(preview(then="wait"))
        sc = records_per_scan(sock_all(s, pv))[0]
        assert s.wait(pv)["state"] == "done"
        offsets = dark_offsets(sc["cal"])
        counts = {}
        for line in sc["image"]:
            for at in range(0, len(line) - 2, 3):
                pixel = line[at:at + 3]
                counts[pixel] = counts.get(pixel, 0) + 1
        for colour in PHOTO_FRAME_COLOURS:
            want = [sqrt1(round(300 +
                              film_transmission_of_a_photo_value(v) * 4700),
                          offsets[c])
                    for c, v in enumerate(colour)]
            seen = sum(n for pixel, n in counts.items()
                       if all(abs(pixel[c] - want[c]) <= 1 for c in range(3)))
            assert seen > 0.9 * PREVIEW_PIXELS_PER_FRAME, (colour, want, seen)
    finally:
        s.close()


PHOTO_LINEAR16_COLOUR = (5, 60000, 900)


def film_transmission_of_a_linear16_value(value):
    return max(PHOTO_DENSEST_TRANSMISSION, value / 65535)


def linear16_photo_frames_file(colours):
    out = b"VDF2" + struct.pack("<I", len(colours))
    out += struct.pack("<II", PHOTO_WIDTH, PHOTO_HEIGHT) * len(colours)
    for colour in colours:
        out += struct.pack("<3H", *colour) * (PHOTO_WIDTH * PHOTO_HEIGHT)
    return out


def test_16_bit_photo_frames_below_the_densest_transmission_stay_at_it(
        binary, tmp_path):
    frames = tmp_path / "frames.vdf"
    frames.write_bytes(
        linear16_photo_frames_file([PHOTO_LINEAR16_COLOUR] * 6))
    s = server_keeping_data_until_acked(binary, tmp_path, env={
        "FTIO_FAKE_FILM": "strip", "FTIO_FAKE_FILM_FRAMES": str(frames)})
    try:
        sh = s.add(scan_task())
        sc = records_per_scan(sock_all(s, sh))[0]
        assert s.wait(sh)["state"] == "done"
        want = [round(300 + film_transmission_of_a_linear16_value(v) * 4700)
                for v in PHOTO_LINEAR16_COLOUR]
        assert want[0] == round(300 + PHOTO_DENSEST_TRANSMISSION * 4700)
        pixels = [struct.unpack_from("<3H", line, at) for line in sc["image"]
                  for at in range(0, len(line) - 5, 6)]
        seen = sum(all(abs(p[c] - want[c]) <= 1 for c in range(3))
                   for p in pixels)
        assert seen > 0.9 * len(pixels), (want, pixels[:4], seen)
    finally:
        s.close()


def test_data_search_calibrates_once(binary, tmp_path):
    s = server_keeping_data_until_acked(binary, tmp_path)
    try:
        tid = s.add(sweep())
        d = DataSocket(s)
        d.open(tid)
        got = []
        while not got or got[-1][0] != END or \
                not got[-1][2].startswith(b"crop=3 "):
            got.append(d.record())
            if len(got) % 16 == 0:
                d.ack(tid, got[-1][1] + 1)
        d.ack(tid, got[-1][1] + 1)
        s.wait(tid, ("waiting",))
        sc = records_per_scan(got)
        assert sorted(sc) == [1, 2, 3]
        assert len(sc[1]["cal"]) == 250
        assert sc[1]["header"]["cal_lines"] == "250"
        assert "cal_from" not in sc[1]["header"]
        for k in (2, 3):
            h = sc[k]["header"]
            assert sc[k]["cal"] == [] and h["cal_lines"] == "0"
            assert h["cal_from"] == "1"
            assert int(h["image_base"]) == sc[k]["first"] + 2
            assert len(sc[k]["image"]) == len(sc[1]["image"]) > 0
            assert [fake_line_after_its_stale_or_lead_marker_byte(l)
                    for l in sc[k]["image"]] == \
                [fake_line_after_its_stale_or_lead_marker_byte(l)
                 for l in sc[1]["image"]]
        d.closing_handshake()
        windows = logged_set_window_data_hex(s)
        scans_out = [w for w in windows if w[22 * 2:26 * 2] != "00000000"]
        ends = [w for w in windows if w[22 * 2:26 * 2] == "00000000"]
        assert [w[52 * 2:54 * 2] for w in scans_out[-3:]] == \
            ["00e6", CALIBRATION_TOTAL_HEX_THAT_SKIPS_CALIBRATION,
             CALIBRATION_TOTAL_HEX_THAT_SKIPS_CALIBRATION]
        assert {w[52 * 2:54 * 2] for w in ends} == {"00e6"}
    finally:
        s.close()


def test_data_stopped_task_sends_error(binary, tmp_path):
    s = server_keeping_data_until_acked(binary, tmp_path)
    try:
        tid = s.add(sweep())
        d = DataSocket(s)
        d.open(tid)
        got = []
        while not got or got[-1][0] != END or \
                not got[-1][2].startswith(b"crop=3 "):
            got.append(d.record())
            if len(got) % 16 == 0:
                d.ack(tid, got[-1][1] + 1)
        d.ack(tid, got[-1][1] + 1)
        s.wait(tid, ("waiting",))
        assert sorted(records_per_scan(got)) == [1, 2, 3]
        assert [r[1] for r in got] == list(range(len(got)))
        assert s.req("DELETE", "/api/tasks/%d" % tid)[1]["was"] == "stopping"
        r = d.record()
        assert r[0] == ERROR and r[1] == got[-1][1] + 1
        assert r[2] == b"stopped"
        d.ack(tid, r[1] + 1)
        assert d.no_record_for(0.5)
        d.closing_handshake()
        assert_sancho_keeps_no_scan_file(s)
    finally:
        s.close()


def test_socket_refusals(ctl):
    def refused(token, *frames):
        d = DataSocket(ctl, hello=False)
        assert d.status == 101
        if token is not None:
            d.text("hello " + token)
        for f in frames:
            f(d)
        code = d.close_code()
        d.close()
        return code
    assert refused(None, lambda d: d.open(1)) == CLOSE_NO_TOKEN
    assert refused("") == CLOSE_NO_TOKEN
    assert refused("0" * 32) == CLOSE_NOT_CONTROLLER
    t = ctl.token
    assert refused(t, lambda d: d.open(99)) == CLOSE_NO_TASK
    assert refused(t, lambda d: d.text("open 1 x")) == CLOSE_BAD
    assert refused(t, lambda d: d.text("open 1 4294967296")) == CLOSE_BAD
    assert refused(t, lambda d: d.text("zap")) == CLOSE_BAD
    assert refused(t, lambda d: d.text("hello " + t)) == CLOSE_BAD
    assert refused(t, lambda d: d.send_frame(2, b"x")) == CLOSE_UNSUPPORTED
    assert refused(t, lambda d: d.send_frame(1, b"ack 1 0", mask=False)) \
        == CLOSE_PROTOCOL
    assert refused(t, lambda d: d.send_frame(1, b"ack", fin=False)) \
        == CLOSE_PROTOCOL
    assert refused(t, lambda d: d.text("ack 1 " + "0" * 300)) \
        == CLOSE_TOO_BIG


def test_socket_from_zero_then_gone(binary, tmp_path):
    s = server_keeping_data_until_acked(binary, tmp_path)
    try:
        tid = s.add(scan_task())
        recs = sock_all(s, tid)
        assert s.wait(tid)["state"] == "done"
        assert [r[1] for r in recs] == list(range(len(recs)))
        sc = records_per_scan(recs)
        assert list(sc) == [0]
        assert len(sc[0]["cal"]) == 250 and len(sc[0]["image"]) == 39
        assert recs[-1][0] == END
        assert_sancho_keeps_no_scan_file(s)
        d = DataSocket(s)
        d.open(tid, len(recs))
        assert d.no_record_for(0.5)
        d.open(tid, 0)
        assert d.close_code() == CLOSE_GONE
        d.close()
    finally:
        s.close()


def test_socket_newer_takes_over_and_resumes(binary, tmp_path):
    s = server_keeping_data_until_acked(binary, tmp_path)
    try:
        tid = s.add(scan_task())
        first = DataSocket(s)
        first.open(tid)
        got = [first.record() for _ in range(100)]
        assert [r[1] for r in got] == list(range(100))
        first.ack(tid, 60)
        second = DataSocket(s)
        assert first.close_code() == CLOSE_REPLACED
        first.close()
        second.open(tid, 60)
        rest = []
        while not rest or not is_last_record_of_task(rest[-1]):
            r = second.record()
            assert r is not None, second.close_code_and_reason
            rest.append(r)
            if len(rest) % 16 == 0:
                second.ack(tid, r[1] + 1)
        assert [r[1] for r in rest] == list(range(60, 60 + len(rest)))
        whole = got[:60] + rest
        assert [r[1] for r in whole] == list(range(len(whole)))
        assert whole[-1][0] == END and len(records_per_scan(whole)[0]["image"]) == 39
        second.ack(tid, 4294967295)
        assert s.wait(tid)["state"] == "done"
        second.closing_handshake()
    finally:
        s.close()


def test_socket_full_ring_and_fast_reader(binary, tmp_path):
    s = server_keeping_data_until_acked(binary, tmp_path)
    try:
        pv = s.add(preview(then="wait"))
        recs = sock_all(s, pv, ack_every=1)
        assert s.wait(pv)["state"] == "done"
        assert len(records_per_scan(recs)[0]["image"]) == 4795
        m = re.search(r"data: scanner waited for the page (\d+)x, (\d+) ms "
                      r"in all, longest (\d+) ms", s.output())
        assert m, s.output()[-2000:]
        assert int(m.group(3)) < 250, m.group(0)
    finally:
        s.close()


def test_socket_ping_timeout(binary, tmp_path):
    s = server_keeping_data_until_acked(binary, tmp_path, args=("--socket-ping-ms", 200))
    try:
        quiet = DataSocket(s)
        quiet.answer_pings = False
        t0 = time.time()
        assert quiet.record(5) is None
        assert quiet.pings_heard >= 1 and quiet.close_code_and_reason is None
        assert time.time() - t0 < 2
        quiet.close()
        live = DataSocket(s)
        assert live.no_record_for(1.5)
        assert live.pings_heard >= 5
        live.closing_handshake()
    finally:
        s.close()


def test_socket_over_tls(binary, tmp_path):
    s = Server(binary, tmp_path, args=("--tls",), alive_ms=5000)
    try:
        s.claim()
        tid = s.add(scan_task())
        recs = sock_all(s, tid, tls=True)
        assert [r[1] for r in recs] == list(range(len(recs)))
        assert recs[-1][0] == END
        assert s.wait(tid)["state"] == "done"
    finally:
        s.close()


def leave_mid_answer_with_a_reset(s, tls=False):
    c = socket.socket()
    c.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 4096)
    c.connect(("127.0.0.1", s.port))
    if tls:
        c = tls_context_taking_self_signed_certificate().wrap_socket(c)
    c.sendall(b"GET /dust.bin HTTP/1.1\r\nHost: x\r\n\r\n")
    assert c.recv(1024).startswith(b"HTTP/1.1 200 ")
    c.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER, struct.pack("ii", 1, 0))
    c.close()


@pytest.mark.parametrize("args", [(), ("--tls",)], ids=["plain", "tls"])
def test_a_client_gone_mid_answer_leaves_ftwebd_serving(binary, tmp_path,
                                                         args):
    s = Server(binary, tmp_path, args=args)
    try:
        for _ in range(3):
            leave_mid_answer_with_a_reset(s, tls=bool(args))
        time.sleep(0.3)
        assert s.p.poll() is None, s.output()
        assert s.req("GET", "/api/tasks", token="")[0] == 200
    finally:
        s.close()


def start_tls_and_stop(binary, cwd):
    s = Server(binary, cwd, args=("--tls",))
    try:
        assert s.req("GET", "/api/status", token="")[0] == 200
        return s.output()
    finally:
        s.close()


TLS_RECORD = "sancho.tls"
TLS_RECORD_MAGIC = b"SCT2"
TLS_RECORD_KEY_LENGTH_AT = 4 + 8 + 32
TLS_LENGTH_BYTES = 2
OWNER_READ_AND_WRITE_ONLY = 0o600
NEW_CERTIFICATE = "a new TLS certificate"
ADDRESSES_FILE_ENV = "FTWEBD_SIMULATED_ADDRESSES"
TEST_NET_ADDRESS = "203.0.113.5"
REAL_SECONDS_FOR_THE_NEXT_NAMES_LOOK_AT_MOST = 10


def tls_record_key_and_certificate(record):
    at = TLS_RECORD_KEY_LENGTH_AT
    key_length = int.from_bytes(record[at:at + TLS_LENGTH_BYTES], "little")
    at += TLS_LENGTH_BYTES
    key = record[at:at + key_length]
    at += key_length
    certificate_length = int.from_bytes(record[at:at + TLS_LENGTH_BYTES],
                                        "little")
    at += TLS_LENGTH_BYTES
    return key, record[at:at + certificate_length]


def tls_record_with_the_key_of(record, other):
    _, certificate = tls_record_key_and_certificate(record)
    other_key, _ = tls_record_key_and_certificate(other)
    return (record[:TLS_RECORD_KEY_LENGTH_AT]
            + len(other_key).to_bytes(TLS_LENGTH_BYTES, "little") + other_key
            + len(certificate).to_bytes(TLS_LENGTH_BYTES, "little")
            + certificate)


def test_a_tls_pair_left_half_written_is_remade_at_start(binary, tmp_path):
    a, b = tmp_path / "a", tmp_path / "b"
    a.mkdir()
    b.mkdir()
    record = a / TLS_RECORD
    assert NEW_CERTIFICATE in start_tls_and_stop(binary, a)
    assert record.stat().st_mode & 0o777 == OWNER_READ_AND_WRITE_ONLY
    kept = record.read_bytes()
    assert kept.startswith(TLS_RECORD_MAGIC)
    assert NEW_CERTIFICATE not in start_tls_and_stop(binary, a)
    assert record.read_bytes() == kept
    record.write_bytes(kept[:len(kept) // 2])
    assert NEW_CERTIFICATE in start_tls_and_stop(binary, a)
    start_tls_and_stop(binary, b)
    other = (b / TLS_RECORD).read_bytes()
    record.write_bytes(tls_record_with_the_key_of(record.read_bytes(), other))
    assert NEW_CERTIFICATE in start_tls_and_stop(binary, a)
    assert (tls_record_key_and_certificate(record.read_bytes())[0]
            == tls_record_key_and_certificate(other)[0])
    record.unlink()
    assert NEW_CERTIFICATE in start_tls_and_stop(binary, a)


def give_the_addresses(path, addresses):
    written = path.with_suffix(".writing")
    written.write_text("".join(address + "\n" for address in addresses))
    written.replace(path)


def make_a_pem_pair_with_openssl(directory, names):
    alt_names = ",".join(
        ("IP:" if re.fullmatch(r"[0-9.]+", name) else "DNS:") + name
        for name in names)
    subprocess.run(
        ["openssl", "req", "-x509", "-newkey", "ec",
         "-pkeyopt", "ec_paramgen_curve:P-256", "-nodes",
         "-keyout", str(directory / "sancho.key"),
         "-out", str(directory / "sancho.crt"), "-days", "3650",
         "-subj", "/CN=Scanner", "-addext", "subjectAltName=" + alt_names,
         "-addext", "keyUsage=digitalSignature",
         "-addext", "extendedKeyUsage=serverAuth"],
        check=True, capture_output=True)


def served_certificate(s):
    with socket.create_connection(("127.0.0.1", s.port), 5) as raw:
        with tls_context_taking_self_signed_certificate().wrap_socket(
                raw) as c:
            return c.getpeercert(binary_form=True)


@pytest.mark.skipif(shutil.which("openssl") is None, reason="needs openssl")
def test_an_old_pem_pair_is_imported_and_kept(binary, tmp_path):
    names = ["localhost", "127.0.0.1"]
    addresses_file = tmp_path / "addresses.txt"
    give_the_addresses(addresses_file, ["127.0.0.1"])
    make_a_pem_pair_with_openssl(tmp_path, names)
    pem = (tmp_path / "sancho.crt").read_text()
    for _ in range(2):
        s = Server(binary, tmp_path, args=("--tls",),
                   env={ADDRESSES_FILE_ENV: str(addresses_file)})
        try:
            assert served_certificate(s) == ssl.PEM_cert_to_DER_cert(pem)
            assert NEW_CERTIFICATE not in s.output(), s.output()
        finally:
            s.close()
    assert (tmp_path / TLS_RECORD).exists()
    assert (tmp_path / "sancho.key").exists()
    assert (tmp_path / "sancho.crt").read_text() == pem


def test_a_new_address_remakes_the_certificate_at_the_next_look(binary,
                                                                 tmp_path):
    names = ["localhost", "127.0.0.1"]
    addresses_file = tmp_path / "addresses.txt"
    give_the_addresses(addresses_file, ["127.0.0.1"])
    s = Server(binary, tmp_path, args=("--tls",),
               env={ADDRESSES_FILE_ENV: str(addresses_file)})
    try:
        before = served_certificate(s)
        give_the_addresses(addresses_file, ["127.0.0.1", TEST_NET_ADDRESS])
        remade = "%s for %s" % (NEW_CERTIFICATE,
                                ", ".join(names + [TEST_NET_ADDRESS]))
        t0 = time.time()
        while remade not in s.output() and \
                time.time() - t0 < REAL_SECONDS_FOR_THE_NEXT_NAMES_LOOK_AT_MOST:
            time.sleep(0.05)
        assert remade in s.output(), s.output()
        after = served_certificate(s)
        address = socket.inet_aton(TEST_NET_ADDRESS)
        assert address not in before
        assert address in after
        assert s.req("GET", "/api/status", token="")[0] == 200
    finally:
        s.close()


def test_socket_hello_deadline_and_pending_cap(ctl):
    greeted = DataSocket(ctl)
    t0 = time.time()
    a, b = DataSocket(ctl, hello=False), DataSocket(ctl, hello=False)
    assert a.status == 101 and b.status == 101
    third = DataSocket(ctl, hello=False)
    assert third.status == 503, third.head
    third.close()
    assert a.close_code(10) == CLOSE_NO_TOKEN
    assert 4.5 < time.time() - t0 < 7
    assert b.close_code(2) == CLOSE_NO_TOKEN
    a.close()
    b.close()
    d = DataSocket(ctl, hello=False)
    assert d.status == 101
    greeted.closing_handshake()
    d.text("hello " + ctl.token)
    d.closing_handshake()


def test_boot_id_across_a_restart(binary, tmp_path):
    s = fake(binary, tmp_path)
    try:
        s.claim()
        s.wait(s.add(preview()))
        snap = s.req("GET", "/api/tasks")[1]
        first = snap["boot"]
        st = EventStream(s)
        evs = [st.event(), st.event()]
        assert {e[2]["boot"] for e in evs} == {first}
        st.close()
        old_rev = snap["rev"]
    finally:
        s.close()
    s = fake(binary, tmp_path)
    try:
        snap = s.req("GET", "/api/tasks")[1]
        assert snap["boot"] != first and snap["rev"] < old_rev
        c = socket.create_connection(("127.0.0.1", s.port), 5)
        c.sendall(b"GET /api/tasks/events HTTP/1.1\r\n"
                  b"Last-Event-ID: %d\r\n\r\n" % old_rev)
        c.settimeout(5)
        data = b""
        while data.partition(b"\r\n\r\n")[2].count(b"\n\n") < 2:
            d = c.recv(65536)
            assert d, data
            data += d
        c.close()
        body = data.partition(b"\r\n\r\n")[2].decode()
        boots = {json.loads(l[6:])["boot"] for l in body.split("\n")
                 if l.startswith("data: ")}
        assert boots == {snap["boot"]}
    finally:
        s.close()


def test_ftwebd_service_starts_without_a_microcode_file_as_the_pico_does():
    unit = (SRC / "ftwebd.service").read_text()
    assert "--microcode" not in unit


def test_claim_table(binary, tmp_path):
    s = fake(binary, tmp_path)
    try:
        first = s.claim()
        assert re.fullmatch(r"[0-9a-f]{32}", first["token"])
        assert first["epoch"] == 1
        assert s.req("POST", "/api/session")[1] == first
        assert s.req("POST", "/api/session", token="") == \
            (409, {"error": "held"})
        page = controller_stream_keeping_the_session_alive(s)
        tid = s.add(sweep())
        s.wait(tid, ("waiting",))
        assert s.req("POST", "/api/session", token="") == \
            (409, {"error": "busy"})
        assert s.req("DELETE", "/api/session") == (409, {"error": "busy"})
        page.close()
        time.sleep(SHORT_SESSION_ALIVE_MS / 1000 + 0.3)
        s.wait(tid, ("stopped",))
        code, b = s.req("POST", "/api/session", token="")
        assert code == 200 and b["epoch"] == 2 and b["token"] != s.token
        old, s.token = s.token, b["token"]
        assert s.task(tid)["reason"] == "job ended"
        assert s.req("DELETE", "/api/session", token=old)[0] == 403
        assert s.req("DELETE", "/api/session") == (200, {"ok": True})
        code, b = s.req("POST", "/api/session", token="")
        assert code == 200 and b["epoch"] == 3
        time.sleep(SHORT_SESSION_ALIVE_MS / 1000 + 0.1)
        code, b = s.req("POST", "/api/session", token="")
        assert code == 200 and b["epoch"] == 4
    finally:
        s.close()


def test_force_takes_over_and_ends_the_job(ctl):
    a = ctl.token
    page = controller_stream_keeping_the_session_alive(ctl)
    tid = ctl.add(sweep())
    ctl.wait(tid, ("waiting",))
    assert ctl.req("POST", "/api/session", token="")[0] == 409
    b = ctl.claim(force=True)
    page.close()
    assert b["token"] != a and b["epoch"] == 2
    t = ctl.wait(tid, ("stopped",))
    assert t["reason"] == "job ended"
    assert ctl.req("POST", "/api/tasks", preview(), token=a)[0] == 403
    assert_sancho_keeps_no_scan_file(ctl)


@pytest.mark.parametrize("method, path, body", [
    ("DELETE", "/api/session", None),
    ("POST", "/api/tasks", preview()),
    ("DELETE", "/api/tasks?state=queued", None),
    ("DELETE", "/api/tasks/1", None),
    ("PUT", "/api/tasks/1/focus", {"offset": 0}),
    ("GET", "/api/focus.txt", None),
    ("PUT", "/api/focus.txt", "film = 1\n"),
    ("GET", "/api/dmax.txt", None),
    ("PUT", "/api/dmax.txt", "junk\n"),
    ("GET", "/api/faulty.txt", None),
    ("PUT", "/api/faulty.txt", "junk\n"),
    ("GET", "/api/darklevels", None),
    ("PUT", "/api/darklevels", "junk\n"),
    ("PUT", "/api/focusmap", "junk\n"),
    ("DELETE", "/api/focusmap", None),
])
def test_token_checks(ctl, method, path, body):
    assert ctl.req(method, path, body, raw=True, token="")[0] == 401
    assert ctl.req(method, path, body, raw=True, token="0" * 32)[0] == 403
    assert ctl.req(method, path, body, raw=True)[0] not in (401, 403)


def test_viewer_gets_metadata_only(ctl):
    tid = ctl.add(preview())
    ctl.wait(tid)
    for path in ("/api/status", "/api/tasks", "/api/ledger", "/"):
        assert ctl.req("GET", path, raw=True, token="")[0] == 200, path
    d = DataSocket(ctl, token="")
    assert d.status == 101
    assert d.record() is None and d.close_code_and_reason[0] == CLOSE_NO_TOKEN
    d.close()
    st = EventStream(ctl, "?since=0")
    seen = st.until(lambda e: e[1] == "line" and
                    e[2]["text"].startswith("progress lines "))
    st.close()
    assert {e[1] for e in seen} <= {"queue", "session", "line", "changed"}
    for _, kind, data in seen:
        if kind == "changed":
            assert data in ("microcode", "update"), data
            continue
        assert set(data) in ({"id", "text"},
                             {"rev", "boot", "has_controller", "epoch"},
                             {"rev", "boot", "is_park_failed", "tasks"})


def test_preview_task(ctl):
    tid = ctl.add(preview(then="home"))
    assert tid == 1
    t = ctl.wait(tid)
    assert t == {"id": 1, "strip": "a", "kind": "preview", "name": "pv",
                 "frames": [], "state": "done", "reason": "", "crops": 0}
    assert_sancho_keeps_no_scan_file(ctl)
    ctl.wait_for(lambda: ctl.cdb()[-3:] == [
        FLEXCOLOR_SHUTDOWN_SET_WINDOW_AS_LOGGED, SCANNER_READY_POLL_AS_LOGGED,
        SCANNER_READY_POLL_AS_LOGGED])
    snap = ctl.tasks()
    assert snap["is_park_failed"] is False and "is_ledger_failed" not in snap


def test_share_window_files_equal_ft(binary, tmp_path):
    fx = json.loads((FIX / "share_window.json").read_text())
    image = tmp_path / "image.bin"
    image.write_bytes(bytes((i * 7 + 3) & 0xff for i in range(4093)))
    s = server_keeping_data_until_acked(binary, tmp_path, env={"FTIO_FAKE_IMAGE": str(image)})
    try:
        tid = s.add(scan_task(window=fx["window"]))
        files = scan_as_ft_files(records_per_scan(sock_all(s, tid))[0])
        assert s.wait(tid)["state"] == "done"
        for name, want in fx["files"].items():
            b = files[name[len("w01"):]]
            assert (len(b), hashlib.sha1(b).hexdigest()) == \
                (want["size"], want["sha1"]), name
        assert files[".raw.txt"].decode() == fx["txt"]
        assert_sancho_keeps_no_scan_file(s)
    finally:
        s.close()


SET_WINDOWS_OF_24X217_BEFORE_6CM_FRAMES = [
    ("000000000000004c000000989680000000c5000000c50000004f00000027"
     "0000000000000000000000000000000000000000000600e6000200045a03"
     "000f3c8c00005fb40000000200001e00ff010000000000b4"),
    ("000000000000004c00000000000000000000000000000000000000000000"
     "0000000000000000000000000000000000000000000000e6000200045a03"
     "000f3c8c00005fb40000000200001e00ff010000000000b4"),
    ("000000000000004c00000000000000000000000000000000000000000000"
     "0000000000000000000000000000000000000000000000e6000200045a03"
     "000f3c8c00005fb40000000200001e00ff010000000000b4"),
    ("000000000000004c00000225510000000000000000000000000000000000"
     "00000000000000000000000000000000000000000001000200010006b731"
     "000da8e400005fb40000000200001e0001010000000000b4"),
    ("000000000000004c000000989680000000c5000000c50000004f00000014"
     "0000000000000000000000000000000000000000000600e600020004580f"
     "000f3a9800005fb40000000200001e00ff010000000000b4"),
    ("000000000000004c00000000000000000000000000000000000000000000"
     "0000000000000000000000000000000000000000000000e600020004580f"
     "000f3a9800005fb40000000200001e00ff010000000000b4"),
    ("000000000000004c00000000000000000000000000000000000000000000"
     "0000000000000000000000000000000000000000000000e600020004580f"
     "000f3a9800005fb40000000200001e00ff010000000000b4"),
    ("000000000000004c000000989680000000c5000000c50000004f00000014"
     "00000000000000000000000000000000000000000006000a000200045a03"
     "000f3c8c00005fb40000000200001e00ff010000000000b4"),
    ("000000000000004c00000000000000000000000000000000000000000000"
     "0000000000000000000000000000000000000000000000e6000200045a03"
     "000f3c8c00005fb40000000200001e00ff010000000000b4"),
    ("000000000000004c00000000000000000000000000000000000000000000"
     "0000000000000000000000000000000000000000000000e6000200045a03"
     "000f3c8c00005fb40000000200001e00ff010000000000b4"),
    ("000000000000004c000000989680000000c5000000c50000004f00000014"
     "00000000000000000000000000000000000000000006000a000200045bf7"
     "000f3e8000005fb40000000200001e00ff010000000000b4"),
    ("000000000000004c00000000000000000000000000000000000000000000"
     "0000000000000000000000000000000000000000000000e6000200045bf7"
     "000f3e8000005fb40000000200001e00ff010000000000b4"),
    ("000000000000004c00000000000000000000000000000000000000000000"
     "0000000000000000000000000000000000000000000000e6000200045bf7"
     "000f3e8000005fb40000000200001e00ff010000000000b4"),
    ("000000000000004c000000989680000000c5000000c50000004f00000027"
     "0000000000000000000000000000000000000000000600e6000200045a03"
     "000f3c8c00005fb40000000200001e00ff010000000000b4"),
    ("000000000000004c00000000000000000000000000000000000000000000"
     "0000000000000000000000000000000000000000000000e6000200045a03"
     "000f3c8c00005fb40000000200001e00ff010000000000b4"),
    ("000000000000004c00000000000000000000000000000000000000000000"
     "0000000000000000000000000000000000000000000000e6000200045a03"
     "000f3c8c00005fb40000000200001e00ff010000000000b4"),
    ("000000000000004c00000225510000000000000000000000000000000000"
     "00000000000000000000000000000000000000000001000200010006b731"
     "000da8e400005fb40000000200001e0001010000000000b4"),
    ("000000000000004c000000989680000000c5000000c50000004f00000027"
     "0000000000000000000000000000000000000000000600e6000200045a03"
     "000f3c8c00005fb40000000200001e00ff010000000000b4"),
    ("000000000000004c00000000000000000000000000000000000000000000"
     "0000000000000000000000000000000000000000000000e6000200045a03"
     "000f3c8c00005fb40000000200001e00ff010000000000b4"),
    ("000000000000004c00000000000000000000000000000000000000000000"
     "0000000000000000000000000000000000000000000000e6000200045a03"
     "000f3c8c00005fb40000000200001e00ff010000000000b4"),
    ("000000000000004c00000225510000000000000000000000000000000000"
     "00000000000000000000000000000000000000000001000200010006b731"
     "000da8e400005fb40000000200001e0001010000000000b4"),
]


def set_windows_of_the_24x217_scans(s):
    share = json.loads((FIX / "share_window.json").read_text())["window"]
    assert s.wait(s.add(scan_task(name="quick")))["state"] == "done"
    tid = s.add(sweep(name="sweep"))
    s.wait(tid, ("waiting",))
    assert s.req("PUT", "/api/tasks/%d/focus" % tid, {"offset": 0}) == \
        (200, {"ok": True})
    assert s.wait(tid)["state"] == "done"
    assert s.wait(s.add(scan_task(name="share", window=share)))["state"] == \
        "done"
    return logged_set_window_data_hex(s)


def test_24x217_set_windows_are_as_before(ctl):
    assert set_windows_of_the_24x217_scans(ctl) == \
        SET_WINDOWS_OF_24X217_BEFORE_6CM_FRAMES


SET_WINDOW_FIRST_PIXEL_AT = 14
SET_WINDOW_BIN_AT = 51
DARK_MARK_COUNTS_BELOW = 2650
MARKS_ACROSS_DRUM_MM = (-10.8, 17.2, 42.2)
MARK_COLUMNS_AT_3000_PPI_ON_3X6X6 = (236, 3542, 6493)


def scanned_set_windows(s):
    return [w for w in logged_set_window_data_hex(s)
            if set_window_field_hex(w, SET_WINDOW_PIXELS_AT) !=
            "00000000"]


def set_window_fields(w):
    return {"resolution": int(set_window_field_hex(w, SET_WINDOW_RESOLUTION_AT),
                              16),
            "bin": int(w[SET_WINDOW_BIN_AT * 2:SET_WINDOW_BIN_AT * 2 + 2], 16),
            "first_pixel": int(set_window_field_hex(
                w, SET_WINDOW_FIRST_PIXEL_AT), 16),
            "pixels": int(set_window_field_hex(
                w, SET_WINDOW_PIXELS_AT), 16)}


def scanned_fields_on_3x6x6(s, window):
    t = s.wait(s.add(scan_task(window=window, holder="3x6x6")))
    assert t["state"] == "done", t
    return [set_window_fields(w) for w in scanned_set_windows(s)]


def test_3x6x6_whole_width_at_3000_ppi_bin_1(ctl):
    window = {"x": 0, "w": 57600, "y": 5000, "h": 1000, "ppi": 3000, "bin": 1}
    assert scanned_fields_on_3x6x6(ctl, window) == [
        {"resolution": 3000 * 10000, "bin": 1, "first_pixel": 490,
         "pixels": 6803}]


def test_3x6x6_fastest_bin_at_1730_is_2(ctl):
    window = {"x": 800, "w": 56000, "y": 5000, "h": 1000, "ppi": 1730,
              "bin": 0}
    assert [f["bin"] for f in scanned_fields_on_3x6x6(ctl, window)] == [2]


def test_a_slowed_scan_names_its_real_ppi_and_first_line(binary, tmp_path):
    window = {"x": 5000, "w": 24000, "y": 60000, "h": 1000, "ppi": 2000,
              "bin": 1}
    headers = []
    with server_keeping_data_until_acked(binary, tmp_path) as s:
        for name, exposure in (("stock", 100), ("slowed", 200)):
            tid = s.add(dict(scan_task(name, window=window), exposure=exposure))
            records = sock_all(s, tid, ack_every=1)
            headers.append(records_per_scan(records)[0]["header"])
            assert s.wait(tid)["state"] == "done"
    stock, slowed = headers
    assert slowed["line_period"] != stock["line_period"]
    assert (slowed["ppi"], slowed["y"]) == (stock["ppi"], stock["y"])
    assert stock["ccd_centre"] == slowed["ccd_centre"] == "4000"


def window_column_of_holder_mm(window, across_mm):
    return (across_mm * 1000 - window["x"]) * window["ppi"] / 25400


def test_3x6x6_at_3460_covers_a_frame_from_0_8_mm(ctl):
    window = {"x": 460, "w": 57130, "y": 5000, "h": 1000, "ppi": 3460,
              "bin": 1}
    [fields] = scanned_fields_on_3x6x6(ctl, window)
    assert (fields["first_pixel"], fields["pixels"]) == (12, 7782)
    for across_mm in (0.8, 56.8):
        assert 0 <= window_column_of_holder_mm(window, across_mm) < \
            fields["pixels"]


def test_window_past_the_holder_width_is_refused_with_the_holder_named(ctl):
    for holder, w, want in (
            ("3x6x6", 57000, "window: x+w 58000 um past 3x6x6's 57600 um"),
            ("24x217", 31001, "window: x+w 32001 um past 24x217's 32000 um")):
        window = dict(QUICK_WINDOW, x=1000, w=w)
        assert ctl.req("POST", "/api/tasks",
                       scan_task(window=window, holder=holder)) == \
            (422, {"error": want})
    assert ctl.tasks()["tasks"] == []


def test_window_over_the_holder_scale_ceiling_is_refused(ctl):
    before = len(logged_set_window_data_hex(ctl))
    for bin in (1, 0):
        window = dict(QUICK_WINDOW, ppi=4000, bin=bin)
        assert ctl.req("POST", "/api/tasks",
                       scan_task(window=window, holder="3x6x6")) == \
            (422, {"error": "window: optical scale 4000 over 3x6x6's 3524"})
    assert ctl.tasks()["tasks"] == []
    assert len(logged_set_window_data_hex(ctl)) == before


def dark_run_centres(columns_mean):
    centres = []
    run = []
    for column, mean in enumerate(columns_mean + [DARK_MARK_COUNTS_BELOW]):
        if mean < DARK_MARK_COUNTS_BELOW:
            run.append(column)
        elif run:
            centres.append(sum(run) / len(run))
            run = []
    return centres


def test_3x6x6_marks_land_at_their_columns(binary, tmp_path):
    s = server_keeping_data_until_acked(binary, tmp_path, env={
        "FTIO_FAKE_FILM": "marks",
        "FTIO_FAKE_FILM_MARKS_ACROSS_MM":
            ",".join(str(mm) for mm in MARKS_ACROSS_DRUM_MM)})
    try:
        window = {"x": 0, "w": 57600, "y": 5000, "h": 2000, "ppi": 3000,
                  "bin": 1}
        tid = s.add(scan_task(window=window, holder="3x6x6"))
        sc = records_per_scan(sock_all(s, tid, ack_every=1))[0]
        assert s.wait(tid)["state"] == "done"
        lines = [[sum(struct.unpack_from("<3H", line, at)) / 3
                  for at in range(0, len(line) - 5, 6)]
                 for line in sc["image"]]
        columns_mean = [statistics.fmean(column) for column in zip(*lines)]
        centres = dark_run_centres(columns_mean)
        assert len(centres) == len(MARK_COLUMNS_AT_3000_PPI_ON_3X6X6), centres
        for centre, want in zip(centres, MARK_COLUMNS_AT_3000_PPI_ON_3X6X6):
            assert abs(centre - want) <= 3, centres
    finally:
        s.close()


def sweep_on_3x6x6_with_crop_at(x):
    task = sweep(holder="3x6x6")
    task["focus"]["crop"] = dict(CROP, x=x, w=7000)
    return task


def test_3x6x6_sweep_crops_take_the_offset(ctl):
    tid = ctl.add(sweep_on_3x6x6_with_crop_at(50000))
    ctl.wait(tid, ("waiting",))
    crops = [set_window_fields(w) for w in scanned_set_windows(ctl)]
    assert len(crops) == 3
    assert {(f["bin"], f["first_pixel"]) for f in crops} == {(3, 2131)}
    code, e = ctl.req("POST", "/api/tasks",
                      dict(sweep_on_3x6x6_with_crop_at(51000), name="w02"))
    assert code == 422 and "3x6x6's 57600 um" in e["error"], e


def test_task_refusals_by_the_queue(ctl):
    page = controller_stream_keeping_the_session_alive(ctl)
    before = len(ctl.cdb())
    code, e = ctl.req("POST", "/api/tasks",
                      scan_task(window=dict(QUICK_WINDOW, ppi=100)))
    assert (code, e) == (422, {"error": "window: ppi 525..6300"})
    code, e = ctl.req("POST", "/api/tasks", scan_task(offset=10 ** 9))
    assert code == 422 and e["error"]
    assert len(ctl.cdb()) == before
    assert ctl.req("POST", "/api/tasks", preview(strip=".nope")) == \
        (422, {"error": "bad strip"})
    tid = ctl.add(sweep())
    ctl.wait(tid, ("waiting",))
    assert ctl.req("POST", "/api/tasks", scan_task()) == \
        (409, {"error": "name exists"})
    for k in range(2, STRIPS_WITH_TASKS_MOST + 1):
        ctl.add(preview(strip="s%d" % k))
    assert ctl.req("POST", "/api/tasks", preview(strip="s9")) == \
        (507, {"error": "too many strips"})
    for k in range(QUEUE_SLOTS - STRIPS_WITH_TASKS_MOST):
        ctl.add(preview(name="p%d" % k))
    assert ctl.req("POST", "/api/tasks", preview(name="p99")) == \
        (507, {"error": "queue full"})
    assert ctl.req("PUT", "/api/tasks/2/focus", {"offset": 0}) == \
        (409, {"error": "not waiting"})
    assert ctl.req("PUT", "/api/tasks/99/focus", {"offset": 0}) == \
        (404, {"error": "no such task"})
    assert ctl.req("PUT", "/api/tasks/%d/focus" % tid, {"offset": 1.5}) == \
        (422, {"error": "offset: a whole number"})
    assert ctl.req("DELETE", "/api/tasks/99") == \
        (404, {"error": "no such task"})
    assert ctl.req("DELETE", "/api/tasks?state=all") == \
        (422, {"error": "DELETE /api/tasks?state=queued only"})
    assert ctl.req("DELETE", "/api/tasks?state=queued") == \
        (200, {"dropped": 31})
    assert ctl.req("DELETE", "/api/tasks/%d" % tid) == \
        (200, {"ok": True, "was": "stopping"})
    assert ctl.wait(tid)["reason"] == "deleted"
    page.close()


def test_sweep_waiting_answer(ctl):
    tid = ctl.add(sweep(offsets=(-500, 0, 500)))
    t = ctl.wait(tid, ("waiting",))
    assert t["crops"] == 3
    assert ctl.req("PUT", "/api/tasks/%d/focus" % tid,
                   {"sweep": [-250, 250]}) == (200, {"ok": True})
    t = ctl.wait_for(lambda: (lambda t: t["state"] == "waiting" and
                              t["crops"] == 5 and t)(ctl.task(tid)))
    assert ctl.req("PUT", "/api/tasks/%d/focus" % tid,
                   {"sweep": [1, 2, 3, 4, 5, 6, 7, 8]}) == \
        (422, {"error": "focus: more than 12 crops in all"})
    assert ctl.req("PUT", "/api/tasks/%d/focus" % tid, {"offset": -250}) == \
        (200, {"ok": True})
    assert ctl.wait(tid)["state"] == "done"
    assert_sancho_keeps_no_scan_file(ctl)
    assert ledger_as_viewer(ctl) == [{"boot": ctl.tasks()["boot"], "id": 1,
                            "scan": scan_label_fnv1a_32("a"), "kind": "scan", "frame": 2,
                            "result": "done", "reason": "", "whole": True}]


def test_delete_queued_and_waiting(ctl):
    first = ctl.add(sweep())
    second = ctl.add(preview())
    ctl.wait(first, ("waiting",))
    assert ctl.req("DELETE", "/api/tasks/%d" % second) == \
        (200, {"ok": True, "was": "dropped"})
    assert [t["id"] for t in ctl.tasks()["tasks"]] == [first]
    assert ctl.req("DELETE", "/api/tasks/%d" % first)[1]["was"] == "stopping"
    assert ctl.wait(first)["state"] == "stopped"
    assert_sancho_keeps_no_scan_file(ctl)


def test_discard_leaves_other_files(ctl):
    (ctl.cwd / "focusmap.txt").write_bytes(b"\x03" * 5)
    tid = ctl.add(sweep())
    ctl.wait(tid, ("waiting",))
    assert ctl.req("DELETE", "/api/tasks/%d" % tid)[1]["was"] == "stopping"
    assert ctl.wait(tid)["state"] == "stopped"
    assert_sancho_keeps_no_scan_file(ctl)
    assert (ctl.cwd / "focusmap.txt").read_bytes() == b"\x03" * 5


def test_failed_scan_sends_error(binary, tmp_path):
    s = server_keeping_data_until_acked(binary, tmp_path, devs="none")
    try:
        tid = s.add(preview())
        assert s.wait(tid)["state"] == "failed"
        d = DataSocket(s)
        d.open(tid)
        r = d.record()
        assert (r is not None and r[0] == ERROR) or \
            d.close_code_and_reason[0] == CLOSE_GONE, (r, d.close_code_and_reason)
        d.close()
    finally:
        s.close()


def test_fake_short_scan(binary, tmp_path):
    s = server_keeping_data_until_acked(binary, tmp_path,
                    env={"FTWEBD_SIMULATED_SHORT_SCAN": "2:10"})
    try:
        pv = s.add(preview(then="wait"))
        sock_all(s, pv)
        assert s.wait(pv)["state"] == "done"
        sh = s.add(scan_task())
        recs = sock_all(s, sh)
        assert s.wait(sh)["state"] == "failed"
        assert recs[-1][0] == ERROR
        assert re.search(r"^ftwebd: read 10 x \d+ B \(INCOMPLETE\)$", s.output(),
                         re.M), s.output()[-2000:]
    finally:
        s.close()


def test_controller_gone_ends_the_job(ctl):
    done = ctl.add(preview(then="wait"))
    ctl.wait(done)
    waiting = ctl.add(sweep())
    queued = ctl.add(scan_task(name="w02"))
    ctl.wait(waiting, ("waiting",))
    t = ctl.wait(waiting, ("stopped",), secs=5)
    assert t["reason"] == "job ended"
    assert ctl.task(queued)["state"] == "stopped"
    assert_sancho_keeps_no_scan_file(ctl)
    ctl.wait_for(lambda: ctl.cdb()[-3:] == [
        FLEXCOLOR_SHUTDOWN_SET_WINDOW_AS_LOGGED, SCANNER_READY_POLL_AS_LOGGED,
        SCANNER_READY_POLL_AS_LOGGED])
    boot = ctl.tasks()["boot"]
    assert [(r["id"], r["kind"], r["frame"], r["result"], r["reason"],
             r["whole"], r["boot"]) for r in ledger_as_viewer(ctl)] == [
        (done, "preview", 0, "done", "", True, boot),
        (waiting, "scan", 2, "stopped", "job ended", False, boot)]


def test_event_stream_caps(ctl):
    a, b = EventStream(ctl), EventStream(ctl)
    c = socket.create_connection(("127.0.0.1", ctl.port), 5)
    c.sendall(b"GET /api/tasks/events HTTP/1.1\r\n\r\n")
    c.settimeout(5)
    assert c.recv(65536).startswith(b"HTTP/1.1 503 ")
    c.close()
    a.close()
    d = EventStream(ctl)
    first = EventStream(ctl, "?token=" + ctl.token)
    second = EventStream(ctl, "?token=" + ctl.token)
    t0 = time.time()
    with pytest.raises(RuntimeError, match="stream closed"):
        first.read_until(b"never", secs=5)
    assert time.time() - t0 < 3
    second.event()
    for st in (b, d, second):
        st.close()


def test_events(ctl):
    st = EventStream(ctl)
    (i1, e1, d1), (i2, e2, d2) = st.event(), st.event()
    assert {e1, e2} == {"queue", "session"} and i1 < i2
    sess = d1 if e1 == "session" else d2
    assert sess["has_controller"] is True and sess["epoch"] == 1
    tid = ctl.add(preview())
    seen = st.until(lambda e: e[1] == "queue" and
                    e[2]["tasks"] and e[2]["tasks"][0]["state"] == "done")
    ids = [e[0] for e in seen]
    assert ids == sorted(ids) and len(set(ids)) == len(ids)
    lines = [d["text"] for _, e, d in seen if e == "line"]
    assert all(d["id"] == tid for _, e, d in seen if e == "line"
               and d["text"].startswith("progress"))
    prog = [l for l in lines if re.match(r"progress (lines|calibration) ",
                                         l)]
    assert prog[:5] == ["progress calibration 50/200",
                        "progress calibration 100/200",
                        "progress calibration 150/200",
                        "progress calibration 200/200",
                        "progress calibration 50/50"]
    assert all(l.startswith("progress lines ") and
               l.endswith("/%d" % PREVIEW_LINES_WITH_BARCODE_LEAD)
               for l in prog[5:])
    assert "progress lines 50/5453" in lines
    assert "progress lines 5453/5453" in lines
    assert not any(l.startswith("progress file ") for l in lines)
    assert any(l.startswith("reading 4795 lines of ") for l in lines)
    st.close()
    k = seen[-30][0]
    again = EventStream(ctl, "?since=%d" % k)
    rest = again.until(lambda e: e[0] == seen[-1][0])
    want = [e for e in seen if e[0] > k and
            (e[1] == "line" or e[0] == seen[-1][0])]
    assert [e[:2] for e in rest] == [e[:2] for e in want]
    again.close()
    line_ids = [e[0] for e in seen if e[1] == "line"]
    assert len(line_ids) > TASK_RING_EVENTS
    old = EventStream(ctl, "?since=%d" % seen[0][0])
    rest = old.until(lambda e: e[0] == seen[-1][0])
    got = [e[0] for e in rest if e[1] == "line"]
    assert 0 < len(got) <= TASK_RING_EVENTS and got == line_ids[-len(got):], got
    old.close()
    c = socket.create_connection(("127.0.0.1", ctl.port), 5)
    c.sendall(b"GET /api/tasks/events HTTP/1.1\r\nLast-Event-ID: %d\r\n\r\n"
              % seen[-2][0])
    c.settimeout(5)
    data = b""
    while b"\n\n" not in data.partition(b"\r\n\r\n")[2]:
        data += c.recv(65536)
    c.close()
    assert data.partition(b"\r\n\r\n")[2].startswith(
        b"id: %d\n" % seen[-1][0])


def test_an_open_event_stream_does_not_hold_an_idle_controller(ctl):
    ctl.claim(force=True)
    page = controller_stream_keeping_the_session_alive(ctl)
    ask = ("POST", "/api/session")
    assert ctl.req(*ask, token="") == (409, {"error": "held"})
    assert ctl.req("PUT", "/api/session?unfinished=1")[0] == 200
    time.sleep(3 * SHORT_SESSION_ALIVE_MS / 1000)
    assert ctl.req(*ask, token="") == (409, {"error": "held"})
    assert ctl.req("PUT", "/api/session?unfinished=0")[0] == 200
    time.sleep(2 * SHORT_SESSION_ALIVE_MS / 1000)
    assert ctl.req("GET", "/api/tasks")[0] == 200
    code, first = ctl.req(*ask, token="")
    assert code == 200
    assert ctl.req(*ask, token="") == (409, {"error": "held"})
    assert ctl.req("PUT", "/api/session?unfinished=1")[0] == 403
    page.until(lambda e: e[1] == "session" and
               e[2]["epoch"] == first["epoch"])
    page.close()


def test_session_events(ctl):
    st = EventStream(ctl)
    st.event()
    st.event()
    ctl.claim(force=True)
    seen = st.until(lambda e: e[1] == "session")
    assert seen[-1][2]["epoch"] == 2 and seen[-1][2]["has_controller"]
    assert ctl.req("DELETE", "/api/session") == (200, {"ok": True})
    seen = st.until(lambda e: e[1] == "session")
    assert seen[-1][2]["has_controller"] is False
    st.close()


def test_no_scanner_and_park_failed(binary, tmp_path):
    s = fake(binary, tmp_path, devs="none")
    try:
        s.wait_for(lambda: "no scanner yet" in s.output())
        s.claim()
        tid = s.add(preview())
        assert s.wait(tid) == dict(s.task(tid), state="failed",
                                   reason="scan failed")
        s.wait_for(lambda: s.tasks()["is_park_failed"])
        second = s.add(preview(name="pv2"))
        time.sleep(0.5)
        assert s.task(second)["state"] == "queued"
        assert s.output().count("no scanner answered") == 1
    finally:
        s.close()


def test_microcode_at_start_leaves_only_the_next_scan_holding_cold(
        binary, tmp_path):
    (tmp_path / "MICROCOD.3XX").write_bytes(
        SYNTHETIC_MICROCODE_ON_THE_FAKES_LIST)
    s = fake(binary, tmp_path, devs="loader-up",
               args=["--microcode", tmp_path / "MICROCOD.3XX"])
    try:
        s.wait_for(lambda: "microcode running" in s.output())
        assert "microcode: imported %s\n" % (tmp_path / "MICROCOD.3XX") in \
            s.output()
        assert "uploading its microcode" in s.output()
        s.claim()
        s.wait(s.add(preview()))
        assert s.output().count("holding 35000 ms before calibration") == 1
        s.wait(s.add(preview(name="pv2")))
        assert s.output().count("holding 35000 ms before calibration") == 1
        assert "holding 3000 ms before calibration" in s.output()
    finally:
        s.close()


def test_microcode_must_exist(binary, tmp_path):
    r = subprocess.run([str(binary), "--microcode", str(tmp_path / "nope")],
                       cwd=tmp_path, capture_output=True, text=True,
                       timeout=10)
    assert r.returncode == 1
    assert r.stderr == "ftwebd: no microcode at %s (--microcode)\n" % (
        tmp_path / "nope")


def test_stop_parks(ctl):
    tid = ctl.add(sweep())
    ctl.wait(tid, ("waiting",))
    ctl.p.send_signal(signal.SIGTERM)
    assert ctl.p.wait(10) == 0
    assert ctl.cdb()[-3:] == [FLEXCOLOR_SHUTDOWN_SET_WINDOW_AS_LOGGED,
                              SCANNER_READY_POLL_AS_LOGGED,
                              SCANNER_READY_POLL_AS_LOGGED]
    assert "ftwebd: stopped\n" in ctl.output()
    assert_sancho_keeps_no_scan_file(ctl)


def test_stop_right_at_start_stops_cleanly(binary, tmp_path):
    s = fake(binary, tmp_path)
    try:
        s.p.send_signal(signal.SIGTERM)
        assert s.p.wait(10) == 0
        assert "ftwebd: stopped\n" in s.output()
    finally:
        s.close()


def test_ledger_ring(ctl):
    assert ledger_as_viewer(ctl) == []
    ids = [ctl.wait(ctl.add(preview(name="pv%d" % k, then="wait")))["id"]
           for k in range(3)]
    other = ctl.add(scan_task(name="w07", strip="2026-11-27_001", frames=(7, 8)))
    assert ctl.wait(other)["state"] == "done"
    boot = ctl.tasks()["boot"]
    assert [r["id"] for r in ledger_as_viewer(ctl)] == ids + [other]
    last = ctl.add(scan_task(name="w10", frames=(10, 11)))
    assert ctl.wait(last)["state"] == "done"
    led = ledger_as_viewer(ctl)
    assert [r["id"] for r in led] == ids[1:] + [other, last]
    assert led[2] == {"boot": boot, "id": other, "scan":
                      scan_label_fnv1a_32("2026-11-27_001"), "kind": "scan", "frame": 7,
                      "result": "done", "reason": "", "whole": True}
    assert led[0] == {"boot": boot, "id": ids[1], "scan": scan_label_fnv1a_32("a"),
                      "kind": "preview", "frame": 0, "result": "done",
                      "reason": "", "whole": True}
    assert led[3]["frame"] == 10 and led[3]["scan"] == scan_label_fnv1a_32("a")


def test_focus_txt(ctl):
    assert ctl.req("GET", "/api/focus.txt", raw=True)[0] == 404
    code, e = ctl.req("PUT", "/api/focus.txt", "film = 1\n")
    assert code == 422 and e["error"].startswith("focus file")
    assert not (ctl.cwd / "focus.txt").exists()
    good = "film = 1468601\nw = 268105\nfl = 317836\np = 0.00034799\n"
    assert ctl.req("PUT", "/api/focus.txt", good) == (200, {"ok": True})
    assert (ctl.cwd / "focus.txt").read_text() == good
    assert ctl.req("GET", "/api/focus.txt", raw=True) == (200, good.encode())
    assert ctl.req("PUT", "/api/focus.txt", good + "x = 1\n") == \
        (422, {"error": "focus file line 5: unknown key x"})


def test_dmax_txt(ctl):
    assert ctl.req("GET", "/api/dmax.txt", raw=True)[0] == 404
    code, e = ctl.req("PUT", "/api/dmax.txt", "6300 185 53 330\n")
    assert code == 422 and e["error"].startswith("dmax file line 1")
    assert not (ctl.cwd / "dmax.txt").exists()
    good = ("# scale dark_lines white_lines ...\n"
            "6300 185 53 330 345 345 3300 1990 2120 3.1 3.1 3.2 2026-11-17\n")
    assert ctl.req("PUT", "/api/dmax.txt", good) == (200, {"ok": True})
    assert (ctl.cwd / "dmax.txt").read_text() == good
    assert ctl.req("GET", "/api/dmax.txt", raw=True) == (200, good.encode())
    zero_read_noise = good.replace(" 3.1 3.1 ", " 0 3.1 ")
    assert ctl.req("PUT", "/api/dmax.txt", zero_read_noise)\
        == (422, {"error": "dmax file line 2: values out of range"})


CHANNEL_LINE = b"100\t  0\n"
SIMULATED_FAULTY_TABLE = (b"Faul Pixs\0  0\n  0\n  0\n" + 3 * CHANNEL_LINE +
                          b"0\n")


def faulty_table_of_a_scan(s, name, task=scan_task):
    tid = s.add(task(name=name))
    [first, *_] = records_per_scan(sock_all(s, tid)).values()
    assert s.wait(tid)["state"] == "done"
    return first["faul"]


def stored_pixels_after(scanners_own_table, sent_table):
    own_header, *own = scanners_own_table.split(CHANNEL_LINE)
    sent_header, *sent = sent_table.split(CHANNEL_LINE)
    assert (sent_header, len(own), len(sent)) == (own_header, 3, 3)
    assert all(map(bytes.endswith, sent, own))
    added = [channel[:len(channel) - len(scanners)].decode().splitlines()
             for channel, scanners in zip(sent, own)]
    assert all(line.endswith("\t+999\tadded")
               for lines in added for line in lines)
    return [[int(line.split("\t")[0]) for line in lines] for lines in added]


def test_faulty_txt_joins_the_table_of_the_next_scan(binary, tmp_path):
    s = server_keeping_data_until_acked(binary, tmp_path)
    try:
        assert s.req("GET", "/api/faulty.txt", raw=True)[0] == 404
        scanners_own = faulty_table_of_a_scan(s, "w01")
        stuck_green = "# stuck\n2710 g\n"
        assert s.req("PUT", "/api/faulty.txt", stuck_green) == \
            (200, {"ok": True})
        assert (s.cwd / "faulty.txt").read_text() == stuck_green
        assert s.req("GET", "/api/faulty.txt", raw=True) == \
            (200, stuck_green.encode())
        for name, task in (("w02", scan_task), ("strip", preview),
                           ("w03", scan_task)):
            assert stored_pixels_after(
                scanners_own, faulty_table_of_a_scan(s, name, task)) == \
                [[], [2710], []]
        code, refused = s.req("PUT", "/api/faulty.txt", "2710 g\n40 x\n")
        assert (code, refused) == (422, {
            "error": "faulty file line 2: channel 'x' is not r, g or b"})
        assert (s.cwd / "faulty.txt").read_text() == stuck_green
        assert s.req("PUT", "/api/faulty.txt", "") == (200, {"ok": True})
        assert s.req("GET", "/api/faulty.txt", raw=True) == (200, b"")
        assert faulty_table_of_a_scan(s, "w04") == scanners_own
    finally:
        s.close()


def test_faulty_txt_survives_a_restart(binary, tmp_path):
    s = server_keeping_data_until_acked(binary, tmp_path)
    try:
        scanners_own = faulty_table_of_a_scan(s, "w01")
        assert s.req("PUT", "/api/faulty.txt", "2710 g\n40 rb\n")[0] == 200
    finally:
        s.close()
    s = server_keeping_data_until_acked(binary, tmp_path)
    try:
        assert stored_pixels_after(
            scanners_own, faulty_table_of_a_scan(s, "w01")) == \
            [[40], [2710], [40]]
    finally:
        s.close()


THIS_SCANNER, ANOTHER_SCANNER = "AB12345678", "ZZ00000001"


def test_faulty_txt_belongs_to_the_scanner_it_was_used_with(binary, tmp_path):
    s = server_keeping_data_until_acked(
        binary, tmp_path, env={"FTIO_FAKE_SCANNER_ID": THIS_SCANNER})
    try:
        assert s.req("PUT", "/api/faulty.txt", "2710 g")[0] == 200
        scanners_own = SIMULATED_FAULTY_TABLE
        assert stored_pixels_after(
            scanners_own, faulty_table_of_a_scan(s, "w01")) == \
            [[], [2710], []]
        named = "2710 g\n# scanner %s\n" % THIS_SCANNER
        t0 = time.time()
        while (s.cwd / "faulty.txt").read_text() != named:
            assert time.time() - t0 < 10
            time.sleep(0.02)
    finally:
        s.close()
    s = server_keeping_data_until_acked(
        binary, tmp_path, env={"FTIO_FAKE_SCANNER_ID": ANOTHER_SCANNER})
    try:
        assert faulty_table_of_a_scan(s, "w01") == scanners_own
        assert (s.cwd / "faulty.txt").read_text() == named
        assert "faulty.txt: not used: it belongs to scanner %s, not to %s" % \
            (THIS_SCANNER, ANOTHER_SCANNER) in s.output()
    finally:
        s.close()


GOOD_DMAX_TXT = ("6300 185 53 330.00 340.00 350.00 14000.00 14100.00 14200.00"
                 " 5.000 5.000 5.000 2026-11-16\n")
FILE_NAMES = ("focus.txt", "dmax.txt", "focusmap.txt")


def stored_files(s):
    return {name: (s.cwd / name).read_text() for name in FILE_NAMES}


def test_focus_and_light_belong_to_the_scanner_they_were_used_with(
        binary, tmp_path):
    store_beside_the_server(tmp_path, files_from_before())
    with_its_id = {"FTIO_FAKE_SCANNER_ID": THIS_SCANNER}
    owned = files_owned_by(THIS_SCANNER)
    s = fake(binary, tmp_path, env=with_its_id)
    try:
        s.claim()
        on_its_curve = ccd_and_lens_of_a_window_scanned(s, "w01")
        s.wait_for(lambda: stored_files(s) == owned)
        written_at = [(tmp_path / name).stat().st_mtime_ns
                      for name in FILE_NAMES]
        assert ccd_and_lens_of_a_window_scanned(s, "w02") == on_its_curve
        time.sleep(0.5)
        assert [(tmp_path / name).stat().st_mtime_ns
                for name in FILE_NAMES] == written_at
        assert s.req("GET", "/api/focus.txt", raw=True) == \
            (200, owned["focus.txt"].encode())
        assert s.req("GET", "/api/focusmap", raw=True) == \
            (200, MAP_ONE.encode())
    finally:
        s.close()
    s = fake(binary, tmp_path, env={"FTIO_FAKE_SCANNER_ID": ANOTHER_SCANNER})
    try:
        s.claim()
        s.wait(s.add(preview()))
        assert ccd_and_lens_of_a_window_scanned(s, "w01") == \
            ccd_and_lens_after_a_restart_with(
                binary, tmp_path / "built-in", GOOD_FOCUS_TXT)
        assert s.req("GET", "/api/focus.txt", raw=True)[0] == 404
        assert s.req("GET", "/api/dmax.txt", raw=True)[0] == 404
        assert s.req("GET", "/api/focusmap", raw=True) == \
            (200, MAP_HEAD.encode())
        assert s.req("GET", "/api/focusmap/status")[1]["state"] == "missing"
        time.sleep(0.5)
        assert stored_files(s) == owned
        for name in ("focus.txt", "dmax.txt", "the focus map"):
            assert "%s: not used: it belongs to scanner %s, not to %s" % \
                (name, THIS_SCANNER, ANOTHER_SCANNER) in s.output()
        assert s.req("PUT", "/api/focus.txt", owned["focus.txt"])[0] == 200
        assert s.req("PUT", "/api/dmax.txt", GOOD_DMAX_TXT)[0] == 200
        assert s.req("PUT", "/api/focusmap?store=1", LINE)[0] == 200
        assert stored_files(s) == files_owned_by(ANOTHER_SCANNER)
        assert ccd_and_lens_of_a_window_scanned(s, "w02") == on_its_curve
    finally:
        s.close()


def write_motor_positions_page(path, scanner_id):
    positions = dict(
        line.split("=") for line in
        (ROOT / "tests" / "fixtures" / "motor_positions" / "FP00804010.txt")
        .read_text().splitlines() if "=" in line)
    page = bytearray(b"\0" * 0x42)
    page[0x2c:0x37] = b"IMACON    \0"
    page[0x37:0x41] = scanner_id.encode()
    for slot in range(20):
        page += b"".join(b"%7d," % int(positions.get(name + str(slot), "0"))
                         for name in ("CCD", "OPTIC", "DRUM"))
    path.write_bytes(page)


def scanner_with_motor_positions(binary, cwd, page_of=THIS_SCANNER, files=None,
                                 scanner=THIS_SCANNER, **env):
    cwd.mkdir(exist_ok=True)
    write_motor_positions_page(cwd / "page", page_of)
    store_beside_the_server(cwd, files or {})
    s = fake(binary, cwd, env={
        "FTIO_FAKE_SCANNER_ID": scanner,
        "FTIO_FAKE_MOTOR_POSITIONS_PAGE": str(cwd / "page"), **env})
    s.claim()
    return s


def test_motor_positions_in_the_scanner_become_the_focus_curve(
        binary, tmp_path):
    s = scanner_with_motor_positions(binary, tmp_path / "new")
    try:
        assert s.req("GET", "/api/focus.txt", raw=True)[0] == 404
        s.wait(s.add(preview()))
        code, focus_txt = s.req("GET", "/api/focus.txt", raw=True)
        assert code == 200
        assert focus_txt.startswith(
            b"# motor positions in scanner %s\n" % THIS_SCANNER.encode())
        assert focus_txt.endswith(b"# scanner %s\n" % THIS_SCANNER.encode())
        assert (s.cwd / "focus.txt").read_bytes() == focus_txt
        in_use = ccd_and_lens_of_a_window_scanned(s, "w01")
        assert s.req("PUT", "/api/focus.txt", GOOD_FOCUS_TXT)[0] == 200
        assert ccd_and_lens_of_a_window_scanned(s, "w02") != in_use
        determined = (s.cwd / "focus.txt").read_bytes()
        s.wait(s.add(preview(name="pv2")))
        assert s.req("GET", "/api/focus.txt", raw=True) == (200, determined)
    finally:
        s.close()
    assert ccd_and_lens_after_a_restart_with(
        binary, tmp_path / "again", focus_txt.decode()) == in_use


def first_pixel_with_the_centre_stored_as(binary, cwd, centre):
    s = scanner_with_motor_positions(binary, cwd)
    page = bytearray((cwd / "page").read_bytes())
    drum_of_slot_15 = 0x42 + 15 * 24 + 16
    page[drum_of_slot_15:drum_of_slot_15 + 8] = b"%7d," % centre
    (cwd / "page").write_bytes(page)
    try:
        s.wait(s.add(preview()))
        scan = s.add(scan_task(window=dict(QUICK_WINDOW, ppi=1500, bin=1)))
        assert s.wait(scan)["state"] == "done"
        return int(set_window_field_hex(scanned_set_windows(s)[-1],
                                        SET_WINDOW_FIRST_PIXEL_AT), 16)
    finally:
        s.close()


def test_a_scan_is_placed_around_the_ccd_centre_stored_in_the_scanner(
        binary, tmp_path):
    placed = {centre: first_pixel_with_the_centre_stored_as(
        binary, tmp_path / str(centre), centre)
        for centre in (3905, 4000, 4095, 25800)}
    for centre in (3905, 4000, 4095):
        assert placed[centre] == pytest.approx(
            centre + (5.0 / 25.4 * 6000 - centre) * 1491.5 / 6000, abs=0.51)
    assert placed[25800] == placed[4000]


def test_the_focus_curve_follows_the_motor_positions_in_the_scanner(
        binary, tmp_path):
    s = scanner_with_motor_positions(binary, tmp_path / "s")
    page = s.cwd / "page"
    focus_txt = s.cwd / "focus.txt"
    try:
        s.wait(s.add(preview()))
        first = s.req("GET", "/api/focus.txt", raw=True)[1]
        in_use = ccd_and_lens_of_a_window_scanned(s, "w01")
        stored = focus_txt.stat()
        s.wait(s.add(preview(name="pv2")))
        assert s.req("GET", "/api/focus.txt", raw=True)[1] == first
        assert focus_txt.stat().st_ino == stored.st_ino
        assert focus_txt.stat().st_mtime_ns == stored.st_mtime_ns
        content = bytearray(page.read_bytes())
        for slot in range(20):
            at = 0x42 + slot * 24
            ccd = int(content[at:at + 7])
            if ccd:
                content[at:at + 7] = b"%7d" % (ccd + 400)
        page.write_bytes(content)
        s.wait(s.add(preview(name="pv3")))
        assert s.req("GET", "/api/focus.txt", raw=True)[1] != first
        assert ccd_and_lens_of_a_window_scanned(s, "w02") != in_use
    finally:
        s.close()


@pytest.mark.parametrize("page_of, is_focus_learned, said", [
    (ANOTHER_SCANNER, False, ""),
    (THIS_SCANNER, True,
     "the focus map was learned on the built-in curve, which stays"),
], ids=["page of another scanner", "focus learned before"])
def test_motor_positions_in_the_scanner_are_left_alone(
        binary, tmp_path, page_of, is_focus_learned, said):
    files = {"focusmap.txt": MAP_ONE} if is_focus_learned else {}
    s = scanner_with_motor_positions(binary, tmp_path / "s", page_of, files)
    try:
        s.wait(s.add(preview()))
        assert s.req("GET", "/api/focus.txt", raw=True)[0] == 404
        assert not (s.cwd / "focus.txt").exists()
        assert said in s.output()
    finally:
        s.close()


@pytest.mark.parametrize("read_misread", ["1", "2"])
def test_motor_positions_misread_once_wait_for_the_next_preview(
        binary, tmp_path, read_misread):
    s = scanner_with_motor_positions(
        binary, tmp_path, FTIO_FAKE_MOTOR_POSITIONS_READ_MISREAD=read_misread)
    try:
        s.wait(s.add(preview()))
        assert s.req("GET", "/api/focus.txt", raw=True)[0] == 404
        s.wait(s.add(preview(name="pv2")))
        code, focus_txt = s.req("GET", "/api/focus.txt", raw=True)
        assert code == 200 and b"316600 530000 143510" in focus_txt
    finally:
        s.close()


@pytest.mark.parametrize("is_read_from_the_scanner", [True, False])
def test_only_positions_read_from_another_scanner_are_replaced(
        binary, tmp_path, is_read_from_the_scanner):
    s = scanner_with_motor_positions(binary, tmp_path)
    try:
        s.wait(s.add(preview()))
        if not is_read_from_the_scanner:
            assert s.req("PUT", "/api/focus.txt", GOOD_FOCUS_TXT)[0] == 200
        assert s.req("PUT", "/api/focusmap?store=1", LINE)[0] == 200
        of_the_first = stored_focus(s)
    finally:
        s.close()
    s = scanner_with_motor_positions(binary, tmp_path, ANOTHER_SCANNER,
                                     scanner=ANOTHER_SCANNER)
    try:
        s.wait(s.add(preview()))
        code, focus_txt = s.req("GET", "/api/focus.txt", raw=True)
        if is_read_from_the_scanner:
            assert code == 200 and ANOTHER_SCANNER.encode() in focus_txt
            assert LINE not in (s.cwd / "focusmap.txt").read_text()
        else:
            assert code == 404
            assert stored_focus(s) == of_the_first
    finally:
        s.close()


def stored_focus(s):
    return [(s.cwd / name).read_text() for name in ("focus.txt", "focusmap.txt")]


def files_from_before():
    return {"focus.txt": FOCUS_TXT_WITH_THE_FILM_MOVED,
            "dmax.txt": GOOD_DMAX_TXT, "focusmap.txt": MAP_ONE}


def files_owned_by(scanner_id):
    return {name: text + "# scanner %s\n" % scanner_id
            for name, text in files_from_before().items()}


def store_beside_the_server(cwd, files):
    for name, text in files.items():
        (cwd / name).write_text(text)


@pytest.mark.parametrize("read_misread", [1, 2, 3, 4])
def test_one_misread_scanner_id_changes_no_owner(binary, tmp_path,
                                                 read_misread):
    store_beside_the_server(tmp_path, files_from_before())
    s = fake(binary, tmp_path, env={
        "FTIO_FAKE_SCANNER_ID": THIS_SCANNER,
        "FTIO_FAKE_SCANNER_ID_READ_MISREAD": str(read_misread)})
    try:
        s.claim()
        on_its_curve = ccd_and_lens_of_a_window_scanned(s, "w01")
        if read_misread <= 2:
            time.sleep(0.5)
            assert stored_files(s) == files_from_before()
            assert "scanner_id" not in s.req("GET", "/api/status")[1]
        assert ccd_and_lens_of_a_window_scanned(s, "w02") == on_its_curve
        assert s.req("PUT", "/api/focusmap?store=1", LINE)[0] == 200
        s.wait_for(lambda: stored_files(s) == files_owned_by(THIS_SCANNER))
        assert s.req("GET", "/api/status")[1]["scanner_id"] == THIS_SCANNER
        assert "not used" not in s.output()
    finally:
        s.close()


def loader_with_a_scanner_id(binary, tmp_path, **env):
    (tmp_path / "MICROCOD.3XX").write_bytes(
        SYNTHETIC_MICROCODE_ON_THE_FAKES_LIST)
    s = fake(binary, tmp_path, devs="loader-up-scan",
             args=["--microcode", tmp_path / "MICROCOD.3XX"],
             env={"FTIO_FAKE_SCANNER_ID": THIS_SCANNER, **env})
    s.wait_for(lambda: "microcode running" in s.output())
    s.claim()
    return s


def test_a_scanner_id_the_loader_misread_changes_no_owner(binary, tmp_path):
    owned = files_owned_by(THIS_SCANNER)
    store_beside_the_server(tmp_path, owned)
    s = loader_with_a_scanner_id(binary, tmp_path,
                                 FTIO_FAKE_SCANNER_ID_READ_MISREAD="1")
    try:
        assert s.req("GET", "/api/status")[1]["scanner_id"] == \
            "q" + THIS_SCANNER[1:]
        assert s.req("GET", "/api/focusmap", raw=True) == \
            (200, MAP_HEAD.encode())
        ccd_and_lens_of_a_window_scanned(s, "w01")
        assert s.req("GET", "/api/focusmap", raw=True) == \
            (200, MAP_ONE.encode())
        time.sleep(0.5)
        assert stored_files(s) == owned
        assert s.req("GET", "/api/focus.txt", raw=True) == \
            (200, owned["focus.txt"].encode())
    finally:
        s.close()


def test_the_loaders_scanner_id_owns_nothing_until_a_scan_reads_it_again(
        binary, tmp_path):
    s = loader_with_a_scanner_id(binary, tmp_path)
    try:
        assert s.req("PUT", "/api/focus.txt", GOOD_FOCUS_TXT)[0] == 200
        assert s.req("PUT", "/api/dmax.txt", GOOD_DMAX_TXT)[0] == 200
        assert s.req("PUT", "/api/focusmap?store=1", LINE)[0] == 200
        assert stored_files(s) == {**files_from_before(),
                                   "focus.txt": GOOD_FOCUS_TXT}
        ccd_and_lens_of_a_window_scanned(s, "w01")
        s.wait_for(lambda: stored_files(s) == {
            **files_owned_by(THIS_SCANNER),
            "focus.txt": GOOD_FOCUS_TXT + "# scanner %s\n" % THIS_SCANNER})
    finally:
        s.close()


def test_files_of_another_scanner_put_before_the_scan_belong_to_this_one(
        binary, tmp_path):
    foreign = files_owned_by(ANOTHER_SCANNER)
    store_beside_the_server(tmp_path, foreign)
    s = fake(binary, tmp_path, env={"FTIO_FAKE_SCANNER_ID": THIS_SCANNER})
    try:
        s.claim()
        for name in ("focus.txt", "dmax.txt"):
            assert s.req("PUT", "/api/" + name, foreign[name])[0] == 200
        assert s.req("DELETE", "/api/focusmap")[0] == 200
        assert s.req("PUT", "/api/focusmap?store=1", LINE)[0] == 200
        assert stored_files(s) == files_from_before()
        on_its_curve = ccd_and_lens_of_a_window_scanned(s, "w01")
        s.wait_for(lambda: stored_files(s) == files_owned_by(THIS_SCANNER))
        assert ccd_and_lens_of_a_window_scanned(s, "w02") == on_its_curve
        assert s.req("GET", "/api/focusmap", raw=True) == \
            (200, MAP_ONE.encode())
        assert "not used" not in s.output()
    finally:
        s.close()


DARK_HISTORY = b"DKH1" + bytes(range(256))


def test_dark_levels_are_kept_between_scans_and_restarts(binary, tmp_path):
    s = server_keeping_data_until_acked(binary, tmp_path)
    try:
        assert s.req("GET", "/api/darklevels", raw=True)[0] == 404
        assert s.req("PUT", "/api/darklevels", "junk") == \
            (422, {"error": "not a history of dark levels"})
        assert s.req("PUT", "/api/darklevels", DARK_HISTORY) == \
            (200, {"ok": True})
        tid = s.add(scan_task(name="w01"))
        assert s.req("PUT", "/api/darklevels", DARK_HISTORY[:-1]) == \
            (409, {"error": "a scan runs: send them after it"})
        sock_all(s, tid)
        assert s.wait(tid)["state"] == "done"
        assert s.req("PUT", "/api/darklevels", DARK_HISTORY[:-1])[0] == 200
    finally:
        s.close()
    s = server_keeping_data_until_acked(binary, tmp_path)
    try:
        assert s.req("GET", "/api/darklevels", raw=True) == \
            (200, DARK_HISTORY[:-1])
    finally:
        s.close()


def test_strip_label_63(ctl):
    tid = ctl.add(preview(strip="x" * 63))
    assert ctl.wait(tid)["strip"] == "x" * 63
    assert_sancho_keeps_no_scan_file(ctl)


@pytest.mark.parametrize("method, path, body", [
    ("GET", "/api/strips", None),
    ("POST", "/api/strips", "name=b"),
    ("GET", "/api/strips/a/strip.job", None),
    ("PUT", "/api/strips/a/strip.job", "[strip]\n"),
    ("GET", "/api/strips/a/strip.scan", None),
    ("POST", "/api/ledger/files", {"task": 1}),
    ("PUT", "/api/ledger/1", {"stats": "x"}),
    ("GET", "/api/scans", None),
    ("GET", "/..%2f..%2fetc%2fpasswd", None),
])
def test_strip_store_gone(ctl, method, path, body):
    assert ctl.req(method, path, body, raw=True)[0] == 404


def test_body_cap(ctl):
    def code_for(path, length, method=b"PUT"):
        with socket.create_connection(("127.0.0.1", ctl.port), 5) as c:
            c.sendall(b"%s %s HTTP/1.1\r\nX-Scanner-Token: %s\r\n"
                      b"Content-Length: %d\r\n\r\n"
                      % (method, path.encode(), ctl.token.encode(), length))
            return int(c.recv(65536).split()[1])
    assert code_for("/api/focusmap", 16 * 1024 + 1) == 413
    assert code_for("/api/dmax.txt", 64 * 1024) == 413
    assert code_for("/setup/microcode", 64 * 1024 + 1, b"POST") == 413
    assert code_for("/setup/microcode", 64 * 1024, b"PUT") == 405


def head_of(s, path, inm=None):
    r = urllib.request.Request("http://127.0.0.1:%d%s" % (s.port, path))
    if inm:
        r.add_header("If-None-Match", inm)
    try:
        with urllib.request.urlopen(r, timeout=10) as f:
            return f.status, dict(f.headers), f.read()
    except urllib.error.HTTPError as e:
        return e.code, dict(e.headers), e.read()


@pytest.mark.parametrize("path", ["/", "/ftweb.js", "/review.js", "/output.js",
                                  "/library.js", "/viewer.js", "/editor.js",
                                  "/gpu.js"])
def test_page_files_revalidate(srv, path):
    code, h, body = head_of(srv, path)
    assert code == 200 and h["Cache-Control"] == "no-cache"
    assert re.fullmatch(r'"[0-9a-f]+-[0-9a-f]+"', h["ETag"])
    code, h2, body2 = head_of(srv, path, h["ETag"])
    assert code == 304 and body2 == b"" and h2["ETag"] == h["ETag"]


def test_wasm_type(binary, tmp_path):
    www = tmp_path / "www"
    www.mkdir()
    (www / "ftweb.wasm").write_bytes(b"\0asm\1\0\0\0")
    s = fake(binary, tmp_path, args=["--www", www])
    try:
        code, h, body = head_of(s, "/ftweb.wasm")
        assert code == 200 and h["Content-Type"] == "application/wasm"
        assert head_of(s, "/nope.wasm")[0] == 404
    finally:
        s.close()


def test_sequential_gets_do_not_stall_on_nagle_and_a_delayed_ack(srv):
    times = []
    for _ in range(50):
        t0 = time.perf_counter()
        code, _ = srv.req("GET", "/api/tasks", raw=True, token="")
        times.append(time.perf_counter() - t0)
        assert code == 200
    assert statistics.median(times) < 0.010, sorted(times)


def test_status_version(binary, srv):
    assert srv.req("GET", "/api/status") == (200, {"version": "1.0.0-alpha1"})
    r = subprocess.run([str(binary), "--version"], capture_output=True,
                       text=True)
    assert (r.returncode, r.stdout) == (0, "ftwebd 1.0.0-alpha1\n")


def test_status_names_the_scanner_id_read_from_its_flash_in_a_scan(
        binary, tmp_path):
    s = fake(binary, tmp_path, env={"FTIO_FAKE_SCANNER_ID": "FP00000001"})
    try:
        s.claim()
        assert s.req("GET", "/api/status")[1] == {"version": "1.0.0-alpha1"}
        assert s.wait(s.add(scan_task()))["state"] == "done"
        assert s.req("GET", "/api/status")[1] == \
            {"version": "1.0.0-alpha1", "scanner_id": "FP00000001"}
    finally:
        s.close()


def test_status_names_the_scanner_id_its_loader_read_before_uploading(
        binary, tmp_path):
    (tmp_path / "MICROCOD.3XX").write_bytes(
        SYNTHETIC_MICROCODE_ON_THE_FAKES_LIST)
    s = fake(binary, tmp_path, devs="loader-up",
             args=["--microcode", tmp_path / "MICROCOD.3XX"],
             env={"FTIO_FAKE_SCANNER_ID": "FP00000001"})
    try:
        s.wait_for(lambda: "microcode running" in s.output())
        assert s.req("GET", "/api/status")[1]["scanner_id"] == "FP00000001"
    finally:
        s.close()


def test_status_names_no_scanner_id_when_the_flash_holds_none(ctl):
    assert ctl.wait(ctl.add(scan_task()))["state"] == "done"
    assert ctl.req("GET", "/api/status")[1] == {"version": "1.0.0-alpha1"}


@pytest.mark.parametrize("code", [None, "none", "7706"])
def test_preview_reads_the_holder_code(binary, tmp_path, code):
    image = tmp_path / "image.bin"
    image.write_bytes(struct.pack("<H", 2000) * (666 * 3 * 5))
    env = {"FTIO_FAKE_IMAGE": str(image)}
    if code:
        env["FTIO_FAKE_HOLDER_CODE"] = code
    s = server_keeping_data_until_acked(binary, tmp_path, env=env)
    try:
        pv = s.add(preview(strip="h", then="wait"))
        recs = sock_all(s, pv)
        sc = records_per_scan(recs)[0]
        assert s.wait(pv)["state"] == "done"
        assert sc["header"]["lines"] == "4795"
        assert len(sc["image"]) == 4795
        assert len(set(sc["image"])) == 1
        assert recs[-1][0] == END
        assert recs[-1][2] == b"crop=0 kept=4795 wanted=4795 holder_code=" + \
            (code or "770C").encode() + b" holder=24x217"
        assert sc["end"]["holder_code"] == (code or "770C")
        sh = s.add(scan_task(strip="h"))
        assert records_per_scan(sock_all(s, sh))[0]["end"].keys() == \
            {"crop", "kept", "wanted"}
        assert_sancho_keeps_no_scan_file(s)
        windows = logged_set_window_data_hex(s)
        assert any(
            set_window_field_hex(w, SET_WINDOW_LINES_AT) == "0000154d" and
            set_window_field_hex(w, SET_WINDOW_DRUM_POSITION_AT) == "000030d4"
            for w in windows), windows
    finally:
        s.close()


MAP_HEAD = ("# focusmap 3\n"
            "# holder scale peaks offset/date/crops/miss/width/top ...\n"
            "# holder scale offset offset conf date\n"
            "# holder scale edge strips blocks mean_nm m2_nm2\n")
MAP_ONE = MAP_HEAD + "24x217 4000 offset -350 3 20261114\n"
LINE = "24x217 4000 offset -350 3 20261114\n"


def test_focusmap_starts_empty_and_merges(ctl):
    assert ctl.req("GET", "/api/focusmap/status") == (200, {
        "state": "missing", "records": 0, "dirty": False,
        "store_failed": False})
    assert ctl.req("GET", "/api/focusmap", raw=True) == \
        (200, MAP_HEAD.encode())
    assert ctl.req("PUT", "/api/focusmap", LINE) == \
        (200, {"ok": True, "changed": 1})
    assert ctl.req("GET", "/api/focusmap", raw=True) == (200, MAP_ONE.encode())
    assert not (ctl.cwd / "focusmap.txt").exists()
    assert ctl.req("GET", "/api/focusmap/status")[1]["dirty"] is True
    assert ctl.req("GET", "/api/focusmap", raw=True, token="")[0] == 401


def test_focusmap_bad_line_merges_nothing(ctl):
    ctl.req("PUT", "/api/focusmap", LINE)
    code, e = ctl.req("PUT", "/api/focusmap",
                      "24x217 3000 offset -300 1 20261114\n"
                      "24x217 4000 x -1 1 20261114\n")
    assert code == 400
    assert e == {"error":
                 "focusmap line 2: the third word is peaks, offset or edge"}
    assert ctl.req("GET", "/api/focusmap", raw=True)[1] == MAP_ONE.encode()
    code, e = ctl.req("PUT", "/api/focusmap", "24x217 4000 12 -350 3 20261114\n")
    assert (code, e) == (400, {"error":
                               "focusmap line 1: the map keeps no cells"})
    assert ctl.req("PUT", "/api/focusmap", "24x217 4000 offset -\n") == \
        (200, {"ok": True, "changed": 1})
    assert ctl.req("GET", "/api/focusmap", raw=True)[1] == MAP_HEAD.encode()


def test_focusmap_store_failure_is_visible(ctl):
    ctl.req("PUT", "/api/focusmap", LINE)
    (ctl.cwd / "focusmap.txt.tmp").mkdir()
    ctl.wait(ctl.add(preview()))
    ctl.wait_for(lambda: ctl.req("GET", "/api/focusmap/status")[1]
                 ["store_failed"])
    assert ctl.req("GET", "/api/focusmap/status")[1]["dirty"] is True
    assert "ftwebd: cannot write focusmap.txt" in ctl.output()
    (ctl.cwd / "focusmap.txt.tmp").rmdir()
    ctl.wait(ctl.add(preview(name="pv2")))
    ctl.wait_for(lambda: (ctl.cwd / "focusmap.txt").exists())
    assert (ctl.cwd / "focusmap.txt").read_text() == MAP_ONE
    assert ctl.req("GET", "/api/focusmap/status")[1]["store_failed"] is False


def test_focusmap_loaded_at_start(binary, tmp_path):
    (tmp_path / "focusmap.txt").write_text(MAP_ONE)
    s = fake(binary, tmp_path)
    try:
        s.claim()
        assert s.req("GET", "/api/focusmap", raw=True) == \
            (200, MAP_ONE.encode())
        assert s.req("GET", "/api/focusmap/status")[1] == {
            "state": "loaded", "records": 1, "dirty": False,
            "store_failed": False}
    finally:
        s.close()


def test_focusmap_delete_empties_and_stores_it(binary, tmp_path):
    (tmp_path / "focusmap.txt").write_text(MAP_ONE)
    s = fake(binary, tmp_path)
    try:
        s.claim()
        assert s.req("DELETE", "/api/focusmap") == (200, {"ok": True})
        assert s.req("GET", "/api/focusmap", raw=True) == \
            (200, MAP_HEAD.encode())
        assert (tmp_path / "focusmap.txt").read_text() == MAP_HEAD
        assert s.req("GET", "/api/focusmap/status")[1] == {
            "state": "loaded", "records": 0, "dirty": False,
            "store_failed": False}
    finally:
        s.close()
    s = fake(binary, tmp_path)
    try:
        s.claim()
        assert s.req("GET", "/api/focusmap", raw=True) == \
            (200, MAP_HEAD.encode())
    finally:
        s.close()


def test_focusmap_delete_whose_store_fails_says_so(ctl):
    ctl.req("PUT", "/api/focusmap", LINE)
    (ctl.cwd / "focusmap.txt.tmp").mkdir()
    assert ctl.req("DELETE", "/api/focusmap") == (500, {
        "error": "the focus map is empty but not stored (the store failed)"})
    assert ctl.req("GET", "/api/focusmap", raw=True) == \
        (200, MAP_HEAD.encode())
    status = ctl.req("GET", "/api/focusmap/status")[1]
    assert status["dirty"] is True and status["store_failed"] is True
    (ctl.cwd / "focusmap.txt.tmp").rmdir()
    assert ctl.req("DELETE", "/api/focusmap") == (200, {"ok": True})
    assert (ctl.cwd / "focusmap.txt").read_text() == MAP_HEAD


def test_focusmap_put_with_store_merges_and_stores_it_at_once(binary,
                                                              tmp_path):
    s = fake(binary, tmp_path)
    try:
        s.claim()
        assert s.req("PUT", "/api/focusmap?store=1", LINE) == \
            (200, {"ok": True, "changed": 1})
        assert (tmp_path / "focusmap.txt").read_text() == MAP_ONE
        assert s.req("GET", "/api/focusmap/status")[1]["dirty"] is False
    finally:
        s.close()
    s = fake(binary, tmp_path)
    try:
        s.claim()
        assert s.req("GET", "/api/focusmap", raw=True) == \
            (200, MAP_ONE.encode())
    finally:
        s.close()


def test_focusmap_put_with_store_whose_store_fails_says_so(ctl):
    (ctl.cwd / "focusmap.txt.tmp").mkdir()
    assert ctl.req("PUT", "/api/focusmap?store=1", LINE) == (500, {
        "error": "the focus map is merged but not stored (the store failed)"})
    assert ctl.req("GET", "/api/focusmap", raw=True) == \
        (200, MAP_ONE.encode())
    status = ctl.req("GET", "/api/focusmap/status")[1]
    assert status["dirty"] is True and status["store_failed"] is True
    (ctl.cwd / "focusmap.txt.tmp").rmdir()
    assert ctl.req("PUT", "/api/focusmap?store=1", LINE)[0] == 200
    assert (ctl.cwd / "focusmap.txt").read_text() == MAP_ONE


def test_focusmap_corrupt_is_kept_aside(binary, tmp_path):
    (tmp_path / "focusmap.txt").write_text("garbage\n")
    s = fake(binary, tmp_path)
    try:
        s.claim()
        assert s.req("GET", "/api/focusmap/status")[1] == {
            "state": "corrupt", "records": 0, "dirty": False,
            "store_failed": False}
        assert (tmp_path / "focusmap.txt.bad").read_text() == "garbage\n"
        assert not (tmp_path / "focusmap.txt").exists()
        assert "ftwebd: focusmap.txt: kept as focusmap.txt.bad\n" in s.output()
        assert ("ftwebd: the focus map is corrupt (focusmap: the first line "
                "is not # focusmap 3): an empty one\n") in s.output()
    finally:
        s.close()


def test_focusmap_corrupt_unmoved_starts_empty_and_is_written_over(
        binary, tmp_path):
    (tmp_path / "focusmap.txt").write_text("garbage\n")
    (tmp_path / "focusmap.txt.bad").mkdir()
    (tmp_path / "focusmap.txt.bad" / "x").write_text("")
    s = fake(binary, tmp_path)
    try:
        s.claim()
        assert ("ftwebd: cannot rename focusmap.txt to focusmap.txt.bad "
                "(Is a directory)\n") in s.output()
        assert "kept as focusmap.txt.bad" not in s.output()
        assert s.req("GET", "/api/focusmap/status")[1]["state"] == "corrupt"
        s.req("PUT", "/api/focusmap", LINE)
        s.wait(s.add(preview()))
        s.wait_for(lambda: (tmp_path / "focusmap.txt").read_text() == MAP_ONE)
        assert s.req("GET", "/api/focusmap/status")[1]["store_failed"] is False
    finally:
        s.close()


def make_it_unreadable_even_to_root(path):
    path.symlink_to(path.name)


UNREADABLE_LEFT_IN_PLACE = r"^ftwebd: %s: cannot read \(.+\): left in place$"
NOT_WRITTEN_UNREADABLE = "ftwebd: %s: not written: it could not be read at start\n"
GOOD_FOCUS_TXT = "film = 1468601\nw = 268105\nfl = 317836\np = 0.00034799\n"


def test_focus_txt_unreadable_stays_in_place_on_the_built_in_curve(
        binary, tmp_path):
    focus = tmp_path / "focus.txt"
    make_it_unreadable_even_to_root(focus)
    s = fake(binary, tmp_path)
    try:
        s.claim()
        assert re.search(UNREADABLE_LEFT_IN_PLACE % "focus.txt", s.output(),
                         re.M), s.output()
        assert "ftwebd: focus.txt: none; the built-in curve\n" in s.output()
        assert s.req("PUT", "/api/focus.txt", GOOD_FOCUS_TXT)[0] != 200
        assert NOT_WRITTEN_UNREADABLE % "focus.txt" in s.output()
        assert focus.is_symlink() and not (tmp_path / "focus.txt.bad").exists()
    finally:
        s.close()


SET_WINDOW_PIXELS_AT = 22
SET_WINDOW_CCD_AT = 56
SET_WINDOW_LENS_AT = 60
FOCUS_TXT_WITH_THE_FILM_MOVED = GOOD_FOCUS_TXT.replace("film = 1468601",
                                                       "film = 1470601")


def ccd_and_lens_of_a_window_scanned(s, name):
    assert s.wait(s.add(scan_task(name=name)))["state"] == "done"
    scanned = [w for w in logged_set_window_data_hex(s)
               if set_window_field_hex(w, SET_WINDOW_PIXELS_AT) != "00000000"]
    return (int(set_window_field_hex(scanned[-1], SET_WINDOW_CCD_AT), 16),
            int(set_window_field_hex(scanned[-1], SET_WINDOW_LENS_AT), 16))


def ccd_and_lens_after_a_restart_with(binary, cwd, focus_txt):
    cwd.mkdir()
    (cwd / "focus.txt").write_text(focus_txt)
    s = fake(binary, cwd)
    try:
        s.claim()
        return ccd_and_lens_of_a_window_scanned(s, "w01")
    finally:
        s.close()


def test_focus_txt_put_moves_the_next_window_onto_it_without_a_restart(
        binary, ctl):
    on_the_built_in_curve = ccd_and_lens_of_a_window_scanned(ctl, "w01")
    assert ctl.req("PUT", "/api/focus.txt", FOCUS_TXT_WITH_THE_FILM_MOVED) \
        == (200, {"ok": True})
    after_the_put = ccd_and_lens_of_a_window_scanned(ctl, "w02")
    after_a_restart = ccd_and_lens_after_a_restart_with(
        binary, ctl.cwd / "restarted", FOCUS_TXT_WITH_THE_FILM_MOVED)
    assert after_a_restart != on_the_built_in_curve
    assert after_the_put == after_a_restart


def test_focus_txt_refused_leaves_the_curve_in_use(ctl):
    on_the_built_in_curve = ccd_and_lens_of_a_window_scanned(ctl, "w01")
    assert ctl.req("PUT", "/api/focus.txt", FOCUS_TXT_WITH_THE_FILM_MOVED) \
        == (200, {"ok": True})
    on_the_saved_curve = ccd_and_lens_of_a_window_scanned(ctl, "w02")
    assert on_the_saved_curve != on_the_built_in_curve
    assert ctl.req("PUT", "/api/focus.txt", "film = 1\n")[0] == 422
    assert (ctl.cwd / "focus.txt").read_text() == FOCUS_TXT_WITH_THE_FILM_MOVED
    assert ccd_and_lens_of_a_window_scanned(ctl, "w03") == on_the_saved_curve


KEPT_MOTOR_POSITIONS = (
    "".join("slot = %d %d %d %d\n" % (i, 300000 + i, 900000 - i, 25800)
            for i in range(20)) +
    "info = 0 Flextight\ninfo = 2\ninfo = 5 FP00804010\n")


def test_focus_txt_with_kept_motor_positions_is_accepted_and_moves_nothing(
        ctl):
    assert ctl.req("PUT", "/api/focus.txt", FOCUS_TXT_WITH_THE_FILM_MOVED) \
        == (200, {"ok": True})
    on_the_curve = ccd_and_lens_of_a_window_scanned(ctl, "w01")
    with_kept = FOCUS_TXT_WITH_THE_FILM_MOVED + KEPT_MOTOR_POSITIONS
    assert ctl.req("PUT", "/api/focus.txt", with_kept) == (200, {"ok": True})
    assert (ctl.cwd / "focus.txt").read_text() == with_kept
    assert ccd_and_lens_of_a_window_scanned(ctl, "w02") == on_the_curve
    assert ctl.req("PUT", "/api/focus.txt", with_kept + "slot = 20 1 2 3\n") \
        == (422, {"error": "focus file line %d: expected slot = 0 to 19, "
                  "then CCD, OPTIC and DRUM steps"
                  % (len(with_kept.splitlines()) + 1)})


def test_focusmap_unreadable_stays_in_place_and_is_not_overwritten(
        binary, tmp_path):
    focusmap = tmp_path / "focusmap.txt"
    make_it_unreadable_even_to_root(focusmap)
    s = fake(binary, tmp_path)
    try:
        s.claim()
        assert re.search(UNREADABLE_LEFT_IN_PLACE % "focusmap.txt",
                         s.output(), re.M), s.output()
        assert "kept as focusmap.txt.bad" not in s.output()
        s.req("PUT", "/api/focusmap", LINE)
        s.wait(s.add(preview()))
        s.wait_for(lambda: NOT_WRITTEN_UNREADABLE % "focusmap.txt"
                   in s.output())
        assert s.req("GET", "/api/focusmap/status")[1]["store_failed"] is True
        assert focusmap.is_symlink()
        assert not (tmp_path / "focusmap.txt.bad").exists()
    finally:
        s.close()


def test_focusmap_flushed_at_job_end(ctl):
    ctl.req("PUT", "/api/focusmap", LINE)
    assert not (ctl.cwd / "focusmap.txt").exists()
    ctl.wait(ctl.add(preview()))
    ctl.wait_for(lambda: (ctl.cwd / "focusmap.txt").exists())
    assert (ctl.cwd / "focusmap.txt").read_text() == MAP_ONE
    assert not (ctl.cwd / "focusmap.txt.tmp").exists()
    assert ctl.req("GET", "/api/focusmap/status")[1]["dirty"] is False
    before = (ctl.cwd / "focusmap.txt").stat().st_mtime_ns
    ctl.wait(ctl.add(preview(name="pv2")))
    time.sleep(0.5)
    assert (ctl.cwd / "focusmap.txt").stat().st_mtime_ns == before


def test_focusmap_flushed_on_stop(ctl):
    ctl.req("PUT", "/api/focusmap", LINE)
    ctl.p.send_signal(signal.SIGTERM)
    assert ctl.p.wait(timeout=20) == 0
    assert (ctl.cwd / "focusmap.txt").read_text() == MAP_ONE


HOLDERS = ROOT / "holders"
HOLDER_IDS = ["24x217", "3x6x6"]


def holders_dir_with(tmp_path, files):
    folder = tmp_path / "holders"
    folder.mkdir()
    for name, content in files.items():
        (folder / name).write_bytes(content)
    return folder


def read_holder_file(name):
    return (HOLDERS / name).read_bytes()


def test_holders_lists_the_embedded_definitions_as_written(binary, tmp_path):
    with fake(binary, tmp_path) as s:
        code, body = s.req("GET", "/api/holders", token="")
        assert code == 200
        assert list(body) == HOLDER_IDS
        for holder_id in HOLDER_IDS:
            assert body[holder_id] == json.loads(
                read_holder_file(holder_id + ".json"))


def test_holders_lists_a_broken_definition_too(binary, tmp_path):
    broken = json.loads(read_holder_file("3x6x6.json"))
    broken["end_mm"] = 1890
    folder = holders_dir_with(tmp_path, {
        "24x217.json": read_holder_file("24x217.json"),
        "3x6x6.json": json.dumps(broken).encode()})
    with fake(binary, tmp_path, args=("--holders", folder)) as s:
        code, body = s.req("GET", "/api/holders", token="")
        assert code == 200
        assert list(body) == HOLDER_IDS
        assert body["3x6x6"] == broken
        assert body["24x217"] == json.loads(read_holder_file("24x217.json"))


def test_holders_serves_bytes_that_are_not_one_object_as_a_string(
        binary, tmp_path):
    folder = holders_dir_with(tmp_path, {
        "a.json": b'{"label": "x", "ppi": ',
        "b.json": b'[1, 2]',
        "c.json": b'{"label": "q\\"\n\xff"}',
        "d.json": b'{"label": 1, "extra": [true, null, -1.5e3, {"k": "v"}]}',
        "e.json": b''})
    with fake(binary, tmp_path, args=("--holders", folder)) as s:
        code, body = s.req("GET", "/api/holders", token="")
        assert code == 200
        assert list(body) == ["a", "b", "c", "d", "e"]
        assert body["a"] == '{"label": "x", "ppi": '
        assert body["b"] == "[1, 2]"
        assert body["c"] == '{"label": "q\\"\n\xff"}'
        assert body["d"] == {"label": 1, "extra": [True, None, -1500.0,
                                                    {"k": "v"}]}
        assert body["e"] == ""


def test_holders_a_definition_longer_than_one_reply_piece_comes_back_whole(
        binary, tmp_path):
    long_label = json.dumps({"label": "L" * 9000, "ppi": 525, "end_mm": 232,
                             "width_mm": 32}).encode()
    padded = read_holder_file("24x217.json") + b" \n" * 5000
    not_an_object = b"[" + b"1, " * 4000 + b"1"
    folder = holders_dir_with(tmp_path, {
        "a.json": long_label, "b.json": padded, "c.json": not_an_object,
        "d.json": read_holder_file("3x6x6.json")})
    with fake(binary, tmp_path, args=("--holders", folder)) as s:
        code, body = s.req("GET", "/api/holders", token="", raw=True)
        assert code == 200
        text = body.decode()
        assert json.loads(text) == {
            "a": json.loads(long_label),
            "b": json.loads(read_holder_file("24x217.json")),
            "c": not_an_object.decode(),
            "d": json.loads(read_holder_file("3x6x6.json"))}
        assert '"a":' + long_label.decode() in text
        assert '"b":' + padded.decode() in text


def test_holders_a_folder_that_cannot_be_opened_stops_the_start(
        binary, tmp_path):
    with pytest.raises(RuntimeError, match="cannot open the folder .*nope"):
        fake(binary, tmp_path, args=("--holders", tmp_path / "nope"))


def test_holders_more_than_sixteen_files_stop_the_start(binary, tmp_path):
    folder = holders_dir_with(tmp_path, {
        "h%02d.json" % n: read_holder_file("24x217.json")
        for n in range(17)})
    with pytest.raises(RuntimeError, match="more than 16 holder files"):
        fake(binary, tmp_path, args=("--holders", folder))


def test_holders_a_definition_that_cannot_be_read_stops_the_start(
        binary, tmp_path):
    folder = holders_dir_with(tmp_path, {
        "24x217.json": read_holder_file("24x217.json")})
    (folder / "x.json").mkdir()
    with pytest.raises(RuntimeError, match="cannot read the file .*x.json"):
        fake(binary, tmp_path, args=("--holders", folder))
    (folder / "x.json").rmdir()
    (folder / "y.json").write_bytes(b"{}")
    (folder / "y.json").chmod(0)
    if not os.access(folder / "y.json", os.R_OK):
        with pytest.raises(RuntimeError,
                           match="cannot read the file .*y.json"):
            fake(binary, tmp_path, args=("--holders", folder))


def server_with_an_image_under_the_barcode(binary, tmp_path, env=None):
    image = tmp_path / "image.bin"
    image.write_bytes(struct.pack("<H", 2000) * (666 * 3 * 5))
    return server_keeping_data_until_acked(
        binary, tmp_path, env=dict(env or {}, FTIO_FAKE_IMAGE=str(image)))


def preview_set_windows(s):
    return [w for w in logged_set_window_data_hex(s)
            if set_window_field_hex(w, SET_WINDOW_DRUM_POSITION_AT) ==
            "000030d4" and
            set_window_field_hex(w, SET_WINDOW_LINES_AT) != "00000000"]


def test_task_without_a_holder_is_refused(ctl):
    no_holder = preview()
    del no_holder["holder"]
    assert ctl.req("POST", "/api/tasks", no_holder) == \
        (422, {"error": "needs holder"})
    no_holder = scan_task()
    del no_holder["holder"]
    assert ctl.req("POST", "/api/tasks", no_holder) == \
        (422, {"error": "needs holder"})
    assert ctl.req("POST", "/api/tasks", scan_task(holder="auto")) == \
        (422, {"error": "scan: a holder id, not auto"})
    assert ctl.tasks()["tasks"] == []


def test_preview_on_24x217_is_as_before(binary, tmp_path):
    s = server_with_an_image_under_the_barcode(binary, tmp_path)
    try:
        pv = s.add(preview(holder="24x217"))
        sc = records_per_scan(sock_all(s, pv))[0]
        assert s.wait(pv)["state"] == "done"
        assert (sc["header"]["ppi"], sc["header"]["lines"]) == ("525", "4795")
        assert sc["header"]["holder"] == "24x217"
        assert sc["end"]["holder_code"] == "770C"
        windows = preview_set_windows(s)
        assert [(set_window_field_hex(w, SET_WINDOW_RESOLUTION_AT),
                 set_window_field_hex(w, SET_WINDOW_LINES_AT))
                for w in windows] == [("00501bd0", "0000154d")], windows
    finally:
        s.close()


BARCODE_PASS_WINDOW = ("00501bd0", 658)
PARK_SET_WINDOW = FLEXCOLOR_SHUTDOWN_SET_WINDOW_AS_LOGGED.split()[-1]


def resolution_and_lines(windows):
    return [(set_window_field_hex(w, SET_WINDOW_RESOLUTION_AT),
             int(set_window_field_hex(w, SET_WINDOW_LINES_AT), 16))
            for w in windows]


def test_autodetect_770C_runs_the_barcode_pass_then_the_24x217_preview(
        binary, tmp_path):
    s = server_with_an_image_under_the_barcode(binary, tmp_path)
    try:
        pv = s.add(preview(holder="auto"))
        recs = sock_all(s, pv)
        scans = records_per_scan(recs)
        assert s.wait(pv)["state"] == "done"
        assert list(scans) == [0]
        assert [r[0] for r in recs].count(HEADER) == 1
        assert (scans[0]["header"]["ppi"], scans[0]["header"]["lines"],
                scans[0]["header"]["holder"]) == ("525", "4795", "24x217")
        assert recs[-1][2] == (b"crop=0 kept=4795 wanted=4795 "
                               b"holder_code=770C holder=24x217")
        assert resolution_and_lines(preview_set_windows(s)) == [
            BARCODE_PASS_WINDOW, ("00501bd0", 4795 + 658)]
    finally:
        s.close()


def test_autodetect_770B_previews_3x6x6(binary, tmp_path):
    s = server_with_an_image_under_the_barcode(
        binary, tmp_path, env={"FTIO_FAKE_HOLDER_CODE": "770B"})
    try:
        pv = s.add(preview(holder="auto"))
        recs = sock_all(s, pv)
        assert s.wait(pv)["state"] == "done"
        header = records_per_scan(recs)[0]["header"]
        assert (header["ppi"], header["lines"], header["holder"]) == \
            ("266.6667", "1979", "3x6x6")
        assert recs[-1][2] == (b"crop=0 kept=1979 wanted=1979 "
                               b"holder_code=770B holder=3x6x6")
        assert resolution_and_lines(preview_set_windows(s)) == [
            BARCODE_PASS_WINDOW, ("0028b0ab", 1979 + 334)]
    finally:
        s.close()


def autodetect_server(binary, tmp_path, env=None, args=()):
    image = tmp_path / "image.bin"
    image.write_bytes(struct.pack("<H", 2000) * (666 * 3 * 5))
    s = fake(binary, tmp_path, args=args, alive_ms=5000,
             env=dict(env or {}, FTIO_FAKE_IMAGE=str(image)))
    s.claim()
    return s


def assert_refused_after_the_barcode_pass_and_parked(s, task, reason):
    t = s.wait(s.add(task))
    assert (t["state"], t["reason"]) == ("failed", reason), t
    s.wait_for(lambda: logged_set_window_data_hex(s)[-1] == PARK_SET_WINDOW)
    assert resolution_and_lines(preview_set_windows(s)) == \
        [BARCODE_PASS_WINDOW]


@pytest.mark.parametrize("env, said", [
    ({"FTIO_FAKE_HOLDER_CODE": "7706"}, "holder code: 7706 (36x24x5)"),
    ({"FTIO_FAKE_HOLDER_CODE": "none"}, "holder code: none read"),
    ({"FTIO_FAKE_HOLDER_CODE": "770C",
      "FTIO_FAKE_HOLDER_CODE_SECOND": "770B"},
     "holder code: lines disagree, none taken"),
])
@pytest.mark.parametrize("then", ["home", "wait"])
def test_autodetect_refuses_an_unrecognized_holder(binary, tmp_path, env,
                                                   said, then):
    s = autodetect_server(binary, tmp_path, env=env)
    try:
        assert_refused_after_the_barcode_pass_and_parked(
            s, preview(holder="auto", then=then), "unrecognized holder")
        assert said in s.output()
    finally:
        s.close()


def test_autodetect_parks_after_a_scanner_error_in_the_barcode_pass(
        binary, tmp_path):
    s = autodetect_server(
        binary, tmp_path, env={"FTIO_FAKE_READ_ERROR_AT_LEAD_LINE": "100"})
    try:
        assert_refused_after_the_barcode_pass_and_parked(
            s, preview(holder="auto", then="wait"), "scan failed")
    finally:
        s.close()


def test_autodetect_parks_after_a_delete_during_the_barcode_pass(
        binary, tmp_path):
    s = autodetect_server(binary, tmp_path,
                          env={"FTIO_FAKE_LEAD_LINE_MS": "5"})
    try:
        tid = s.add(preview(holder="auto", then="wait"))
        s.wait_for(lambda: resolution_and_lines(preview_set_windows(s)) ==
                   [BARCODE_PASS_WINDOW])
        assert s.req("DELETE", "/api/tasks/%d" % tid)[1]["was"] == "stopping"
        t = s.wait(tid)
        assert (t["state"], t["reason"]) == ("stopped", "deleted"), t
        s.wait_for(lambda: logged_set_window_data_hex(s)[-1] == PARK_SET_WINDOW)
        assert resolution_and_lines(preview_set_windows(s)) == \
            [BARCODE_PASS_WINDOW]
    finally:
        s.close()


def test_autodetect_logs_a_preview_that_reads_another_code(binary, tmp_path):
    s = server_with_an_image_under_the_barcode(
        binary, tmp_path,
        env={"FTIO_FAKE_HOLDER_CODE_AFTER_THE_FIRST_PASS": "770B"})
    try:
        pv = s.add(preview(holder="auto"))
        recs = sock_all(s, pv)
        assert s.wait(pv)["state"] == "done"
        assert recs[-1][2] == (b"crop=0 kept=4795 wanted=4795 "
                               b"holder_code=770B holder=24x217")
        assert s.output().count(
            "holder code: the barcode pass read 770C, the preview read 770B"
            "\n") == 1
    finally:
        s.close()


def test_autodetect_refuses_a_broken_paired_definition(binary, tmp_path):
    folder = broken_3x6x6_holders(tmp_path)
    s = autodetect_server(binary, tmp_path, args=("--holders", folder),
                          env={"FTIO_FAKE_HOLDER_CODE": "770B"})
    try:
        for attempt in range(2):
            t = s.wait(s.add(preview(name="pv%d" % attempt, holder="auto")))
            assert (t["state"], t["reason"]) == \
                ("failed", "invalid holder definition"), t
            s.wait_for(lambda: logged_set_window_data_hex(s)[-1] ==
                       PARK_SET_WINDOW)
        assert resolution_and_lines(preview_set_windows(s)) == \
            [BARCODE_PASS_WINDOW, BARCODE_PASS_WINDOW]
        assert "holder definition 3x6x6: end_mm 1890 over 232" in s.output()
    finally:
        s.close()


def test_preview_on_3x6x6_runs_its_ppi_and_length(binary, tmp_path):
    s = server_with_an_image_under_the_barcode(binary, tmp_path)
    try:
        pv = s.add(preview(holder="3x6x6"))
        recs = sock_all(s, pv)
        sc = records_per_scan(recs)[0]
        assert s.wait(pv)["state"] == "done"
        assert sc["header"]["ppi"] == "266.6667"
        assert sc["header"]["lines"] == "1979"
        assert len(sc["image"]) == 1979
        assert recs[-1][2] == \
            b"crop=0 kept=1979 wanted=1979 holder_code=770C holder=3x6x6"
        windows = preview_set_windows(s)
        assert [(set_window_field_hex(w, SET_WINDOW_RESOLUTION_AT),
                 int(set_window_field_hex(w, SET_WINDOW_LINES_AT), 16))
                for w in windows] == [("0028b0ab", 1979 + 334)], windows
    finally:
        s.close()


def test_hand_pick_records_another_code_and_finishes(binary, tmp_path):
    s = server_with_an_image_under_the_barcode(
        binary, tmp_path, env={"FTIO_FAKE_HOLDER_CODE": "7706"})
    try:
        pv = s.add(preview(holder="3x6x6"))
        sc = records_per_scan(sock_all(s, pv))[0]
        assert s.wait(pv)["state"] == "done"
        assert sc["end"]["holder_code"] == "7706"
    finally:
        s.close()


def broken_3x6x6_holders(tmp_path, **changes):
    broken = json.loads(read_holder_file("3x6x6.json"))
    broken.update(changes or {"end_mm": 1890})
    return holders_dir_with(tmp_path, {
        "24x217.json": read_holder_file("24x217.json"),
        "3x6x6.json": json.dumps(broken).encode()})


def test_invalid_holder_definition_refuses_every_time(binary, tmp_path):
    folder = broken_3x6x6_holders(tmp_path)
    with fake(binary, tmp_path, args=("--holders", folder),
              alive_ms=5000) as s:
        s.claim()
        for attempt in range(2):
            for task in (preview(name="pv%d" % attempt, holder="3x6x6"),
                         scan_task(name="w%d" % attempt, holder="3x6x6")):
                t = s.wait(s.add(task))
                assert (t["state"], t["reason"]) == \
                    ("failed", "invalid holder definition"), t
        assert set(logged_set_window_data_hex(s)) <= {
            FLEXCOLOR_SHUTDOWN_SET_WINDOW_AS_LOGGED.split()[-1]}
        assert "holder definition 3x6x6: end_mm 1890 over 232" in s.output()


def preview_ends_invalid_definition(binary, tmp_path, changes, logged):
    folder = broken_3x6x6_holders(tmp_path, **changes)
    with fake(binary, tmp_path, args=("--holders", folder),
              alive_ms=5000) as s:
        s.claim()
        t = s.wait(s.add(preview(holder="3x6x6")))
        assert (t["state"], t["reason"]) == \
            ("failed", "invalid holder definition"), t
        assert logged in s.output()


def test_a_holder_too_wide_to_scan_is_an_invalid_definition(binary, tmp_path):
    preview_ends_invalid_definition(binary, tmp_path, {"width_mm": 136},
                                    "width_mm 136 over 135.3")


def test_a_preview_scale_over_the_ceiling_is_an_invalid_definition(
        binary, tmp_path):
    preview_ends_invalid_definition(binary, tmp_path, {"ppi": 300},
                                    "preview scale 3600 over 3524")


def test_frame_scan_ending_inside_the_3x6x6_holder_end_is_done(ctl):
    inside_188_5_mm = dict(QUICK_WINDOW, y=187000, h=1000)
    assert ctl.wait(ctl.add(scan_task(window=inside_188_5_mm,
                                      holder="3x6x6")))["state"] == "done"


def end_line_of(set_window_hex):
    return int(set_window_field_hex(set_window_hex, SET_WINDOW_FIRST_LINE_AT),
               16) + \
        int(set_window_field_hex(set_window_hex, SET_WINDOW_LINES_AT), 16)


@pytest.mark.parametrize("holder, end_um, ppi, holder_end_line", [
    ("3x6x6", 188500, 3461, 25684), ("24x217", 232000, 4001, 36544)])
def test_frame_scan_ending_at_the_holder_end_reaches_its_last_line(
        ctl, holder, end_um, ppi, holder_end_line):
    window = dict(QUICK_WINDOW, y=end_um - 1000, h=1000, ppi=ppi, bin=1)
    t = ctl.wait(ctl.add(scan_task(window=window, holder=holder)))
    assert t["state"] == "done", t
    assert end_line_of(scanned_set_windows(ctl)[-1]) == holder_end_line


def test_frame_scan_past_the_holder_end_is_refused(ctl):
    past_188_5_mm = dict(QUICK_WINDOW, y=187000, h=2000)
    code, e = ctl.req("POST", "/api/tasks",
                      scan_task(window=past_188_5_mm, holder="3x6x6"))
    assert code == 422 and "past the holder end" in e["error"], e
    assert ctl.tasks()["tasks"] == []
    assert ctl.wait(ctl.add(scan_task(window=past_188_5_mm,
                                      holder="24x217")))["state"] == "done"


FOCUS_READING_LINES = 4
ENDS_OF_A_SCAN = 2
ENDS_OF_HOME = 3
SINGLE_PASS_WINDOW = dict(QUICK_WINDOW, h=4000)


def single_pass(name, y=None, calibration=None, then="wait", **window):
    w = dict(SINGLE_PASS_WINDOW, **window)
    if y is not None:
        w["y"] = y
    task = sweep(name=name, then=then)
    task["window"] = w
    task["focus"]["crop"] = {"x": w["x"], "y": w["y"] + w["h"] // 2 - 100,
                             "w": w["w"], "h": 200}
    task["single_pass"] = True
    if calibration is not None:
        task["calibration"] = calibration
    return task


def scanned_single_pass(s, task):
    tid = s.add(task)
    d = DataSocket(s)
    d.open(tid)
    got = []
    answered = False
    while not got or not is_last_record_of_task(got[-1]):
        got.append(d.record())
        assert got[-1] is not None, d.close_code_and_reason
        d.ack(tid, got[-1][1] + 1)
        if got[-1][0] == END and got[-1][2].startswith(b"crop=3 ") and \
                not answered:
            answered = True
            s.wait(tid, ("waiting",))
            code, e = s.req("PUT", "/api/tasks/%d/focus" % tid, {"offset": 0})
            assert code < 300, e
    d.closing_handshake()
    assert s.wait(tid)["state"] == "done"
    return tid, records_per_scan(got)


def opened_and_ended_windows(s):
    sent = logged_set_window_data_hex(s)
    ends = [w for w in sent if w[22 * 2:26 * 2] == "00000000"]
    return len(sent) - len(ends), len(ends)


def test_single_pass_frames_share_one_window_and_one_calibration(
        binary, tmp_path):
    s = server_keeping_data_until_acked(binary, tmp_path)
    try:
        opened, ended = opened_and_ended_windows(s)
        first, one = scanned_single_pass(s, single_pass("w01", y=20000))
        assert opened_and_ended_windows(s) == (opened + 1, ended)
        later, two = scanned_single_pass(
            s, single_pass("w02", y=40000, calibration=first))
        earlier, three = scanned_single_pass(
            s, single_pass("w03", y=10000, calibration=first, then="home"))
        s.wait_for(lambda: opened_and_ended_windows(s) ==
                   (opened + 1, ended + ENDS_OF_HOME))
        assert [len(one[k]["cal"]) for k in (1, 2, 3, 0)] == [250, 0, 0, 0]
        assert one[1]["header"]["cal_task"] == str(first)
        for frame in (two, three):
            assert all(sc["cal"] == [] for sc in frame.values())
            assert frame[1]["header"]["cal_task"] == str(first)
            assert "cal_from" not in frame[1]["header"]
            assert [frame[k]["header"]["cal_from"] for k in (2, 3, 0)] == \
                ["1"] * 3
            assert [len(frame[k]["image"]) for k in (1, 2, 3)] == \
                [FOCUS_READING_LINES] * 3
            assert len(frame[0]["image"]) == int(frame[0]["header"]["lines"])
    finally:
        s.close()


@pytest.mark.parametrize("other", [
    {"ppi": 2000}, {"w": SINGLE_PASS_WINDOW["w"] - 1000}])
def test_a_single_pass_frame_of_another_window_starts_a_new_pass(
        binary, tmp_path, other):
    s = server_keeping_data_until_acked(binary, tmp_path)
    try:
        opened, ended = opened_and_ended_windows(s)
        first, _ = scanned_single_pass(s, single_pass("w01", y=20000))
        second, scans = scanned_single_pass(
            s, single_pass("w02", y=40000, calibration=first, **other))
        assert opened_and_ended_windows(s) == (opened + 2, ended + ENDS_OF_A_SCAN)
        assert len(scans[1]["cal"]) == 250
        assert scans[1]["header"]["cal_task"] == str(second)
        third, scans = scanned_single_pass(
            s, single_pass("w03", y=50000, calibration=first, **other))
        assert opened_and_ended_windows(s) == (opened + 2, ended + ENDS_OF_A_SCAN)
        assert scans[1]["header"]["cal_task"] == str(second)
    finally:
        s.close()


def test_a_task_without_single_pass_closes_the_window_and_scans_as_ever(
        binary, tmp_path):
    s = server_keeping_data_until_acked(binary, tmp_path)
    try:
        opened, ended = opened_and_ended_windows(s)
        scanned_single_pass(s, single_pass("w01", y=20000))
        tid = s.add(scan_task(name="w02", window=dict(SINGLE_PASS_WINDOW,
                                                      y=40000)))
        scan = records_per_scan(sock_all(s, tid))[0]
        assert s.wait(tid)["state"] == "done"
        assert len(scan["cal"]) == 250 and "cal_task" not in scan["header"]
        assert opened_and_ended_windows(s) == (opened + 2, ended + ENDS_OF_A_SCAN + ENDS_OF_HOME)
        sent = logged_set_window_data_hex(s)[-6:]
        assert [w[22 * 2:26 * 2] == "00000000" for w in sent] == \
            [True, True, False, True, True, True]
    finally:
        s.close()


def test_a_single_pass_deleted_before_its_scan_goes_home(binary, tmp_path):
    s = server_keeping_data_until_acked(binary, tmp_path)
    try:
        opened, ended = opened_and_ended_windows(s)
        tid = s.add(single_pass("w01", y=20000))
        d = DataSocket(s)
        d.open(tid)
        r = d.record()
        while not (r[0] == END and r[2].startswith(b"crop=3 ")):
            d.ack(tid, r[1] + 1)
            r = d.record()
        d.ack(tid, r[1] + 1)
        s.wait(tid, ("waiting",))
        assert opened_and_ended_windows(s) == (opened + 1, ended)
        assert s.req("DELETE", "/api/tasks/%d" % tid)[0] < 300
        s.wait_for(lambda: opened_and_ended_windows(s) ==
                   (opened + 1, ended + ENDS_OF_HOME))
        d.close()
    finally:
        s.close()


def test_single_pass_is_refused_where_it_means_nothing(ctl):
    code, e = ctl.req("POST", "/api/tasks", dict(scan_task(), single_pass=1))
    assert (code, e["error"]) == (422, "single_pass: true, or left out")
    code, e = ctl.req("POST", "/api/tasks", dict(scan_task(), calibration=1))
    assert (code, e["error"]) == (422, "calibration: only with single_pass")
