# SPDX-License-Identifier: GPL-2.0-or-later
"""Archive mode end to end on ftwebd_fake: an archive task's DNG holds
what ftdev's develop gives for the same window's raw + .cal + .faul
(the share's data stream saved as ft's files),
turned (the archive DNG keeps scan order, Orientation 5), within 1 DN;
its tags; a local archive is only <archive>/<dir>/<NN>.dng. The probe
(POST /api/target/test) against the fake WebDAV server: the resume
dialect, auth, plain http only to a LAN address, https and its CA."""
import shutil
import struct
import subprocess
import sys
import threading
import time
from pathlib import Path

import numpy as np
import pytest

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tests"))
from test_ftdev import read_dng  # noqa: E402
from test_ftwebd import (WINDOW, Server, archive,  # noqa: E402,F401
                         binary, fake, scan_files, scans, share, sock_all,
                         strip)
sys.path.insert(0, str(ROOT / "tests" / "fixtures"))
from webdav_fake import Dav  # noqa: E402

FTDEV = ROOT / "ftdev"


@pytest.fixture(scope="module")
def ftdev():
    r = subprocess.run(["make", "-C", str(FTDEV)], capture_output=True,
                       text=True)
    assert r.returncode == 0, r.stdout + r.stderr
    return FTDEV / "ftdev"


def fake_image(tmp_path):
    """image lines for the fake: varied counts between its dark (300) and
    white (5000)"""
    p = tmp_path / "image.bin"
    v = (300 + (np.arange(120001) * 37) % 4600).astype("<u2")
    p.write_bytes(v.tobytes())
    return p


def tag_text(tags, tag):
    return tags[tag][2].rstrip(b"\0").decode()


def test_local_archive_dng_equals_ftdev(binary, ftdev, tmp_path):
    arc = tmp_path / "arc"
    s = Server(binary, tmp_path, args=("--archive", arc), alive_ms=30000,
               env={"FTIO_FAKE_IMAGE": str(fake_image(tmp_path))})
    try:
        strip(s)
        (s.cwd / "strips" / "a" / "strip.scan").write_text(
            "type = archive\nppi = 1000\nholder = 24x217\n"
            "emulsion = generic-bw\ncreated = 2026-11-15T10:00:00\n"
            "film = bw\nholder_id = h-1\n")
        s.claim()
        # the same window twice: as a share (its data stream, saved as
        # ft's files) and as an archive
        ref = s.add(share(name="ref", then="wait"))
        files = scan_files(scans(sock_all(s, ref))[0])
        assert s.wait(ref)["state"] == "done"
        t = s.wait(s.add(archive(note="frame=1 tilt=0.140")))
        assert t["state"] == "done", (t, s.output())
    finally:
        s.close()
    dng = arc / "a" / "01.dng"
    # spec gap 10: the DNG alone, no sidecars
    assert sorted(p.name for p in (arc / "a").iterdir()) == ["01.dng"]
    tags, got = read_dng(dng)
    assert struct.unpack("<H", tags[274][2])[0] == 5
    assert tag_text(tags, 270) == ("holder=h-1 holder_type=24x217 film=bw "
                                   "ppi=1000 bin=0 strip=a "
                                   "emulsion=generic-bw frame=1 tilt=0.140")
    assert tag_text(tags, 271) == "Imacon"
    assert 306 in tags and 282 in tags
    raw = tmp_path / "ref.raw"
    for suffix, b in files.items():
        (tmp_path / ("ref" + suffix)).write_bytes(b)
    r = subprocess.run([str(ftdev), str(raw), "-f", "dng", "-o",
                        str(tmp_path / "dev")], capture_output=True,
                       text=True)
    assert r.returncode == 0, r.stderr
    _, want = read_dng(tmp_path / "dev.dng")
    # ftdev's is turned (row = CCD pixel): ours transposed back
    assert got.transpose(1, 0, 2).shape == want.shape
    diff = np.abs(got.transpose(1, 0, 2).astype(int) - want.astype(int))
    assert diff.max() <= 1


def test_local_archive_saves_beside_an_existing_dng(binary, tmp_path):
    """an existing 01.dng is never overwritten: the DNG goes to 01_2.dng,
    the task says so (snapshot and ledger)"""
    arc = tmp_path / "arc"
    (arc / "a").mkdir(parents=True)
    (arc / "a" / "01.dng").write_bytes(b"keep")
    s = fake(binary, tmp_path, args=("--archive", arc),
               env={"FTIO_FAKE_IMAGE": str(fake_image(tmp_path))})
    try:
        strip(s)
        s.claim()
        t = s.wait(s.add(archive()))
        assert (t["state"], t["reason"]) == ("done", "saved as a/01_2.dng"), t
        ledger = s.req("GET", "/api/ledger", raw=True, token="")[1].decode()
        assert 'result=done reason="saved as a/01_2.dng"' in ledger
    finally:
        s.close()
    assert (arc / "a" / "01.dng").read_bytes() == b"keep"
    assert sorted(p.name for p in (arc / "a").iterdir()) == \
        ["01.dng", "01_2.dng"]
    assert read_dng(arc / "a" / "01_2.dng")[1].size > 0



def set_target(s, url, user="u", password="p"):
    """PUT the target, then probe it: (code, JSON)"""
    body = "url=%s\nuser=%s\npassword=%s\n" % (url, user, password)
    code, b = s.req("PUT", "/api/target", body, raw=True)
    assert code == 200, b
    return s.req("POST", "/api/target/test")


@pytest.mark.parametrize("dialect", ["content-range", "none"])
def test_probe_finds_the_dialect(binary, tmp_path, dialect):
    dav = Dav(dialect, auth=("u", "p"))
    s = fake(binary, tmp_path)
    try:
        s.claim()
        assert set_target(s, dav.url) == (200, {"ok": True,
                                                "resume": dialect})
        assert "resume=%s\n" % dialect in \
            (tmp_path / "connections.txt").read_text()
        assert b"conn=default\nname=default\n" in \
            s.req("GET", "/api/connections", raw=True)[1]
        assert "/dav/.sancho-probe" not in dav.files
    finally:
        s.close()
        dav.close()


def test_dropped_dialect_loads_untested(binary, tmp_path):
    """resume=x-update-range (a dialect no longer spoken) loads as
    untested: the Test finds the target's dialect again"""
    (tmp_path / "target.txt").write_text(
        "url=http://127.0.0.1:1/dav\nuser=u\npassword=p\n"
        "resume=x-update-range\n")
    (tmp_path / "target.txt").chmod(0o600)
    s = fake(binary, tmp_path)
    try:
        s.claim()
        code, b = s.req("GET", "/api/target", raw=True)
        assert code == 200 and b"resume=untested" in b, b
    finally:
        s.close()


def test_probe_reports_401(binary, tmp_path):
    dav = Dav("content-range", auth=("u", "p"))
    s = fake(binary, tmp_path)
    try:
        s.claim()
        assert set_target(s, dav.url, password="wrong") == \
            (200, {"ok": False, "error": "target: 401 unauthorized"})
    finally:
        s.close()
        dav.close()


def test_probe_without_a_target(binary, tmp_path):
    s = fake(binary, tmp_path)
    try:
        s.claim()
        assert s.req("POST", "/api/target/test") == \
            (422, {"error": "no target saved"})
    finally:
        s.close()


def test_probe_refuses_plain_http_to_a_public_address(binary, tmp_path):
    s = fake(binary, tmp_path)
    try:
        s.claim()
        # refused before any connect: no packet leaves
        assert set_target(s, "http://8.8.8.8/dav") == \
            (200, {"ok": False,
                   "error": "target: plain http for a LAN address only"})
    finally:
        s.close()


def make_cert(tmp_path, san, name="cert"):
    """a self-signed cert/key pair for san ("IP:127.0.0.1", ...)"""
    if shutil.which("openssl") is None:
        pytest.skip("no openssl to make a certificate")
    cert, key = tmp_path / (name + ".pem"), tmp_path / (name + ".key")
    subprocess.run(["openssl", "req", "-x509", "-newkey", "rsa:2048",
                    "-nodes", "-days", "1", "-subj", "/CN=sancho-test",
                    "-addext", "subjectAltName=" + san,
                    "-keyout", str(key), "-out", str(cert)],
                   check=True, capture_output=True)
    return cert, key


def probe_https(binary, cwd, cert, key, ca=None):
    cwd.mkdir(exist_ok=True)
    dav = Dav("content-range", cert=(str(cert), str(key)))
    s = fake(binary, cwd, args=("--ca-file", ca) if ca else ())
    try:
        s.claim()
        return set_target(s, dav.url)
    finally:
        s.close()
        dav.close()


def test_probe_over_https(binary, tmp_path):
    cert, key = make_cert(tmp_path, "IP:127.0.0.1")
    assert probe_https(binary, tmp_path / "a", cert, key, ca=cert) == \
        (200, {"ok": True, "resume": "content-range"})


def test_probe_over_https_refuses_an_unknown_ca_or_host(binary, tmp_path):
    cert, key = make_cert(tmp_path, "IP:127.0.0.1")
    # without the CA (the system bundle does not hold it)
    code, b = probe_https(binary, tmp_path / "a", cert, key)
    assert code == 200 and b["ok"] is False
    assert b["error"].startswith("target: TLS: "), b
    # the CA given, but the cert names another host
    other, other_key = make_cert(tmp_path, "DNS:nas.invalid", "other")
    code, b = probe_https(binary, tmp_path / "b", other, other_key,
                          ca=other)
    assert code == 200 and b["ok"] is False
    assert b["error"].startswith("target: TLS: "), b


def test_fake_keep_lines_caps_the_dng(binary, tmp_path):
    """the fake's cap: 30 image lines at bin 12 (k = 1) give 28 rows
    (525 ppi: the optics' 6300 at bin 12)"""
    arc = tmp_path / "arc"
    s = fake(binary, tmp_path, args=("--archive", arc),
               env={"FTIO_FAKE_IMAGE": str(fake_image(tmp_path)),
                    "FTWEBD_FAKE_KEEP_LINES": "30"})
    try:
        strip(s)
        s.claim()
        big = dict(WINDOW, h=20000, ppi=525, bin=12)
        t = s.wait(s.add(archive(window=big)))
        assert t["state"] == "done", (t, s.output())
    finally:
        s.close()
    _, px = read_dng(arc / "a" / "01.dng")
    assert px.shape[0] == 28


# ---- Task 17: archive tasks to the target (WebDAV) ----

# mid-file: WINDOW's DNG is about 17 KB (a ~0.6 KB header, 35 rows)
DROP_AT = 10000


def read_dng_bytes(b, tmp_path):
    """read_dng on bytes (it reads a path)"""
    p = tmp_path / "bytes.dng"
    p.write_bytes(bytes(b))
    return read_dng(p)


def read_dng_pixels(b, tmp_path):
    return read_dng_bytes(b, tmp_path)[1].tobytes()


def archive_server(binary, tmp_path, dav, give_up_ms=60000, delay=None):
    env = {"FTIO_FAKE_IMAGE": str(fake_image(tmp_path))}
    if delay:
        env["FTWEBD_FAKE_ROW_DELAY_MS"] = str(delay)
    # a long controller life: the retries' waits outlive ALIVE_MS
    s = fake(binary, tmp_path, env=env, alive_ms=30000,
               args=("--archive", tmp_path / "arc",
                     "--target-give-up-ms", give_up_ms))
    strip(s)
    s.claim()
    assert set_target(s, dav.url)[1]["ok"] is True
    return s


@pytest.mark.parametrize("dialect", ["content-range", "none"])
def test_target_dng_equals_the_local_one(binary, tmp_path, dialect):
    dav = Dav(dialect, auth=("u", "p"))
    s = archive_server(binary, tmp_path, dav)
    try:
        local = s.wait(s.add(archive(name="01", then="wait")))
        remote = s.wait(s.add(archive(name="02", conn="default")))
        assert (local["state"], remote["state"]) == ("done", "done"), remote
    finally:
        s.close()
        dav.close()
    want = (tmp_path / "arc" / "a" / "01.dng").read_bytes()
    got = bytes(dav.files["/dav/a/02.dng"])
    # the same window and pixels: only DateTime may differ
    assert len(got) == len(want)
    assert read_dng_pixels(got, tmp_path) == read_dng_pixels(want, tmp_path)
    # the target's DNG is not also written locally
    assert not (tmp_path / "arc" / "a" / "02.dng").exists()


def test_target_drop_resumes(binary, tmp_path):
    """a drop mid-file: the upload reconnects and resumes at the last
    acknowledged row; the file's pixels are the local DNG's"""
    dav = Dav("content-range")
    dav.drop_at = DROP_AT
    s = archive_server(binary, tmp_path, dav)
    try:
        local = s.wait(s.add(archive(name="01", then="wait")))
        remote = s.wait(s.add(archive(name="02", conn="default")))
        assert (local["state"], remote["state"]) == ("done", "done"), remote
    finally:
        s.close()
        dav.close()
    want = (tmp_path / "arc" / "a" / "01.dng").read_bytes()
    assert read_dng_pixels(dav.files["/dav/a/02.dng"], tmp_path) == \
        read_dng_pixels(want, tmp_path)
    # the header PUT, then one partial PUT per row, and one row twice
    puts = [r for r in dav.requests if r == ("PUT", "/dav/a/02.dng")]
    _, px = read_dng(tmp_path / "arc" / "a" / "01.dng")
    assert len(puts) == 1 + px.shape[0] + 1


def test_target_drop_without_resume_fails(binary, tmp_path):
    dav = Dav("none")
    dav.drop_at = DROP_AT
    s = archive_server(binary, tmp_path, dav)
    try:
        t = s.wait(s.add(archive(name="01", conn="default")))
    finally:
        s.close()
        dav.close()
    assert t["state"] == "failed"
    assert "no resume (server lacks partial PUT)" in t["reason"]
    assert "/dav/a/01.dng" not in dav.files
    assert not list((tmp_path / "arc").rglob("*.dng"))   # no fallback


def test_target_stall_gives_up(binary, tmp_path):
    """a stall, then the server gone: the upload gives up once its
    budget (--target-give-up-ms) is spent"""
    dav = Dav("content-range")
    dav.drop_at, dav.stall_s = DROP_AT, 6

    def gone_after_the_stall():
        while dav.drop_at:
            time.sleep(0.01)
        # the handler is stalled: no listener for the reconnects
        dav.close()

    threading.Thread(target=gone_after_the_stall, daemon=True).start()
    s = archive_server(binary, tmp_path, dav, give_up_ms=2000)
    try:
        t = s.wait(s.add(archive(name="01", conn="default")), secs=60)
    finally:
        s.close()
        dav.close()
    assert t["state"] == "failed"
    assert t["reason"].startswith("target: gave up after 2 s at "), t


@pytest.mark.parametrize("status, word", [(507, "insufficient storage"),
                                          (403, "forbidden")])
def test_target_fatal_stops_the_rest(binary, tmp_path, status, word):
    dav = Dav("content-range")
    s = archive_server(binary, tmp_path, dav)
    try:
        dav.force_status = status
        ids = [s.add(archive(name="%02d" % n, conn="default", then="wait"))
               for n in (1, 2, 3)]
        first = s.wait(ids[0])
        assert first["reason"] == "target: %d %s" % (status, word)
        for tid in ids[1:]:
            t = s.wait(tid)
            assert (t["state"], t["reason"]) == ("stopped", first["reason"])
    finally:
        s.close()
        dav.close()


@pytest.mark.parametrize("dialect", ["content-range", "none"])
def test_target_saves_beside_an_existing_dng(binary, tmp_path, dialect):
    dav = Dav(dialect)
    dav.files["/dav/a/01.dng"] = bytearray(b"keep")
    dav.files["/dav/a/01_2.dng"] = bytearray(b"keep too")
    dav.folders.add("/dav/a")
    s = archive_server(binary, tmp_path, dav)
    try:
        t = s.wait(s.add(archive(name="01", conn="default")))
    finally:
        s.close()
        dav.close()
    assert (t["state"], t["reason"]) == ("done", "saved as a/01_3.dng"), t
    assert dav.files["/dav/a/01.dng"] == b"keep"
    assert dav.files["/dav/a/01_2.dng"] == b"keep too"
    assert read_dng_bytes(dav.files["/dav/a/01_3.dng"], tmp_path)[1].size


def test_target_needs_a_tested_target(binary, tmp_path):
    s = fake(binary, tmp_path)
    try:
        strip(s)
        s.claim()
        assert s.req("POST", "/api/tasks", archive(conn="default")) == \
            (422, {"error": "conn: default: no such connection"})
        s.req("PUT", "/api/target", "url=http://127.0.0.1:1/dav\nuser=u\n",
              raw=True)
        assert s.req("POST", "/api/tasks", archive(conn="default")) == \
            (422, {"error": "conn: default not tested (settings: Test)"})
    finally:
        s.close()


# ---- final review: Connection: close, early answers, the probe file ----

@pytest.mark.parametrize("dialect", ["content-range", "none"])
def test_target_connection_close(binary, tmp_path, dialect):
    """every answer closes the connection: each request reconnects (the
    one PUT of resume=none too)"""
    dav = Dav(dialect)
    s = archive_server(binary, tmp_path, dav)
    try:
        dav.close_each = True
        local = s.wait(s.add(archive(name="01", then="wait")))
        remote = s.wait(s.add(archive(name="02", conn="default")))
        assert (local["state"], remote["state"]) == ("done", "done"), remote
    finally:
        s.close()
        dav.close()
    want = (tmp_path / "arc" / "a" / "01.dng").read_bytes()
    assert read_dng_pixels(dav.files["/dav/a/02.dng"], tmp_path) == \
        read_dng_pixels(want, tmp_path)


def test_target_early_507_without_resume_is_fatal(binary, tmp_path):
    """507 before the body is read (resume=none): the job stops on it, it
    is not a lost connection"""
    dav = Dav("none")
    s = archive_server(binary, tmp_path, dav)
    try:
        dav.early_status = 507
        ids = [s.add(archive(name="%02d" % n, conn="default", then="wait"))
               for n in (1, 2)]
        first = s.wait(ids[0])
        assert (first["state"], first["reason"]) == \
            ("failed", "target: 507 insufficient storage"), first
        t = s.wait(ids[1])
        assert (t["state"], t["reason"]) == ("stopped", first["reason"])
    finally:
        s.close()
        dav.close()
    assert "/dav/a/01.dng" not in dav.files


def test_probe_leaves_an_existing_probe_file(binary, tmp_path):
    dav = Dav("content-range")
    dav.files["/dav/.sancho-probe"] = bytearray(b"mine")
    s = fake(binary, tmp_path)
    try:
        s.claim()
        assert set_target(s, dav.url) == \
            (200, {"ok": False,
                   "error": "target: .sancho-probe exists (remove it)"})
    finally:
        s.close()
        dav.close()
    assert dav.files["/dav/.sancho-probe"] == b"mine"
    assert not any(m == "PUT" for m, _ in dav.requests)
