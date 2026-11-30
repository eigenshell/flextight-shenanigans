# SPDX-License-Identifier: GPL-2.0-or-later
"""The microcode step's server side (setup spec Part C, plan seam S4) on
ftwebd_fake: GET/POST /setup/microcode, the stored image in the state
folder, its upload to a scanner in its loader (the fake's loader-up
persona) and again at the next start. The image is synthetic, its hash
on ftwebd_fake's test-only list (sancho/server/microcode.c); no
MICROCOD file is ever used here."""
import hashlib
import json
import urllib.error
import urllib.request

from test_ftwebd import Stream, binary, fake, sweep  # noqa: F401 (fixture)

# byte i = ((i * 7 + 3) XOR (i >> 8)) & 0xff, 64 KiB (libft's
# test_microcode.c makes the same)
SYNTHETIC = bytes((((i * 7 + 3) ^ (i >> 8)) & 0xff) for i in range(65536))
# pinned: the hash on ftwebd_fake's test list
SYNTHETIC_SHA256 = \
    "3440e61717dec13601fb882c503bc3b9ecbed60732dfabdac2d4c24c5103bae4"
STORED = {"sha256": SYNTHETIC_SHA256, "version": "synthetic (tests only)",
          "models": "ftio's fake scanner"}


def post(s, data, token=None):
    """POST the bytes to /setup/microcode: (code, JSON)"""
    r = urllib.request.Request(
        "http://127.0.0.1:%d/setup/microcode" % s.port, data=data,
        method="POST",
        headers={"Content-Type": "application/octet-stream"})
    token = s.token if token is None else token
    if token:
        r.add_header("X-Sancho-Token", token)
    try:
        with urllib.request.urlopen(r, timeout=10) as f:
            return f.status, json.loads(f.read())
    except urllib.error.HTTPError as e:
        return e.code, json.loads(e.read())


def state(s):
    code, body = s.req("GET", "/setup/microcode", token="")
    assert code == 200
    return body


def test_loader_gets_the_stored_image(binary, tmp_path):
    """a loader and nothing stored: the page's step; the file checked,
    stored, uploaded; the next start uploads the stored image itself"""
    assert hashlib.sha256(SYNTHETIC).hexdigest() == SYNTHETIC_SHA256
    s = fake(binary, tmp_path, devs="loader-up")
    try:
        assert state(s) == {"scanner": "loader", "stored": None,
                            "state": "idle", "error": None}
        # the controller's: no token 401
        assert post(s, SYNTHETIC, token="")[0] == 401
        s.claim()
        assert post(s, SYNTHETIC[:-1]) == (400, {"error": "size",
                                                 "size": 65535})
        assert post(s, b"") == (400, {"error": "size", "size": 0})
        other = b"\x01" * 65536
        assert post(s, other) == (422, {
            "error": "unknown",
            "sha256": hashlib.sha256(other).hexdigest()})
        assert not (tmp_path / "state" / "MICROCOD.3XX").exists()
        # the page waits on the event stream, never on a clock: each
        # change of the state is an event "changed", data "microcode"
        ev = Stream(s)
        code, body = post(s, SYNTHETIC)
        assert (code, body) == (202, {"stored": STORED, "uploading": True})
        assert (tmp_path / "state" / "MICROCOD.3XX").read_bytes() == SYNTHETIC
        up = None
        while up is None:
            ev.until(lambda e: e[1:] == ("changed", "microcode"))
            b = state(s)
            if b["state"] != "uploading":
                up = b
        ev.close()
        assert up == {"scanner": "microcode", "stored": STORED,
                      "state": "idle", "error": None}
        assert "microcode: the stored image" in s.output()
        assert "microcode running" in s.output()
        # the microcode answers now: a replace only stores, nothing sent
        sent = len(s.cdb())
        assert post(s, SYNTHETIC) == (202, {"stored": STORED,
                                            "uploading": False})
        assert len(s.cdb()) == sent
    finally:
        s.close()
    # the next start (the fake back in its loader): the stored image goes
    # up before the page asks
    s = fake(binary, tmp_path, devs="loader-up")
    try:
        assert "microcode: the stored image" in s.output()
        assert "microcode running" in s.output()
        assert state(s) == {"scanner": "microcode", "stored": STORED,
                            "state": "idle", "error": None}
    finally:
        s.close()


def test_refused_during_a_job(binary, tmp_path):
    """a task waiting at the head of the queue: 409, nothing stored; a
    bad stored file is not used at start"""
    (tmp_path / "state").mkdir()
    (tmp_path / "state" / "MICROCOD.3XX").write_bytes(b"\x02" * 65536)
    s = fake(binary, tmp_path)
    try:
        assert "is not on the known list: not used" in s.output()
        assert state(s) == {"scanner": "microcode", "stored": None,
                            "state": "idle", "error": None}
        s.claim()
        tid = s.add(sweep())
        s.wait(tid, ("waiting",))
        code, body = post(s, SYNTHETIC)
        assert code == 409, body
        assert (tmp_path / "state" / "MICROCOD.3XX").read_bytes() == \
            b"\x02" * 65536
        assert state(s)["stored"] is None
    finally:
        s.close()


def test_no_scanner_says_why(binary, tmp_path):
    """nothing answers: the image is stored, the try fails and says why"""
    s = fake(binary, tmp_path, devs="none")
    try:
        assert state(s)["scanner"] == "none"
        s.claim()
        assert post(s, SYNTHETIC) == (202, {"stored": STORED,
                                            "uploading": True})
        done = s.wait_for(lambda: (lambda b: b["state"] != "uploading" and b)(
            state(s)))
        assert done == {"scanner": "none", "stored": STORED,
                        "state": "failed", "error": "no scanner answered"}
    finally:
        s.close()
