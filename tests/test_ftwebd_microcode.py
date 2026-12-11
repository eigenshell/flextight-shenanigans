# SPDX-License-Identifier: GPL-2.0-or-later
import hashlib
import json
import urllib.error
import urllib.parse
import urllib.request

from test_ftwebd import (SYNTHETIC_MICROCODE_ON_THE_FAKES_LIST,  # noqa: F401
                         EventStream, binary,
                         controller_stream_keeping_the_session_alive, fake,
                         preview, scan_task, server_keeping_data_until_acked,
                         sock_all, sweep)

SYNTHETIC = SYNTHETIC_MICROCODE_ON_THE_FAKES_LIST
NO_IMAGE_TO_UPLOAD = \
    "no microcode to upload: none stored (pick MICROCOD.3XX on the page)"
LOCK_CHECKER_SAYS = "sc_lock:"
SYNTHETIC_SHA256_ON_FTWEBD_SIMULATED_TEST_LIST = \
    "3440e61717dec13601fb882c503bc3b9ecbed60732dfabdac2d4c24c5103bae4"
STORED = {"sha256": SYNTHETIC_SHA256_ON_FTWEBD_SIMULATED_TEST_LIST, "version": "synthetic (tests only)",
          "models": "the simulated scanner"}
UNVERIFIED_PHRASE = \
    "I UNDERSTAND THE RISK, CONTINUE UPLOADING UNVERIFIED SCANNER FIRMWARE"
UNKNOWN_IMAGE = bytes(range(256)) * 256
UPLOAD_CHUNK_PACKET_BYTES = 10 + 4096
UPLOAD_CHUNK_HEADER_BYTES = 10


def post(s, data, token=None):
    r = urllib.request.Request(
        "http://127.0.0.1:%d/setup/microcode" % s.port, data=data,
        method="POST",
        headers={"Content-Type": "application/octet-stream"})
    token = s.token if token is None else token
    if token:
        r.add_header("X-Scanner-Token", token)
    try:
        with urllib.request.urlopen(r, timeout=10) as f:
            return f.status, json.loads(f.read())
    except urllib.error.HTTPError as e:
        return e.code, json.loads(e.read())


def post_unverified(s, data, phrase):
    r = urllib.request.Request(
        "http://127.0.0.1:%d/setup/microcode?unverified=%s"
        % (s.port, urllib.parse.quote(phrase)), data=data, method="POST",
        headers={"Content-Type": "application/octet-stream",
                 "X-Scanner-Token": s.token})
    try:
        with urllib.request.urlopen(r, timeout=10) as f:
            return f.status, json.loads(f.read())
    except urllib.error.HTTPError as e:
        return e.code, json.loads(e.read())


def uploaded_image(s):
    chunks = []
    for line in s.cdb():
        parts = line.split()
        if len(parts) == 5 and parts[3].startswith("3b") and \
                int(parts[2]) == UPLOAD_CHUNK_PACKET_BYTES:
            chunks.append(bytes.fromhex(parts[4])[UPLOAD_CHUNK_HEADER_BYTES:])
    return b"".join(chunks)


def state(s):
    code, body = s.req("GET", "/setup/microcode", token="")
    assert code == 200
    return body


def state_once(s, ok):
    return s.wait_for(lambda: (lambda b: ok(b) and b)(state(s)))


def state_once_upload_ends_asked_on_each_changed_microcode_event(s, ev):
    while True:
        ev.until(lambda e: e[1:] == ("changed", "microcode"))
        b = state(s)
        if b["state"] != "uploading":
            return b


def test_loader_gets_the_checked_image_now_and_the_stored_one_at_next_start(
        binary, tmp_path):
    assert hashlib.sha256(SYNTHETIC).hexdigest() == \
        SYNTHETIC_SHA256_ON_FTWEBD_SIMULATED_TEST_LIST
    s = fake(binary, tmp_path, devs="loader-up")
    try:
        assert state_once(s, lambda b: b["state"] == "failed") == {
            "scanner": "loader", "stored": None, "state": "failed",
            "error": NO_IMAGE_TO_UPLOAD}
        assert "not imported" not in s.output()
        assert post(s, SYNTHETIC, token="")[0] == 401
        s.claim()
        assert post(s, SYNTHETIC[:-1]) == (400, {"error": "size",
                                                 "size": 65535})
        assert post(s, b"") == (400, {"error": "size", "size": 0})
        other = b"\x01" * 65536
        assert post(s, other) == (422, {
            "error": "unknown",
            "sha256": hashlib.sha256(other).hexdigest(),
            "phrase": UNVERIFIED_PHRASE})
        assert state(s)["stored"] is None
        ev = EventStream(s)
        code, body = post(s, SYNTHETIC)
        assert (code, body) == (202, {"stored": STORED, "uploading": True})
        assert state(s)["stored"]["sha256"] == \
            SYNTHETIC_SHA256_ON_FTWEBD_SIMULATED_TEST_LIST
        up = state_once_upload_ends_asked_on_each_changed_microcode_event(s, ev)
        ev.close()
        assert up == {"scanner": "microcode", "stored": STORED,
                      "state": "idle", "error": None}
        assert "microcode stored, synthetic (tests only)" in s.output()
        assert "microcode running" in s.output()
        cdbs_sent_before_the_replace = len(s.cdb())
        assert post(s, SYNTHETIC) == (202, {"stored": STORED,
                                            "uploading": False})
        assert len(s.cdb()) == cdbs_sent_before_the_replace
    finally:
        s.close()
    s = fake(binary, tmp_path, devs="loader-up")
    try:
        assert state_once(s, lambda b: b["scanner"] == "microcode") == {
            "scanner": "microcode", "stored": STORED, "state": "idle",
            "error": None}
        assert "microcode stored: synthetic (tests only)" in s.output()
        assert "microcode running" in s.output()
    finally:
        s.close()


def test_refused_during_a_job_and_a_bad_stored_file_unused_at_start(
        binary, tmp_path):
    (tmp_path / "state").mkdir()
    (tmp_path / "state" / "MICROCOD.3XX").write_bytes(b"\x02" * 65536)
    s = fake(binary, tmp_path)
    try:
        assert ("state/MICROCOD.3XX: not imported: sha256 %s is not on the "
                "known list\n" % hashlib.sha256(b"\x02" * 65536).hexdigest()) \
            in s.output()
        assert state_once(s, lambda b: b["scanner"] == "microcode") == {
            "scanner": "microcode", "stored": None, "state": "idle",
            "error": None}
        s.claim()
        page = controller_stream_keeping_the_session_alive(s)
        tid = s.add(sweep())
        s.wait(tid, ("waiting",))
        code, body = post(s, SYNTHETIC)
        assert code == 409, body
        page.close()
        assert (tmp_path / "state" / "MICROCOD.3XX").read_bytes() == \
            b"\x02" * 65536
        assert state(s)["stored"] is None
    finally:
        s.close()


def test_no_scanner_stores_the_image_and_says_why_the_try_failed(
        binary, tmp_path):
    s = fake(binary, tmp_path, devs="none")
    try:
        s.wait_for(lambda: "no scanner yet" in s.output())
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


def test_old_stored_file_is_imported_once(binary, tmp_path):
    old = tmp_path / "state" / "MICROCOD.3XX"
    old.parent.mkdir()
    old.write_bytes(SYNTHETIC)
    s = fake(binary, tmp_path, devs="loader-up")
    try:
        assert "no microcode stored" in s.output()
        assert "microcode: imported state/MICROCOD.3XX\n" in s.output()
        assert state_once(s, lambda b: b["scanner"] == "microcode") == {
            "scanner": "microcode", "stored": STORED, "state": "idle",
            "error": None}
        assert "microcode running" in s.output()
    finally:
        s.close()
    given = tmp_path / "given.3XX"
    given.write_bytes(SYNTHETIC)
    s = fake(binary, tmp_path, args=["--microcode", given])
    try:
        assert "microcode stored: synthetic (tests only)" in s.output()
        assert "microcode: imported" not in s.output()
        assert state(s)["stored"] == STORED
        assert old.read_bytes() == SYNTHETIC
    finally:
        s.close()


def test_an_unreadable_old_file_is_named_and_startup_goes_on(
        binary, tmp_path):
    (tmp_path / "state" / "MICROCOD.3XX").mkdir(parents=True)
    s = fake(binary, tmp_path)
    try:
        assert "state/MICROCOD.3XX: not imported: a read error\n" in \
            s.output()
        assert state(s)["stored"] is None
    finally:
        s.close()


def test_post_during_a_scan_is_409_without_a_lock_failure(binary, tmp_path):
    s = server_keeping_data_until_acked(
        binary, tmp_path, env={"FTWEBD_SIMULATED_SHORT_SCAN": "2:10"})
    try:
        busy = (409, {"error": "busy: a task is queued or running"})
        pv = s.add(preview(then="wait"))
        assert post(s, SYNTHETIC) == busy
        sh = s.add(scan_task())
        assert post(s, SYNTHETIC) == busy
        sock_all(s, pv)
        assert s.wait(pv)["state"] == "done"
        sock_all(s, sh)
        assert s.wait(sh)["state"] == "failed"
        assert s.p.poll() is None
        assert LOCK_CHECKER_SAYS not in s.output()
        assert state(s)["stored"] is None
    finally:
        s.close()


def test_an_unverified_microcode_needs_the_phrase_and_goes_up_unchanged(
        binary, tmp_path):
    sha256 = hashlib.sha256(UNKNOWN_IMAGE).hexdigest()
    stored = {"sha256": sha256, "version": "unverified", "models": "",
              "verified": False}
    s = fake(binary, tmp_path, devs="loader-up")
    try:
        state_once(s, lambda b: b["state"] == "failed")
        s.claim()
        for wrong in ("", UNVERIFIED_PHRASE.lower(), UNVERIFIED_PHRASE + " "):
            assert post_unverified(s, UNKNOWN_IMAGE, wrong) == (422, {
                "error": "unknown", "sha256": sha256,
                "phrase": UNVERIFIED_PHRASE})
        assert state(s)["stored"] is None
        ev = EventStream(s)
        assert post_unverified(s, UNKNOWN_IMAGE, UNVERIFIED_PHRASE) == (
            202, {"stored": stored, "uploading": True})
        up = state_once_upload_ends_asked_on_each_changed_microcode_event(s, ev)
        ev.close()
        assert up == {"scanner": "microcode", "stored": stored,
                      "state": "idle", "error": None}
        assert "uploading unverified microcode, sha256 %s" % sha256 \
            in s.output()
        assert uploaded_image(s) == UNKNOWN_IMAGE
    finally:
        s.close()
    s = fake(binary, tmp_path, devs="loader-up")
    try:
        assert state_once(s, lambda b: b["scanner"] == "microcode") == {
            "scanner": "microcode", "stored": stored, "state": "idle",
            "error": None}
        assert "microcode stored: unverified (sha256 %s)" % sha256 \
            in s.output()
    finally:
        s.close()
