# SPDX-License-Identifier: GPL-2.0-or-later
import hashlib
import http.server
import json
import os
import queue
import re
import shutil
import signal
import socket
import ssl
import struct
import subprocess
import sys
import threading
import time
from pathlib import Path

import pytest

from tests.conftest import run_make
from tests.test_ftweb import (NODE, OLD_DUST_JS_GPU_BUFFERS_SHA256,
                              OLD_DUST_JS_GPU_TRACE_SHA256, dng_pixels, needs_wasm, wasm,
                              worker_ops)
from tests.test_ftwebd import (PHOTO_FRAME_COLOURS,
                               SYNTHETIC_MICROCODE_ON_THE_FAKES_LIST, Server,
                               controller_stream_keeping_the_session_alive,
                               fake, has_the_first_open_sent_its_inquiry,
                               ledger_as_viewer, photo_frames_file, preview,
                               sweep)

ROOT = Path(__file__).resolve().parent.parent
SANCHO_POSIX = ROOT / "sancho" / "posix"
CLI = ROOT / "quixote" / "cli"
ENGINE = ROOT / "quixote" / "engine"
pytestmark = pytest.mark.skipif(
    shutil.which("make") is None or shutil.which("cc") is None or
    sys.platform == "win32", reason="needs make, a C compiler and POSIX")

ALIVE_MS_LONGER_THAN_A_PREVIEW = 5000
EXIT_FAILED, EXIT_BAD_COMMAND_LINE, EXIT_SESSION_REFUSED, EXIT_UNREACHABLE = \
    1, 2, 3, 4
FIRST_RECORD = "preview1.json"


@pytest.fixture(scope="module")
def tools():
    for directory, target in ((SANCHO_POSIX, "ftwebd_simulated"),
                              (CLI, "qx")):
        r = run_make("-C", directory, target)
        assert r.returncode == 0, r.stdout + r.stderr
    return SANCHO_POSIX / "ftwebd_simulated", CLI / "qx"


@pytest.fixture(scope="module")
def ftdev():
    r = run_make("-s", "-C", ENGINE, "ftdev")
    assert r.returncode == 0, r.stdout + r.stderr
    return ENGINE / "ftdev"


@pytest.fixture
def srv(tools, tmp_path):
    s = fake(tools[0], tmp_path, alive_ms=ALIVE_MS_LONGER_THAN_A_PREVIEW)
    s.wait_for(lambda: has_the_first_open_sent_its_inquiry(s))
    yield s
    s.close()


def environment(config):
    env = dict(os.environ, XDG_CONFIG_HOME=str(config))
    env.pop("SANCHO_URL", None)
    return env


def address_options(s):
    url = "%s://127.0.0.1:%d" % (s.scheme, s.port)
    return ["--sancho", url] + (["--no-tls"] if s.scheme == "http" else [])


def qx(tools, s, *args, config, env=None):
    return subprocess.run([str(tools[1]), *address_options(s), *args],
                          capture_output=True, text=True, timeout=30,
                          env=dict(environment(config), **(env or {})))


def json_lines(text):
    return [json.loads(line) for line in text.splitlines()]


def certificate_sha256(s):
    pem = ssl.get_server_certificate(("127.0.0.1", s.port))
    return hashlib.sha256(ssl.PEM_cert_to_DER_cert(pem)).hexdigest()


def a_port_nothing_listens_on():
    with socket.socket() as probe:
        probe.bind(("127.0.0.1", 0))
        return probe.getsockname()[1]


def test_status_plain_json_and_from_the_environment(tools, srv, tmp_path):
    version = srv.req("GET", "/api/status")[1]["version"]
    r = qx(tools, srv, "status", config=tmp_path)
    assert (r.returncode, r.stdout) == (0, "version %s\n" % version), r.stderr
    r = qx(tools, srv, "--json", "status", config=tmp_path)
    assert json_lines(r.stdout) == [{"event": "status", "version": version}]
    env = dict(environment(tmp_path),
               SANCHO_URL="http://127.0.0.1:%d" % srv.port)
    r = subprocess.run([str(tools[1]), "--no-tls", "status"], env=env,
                       capture_output=True, text=True, timeout=30)
    assert r.returncode == 0 and version in r.stdout, r.stderr


@pytest.mark.parametrize("args", [
    [],
    ["status"],
    ["--sancho", "http://127.0.0.1:1", "status"],
    ["--sancho", "https://127.0.0.1:1", "--no-tls", "status"],
    ["--sancho", "ftp://127.0.0.1:1", "status"],
    ["--sancho", "https://127.0.0.1:1", "--fingerprint", "00", "status"],
    ["--sancho", "https://127.0.0.1:1", "--take-over", "watch"],
    ["--sancho", "https://127.0.0.1:1", "stop", "three"],
    ["--sancho", "https://127.0.0.1:1", "stop", "3", "--queued"],
    ["--sancho", "https://127.0.0.1:1", "frobnicate"],
    ["--sancho", "https://127.0.0.1:1", "scan", "--preview-only",
     "--frames", "1", "--emulsion", "generic-neg", "--ppi", "1730",
     "--library", "x"],
    ["--sancho", "https://127.0.0.1:1", "scan", "--fastest", "--most-dmax",
     "--emulsion", "generic-neg", "--ppi", "1730", "--library", "x"],
    ["--library", "x", "develop"],
    ["--sancho", "https://127.0.0.1:1", "scan", "--preview-only",
     "--emulsion", "generic-neg", "--ppi", "-3", "--library", "x"],
    ["--sancho", "https://127.0.0.1:1", "--holder", "auto", "status"],
    ["library", "make", "x"],
    ["--library", "x", "render"],
    ["--library", "x", "look", "s"],
    ["--library", "x", "print", "s", "--clicks", "1,0,0,0"],
    ["--library", "x", "print", "s", "--frame", "1", "--clicks", "1,0,0"],
    ["--library", "x", "ls", "--paper", "own"],
    ["--library", "x", "look", "s", "--frame", "1", "--name", "n"],
    ["--library", "x", "look", "s", "--frame", "1", "--nr", "maybe"],
    ["--library", "x", "print", "s", "--reset"],
    ["--library", "x", "render", "s", "--frame", "0"],
    ["--sancho", "https://127.0.0.1:1", "faulty"],
    ["--sancho", "https://127.0.0.1:1", "faulty", "put"],
    ["--sancho", "https://127.0.0.1:1", "faulty", "get", "f"],
    ["--sancho", "https://127.0.0.1:1", "--faulty", "f", "status"],
    ["--sancho", "https://127.0.0.1:1", "--probe-focus", "status"],
    ["--sancho", "https://127.0.0.1:1", "scan", "--window", "1,2,3",
     "--ppi", "1000", "--holder", "24x217"],
    ["--sancho", "https://127.0.0.1:1", "scan", "--window", "1,2,3,4",
     "--ppi", "1000"],
    ["--sancho", "https://127.0.0.1:1", "scan", "--window", "1,2,3,4",
     "--ppi", "1000", "--holder", "auto"],
    ["log"],
    ["log", "f", "--take-over"],
    ["log", "f", "--library", "d"],
    ["log", "f", "--frame", "1"],
], ids=["none", "no-address", "plain-unasked", "no-tls-on-https", "ftp",
        "short-fingerprint", "take-over-a-viewer", "bad-id", "id-and-queued",
        "unknown", "frames-of-a-preview", "fastest-and-most-dmax",
        "develop-no-spool", "negative-ppi", "holder-for-status",
        "library-make", "render-no-scan", "look-no-frame",
        "clicks-no-frame", "three-clicks", "paper-for-ls", "name-for-look",
        "nr-maybe", "reset-for-print",
        "frame-zero", "faulty-alone", "faulty-put-no-file", "faulty-get-a-file",
        "faulty-for-status", "probe-for-status", "window-of-three-numbers",
        "window-without-a-holder", "window-on-autodetect", "log-alone",
        "log-take-over", "log-library", "log-frame"])
def test_command_line_mistakes(tools, tmp_path, args):
    r = subprocess.run([str(tools[1]), *args], capture_output=True, text=True,
                       timeout=30, env=environment(tmp_path))
    assert r.returncode == EXIT_BAD_COMMAND_LINE, r.stderr
    assert "usage: qx" in r.stderr


UNTESTED_ON_A_SCANNER = [
    ("probe-focus", "--probe-focus", ["scan", "--emulsion", "generic-neg",
                                      "--ppi", "1000", "--library", "x",
                                      "--probe-focus"]),
    ("window", "--window", ["scan", "--window", "1,2,3,4", "--ppi", "1000",
                            "--holder", "24x217"]),
    ("microcode-send", "microcode send", ["microcode", "send", "f"]),
    ("setup-wifi", "setup wifi", ["setup", "wifi"]),
]


def test_untested_features_are_refused_until_each_is_named(tools, tmp_path):
    nothing = "http://127.0.0.1:%d" % a_port_nothing_listens_on()

    def run(args, untested):
        return subprocess.run(
            [str(tools[1]), "--sancho", nothing, *args] +
            (["--no-tls"] if args[0] != "setup" else []),
            capture_output=True, text=True, timeout=30,
            env=dict(environment(tmp_path), QX_UNTESTED=untested))
    for name, shown, args in UNTESTED_ON_A_SCANNER:
        r = run(args, "window" if name != "window" else "probe-focus")
        assert (r.returncode, r.stderr) == (
            EXIT_BAD_COMMAND_LINE,
            "qx: %s is not yet tested on a scanner: see #258\n" % shown)
        r = run(args, "window,%s" % name)
        assert r.returncode != EXIT_BAD_COMMAND_LINE, r.stderr
        assert r.stderr.startswith(
            "qx: running %s, not yet tested on a scanner (QX_UNTESTED=%s): "
            "see #258\n" % (shown, name)), r.stderr


def test_nothing_listening_is_unreachable(tools, tmp_path):
    r = subprocess.run([str(tools[1]), "--sancho",
                        "http://127.0.0.1:%d" % a_port_nothing_listens_on(),
                        "--no-tls", "status"],
                       capture_output=True, text=True, timeout=30,
                       env=environment(tmp_path))
    assert r.returncode == EXIT_UNREACHABLE, r.stderr


def lines_as_they_come(stream):
    lines = queue.Queue()

    def read():
        for line in stream:
            lines.put(line)
    threading.Thread(target=read, daemon=True).start()
    return lines


def events_until(lines, ok, secs=20):
    seen = []
    t_end = time.time() + secs
    while time.time() < t_end:
        try:
            event = json.loads(lines.get(timeout=max(0.01, t_end - time.time())))
        except queue.Empty:
            break
        seen.append(event)
        if ok(event):
            return seen
    raise AssertionError("not seen in %r" % seen)


def test_watch_shows_the_queue_session_and_lines_until_interrupted(
        tools, srv, tmp_path):
    watch = subprocess.Popen(
        [str(tools[1]), *address_options(srv), "--json", "watch"],
        stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
        env=environment(tmp_path))
    try:
        lines = lines_as_they_come(watch.stdout)
        first = events_until(lines, lambda e: e["event"] == "session")
        assert {e["event"] for e in first} <= {"queue", "session"}
        assert first[-1]["data"]["has_controller"] is False
        srv.claim()
        tid = srv.add(preview())
        seen = events_until(lines, lambda e: e["event"] == "queue" and any(
            t["id"] == tid and t["state"] == "done" for t in e["data"]["tasks"]))
        ids = [e["id"] for e in seen]
        assert ids == sorted(ids)
        assert any(e["event"] == "line" and e["data"]["id"] == tid and
                   e["data"]["text"].startswith("progress lines ")
                   for e in seen)
        watch.send_signal(signal.SIGINT)
        assert watch.wait(timeout=10) == 0
    finally:
        if watch.poll() is None:
            watch.kill()
        watch.wait()
        watch.stdout.close()
        watch.stderr.close()


def test_stop_is_refused_while_a_page_controls_then_takes_over(
        tools, srv, tmp_path):
    srv.claim()
    page = controller_stream_keeping_the_session_alive(srv)
    try:
        tid = srv.add(sweep())
        srv.wait(tid, ("waiting",))
        r = qx(tools, srv, "stop", config=tmp_path)
        assert r.returncode == EXIT_SESSION_REFUSED, r.stderr
        assert "--take-over" in r.stderr
        assert srv.task(tid)["state"] == "waiting"
        r = qx(tools, srv, "--json", "--take-over", "stop", config=tmp_path)
        assert r.returncode == 0, r.stderr
        [stopped] = json_lines(r.stdout)
        assert stopped["event"] == "stop" and stopped["id"] == tid
        assert stopped["was"] in ("stopping", "dropped")
        assert "control released" in r.stderr
    finally:
        page.close()
    [ended] = srv.wait_for(lambda: [
        t for t in srv.req("GET", "/api/ledger")[1] if t["id"] == tid])
    assert (ended["result"], ended["reason"]) == ("stopped", "job ended")
    assert srv.req("POST", "/api/session", token="")[0] == 200


def test_stop_without_a_page(tools, srv, tmp_path):
    r = qx(tools, srv, "stop", config=tmp_path)
    assert r.returncode == 0 and "no task running" in r.stderr, r.stderr
    r = qx(tools, srv, "stop", "99", config=tmp_path)
    assert r.returncode == EXIT_FAILED and "no task 99" in r.stderr
    r = qx(tools, srv, "--json", "stop", "--queued", config=tmp_path)
    assert r.returncode == 0, r.stderr
    assert json_lines(r.stdout) == [{"event": "dropped", "count": 0}]
    assert "control released" in r.stderr
    assert srv.req("POST", "/api/session", token="")[0] == 200


def test_tls_trusts_on_first_use_refuses_a_new_certificate_and_pins(
        tools, tmp_path):
    config = tmp_path / "config"
    known = config / "qx" / "known_sanchos"
    (tmp_path / "a").mkdir()
    (tmp_path / "b").mkdir()
    s = fake(tools[0], tmp_path / "a", args=("--tls",))
    try:
        first = certificate_sha256(s)
        r = qx(tools, s, "status", config=config)
        assert r.returncode == 0 and "trusted on first use" in r.stderr, \
            r.stderr
        assert known.read_text() == "127.0.0.1 %s\n" % first
        r = qx(tools, s, "status", config=config)
        assert r.returncode == 0 and r.stderr == ""
    finally:
        s.close()
    s = fake(tools[0], tmp_path / "b", args=("--tls",))
    try:
        remade = certificate_sha256(s)
        assert remade != first
        r = qx(tools, s, "status", config=config)
        assert r.returncode == EXIT_UNREACHABLE and "changed" in r.stderr
        with_colons = ":".join(first[i:i + 2] for i in range(0, 64, 2))
        r = qx(tools, s, "--fingerprint", with_colons.upper(), "status",
               config=config)
        assert r.returncode == EXIT_UNREACHABLE and "not the pinned" in r.stderr
        r = qx(tools, s, "--fingerprint", remade, "status", config=config)
        assert r.returncode == 0 and "pinned" in r.stderr, r.stderr
        assert known.read_text() == "127.0.0.1 %s\n" % remade
        r = qx(tools, s, "status", config=config)
        assert r.returncode == 0 and r.stderr == ""
    finally:
        s.close()


ENGINE_STALL_PAST_ANY_TEST_MS = 600000
READER_STALL_KEEPING_THE_PREVIEW_RUNNING_MS = 900
SCAN_OPTIONS = ("scan", "--preview-only", "--emulsion", "generic-neg",
                "--ppi", "1730")
HEADER, CAL, FAUL, IMAGE, END = 1, 2, 3, 4, 5


@pytest.fixture
def film(tools, tmp_path):
    frames = tmp_path / "frames.vdf"
    frames.write_bytes(photo_frames_file(PHOTO_FRAME_COLOURS))
    s = Server(tools[0], tmp_path, alive_ms=ALIVE_MS_LONGER_THAN_A_PREVIEW,
               env={"FTIO_FAKE_FILM": "strip",
                    "FTIO_FAKE_FILM_FRAMES": str(frames)})
    s.wait_for(lambda: has_the_first_open_sent_its_inquiry(s))
    yield s
    s.close()


def library(tools, tmp_path):
    folder = tmp_path / "library"
    r = subprocess.run([str(tools[1]), "library", "init", str(folder)],
                       capture_output=True, text=True, timeout=30,
                       env=environment(tmp_path))
    assert r.returncode == 0, r.stderr
    return folder


def scan_previewed(tools, s, tmp_path, *args, env=None):
    folder = library(tools, tmp_path)
    env = dict(env or {}, XDG_CACHE_HOME=str(tmp_path / "cache"))
    r = qx(tools, s, "--json", *SCAN_OPTIONS, "--library", str(folder),
           *args, config=tmp_path, env=env)
    return r, folder


def spools_of(tmp_path, folder):
    return tmp_path / "cache" / "qx" / "spool" / (folder + ".preview1")


def spooled_records(path):
    data, at, records = path.read_bytes(), 0, []
    while at < len(data):
        kind, index, length = struct.unpack_from("<BII", data, at)
        records.append((kind, data[at + 9:at + 9 + length]))
        at += 9 + length
    return records


def preview_job_from_the_engine(ftdev, spool, base):
    records = spooled_records(spool)
    for suffix, kind in ((".raw", IMAGE), (".raw.cal", CAL),
                         (".raw.txt", HEADER), (".raw.faul", FAUL)):
        Path(str(base) + suffix).write_bytes(
            b"".join(body for k, body in records if k == kind))
    r = subprocess.run([str(ftdev), "--stream", str(base), "--codes"],
                       capture_output=True, text=True, timeout=60)
    assert r.returncode == 0, r.stderr
    return r.stdout[r.stdout.index("\n", r.stdout.index("end: ")) + 1:]


def test_scan_preview_writes_what_the_engine_finds(tools, ftdev, film,
                                                   tmp_path):
    r, folder = scan_previewed(tools, film, tmp_path, "--keep-spool")
    assert r.returncode == 0, r.stderr
    events = json_lines(r.stdout)
    [made] = [e for e in events if e["event"] == "scan"]
    [task] = [e for e in events if e["event"] == "task"]
    frames = [e["data"] for e in events if e["event"] == "frame"]
    assert [f["n"] for f in frames] == list(range(1, len(frames) + 1))
    assert events[-1] == {"event": "preview", "id": made["id"],
                          "frames": len(frames)}
    assert "control released" in r.stderr
    scan = json.loads((folder / "scans" / made["id"] / FIRST_RECORD)
                      .read_text())
    assert (scan["ppi"], scan["emulsion"], scan["jpeg"], scan["frames"]) == \
        (1730, "generic-neg", True, [])
    assert scan["holder"]["choice"] == "auto" and scan["holder"]["type"]
    assert scan["versions"]["sancho"] == \
        film.req("GET", "/api/status")[1]["version"]
    assert events[-2] == {"event": "written", "file": "scans/%s/%s" % (
        made["id"], FIRST_RECORD)}
    [spool] = spools_of(tmp_path, made["id"]).glob(
        "strip@*.%d.rec" % task["id"])
    assert scan["detected"] == preview_job_from_the_engine(
        ftdev, spool, tmp_path / "reference")
    assert scan["detected"].count("[frame ") == len(frames) > 0
    assert [(t["id"], t["result"]) for t in ledger_as_viewer(film)] == \
        [(task["id"], "done")]


def test_a_preview_without_wgpu_native_turns_nothing_and_says_nothing(
        tools, film, tmp_path):
    from tests.test_orient import write_stand_in
    stand_in = write_stand_in(tmp_path / "orient.bin", 0.0)
    r, folder = scan_previewed(tools, film, tmp_path,
                               env={"QX_ORIENT_BIN": str(stand_in)})
    assert r.returncode == 0, r.stderr
    [made] = [e for e in json_lines(r.stdout) if e["event"] == "scan"]
    scan = json.loads((folder / "scans" / made["id"] / FIRST_RECORD)
                      .read_text())
    assert scan["frames"] == [] and scan["detected"].count("[frame ") > 0
    assert not list((tmp_path / "cache" / "qx" / "spool").glob("*/*.rec"))
    for said in ("orient.bin", "wgpu-native", "graphics card", "rotat"):
        assert said not in r.stderr


def test_an_engine_that_sleeps_never_fails_the_scan(tools, film, tmp_path):
    scan = subprocess.Popen(
        [str(tools[1]), *address_options(film), *SCAN_OPTIONS, "--library",
         str(library(tools, tmp_path))], stderr=subprocess.DEVNULL,
        env=dict(environment(tmp_path), XDG_CACHE_HOME=str(tmp_path / "cache"),
                 QX_TEST_ENGINE_STALL_MS=str(ENGINE_STALL_PAST_ANY_TEST_MS)))
    try:
        [ended] = film.wait_for(lambda: ledger_as_viewer(film))
        assert ended["result"] == "done" and scan.poll() is None
    finally:
        scan.kill()
        scan.wait()


def test_a_scan_ends_well_once_its_sleeping_engine_wakes(
        tools, film, tmp_path):
    r, _ = scan_previewed(tools, film, tmp_path,
                          env={"QX_TEST_ENGINE_STALL_MS": "200"})
    assert r.returncode == 0, r.stderr


def test_a_scan_that_fails_says_why(tools, tmp_path):
    with Server(tools[0], tmp_path, alive_ms=ALIVE_MS_LONGER_THAN_A_PREVIEW,
                env={"FTIO_FAKE_READ_ERROR_AT_LEAD_LINE": "5"}) as s:
        r, _ = scan_previewed(tools, s, tmp_path)
        assert r.returncode == EXIT_FAILED
        [ended] = ledger_as_viewer(s)
        assert ended["result"] == "failed" and ended["reason"] in r.stderr, \
            (ended, r.stderr)


def test_ctrl_c_deletes_the_task_and_releases(tools, film, tmp_path):
    folder = library(tools, tmp_path)
    env = dict(environment(tmp_path), XDG_CACHE_HOME=str(tmp_path / "cache"),
               QX_TEST_READER_STALL_MS=str(
                   READER_STALL_KEEPING_THE_PREVIEW_RUNNING_MS))
    scan = subprocess.Popen(
        [str(tools[1]), *address_options(film), "--json", *SCAN_OPTIONS,
         "--library", str(folder)],
        stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, env=env)
    try:
        lines = lines_as_they_come(scan.stdout)
        [*_, task] = events_until(lines, lambda e: e["event"] == "task")
        scan.send_signal(signal.SIGINT)
        assert scan.wait(timeout=10) == EXIT_FAILED
        stderr = scan.stderr.read()
    finally:
        if scan.poll() is None:
            scan.kill()
        scan.wait()
        scan.stdout.close()
        scan.stderr.close()
    assert "task %d deleted" % task["id"] in stderr, stderr
    assert "control released" in stderr
    [ended] = film.wait_for(lambda: ledger_as_viewer(film))
    assert (ended["id"], ended["result"]) == (task["id"], "stopped"), ended
    assert film.req("POST", "/api/session", token="")[0] == 200


SHORTEST_FRAME = 6
SCANNED_FRAMES = [1, 2]
WHOLE_SCAN_OPTIONS = ("scan", "--frames", "1-2", "--emulsion", "generic-neg")
SCANNED_PPI = "700"
DNG_DATE = rb"\d{4}:\d\d:\d\d \d\d:\d\d:\d\d"
TIFF_IMAGE_DESCRIPTION = 270


@pytest.fixture(scope="module")
def scanned(tools, tmp_path_factory):
    tmp_path = tmp_path_factory.mktemp("scanned")
    s = Server(tools[0], tmp_path, alive_ms=ALIVE_MS_LONGER_THAN_A_PREVIEW,
               env={"FTIO_FAKE_FILM": "strip"})
    try:
        s.wait_for(lambda: has_the_first_open_sent_its_inquiry(s))
        folder = library(tools, tmp_path)
        r = qx(tools, s, "--json", *WHOLE_SCAN_OPTIONS, "--ppi",
               SCANNED_PPI, "--library", str(folder), "--keep-spool",
               config=tmp_path,
               env={"XDG_CACHE_HOME": str(tmp_path / "cache")})
        assert r.returncode == 0, r.stderr
        events = json_lines(r.stdout)
        [made] = [e for e in events if e["event"] == "scan"]
        yield (tmp_path, folder / "scans" / made["id"], events,
               spools_of(tmp_path, made["id"]), ledger_as_viewer(s))
    finally:
        s.close()


@pytest.fixture(scope="module")
def scanned_at_1220(tools, tmp_path_factory):
    tmp_path = tmp_path_factory.mktemp("scanned1220")
    s = Server(tools[0], tmp_path, alive_ms=ALIVE_MS_LONGER_THAN_A_PREVIEW,
               env={"FTIO_FAKE_FILM": "strip"})
    try:
        s.wait_for(lambda: has_the_first_open_sent_its_inquiry(s))
        folder = library(tools, tmp_path)
        r = qx(tools, s, "--json", "scan", "--frames", "1-2",
               "--emulsion", "generic-neg", "--ppi", "1220", "--library",
               str(folder), config=tmp_path,
               env={"XDG_CACHE_HOME": str(tmp_path / "cache")})
        assert r.returncode == 0, r.stderr
        events = json_lines(r.stdout)
        [made] = [e for e in events if e["event"] == "scan"]
        yield folder / "scans" / made["id"]
    finally:
        s.close()


def test_a_whole_scan_at_1220_records_every_frame_as_fastest(scanned_at_1220):
    sj = scan_record(scanned_at_1220)
    assert sj["frames"] and all(f["fastest"] for f in sj["frames"])


def tiff_ascii(dng, wanted):
    ifd = struct.unpack_from("<I", dng, 4)[0]
    for at in range(struct.unpack_from("<H", dng, ifd)[0]):
        tag, _, count, value = struct.unpack_from("<HHII", dng,
                                                  ifd + 2 + 12 * at)
        if tag == wanted:
            return dng[value:value + count].rstrip(b"\0")
    return None


def spool_as_files(spool, base, keys=b""):
    records = spooled_records(spool)
    for suffix, kind, tail in ((".raw", IMAGE, b""), (".raw.cal", CAL, b""),
                               (".raw.txt", HEADER, keys),
                               (".raw.faul", FAUL, b"")):
        Path(str(base) + suffix).write_bytes(
            b"".join(body for k, body in records if k == kind) + tail)


def assert_qx_wrote_each_frame_as_ftdev_does(
        ftdev, tmp_path, at, events, spools, ledger, wanted_frames):
    sj = scan_record(at)
    places = [f["n"] for f in sj["frames"] if f["raw"]]
    numbers = [f["number"] for f in sj["frames"] if f["raw"]]
    assert numbers == list(range(1, len(numbers) + 1))
    assert places == wanted_frames and sj["job"].startswith("[strip]")
    assert sj["proxy"] == "raw/preview1.dng"
    [task] = [e for e in events if e["event"] == "task" and
              e["kind"] == "scan"]
    assert [(t["id"], t["result"]) for t in ledger][-1] == \
        (task["id"], "done")
    assert events[-1] == {"event": "done", "id": at.name,
                          "frames": len(numbers), "written": len(numbers)}
    [strip] = spools.glob("strip@*.rec")
    [window] = spools.glob("w*@*.%d.rec" % task["id"])
    work = tmp_path / "ftdev"
    work.mkdir()
    (work / "job.txt").write_text(sj["job"])
    px = re.search(r"(?m)^target_px = (\d+)", sj["job"])[1]
    keys = subprocess.run([str(ftdev), "--keys", str(work / "job.txt"), px,
                           *map(str, places)], capture_output=True,
                          timeout=60)
    assert keys.returncode == 0, keys.stderr
    spool_as_files(strip, work / "pv")
    spool_as_files(window, work / "win", keys.stdout)
    preview = (at / sj["proxy"]).read_bytes()
    (work / "pv.raw.desc").write_bytes(
        tiff_ascii(preview, TIFF_IMAGE_DESCRIPTION) + b"\n" +
        re.search(DNG_DATE, preview)[0])
    r = subprocess.run([str(ftdev), "--stream", str(work / "pv"), "--codes",
                        "--preview", str(work / "preview.dng")],
                       capture_output=True, text=True, timeout=60)
    assert r.returncode == 0, r.stderr
    assert re.search(r"(?m)^preview 666 \d+ 525 \d+$", r.stdout), r.stdout
    assert preview == (work / "preview.dng").read_bytes()
    for f in [f for f in sj["frames"] if f["raw"]]:
        n, number, raw, out = f["n"], f["number"], f["raw"], f["out"]
        dng = (at / raw["file"]).read_bytes()
        assert (raw["task"], raw["bytes"]) == (task["id"], len(dng))
        assert raw["sha256"] == hashlib.sha256(dng).hexdigest()
        (work / "win.raw.desc").write_bytes(
            tiff_ascii(dng, TIFF_IMAGE_DESCRIPTION) + b"\n" +
            re.search(DNG_DATE, dng)[0])
        r = subprocess.run([str(ftdev), "--dng", "--frame", str(n), "-o",
                            str(work), str(work / "win.raw")],
                           capture_output=True, text=True, timeout=60)
        assert r.returncode == 0, r.stderr
        assert dng == (work / ("dng_frame%02d.dng" % n)).read_bytes(), n
        assert (raw["file"], out["file"], out["thumb"]) == (
            "raw/1_%02d.dng" % number, "out/1_%02d.jpg" % number,
            "out/thumbs/1_%02d.jpg" % number)
    (work / "strip.print").write_text("emulsion = generic-neg\n")
    r = subprocess.run([str(ftdev), "--quick", str(work / "pv"), "--codes",
                        "--print", str(work / "strip.print"), "--thumb",
                        "512", "-o", str(work), str(work / "win.raw")],
                       capture_output=True, text=True, timeout=120)
    assert r.returncode == 0, r.stderr
    for n, number in zip(places, numbers):
        assert (at / ("out/1_%02d.jpg" % number)).read_bytes() == \
            (work / ("quick_frame%02d.jpg" % n)).read_bytes(), n
        assert (at / ("out/thumbs/1_%02d.jpg" % number)).read_bytes() == \
            (work / ("quick_frame%02d.thumb.jpg" % n)).read_bytes(), n


def test_scan_writes_each_frame_as_ftdev_does(ftdev, scanned):
    assert_qx_wrote_each_frame_as_ftdev_does(ftdev, *scanned, SCANNED_FRAMES)


@needs_wasm
def test_the_pages_library_reads_the_scan(wasm, scanned):
    _, at, _, _, _ = scanned
    files = sorted(p.relative_to(at).as_posix() for p in at.rglob("*")
                   if p.is_file())
    [state] = worker_ops(wasm, [["scanState", [(at / FIRST_RECORD)
                                               .read_text()]]])
    assert (state["state"], state["why"]) == ("ok", "")
    sizes = {f["raw"]["file"]: f["raw"]["bytes"]
             for f in state["scan"]["frames"] if f["raw"]}
    [look] = worker_ops(wasm, [["libraryLook", [{
        "scan": state["scan"],
        "files": [[p, sizes.get(p)] for p in files
                  if p != FIRST_RECORD]}]]])
    assert (look["proxy"], look["unknown"]) == ("ok", [])
    assert look["frames"] == [
        {"n": n, "raw": "ok", "out": "rendered"} if n in SCANNED_FRAMES
        else {"n": n, "raw": "none", "out": "not rendered"}
        for n in range(1, 7)]


def without_the_date(dng):
    return re.sub(DNG_DATE, b"", dng)


def test_develop_without_the_holders_beside_the_spool_says_how_to_fix_it(
        tools, scanned, tmp_path):
    _, at, _, spools, _ = scanned
    beside = tmp_path / "spool" / spools.name
    beside.mkdir(parents=True)
    [window] = spools.glob("w*@*.rec")
    os.link(window, beside / window.name)
    [strip] = spools.glob("strip@*.rec")
    os.link(strip, beside / strip.name)
    r = subprocess.run([str(tools[1]), "--library", str(at.parent.parent),
                        "--keep-spool", "develop", str(beside / window.name)],
                       capture_output=True, text=True, timeout=120,
                       env=environment(tmp_path))
    assert r.returncode != 0
    assert "the spool's holders.json cannot be read; for a spool kept " \
        "before this qx, save the scan server's GET /api/holders beside it " \
        "as holders.json\n" in r.stderr, r.stderr


def job_of_the_scanned_frames(job, scanned_frames=SCANNED_FRAMES):
    return re.sub(
        r"(\[frame (\d+)\]\n(?:[^[]*\n)*?)include = yes",
        lambda m: m[1] + "include = " + (
            "yes" if int(m[2]) in scanned_frames else "no"), job)


def copy_or_link_a_dng(source, copy):
    (os.link if str(source).endswith(".dng") else shutil.copy2)(source, copy)


def library_copy_without_its_frames(at, tmp_path):
    folder = tmp_path / "library"
    shutil.copytree(at.parent.parent, folder, copy_function=copy_or_link_a_dng)
    again = folder / "scans" / at.name
    sj = scan_record(again)
    scanned_frames = [f["n"] for f in sj["frames"] if f["raw"]]
    for f in sj["frames"]:
        f["raw"] = f["out"] = None
    sj["job"] = job_of_the_scanned_frames(sj["job"], scanned_frames)
    (again / FIRST_RECORD).write_text(json.dumps(sj))
    for p in [*again.glob("raw/1_0*.dng"), *again.rglob("*.jpg")]:
        p.unlink()
    return folder, again


def assert_develop_writes_the_scans_files_again(
        tools, at, again, spool, frame_count, config):
    r = subprocess.run([str(tools[1]), "--json", "--library",
                        str(again.parent.parent), "--keep-spool", "develop",
                        str(spool)],
                       capture_output=True, text=True, timeout=120,
                       env=environment(config))
    assert r.returncode == 0, r.stderr
    assert spool.exists()
    written = [e["file"] for e in json_lines(r.stdout)
               if e["event"] == "written"]
    assert len(written) == frame_count * 3
    for name in written:
        inside = name.split("/", 2)[2]
        a, b = (at / inside).read_bytes(), (again / inside).read_bytes()
        assert without_the_date(a) == without_the_date(b), inside
    assert [(f["raw"] and f["raw"]["file"], f["out"])
            for f in scan_record(again)["frames"]] == \
        [(f["raw"] and f["raw"]["file"], f["out"])
         for f in scan_record(at)["frames"]]
    return r


def test_develop_writes_a_kept_spool_again(tools, scanned, tmp_path):
    _, at, _, spools, _ = scanned
    folder, again = library_copy_without_its_frames(at, tmp_path)
    [window] = spools.glob("w*@*.rec")
    name, rest = window.name.split("@", 1)
    renamed = tmp_path / "spool" / spools.name / (
        "%s_h00000000@%s" % (name.split("_h")[0], rest))
    renamed.parent.mkdir(parents=True)
    os.link(window, renamed)
    [strip] = spools.glob("strip@*.rec")
    os.link(strip, renamed.parent / strip.name)
    shutil.copy(spools / "holders.json", renamed.parent)
    r = assert_develop_writes_the_scans_files_again(
        tools, at, again, renamed, 2, tmp_path)
    assert "its frames are planned as %s now" % name in r.stderr, r.stderr


def test_develop_brings_a_v10_record_up_and_keeps_its_print(tools, scanned,
                                                            tmp_path):
    _, at, _, spools, _ = scanned
    folder, again = library_copy_without_its_frames(at, tmp_path)
    record = again / FIRST_RECORD
    scan = json.loads(record.read_text())
    scan["schema"] = 10
    del scan["first_frame"]
    for f in scan["frames"]:
        del f["paper"], f["number"]
        f["cmyd"] = [2, 0, -1, 4]
    record.write_text(json.dumps(scan))
    [window] = spools.glob("w*@*.rec")
    r = qx_offline(tools, folder, "--keep-spool", "develop", str(window),
                   config=tmp_path)
    assert r.returncode == 0, r.stderr
    after = scan_record(again)
    assert after["schema"] == 14
    assert {tuple(f["cmyd"]) for f in after["frames"]} == {(6, 0, -3, 12)}
    made = [f["out"]["cmyd"] for f in after["frames"] if f["out"]]
    assert made and all(cmyd == [6, 0, -3, 12] for cmyd in made), made


RGB_ROW_BYTES = 6
FAULTY_TABLE_PIXEL_AT_WINDOW_X_0 = 143
STUCK_GREEN_DN = 25


def spool_with_a_stuck_green_column(kept, spool, stuck_dn):
    records = spooled_records(kept)
    header = next(body for kind, body in records if kind == HEADER).decode()
    px, first_pixel, binning = (
        int(re.search(r"(?m)^%s=(\d+)" % key, header)[1])
        for key in ("px", "x", "bin"))
    column = px // 2
    left_neighbour = (column - 1) * RGB_ROW_BYTES
    image_lines = sum(kind == IMAGE for kind, _ in records)
    image_line, written = 0, []
    for index, (kind, body) in enumerate(records):
        if kind in (IMAGE, CAL):
            lines = bytearray(body)
            for line in range(0, len(lines), px * RGB_ROW_BYTES):
                at = line + left_neighbour
                lines[at:at + 3 * RGB_ROW_BYTES] = \
                    lines[at:at + RGB_ROW_BYTES] * 3
            if kind == IMAGE:
                assert len(lines) == px * RGB_ROW_BYTES
                if image_lines // 3 <= image_line < image_lines * 2 // 3:
                    green = column * RGB_ROW_BYTES + 2
                    struct.pack_into("<H", lines, green, stuck_dn +
                                     struct.unpack_from("<H", lines, green)[0])
                image_line += 1
            body = bytes(lines)
        written.append(struct.pack("<BII", kind, index, len(body)) + body)
    spool.write_bytes(b"".join(written))
    return (first_pixel + column) * binning + FAULTY_TABLE_PIXEL_AT_WINDOW_X_0


def test_develop_repairs_the_pixels_of_a_faulty_list(tools, scanned, tmp_path):
    _, at, _, spools, _ = scanned

    def developed(name, stuck_dn, is_listed):
        work = tmp_path / name
        folder, again = library_copy_without_its_frames(at, work)
        beside = work / "spool" / spools.name
        shutil.copytree(spools, beside)
        [window] = beside.glob("w*@*.rec")
        [kept] = spools.glob("w*@*.rec")
        ccd_pixel = spool_with_a_stuck_green_column(kept, window, stuck_dn)
        (work / "faulty.txt").write_text("%d g # sticks\n" % ccd_pixel)
        r = subprocess.run(
            [str(tools[1]), "--library", str(folder), "develop", str(window),
             *(["--faulty", str(work / "faulty.txt")] if is_listed else [])],
            capture_output=True, text=True, timeout=120,
            env=environment(work))
        assert r.returncode == 0, r.stderr
        files = sorted([*again.glob("raw/1_0*.dng"), *again.rglob("*.jpg")])
        assert len(files) == len(SCANNED_FRAMES) * 3
        return {p.name + p.parent.name: without_the_date(p.read_bytes())
                for p in files}

    def only_dngs(files):
        return {name: b for name, b in files.items() if name.endswith("raw")}
    neighbours_mix = developed("even", 0, False)
    stuck = developed("stuck", STUCK_GREEN_DN, False)
    assert all(stuck[name] != neighbours_mix[name] for name in stuck)
    repaired = developed("listed", STUCK_GREEN_DN, True)
    assert only_dngs(repaired) == only_dngs(neighbours_mix)
    balanced_on_the_same_repaired_preview = developed("even-listed", 0, True)
    assert repaired == balanced_on_the_same_repaired_preview


def test_develop_refuses_a_bad_faulty_list_with_its_line(
        tools, scanned, tmp_path):
    _, at, _, spools, _ = scanned
    folder, again = library_copy_without_its_frames(at, tmp_path)
    [window] = spools.glob("w*@*.rec")
    (tmp_path / "bad.txt").write_text("2710 g\n2711 q\n")
    r = qx_offline(tools, folder, "develop", str(window), "--faulty",
                   str(tmp_path / "bad.txt"), config=tmp_path)
    assert r.returncode == EXIT_FAILED
    assert "line 2" in r.stderr, r.stderr
    assert window.exists() and not list(again.glob("raw/1_0*.dng"))


def test_faulty_put_stores_a_list_and_get_shows_it(tools, srv, tmp_path):
    listed, bad, nothing = (tmp_path / n for n in ("a.txt", "b.txt", "c.txt"))
    listed.write_text("# the green one\n2710 g\n")
    bad.write_text("2710 g\n2711 q\n")
    nothing.write_text("")

    def faulty(*args):
        return qx(tools, srv, *args, config=tmp_path)
    none_stored = faulty("faulty", "get")
    assert (none_stored.returncode, none_stored.stdout) == (0, "")
    assert "no faulty pixels stored" in none_stored.stderr
    put = faulty("faulty", "put", str(listed))
    assert put.returncode == 0, put.stderr
    assert faulty("faulty", "get").stdout == listed.read_text()
    assert json_lines(faulty("--json", "faulty", "get").stdout) == \
        [{"event": "faulty", "text": listed.read_text()}]
    refused = faulty("faulty", "put", str(bad))
    assert refused.returncode == EXIT_FAILED
    assert "line 2" in refused.stderr, refused.stderr
    assert faulty("faulty", "get").stdout == listed.read_text()
    cleared = faulty("faulty", "put", str(nothing))
    assert cleared.returncode == 0, cleared.stderr
    assert faulty("faulty", "get").stdout == ""
    missing = faulty("faulty", "put", str(tmp_path / "missing.txt"))
    assert missing.returncode == EXIT_FAILED
    assert "missing.txt" in missing.stderr


def is_running(s, task_id):
    tasks = s.req("GET", "/api/tasks", token="")[1]["tasks"]
    return [t["state"] for t in tasks if t["id"] == task_id] == ["running"]


def test_ctrl_c_mid_scan_stops_its_task_and_releases(tools, tmp_path):
    s = Server(tools[0], tmp_path, alive_ms=ALIVE_MS_LONGER_THAN_A_PREVIEW,
               env={"FTIO_FAKE_FILM": "strip"})
    s.wait_for(lambda: has_the_first_open_sent_its_inquiry(s))
    folder = library(tools, tmp_path)
    env = dict(environment(tmp_path), XDG_CACHE_HOME=str(tmp_path / "cache"),
               QX_TEST_READER_STALL_MS=str(
                   READER_STALL_KEEPING_THE_PREVIEW_RUNNING_MS))
    scan = subprocess.Popen(
        [str(tools[1]), *address_options(s), "--json", *WHOLE_SCAN_OPTIONS,
         "--ppi", "1000", "--library", str(folder)],
        stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, env=env)
    try:
        lines = lines_as_they_come(scan.stdout)
        [*_, task] = events_until(
            lines, lambda e: e["event"] == "task" and e["kind"] == "scan")
        s.wait_for(lambda: is_running(s, task["id"]))
        scan.send_signal(signal.SIGINT)
        assert scan.wait(timeout=20) == EXIT_FAILED
        stderr = scan.stderr.read()
        assert "task %d deleted" % task["id"] in stderr, stderr
        assert "control released" in stderr
        ended = s.wait_for(lambda: [t for t in ledger_as_viewer(s)
                                    if t["id"] == task["id"]])
        assert ended[0]["result"] == "stopped", ended
        assert s.req("POST", "/api/session", token="")[0] == 200
        scans = folder / "scans"
        [made] = scans.iterdir()
        assert not list(made.glob("raw/1_0*.dng"))
        assert not list(made.rglob("*.jpg"))
    finally:
        if scan.poll() is None:
            scan.kill()
        scan.wait()
        scan.stdout.close()
        scan.stderr.close()
        s.close()


FRAME_OF_PREVIEW_2 = 7


def rewrite_as_an_old_folder(at):
    record = (at / FIRST_RECORD).read_text()
    for new, old in (("raw/preview1.dng", "raw/preview.dng"),
                     ("raw/1_", "raw/"), ("out/1_", "out/"),
                     ("out/thumbs/1_", "out/thumbs/")):
        record = record.replace('"' + new, '"' + old)
    (at / FIRST_RECORD).unlink()
    (at / "scan.json").write_text(record)
    (at / "raw" / "preview1.dng").rename(at / "raw" / "preview.dng")
    for path in at.rglob("1_*"):
        path.rename(path.with_name(path.name.removeprefix("1_")))


def add_preview_2_whose_only_frame_is_7(at, first_record="scan.json",
                                        first_preview="raw/preview.dng"):
    record = scan_record(at, first_record)
    [frame] = [f for f in record["frames"] if f["n"] == 2]
    frame["n"] = frame["number"] = FRAME_OF_PREVIEW_2
    for paths, key in ((frame["raw"], "file"), (frame["out"], "file"),
                       (frame["out"], "thumb")):
        old = at / paths[key]
        new = old.with_name("2_07" + old.suffix)
        copy_or_link_a_dng(old, new)
        paths[key] = new.relative_to(at).as_posix()
    strip, *sections = record["job"].split("[frame ")
    [section] = [s for s in sections if s.startswith("2]")]
    os.link(at / first_preview, at / "raw" / "preview2.dng")
    record.update(frames=[frame], first_frame=FRAME_OF_PREVIEW_2,
                  proxy="raw/preview2.dng", detected="",
                  job="%s[frame %d%s" % (strip, FRAME_OF_PREVIEW_2,
                                         section[1:]))
    (at / "preview2.json").write_text(json.dumps(record))


def library_copy(scanned, tmp_path, layout="new"):
    _, at, _, _, _ = scanned
    folder = tmp_path / "library"
    shutil.copytree(at.parent.parent, folder, copy_function=copy_or_link_a_dng)
    copied = folder / "scans" / at.name
    if layout != "new":
        rewrite_as_an_old_folder(copied)
    if layout == "mixed":
        add_preview_2_whose_only_frame_is_7(copied)
    return folder, copied


def files_and_their_bytes(at):
    return {p.relative_to(at).as_posix(): p.read_bytes()
            for p in at.rglob("*") if p.is_file()}


def qx_offline(tools, folder, *args, config):
    return subprocess.run([str(tools[1]), "--library", str(folder), *args],
                          capture_output=True, text=True, timeout=120,
                          env=environment(config))


def scan_record(at, name=FIRST_RECORD):
    return json.loads((at / name).read_text())


@pytest.fixture(scope="module")
def scanned_apart(tools, tmp_path_factory):
    tmp_path = tmp_path_factory.mktemp("apart")
    s = Server(tools[0], tmp_path, alive_ms=ALIVE_MS_LONGER_THAN_A_PREVIEW,
               env={"FTIO_FAKE_FILM": "strip"})
    try:
        s.wait_for(lambda: has_the_first_open_sent_its_inquiry(s))
        folder = library(tools, tmp_path)
        r = qx(tools, s, "--json", "scan", "--frames", "B,F", "--emulsion",
               "generic-neg", "--ppi", SCANNED_PPI, "--library", str(folder),
               "--keep-spool", config=tmp_path,
               env={"XDG_CACHE_HOME": str(tmp_path / "cache")})
        assert r.returncode == 0, r.stderr
        [at] = (folder / "scans").iterdir()
        yield at, spools_of(tmp_path, at.name), json_lines(r.stdout), r.stderr
    finally:
        s.close()


def numbers_by_place(at):
    return {f["n"]: f["number"] for f in scan_record(at)["frames"]
            if f["number"] is not None}


def raw_files(at):
    return sorted(p.name for p in at.glob("raw/1_*"))


def copy_with_nothing_scanned(at, tmp_path):
    folder, again = library_copy_without_its_frames(at, tmp_path)
    record = scan_record(again)
    for frame in record["frames"]:
        frame["number"] = None
    (again / FIRST_RECORD).write_text(json.dumps(record))
    return folder, again


def spool_of_frame(spools, n):
    [spool] = spools.glob("w%02d_*@*.rec" % n)
    return spool


def develop_the_frame(tools, folder, spool, config):
    [record_file] = folder.glob("scans/*/" + FIRST_RECORD)
    record = json.loads(record_file.read_text())
    only_its_frame = [int(re.match(r"w(\d+)_", spool.name)[1])]
    record["job"] = job_of_the_scanned_frames(
        record["job"].replace("include = no", "include = yes"), only_its_frame)
    record_file.write_text(json.dumps(record))
    return qx_offline(tools, folder, "--keep-spool", "develop", str(spool),
                      config=config)


def test_scanned_frames_are_numbered_without_a_gap(scanned_apart):
    at, _, events, stderr = scanned_apart
    assert numbers_by_place(at) == {2: 1, 6: 2}
    assert raw_files(at) == ["1_01.dng", "1_02.dng"]
    assert [e["letter"] for e in events if e["event"] == "frame"] == \
        list("ABCDEF")
    assert "frame B gets number 1" in stderr, stderr
    assert "frame F gets number 2" in stderr, stderr


def test_numbers_follow_the_order_of_writing_and_stay(tools, scanned_apart,
                                                      tmp_path):
    at, spools, _, _ = scanned_apart
    folder, again = copy_with_nothing_scanned(at, tmp_path)
    for n in (6, 2):
        r = develop_the_frame(tools, folder, spool_of_frame(spools, n), tmp_path)
        assert r.returncode == 0, r.stderr
    assert numbers_by_place(again) == {6: 1, 2: 2}
    record = scan_record(again)
    for frame in record["frames"]:
        frame["raw"] = frame["out"] = None
    (again / FIRST_RECORD).write_text(json.dumps(record))
    first_scan_of_6 = (again / "raw" / "1_01.dng").read_bytes()
    for n in (2, 6):
        r = develop_the_frame(tools, folder, spool_of_frame(spools, n), tmp_path)
        assert r.returncode == 0, r.stderr
    assert numbers_by_place(again) == {6: 1, 2: 2}
    assert raw_files(again) == ["1_01.dng", "1_01_2.dng", "1_02.dng",
                                "1_02_2.dng"]
    assert (again / "raw" / "1_01.dng").read_bytes() == first_scan_of_6


def test_a_number_with_nothing_kept_goes_to_the_next_frame(
        tools, scanned_apart, tmp_path):
    at, spools, _, _ = scanned_apart
    folder, again = copy_with_nothing_scanned(at, tmp_path)
    whole = spool_of_frame(spools, 2)
    beside = tmp_path / "spool" / spools.name
    shutil.copytree(spools, beside)
    cut = beside / whole.name
    cut.write_bytes(whole.read_bytes()[:whole.stat().st_size // 2])
    r = develop_the_frame(tools, folder, cut, tmp_path)
    assert r.returncode == EXIT_FAILED
    assert "frame B gives back number 1" in r.stderr, r.stderr
    assert numbers_by_place(again) == {} and raw_files(again) == []
    r = develop_the_frame(tools, folder, spool_of_frame(spools, 6), tmp_path)
    assert r.returncode == 0, r.stderr
    assert numbers_by_place(again) == {6: 1}


def test_a_number_is_never_one_of_a_file_no_record_names(
        tools, scanned_apart, tmp_path):
    at, spools, _, _ = scanned_apart
    folder, again = copy_with_nothing_scanned(at, tmp_path)
    (again / "raw" / "1_04.dng").write_bytes(b"another frame's pixels")
    (again / "out" / "3_06_2.jpg").write_bytes(b"")
    r = develop_the_frame(tools, folder, spool_of_frame(spools, 2), tmp_path)
    assert r.returncode == 0, r.stderr
    assert numbers_by_place(again) == {2: 7}
    assert raw_files(again) == ["1_04.dng", "1_07.dng"]
    assert (again / "raw" / "1_04.dng").read_bytes() == \
        b"another frame's pixels"
    assert (again / "out" / "3_06_2.jpg").exists()


def test_no_file_is_made_when_the_number_is_not_saved(tools, scanned_apart,
                                                      tmp_path):
    at, spools, _, _ = scanned_apart
    folder, again = copy_with_nothing_scanned(at, tmp_path)
    (again / (FIRST_RECORD + ".tmp")).mkdir()
    r = develop_the_frame(tools, folder, spool_of_frame(spools, 2), tmp_path)
    assert r.returncode == EXIT_FAILED
    assert "frame B: not written" in r.stderr, r.stderr
    assert numbers_by_place(again) == {} and raw_files(again) == []


def test_ls_lists_each_scan_as_the_pages_library_tiles_it(
        tools, scanned, tmp_path):
    folder, at = library_copy(scanned, tmp_path)
    (folder / "scans" / "notes.txt").write_text("not a scan")
    r = qx_offline(tools, folder, "--json", "ls", config=tmp_path)
    assert r.returncode == 0, r.stderr
    library, scan = json_lines(r.stdout)
    assert (library["event"], library["scans"], library["unknown"]) == \
        ("library", 1, ["scans/notes.txt"])
    assert (scan["id"], scan["folder"], scan["state"], scan["bad"]) == \
        (at.name + ".preview1", at.name, "ok", False)
    assert scan["unknown"] == ""
    assert [(t["label"], t["state"], t["thumb"]) for t in scan["tiles"]] == \
        [("%02d" % n, "developed", "out/thumbs/1_%02d.jpg" % n)
         if n in SCANNED_FRAMES else ("ABCDEF"[n - 1], "not scanned", None)
         for n in range(1, 7)]
    r = qx_offline(tools, folder, "ls", config=tmp_path)
    assert r.returncode == 0, r.stderr
    assert "  01  developed  %s ppi" % SCANNED_PPI in r.stdout, r.stdout


PAGE_LIBRARY_RENDER_IN_NODE_JS = r"""
(async () => {
  const fs = require("fs"), vm = require("vm");
  const [jsPath, wasmPath, at, frames, outDir] = process.argv.slice(1);
  const bytes = f => new Uint8Array(fs.readFileSync(f));
  globalThis.fetch = async () => new Response(fs.readFileSync(wasmPath),
    { headers: { "content-type": "application/wasm" } });
  const waits = new Map();
  let next = 1;
  globalThis.importScripts = () => {};
  globalThis.self = {
    postMessage(m) {
      const [ok, no] = waits.get(m.id);
      waits.delete(m.id);
      if (m.err) no(new Error(m.err));
      else ok(m.r);
    },
  };
  vm.runInThisContext(fs.readFileSync(jsPath, "utf8"), { filename: jsPath });
  const ft = (op, ...a) => new Promise((ok, no) => {
    const id = next++;
    waits.set(id, [ok, no]);
    self.onmessage({ data: { id, op, a } });
  });
  const s = (await ft("scanState",
                      fs.readFileSync(at + "/preview1.json", "utf8"))).scan;
  for (const n of JSON.parse(frames)) {
    const f = s.frames.find((x) => x.n === n),
      raw = bytes(at + "/" + f.raw.file),
      head = raw.slice(0, await ft("dngHeadBytes")),
      recipe = { frame: n, emulsion: s.emulsion, paper: f.paper,
                 cmyd: f.cmyd.slice(), tone: f.tone.slice(), rotate: f.rotate, detail: f.detail,
                 job: s.job || s.detected, thumb: 512 },
      layout = await ft("renderBegin", recipe, head, raw.length),
      parts = [];
    for (const op of ["renderMeasure", "renderRows"])
      for (let row = 0; row < layout.rows; row += 64) {
        const from = layout.data + row * layout.rowBytes,
          to = from + Math.min(64, layout.rows - row) * layout.rowBytes;
        parts.push((await ft(op, raw.slice(from, to))).jpg);
      }
    const e = await ft("renderEnd");
    parts.push(e.jpg);
    fs.writeFileSync(outDir + "/" + n + ".jpg", Buffer.concat(parts));
    fs.writeFileSync(outDir + "/" + n + ".thumb.jpg", e.thumb);
  }
})().then(() => process.stdout.write("", () => process.exit(0)), e => {
  console.error(e.stack || e.message);
  process.exit(1);
});
"""


def the_pages_render(wasm, at, frames, out):
    out.mkdir()
    r = subprocess.run([NODE, "-e", PAGE_LIBRARY_RENDER_IN_NODE_JS,
                        str(ROOT / "quixote" / "www" / "ftweb.js"),
                        str(wasm.page_with_cpu_noise_reduction_for_node),
                        str(at), json.dumps(frames), str(out)],
                       capture_output=True, text=True)
    assert r.returncode == 0, r.stderr
    return {n: ((out / ("%d.jpg" % n)).read_bytes(),
                (out / ("%d.thumb.jpg" % n)).read_bytes()) for n in frames}


@needs_wasm
def test_render_and_print_write_the_jpegs_the_pages_library_writes(
        wasm, tools, scanned, tmp_path):
    folder, at = library_copy(scanned, tmp_path)
    (at / "out/1_01.jpg").unlink()
    (at / "out/thumbs/1_01.jpg").unlink()
    r = qx_offline(tools, folder, "--json", "render", at.name,
                   config=tmp_path)
    assert r.returncode == 0, r.stderr
    assert [e["file"] for e in json_lines(r.stdout)
            if e["event"] == "written"] == \
        ["scans/%s/out/1_01.jpg" % at.name,
         "scans/%s/out/thumbs/1_01.jpg" % at.name]
    r = qx_offline(tools, folder, "print", at.name, "--frame", "2",
                   "--clicks", "1,0,-1,2", "--tone", "20,60,-30,10",
                   "--rotate", "90", "--name",
                   "Night", config=tmp_path)
    assert r.returncode == 0, r.stderr
    frames = {f["n"]: f for f in scan_record(at)["frames"]}
    one, two = frames[1], frames[2]
    assert (one["out"]["file"], one["earlier"]) == ("out/1_01.jpg", [])
    assert (two["cmyd"], two["rotate"], two["name"]) == \
        ([1, 0, -1, 2], 90, "Night")
    assert (two["out"]["file"], two["out"]["thumb"], two["earlier"]) == \
        ("out/1_02-2.jpg", "out/thumbs/1_02.jpg", ["out/1_02.jpg"])
    assert (two["out"]["cmyd"], two["out"]["rotate"]) == ([1, 0, -1, 2], 90)
    assert two["tone"] == two["out"]["tone"] == [20, 60, -30, 10]
    assert one["tone"] == one["out"]["tone"] == [0, 0, 0, 0]
    r = qx_offline(tools, folder, "print", at.name, "--frame", "2",
                   "--tone", "0,101,0,0", config=tmp_path)
    assert r.returncode == EXIT_FAILED, r.stderr
    assert "tone: shadows 101 is out of range (-100..100)" in r.stderr
    r = qx_offline(tools, folder, "print", at.name, "--frame", "2",
                   "--tone", "1,2,3", config=tmp_path)
    assert "--tone 1,2,3: four whole numbers" in r.stderr, r.stderr
    assert (at / "out/1_02.jpg").exists()
    page = the_pages_render(wasm, at, [1, 2], tmp_path / "page")
    for n, jpg in ((1, "out/1_01.jpg"), (2, "out/1_02-2.jpg")):
        assert (at / jpg).read_bytes() == page[n][0], n
        thumb = at / frames[n]["out"]["thumb"]
        assert thumb.read_bytes() == page[n][1], n


def test_look_keeps_the_editors_choices_and_draws_its_looks(
        tools, scanned, tmp_path):
    folder, at = library_copy(scanned, tmp_path)
    r = qx_offline(tools, folder, "--json", "look", at.name, "--frame", "2",
                   config=tmp_path)
    assert r.returncode == 0, r.stderr
    [look] = json_lines(r.stdout)
    assert (look["emulsion"], look["view"]["state"]) == \
        ("generic-neg", "developed")
    assert [f["id"] for f in look["view"]["films"] if f["selected"]] == \
        ["generic-neg"]
    before = scan_record(at)
    r = qx_offline(tools, folder, "look", at.name, "--frame", "2",
                   "--rotate", "45", config=tmp_path)
    assert r.returncode == EXIT_FAILED and "not kept" in r.stderr, r.stderr
    assert scan_record(at) == before
    r = qx_offline(tools, folder, "look", at.name, "--frame", "2",
                   "--clicks", "0,2,0,0", "--rotate", "270", "--compare",
                   str(tmp_path / "looks"), config=tmp_path)
    assert r.returncode == 0, r.stderr
    three = [f for f in scan_record(at)["frames"] if f["n"] == 2][0]
    assert (three["cmyd"], three["rotate"]) == ([0, 2, 0, 0], 270)
    assert three["out"] == [f for f in before["frames"]
                            if f["n"] == 2][0]["out"]
    current, base = [(tmp_path / "looks" / name).read_bytes()
                     for name in ("current.ppm", "base.ppm")]
    assert current.startswith(b"P6\n") and base.startswith(b"P6\n")
    assert current != base


def test_a_paper_with_a_frame_is_that_frames_alone(tools, scanned, tmp_path):
    folder, at = library_copy(scanned, tmp_path)
    numbers = [f["n"] for f in scan_record(at)["frames"]]

    def papers():
        return {f["n"]: f["paper"] for f in scan_record(at)["frames"]}

    def out_papers():
        return {f["n"]: f["out"]["paper"] for f in scan_record(at)["frames"]
                if f["out"]}

    def keep(command, *options):
        r = qx_offline(tools, folder, command, at.name, *options,
                       config=tmp_path)
        assert r.returncode == 0, r.stderr
        return r.stdout

    before = out_papers()
    keep("print", "--frame", "2", "--emulsion", "kodak-gold-200",
         "--paper", "kodak-royal")
    assert papers() == {n: "kodak-royal" if n == 2 else "" for n in numbers}
    assert out_papers() == {**before, 2: "kodak-royal"}
    listed = qx_offline(tools, folder, "ls", config=tmp_path)
    assert "papers differ per frame" in listed.stdout, listed.stderr
    assert "paper: kodak-royal\n" in keep("look", "--frame", "2")
    keep("look", "--frame", "1", "--paper", "kodak-endura")
    assert papers()[1] == "kodak-endura" and papers()[2] == "kodak-royal"
    assert out_papers() == {**before, 2: "kodak-royal"}
    keep("render", "--frame", "1")
    assert out_papers()[1] == "kodak-endura"
    keep("print", "--paper", "kodak-royal")
    assert set(papers().values()) == {"kodak-royal"}
    assert scan_record(at)["paper"] == "kodak-royal"
    assert set(out_papers().values()) == {"kodak-royal"}
    keep("look", "--frame", "1", "--emulsion", "generic-neg")
    assert set(papers().values()) == {""}
    assert scan_record(at)["paper"] == ""


def test_rm_deletes_the_scans_folder_and_nothing_else(
        tools, scanned, tmp_path):
    folder, at = library_copy(scanned, tmp_path)
    files = len([p for p in at.rglob("*") if p.is_file()])
    r = qx_offline(tools, folder, "--json", "rm", at.name, config=tmp_path)
    assert r.returncode == 0, r.stderr
    assert json_lines(r.stdout) == [{"event": "deleted", "id": at.name,
                                     "files": files}]
    assert not at.exists() and (folder / "library.json").exists()
    assert list((folder / "scans").iterdir()) == []
    r = qx_offline(tools, folder, "rm", at.name, config=tmp_path)
    assert r.returncode == EXIT_FAILED and "not in the library" in r.stderr
    r = qx_offline(tools, folder, "rm", "..", config=tmp_path)
    assert r.returncode == EXIT_FAILED and "not a scan's name" in r.stderr


def test_ls_gives_each_preview_its_line_and_its_own_files(
        tools, scanned, tmp_path):
    folder, at = library_copy(scanned, tmp_path, "mixed")
    (at / "raw" / "stray.dng").write_bytes(b"")
    r = qx_offline(tools, folder, "--json", "ls", config=tmp_path)
    library, first, second = json_lines(r.stdout)
    assert library["scans"] == 1
    assert (first["id"], second["id"]) == (at.name, at.name + ".preview2")
    assert "raw/stray.dng" in first["unknown"]
    assert "2_07" not in first["unknown"] and second["unknown"] == ""
    assert [t["label"] for t in second["tiles"]] == ["07"]


def test_the_frame_picks_the_preview_and_only_its_files_change(
        tools, scanned, tmp_path):
    folder, at = library_copy(scanned, tmp_path, "mixed")
    before = files_and_their_bytes(at)
    r = qx_offline(tools, folder, "print", at.name, "--frame", "7",
                   "--rotate", "90", config=tmp_path)
    assert r.returncode == 0, r.stderr
    after = files_and_their_bytes(at)
    assert {p for p in after if after[p] != before.get(p)} == {
        "preview2.json", "out/2_07-2.jpg", "out/thumbs/2_07.jpg"}
    assert set(before) <= set(after)
    [seven] = scan_record(at, "preview2.json")["frames"]
    assert (seven["rotate"], seven["out"]["file"]) == (90, "out/2_07-2.jpg")
    r = qx_offline(tools, folder, "look", at.name, "--frame", "7",
                   "--clicks", "0,1,0,0", config=tmp_path)
    assert r.returncode == 0, r.stderr
    [seven] = scan_record(at, "preview2.json")["frames"]
    assert seven["cmyd"] == [0, 1, 0, 0]
    assert (at / "scan.json").read_bytes() == before["scan.json"]


def test_a_frame_no_preview_has_is_refused_by_its_folder(
        tools, scanned, tmp_path):
    folder, at = library_copy(scanned, tmp_path, "mixed")
    for name, n in ((at.name, 13), (at.name + ".preview2", 2)):
        for command in ("render", "print", "look"):
            r = qx_offline(tools, folder, command, name, "--frame", str(n),
                           config=tmp_path)
            assert r.returncode == EXIT_FAILED
            assert "scan %s: no frame %d\n" % (name, n) in r.stderr, r.stderr


def test_render_and_print_without_a_frame_go_through_every_preview(
        tools, scanned, tmp_path):
    folder, at = library_copy(scanned, tmp_path, "mixed")
    for jpeg in ("out/01.jpg", "out/2_07.jpg"):
        (at / jpeg).unlink()

    def rendered(command):
        r = qx_offline(tools, folder, "--json", command, at.name,
                       config=tmp_path)
        assert r.returncode == 0, r.stderr
        return [(e["id"], e["rendered"]) for e in json_lines(r.stdout)
                if e["event"] == "rendered"]
    assert rendered("render") == [(at.name, 1), (at.name + ".preview2", 1)]
    assert (at / "out/01.jpg").exists() and (at / "out/2_07.jpg").exists()
    assert rendered("print") == [(at.name, 2), (at.name + ".preview2", 1)]


def test_a_preview_id_names_only_that_preview(tools, scanned, tmp_path):
    folder, at = library_copy(scanned, tmp_path, "mixed")
    r = qx_offline(tools, folder, "--json", "print", at.name + ".preview2",
                   config=tmp_path)
    assert r.returncode == 0, r.stderr
    assert [e["id"] for e in json_lines(r.stdout)
            if e["event"] == "rendered"] == [at.name + ".preview2"]
    r = qx_offline(tools, folder, "render", at.name + ".preview5",
                   config=tmp_path)
    assert r.returncode == EXIT_FAILED and "preview5.json" in r.stderr
    r = qx_offline(tools, folder, "render", "gone.preview2", config=tmp_path)
    assert r.returncode == EXIT_FAILED and "not in the library" in r.stderr


@pytest.mark.parametrize("broken, frame", [("scan.json", "7"),
                                           ("preview2.json", "2")])
def test_a_broken_record_hides_no_other_preview(tools, scanned, tmp_path,
                                                broken, frame):
    folder, at = library_copy(scanned, tmp_path, "mixed")
    (at / broken).write_text("{")
    broken_id = at.name + ("" if broken == "scan.json" else ".preview2")
    r = qx_offline(tools, folder, "--json", "ls", config=tmp_path)
    assert r.returncode == 0, r.stderr
    states = {e["id"]: e["state"] for e in json_lines(r.stdout)
              if e["event"] == "scan"}
    assert states == {at.name: "ok", at.name + ".preview2": "ok",
                      broken_id: "broken"}
    says_broken = "scan %s: broken: %s is not JSON" % (broken_id, broken)
    for command in (["render", at.name, "--frame", frame],
                    ["print", at.name, "--frame", frame],
                    ["look", at.name, "--frame", frame]):
        r = qx_offline(tools, folder, *command, config=tmp_path)
        assert r.returncode == 0, (command, r.stderr)
        assert says_broken in r.stderr, (command, r.stderr)
    for command in ("render", "print"):
        r = qx_offline(tools, folder, "--json", command, at.name,
                       config=tmp_path)
        assert r.returncode == EXIT_FAILED and says_broken in r.stderr
        assert [e["id"] for e in json_lines(r.stdout)
                if e["event"] == "rendered"] == [
            i for i in (at.name, at.name + ".preview2") if i != broken_id]
    assert (at / broken).read_text() == "{"


def test_a_record_that_cannot_be_read_is_shown_as_broken(
        tools, scanned, tmp_path):
    folder, at = library_copy(scanned, tmp_path, "mixed")
    (at / "preview2.json").unlink()
    (at / "preview2.json").mkdir()
    (folder / "scans" / "empty").mkdir()
    r = qx_offline(tools, folder, "--json", "ls", config=tmp_path)
    assert r.returncode == 0, r.stderr
    library, *scans = json_lines(r.stdout)
    assert library["scans"] == 2
    assert [(e["id"], e["folder"], e["state"]) for e in scans] == [
        ("empty", "empty", "broken"), (at.name, at.name, "ok"),
        (at.name + ".preview2", at.name, "broken")]


def test_a_folder_named_like_a_preview_wins_over_the_preview(
        tools, scanned, tmp_path):
    folder, at = library_copy(scanned, tmp_path, "mixed")
    twin = at.with_name(at.name + ".preview2")
    twin.mkdir()
    r = qx_offline(tools, folder, "print", twin.name, config=tmp_path)
    assert r.returncode == EXIT_FAILED and "no scan.json" in r.stderr
    r = qx_offline(tools, folder, "rm", twin.name, config=tmp_path)
    assert r.returncode == 0, r.stderr
    assert not twin.exists() and (at / "preview2.json").exists()


FILE_NAME_BYTES_MAX = 255


def test_a_long_folder_name_is_read_whole_or_refused(
        tools, scanned, tmp_path):
    folder, at = library_copy(scanned, tmp_path, "mixed")
    long = at.rename(at.with_name("a" * FILE_NAME_BYTES_MAX))
    r = qx_offline(tools, folder, "--json", "ls", config=tmp_path)
    assert r.returncode == 0, r.stderr
    assert [(e["id"], e["folder"], e["state"]) for e in json_lines(r.stdout)
            if e["event"] == "scan"] == [
        (long.name, long.name, "ok"),
        (long.name + ".preview2", long.name, "ok")]
    r = qx_offline(tools, folder, "look", long.name, "--frame", "7",
                   config=tmp_path)
    assert r.returncode == 0, r.stderr
    r = qx_offline(tools, folder, "rm", long.name + "b", config=tmp_path)
    assert r.returncode == EXIT_FAILED and long.exists()


NUMBERS_AFTER_THE_FIRST_PREVIEWS = (3, 4)


def renumbered_job(job, first_frame):
    return re.sub(r"\[frame (\d+)\]", lambda m: "[frame %d]" % (
        int(m[1]) + first_frame - 1), job)


def test_develop_writes_a_second_previews_own_frames(tools, scanned,
                                                     tmp_path):
    _, at, _, spools, _ = scanned
    folder, again = library_copy(scanned, tmp_path)
    record = scan_record(again)
    first_frame = len(record["frames"]) + 1
    record["first_frame"] = first_frame
    record["frames"] = [dict(f, n=f["n"] + first_frame - 1, number=None,
                             raw=None, out=None) for f in record["frames"]]
    record["job"] = job_of_the_scanned_frames(record["job"])
    for key in ("job", "detected"):
        record[key] = renumbered_job(record[key], first_frame)
    record["proxy"] = "raw/preview2.dng"
    (again / "preview2.json").write_text(json.dumps(record))
    beside = tmp_path / "spool" / (at.name + ".preview2")
    shutil.copytree(spools, beside)
    [window] = beside.glob("w*@*.rec")
    window = window.rename(window.with_name(window.name.replace(
        "w01.02", "w%02d.%02d" % (first_frame, first_frame + 1))))
    before = files_and_their_bytes(again)
    r = qx_offline(tools, folder, "develop", str(window), config=tmp_path)
    assert r.returncode == 0, r.stderr
    after = files_and_their_bytes(again)
    assert set(after) - set(before) == {
        pattern % number for number in NUMBERS_AFTER_THE_FIRST_PREVIEWS
        for pattern in ("raw/2_%02d.dng", "out/2_%02d.jpg",
                        "out/thumbs/2_%02d.jpg")}
    assert {p for p in before if before[p] != after[p]} == {"preview2.json"}
    for n, number in zip(SCANNED_FRAMES, NUMBERS_AFTER_THE_FIRST_PREVIEWS):
        assert dng_pixels(after["raw/2_%02d.dng" % number]) \
            == dng_pixels(after["raw/1_%02d.dng" % n])


def test_a_second_scan_leaves_the_first_folder_alone(tools, film, tmp_path):
    r, folder = scan_previewed(tools, film, tmp_path)
    assert r.returncode == 0, r.stderr
    [first] = (folder / "scans").iterdir()
    before = files_and_their_bytes(first)
    r = qx(tools, film, *SCAN_OPTIONS, "--library", str(folder),
           config=tmp_path, env={"XDG_CACHE_HOME": str(tmp_path / "cache")})
    assert r.returncode == 0, r.stderr
    assert len(list((folder / "scans").iterdir())) == 2
    assert files_and_their_bytes(first) == before


def test_rm_refuses_a_preview_and_deletes_nothing(tools, scanned, tmp_path):
    folder, at = library_copy(scanned, tmp_path, "mixed")
    before = sorted(at.rglob("*"))
    r = qx_offline(tools, folder, "rm", at.name + ".preview2",
                   config=tmp_path)
    assert r.returncode == EXIT_FAILED and "a preview, not a folder" in r.stderr
    assert "%s.preview2: a preview, not a folder: qx rm %s deletes the " \
        "whole folder" % (at.name, at.name) in r.stderr
    assert sorted(at.rglob("*")) == before


def test_rm_follows_no_link_out_of_the_scans_folder(tools, scanned,
                                                    tmp_path):
    folder, at = library_copy(scanned, tmp_path, "mixed")
    outside = tmp_path / "outside"
    outside.mkdir()
    (outside / "kept.dng").write_bytes(b"kept")
    (folder / "scans" / "link").symlink_to(outside)
    (at / "raw" / "link").symlink_to(outside)
    for name in ("link", "", ".", "..", "../scans/" + at.name, at.name + "/",
                 str(outside)):
        r = qx_offline(tools, folder, "rm", name, config=tmp_path)
        assert r.returncode == EXIT_FAILED, (name, r.stderr)
    assert (at / "scan.json").exists()
    r = qx_offline(tools, folder, "rm", at.name, config=tmp_path)
    assert r.returncode == 0, r.stderr
    assert not at.exists()
    assert (outside / "kept.dng").read_bytes() == b"kept"


def test_look_turns_noise_reduction_and_resets_as_the_editor_does(
        tools, scanned, tmp_path):
    folder, at = library_copy(scanned, tmp_path)

    def frame_two():
        return [f for f in scan_record(at)["frames"] if f["n"] == 2][0]
    r = qx_offline(tools, folder, "look", at.name, "--frame", "2", "--nr",
                   "off", "--dust", "on", "--clicks", "1,0,0,0",
                   "--tone", "0,40,0,-20",
                   config=tmp_path)
    assert r.returncode == 0 and "dust removal: on, noise reduction: off" \
        in r.stdout, r.stderr
    assert (frame_two()["cmyd"], frame_two()["detail"], frame_two()["dust"]) \
        == ([1, 0, 0, 0], {"nr_sensor": 0, "nr_chroma": 0}, True)
    assert frame_two()["tone"] == [0, 40, 0, -20]
    assert "tone blacks,shadows,highlights,whites: 0,40,0,-20" in r.stdout
    r = qx_offline(tools, folder, "look", at.name, "--frame", "2", "--reset",
                   config=tmp_path)
    assert r.returncode == 0 and "noise reduction: on" in r.stdout, r.stderr
    two = frame_two()
    assert (two["cmyd"], two["detail"], two["dust"]) == \
        ([0, 0, 0, 0], {"nr_sensor": 1, "nr_chroma": 2}, True)
    assert two["tone"] == [0, 0, 0, 0]


def test_look_with_only_a_tone_saves_it_or_says_why_not(tools, scanned,
                                                        tmp_path):
    folder, at = library_copy(scanned, tmp_path)

    def tone_of_frame_two():
        return [f["tone"] for f in scan_record(at)["frames"] if f["n"] == 2][0]
    r = qx_offline(tools, folder, "look", at.name, "--frame", "2",
                   "--tone", "5,0,-6,0", config=tmp_path)
    assert r.returncode == 0, r.stderr
    assert tone_of_frame_two() == [5, 0, -6, 0]
    r = qx_offline(tools, folder, "look", at.name, "--frame", "2",
                   "--tone", "0,101,0,0", config=tmp_path)
    assert r.returncode == EXIT_FAILED
    assert "tone: shadows 101 is out of range (-100..100)" in r.stderr
    assert tone_of_frame_two() == [5, 0, -6, 0]


def test_dust_without_wgpu_native_says_why_and_changes_nothing(
        tools, scanned, tmp_path):
    folder, at = library_copy(scanned, tmp_path)
    before = scan_record(at)
    r = qx_offline(tools, folder, "dust", at.name, config=tmp_path)
    assert r.returncode == EXIT_FAILED, r.stderr
    assert "dust removal needs the GPU and this qx was built without " \
        "wgpu-native" in r.stderr
    assert scan_record(at) == before


def test_qx_drives_the_dust_gpu_seam_as_the_page_did(tools):
    r = run_make("-C", CLI, "test/qx_cli_dust_trace")
    assert r.returncode == 0, r.stdout + r.stderr
    r = subprocess.run([str(CLI / "test" / "qx_cli_dust_trace"),
                        str(ROOT / "quixote" / "www" / "dust.bin")],
                       capture_output=True, text=True, timeout=60)
    assert r.returncode == 0, r.stderr
    assert json.loads(r.stdout) == {
        "trace": OLD_DUST_JS_GPU_TRACE_SHA256,
        "created": OLD_DUST_JS_GPU_BUFFERS_SHA256, "submits": 24, "binds": 84}


def rm_while_the_queue_holds(tools, folder, name, tasks, config):
    body = json.dumps({"tasks": tasks}).encode()

    class Tasks(http.server.BaseHTTPRequestHandler):
        def do_GET(self):
            self.send_response(200)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)

        def log_message(self, *args):
            pass
    with http.server.ThreadingHTTPServer(("127.0.0.1", 0), Tasks) as server:
        threading.Thread(target=server.serve_forever, args=(0.01,),
                         daemon=True).start()
        r = subprocess.run(
            [str(tools[1]), "--sancho",
             "http://127.0.0.1:%d" % server.server_port, "--no-tls",
             "--library", str(folder), "rm", name],
            capture_output=True, text=True, timeout=30,
            env=environment(config))
        server.shutdown()
    return r


def test_rm_is_refused_while_a_task_scans_the_scan(tools, tmp_path):
    r = rm_while_the_queue_holds(tools, tmp_path / "library", "s", [
        {"id": 1, "strip": "other", "kind": "scan", "state": "running"},
        {"id": 2, "strip": "s", "kind": "preview", "state": "done"},
        {"id": 3, "strip": "s", "state": "queued"}], tmp_path)
    assert r.returncode == EXIT_FAILED
    assert "qx: delete s: s has a  queued: stop it first\n" == r.stderr


def test_rm_is_refused_while_a_task_scans_any_preview_of_the_folder(
        tools, scanned, tmp_path):
    folder, at = library_copy(scanned, tmp_path, "mixed")
    (folder / "scans" / (at.name + ".preview9")).mkdir()
    before = files_and_their_bytes(at)

    def rm(strip, state):
        return rm_while_the_queue_holds(tools, folder, at.name, [
            {"id": 1, "strip": "other.preview1", "kind": "scan",
             "state": "running"},
            {"id": 2, "strip": strip, "kind": "preview", "state": state}],
            tmp_path)
    for strip in (at.name, at.name + ".preview2", at.name + ".preview3"):
        r = rm(strip, "running")
        assert r.returncode == EXIT_FAILED
        assert "%s has a preview running: stop it first" % strip in r.stderr
    assert files_and_their_bytes(at) == before
    r = rm(at.name + ".preview9", "running")
    assert r.returncode == 0, r.stderr
    assert not at.exists()


LOWEST_PPI_OF_A_SLOWED_SCAN = "2450"


def one_frame_scan(tools, tmp_path, server_env, *args, untested="",
                   frame=SHORTEST_FRAME):
    s = Server(tools[0], tmp_path, alive_ms=ALIVE_MS_LONGER_THAN_A_PREVIEW,
               env=dict({"FTIO_FAKE_FILM": "strip"}, **server_env))
    s.wait_for(lambda: has_the_first_open_sent_its_inquiry(s))
    folder = library(tools, tmp_path)
    r = qx(tools, s, "--json", "scan", "--frames", str(frame),
           "--emulsion", "generic-neg", "--ppi", "1000", "--library",
           str(folder), *args, config=tmp_path,
           env={"XDG_CACHE_HOME": str(tmp_path / "cache"),
                "QX_UNTESTED": untested})
    return s, r, folder


def test_a_scan_repairs_the_scan_servers_stored_pixels(tools, tmp_path):
    np = pytest.importorskip("numpy")
    faulty_ccd_pixels = range(4000, 4480, 12)

    def scanned_dng_and_jpeg(name, faulty_txt):
        (tmp_path / name).mkdir()
        (tmp_path / name / "faulty.txt").write_text(faulty_txt)
        s, r, folder = one_frame_scan(tools, tmp_path / name, {}, frame=1)
        s.close()
        assert r.returncode == 0, r.stderr
        [dng] = folder.glob("scans/*/raw/1_01.dng")
        [jpeg] = folder.glob("scans/*/out/1_01.jpg")
        width, height, samples = dng_pixels(dng.read_bytes())
        return (np.frombuffer(samples, "<u2").reshape(height, width, 3)
                .astype(int), jpeg.read_bytes())
    dng_without, jpeg_without = scanned_dng_and_jpeg("without", "")
    dng, jpeg = scanned_dng_and_jpeg(
        "stored", "".join("%d g\n" % p for p in faulty_ccd_pixels))
    changed = (dng != dng_without).any(axis=0)
    changed_columns = np.flatnonzero(changed[:, 1])
    assert not changed[:, [0, 2]].any()
    columns = changed_columns[0] + np.arange(0, 480, 12)
    assert len(changed_columns) >= len(columns) / 2
    assert set(changed_columns) <= set(columns)
    green = dng[:, :, 1]
    neighbours_mix = (green[:, columns - 1] + green[:, columns + 1]) / 2
    assert np.abs(green[:, columns] - neighbours_mix).max() <= 1
    assert jpeg != jpeg_without


def test_a_slowed_scan_says_nothing_of_dmax_or_its_unclipped_white(
        tools, tmp_path):
    s, scan, folder = one_frame_scan(tools, tmp_path,
                                     {"FTIO_FAKE_DARK_NOISE": "1"},
                                     "--ppi", LOWEST_PPI_OF_A_SLOWED_SCAN)
    s.close()
    assert scan.returncode == 0, scan.stderr
    said = (scan.stderr + scan.stdout).lower()
    assert "dmax" not in said and "white" not in said
    only_the_previews = [line for line in (
        s.cwd / "dmax.txt").read_text().splitlines() if line[:1].isdigit()]
    assert len(only_the_previews) == 1, only_the_previews
    assert list(folder.glob("scans/*/raw/1_01.dng"))


def test_a_scan_puts_dmax_and_a_scan_again_redoes_it(
        tools, ftdev, tmp_path):
    s, scan, folder = one_frame_scan(tools, tmp_path,
                                     {"FTIO_FAKE_DARK_NOISE": "1"},
                                     "--keep-spool")
    try:
        assert scan.returncode == 0, scan.stderr
        assert "Dmax not measured" not in scan.stderr
        [made] = (folder / "scans").iterdir()
        spools = spools_of(tmp_path, made.name)
        [window] = spools.glob("w*@*.rec")
        assert re.search(rb"(?m)^bin=1$", b"".join(
            body for kind, body in spooled_records(window) if kind == HEADER))
        assert_qx_wrote_each_frame_as_ftdev_does(
            ftdev, tmp_path, made, json_lines(scan.stdout), spools,
            ledger_as_viewer(s), [SHORTEST_FRAME])
        _, again = library_copy_without_its_frames(made, tmp_path / "again")
        assert_develop_writes_the_scans_files_again(
            tools, made, again, window, 1, tmp_path)
        known = []
        for spool in (*spools.glob("strip@*.rec"), *spools.glob("w*@*.rec")):
            spool_as_files(spool, tmp_path / spool.stem)
            r = subprocess.run(
                [str(ftdev), "--dmax-measure",
                 str(tmp_path / spool.stem) + ".raw",
                 time.strftime("%Y-%m-%d"), *known],
                capture_output=True, text=True, timeout=60)
            assert r.returncode == 0, r.stderr
            table = r.stdout
            known = [str(tmp_path / (spool.stem + ".dmax.txt"))]
            Path(known[0]).write_text(table)
        assert (s.cwd / "dmax.txt").read_text() == table
        [first] = [e["id"] for e in json_lines(scan.stdout)
                   if e["event"] == "task" and e["kind"] == "preview"]
        r = qx(tools, s, "--library", str(folder), "rm", made.name,
               config=tmp_path)
        assert r.returncode == 0, r.stderr
        r = qx(tools, s, *SCAN_OPTIONS, "--library", str(folder),
               config=tmp_path,
               env={"XDG_CACHE_HOME": str(tmp_path / "cache")})
        assert r.returncode == 0, r.stderr
        assert "ended task %d deleted to scan it again" % first in r.stderr
    finally:
        s.close()


def test_a_probe_sweeps_then_focuses_and_records_the_focus(tools, tmp_path):
    s, r, folder = one_frame_scan(tools, tmp_path,
                                  {"FTIO_FAKE_FOCUS_STEPS": "4000"},
                                  "--probe-focus", untested="probe-focus")
    try:
        assert r.returncode == 0, r.stderr
        [task] = [e for e in json_lines(r.stdout) if e["event"] == "task"
                  and e["kind"] == "scan"]
        assert task["probe"] == 1
        assert "focus found" in r.stderr
        [made] = (folder / "scans").iterdir()
        sj = scan_record(made)
        focus = sj["frames"][SHORTEST_FRAME - 1]["focus"]
        assert focus["source"] == "probe"
        assert len(focus["crops"]) == 3
        assert abs(focus["offset"] - 4000) < 1000, focus
        assert isinstance(focus["check"], float)
        [line] = [x for x in sj["focus"].splitlines()
                  if x.startswith("frame %d = " % SHORTEST_FRAME)]
        assert line.split()[5] == str(focus["offset"])
    finally:
        s.close()


SAFE_WINDOW_UM = "5000,5000,2000,1000"
WINDOW_PAST_THE_HOLDERS_WIDTH_UM = "30000,5000,4000,1000"
TIFF_IMAGE_WIDTH = 256


def scan_a_window(tools, s, tmp_path, window, *args, ppi="1000"):
    out = tmp_path / "out"
    out.mkdir(exist_ok=True)
    r = subprocess.run(
        [str(tools[1]), *address_options(s), "--json", "scan", "--window",
         window, "--ppi", ppi, "--holder", "24x217", *args],
        capture_output=True, text=True, timeout=30, cwd=out,
        env=dict(environment(tmp_path), QX_UNTESTED="window",
                 XDG_CACHE_HOME=str(tmp_path / "cache")))
    return r, out


def test_scan_window_writes_its_spool_and_its_dng(tools, tmp_path):
    s = Server(tools[0], tmp_path, alive_ms=ALIVE_MS_LONGER_THAN_A_PREVIEW,
               env={"FTIO_FAKE_FILM": "strip"})
    try:
        s.wait_for(lambda: has_the_first_open_sent_its_inquiry(s))
        r, out = scan_a_window(tools, s, tmp_path, SAFE_WINDOW_UM,
                               "--keep-spool")
        assert r.returncode == 0, r.stderr
        events = json_lines(r.stdout)
        [task] = [e for e in events if e["event"] == "task"]
        [written] = [e for e in events if e["event"] == "written"]
        assert written["file"] == task["name"] + ".dng"
        [spool] = (tmp_path / "cache" / "qx" / "spool" / "window").glob(
            "%s@*.%d.rec" % (task["name"], task["id"]))
        records = spooled_records(spool)
        assert {HEADER, CAL, IMAGE, END} <= {k for k, _ in records}
        header = dict(line.split("=", 1) for line in
                      records[0][1].decode().splitlines() if "=" in line)
        assert header["ppi"] == "1000"
        dng = (out / written["file"]).read_bytes()
        assert dng[:4] == b"II*\0"
        ifd = struct.unpack_from("<I", dng, 4)[0]
        widths = [struct.unpack_from("<HHII", dng, ifd + 2 + 12 * at)[3]
                  for at in range(struct.unpack_from("<H", dng, ifd)[0])
                  if struct.unpack_from("<H", dng, ifd + 2 + 12 * at)[0] ==
                  TIFF_IMAGE_WIDTH]
        assert widths == [int(header["px"])]
        assert [(t["id"], t["result"]) for t in ledger_as_viewer(s)] == \
            [(task["id"], "done")]
    finally:
        s.close()


FLICKERING_CCD_PIXEL = 2600
FIRST_WINDOW_PIXELS_CCD_PIXEL = 143
GREEN = 1
DARK_HISTORY_BYTES_BEFORE_THE_TABLE = 26


def sightings_kept(s):
    code, history = s.req("GET", "/api/darklevels", raw=True)
    if code == 404:
        return None
    assert (code, history[:4]) == (200, b"DKH1")
    at = DARK_HISTORY_BYTES_BEFORE_THE_TABLE
    for _ in range(3):
        at += 1 + 2 * history[at]
    strays = struct.iter_unpack("<BBHhh",
                                history[at + 1:at + 1 + 8 * history[at]])
    return {(pixel + FIRST_WINDOW_PIXELS_CCD_PIXEL, channel): sightings
            for channel, sightings, pixel, _, _ in strays}


def test_every_scan_of_qx_has_its_dark_lines_checked(tools, tmp_path):
    s, r, _ = one_frame_scan(
        tools, tmp_path, {"FTIO_FAKE_SCANNER_ID": "AB12345678",
                          "FTIO_FAKE_FLICKERING_CCD_PIXEL":
                              str(FLICKERING_CCD_PIXEL)},
        "--ppi", LOWEST_PPI_OF_A_SLOWED_SCAN)
    try:
        assert r.returncode == 0, r.stderr
        s.claim()
        assert sightings_kept(s) == {(FLICKERING_CCD_PIXEL, GREEN): 1}
        s.req("DELETE", "/api/session")
        r, out = scan_a_window(tools, s, tmp_path, SAFE_WINDOW_UM)
        assert r.returncode == 0, r.stderr
        for written in out.glob("window-*.dng"):
            written.unlink()
        s.claim()
        assert sightings_kept(s) == {(FLICKERING_CCD_PIXEL, GREEN): 1}
        s.req("DELETE", "/api/session")
        r, _ = scan_a_window(tools, s, tmp_path, SAFE_WINDOW_UM, "--bin", "1",
                             ppi="3460")
        assert r.returncode == 0, r.stderr
        s.claim()
        assert sightings_kept(s) == {(FLICKERING_CCD_PIXEL, GREEN): 2}
        assert s.req("GET", "/api/faulty.txt", raw=True)[0] == 404
    finally:
        s.close()


def test_qx_leaves_out_the_light_measured_on_another_scanner(tools, tmp_path):
    another_scanners = "6200 185 53 330 340 350 14000 14100 14200 5 5 5 -\n"
    (tmp_path / "dmax.txt").write_text(
        another_scanners + "# scanner ZZ00000001\n")
    s, r, _ = one_frame_scan(tools, tmp_path,
                             {"FTIO_FAKE_SCANNER_ID": "AB12345678",
                              "FTIO_FAKE_DARK_NOISE": "1"})
    s.close()
    assert r.returncode == 0, r.stderr
    *rows, mark = [line for line in
                   (tmp_path / "dmax.txt").read_text().splitlines()
                   if line[:1].isdigit() or line.startswith("# scanner ")]
    assert mark == "# scanner AB12345678"
    assert rows and not [row for row in rows if row.startswith("6200 ")]


def test_scan_window_refused_as_unsafe_says_why(tools, srv, tmp_path):
    r, out = scan_a_window(tools, srv, tmp_path,
                           WINDOW_PAST_THE_HOLDERS_WIDTH_UM)
    assert r.returncode == EXIT_FAILED
    assert "qx: the scan server refused the window: window: x+w 34000 um " \
        "past 24x217's 32000 um" in r.stderr, r.stderr
    assert not list(out.iterdir())
    assert ledger_as_viewer(srv) == []


@pytest.fixture(scope="module")
def qx_knowing_the_synthetic_microcode(tools):
    r = run_make("-C", CLI, "test/qx_on_the_synthetic_microcode_list")
    assert r.returncode == 0, r.stdout + r.stderr
    return CLI / "test" / "qx_on_the_synthetic_microcode_list"


def microcode_state(s):
    code, body = s.req("GET", "/setup/microcode", token="")
    assert code == 200
    return body


def test_microcode_status_and_send_check_and_post_as_the_page_does(
        tools, qx_knowing_the_synthetic_microcode, tmp_path):
    image = tmp_path / "MICROCOD.3XX"
    image.write_bytes(SYNTHETIC_MICROCODE_ON_THE_FAKES_LIST)
    short = tmp_path / "short.bin"
    short.write_bytes(SYNTHETIC_MICROCODE_ON_THE_FAKES_LIST[:-1])
    s = fake(tools[0], tmp_path, devs="loader-up")
    try:
        s.wait_for(lambda: microcode_state(s)["state"] == "failed")
        r = qx(tools, s, "--json", "microcode", "status", config=tmp_path)
        assert r.returncode == 0, r.stderr
        assert json_lines(r.stdout) == [{
            "event": "microcode", "scanner": "loader", "state": "failed",
            "stored": None, "needed": True, "outcome": "failed",
            "version": "none stored", "step": "the last upload failed: no "
            "microcode to upload: none stored (pick MICROCOD.3XX on the "
            "page). Pick the file again to retry."}]
        sending = {"QX_UNTESTED": "microcode-send"}
        r = qx(tools, s, "microcode", "send", str(short), config=tmp_path,
               env=sending)
        assert r.returncode == EXIT_FAILED
        assert "qx: short.bin is 65535 bytes, not 65536 (sha256 " in r.stderr
        r = qx(tools, s, "microcode", "send", str(image), config=tmp_path,
               env=sending)
        assert r.returncode == EXIT_FAILED
        assert "qx: MICROCOD.3XX is not a microcode this page knows " \
            "(sha256 %s): not sent" % hashlib.sha256(
                SYNTHETIC_MICROCODE_ON_THE_FAKES_LIST).hexdigest() in r.stderr
        assert "in control" not in r.stderr
        assert microcode_state(s)["stored"] is None
        r = subprocess.run(
            [str(qx_knowing_the_synthetic_microcode), *address_options(s),
             "--json", "microcode", "send", str(image)],
            capture_output=True, text=True, timeout=60,
            env=dict(environment(tmp_path), **sending))
        assert r.returncode == 0, r.stderr
        assert json_lines(r.stdout) == [{
            "event": "microcode", "outcome": "runs",
            "text": "the microcode runs: synthetic (tests only)"}]
        assert "control released" in r.stderr
        state = microcode_state(s)
        assert (state["scanner"], state["stored"]["version"]) == (
            "microcode", "synthetic (tests only)")
    finally:
        s.close()


RADIO_BUSY_AT_THE_FIRST_LOOK_ONLY_MS = 300


@pytest.fixture
def srv_with_a_quick_radio(tools, tmp_path):
    with fake(tools[0], tmp_path, env={
            "FTWEBD_SIMULATED_RADIO_TAKES_MS":
                str(RADIO_BUSY_AT_THE_FIRST_LOOK_ONLY_MS)}) as s:
        yield s


def setup_wifi(tools, s, *args, config):
    return subprocess.run(
        [str(tools[1]), "--sancho", "http://127.0.0.1:%d" % s.port, *args],
        capture_output=True, text=True, timeout=30,
        env=dict(environment(config), QX_UNTESTED="setup-wifi"),
        stdin=subprocess.DEVNULL)


def test_setup_wifi_lists_joins_and_hands_off_as_the_portal_does(
        tools, srv_with_a_quick_radio, tmp_path):
    srv = srv_with_a_quick_radio
    r = setup_wifi(tools, srv, "--json", "setup", "wifi", config=tmp_path)
    assert r.returncode == 0, r.stderr
    networks = json_lines(r.stdout)
    assert {n["event"] for n in networks} == {"network"}
    assert {"Home", "Neighbour 5G"} <= {n["ssid"] for n in networks}
    password = tmp_path / "password"
    password.write_text("wrong-and-long\n")
    r = setup_wifi(tools, srv, "setup", "wifi", "--ssid", "Home",
                   "--password-file", str(password), config=tmp_path)
    assert r.returncode == EXIT_FAILED
    assert 'qx: joining "Home" failed: password' in r.stderr
    password.write_text("a fine long passphrase\n")
    r = setup_wifi(tools, srv, "--json", "setup", "wifi", "--ssid", "Home",
                   "--password-file", str(password), config=tmp_path)
    assert r.returncode == 0, r.stderr
    [joined] = json_lines(r.stdout)
    assert re.fullmatch(r"https://[0-9.]+/", joined["url"])
    assert joined["fingerprint"] == "5ac0de00" * 8
    assert re.fullmatch(r"[0-9a-f]{32,}", joined["pairing"])
    assert joined["page"] == joined["url"] + "#pair=" + joined["pairing"]
    assert "--sancho %s --fingerprint %s status" % (
        joined["url"], joined["fingerprint"]) in r.stderr
    assert "passphrase" not in r.stdout + r.stderr + srv.output()
    assert 'setup joins "Home"' in srv.output()


SCAN_LOG_GOLDEN = bytes.fromhex(
    "76646c6f6700010a020701ccf6b1baaa34010a666f6375732e63726f7001056672616d"
    "6501066f6666736574010973686172706e65737303050003010203100f00008203850404"
    "f46e2c280ccac43f010c666f6375732e63686f73656e030404020102110780050102820361"
    "020702a08db2baaa34010d6672616d652e6465636964656401056672616d650102746f0102"
    "6f6b030500030102030109636f6e6669726d656410081301030282050402")
SCAN_LOG_GOLDEN_JSON_LINES = (
    '{"id":"1.1","t":1798103137100,"topic":"focus.crop","frame":2,'
    '"offset":-259,"sharpness":0.162416}\n'
    '{"id":"1.2","t":1798103137420,"topic":"focus.chosen","frame":2,'
    '"offset":-49,"cause":["1.1"]}\n'
    '{"id":"2.1","t":1798103139990,"topic":"frame.decided","frame":2,'
    '"to":"confirmed","ok":true,"cause":["1.2"]}\n')


def test_log_prints_a_scan_log_as_json_lines(tools, tmp_path):
    log = tmp_path / "scan.log"
    log.write_bytes(SCAN_LOG_GOLDEN)
    r = subprocess.run([str(tools[1]), "log", str(log)], capture_output=True,
                       text=True, timeout=30, env=environment(tmp_path))
    assert r.returncode == 0, r.stderr
    assert r.stdout == SCAN_LOG_GOLDEN_JSON_LINES


def test_log_prints_up_to_the_last_whole_line_of_a_cut_off_log(
        tools, tmp_path):
    log = tmp_path / "scan.log"
    log.write_bytes(SCAN_LOG_GOLDEN[:-3])
    r = subprocess.run([str(tools[1]), "log", str(log)], capture_output=True,
                       text=True, timeout=30, env=environment(tmp_path))
    assert r.returncode == 0, r.stderr
    assert r.stdout == "".join(
        SCAN_LOG_GOLDEN_JSON_LINES.splitlines(keepends=True)[:2]) + (
        '{"end":"cut_off"}\n')


def qx_log(tools, tmp_path, path):
    return subprocess.run([str(tools[1]), "log", str(path)],
                          capture_output=True, text=True, timeout=30,
                          env=environment(tmp_path))


def test_log_refuses_a_file_that_is_no_log(tools, tmp_path):
    other = tmp_path / "notes.txt"
    other.write_text("not a log at all\n")
    for path, said in ((other, "not a scan log"),
                       (tmp_path / "missing.log", "cannot be read")):
        r = qx_log(tools, tmp_path, path)
        assert r.returncode == EXIT_FAILED, r.stderr
        assert r.stdout == ""
        assert said in r.stderr


def unknown_record(size):
    for length in range(size, 0, -1):
        varint = bytearray()
        n = length
        while True:
            byte = n & 0x7f
            n >>= 7
            varint.append(byte | (0x80 if n else 0))
            if not n:
                break
        if 1 + len(varint) + length == size:
            return b"\x04" + bytes(varint) + bytes(length)
    raise AssertionError(size)


def test_log_reads_a_log_larger_than_its_first_buffer(tools, tmp_path):
    line_count = 20000
    line = bytes([16, 7, 2, 0, 0x81, 6, 1, ord("x"), 2])
    log = tmp_path / "big.log"
    log.write_bytes(SCAN_LOG_GOLDEN + line * line_count)
    assert log.stat().st_size > 2 * 65536
    r = qx_log(tools, tmp_path, log)
    assert r.returncode == 0, r.stderr
    lines = r.stdout.splitlines()
    assert len(lines) == 3 + line_count
    assert "\n".join(lines[:3]) + "\n" == SCAN_LOG_GOLDEN_JSON_LINES
    last = json.loads(lines[-1])
    assert (last["id"], last["to"], last["ok"]) == \
        ("2.%d" % (line_count + 1), "x", True)
    assert [json.loads(l)["id"] for l in lines[3:]] == \
        ["2.%d" % n for n in range(2, line_count + 2)]


def test_log_reads_a_log_of_exactly_its_first_buffer(tools, tmp_path):
    log = tmp_path / "exact.log"
    log.write_bytes(SCAN_LOG_GOLDEN
                    + unknown_record(65536 - len(SCAN_LOG_GOLDEN)))
    assert log.stat().st_size == 65536
    r = qx_log(tools, tmp_path, log)
    assert r.returncode == 0, r.stderr
    assert r.stdout == SCAN_LOG_GOLDEN_JSON_LINES


def test_log_says_a_write_that_failed(tools, tmp_path):
    log = tmp_path / "scan.log"
    log.write_bytes(SCAN_LOG_GOLDEN)
    with open("/dev/full", "wb") as full:
        r = subprocess.run([str(tools[1]), "log", str(log)], stdout=full,
                           stderr=subprocess.PIPE, text=True, timeout=30,
                           env=environment(tmp_path))
    assert r.returncode == EXIT_FAILED
    assert "not written" in r.stderr
