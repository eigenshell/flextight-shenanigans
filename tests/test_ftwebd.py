# SPDX-License-Identifier: GPL-2.0-or-later
"""ftwebd, Sancho's web server, on ftio's scripted fake scanner
(ftwebd_fake, as ft_fake): the session lock and its token checks, the
viewer's metadata-only routes, the task queue's JSON routes and every
refusal, a focus sweep answered over HTTP, the end of a job (controller
gone, take-over), the event stream, the ledger, strip.resume, a failed
park, the microcode at start, a clean stop, and one share window's data
stream byte for byte as ft wrote its files
(tests/fixtures/ftwebd/share_window.json); the data socket itself (every
record from 0, a newer socket that resumes without loss or duplicate, a
full ring that pauses the scanner, no scan file under strips/); also
the page's files and the strip files' checks, as before."""
import base64
import hashlib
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
import threading
import time
import urllib.error
import urllib.parse
import urllib.request
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parent.parent
SRC = ROOT / "sancho" / "server"
FIX = ROOT / "tests" / "fixtures" / "ftwebd"
sys.path.insert(0, str(ROOT / "tests" / "fixtures"))
from webdav_fake import Dav  # noqa: E402
pytestmark = pytest.mark.skipif(
    shutil.which("make") is None or shutil.which("cc") is None or
    sys.platform == "win32", reason="needs make, a C compiler and POSIX")

# pinned: the park's SetWindow (FlexColor's shutdown descriptor, EXIT_WIN
# in sancho/sc_motion.c) as the fake logs it
PARK = ("0 80 84 24000000000000540000 "
        "000000000000004c00000225510000000000000000000000000000000000"
        "00000000000000000000000000000000000000000001000200010006b731"
        "000da8e400005fb40000000200001e0001010000000000b4")
# the fake's poll (ScannerReady)
POLL = "0 40 2 df0000000200"
# a short controller life for the tests (ftwebd --session-alive-ms)
ALIVE_MS = 600
# a window the fake scans in a moment: 2 x 1 mm at 1000 ppi
WINDOW = {"x": 5000, "y": 5000, "w": 2000, "h": 1000, "ppi": 1000, "bin": 0}
CROP = {"x": 5000, "y": 5000, "w": 2000, "h": 500}


@pytest.fixture(scope="module")
def binary():
    r = subprocess.run(["make", "-C", str(SRC), "ftwebd_fake"],
                       capture_output=True, text=True)
    assert r.returncode == 0, r.stdout + r.stderr
    return SRC / "ftwebd_fake"


def free_port():
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


def insecure():
    """TLS that takes the fake's self-signed certificate"""
    ctx = ssl.create_default_context()
    ctx.check_hostname = False
    ctx.verify_mode = ssl.CERT_NONE
    return ctx


class Server:
    """ftwebd_fake in cwd; devs: the fake's personas"""

    def __init__(self, binary, cwd, args=(), devs="micro-scan", env=None,
                 alive_ms=ALIVE_MS, auto_ack=False):
        """auto_ack: each data record freed as it is pushed (a page that
        saves at once: fake() below), so a test that reads no stream
        never fills the ring; False (a page that reads the data stream,
        and the data stream's own tests): records wait for their ack"""
        self.cwd = Path(cwd)
        self.log = self.cwd / "cdb.log"
        env = dict(os.environ, FTIO_FAKE_DEVS=devs,
                   FTIO_FAKE_LOG=str(self.log), **(env or {}))
        env.setdefault("FTIO_FAKE_IMAGE", "")
        if auto_ack:
            env.setdefault("FTWEBD_FAKE_AUTO_ACK", "1")
        self.token = ""
        # ftwebd_fake --tls: https on its port (its certificate made in
        # cwd, not checked here)
        self.scheme = "https" if "--tls" in [str(a) for a in args] \
            else "http"
        # a free port, asked of the OS; another test (pytest -n) may take
        # it before ftwebd binds it: then again on a new one
        for _ in range(5):
            if self.start(binary, args, env, alive_ms):
                return
        raise RuntimeError("ftwebd found no free port: " + self.output())

    def start(self, binary, args, env, alive_ms):
        """ftwebd on a free port; False when the port was taken first"""
        self.port = free_port()
        self.out = open(self.cwd / "ftwebd.out", "wb")
        self.p = subprocess.Popen(
            [str(binary), "--port", str(self.port),
             "--www", str(ROOT / "quixote" / "www"),
             "--session-alive-ms", str(alive_ms), *map(str, args)],
            cwd=self.cwd, env=env, stdout=self.out, stderr=subprocess.STDOUT)
        # up once it says its URL (printed after listen): a connect alone
        # could reach another test's ftwebd on a port taken first
        ready = re.compile(r"^ftwebd: https?://.*:%d/ " % self.port, re.M)
        t0 = time.time()
        while time.time() - t0 < 10:
            if ready.search(self.output()):
                return True
            if self.p.poll() is not None:
                self.out.close()
                if "cannot listen on port" in self.output():
                    return False
                raise RuntimeError("ftwebd exited: " + self.output())
            time.sleep(0.02)
        raise RuntimeError("ftwebd did not start")

    def output(self):
        return (self.cwd / "ftwebd.out").read_text(errors="replace")

    def req(self, method, path, body=None, raw=False, token=None,
            headers=None):
        """(code, JSON or bytes); token: None = self.token, "" = none"""
        data = None
        if isinstance(body, dict) and path.startswith("/api/strips"):
            data = urllib.parse.urlencode(body).encode()
        elif isinstance(body, dict):
            data = json.dumps(body).encode()
        elif isinstance(body, str):
            data = body.encode()
        r = urllib.request.Request("%s://127.0.0.1:%d%s"
                                   % (self.scheme, self.port, path),
                                   data=data, method=method)
        token = self.token if token is None else token
        if token:
            r.add_header("X-Sancho-Token", token)
        for k, v in (headers or {}).items():
            r.add_header(k, v)
        try:
            with urllib.request.urlopen(
                    r, timeout=10,
                    context=insecure() if self.scheme == "https"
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

    def close(self):
        if self.p.poll() is None:
            self.p.kill()
        self.p.wait()
        self.out.close()


def fake(binary, cwd, **kw):
    """Server with auto_ack on unless said: for the tests that read no
    data stream"""
    kw.setdefault("auto_ack", True)
    return Server(binary, cwd, **kw)


def strip(s, name="a"):
    (s.cwd / "strips" / name).mkdir(parents=True, exist_ok=True)


def preview(name="pv", strip="a", then="home"):
    return {"strip": strip, "kind": "preview", "name": name, "then": then}


def share(name="w01", strip="a", offset=0, then="home", frames=(3, 4),
          window=WINDOW):
    return {"strip": strip, "kind": "share", "name": name, "window": window,
            "focus": {"offset": offset}, "frames": list(frames),
            "then": then}


def archive(name="01", strip="a", out=None, conn=None, note=None, then="home",
            window=WINDOW, offset=0):
    t = {"strip": strip, "kind": "archive", "name": name, "dir": strip,
         "window": window, "focus": {"offset": offset}, "frames": [1],
         "then": then}
    if conn:
        t["conn"] = conn
        if out is not None:          # out="local" + conn: the both case
            t["out"] = out
    else:
        t["out"] = out or "local"    # a local archive is explicit
    if note:
        t["note"] = note
    return t


def sweep(name="w01", strip="a", offsets=(-500, 0, 500), then="home"):
    return {"strip": strip, "kind": "share", "name": name, "window": WINDOW,
            "focus": {"sweep": list(offsets), "crop": CROP},
            "frames": [2], "then": then}


@pytest.fixture
def srv(binary, tmp_path):
    s = fake(binary, tmp_path)
    yield s
    s.close()


@pytest.fixture
def ctl(srv):
    """srv with strip a and the session claimed"""
    strip(srv)
    srv.claim()
    return srv


class Stream:
    """the event stream on a raw socket: [(id, event, data)]"""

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
        """the next event (comments skipped)"""
        while True:
            block = self.read_until(b"\n\n", secs).decode()
            if block.startswith(":"):
                continue
            f = dict(l.split(": ", 1) for l in block.split("\n"))
            return int(f["id"]), f["event"], json.loads(f["data"])

    def until(self, ok, secs=10):
        seen = []
        t0 = time.time()
        while time.time() - t0 < secs:
            e = self.event(secs)
            seen.append(e)
            if ok(e):
                return seen
        raise RuntimeError("not seen")

    def close(self, reset=False):
        if reset:   # RST: the peer is gone at once
            self.c.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER,
                              struct.pack("ii", 1, 0))
        self.c.close()


# --- the data socket (sancho/server/data_socket.h) ---

# the record types, pinned (the page reads the same numbers)
HEADER, CAL, FAUL, IMAGE, END, ERROR = 1, 2, 3, 4, 5, 6

# RFC 6455 section 1.3
GUID = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11"
# the close codes, pinned (ws.h, data_socket.h; stream.js reads 4409
# and 4410 as final)
CLOSE_NORMAL, CLOSE_PROTOCOL, CLOSE_UNSUPPORTED, CLOSE_TOO_BIG = \
    1000, 1002, 1003, 1009
CLOSE_REPLACED, CLOSE_BAD, CLOSE_NO_TOKEN, CLOSE_NOT_CONTROLLER = \
    4000, 4400, 4401, 4403
CLOSE_NO_TASK, CLOSE_ARCHIVE, CLOSE_GONE, CLOSE_BUSY = 4404, 4409, 4410, 4503


class Sock:
    """the data socket (GET /api/data, a WebSocket) on a raw socket, as
    the page speaks it: hello <token> first, then open and ack, masked
    text frames; its records as (type, index, payload). tls: over https
    (ftwebd_fake --tls)"""

    def __init__(self, s, token=None, hello=True, tls=False):
        self.c = socket.create_connection(("127.0.0.1", s.port), 5)
        if tls:
            self.c = insecure().wrap_socket(self.c,
                                            server_hostname="127.0.0.1")
        key = base64.b64encode(os.urandom(16)).decode()
        self.c.sendall(("GET /api/data HTTP/1.1\r\nHost: 127.0.0.1\r\n"
                        "Upgrade: websocket\r\nConnection: Upgrade\r\n"
                        "Sec-WebSocket-Key: %s\r\n"
                        "Sec-WebSocket-Version: 13\r\n\r\n" % key).encode())
        self.c.settimeout(0.2)
        # what came, and where the unread part starts (no copy a frame)
        self.buf = bytearray()
        self.at = 0
        self.eof = False
        # Sancho's close frame: (code, reason) once it came
        self.closed = None
        # pings heard; answered with a pong unless answer_pings is False
        self.pings = 0
        self.answer_pings = True
        head = self.take_until(b"\r\n\r\n")
        self.status = int(head.split()[1])
        self.head = head
        if self.status != 101:
            return
        want = base64.b64encode(hashlib.sha1((key + GUID).encode()).digest())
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
            self.buf += d
            return d
        return None

    def take_until(self, mark, secs=10):
        t0 = time.time()
        while self.buf.find(mark, self.at) < 0:
            if time.time() - t0 > secs or self.fill(secs) == b"":
                raise RuntimeError("no %r in %r" % (mark, self.buf[-300:]))
        end = self.buf.find(mark, self.at)
        head = bytes(self.buf[self.at:end])
        self.at = end + len(mark)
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

    def parse(self):
        """one whole frame of Sancho's (op, payload), or None for more"""
        b, o = self.buf, self.at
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
        self.at = at + n
        if self.at > 1 << 20:
            del self.buf[:self.at]
            self.at = 0
        return op, payload

    def frame(self, secs=10):
        """Sancho's next frame (op, payload); None at the connection's
        end"""
        t_end = time.time() + secs
        while True:
            f = self.parse()
            if f is not None:
                return f
            if self.eof:
                return None
            if time.time() > t_end:
                raise RuntimeError("no frame")
            self.fill(0.2)

    def record(self, secs=10):
        """the next record, pings answered (answer_pings); None once
        Sancho closed (self.closed: its code and reason) or the
        connection ended"""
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
                self.pings += 1
                if self.answer_pings:
                    self.send_frame(10, p)
            elif op == 8:
                code = struct.unpack(">H", p[:2])[0] if len(p) >= 2 else None
                self.closed = (code, p[2:].decode())
                return None
            else:
                assert op == 10, op

    def idle(self, secs):
        """True when no record came for secs (pings answered)"""
        try:
            self.record(secs)
        except RuntimeError:
            return True
        return False

    def close_code(self, secs=10):
        """the code Sancho closed with (records before it skipped); None:
        the connection ended without a close frame"""
        while self.record(secs) is not None:
            pass
        return self.closed[0] if self.closed else None

    def bye(self):
        """the closing handshake: a close frame (1000), Sancho's back"""
        self.send_frame(8, struct.pack(">H", CLOSE_NORMAL))
        assert self.close_code(5) == CLOSE_NORMAL
        self.c.close()

    def close(self):
        self.c.close()


def last_record(r):
    """a task's last record: an ERROR, or the END of its window or
    preview (crop=0; a focus crop's END has crop=k, k > 0)"""
    if r[0] == ERROR:
        return True
    m = re.match(rb"crop=(\d+)", r[2])
    return r[0] == END and (m is None or int(m.group(1)) == 0)


def sock_all(s, tid, frm=0, ack_every=16, secs=60, tls=False):
    """every record of task tid from frm on over the data socket, acked
    as they come and at its last (last_record)"""
    d = Sock(s, tls=tls)
    assert d.status == 101, d.head
    d.open(tid, frm)
    got = []
    t_end = time.time() + secs
    while True:
        assert time.time() < t_end, "the task never ended"
        r = d.record(secs)
        assert r is not None, d.closed
        got.append(r)
        if len(got) % ack_every == 0 or last_record(r):
            d.ack(tid, r[1] + 1)
        if last_record(r):
            break
    d.bye()
    return got


def text(payload):
    return payload.decode()


def keys(payload):
    return dict(l.split("=", 1) for l in text(payload).splitlines())


def scans(records):
    """the records per scan: {crop: {header, faul, cal, image, end}}"""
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


def scan_files(scan):
    """one scan's stream as ft's files were: .raw, .raw.cal, .raw.faul,
    .raw.txt (the keys in ft's order, kept from END)"""
    h = scan["header"]
    txt = "".join("%s=%s\n" % (k, h[k] if k != "kept" else scan["end"]["kept"])
                  for k in ("preset", "ppi", "px", "x", "lines", "y", "bin",
                            "blklen", "kept", "cal_lines", "ccd", "optic",
                            "lamp"))
    return {".raw": b"".join(scan["image"]), ".raw.cal": b"".join(scan["cal"]),
            ".raw.faul": scan["faul"], ".raw.txt": txt.encode()}


def no_scan_files(s):
    """nothing but the small state files under strips/"""
    for p in (s.cwd / "strips").rglob("*"):
        assert p.is_dir() or p.name.startswith("strip.") and \
            not p.name.startswith("strip.raw"), p


def data_server(binary, tmp_path, **kw):
    """ftwebd_fake whose data stays until a reader acks it; a controller
    alive long enough for a test that pauses on purpose"""
    s = Server(binary, tmp_path, auto_ack=False, alive_ms=5000, **kw)
    strip(s)
    s.claim()
    return s


def test_data_full_ring_pauses_the_scanner(binary, tmp_path):
    """a window far over the ring: unread, the scan waits (no more READs
    go to the fake) and stays running; read, it finishes whole"""
    s = data_server(binary, tmp_path)
    try:
        big = dict(WINDOW, w=20000, h=4000)
        tid = s.add(share(window=big))
        def reads():
            return len([l for l in s.cdb() if l.split()[3].startswith("28")])
        s.wait_for(lambda: reads() > 0)
        time.sleep(1.0)
        n = reads()
        time.sleep(1.0)
        assert reads() == n
        assert s.task(tid)["state"] == "running"
        recs = sock_all(s, tid)
        assert s.wait(tid)["state"] == "done"
        assert reads() > n
        sc = scans(recs)[0]
        assert len(sc["image"]) == int(sc["header"]["lines"])
        assert sc["end"]["kept"] == sc["header"]["lines"]
    finally:
        s.close()


def test_data_no_scan_files_after_preview_and_share(binary, tmp_path):
    s = data_server(binary, tmp_path)
    try:
        pv = s.add(preview(then="wait"))
        recs = sock_all(s, pv)
        assert s.wait(pv)["state"] == "done"
        sc = scans(recs)[0]
        assert sc["header"]["preset"] == "preview"
        assert sc["header"]["ppi"] == "525"
        assert len(sc["image"]) == 4795
        sh = s.add(share())
        sock_all(s, sh)
        assert s.wait(sh)["state"] == "done"
        no_scan_files(s)
        assert sorted(p.name for p in (s.cwd / "strips" / "a").iterdir()) \
            == []
    finally:
        s.close()


def sqrt1(sample, offset=0):
    """the spec's sqrt1 code of one sample above its channel's dark
    offset (notes/specs/2026-11-17-preview-8bit-design.md), computed
    here: not libft's table"""
    above = min(max(sample - offset, 0), 16383)
    return min(255, math.floor(255 * math.sqrt(above / 16383) + 0.5))


def dark_offsets(cal):
    """the dark offsets (R, G, B) from a scan's CAL lines, computed here:
    per channel the lowest sample of the first 100 lines minus 8, floored
    at 0; no lines: 0"""
    lowest = [None] * 3
    for line in cal[:100]:
        v = struct.unpack("<%dH" % (len(line) // 2), line)
        for c in range(3):
            m = min(v[c::3])
            lowest[c] = m if lowest[c] is None else min(lowest[c], m)
    return [max(m - 8, 0) if m is not None else 0 for m in lowest]


def test_preview_image_lines_are_sqrt1(binary, tmp_path):
    """the preview task's IMAGE lines go out one byte a sample (666 px x 3
    = 1998 B), each sample's sqrt1 code above its channel's dark offset
    (from the CAL lines that came before), samples above 14 bits as the
    top code; its HEADER says bits=8, encoding=sqrt1; CAL and FAUL stay
    16-bit; a share window's lines stay 16-bit (bits=16, linear)"""
    per_line = 666 * 3
    # five lines over the whole 14-bit range, two samples far above it
    # (above 16383 + the dark offset: the top code)
    samples = [(i * 37) % 16384 for i in range(5 * per_line)]
    samples[3], samples[4] = 40000, 65535
    image = tmp_path / "image.bin"
    image.write_bytes(struct.pack("<%dH" % len(samples), *samples))
    s = data_server(binary, tmp_path, env={"FTIO_FAKE_IMAGE": str(image)})
    try:
        pv = s.add(preview(then="wait"))
        sc = scans(sock_all(s, pv))[0]
        assert s.wait(pv)["state"] == "done"
        h = sc["header"]
        assert (h["preset"], h["px"], h["blklen"], h["bits"],
                h["encoding"]) == ("preview", "666", "3996", "8", "sqrt1")
        assert len(sc["image"]) == 4795
        assert all(len(l) == 1998 for l in sc["image"])
        offsets = dark_offsets(sc["cal"])
        # the fake's dark lines are not 0: the offsets do something
        assert any(offsets), offsets
        want = [bytes(sqrt1(v, offsets[i % 3]) for i, v in
                      enumerate(samples[k * per_line:(k + 1) * per_line]))
                for k in range(5)]
        # each line one of the file's five, encoded; all five come round
        assert all(l in want for l in sc["image"])
        assert {want.index(l) for l in sc["image"]} == set(range(5))
        assert want[0][3:5] == b"\xff\xff"
        assert all(len(l) == 3996 for l in sc["cal"])
        assert len(sc["cal"]) == 250 and len(sc["faul"]) == 318
        sh = s.add(share())
        hs = scans(sock_all(s, sh))[0]["header"]
        assert s.wait(sh)["state"] == "done"
        assert (hs["bits"], hs["encoding"]) == ("16", "linear")
    finally:
        s.close()


def test_data_stopped_task_sends_error(binary, tmp_path):
    """a deleted waiting sweep: its crops' records dropped, one ERROR,
    then nothing (the socket stays, idle)"""
    s = data_server(binary, tmp_path)
    try:
        tid = s.add(sweep())
        # three crops are more than the ring: read them as they come
        d = Sock(s)
        d.open(tid)
        got = []
        while not got or got[-1][0] != END or \
                not got[-1][2].startswith(b"crop=3 "):
            got.append(d.record())
            if len(got) % 16 == 0:
                d.ack(tid, got[-1][1] + 1)
        d.ack(tid, got[-1][1] + 1)
        s.wait(tid, ("waiting",))
        assert sorted(scans(got)) == [1, 2, 3]
        assert [r[1] for r in got] == list(range(len(got)))
        assert s.req("DELETE", "/api/tasks/%d" % tid)[1]["was"] == "stopping"
        r = d.record()
        assert r[0] == ERROR and r[1] == got[-1][1] + 1
        assert r[2] == b"stopped"
        d.ack(tid, r[1] + 1)
        assert d.idle(0.5)
        d.bye()
        no_scan_files(s)
    finally:
        s.close()


def test_http_data_routes_are_gone(ctl):
    """records and acks go over the data socket only"""
    assert ctl.req("GET", "/api/tasks/1/data?from=0", raw=True)[0] == 404
    assert ctl.req("POST", "/api/tasks/1/ack?record=0", raw=True)[0] == 404


def test_socket_handshake(ctl):
    """GET /api/data upgrades (Sec-WebSocket-Accept is base64(SHA-1(key
    + GUID)), checked by Sock); a GET of it without Upgrade is 400"""
    d = Sock(ctl)
    assert d.status == 101
    d.bye()
    assert ctl.req("GET", "/api/data", raw=True)[0] == 400


def test_socket_refusals(ctl):
    """hello <token> first (none 4401, another's 4403); open <task>
    <from> of a task that is (4404) and well formed (4400); text frames
    only (1003), masked and whole (1002), at most 256 bytes (1009); an
    unknown word 4400"""
    def refused(token, *frames):
        d = Sock(ctl, hello=False)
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
    """open from 0: every record once, in order, one binary frame each,
    to the END; all acked, open from the next index: nothing (the
    socket stays); from 0 again: gone (4410)"""
    s = data_server(binary, tmp_path)
    try:
        tid = s.add(share())
        recs = sock_all(s, tid)
        assert s.wait(tid)["state"] == "done"
        assert [r[1] for r in recs] == list(range(len(recs)))
        sc = scans(recs)
        assert list(sc) == [0]
        assert len(sc[0]["cal"]) == 250 and len(sc[0]["image"]) == 39
        assert recs[-1][0] == END
        no_scan_files(s)
        d = Sock(s)
        d.open(tid, len(recs))
        assert d.idle(0.5)
        d.open(tid, 0)
        assert d.close_code() == CLOSE_GONE
        d.close()
    finally:
        s.close()


def test_socket_newer_takes_over_and_resumes(binary, tmp_path):
    """a page that read some and reloaded: its new socket's hello takes
    over (4000 to the older); open from n gives n on, once each, in
    order; an ack past the newest frees all"""
    s = data_server(binary, tmp_path)
    try:
        tid = s.add(share())
        first = Sock(s)
        first.open(tid)
        got = [first.record() for _ in range(100)]
        assert [r[1] for r in got] == list(range(100))
        first.ack(tid, 60)
        second = Sock(s)
        assert first.close_code() == CLOSE_REPLACED
        first.close()
        second.open(tid, 60)
        rest = []
        while not rest or not last_record(rest[-1]):
            r = second.record()
            assert r is not None, second.closed
            rest.append(r)
            if len(rest) % 16 == 0:
                second.ack(tid, r[1] + 1)
        assert [r[1] for r in rest] == list(range(60, 60 + len(rest)))
        whole = got[:60] + rest
        assert [r[1] for r in whole] == list(range(len(whole)))
        assert whole[-1][0] == END and len(scans(whole)[0]["image"]) == 39
        second.ack(tid, 4294967295)
        assert s.wait(tid)["state"] == "done"
        second.bye()
    finally:
        s.close()


def test_socket_full_ring_and_fast_reader(binary, tmp_path):
    """a preview read by a reader that acks each record at once: whole,
    and the scanner waited for it only briefly (the stall log: no wait
    of 250 ms or more; the HTTPS acks gave 132 of 100-400 ms)"""
    s = data_server(binary, tmp_path)
    try:
        pv = s.add(preview(then="wait"))
        recs = sock_all(s, pv, ack_every=1)
        assert s.wait(pv)["state"] == "done"
        assert len(scans(recs)[0]["image"]) == 4795
        m = re.search(r"data: scanner waited for the page (\d+)x, (\d+) ms "
                      r"in all, longest (\d+) ms", s.output())
        assert m, s.output()[-2000:]
        assert int(m.group(3)) < 250, m.group(0)
    finally:
        s.close()


def test_socket_ping_timeout(binary, tmp_path):
    """Sancho pings every --socket-ping-ms; a page silent for twice that
    is dead: its socket ends (no close frame, nobody listens); one that
    answers stays"""
    s = data_server(binary, tmp_path, args=("--socket-ping-ms", 200))
    try:
        quiet = Sock(s)
        quiet.answer_pings = False
        t0 = time.time()
        assert quiet.record(5) is None
        assert quiet.pings >= 1 and quiet.closed is None
        assert time.time() - t0 < 2
        quiet.close()
        live = Sock(s)
        assert live.idle(1.5)
        assert live.pings >= 5
        live.bye()
    finally:
        s.close()


def test_socket_over_tls(binary, tmp_path):
    """https (ftwebd_fake --tls): the upgrade and the records over TLS,
    the acks read as they come (TLS receive_within)"""
    s = Server(binary, tmp_path, args=("--tls",), alive_ms=5000)
    try:
        strip(s)
        s.claim()
        tid = s.add(share())
        recs = sock_all(s, tid, tls=True)
        assert [r[1] for r in recs] == list(range(len(recs)))
        assert recs[-1][0] == END
        assert s.wait(tid)["state"] == "done"
    finally:
        s.close()


def test_socket_hello_deadline_and_pending_cap(ctl):
    """a socket with no valid hello is closed 4401 about 5 s after its
    101 (DATA_SOCKET_HELLO_MS); two not yet greeted at a time, a third
    refused 503 before the Upgrade; a greeted one counts no more"""
    greeted = Sock(ctl)
    t0 = time.time()
    a, b = Sock(ctl, hello=False), Sock(ctl, hello=False)
    assert a.status == 101 and b.status == 101
    third = Sock(ctl, hello=False)
    assert third.status == 503, third.head
    third.close()
    assert a.close_code(10) == CLOSE_NO_TOKEN
    assert 4.5 < time.time() - t0 < 7
    assert b.close_code(2) == CLOSE_NO_TOKEN
    a.close()
    b.close()
    # their slots free once they are closed: room again
    d = Sock(ctl, hello=False)
    assert d.status == 101
    greeted.bye()
    d.text("hello " + ctl.token)
    d.bye()


def test_socket_close_code_survives_acks(binary, tmp_path):
    """a page that keeps acking while Sancho closes 4410 still gets the
    close frame: Sancho reads and drops its frames until the page's
    close or its end (DATA_SOCKET_LINGER_MS), no reset beating the code
    to the page, and the page's close back ends the connection clean"""
    s = data_server(binary, tmp_path)
    try:
        tid = s.add(share())
        recs = sock_all(s, tid)
        assert s.wait(tid)["state"] == "done"
        for _ in range(3):
            d = Sock(s)
            lock = threading.Lock()
            stop = threading.Event()

            def acks():
                while not stop.is_set():
                    try:
                        with lock:
                            d.ack(tid, len(recs))
                    except OSError:
                        return
            t = threading.Thread(target=acks)
            t.start()
            time.sleep(0.1)
            with lock:
                d.open(tid, 0)
            # the acks go on a while before the page reads
            time.sleep(0.3)
            try:
                assert d.close_code() == CLOSE_GONE
            finally:
                stop.set()
                t.join()
            # the page's close back: Sancho read the acks meanwhile, so
            # the connection ends clean (no reset)
            d.send_frame(8, struct.pack(">H", CLOSE_GONE))
            d.c.settimeout(5)
            while d.c.recv(65536):
                pass
            d.close()
    finally:
        s.close()


def test_boot_id_across_a_restart(binary, tmp_path):
    """the snapshot and the queue and session events carry this run's
    boot id next to rev; a restarted ftwebd has another (rev starts
    again), and a stream resumed from an earlier run's id (past the
    newest) starts fresh"""
    s = fake(binary, tmp_path)
    try:
        strip(s)
        s.claim()
        s.wait(s.add(preview()))
        snap = s.req("GET", "/api/tasks")[1]
        first = snap["boot"]
        st = Stream(s)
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

def test_body_unit():
    """the JSON reader and writer's own tests (sancho/server/test)"""
    r = subprocess.run(["make", "-C", str(SRC), "test"], capture_output=True,
                       text=True)
    assert r.returncode == 0, r.stdout + r.stderr
    assert "test/test_body.c: " in r.stdout


# --- the session lock (spec section 6) ---

def test_claim_table(binary, tmp_path):
    s = fake(binary, tmp_path)
    try:
        strip(s)
        first = s.claim()
        assert re.fullmatch(r"[0-9a-f]{32}", first["token"])
        assert first["epoch"] == 1
        # the controller again: the same token
        assert s.req("POST", "/api/session")[1] == first
        # idle, controller alive: held
        assert s.req("POST", "/api/session", token="") == \
            (409, {"error": "held"})
        # a job, controller alive: busy (a sweep waits for its answer)
        tid = s.add(sweep())
        s.wait(tid, ("waiting",))
        assert s.req("POST", "/api/session", token="") == \
            (409, {"error": "busy"})
        assert s.req("DELETE", "/api/session") == (409, {"error": "busy"})
        # a job, controller gone: the job ends, then granted
        time.sleep(ALIVE_MS / 1000 + 0.3)
        s.wait(tid, ("stopped",))
        code, b = s.req("POST", "/api/session", token="")
        assert code == 200 and b["epoch"] == 2 and b["token"] != s.token
        old, s.token = s.token, b["token"]
        assert s.task(tid)["reason"] == "job ended"
        assert s.req("DELETE", "/api/session", token=old)[0] == 403
        # released: the next claim is granted at once
        assert s.req("DELETE", "/api/session") == (200, {"ok": True})
        code, b = s.req("POST", "/api/session", token="")
        assert code == 200 and b["epoch"] == 3
        # idle, controller gone: granted
        time.sleep(ALIVE_MS / 1000 + 0.1)
        code, b = s.req("POST", "/api/session", token="")
        assert code == 200 and b["epoch"] == 4
    finally:
        s.close()


def test_force_takes_over_and_ends_the_job(ctl):
    a = ctl.token
    tid = ctl.add(sweep())
    ctl.wait(tid, ("waiting",))
    assert ctl.req("POST", "/api/session", token="")[0] == 409
    b = ctl.claim(force=True)
    assert b["token"] != a and b["epoch"] == 2
    t = ctl.wait(tid, ("stopped",))
    assert t["reason"] == "job ended"
    # the old controller is a viewer now
    assert ctl.req("POST", "/api/tasks", preview(), token=a)[0] == 403
    d = ctl.cwd / "strips" / "a"
    # its crops went (an aborted task leaves nothing)
    assert not list(d.glob("w01_f*"))
    # the body as ftwebd writes it again: one line, keys in order
    assert (d / "strip.resume").read_text() == (
        '{"strip":"a","kind":"share","name":"w01","window":{"x":5000,'
        '"y":5000,"w":2000,"h":1000,"ppi":1000,"bin":0},"focus":{"sweep":'
        '[-500,0,500],"crop":{"x":5000,"y":5000,"w":2000,"h":500}},'
        '"frames":[2],"then":"home"}\n')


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
    ("PUT", "/api/ledger/1", {"stats": "x"}),
    ("POST", "/api/strips", {"name": "b"}),
    ("GET", "/api/strips/a/strip.review", None),
    ("PUT", "/api/strips/a/strip.review", "1 pending\n"),
    ("PUT", "/api/strips/a/strip.focus", "offset = 0\n"),
    ("PUT", "/api/strips/a/strip.undo", "@state 2026-11-14T15:04:02Z\n"
                                        + (FIX / "preview.job").read_text()),
    ("GET", "/api/strips/a/strip.resume", None),
    ("DELETE", "/api/strips/a/strip.resume", None),
])
def test_token_checks(ctl, method, path, body):
    """no token 401, another token 403; the controller's goes through"""
    assert ctl.req(method, path, body, raw=True, token="")[0] == 401
    assert ctl.req(method, path, body, raw=True, token="0" * 32)[0] == 403
    assert ctl.req(method, path, body, raw=True)[0] not in (401, 403)


def test_scan_file_routes_are_gone(ctl):
    """no scan file is kept, none is served (the data stream instead)"""
    (ctl.cwd / "strips" / "a" / "w.raw").write_bytes(b"\x01" * 12)
    for p in ("/api/strips/a/files", "/api/strips/a/files/w.raw"):
        assert ctl.req("GET", p, raw=True)[0] == 404


def test_token_in_the_query(ctl):
    """an EventSource sends no header: token= does as well"""
    (ctl.cwd / "strips" / "a" / "strip.review").write_bytes(b"1 pending\n")
    p = "/api/strips/a/strip.review"
    assert ctl.req("GET", p + "?token=" + ctl.token, raw=True, token="") == \
        (200, b"1 pending\n")
    assert ctl.req("GET", p + "?token=" + "f" * 32, raw=True,
                   token="")[0] == 403


def test_viewer_gets_metadata_only(ctl):
    tid = ctl.add(preview())
    ctl.wait(tid)
    for path in ("/api/status", "/api/tasks", "/api/ledger", "/api/strips",
                 "/api/scans", "/"):
        assert ctl.req("GET", path, raw=True, token="")[0] == 200, path
    # no image data: the data socket wants the controller's token (its
    # hello "hello " is closed 4401 before any record)
    d = Sock(ctl, token="")
    assert d.status == 101
    assert d.record() is None and d.closed[0] == CLOSE_NO_TOKEN
    d.close()
    # the stream carries no image data at all, only metadata
    st = Stream(ctl, "?since=0")
    seen = st.until(lambda e: e[1] == "line" and
                    e[2]["text"].startswith("progress lines 4795/"))
    st.close()
    assert {e[1] for e in seen} <= {"queue", "session", "line"}
    for _, _, data in seen:
        assert set(data) in ({"id", "text"},
                             {"rev", "boot", "has_controller", "epoch"},
                             {"rev", "boot", "is_park_failed", "is_ledger_failed",
                              "detached", "tasks"})


# --- tasks ---

def test_preview_task(ctl):
    tid = ctl.add(preview(then="home"))
    assert tid == 1
    t = ctl.wait(tid)
    assert t == {"id": 1, "strip": "a", "kind": "preview", "name": "pv",
                 "frames": [], "state": "done", "reason": "", "crops": 0}
    # no scan file: the data went to the (auto-acking) stream
    assert list((ctl.cwd / "strips" / "a").iterdir()) == []
    # then = home: parked at once
    assert ctl.cdb()[-3:] == [PARK, POLL, POLL]
    snap = ctl.tasks()
    assert snap["is_park_failed"] is False and snap["is_ledger_failed"] is False


def test_share_window_files_equal_ft(binary, tmp_path):
    """one share window: its files are those ft wrote for the same
    window through the fake (captured before ft's job path went)"""
    # a pinned literal reference: captured once with the JSON's "ft"
    # command line (ft crop, which ft keeps; ft's job commands are gone)
    # and never recaptured by the tests
    fx = json.loads((FIX / "share_window.json").read_text())
    image = tmp_path / "image.bin"
    image.write_bytes(bytes((i * 7 + 3) & 0xff for i in range(4093)))
    s = data_server(binary, tmp_path, env={"FTIO_FAKE_IMAGE": str(image)})
    try:
        tid = s.add(share(window=fx["window"]))
        files = scan_files(scans(sock_all(s, tid))[0])
        assert s.wait(tid)["state"] == "done"
        for name, want in fx["files"].items():
            b = files[name[len("w01"):]]
            assert (len(b), hashlib.sha1(b).hexdigest()) == \
                (want["size"], want["sha1"]), name
        assert files[".raw.txt"].decode() == fx["txt"]
        no_scan_files(s)
    finally:
        s.close()


@pytest.mark.parametrize("body, reason", [
    ("{", "bad JSON at byte 1"),
    ('{"strip":"a","kind":"scan","name":"x","then":"home"}',
     "kind: preview, share, archive or focus"),
    ('{"strip":"a","kind":"preview","name":"x"}', "needs then"),
    ('{"strip":"a","kind":"preview","name":"x","then":"home","rm":1}',
     'unknown key "rm"'),
    ('{"strip":"a","kind":"preview","name":".x","then":"home"}', "bad name"),
    ('{"strip":"a","kind":"preview","name":"x y","then":"home"}', "bad name"),
    ('{"strip":"a","kind":"preview","name":"w01_f1","then":"home"}',
     "name: not <name>_f<number> (a focus crop's)"),
])
def test_task_refused(ctl, body, reason):
    assert ctl.req("POST", "/api/tasks", body) == (422, {"error": reason})
    assert ctl.tasks()["tasks"] == []
    assert ctl.cdb()[1:] == []


@pytest.mark.parametrize("change, error", [
    ({"kind": "share", "out": "local"}, "out: archive tasks only"),
    ({"kind": "share", "note": "frame=1"}, "note: archive tasks only"),
    ({"out": "cloud"}, "out: local (a target task names conn)"),
    ({"note": "a\"b"}, "note: 1..127 of A-Z a-z 0-9 space . , = _ + -"),
])
def test_archive_keys_refused(ctl, change, error):
    if change.get("kind") == "share":
        t = dict(share(), **change)
    else:
        t = dict(archive(), **change)
    assert ctl.req("POST", "/api/tasks", t) == (422, {"error": error})


def test_conn_on_a_share_refused(ctl):
    assert ctl.req("POST", "/api/tasks", dict(share(), conn="home")) == \
        (422, {"error": "conn: archive tasks only"})


def test_archive_conn_rules(ctl):
    """exactly one of conn and out=local: neither and both refused, and
    a connection id follows its rule (plan A2)"""
    neither = archive()
    neither.pop("out")
    assert ctl.req("POST", "/api/tasks", neither) == \
        (422, {"error": "conn: one of out=local or conn"})
    assert ctl.req("POST", "/api/tasks", archive(out="local", conn="home")) \
        == (422, {"error": "conn: not with out=local"})
    assert ctl.req("POST", "/api/tasks", archive(conn="Home")) == \
        (422, {"error": "conn: [a-z0-9-], 1..31"})


def test_archive_conn_without_a_connection(binary, tmp_path):
    s = fake(binary, tmp_path)
    try:
        strip(s)
        s.claim()
        assert s.req("POST", "/api/tasks", archive(conn="default")) == \
            (422, {"error": "conn: default: no such connection"})
    finally:
        s.close()


def test_archive_conn_task(binary, tmp_path):
    """an untested connection is refused before the scan; tested, the
    task is queued and the snapshot line carries its id"""
    dav = Dav("content-range")
    s = fake(binary, tmp_path)
    try:
        strip(s)
        s.claim()
        s.req("PUT", "/api/target",
              "url=%s\nuser=u\npassword=p\n" % dav.url, raw=True)
        assert s.req("POST", "/api/tasks", archive(conn="default")) == \
            (422, {"error": "conn: default not tested (settings: Test)"})
        assert s.req("POST", "/api/target/test") == \
            (200, {"ok": True, "resume": "content-range"})
        tid = s.add(archive(conn="default"))
        assert s.task(tid)["conn"] == "default"
        assert s.req("DELETE", "/api/tasks/%d" % tid)[0] == 200
    finally:
        s.close()
        dav.close()


def test_task_refusals_by_the_queue(ctl):
    # unsafe: sc_plan_window's words, nothing sent
    before = len(ctl.cdb())
    code, e = ctl.req("POST", "/api/tasks",
                      share(window=dict(WINDOW, ppi=100)))
    assert (code, e) == (422, {"error": "window: ppi 525..6300"})
    code, e = ctl.req("POST", "/api/tasks", share(offset=10 ** 9))
    assert code == 422 and e["error"]
    assert len(ctl.cdb()) == before
    # no such strip
    assert ctl.req("POST", "/api/tasks", preview(strip="nope")) == \
        (404, {"error": "no such strip"})
    # no archive folder
    arc = dict(share(), kind="archive", out="local")
    assert ctl.req("POST", "/api/tasks", arc) == \
        (422, {"error": "no archive folder (ftwebd --archive)"})
    # a name taken
    tid = ctl.add(sweep())
    ctl.wait(tid, ("waiting",))
    assert ctl.req("POST", "/api/tasks", share()) == \
        (409, {"error": "name exists"})
    # 8 strips with tasks; a 9th: full
    for k in range(2, 9):
        strip(ctl, "s%d" % k)
        ctl.add(preview(strip="s%d" % k))
    strip(ctl, "s9")
    assert ctl.req("POST", "/api/tasks", preview(strip="s9")) == \
        (507, {"error": "too many strips"})
    # 32 slots: the head waits, the rest queue up behind it
    for k in range(32 - 8):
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


def test_sweep_waiting_answer(ctl):
    tid = ctl.add(sweep(offsets=(-500, 0, 500)))
    t = ctl.wait(tid, ("waiting",))
    assert t["crops"] == 3
    d = ctl.cwd / "strips" / "a"
    # more crops: the same band
    assert ctl.req("PUT", "/api/tasks/%d/focus" % tid,
                   {"sweep": [-250, 250]}) == (200, {"ok": True})
    t = ctl.wait_for(lambda: (lambda t: t["state"] == "waiting" and
                              t["crops"] == 5 and t)(ctl.task(tid)))
    # 8 crops in all at most
    assert ctl.req("PUT", "/api/tasks/%d/focus" % tid,
                   {"sweep": [1, 2, 3, 4]}) == \
        (422, {"error": "focus: more than 8 crops in all"})
    assert ctl.req("PUT", "/api/tasks/%d/focus" % tid, {"offset": -250}) == \
        (200, {"ok": True})
    assert ctl.wait(tid)["state"] == "done"
    assert list(d.iterdir()) == []
    line = ctl.req("GET", "/api/ledger", raw=True, token="")[1].decode()
    assert re.fullmatch(
        r"task id=1 time=\d+ strip=a kind=share name=w01 x=5000 y=5000 "
        r"w=2000 h=1000 ppi=1000 bin=0 offset=-250 "
        r"sweep=-500,0,500,-250,250 lines=39 ms=\d+ result=done\n", line)


def test_delete_queued_and_waiting(ctl):
    first = ctl.add(sweep())
    second = ctl.add(preview())
    ctl.wait(first, ("waiting",))
    assert ctl.req("DELETE", "/api/tasks/%d" % second) == \
        (200, {"ok": True, "was": "dropped"})
    assert [t["id"] for t in ctl.tasks()["tasks"]] == [first]
    assert ctl.req("DELETE", "/api/tasks/%d" % first)[1]["was"] == "stopping"
    assert ctl.wait(first)["state"] == "stopped"
    assert list((ctl.cwd / "strips" / "a").iterdir()) == []
    # deleted by the controller: no job ended, no strip.resume
    assert not (ctl.cwd / "strips" / "a" / "strip.resume").exists()


def test_discard_leaves_other_files(ctl):
    """a deleted task writes nothing, and removes nothing it did not
    write (files of the same name stay as they were)"""
    d = ctl.cwd / "strips" / "a"
    old = ["w01.raw", "w01.raw.txt"] + ["w01_f%d.raw" % k for k in range(4, 9)]
    for f in old:
        (d / f).write_bytes(b"\x03" * 5)
    tid = ctl.add(sweep())
    ctl.wait(tid, ("waiting",))
    assert ctl.req("DELETE", "/api/tasks/%d" % tid)[1]["was"] == "stopping"
    assert ctl.wait(tid)["state"] == "stopped"
    assert sorted(p.name for p in d.glob("w01*")) == sorted(old)
    assert all((d / f).read_bytes() == b"\x03" * 5 for f in old)


def test_failed_scan_sends_error(binary, tmp_path):
    """no scanner: the preview fails, its stream says ERROR, and an
    earlier preview's files stay"""
    s = data_server(binary, tmp_path, devs="none")
    try:
        d = s.cwd / "strips" / "a"
        old = ["pv.raw", "pv.raw.cal", "pv.raw.faul", "pv.raw.txt"]
        for f in old:
            (d / f).write_bytes(b"\x04" * 3)
        tid = s.add(preview())
        assert s.wait(tid)["state"] == "failed"
        assert all((d / f).read_bytes() == b"\x04" * 3 for f in old)
        d = Sock(s)
        d.open(tid)
        r = d.record()
        # its ERROR, or (failed before its scan began: the ring never
        # was its) gone
        assert (r is not None and r[0] == ERROR) or \
            d.closed[0] == CLOSE_GONE, (r, d.closed)
        d.close()
    finally:
        s.close()


# --- the end of a job (spec section 7) ---

def test_controller_gone_ends_the_job(ctl):
    done = ctl.add(preview(then="wait"))
    ctl.wait(done)
    waiting = ctl.add(sweep())
    queued = ctl.add(share(name="w02"))
    ctl.wait(waiting, ("waiting",))
    # no stream, no request: gone after ALIVE_MS, the watchdog ends it
    t = ctl.wait(waiting, ("stopped",), secs=5)
    assert t["reason"] == "job ended"
    assert ctl.task(queued)["state"] == "stopped"
    d = ctl.cwd / "strips" / "a"
    # no scan file, finished or not: only strip.resume
    assert sorted(p.name for p in d.iterdir()) == ["strip.resume"]
    lines = (d / "strip.resume").read_text().splitlines()
    assert [json.loads(l)["name"] for l in lines] == ["w01", "w02"]
    assert lines[1] == ('{"strip":"a","kind":"share","name":"w02",'
                        '"window":{"x":5000,"y":5000,"w":2000,"h":1000,'
                        '"ppi":1000,"bin":0},"focus":{"offset":0},'
                        '"frames":[3,4],"then":"home"}')
    ctl.wait_for(lambda: ctl.cdb()[-3:] == [PARK, POLL, POLL])
    led = ctl.req("GET", "/api/ledger", raw=True, token="")[1].decode()
    # the preview ended before the others came (the queue went empty):
    # the job is the two later tasks
    assert led.splitlines()[-1] == "job strip=a done=0 of=2 result=interrupted"
    assert re.search(r"\ntask id=2 .* result=stopped reason=\"job ended\"\n",
                     led)
    # the page reads it, then deletes it (token: claim again)
    ctl.claim()
    code, b = ctl.req("GET", "/api/strips/a/strip.resume", raw=True)
    assert code == 200 and b.decode().splitlines() == lines
    assert ctl.req("DELETE", "/api/strips/a/strip.resume") == \
        (200, {"ok": True})
    assert ctl.req("DELETE", "/api/strips/a/strip.resume")[0] == 404


def test_resume_appends(ctl):
    """a second ended job adds to strip.resume (the page deletes it)"""
    for name in ("w01", "w02"):
        tid = ctl.add(sweep(name=name))
        ctl.wait(tid, ("waiting",))
        ctl.claim(force=True)
        ctl.wait(tid, ("stopped",))
    lines = (ctl.cwd / "strips" / "a" / "strip.resume").read_text()
    assert [json.loads(l)["name"] for l in lines.splitlines()] == \
        ["w01", "w02"]


def test_open_stream_keeps_the_controller(ctl):
    st = Stream(ctl, "?token=" + ctl.token)
    tid = ctl.add(sweep())
    ctl.wait(tid, ("waiting",))
    # 3 x ALIVE_MS without a request: the open stream keeps it alive
    time.sleep(3 * ALIVE_MS / 1000)
    assert ctl.req("GET", "/api/tasks", token="")[1]["tasks"][0]["state"] \
        == "waiting"
    assert ctl.req("POST", "/api/session", token="")[0] == 409
    # the peer goes (RST): the next write fails, the stream ends, and
    # ALIVE_MS later the job
    st.close(reset=True)
    t = ctl.wait(tid, ("stopped",), secs=10)
    assert t["reason"] == "job ended"


def test_stream_keepalive(ctl):
    """nothing new: a comment every ALIVE_MS / 3, so a dead peer is
    found by the failed write"""
    st = Stream(ctl, "?since=%d" % (1 << 40))
    t0 = time.time()
    st.read_until(b": keepalive\n\n", secs=5)
    assert time.time() - t0 < 2 * ALIVE_MS / 1000 + 0.5
    st.close()


def test_event_stream_caps(ctl):
    """two viewers' streams; a third is refused (503) once its wait for
    a free one runs out; a closed one's slot frees within a look; a
    second controller stream takes over and the first ends"""
    a, b = Stream(ctl), Stream(ctl)
    c = socket.create_connection(("127.0.0.1", ctl.port), 5)
    c.sendall(b"GET /api/tasks/events HTTP/1.1\r\n\r\n")
    c.settimeout(5)
    assert c.recv(65536).startswith(b"HTTP/1.1 503 ")
    c.close()
    a.close()
    d = Stream(ctl)
    first = Stream(ctl, "?token=" + ctl.token)
    second = Stream(ctl, "?token=" + ctl.token)
    t0 = time.time()
    with pytest.raises(RuntimeError, match="stream closed"):
        first.read_until(b"never", secs=5)
    assert time.time() - t0 < 3
    second.event()
    for st in (b, d, second):
        st.close()


# --- the event stream ---

def test_events(ctl):
    st = Stream(ctl)
    # a fresh stream: the latest queue and session first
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
    # ft_progress's grammar: the calibration floods tagged apart from
    # the image's (the page sizes and fetches the strip on lines only)
    prog = [l for l in lines if re.match(r"progress (lines|calibration) ",
                                         l)]
    assert prog[:5] == ["progress calibration 50/200",
                        "progress calibration 100/200",
                        "progress calibration 150/200",
                        "progress calibration 200/200",
                        "progress calibration 50/50"]
    assert all(l.startswith("progress lines ") and l.endswith("/4795")
               for l in prog[5:])
    assert "progress lines 50/4795" in lines
    assert "progress lines 4795/4795" in lines
    # no file: no file line, the lines go to the data stream
    assert not any(l.startswith("progress file ") for l in lines)
    assert any(l.startswith("reading 4795 lines of ") for l in lines)
    st.close()
    # resume after an id: exactly what came after it (lines and the
    # latest queue event)
    k = seen[5][0]
    again = Stream(ctl, "?since=%d" % k)
    rest = again.until(lambda e: e[0] == seen[-1][0])
    want = [e for e in seen if e[0] > k and
            (e[1] == "line" or e[0] == seen[-1][0])]
    assert [e[:2] for e in rest] == [e[:2] for e in want]
    again.close()
    # Last-Event-ID does the same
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


def test_session_events(ctl):
    st = Stream(ctl)
    st.event()
    st.event()
    ctl.claim(force=True)
    seen = st.until(lambda e: e[1] == "session")
    assert seen[-1][2]["epoch"] == 2 and seen[-1][2]["has_controller"]
    assert ctl.req("DELETE", "/api/session") == (200, {"ok": True})
    seen = st.until(lambda e: e[1] == "session")
    assert seen[-1][2]["has_controller"] is False
    st.close()


# --- the scanner: absent, a failed park, the microcode, the stop ---

def test_no_scanner_and_park_failed(binary, tmp_path):
    """no scanner answers: ftwebd still serves; the task fails, the park
    after it fails and the snapshot says so; nothing else starts"""
    s = fake(binary, tmp_path, devs="none")
    try:
        assert "no scanner yet" in s.output()
        strip(s)
        s.claim()
        tid = s.add(preview())
        assert s.wait(tid) == dict(s.task(tid), state="failed",
                                   reason="scan failed")
        s.wait_for(lambda: s.tasks()["is_park_failed"])
        second = s.add(preview(name="pv2"))
        time.sleep(0.5)
        assert s.task(second)["state"] == "queued"
        # said once, when it went missing (not at each retry)
        assert s.output().count("no scanner answered") == 1
    finally:
        s.close()


def test_microcode_at_start(binary, tmp_path):
    """the scanner in its loader: the microcode goes up at start (as ft's
    automatic upload), and the first scan holds the cold lamp's 35 s
    (the fake's uploaded persona answers but does not scan: the task
    fails after the hold)"""
    (tmp_path / "MICROCOD.3XX").write_bytes(b"\x01" * 65536)
    s = fake(binary, tmp_path, devs="loader-up",
               args=["--microcode", tmp_path / "MICROCOD.3XX"])
    try:
        assert "uploading its microcode" in s.output()
        assert "microcode running" in s.output()
        strip(s)
        s.claim()
        s.wait(s.add(preview()))
        assert "holding 35000 ms before calibration" in s.output()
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
    """SIGTERM: the queue stops (a waiting task ends, its crops go), the
    scanner parks, ftwebd exits 0"""
    tid = ctl.add(sweep())
    ctl.wait(tid, ("waiting",))
    ctl.p.send_signal(signal.SIGTERM)
    assert ctl.p.wait(10) == 0
    assert ctl.cdb()[-3:] == [PARK, POLL, POLL]
    assert "ftwebd: stopped\n" in ctl.output()
    led = (ctl.cwd / "ledger.txt").read_text()
    assert 'result=stopped reason="queue stopped"' in led


def test_ledger_survives_a_restart(binary, tmp_path):
    s = fake(binary, tmp_path)
    try:
        strip(s)
        s.claim()
        s.wait(s.add(preview()))
    finally:
        s.close()
    s = fake(binary, tmp_path)
    try:
        assert s.req("GET", "/api/ledger", raw=True, token="")[1] == \
            (tmp_path / "ledger.txt").read_bytes()
        s.claim()
        # ids go on above the ledger's newest
        assert s.add(preview(name="pv2")) == 2
    finally:
        s.close()


def test_unreadable_ledger_stops_the_start(binary, tmp_path):
    """ledger.txt there but not readable: ftwebd does not start (an
    empty ledger would overwrite its history at the next store)"""
    (tmp_path / "ledger.txt").mkdir()
    r = subprocess.run([str(binary), "--port", str(free_port())],
                       cwd=tmp_path, capture_output=True, text=True,
                       timeout=10, env=dict(os.environ,
                                            FTIO_FAKE_DEVS="micro-scan"))
    assert r.returncode == 1
    assert re.search(r"^ftwebd: cannot read ledger.txt \(.+\); not "
                     r"started: a store would lose its history$",
                     r.stderr, re.M), r.stderr


def test_ledger_stats(ctl):
    tid = ctl.wait(ctl.add(preview()))["id"]
    p = "/api/ledger/%d" % tid
    assert ctl.req("PUT", p, {"stats": "sharp=0.0412"}) == (200, {"ok": True})
    assert ctl.req("PUT", p, {"stats": "again"}) == \
        (409, {"error": "stats already"})
    assert ctl.req("PUT", "/api/ledger/77", {"stats": "x"}) == \
        (202, {"ok": True, "pending": True})
    assert ctl.req("PUT", "/api/ledger/0", {"stats": "x"})[0] == 404
    assert ctl.req("PUT", p, {"stats": 'a"b'})[0] == 422
    assert ctl.req("PUT", p, {"nope": "x"}) == \
        (422, {"error": 'unknown key "nope"'})
    led = (ctl.cwd / "ledger.txt").read_text()
    assert led.endswith(' result=done stats="sharp=0.0412"\n')


def test_ledger_store_failure_is_visible(ctl):
    """ledger.txt cannot be written (a folder in its way): the snapshot
    says so, the task still ends"""
    (ctl.cwd / "ledger.txt.tmp").mkdir()
    tid = ctl.add(preview())
    assert ctl.wait(tid)["state"] == "done"
    assert ctl.tasks()["is_ledger_failed"] is True
    assert "cannot write ledger.txt" in ctl.output()
    (ctl.cwd / "ledger.txt.tmp").rmdir()
    ctl.wait(ctl.add(preview(name="pv2")))
    assert ctl.tasks()["is_ledger_failed"] is False


def test_focus_txt(ctl):
    assert ctl.req("GET", "/api/focus.txt", raw=True)[0] == 404
    code, e = ctl.req("PUT", "/api/focus.txt", "film = 1\n")
    assert code == 422 and e["error"].startswith("focus file")
    assert not (ctl.cwd / "focus.txt").exists()
    good = "film = 1468601\nw = 268105\nfl = 317836\np = 0.00034799\n"
    assert ctl.req("PUT", "/api/focus.txt", good) == (200, {"ok": True})
    assert (ctl.cwd / "focus.txt").read_text() == good
    assert ctl.req("GET", "/api/focus.txt", raw=True) == (200, good.encode())
    # an unknown key: refused (libft's parser knows the keys)
    assert ctl.req("PUT", "/api/focus.txt", good + "x = 1\n") == \
        (422, {"error": "focus file line 5: unknown key x"})


def test_dmax_txt(ctl):
    """the page's measured Dmax: kept as sent, checked by libft's parser"""
    assert ctl.req("GET", "/api/dmax.txt", raw=True)[0] == 404
    code, e = ctl.req("PUT", "/api/dmax.txt", "6300 185 53 330\n")
    assert code == 422 and e["error"].startswith("dmax file line 1")
    assert not (ctl.cwd / "dmax.txt").exists()
    good = ("# scale dark_lines white_lines ...\n"
            "6300 185 53 330 345 345 3300 1990 2120 3.1 3.1 3.2 2026-11-17\n")
    assert ctl.req("PUT", "/api/dmax.txt", good) == (200, {"ok": True})
    assert (ctl.cwd / "dmax.txt").read_text() == good
    assert ctl.req("GET", "/api/dmax.txt", raw=True) == (200, good.encode())
    # no read noise: not a measurement
    assert ctl.req("PUT", "/api/dmax.txt", good.replace(" 3.1 3.1 ", " 0 3.1 "))\
        == (422, {"error": "dmax file line 2: values out of range"})


# --- the page's files and the strip files (as before, with a token) ---

@pytest.mark.parametrize("name", ["", ".a", "a/b", "..", "a b", "x" * 64])
def test_strip_names(ctl, name):
    assert ctl.req("POST", "/api/strips", {"name": name})[0] == 422


def test_strip_name_63(ctl):
    assert ctl.req("POST", "/api/strips", {"name": "x" * 63}) == \
        (200, {"name": "x" * 63})


@pytest.mark.parametrize("path", [
    "/api/strips/a/files/..%2fstrip.job",
    "/api/strips/a/files/.hidden",
    "/api/strips/../files",
    "/..%2f..%2fetc%2fpasswd",
])
def test_traversal_refused(ctl, path):
    assert ctl.req("GET", path, raw=True)[0] == 404


def test_job_put_validated(ctl):
    d = ctl.cwd / "strips" / "a"
    job = (FIX / "preview.job").read_text()
    code, e = ctl.req("PUT", "/api/strips/a/strip.job", "[strip]\nbogus = 1\n")
    assert code == 422 and "bogus" in e["error"]
    assert not (d / "strip.job").exists()
    assert ctl.req("PUT", "/api/strips/a/strip.job", job) == (200, {"ok": True})
    assert ctl.req("PUT", "/api/strips/a/strip.preview.job", job) == \
        (200, {"ok": True})
    assert (d / "strip.preview.job").read_text() == job
    assert ctl.req("GET", "/api/strips")[1] == \
        [{"name": "a", "job": True, "png": False, "print": False}]


def test_print_put_validated(ctl):
    d = ctl.cwd / "strips" / "a"
    code, e = ctl.req("PUT", "/api/strips/a/strip.print",
                      "emulsion = generic-neg\n[frame 2]\ncmyd = 1 x\n")
    assert code == 422 and e["error"].startswith("line 3: cmyd:")
    good = "emulsion = generic-neg\n\n[frame 2]\ncmyd = 1 0 0 -1\n"
    assert ctl.req("PUT", "/api/strips/a/strip.print", good) == \
        (200, {"ok": True})
    assert (d / "strip.print").read_text() == good


def test_review_and_focus_put_validated(ctl):
    p = "/api/strips/a/strip.review"
    good = "1 confirmed\n2 skipped\n3 pending\n"
    assert ctl.req("PUT", p, good) == (200, {"ok": True})
    assert ctl.req("GET", p, raw=True) == (200, good.encode())
    assert ctl.req("PUT", p, "1 maybe\n") == (422, {
        "error": "line 1: '1 maybe' is not <frame> pending|confirmed|skipped"})
    p = "/api/strips/a/strip.focus"
    good = "offset = -620\nscale = 6000\nwhen = 2026-11-13T10:00:00\n"
    assert ctl.req("PUT", p, good) == (200, {"ok": True})
    assert ctl.req("GET", p, raw=True) == (200, good.encode())
    assert ctl.req("PUT", p, "a\tb\n") == (422, {
        "error": "strip.focus: printable ASCII lines only"})
    assert ctl.req("PUT", p, "x" * 4097)[0] == 422


def test_undo_put_validated(ctl):
    """strip.undo: a valid stack is kept and served back; an entry whose job
    text does not parse is refused (422, and the old file stays); an empty
    file clears it; the job fallback must not catch it"""
    d = ctl.cwd / "strips" / "a"
    job = (FIX / "preview.job").read_text()
    p = "/api/strips/a/strip.undo"
    good = ("@undo 1 2026-11-14T15:02:11Z split 4 9\n" + job +
            "@state 2026-11-14T15:04:02Z\n" + job)
    assert ctl.req("PUT", p, good) == (200, {"ok": True})
    assert (d / "strip.undo").read_text() == good
    assert ctl.req("GET", p, raw=True) == (200, good.encode())
    # no [strip] section: the job fallback would say so; the undo checker
    # names the entry instead
    code, e = ctl.req("PUT", p, "@undo 1 2026-11-14T15:02:11Z merge 5 6\n"
                                "[strip]\nbogus = 1\n")
    assert code == 422 and "bogus" in e["error"], e
    assert (d / "strip.undo").read_text() == good
    assert ctl.req("PUT", p, "1 confirmed\n")[0] == 422
    assert ctl.req("PUT", p, "") == (200, {"ok": True})
    assert ctl.req("GET", p, raw=True) == (200, b"")


def head_of(s, path, inm=None):
    r = urllib.request.Request("http://127.0.0.1:%d%s" % (s.port, path))
    if inm:
        r.add_header("If-None-Match", inm)
    try:
        with urllib.request.urlopen(r, timeout=10) as f:
            return f.status, dict(f.headers), f.read()
    except urllib.error.HTTPError as e:
        return e.code, dict(e.headers), e.read()


@pytest.mark.parametrize("path", ["/", "/ftweb.js", "/review.js", "/target.js"])
def test_page_files_revalidate(srv, path):
    code, h, body = head_of(srv, path)
    assert code == 200 and h["Cache-Control"] == "no-cache"
    assert re.fullmatch(r'"[0-9a-f]+-[0-9a-f]+"', h["ETag"])
    code, h2, body2 = head_of(srv, path, h["ETag"])
    assert code == 304 and body2 == b"" and h2["ETag"] == h["ETag"]


def test_page_target_js_served(srv):
    """target.js is one of the page's files: the static route serves it
    (ftwebd.c:977-984) as text/javascript (http.c:284-302), no route
    change and no token."""
    code, h, body = head_of(srv, "/target.js")
    assert code == 200
    assert h["Content-Type"] == "text/javascript"
    assert body.startswith(b"// SPDX-License-Identifier")
    assert b"/api/connections" in body
    assert b"outGate" in body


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


def test_page_fits_the_first_packet(srv):
    code, page = srv.req("GET", "/", raw=True)
    assert code == 200 and page.startswith(b"<!doctype html>")
    assert len(page) < 14 * 1024


def test_small_reply_in_one_recv(srv):
    """A5: a small JSON reply's header and body go out in one write: the
    first recv holds all of it"""
    with socket.create_connection(("127.0.0.1", srv.port), 5) as s:
        s.sendall(b"GET /api/tasks HTTP/1.1\r\nHost: x\r\n\r\n")
        first = s.recv(65536)
    head, _, body = first.partition(b"\r\n\r\n")
    n = int(re.search(rb"Content-Length: (\d+)", head).group(1))
    assert n > 0 and len(body) == n, first


def test_sequential_gets_do_not_stall(srv):
    """A5: TCP_NODELAY and one write: 50 GETs in a row on loopback,
    median under 10 ms (Nagle plus a delayed ACK would hold each ~40 ms)"""
    times = []
    for _ in range(50):
        t0 = time.perf_counter()
        code, _ = srv.req("GET", "/api/tasks", raw=True, token="")
        times.append(time.perf_counter() - t0)
        assert code == 200
    assert statistics.median(times) < 0.010, sorted(times)


def test_status_version(binary, srv):
    # pinned: the release name is a wire literal
    assert srv.req("GET", "/api/status") == (200, {"version": "1.0.0-alpha1"})
    r = subprocess.run([str(binary), "--version"], capture_output=True,
                       text=True)
    assert (r.returncode, r.stdout) == (0, "ftwebd 1.0.0-alpha1\n")


def test_recent_scans_placeholder(srv):
    assert srv.req("GET", "/api/scans") == (200, [])


def test_strip_with_choices(ctl):
    body = {"name": "b", "type": "quick", "ppi": "1730", "holder": "24x217",
            "emulsion": "generic-neg"}
    assert ctl.req("POST", "/api/strips", body) == (200, {"name": "b"})
    t = (ctl.cwd / "strips" / "b" / "strip.scan").read_text()
    assert re.fullmatch(r"type = quick\nppi = 1730\nholder = 24x217\n"
                        r"emulsion = generic-neg\n"
                        r"created = \d{4}-\d\d-\d\dT\d\d:\d\d:\d\d\n", t)
    code, e = ctl.req("POST", "/api/strips", dict(body, name="c", ppi="500"))
    assert (code, e["error"]) == (422, "ppi: 500 is out of the optics' range")
    # "auto": the preview reads the holder off its barcode
    assert ctl.req("POST", "/api/strips", dict(body, name="d",
                                               holder="auto")) == \
        (200, {"name": "d"})
    t = (ctl.cwd / "strips" / "d" / "strip.scan").read_text()
    assert "\nholder = auto\n" in t
    code, e = ctl.req("POST", "/api/strips", dict(body, name="e",
                                                  holder="60x120"))
    assert (code, e["error"]) == (422, "holder: no holder '60x120'")


@pytest.mark.parametrize("code, holder, note", [
    (None, "24x217", None),
    ("none", "auto", "no barcode read off the holder"),
    ("7709", "auto", "the barcode reads 7709 (FlexColor's 60x120): not a "
                     "holder Sancho knows"),
])
def test_preview_reads_the_holder_code(binary, tmp_path, code, holder, note):
    """a strip made with holder=auto: its preview starts on the holder's
    barcode (drum position 24500 - 12000, 4795 + 658 lines) and reads the
    fake holder's code (ftio_fake: the lead before FlexColor's line 0)
    into strip.scan; the page still gets the stock preview's 4795 lines"""
    image = tmp_path / "image.bin"
    image.write_bytes(struct.pack("<H", 2000) * (666 * 3 * 5))
    env = {"FTIO_FAKE_IMAGE": str(image)}
    if code:
        env["FTIO_FAKE_HOLDER_CODE"] = code
    s = data_server(binary, tmp_path, env=env)
    try:
        body = {"name": "h", "type": "quick", "ppi": "1730",
                "holder": "auto", "emulsion": "generic-neg"}
        assert s.req("POST", "/api/strips", body) == (200, {"name": "h"})
        pv = s.add(preview(strip="h", then="wait"))
        sc = scans(sock_all(s, pv))[0]
        assert s.wait(pv)["state"] == "done"
        assert sc["header"]["lines"] == "4795"
        assert len(sc["image"]) == 4795
        # every line the file's: no lead line (holder or barcode) passed
        assert len(set(sc["image"])) == 1
        text = (tmp_path / "strips" / "h" / "strip.scan").read_text()
        kv = dict(l.split(" = ", 1) for l in text.splitlines())
        assert kv["holder"] == holder
        assert kv["holder_choice"] == "auto"
        assert kv["holder_code"] == (code or "770C")
        if note is None:
            assert "holder_note" not in kv
        else:
            assert kv["holder_note"].startswith(note)
        # the preview's SetWindow: drum 12500 (0x30d4) at @64, 5453
        # (0x154d) lines at @26
        windows = [l.split()[-1] for l in s.log.read_text().splitlines()
                   if l.split()[3].startswith("24")]
        assert any(w[26 * 2:30 * 2] == "0000154d" and
                   w[64 * 2:68 * 2] == "000030d4" for w in windows), windows
    finally:
        s.close()


def test_strip_archive_choices(ctl):
    """type=archive: film and the holder id go to strip.scan; ppi follows
    the film (archive spec decision 3); quick refuses them"""
    base = {"name": "arc1", "type": "archive", "ppi": "6300",
            "holder": "24x217", "emulsion": "generic-bw", "film": "bw",
            "hid": "h-1"}
    code, b = ctl.req("POST", "/api/strips", base)
    assert code == 200, b
    scan = (ctl.cwd / "strips" / "arc1" / "strip.scan").read_text()
    assert scan.startswith("type = archive\nppi = 6300\n")
    assert scan.endswith("film = bw\nholder_id = h-1\n")
    for change, error in [
            ({"film": "colour"}, "ppi: 6300 is not colour's 3150"),
            ({"film": "sepia"}, "film: bw or colour"),
            ({"hid": "a b"}, "hid: 1..31 of A-Z a-z 0-9 . _ -"),
            ({"hid": None}, "archive: film and hid go with it"),
            ({"type": "slow"}, "type: quick or archive")]:
        body = dict(base, name="arc2", **change)
        body = {k: v for k, v in body.items() if v is not None}
        assert ctl.req("POST", "/api/strips", body) == (422, {"error": error})
    colour = dict(base, name="arc3", film="colour", ppi="3150")
    assert ctl.req("POST", "/api/strips", colour) == (200, {"name": "arc3"})
    quick = dict(base, name="q1", type="quick", ppi="2450")
    assert ctl.req("POST", "/api/strips", quick) == \
        (422, {"error": "quick: no film or hid"})


def test_routes_under_concurrent_requests(ctl):
    (ctl.cwd / "strips" / "a" / "strip.review").write_text("1 pending\n")
    want = {"/api/strips/a/strip.review": 200,
            "/api/strips/a/files/strip.review": 404,
            "/api/tasks": 200, "/api/strips": 200}
    bad = []

    def hammer(path):
        for _ in range(300):
            code, _ = ctl.req("GET", path, raw=True)
            if code != want[path]:
                bad.append((path, code))
    ts = [threading.Thread(target=hammer, args=(p,)) for p in want
          for _ in range(4)]
    for t in ts:
        t.start()
    for t in ts:
        t.join()
    assert bad == []


def test_get_during_put_is_whole(ctl):
    p = "/api/strips/a/strip.review"
    bodies = ["".join("%d pending\n" % i for i in range(1, k)).encode()
              for k in (200, 400)]
    stop = threading.Event()
    tok = ctl.token.encode()

    def putter():
        k = 0
        while not stop.is_set():
            b = bodies[k % 2]
            k += 1
            with socket.create_connection(("127.0.0.1", ctl.port)) as c:
                c.sendall(b"PUT %s HTTP/1.1\r\nX-Sancho-Token: %s\r\n"
                          b"Content-Length: %d\r\n\r\n"
                          % (p.encode(), tok, len(b)) + b)
                while c.recv(65536):
                    pass
    ctl.req("PUT", p, bodies[0].decode())
    th = threading.Thread(target=putter)
    th.start()
    seen, bad = 0, []
    try:
        t0 = time.time()
        while time.time() - t0 < 2:
            with socket.create_connection(("127.0.0.1", ctl.port)) as c:
                c.sendall(b"GET %s HTTP/1.1\r\nX-Sancho-Token: %s\r\n\r\n"
                          % (p.encode(), tok))
                data = b""
                while True:
                    d = c.recv(65536)
                    if not d:
                        break
                    data += d
            head, _, body = data.partition(b"\r\n\r\n")
            assert head.startswith(b"HTTP/1.1 200 "), head
            n = int(re.search(rb"Content-Length: (\d+)", head).group(1))
            seen += 1
            if (n, body) not in ((len(b), b) for b in bodies):
                bad.append((n, len(body)))
    finally:
        stop.set()
        th.join()
    assert seen > 100 and not bad, (seen, len(bad), bad[:5])


# --- the focus map (focusmap.txt, spec 2026-11-14 sections 1, 8; version
# 2: spec 2026-11-16) ---

MAP_HEAD = ("# focusmap 2\n# holder scale offset offset conf date\n"
            "# holder scale edge strips blocks mean_nm m2_nm2\n"
            "# holder scale block offset conf date [suspect]\n")
MAP_ONE = MAP_HEAD + "24x217 4000 12 -350 3 20261114\n"
CELL = "24x217 4000 12 -350 3 20261114\n"


def test_focusmap_starts_empty_and_merges(ctl):
    assert ctl.req("GET", "/api/focusmap/status") == (200, {
        "state": "missing", "cells": 0, "dirty": False,
        "store_failed": False})
    assert ctl.req("GET", "/api/focusmap", raw=True) == \
        (200, MAP_HEAD.encode())
    assert ctl.req("PUT", "/api/focusmap", CELL) == \
        (200, {"ok": True, "changed": 1})
    assert ctl.req("GET", "/api/focusmap", raw=True) == (200, MAP_ONE.encode())
    # RAM only: nothing on disk until a save or a job's end
    assert not (ctl.cwd / "focusmap.txt").exists()
    assert ctl.req("GET", "/api/focusmap/status")[1]["dirty"] is True
    # the controller's: a viewer gets nothing
    assert ctl.req("GET", "/api/focusmap", raw=True, token="")[0] == 401


def test_focusmap_bad_line_merges_nothing(ctl):
    ctl.req("PUT", "/api/focusmap", CELL)
    code, e = ctl.req("PUT", "/api/focusmap",
                      "24x217 4000 13 -300 1 20261114\n"
                      "24x217 4000 x -1 1 20261114\n")
    assert code == 400
    assert e == {"error": "focusmap line 2: block: a whole number 0..999"}
    assert ctl.req("GET", "/api/focusmap", raw=True)[1] == MAP_ONE.encode()
    # a delete line
    assert ctl.req("PUT", "/api/focusmap", "24x217 4000 12 -\n") == \
        (200, {"ok": True, "changed": 1})
    assert ctl.req("GET", "/api/focusmap", raw=True)[1] == MAP_HEAD.encode()


def test_focusmap_save_is_whole(ctl):
    ctl.req("PUT", "/api/focusmap", CELL)
    assert ctl.req("POST", "/api/focusmap/save") == (200, {"ok": True})
    assert (ctl.cwd / "focusmap.txt").read_text() == MAP_ONE
    assert not (ctl.cwd / "focusmap.txt.tmp").exists()
    assert ctl.req("GET", "/api/focusmap/status")[1] == {
        "state": "missing", "cells": 1, "dirty": False,
        "store_failed": False}


def test_focusmap_save_failure_is_visible(ctl):
    """focusmap.txt cannot be written (a folder in its way): 500, the
    map stays dirty, the old file intact; the next save works"""
    ctl.req("PUT", "/api/focusmap", CELL)
    (ctl.cwd / "focusmap.txt.tmp").mkdir()
    assert ctl.req("POST", "/api/focusmap/save") == \
        (500, {"error": "cannot write focusmap.txt"})
    st = ctl.req("GET", "/api/focusmap/status")[1]
    assert st["dirty"] is True and st["store_failed"] is True
    assert "ftwebd: cannot write focusmap.txt" in ctl.output()
    (ctl.cwd / "focusmap.txt.tmp").rmdir()
    assert ctl.req("POST", "/api/focusmap/save") == (200, {"ok": True})
    assert ctl.req("GET", "/api/focusmap/status")[1]["store_failed"] is False


def test_focusmap_loaded_at_start(binary, tmp_path):
    (tmp_path / "focusmap.txt").write_text(MAP_ONE)
    s = fake(binary, tmp_path)
    try:
        s.claim()
        assert s.req("GET", "/api/focusmap", raw=True) == \
            (200, MAP_ONE.encode())
        assert s.req("GET", "/api/focusmap/status")[1] == {
            "state": "loaded", "cells": 1, "dirty": False,
            "store_failed": False}
    finally:
        s.close()


def test_focusmap_corrupt_is_kept_aside(binary, tmp_path):
    """a corrupt focusmap.txt: renamed to .bad (the next store would
    destroy it), the map empty, said"""
    (tmp_path / "focusmap.txt").write_text("garbage\n")
    s = fake(binary, tmp_path)
    try:
        s.claim()
        assert s.req("GET", "/api/focusmap/status")[1] == {
            "state": "corrupt", "cells": 0, "dirty": False,
            "store_failed": False}
        assert (tmp_path / "focusmap.txt.bad").read_text() == "garbage\n"
        assert not (tmp_path / "focusmap.txt").exists()
        assert ("focusmap.txt: focusmap: the first line is not # focusmap 2;"
                " kept as focusmap.txt.bad, an empty focus map") in s.output()
    finally:
        s.close()


def test_focusmap_corrupt_unmoved_is_never_overwritten(binary, tmp_path):
    """a corrupt focusmap.txt that cannot be renamed (a non-empty folder
    named .bad in its way): said loudly, and no store overwrites it"""
    (tmp_path / "focusmap.txt").write_text("garbage\n")
    (tmp_path / "focusmap.txt.bad").mkdir()
    (tmp_path / "focusmap.txt.bad" / "x").write_text("")
    s = fake(binary, tmp_path)
    try:
        s.claim()
        assert ("ftwebd: cannot rename focusmap.txt to focusmap.txt.bad; "
                "the corrupt map stays, never written over: move it away "
                "and restart") in s.output()
        assert "kept as focusmap.txt.bad" not in s.output()
        s.req("PUT", "/api/focusmap", CELL)
        assert s.req("POST", "/api/focusmap/save") == \
            (500, {"error": "cannot write focusmap.txt"})
        assert s.req("GET", "/api/focusmap/status")[1]["store_failed"] is True
        assert (tmp_path / "focusmap.txt").read_text() == "garbage\n"
    finally:
        s.close()


def test_focusmap_flushed_at_job_end(ctl):
    """spec 8: PUTs merge in RAM; one store when the job ends (the queue
    empty again), never per PUT; a job that changed nothing stores
    nothing"""
    ctl.req("PUT", "/api/focusmap", CELL)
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
    """a clean stop stores a dirty map"""
    ctl.req("PUT", "/api/focusmap", CELL)
    ctl.p.send_signal(signal.SIGTERM)
    assert ctl.p.wait(timeout=20) == 0
    assert (ctl.cwd / "focusmap.txt").read_text() == MAP_ONE


def test_target_store_is_write_only(ctl):
    """the deprecated alias: the empty view, the write-only password, and
    no clearing through an empty URL (DELETE /api/connections/default)"""
    assert ctl.req("GET", "/api/connections", raw=True) == (200, b"")
    assert ctl.req("GET", "/api/target", raw=True) == \
        (200, b"url=\nuser=\npassword=unset\nresume=untested\n")
    body = "url=https://nas.lan/dav\nuser=scan\npassword=pw\n"
    code, b = ctl.req("PUT", "/api/target", body, raw=True)
    assert code == 200 and b"password=set\n" in b and b"pw" not in b
    f = ctl.cwd / "connections.txt"
    assert "password=pw\n" in f.read_text()
    assert oct(f.stat().st_mode & 0o777) == "0o600"
    ctl.req("PUT", "/api/target", "url=https://nas.lan/dav\nuser=scan\n",
            raw=True)
    assert "password=pw\n" in f.read_text()
    assert ctl.req("GET", "/api/connections", token="")[0] == 401
    assert ctl.req("PUT", "/api/target", "url=ftp://x\n", raw=True)[0] == 422
    # resume is the Test's, not a PUT's; the password never in the log
    assert ctl.req("PUT", "/api/target", "resume=none\n", raw=True)[0] == 422
    # the alias no longer clears through an empty url: DELETE does
    assert ctl.req("PUT", "/api/target", "url=\n") == \
        (422, {"error": "url: required"})
    assert ctl.req("DELETE", "/api/connections/default") == (200, {"ok": True})
    assert ctl.req("GET", "/api/target", raw=True) == \
        (200, b"url=\nuser=\npassword=unset\nresume=untested\n")
    assert "pw" not in ctl.output()


def test_connections_list_round_trip(ctl):
    assert ctl.req("GET", "/api/connections", raw=True) == (200, b"")
    body = "name=Home NAS\nurl=https://nas.lan/dav\nuser=hugo\npassword=Pw-7f3k9q\n"
    code, b = ctl.req("PUT", "/api/connections/home-nas?create=1", body, raw=True)
    assert code == 201 and b"conn=home-nas\nname=Home NAS\n" in b
    assert b"password=set\n" in b and b"Pw-7f3k9q" not in b
    f = ctl.cwd / "connections.txt"
    assert "password=Pw-7f3k9q\n" in f.read_text()
    assert oct(f.stat().st_mode & 0o777) == "0o600"
    ctl.req("PUT", "/api/connections/office?create=1",
            "name=Office\nurl=http://127.0.0.1:9/dav\nuser=u\n", raw=True)
    assert ctl.req("PUT", "/api/connections/home-nas", "user=hugo\n",
                   raw=True)[0] == 200
    assert "password=Pw-7f3k9q\n" in f.read_text()          # blank keeps it
    ctl.req("PUT", "/api/connections/home-nas", "url=https://new.lan/dav\n",
            raw=True)
    assert "resume=untested\n" in \
        ctl.req("GET", "/api/connections", raw=True)[1].decode()
    assert ctl.req("PUT", "/api/connections/home-nas?create=1",
                   "name=x\nurl=https://x/\n", raw=True)[0] == 409
    assert ctl.req("PUT", "/api/connections/nope", "name=x\n",
                   raw=True)[0] == 404
    assert ctl.req("DELETE", "/api/connections/office")[0] == 200
    assert ctl.req("GET", "/api/connections", token="")[0] == 401
    assert ctl.req("DELETE", "/api/connections/home-nas")[0] == 200
    assert ctl.req("GET", "/api/connections", raw=True) == (200, b"")
    assert "Pw-7f3k9q" not in ctl.output()


def test_connections_validation_and_busy(ctl):
    for path, body, error in (
            ("/api/connections/Home?create=1", "name=x\nurl=https://x/\n",
             "id: [a-z0-9-], 1..31, not starting '-'"),
            ("/api/connections/x?create=1", "name=x\n", "url: required"),
            ("/api/connections/x?create=1", "name=\nurl=https://x/\n",
             "name: printable, 1..63")):
        assert ctl.req("PUT", path, body) == (422, {"error": error})
    tid = ctl.add(dict(sweep(name="b07"), kind="focus"))
    ctl.wait(tid, ("waiting",))
    assert ctl.req("PUT", "/api/connections/busy?create=1",
                   "name=Busy\nurl=https://busy/\n", raw=True)[0] == 409
    assert ctl.req("POST", "/api/connections/busy/test")[0] == 409
    assert ctl.req("DELETE", "/api/connections/busy")[0] == 409


def test_connections_test_stores_resume(binary, tmp_path):
    dav = Dav("content-range")
    s = fake(binary, tmp_path)
    try:
        s.claim()
        s.req("PUT", "/api/connections/home?create=1",
              "name=Home\nurl=%s\nuser=u\npassword=p\n" % dav.url, raw=True)
        assert s.req("POST", "/api/connections/home/test") == \
            (200, {"ok": True, "resume": "content-range"})
        assert b"resume=content-range\n" in \
            s.req("GET", "/api/connections", raw=True)[1]
        assert s.req("POST", "/api/connections/nope/test")[0] == 404
    finally:
        s.close()
        dav.close()


def test_target_txt_migrates_once(binary, tmp_path):
    (tmp_path / "target.txt").write_text(
        "url=http://127.0.0.1:1/dav\nuser=u\npassword=p\nresume=none\n")
    s = fake(binary, tmp_path)
    try:
        s.claim()
        assert s.req("GET", "/api/connections", raw=True)[1] == \
            (b"conn=default\nname=default\nurl=http://127.0.0.1:1/dav\n"
             b"user=u\npassword=set\nresume=none\n\n")
        assert s.req("GET", "/api/target", raw=True)[1] == \
            b"url=http://127.0.0.1:1/dav\nuser=u\npassword=set\nresume=none\n"
        (tmp_path / "connections.txt").write_text("")
    finally:
        s.close()
    s = fake(binary, tmp_path)              # an empty list: no re-migration
    try:
        s.claim()
        assert s.req("GET", "/api/connections", raw=True)[1] == b""
    finally:
        s.close()


def test_target_survives_a_restart(binary, tmp_path):
    (tmp_path / "target.txt").write_text(
        "url=http://127.0.0.1:1/dav\nuser=u\npassword=p\nresume=none\n")
    s = fake(binary, tmp_path)
    try:
        s.claim()
        assert s.req("GET", "/api/target", raw=True)[1] == \
            b"url=http://127.0.0.1:1/dav\nuser=u\npassword=set\nresume=none\n"
    finally:
        s.close()


def test_bad_target_stops_the_start(binary, tmp_path):
    (tmp_path / "target.txt").write_text("url=x\npassword=hunter2\n")
    with pytest.raises(RuntimeError) as e:
        fake(binary, tmp_path)
    assert "target.txt: url:" in str(e.value)
    assert "hunter2" not in str(e.value)


def test_focus_kind_task(ctl):
    """kind focus: the crops, the answer, done: no window scan"""
    t = dict(sweep(name="b07"), kind="focus")
    tid = ctl.add(t)
    ctl.wait(tid, ("waiting",))
    assert ctl.req("PUT", "/api/tasks/%d/focus" % tid, {"offset": 0})[0] == 200
    assert ctl.wait(tid)["state"] == "done"
    assert list((ctl.cwd / "strips" / "a").iterdir()) == []
    line = ctl.req("GET", "/api/ledger", raw=True, token="")[1].decode()
    assert "kind=focus name=b07" in line and "offset=0 " in line


def test_focus_kind_needs_a_sweep(ctl):
    t = dict(share(name="b08"), kind="focus")
    assert ctl.req("POST", "/api/tasks", t) == \
        (422, {"error": "focus: a sweep only"})


# --- detach and attach (archive spec: a job that outlives the page) ---

def detached_server(binary, tmp_path):
    """ftwebd_fake whose archive rows sleep 40 ms: a job of two archive
    tasks lasts well past ALIVE_MS; the session claimed, the job detached"""
    img = tmp_path / "img"
    img.write_bytes(bytes(range(256)) * 400)
    s = fake(binary, tmp_path, args=("--archive", tmp_path / "arc"),
               env={"FTIO_FAKE_IMAGE": str(img),
                    "FTWEBD_FAKE_ROW_DELAY_MS": "40"})
    strip(s)
    s.claim()
    big = dict(WINDOW, h=4000)
    ids = [s.add(archive(name="%02d" % n, then="wait", window=big))
           for n in (1, 2)]
    assert s.req("POST", "/api/session/detach") == (200, {"ok": True})
    assert s.tasks()["detached"] is True
    s.token = ""
    return s, ids


def test_detach_outlives_the_page(binary, tmp_path):
    s, ids = detached_server(binary, tmp_path)
    try:
        time.sleep(ALIVE_MS * 3 / 1000)
        assert s.task(ids[1])["state"] in ("queued", "running")
        # a plain claim: busy; attach: granted, the job runs on
        assert s.req("POST", "/api/session", token="") == \
            (409, {"error": "busy"})
        code, b = s.req("POST", "/api/session?attach=1", token="")
        assert code == 200
        s.token = b["token"]
        assert s.tasks()["detached"] is True
        assert s.wait(ids[1], secs=120)["state"] == "done"
        assert s.task(ids[0])["state"] == "done"
        assert s.tasks()["detached"] is False
        assert (tmp_path / "arc" / "a" / "02.dng").exists()
    finally:
        s.close()


def test_force_ends_a_detached_job(binary, tmp_path):
    s, ids = detached_server(binary, tmp_path)
    try:
        s.wait(ids[0], ("running",))
        code, b = s.req("POST", "/api/session?force=1", token="")
        assert code == 200
        assert s.wait(ids[0])["state"] == "stopped"
        assert s.task(ids[1])["state"] == "stopped"
        assert s.task(ids[1])["reason"] == "job ended"
        assert not (tmp_path / "arc" / "a" / "01.dng").exists()
        assert s.tasks()["detached"] is False
    finally:
        s.close()


def test_detach_refused_with_a_sweep(ctl):
    ctl.add(sweep())
    code, b = ctl.req("POST", "/api/session/detach")
    assert code == 409 and "needs the page" in b["error"]


def test_detach_refused_without_a_job(ctl):
    assert ctl.req("POST", "/api/session/detach") == \
        (409, {"error": "no job"})


def test_detach_needs_the_controller(ctl):
    ctl.add(preview())
    assert ctl.req("POST", "/api/session/detach", token="")[0] == 401
    assert ctl.req("POST", "/api/session/detach", token="0" * 32)[0] == 403
