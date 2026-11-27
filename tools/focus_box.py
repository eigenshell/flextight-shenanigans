#!/usr/bin/env python3
"""focus_box: drive Sancho (ftwebd) from a script for the focus search
tests (notes/specs/2026-11-25-focus-search-design.md): previews and
focus crops over the HTTPS API and the data socket, each scan saved as
ft's files (.raw, .raw.cal, .raw.faul, .raw.txt), the crops scored with
focus_score. Scan data goes under notes/ (never the repo).

  focus_box.py [--box URL] [--force] [--out DIR] preview STRIP
  focus_box.py ... gate1 STRIP --ppi P [--bin B] [--centre C] [--step S]
                   [--n N] [--spots K] [--repeat]
  focus_box.py ... report STRIP
  focus_box.py ... repeat STRIP --ppi P [--bin B] [--frames 2,6] [--rounds R]
                   [--centre C] [--jitter J]
  focus_box.py ... repeat-report STRIP
  focus_box.py ... caltest STRIP --ppi P [--bin B] --frame N [--centre C]

preview: the strip's preview scanned (STRIP is only a label: Sancho
keeps no strips) and saved (OUT/STRIP/strip.raw...), the frames found by
the engine (ftdev --stream) -> OUT/STRIP/strip.job.
gate1: spots along the strip (frame middles and gaps between frames), a
focus task each (a share task over the band whose window is never
scanned: once the crops decided, the driver stops it; N offsets STEP
apart around the expected peak, 2 more past an end when a region peaks
there), each crop
scored by region (picture, rebate, all) -> OUT/STRIP/gate1-<ppi>.jsonl.
The next spot starts at this one's peak. --repeat: the first spot once
more at the end (drift and repeatability).
report: Gate 1's numbers from the jsonl files.

The session: claimed (--force takes it from an open page); kept alive by
the polls. Ctrl-C stops the task (DELETE) before leaving.
"""
import argparse
import base64
import hashlib
import json
import math
import os
import re
import socket
import ssl
import struct
import subprocess
import sys
import time
import urllib.error
import urllib.parse
import urllib.request
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import focus_score  # noqa: E402

ROOT = Path(__file__).resolve().parent.parent
HEADER, CAL, FAUL, IMAGE, END, ERROR = 1, 2, 3, 4, 5, 6
GUID = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11"
# ft's .raw.txt keys, in its order
TXT_KEYS = ("preset", "ppi", "px", "x", "lines", "y", "bin", "blklen",
            "kept", "cal_lines", "ccd", "optic", "lamp")
# the 95 % depth of field (ft_focus.h): K (1 + m) / m^2 x bin
PITCH, DOF_K = 3.4799e-4, 980.0
# this run's stamp in its task names (Sancho refuses a name twice a strip)
STAMP = time.strftime("%H%M%S")


def dof95(ppi, b):
    m = PITCH * ppi * b
    return DOF_K * (1 + m) / (m * m) * b


def search_step(dof):
    """a search's crop step (ft_get_share_focus_step: DOF95/2 on a 50-step
    grid, at least 500)"""
    return max(500, int(dof / 2 / 50 + 0.5) * 50)


def band_mm(ppi, b):
    """the engine's focus band height (focus_band_mm): as many lines as
    the score needs, at most 1 mm"""
    return min(1.0, (64 + 12 // b + 2) * 25.4 / ppi)


def say(*a):
    print(time.strftime("%H:%M:%S"), *a, flush=True)


def insecure():
    c = ssl.create_default_context()
    c.check_hostname = False
    c.verify_mode = ssl.CERT_NONE
    return c


class Box:
    def __init__(self, url):
        u = urllib.parse.urlparse(url)
        self.url, self.host = url.rstrip("/"), u.hostname
        self.port = u.port or (443 if u.scheme == "https" else 80)
        self.tls = u.scheme == "https"
        self.token = ""

    def req(self, method, path, body=None, form=False, raw=False):
        data = None
        if form:
            data = urllib.parse.urlencode(body).encode()
        elif isinstance(body, (dict, list)):
            data = json.dumps(body).encode()
        elif isinstance(body, str):
            data = body.encode()
        r = urllib.request.Request(self.url + path, data=data, method=method)
        if self.token:
            r.add_header("X-Sancho-Token", self.token)
        try:
            with urllib.request.urlopen(
                    r, timeout=20,
                    context=insecure() if self.tls else None) as f:
                code, text = f.status, f.read()
        except urllib.error.HTTPError as e:
            code, text = e.code, e.read()
        if raw:
            return code, text
        try:
            return code, json.loads(text) if text else {}
        except ValueError:
            return code, {"text": text.decode(errors="replace")}

    def claim(self, force):
        code, b = self.req("POST", "/api/session" + ("?force=1" if force
                                                      else ""))
        if code != 200:
            sys.exit("claim: %d %s (the page holds the scanner: close it, "
                     "or --force)" % (code, b))
        self.token = b["token"]

    def tasks(self):
        return self.req("GET", "/api/tasks")[1]

    def task(self, tid):
        for t in self.tasks().get("tasks", []):
            if t["id"] == tid:
                return t
        return None


class Data:
    """the data socket (GET /api/data), as the page speaks it"""

    def __init__(self, box):
        c = socket.create_connection((box.host, box.port), 20)
        if box.tls:
            c = insecure().wrap_socket(c, server_hostname=box.host)
        key = base64.b64encode(os.urandom(16)).decode()
        c.sendall(("GET /api/data HTTP/1.1\r\nHost: %s\r\n"
                   "Upgrade: websocket\r\nConnection: Upgrade\r\n"
                   "Sec-WebSocket-Key: %s\r\nSec-WebSocket-Version: 13"
                   "\r\n\r\n" % (box.host, key)).encode())
        c.settimeout(0.5)
        self.c, self.buf, self.closed = c, bytearray(), None
        head = self.until(b"\r\n\r\n")
        if int(head.split()[1]) != 101:
            raise RuntimeError("data socket: %r" % head[:200])
        want = base64.b64encode(hashlib.sha1((key + GUID).encode()).digest())
        assert b"Sec-WebSocket-Accept: " + want in head
        self.text("hello " + box.token)

    def until(self, mark):
        t0 = time.time()
        while mark not in self.buf:
            if time.time() - t0 > 20:
                raise RuntimeError("data socket: no handshake")
            try:
                d = self.c.recv(1 << 16)
            except socket.timeout:
                continue
            if not d:
                raise RuntimeError("data socket closed")
            self.buf += d
        i = self.buf.index(mark)
        head = bytes(self.buf[:i])
        del self.buf[:i + len(mark)]
        return head

    def send(self, op, payload):
        n = len(payload)
        head = struct.pack(">BB", 0x80 | op, 0x80 | n) if n < 126 else \
            struct.pack(">BBH", 0x80 | op, 0x80 | 126, n)
        k = os.urandom(4)
        self.c.sendall(head + k + bytes(b ^ k[i % 4]
                                        for i, b in enumerate(payload)))

    def text(self, t):
        self.send(1, t.encode())

    def frame(self):
        b = self.buf
        if len(b) < 2:
            return None
        n, at = b[1] & 0x7F, 2
        if n == 126:
            if len(b) < 4:
                return None
            n, at = struct.unpack_from(">H", b, 2)[0], 4
        elif n == 127:
            if len(b) < 10:
                return None
            n, at = struct.unpack_from(">Q", b, 2)[0], 10
        if len(b) < at + n:
            return None
        op, p = b[0] & 0x0F, bytes(b[at:at + n])
        del b[:at + n]
        return op, p

    def record(self):
        """the next record (kind, index, payload); None when none came in
        ~0.5 s; raises when Sancho closed"""
        while True:
            f = self.frame()
            if f is None:
                try:
                    d = self.c.recv(1 << 20)
                except socket.timeout:
                    return None
                if not d:
                    raise RuntimeError("data socket ended")
                self.buf += d
                continue
            op, p = f
            if op == 2:
                kind, index, length = struct.unpack("<BII", p[:9])
                return kind, index, p[9:]
            if op == 9:
                self.send(10, p)
            elif op == 8:
                code = struct.unpack(">H", p[:2])[0] if len(p) >= 2 else None
                raise RuntimeError("data socket closed %s %r" % (code, p[2:]))

    def close(self):
        try:
            self.send(8, struct.pack(">H", 1000))
        except OSError:
            pass
        self.c.close()


def keys(payload):
    return dict(l.split("=", 1) for l in
                payload.decode().replace(" ", "\n").splitlines() if "=" in l)


def sqrt1_decode(codes, files):
    """a preview line's sqrt1 codes (notes/specs/2026-11-17-preview-8bit-
    design.md) back to 16-bit samples above each channel's dark offset
    (the lowest of the first 100 CAL lines' samples - 8)"""
    if files["table"] is None:
        offs = [max(m - 8, 0) if m is not None else 0 for m in files["low"]]
        files["table"] = [[o + round(16383 * (c / 255) ** 2)
                           for c in range(256)] for o in offs]
    t = files["table"]
    return struct.pack("<%dH" % len(codes),
                       *(t[i % 3][c] for i, c in enumerate(codes)))


def run(box, task, out, decide=None):
    """task posted and streamed: each scan saved to out (a preview as
    strip.*, crop k as <name>_f<k>.*); decide(crops [(offset, base path)])
    -> an answer ({"sweep": [...]} or {"offset": N}) once every asked
    crop is in. Returns (the task's last state, crops)."""
    data = Data(box)
    code, b = box.req("POST", "/api/tasks", task)
    if code != 202:
        data.close()
        raise RuntimeError("task: %d %s" % (code, b))
    tid = b["id"]
    data.text("open %d 0" % tid)
    asked = list(task.get("focus", {}).get("sweep", []))
    crops, cur, files, ended, last_poll = [], None, None, False, 0
    try:
        while True:
            r = data.record()
            if time.time() - last_poll > 3:
                last_poll = time.time()
                t = box.task(tid)
                if t and t["state"] in ("done", "failed", "stopped"):
                    ended = t
                    if cur is None:
                        break
            if r is None:
                continue
            kind, index, p = r
            data.text("ack %d %d" % (tid, index + 1))
            if kind == HEADER:
                cur = keys(p)
                k = int(cur.get("crop", 0))
                stem = "strip" if task["kind"] == "preview" else \
                    "%s_f%d" % (task["name"], k)
                path = out / (stem + ".raw")
                files = {"path": path, "raw": open(path, "wb"),
                         "cal": open(str(path) + ".cal", "wb"), "k": k,
                         "sqrt1": cur.get("encoding") == "sqrt1",
                         "low": [None] * 3, "cals": 0, "table": None}
            elif kind == FAUL:
                (Path(str(files["path"]) + ".faul")).write_bytes(p)
            elif kind == CAL:
                files["cal"].write(p)
                if files["sqrt1"] and files["cals"] < 100:
                    v = struct.unpack("<%dH" % (len(p) // 2), p)
                    for c in range(3):
                        m, lo = min(v[c::3]), files["low"][c]
                        files["low"][c] = m if lo is None else min(lo, m)
                files["cals"] += 1
            elif kind == IMAGE:
                if files["sqrt1"]:
                    p = sqrt1_decode(p, files)
                files["raw"].write(p)
            elif kind == ERROR:
                raise RuntimeError("scan error: %r" % p[:300])
            elif kind == END:
                e = keys(p)
                files["raw"].close()
                files["cal"].close()
                # a crop with no calibration of its own (cal_from=n: the
                # search calibrates once): crop n's, so ft's files hold
                if files["cals"] == 0 and cur.get("cal_from"):
                    src = out / ("%s_f%s.raw.cal" % (task["name"],
                                                     cur["cal_from"]))
                    Path(str(files["path"]) + ".cal").write_bytes(
                        src.read_bytes())
                cur["kept"] = e.get("kept", cur.get("lines", ""))
                Path(str(files["path"]) + ".txt").write_text(
                    "".join("%s=%s\n" % (k, cur.get(k, "")) for k in TXT_KEYS))
                k = files["k"]
                cur = None
                if k == 0:
                    say("scanned", files["path"].name)
                    continue
                crops.append((asked[k - 1], files["path"]))
                say("crop %d at %+d" % (k, asked[k - 1]))
                if len(crops) == len(asked) and decide is not None:
                    a = decide(crops)
                    if "sweep" not in a:
                        # the focus found: the share task's window is
                        # not wanted, the task stopped
                        c, bb = box.req("DELETE", "/api/tasks/%d" % tid)
                        if c not in (200, 202):
                            raise RuntimeError("stop: %d %s" % (c, bb))
                        say("answered", a, "(stopped, no window)")
                        continue
                    asked += a["sweep"]
                    c, bb = box.req("PUT", "/api/tasks/%d/focus" % tid, a)
                    if c != 200:
                        raise RuntimeError("answer: %d %s" % (c, bb))
                    say("answered", a)
            if ended and cur is None:
                break
        while True:
            t = box.task(tid)
            if t["state"] in ("done", "failed", "stopped"):
                return t, crops
            time.sleep(1)
    except BaseException:
        box.req("DELETE", "/api/tasks/%d" % tid)
        raise
    finally:
        data.close()


# ------------------------------------------------------------ preview

def frames_of(job_text):
    """[(n, type, y0, x0, length, width)] from a job's text (mm)"""
    out, n, typ = [], None, None
    for line in job_text.splitlines():
        m = re.match(r"\[frame (\d+)\]", line)
        if m:
            n = int(m.group(1))
        m = re.match(r"type = (\w+)", line)
        if m:
            typ = m.group(1)
        m = re.match(r"window = ([\d.]+) ([\d.]+) ([\d.]+) ([\d.]+)", line)
        if m and n is not None:
            out.append((n, typ) + tuple(float(v) for v in m.groups()))
    return out


def cmd_preview(box, a, out):
    t, _ = run(box, {"strip": a.strip, "kind": "preview", "name": "strip",
                     "then": "home"}, out)
    if t["state"] != "done":
        sys.exit("preview: %s" % t)
    cli = ROOT / "quixote" / "engine" / "ftdev"
    r = subprocess.run([str(cli), "--stream", str(out / "strip")],
                       capture_output=True, text=True)
    if r.returncode != 0 or "[strip]" not in r.stdout:
        sys.exit("frames: %s" % (r.stderr or r.stdout)[-500:])
    job = r.stdout[r.stdout.index("[strip]"):]
    (out / "strip.job").write_text(job)
    for f in frames_of(job):
        say("frame %d %s: y %.2f..%.2f x %.2f..%.2f" %
            (f[0], f[1], f[2], f[2] + f[4], f[3], f[3] + f[5]))


# ------------------------------------------------------------ gate 1

def log_peak(xs, ys):
    """the log-parabola's top through the highest point and its
    neighbours; None at an end or not finite"""
    good = [(x, y) for x, y in zip(xs, ys) if y is not None and y > 0]
    if len(good) < 3:
        return None
    good.sort()
    i = max(range(len(good)), key=lambda k: good[k][1])
    if i == 0 or i == len(good) - 1:
        return None
    (x0, y0), (x1, y1), (x2, y2) = good[i - 1:i + 2]
    l0, l1, l2 = math.log(y0), math.log(y1), math.log(y2)
    d1, d2 = (l1 - l0) / (x1 - x0), (l2 - l1) / (x2 - x1)
    q = (d2 - d1) / (x2 - x0)
    if q >= 0:
        return None
    p = (x0 + x1) / 2 - d1 / (2 * q)
    top = math.exp(l0 + d1 * (p - x0) + q * (p - x0) * (p - x1))
    return {"peak": p, "top": top, "k": -q}


def spots(frames, k):
    """k spots spread along the strip: frame middles and gaps between
    frames (>= 0.5 mm), alternating; (label, y_mm band centre, band h,
    frame across x0..x1)"""
    fr = sorted(frames, key=lambda f: f[2])
    middles = [("frame%d" % f[0], f[2] + f[4] / 2, 0.6, (f[3], f[3] + f[5]))
               for f in fr if f[1] in ("full", "half", "partial")]
    gaps = []
    for f, g in zip(fr, fr[1:]):
        a, b = f[2] + f[4], g[2]
        if b - a >= 0.5:
            gaps.append(("gap%d-%d" % (f[0], g[0]), (a + b) / 2,
                         min(0.6, b - a - 0.2), (f[3], f[3] + f[5])))
    picked, i = [], 0
    while len(picked) < k and (middles or gaps):
        src = middles if (i % 2 == 0 and middles) or not gaps else gaps
        picked.append(src.pop(len(src) // 2 if len(picked) == 0 else
                              (0 if i % 4 < 2 else -1)))
        i += 1
    return sorted(picked, key=lambda s: s[1])


def bucket_offset(box, holder, ppi, b):
    """the map's offset for holder at ppi x bin's bucket (nearest), 0"""
    code, text = box.req("GET", "/api/focusmap", raw=True)
    best = None
    for line in text.decode(errors="replace").splitlines():
        w = line.split()
        if len(w) >= 4 and w[0] == holder and w[2] == "offset":
            d = abs(int(w[1]) - ppi * b)
            if best is None or d < best[0]:
                best = (d, int(w[3]))
    return best[1] if best else 0


def cmd_gate1(box, a, out):
    job = (out / "strip.job").read_text()
    frames = frames_of(job)
    holder = re.search(r"holder = (\S+)", job).group(1)
    b = a.bin
    dof = dof95(a.ppi, b)
    step = a.step or max(250, round(dof / 2 / 50) * 50)
    centre = a.centre if a.centre is not None else \
        bucket_offset(box, holder, a.ppi, b)
    plan = spots(frames, a.spots)
    if a.repeat:
        plan.append(plan[0])
    say("ppi %d bin %d DOF95 %.0f step %d start %+d; %d spots" %
        (a.ppi, b, dof, step, centre, len(plan)))
    log = out / ("gate1-%d.jsonl" % a.ppi)
    for si, (label, y, h, fx) in enumerate(plan):
        x0 = max(0.811, fx[0] - 4.2)
        x1 = min(31.99, fx[0] + 9.0)
        band = {"x": round(x0 * 1000), "y": round((y - h / 2) * 1000),
                "w": round((x1 - x0) * 1000), "h": round(h * 1000)}
        offs = [round(centre + (i - (a.n - 1) / 2) * step)
                for i in range(a.n)]
        name = "g%d_s%02d_%s" % (a.ppi, si, STAMP)
        scores = {}
        regions = ("all",) if label.startswith("gap") else \
            ("picture", "rebate")

        def score_all(crops):
            for o, p in crops:
                if o not in scores:
                    scores[o] = focus_score.score(p, [x0, x1], list(fx))
            return scores

        def decide(crops, extended=[False]):
            sc = score_all(crops)
            xs = sorted(sc)
            if not extended[0] and len(xs) + 2 <= 8:
                for reg in regions:
                    ys = [(sc[x][reg] or {}).get("grain") for x in xs]
                    if None in ys:
                        continue
                    i = max(range(len(ys)), key=lambda k: ys[k])
                    if i in (0, len(ys) - 1):
                        sgn = 1 if i else -1
                        edge = xs[i]
                        extended[0] = True
                        return {"sweep": [edge + sgn * step,
                                          edge + 2 * sgn * step]}
            pk = log_peak(xs, [(sc[x][regions[0]] or {}).get("grain")
                               for x in xs])
            return {"offset": round(pk["peak"]) if pk else round(centre)}

        say("spot %d/%d %s y %.2f h %.2f x %.2f..%.2f, offsets %s" %
            (si + 1, len(plan), label, y, h, x0, x1, offs))
        t0 = time.time()
        task = {"strip": a.strip, "kind": "share", "name": name,
                "window": dict(band, ppi=a.ppi, bin=b),
                "focus": {"sweep": offs, "crop": band}, "then": "home"}
        t, crops = run(box, task, out, decide)
        sc = score_all(crops)
        xs = sorted(sc)
        rec = {"spot": label, "y": y, "h": h, "band": [x0, x1],
               "frame": list(fx), "ppi": a.ppi, "bin": b, "dof95": dof,
               "step": step, "start": centre, "state": t["state"],
               "secs": round(time.time() - t0), "time": time.time(),
               "crops": [{"offset": x, "scores": sc[x]} for x in xs],
               "peaks": {}}
        for reg in ("picture", "rebate", "all"):
            ys = [(sc[x].get(reg) or {}).get("grain") for x in xs]
            if None not in ys:
                rec["peaks"][reg] = log_peak(xs, ys)
        with open(log, "a") as f:
            f.write(json.dumps(rec) + "\n")
        main_peak = rec["peaks"].get(regions[0])
        say("spot %s: %s (%d s)" % (label, {r: (round(p["peak"]),
                                               round(p["top"], 4))
                                           if p else None
                                           for r, p in rec["peaks"].items()},
                                       rec["secs"]))
        if main_peak:
            centre = round(main_peak["peak"])


# ------------------------------------------------------------ repeat

def textured_band(out, frame):
    """the frame's 1 mm band for a focus search (mm along), from the
    preview (strip.raw), the page's rule (ft_find_focus_band): of 9
    candidates 2 mm in from its ends, those with at least half the most
    texture, then the brightest (the grain's signal over the noise)"""
    meta = focus_score.read_meta(out / "strip.raw")
    t, _, _ = focus_score.load(out / "strip.raw")
    ppi = float(meta["ppi"])
    per_mm = ppi / 25.4
    n, typ, y0, x0, length, width = frame
    cands = []
    for k in range(1, 10):
        yc = y0 + 2 + (length - 4) * k / 10.0
        a, b = int((yc - 0.5) * per_mm), int((yc + 0.5) * per_mm)
        c0, c1 = int(x0 * per_mm), int((x0 + width) * per_mm)
        if a < 0 or b > t.shape[0] or b - a < 3 or c1 - c0 < 3:
            continue
        keep = focus_score.np.zeros(t.shape, bool)
        keep[a:b, c0:c1] = True
        s = focus_score.sobel_score(t, keep)
        if s is not None:
            cands.append((yc, s, float(t[a:b, c0:c1].mean())))
    if not cands:
        return y0 + length / 2
    best = max(c[1] for c in cands)
    return max((c for c in cands if c[1] >= best / 2), key=lambda c: c[2])[0]


def engine_search(ppi, b, centre, width, reference, crops, typical=0):
    """ftdev --search over the crops [(offset, path)]: the crops'
    grain scores and the decision (the page's engine, exactly)"""
    cli = ROOT / "quixote" / "engine" / "ftdev"
    r = subprocess.run([str(cli), "--search", str(ppi), str(b), str(centre),
                        str(width), str(reference), str(typical), "1",
                        *("%d@%s" % (o, p) for o, p in crops)],
                       capture_output=True, text=True)
    if r.returncode != 0:
        raise RuntimeError("search: " + r.stderr)
    lines = r.stdout.splitlines()
    scores = [json.loads(l)["sharp"] for l in lines[:-1]]
    return scores, json.loads(lines[-1])


def cmd_repeat(box, a, out):
    """each chosen frame searched a.rounds times from the same prior (the
    map's base, + a.jitter steps on odd rounds), crops only: how far the
    found focus spreads, how many crops each took"""
    job = (out / "strip.job").read_text()
    frames = {f[0]: f for f in frames_of(job)}
    holder = re.search(r"holder = (\S+)", job).group(1)
    b = a.bin
    dof = dof95(a.ppi, b)
    step = search_step(dof)
    base = a.centre if a.centre is not None else \
        bucket_offset(box, holder, a.ppi, b)
    picked = [int(x) for x in a.frames.split(",")]
    log = out / ("repeat-%d.jsonl" % a.ppi)
    widths, tops = [], []
    say("ppi %d bin %d DOF95 %.0f step %d base %+d; frames %s x %d rounds" %
        (a.ppi, b, dof, step, base, picked, a.rounds))
    bands = {n: textured_band(out, frames[n]) for n in picked}
    for rnd in range(a.rounds):
        for n in picked:
            f = frames[n]
            y = bands[n]
            x0 = max(0.811, f[3] + 0.5)
            x1 = min(31.99, f[3] + f[5] - 0.5)
            h = band_mm(a.ppi, b)
            band = {"x": round(x0 * 1000), "y": round((y - h / 2) * 1000),
                    "w": round((x1 - x0) * 1000), "h": round(h * 1000)}
            prior = base + (a.jitter if rnd % 2 else 0)
            width = sorted(widths)[len(widths) // 2] if widths else 0
            typical = sorted(tops)[len(tops) // 2] if tops else 0
            first = [prior - step, prior + step]
            result = {}

            def decide(crops):
                scores, d = engine_search(a.ppi, b, prior, width, 0, crops,
                                          typical)
                result.update(d, scores=scores)
                if "next" in d:
                    return {"sweep": [d["next"]]}
                if "peak" in d:
                    return {"offset": round(d["peak"])}
                return {"offset": prior}
            t0 = time.time()
            name = "r%d_f%02d_%d_%s" % (a.ppi, n, rnd, STAMP)
            task = {"strip": a.strip, "kind": "share", "name": name,
                    "window": dict(band, ppi=a.ppi, bin=b),
                    "focus": {"sweep": first, "crop": band}, "then": "home"}
            say("round %d frame %d band %.2f prior %+d" % (rnd, n, y, prior))
            t, crops = run(box, task, out, decide)
            rec = {"round": rnd, "frame": n, "band": y, "prior": prior,
                   "width_in": width, "ppi": a.ppi, "bin": b, "dof95": dof,
                   "step": step, "secs": round(time.time() - t0),
                   "offsets": [o for o, _ in crops],
                   "scores": result.get("scores"),
                   "peak": result.get("peak"), "none": result.get("none"),
                   "crops": len(crops), "width": result.get("width"),
                   "state": t["state"], "time": time.time()}
            if result.get("width"):
                widths.append(result["width"])
            if result.get("top") and result.get("crops", 0) >= 3:
                tops.append(result["top"])
            with open(log, "a") as fh:
                fh.write(json.dumps(rec) + "\n")
            say("frame %d round %d: %s in %d crops (%d s)" %
                (n, rnd, ("%+.0f" % rec["peak"]) if rec["peak"] is not None
                 else "none: %s" % rec["none"], rec["crops"], rec["secs"]))


def register(ref, img):
    """(lines, pixels, z): img[y, x] == ref[y + lines, x + pixels], by
    phase correlation (fm_driver's); z the peak in standard deviations"""
    np = focus_score.np
    h, w = min(ref.shape[0], img.shape[0]), min(ref.shape[1], img.shape[1])
    a, b = ref[:h, :w] - ref[:h, :w].mean(), img[:h, :w] - img[:h, :w].mean()
    win = np.outer(np.hanning(h), np.hanning(w))
    f = np.fft.fft2(a * win) * np.conj(np.fft.fft2(b * win))
    f /= np.abs(f) + 1e-12
    c = np.fft.ifft2(f).real
    i, j = np.unravel_index(c.argmax(), c.shape)
    i = i - h if i > h // 2 else i
    j = j - w if j > w // 2 else j
    return int(i), int(j), float((c.max() - c.mean()) / (c.std() + 1e-12))


def cmd_caltest(box, a, out):
    """calibration reuse on the scanner (spec 2026-11-25 Part B): one
    focus task, crop 1 calibrated at c, then reused crops at c, c + step
    and c again: each crop's time, score (crop 1's calibration) and its
    registration against crop 1"""
    job = (out / "strip.job").read_text()
    f = {fr[0]: fr for fr in frames_of(job)}[a.frame]
    b = a.bin
    dof = dof95(a.ppi, b)
    step = search_step(dof)
    y = textured_band(out, f)
    h = band_mm(a.ppi, b)
    x0 = max(0.811, f[3] + 0.5)
    x1 = min(31.99, f[3] + f[5] - 0.5)
    band = {"x": round(x0 * 1000), "y": round((y - h / 2) * 1000),
            "w": round((x1 - x0) * 1000), "h": round(h * 1000)}
    c = a.centre if a.centre is not None else 0
    plan = [c, c, c + step, c]
    times = []
    name = "cal%d_f%02d_%s" % (a.ppi, a.frame, STAMP)

    def decide(crops):
        times.append(time.time())
        if len(crops) < len(plan):
            return {"sweep": [plan[len(crops)]]}
        return {"offset": c}
    task = {"strip": a.strip, "kind": "share", "name": name,
            "window": dict(band, ppi=a.ppi, bin=b),
            "focus": {"sweep": [plan[0]], "crop": band}, "then": "home"}
    say("frame %d band %.2f h %.2f mm; crops at %s" % (a.frame, y, h, plan))
    t0 = time.time()
    t, crops = run(box, task, out, decide)
    say("state %s" % t["state"])
    ends = [t0] + times
    np = focus_score.np
    first, _, _ = focus_score.load(crops[0][1])
    rows = []
    for k, (o, p) in enumerate(crops):
        meta = focus_score.read_meta(p)
        scores, _ = engine_search(a.ppi, b, c, 0, 0, [(o, p)])
        g, _, _ = focus_score.load(p)
        dy, dx, z = register(first, g)
        rows.append({"crop": k + 1, "offset": o, "secs": round(ends[k + 1] - ends[k], 1),
                     "cal_bytes": Path(str(p) + ".cal").stat().st_size,
                     "lines": int(meta.get("kept") or 0), "score": scores[0],
                     "shift": [dy, dx], "z": round(z, 1),
                     "mean_t": round(float(g.mean()), 4)})
        say("crop %d at %+d: %.1f s, score %.4f, shift %s (z %.1f), mean T %.4f" %
            (k + 1, o, rows[-1]["secs"], scores[0], [dy, dx], z, g.mean()))
    with open(out / ("caltest-%d.jsonl" % a.ppi), "a") as fh:
        fh.write(json.dumps({"frame": a.frame, "band": band, "plan": plan,
                             "rows": rows, "time": time.time()}) + "\n")


def cmd_repeat_report(a, out):
    for log in sorted(out.glob("repeat-*.jsonl")):
        recs = [json.loads(l) for l in open(log)]
        print("==", log.name, len(recs), "searches")
        by = {}
        for r in recs:
            by.setdefault(r["frame"], []).append(r)
        for n, rs in sorted(by.items()):
            peaks = [r["peak"] for r in rs if r["peak"] is not None]
            dof = rs[0]["dof95"]
            spread = max(peaks) - min(peaks) if len(peaks) > 1 else 0
            print("  frame %2d: peaks %s  spread %.0f steps = %.2f DOF95; "
                  "crops %s; none %d" %
                  (n, " ".join("%+.0f" % p for p in peaks), spread,
                   spread / dof, " ".join(str(r["crops"]) for r in rs),
                   sum(1 for r in rs if r["peak"] is None)))


def cmd_report(a, out):
    for log in sorted(out.glob("gate1-*.jsonl")):
        recs = [json.loads(l) for l in open(log)]
        print("==", log.name, len(recs), "spots")
        for reg in ("picture", "rebate", "all"):
            tops = [(r["spot"], r["peaks"][reg]["top"], r["peaks"][reg]["peak"],
                     r["peaks"][reg]["k"] * r["dof95"] ** 2 / 0.2052)
                    for r in recs if r["peaks"].get(reg)]
            if len(tops) < 2:
                continue
            v = [t[1] for t in tops]
            med = sorted(v)[len(v) // 2]
            sd = (sum((x - sum(v) / len(v)) ** 2 for x in v) / len(v)) ** .5
            print("  %-8s n=%d top median %.4f sd %.1f %%  k/model %s" %
                  (reg, len(v), med, sd / med * 100,
                   " ".join("%.2f" % t[3] for t in tops)))
            for t in tops:
                print("    %-12s top %.4f peak %+.0f" % t[:3])
        both = [(r["spot"], r["peaks"]["picture"]["peak"]
                 - r["peaks"]["rebate"]["peak"]) for r in recs
                if r["peaks"].get("picture") and r["peaks"].get("rebate")]
        if both:
            print("  picture - rebate peak:",
                  " ".join("%s %+.0f" % b for b in both))


def main(argv):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--box", default="https://192.168.1.145:8080")
    ap.add_argument("--force", action="store_true")
    ap.add_argument("--out", default=str(ROOT / "notes" / "hw" /
                                         "focus-search"))
    sub = ap.add_subparsers(dest="cmd", required=True)
    p = sub.add_parser("preview")
    p.add_argument("strip")
    g = sub.add_parser("gate1")
    g.add_argument("strip")
    g.add_argument("--ppi", type=int, required=True)
    g.add_argument("--bin", type=int, default=1)
    g.add_argument("--centre", type=int)
    g.add_argument("--step", type=int)
    g.add_argument("--n", type=int, default=6)
    g.add_argument("--spots", type=int, default=6)
    g.add_argument("--repeat", action="store_true")
    r = sub.add_parser("report")
    r.add_argument("strip")
    rp = sub.add_parser("repeat")
    rp.add_argument("strip")
    rp.add_argument("--ppi", type=int, required=True)
    rp.add_argument("--bin", type=int, default=1)
    rp.add_argument("--frames", required=True, help="e.g. 2,6,10")
    rp.add_argument("--rounds", type=int, default=3)
    rp.add_argument("--centre", type=int)
    rp.add_argument("--jitter", type=int, default=0,
                    help="steps added to the prior on odd rounds")
    rr = sub.add_parser("repeat-report")
    rr.add_argument("strip")
    ct = sub.add_parser("caltest")
    ct.add_argument("strip")
    ct.add_argument("--ppi", type=int, required=True)
    ct.add_argument("--bin", type=int, default=1)
    ct.add_argument("--frame", type=int, required=True)
    ct.add_argument("--centre", type=int)
    a = ap.parse_args(argv)
    out = Path(a.out) / a.strip
    out.mkdir(parents=True, exist_ok=True)
    if a.cmd == "report":
        return cmd_report(a, out)
    if a.cmd == "repeat-report":
        return cmd_repeat_report(a, out)
    box = Box(a.box)
    box.claim(a.force)
    if a.cmd == "preview":
        cmd_preview(box, a, out)
    elif a.cmd == "repeat":
        cmd_repeat(box, a, out)
    elif a.cmd == "caltest":
        cmd_caltest(box, a, out)
    else:
        cmd_gate1(box, a, out)


if __name__ == "__main__":
    main(sys.argv[1:])
