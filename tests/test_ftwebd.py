# SPDX-License-Identifier: GPL-2.0-or-later
"""ftwebd, Sancho's web server, on ftio's scripted fake scanner
(ftwebd_fake, as ft_fake): the session lock and its token checks, the
viewer's metadata-only routes, the task queue's JSON routes and every
refusal, a focus sweep answered over HTTP, the end of a job (controller
gone, take-over), the event stream, the ledger, strip.resume, a failed
park, the microcode at start, a clean stop, and one share window's data
stream byte for byte as ft wrote its files
(tests/fixtures/ftwebd/share_window.json); the data stream itself (every
record from 0, a reconnect without loss or duplicate, a full ring that
pauses the scanner, no scan file under strips/); also the page's files
and the strip files' checks, as before."""
import hashlib
import json
import os
import re
import shutil
import signal
import socket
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


class Server:
    """ftwebd_fake in cwd; devs: the fake's personas"""

    def __init__(self, binary, cwd, args=(), devs="micro-scan", env=None,
                 alive_ms=ALIVE_MS, auto_ack=False):
        """auto_ack: each data record freed as it is pushed (a page that
        saves at once: fake() below), so a test that reads no stream
        never fills the ring; False (a page that reads the data stream,
        and the data stream's own tests): records wait for their ack"""
        self.port = free_port()
        self.cwd = Path(cwd)
        self.log = self.cwd / "cdb.log"
        env = dict(os.environ, FTIO_FAKE_DEVS=devs,
                   FTIO_FAKE_LOG=str(self.log), **(env or {}))
        env.setdefault("FTIO_FAKE_IMAGE", "")
        if auto_ack:
            env.setdefault("FTWEBD_FAKE_AUTO_ACK", "1")
        self.out = open(self.cwd / "ftwebd.out", "wb")
        self.p = subprocess.Popen(
            [str(binary), "--port", str(self.port),
             "--www", str(ROOT / "quixote" / "www"),
             "--session-alive-ms", str(alive_ms), *map(str, args)],
            cwd=cwd, env=env, stdout=self.out, stderr=subprocess.STDOUT)
        self.token = ""
        for _ in range(200):
            try:
                socket.create_connection(("127.0.0.1", self.port), 0.1).close()
                return
            except OSError:
                if self.p.poll() is not None:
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
        r = urllib.request.Request("http://127.0.0.1:%d%s" % (self.port, path),
                                   data=data, method=method)
        token = self.token if token is None else token
        if token:
            r.add_header("X-Sancho-Token", token)
        for k, v in (headers or {}).items():
            r.add_header(k, v)
        try:
            with urllib.request.urlopen(r, timeout=10) as f:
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


# --- the data stream (sancho/sc_data.h's wire) ---

# the record types, pinned (the page reads the same numbers)
HEADER, CAL, FAUL, IMAGE, END, ERROR = 1, 2, 3, 4, 5, 6


class Data:
    """GET /api/tasks/<id>/data?from=<n> on a raw socket: its records as
    (type, index, payload), little-endian [u8][u32][u32][bytes]"""

    def __init__(self, s, tid, frm=0, token=None):
        self.s = s
        self.tid = tid
        self.c = socket.create_connection(("127.0.0.1", s.port), 5)
        token = s.token if token is None else token
        self.c.sendall(b"GET /api/tasks/%d/data?from=%d HTTP/1.1\r\n"
                       b"X-Sancho-Token: %s\r\n\r\n"
                       % (tid, frm, token.encode()))
        self.c.settimeout(0.2)
        self.buf = b""
        self.eof = False
        head = self.take_until(b"\r\n\r\n")
        self.status = int(head.split()[1])
        self.head = head

    def fill(self, secs):
        t0 = time.time()
        while time.time() - t0 < secs:
            try:
                d = self.c.recv(1 << 20)
            except socket.timeout:
                continue
            if not d:
                self.eof = True
            self.buf += d
            return d
        return None

    def take_until(self, mark, secs=10):
        t0 = time.time()
        while mark not in self.buf:
            if time.time() - t0 > secs or self.fill(secs) == b"":
                raise RuntimeError("no %r in %r" % (mark, self.buf[-300:]))
        head, _, self.buf = self.buf.partition(mark)
        return head

    def record(self, secs=10):
        """the next record, or None once the response ended"""
        t0 = time.time()
        while True:
            if len(self.buf) >= 9:
                kind, index, length = struct.unpack("<BII", self.buf[:9])
                if len(self.buf) >= 9 + length:
                    payload = self.buf[9:9 + length]
                    self.buf = self.buf[9 + length:]
                    return kind, index, payload
            if self.eof:
                assert self.buf == b"", self.buf[:40]
                return None
            if time.time() - t0 > secs:
                raise RuntimeError("no record")
            self.fill(0.2)

    def close(self):
        self.c.close()


def ack(s, tid, record):
    return s.req("POST", "/api/tasks/%d/ack?record=%d" % (tid, record))


def read_all(s, tid, frm=0, ack_every=16, secs=60):
    """every record of task tid from frm on, acked as they come, until the
    response ends (the task ended)"""
    d = Data(s, tid, frm)
    assert d.status == 200, d.head
    got = []
    t0 = time.time()
    while time.time() - t0 < secs:
        r = d.record(secs)
        if r is None:
            break
        got.append(r)
        if len(got) % ack_every == 0:
            assert ack(s, tid, r[1] + 1) == (200, {"ok": True})
    else:
        raise RuntimeError("the stream never ended")
    d.close()
    if got:
        ack(s, tid, got[-1][1] + 1)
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


def test_data_from_zero_gets_every_record(binary, tmp_path):
    s = data_server(binary, tmp_path)
    try:
        tid = s.add(share())
        recs = read_all(s, tid)
        assert s.wait(tid)["state"] == "done"
        assert [r[1] for r in recs] == list(range(len(recs)))
        sc = scans(recs)
        assert list(sc) == [0]
        h = sc[0]["header"]
        assert (h["preset"], h["ppi"], h["px"], h["lines"], h["bin"],
                h["blklen"], h["cal_lines"], h["lamp"]) == \
            ("crop", "1000", "79", "39", "6", "474", "250", "255")
        assert int(h["image_base"]) == 252
        assert len(sc[0]["cal"]) == 250 and len(sc[0]["image"]) == 39
        assert all(len(l) == 474 for l in sc[0]["cal"] + sc[0]["image"])
        assert len(sc[0]["faul"]) == 318
        assert sc[0]["end"] == {"crop": "0", "kept": "39", "wanted": "39"}
        assert recs[-1][0] == END
        no_scan_files(s)
        # everything acked: from the next index the ended task has
        # nothing; from 0 its records are gone
        d = Data(s, tid, len(recs))
        assert d.status == 200 and d.record() is None
        d.close()
        d = Data(s, tid)
        assert d.status == 410
        d.close()
    finally:
        s.close()


def test_data_reconnect_resumes_without_loss(binary, tmp_path):
    """a page that read some, acked fewer and reloaded: from=n gives n on,
    once each, in order; a newer GET ends the older"""
    s = data_server(binary, tmp_path)
    try:
        tid = s.add(share())
        first = Data(s, tid)
        got = [first.record() for _ in range(100)]
        assert [r[1] for r in got] == list(range(100))
        assert ack(s, tid, 60) == (200, {"ok": True})
        # reloaded: the records from 60 on (60..99 again: never acked)
        second = Data(s, tid, 60)
        assert second.status == 200
        # the older stream ends at once (what it had buffered aside)
        t0 = time.time()
        while first.record() is not None:
            assert time.time() - t0 < 5
        first.close()
        rest = []
        while True:
            r = second.record()
            if r is None:
                break
            rest.append(r)
            if len(rest) % 16 == 0:
                ack(s, tid, r[1] + 1)
        second.close()
        assert [r[1] for r in rest] == list(range(60, 60 + len(rest)))
        whole = got[:60] + rest
        assert [r[1] for r in whole] == list(range(len(whole)))
        assert whole[-1][0] == END and len(scans(whole)[0]["image"]) == 39
        assert s.wait(tid)["state"] == "done"
        # an ack past the newest: all freed
        assert ack(s, tid, 4294967295) == (200, {"ok": True})
    finally:
        s.close()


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
        recs = read_all(s, tid)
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
        recs = read_all(s, pv)
        assert s.wait(pv)["state"] == "done"
        sc = scans(recs)[0]
        assert sc["header"]["preset"] == "preview"
        assert sc["header"]["ppi"] == "525"
        assert len(sc["image"]) == 4795
        sh = s.add(share())
        read_all(s, sh)
        assert s.wait(sh)["state"] == "done"
        no_scan_files(s)
        assert sorted(p.name for p in (s.cwd / "strips" / "a").iterdir()) \
            == []
    finally:
        s.close()


def test_data_stopped_task_sends_error(binary, tmp_path):
    """a deleted waiting sweep: its crops' records dropped, one ERROR"""
    s = data_server(binary, tmp_path)
    try:
        tid = s.add(sweep())
        # three crops are more than the ring: read them as they come
        d = Data(s, tid)
        got = []
        while not got or got[-1][0] != END or \
                not got[-1][2].startswith(b"crop=3 "):
            got.append(d.record())
            if len(got) % 16 == 0:
                ack(s, tid, got[-1][1] + 1)
        ack(s, tid, got[-1][1] + 1)
        s.wait(tid, ("waiting",))
        assert sorted(scans(got)) == [1, 2, 3]
        assert [r[1] for r in got] == list(range(len(got)))
        assert s.req("DELETE", "/api/tasks/%d" % tid)[1]["was"] == "stopping"
        r = d.record()
        assert r[0] == ERROR and r[1] == got[-1][1] + 1
        assert r[2] == b"stopped"
        assert d.record() is None
        d.close()
        no_scan_files(s)
    finally:
        s.close()


def test_data_routes_refused(ctl):
    """unknown task 404, a malformed from or record 422, the ring not
    the task's 410"""
    assert ctl.req("GET", "/api/tasks/99/data", raw=True)[0] == 404
    assert ctl.req("GET", "/api/tasks/1/data?from=x", raw=True)[0] == 422
    assert ctl.req("POST", "/api/tasks/1/ack")[0] == 422
    assert ctl.req("POST", "/api/tasks/1/ack?record=-1")[0] == 422
    assert ctl.req("POST", "/api/tasks/1/ack?record=0")[0] == 410
    # auto-acked records are gone at once
    tid = ctl.add(share())
    assert ctl.wait(tid)["state"] == "done"
    d = Data(ctl, tid)
    assert d.status == 410
    d.close()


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
    ("GET", "/api/tasks/1/data", None),
    ("POST", "/api/tasks/1/ack?record=0", None),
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
    # no image data: not the data stream, not its ack
    code, b = ctl.req("GET", "/api/tasks/%d/data" % tid, raw=True, token="")
    assert code == 401 and b"\x00" not in b
    assert ctl.req("POST", "/api/tasks/%d/ack?record=0" % tid, raw=True,
                   token="")[0] == 401
    # the stream carries no image data at all, only metadata
    st = Stream(ctl, "?since=0")
    seen = st.until(lambda e: e[1] == "line" and
                    e[2]["text"].startswith("progress lines 4795/"))
    st.close()
    assert {e[1] for e in seen} <= {"queue", "session", "line"}
    for _, _, data in seen:
        assert set(data) in ({"id", "text"},
                             {"rev", "has_controller", "epoch"},
                             {"rev", "is_park_failed", "is_ledger_failed",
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
        files = scan_files(scans(read_all(s, tid))[0])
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
        recs = Data(s, tid)
        if recs.status == 200:
            r = recs.record()
            assert r is None or r[0] == ERROR
        else:
            # failed before its scan began: the ring never was its
            assert recs.status == 410
        recs.close()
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
