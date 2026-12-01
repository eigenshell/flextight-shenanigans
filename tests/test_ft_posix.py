# SPDX-License-Identifier: GPL-2.0-or-later
import os
import shutil
import subprocess

import pytest

from tests.conftest import ROOT, needs_cc, run_make

POC = ROOT / "ft"

INQUIRY = "120000006000"
POLL = "df0000000200"
DEVICE_TO_HOST = "40"
DEAD_NODE_INQUIRY_TRIES = 8
FLEXCOLOR_READ_BUFFER_PAGE_BURST = ["3c00d800000000004200", "3c00d800003700000a00",
         "3c00e000040000001600", "3c00e000040000013e00",
         "3c00e000000000040000"]
FLEXCOLOR_END_OF_SCAN_STOP_DESCRIPTOR_TRACE_5_SEQ_64719 = ("000000000000004c00000000" + "00" * 36 +
           "0000000000e600010003e3d7"
           "000f52d600005fb400000002"
           "00001e0000010000000000b4")


@pytest.fixture(scope="module")
def fake():
    if shutil.which("make") is None or shutil.which("cc") is None:
        pytest.skip("needs make and a C compiler")
    r = run_make("-C", POC, "test")
    assert r.returncode == 0, r.stdout + r.stderr
    assert "checks ok" in r.stdout
    return POC / "ft_fake"


def run(fake, tmp_path, *args, devs="micro", handle_log=None):
    log = tmp_path / "cmds.log"
    if log.exists():
        log.unlink()
    env = dict(os.environ, FTIO_FAKE_DEVS=devs, FTIO_FAKE_LOG=str(log))
    if handle_log is not None:
        env["FTIO_FAKE_HANDLE_LOG"] = str(handle_log)
    r = subprocess.run([str(fake), *args], capture_output=True, text=True,
                       env=env, cwd=tmp_path, timeout=30)
    cmds = [l.split() for l in log.read_text().splitlines()] \
        if log.exists() else []
    return r, cmds


def test_inquiry_sends_the_probes_inquiry_then_its_own_and_nothing_else(
        fake, tmp_path):
    r, cmds = run(fake, tmp_path, "inquiry")
    assert r.returncode == 0, r.stderr
    assert "/dev/fake0: Imacon   FlexTight II     M333" in r.stdout
    assert "product: FlexTight II" in r.stdout
    assert "NOTE: loader" not in r.stdout
    assert cmds == [["0", "40", "96", INQUIRY]] * 2


def test_poll(fake, tmp_path):
    r, cmds = run(fake, tmp_path, "poll", "3")
    assert r.returncode == 0, r.stderr
    assert r.stdout.count("0000  idle") == 3
    assert cmds[1:] == [["0", "40", "2", POLL]] * 3


def test_pages(fake, tmp_path):
    r, cmds = run(fake, tmp_path, "pages")
    assert r.returncode == 0, r.stderr
    assert [c[3] for c in cmds[1:]] == FLEXCOLOR_READ_BUFFER_PAGE_BURST
    assert [c[2] for c in cmds[1:]] == ["66", "10", "22", "318", "1024"]
    assert all(c[1] == DEVICE_TO_HOST for c in cmds)
    assert "FaulPixs table (e0/000400, 318 bytes): 00 01 02" in r.stdout


def test_probe_prefers_the_microcode(fake, tmp_path):
    r, cmds = run(fake, tmp_path, "poll", "1",
                  devs="loader,none,foreign,dead,micro")
    assert r.returncode == 0, r.stderr
    assert "loader" not in r.stderr
    probes = [c[0] for c in cmds if c[3] == INQUIRY]
    assert probes == ["0", "2"] + ["3"] * DEAD_NODE_INQUIRY_TRIES + ["4"]
    assert cmds[-1] == ["4", "40", "2", POLL]
    assert "/dev/fake3: no INQUIRY answer, skipping" in r.stdout


def test_device_override(fake, tmp_path):
    r, cmds = run(fake, tmp_path, "--device", "/dev/fake1", "poll", "1",
                  devs="micro,micro")
    assert r.returncode == 0, r.stderr
    assert {c[0] for c in cmds} == {"1"}


def test_version_needs_no_device(fake, tmp_path):
    r, cmds = run(fake, tmp_path, "--version", devs="none")
    assert (r.returncode, r.stdout, r.stderr) == (0, "ft 1.0.0-alpha1\n", "")
    assert cmds == []


def test_without_a_command_ft_prints_its_usage_one_line_at_a_time(
        fake, tmp_path):
    r, cmds = run(fake, tmp_path, devs="none")
    lines = r.stderr.split("\n")
    assert r.returncode == 2
    assert (r.stdout, cmds) == ("", [])
    assert lines[0] == "usage: ft <command> [args]"
    assert ("                     default: every /dev/sgN whose vendor is"
            in lines)
    assert "" in lines[:-1]
    assert lines[-2:] == [
        "until then); move stops before its next step. Nothing new starts.",
        ""]
    assert len(lines) == 63


def test_no_scanner(fake, tmp_path):
    r, cmds = run(fake, tmp_path, "poll", devs="none,foreign")
    assert r.returncode == 1
    assert "no /dev/sgN answered as Imacon" in r.stderr
    assert all(c[3] == INQUIRY for c in cmds)


def test_loader_without_microcode_file_sends_nothing(fake, tmp_path):
    r, cmds = run(fake, tmp_path, "poll", devs="loader")
    assert r.returncode == 1
    assert "no microcode file" in r.stderr
    assert all(c[3] == INQUIRY for c in cmds)


def test_upload_to_the_running_microcode_tells_no_file_problem(
        fake, tmp_path):
    missing = tmp_path / "missing.3xx"
    r, cmds = run(fake, tmp_path, "upload", str(missing), devs="micro")
    assert r.returncode == 1
    assert "device is not the loader" in r.stderr
    assert str(missing) not in r.stdout + r.stderr
    assert all(c[3] == INQUIRY for c in cmds)


def test_upload_to_the_loader_tells_the_fopen_error_after_its_inquiry(
        fake, tmp_path):
    missing = tmp_path / "missing.3xx"
    r, cmds = run(fake, tmp_path, "upload", str(missing), devs="loader")
    assert r.returncode == 1
    assert f"{missing}: No such file or directory\n" in r.stderr
    assert all(c[3] == INQUIRY for c in cmds)


LIVE_TEST_TARGET_WRITE = "3b01000000000000" + "0e00"
LIVE_TEST_TARGET_READ = "3c0040008eee00000400"


def test_live_poke_kept_when_ft_stays_off_the_bus_after_the_write(
        fake, tmp_path):
    r, cmds = run(fake, tmp_path, "live", "poke", "8eee", "11223344",
                  devs="micro-scan")
    assert r.returncode == 0, r.stdout + r.stderr
    assert "(settle 10 ms)" in r.stdout
    assert "read back: same bytes: PASS" in r.stdout
    assert [c[3] for c in cmds[-2:]] == [LIVE_TEST_TARGET_WRITE,
                                         LIVE_TEST_TARGET_READ]


def test_live_poke_lost_when_the_read_back_follows_the_write_at_once(
        fake, tmp_path):
    r, cmds = run(fake, tmp_path, "live", "poke", "8eee", "11223344", "0",
                  devs="micro-scan")
    assert r.returncode == 1
    assert "MISMATCH: write lost or not run yet" in r.stdout


def test_maint_write_runs_and_leaves_the_scanner_idle(fake, tmp_path):
    r, cmds = run(fake, tmp_path, "maint", "mem", "4000:7640", "0102",
                  "--confirm", devs="micro-scan")
    assert r.returncode == 0, r.stdout + r.stderr
    assert "still pending" not in r.stdout
    assert [c[3] for c in cmds[-2:]] == ["3b010000000000000c00", POLL]
def test_upload_that_brings_the_microcode_up_on_another_device_leaves_ft_owning_that_one_closed_once(
        fake, tmp_path):
    microcode = tmp_path / "MICROCOD.3XX"
    microcode.write_bytes(bytes(65536))
    handles = tmp_path / "handles.log"
    r, cmds = run(fake, tmp_path, "--microcode", str(microcode), "poll", "1",
                  devs="loader-gone,micro-late", handle_log=handles)
    assert r.returncode == 0, r.stderr
    assert "microcode running" in r.stderr
    assert cmds[-1] == ["1", "40", "2", POLL]
    events = [line.split() for line in handles.read_text().splitlines()]
    for handle in ("0", "1"):
        assert events.count(["open", handle]) == \
            events.count(["close", handle]) >= 1
    assert events[-1] == ["close", "1"]


def test_stop_sends_end_descriptor_twice(fake, tmp_path):
    r, cmds = run(fake, tmp_path, "stop")
    assert r.returncode == 0, r.stderr
    wins = [c for c in cmds if c[3].startswith("24")]
    assert len(FLEXCOLOR_END_OF_SCAN_STOP_DESCRIPTOR_TRACE_5_SEQ_64719) == 168
    assert wins == [["0", "80", "84", "24000000000000540000",
                     FLEXCOLOR_END_OF_SCAN_STOP_DESCRIPTOR_TRACE_5_SEQ_64719]] * 2


def test_empty_poll_is_not_idle_though_sg_io_leaves_its_buffer_zeroed(
        fake, tmp_path):
    r, cmds = run(fake, tmp_path, "poll", "3", devs="micro-empty")
    assert r.returncode == 1
    assert "poll 0: short reply (underrun)" in r.stdout
    assert "idle" not in r.stdout
    assert cmds[1:] == [["0", "40", "2", POLL]]


LINUX_EMPTY_READEXT_UNDERRUN = b"\xff\xff\xff\xff\xff\xff\x00\x00\x00\x00"


def fake_line_first_byte(line):
    return line & 0x7f


def test_flood_keeps_only_full_lines(fake, tmp_path):
    r, cmds = run(fake, tmp_path, "scan", "preview", "-n", "5", "-h", "0",
                  "-o", "t.raw", devs="micro-scan")
    assert r.returncode == 0, r.stdout + r.stderr
    line_bytes_666_px_rgb_u16 = 3996
    kept_lines = 5
    calibration_lines = 200 + 50
    raw = (tmp_path / "t.raw").read_bytes()
    cal = (tmp_path / "t.raw.cal").read_bytes()
    assert len(raw) == 19980
    assert len(cal) == 999000
    assert LINUX_EMPTY_READEXT_UNDERRUN not in raw + cal
    assert [raw[k * line_bytes_666_px_rgb_u16] for k in range(kept_lines)] == [
        fake_line_first_byte(line)
        for line in range(calibration_lines, calibration_lines + kept_lines)]
    assert [cal[k * line_bytes_666_px_rgb_u16] for k in range(3)] == [0, 1, 2]
    assert "partial" not in r.stdout
    assert "[flood: 10 reads in 0 ms; 5 full, 5 short (50 bytes)]" in r.stdout
    assert "wrote 5 x 3996 B -> t.raw\n" in r.stdout
