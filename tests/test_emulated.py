# SPDX-License-Identifier: GPL-2.0-or-later
import os
import shutil
import signal
import socket
import struct
import subprocess
import sys
import threading
import time
from pathlib import Path

import pytest

from tests.conftest import run_make
from tests.test_ftwebd import (IMAGE, DataSocket, Server,
                               is_last_record_of_task, preview)

ROOT = Path(__file__).resolve().parent.parent
SRC = ROOT / "sancho" / "posix"
EMULATOR_DIRECTORY = os.environ.get("FLEXEMU_DIR")
EMULATOR_LISTENS_WITHIN_SECONDS = 30
TERMINATE_WITHIN_SECONDS = 10
SET_WINDOW_OPCODE = 0x24
SET_WINDOW_DESCRIPTOR_BYTES = 84
SET_WINDOW_COUNT_IN_CDB_BYTES_6_TO_8 = 0x005400
OPERATION_COMMAND, OPERATION_NOW_MS = 1, 2
OPERATION_SLEEP_MS, OPERATION_BUS_RESET = 3, 4
TO_DEVICE, FROM_DEVICE = 0x80, 0x40
RESIDENT_INQUIRY = b"\x06\x00\x02\x01\x20\x00\x00\x00" + \
    b"Imacon  FlexTight II    M333"
INQUIRY_REPLY_BYTES = 96
WARM_EMULATOR_LISTENS_WITHIN_SECONDS = 180
LOADER_ANSWERS_WITHIN_WALL_SECONDS = 120
MICROCODE_FOUND_WITHIN_WALL_SECONDS = 120
PREVIEW_LINES_WITHIN_WALL_SECONDS = 900
SMOKE_PREVIEW_LINES = 20
MICROCODE = Path(os.environ.get("FLEXEMU_MICROCODE",
                                Path.home() / "fwdecomp" / "MICROCOD.3XX"))
UNDUMPED_BOOT_FLASH_READS_AS_ERASED = ("--undumped-flash", "erased")
NO_IMAGE_TO_UPLOAD = \
    "no microcode to upload: none stored (pick MICROCOD.3XX on the page)"
pytestmark = pytest.mark.skipif(
    shutil.which("make") is None or shutil.which("cc") is None or
    sys.platform == "win32", reason="needs make, a C compiler and POSIX")
needs_emulator = pytest.mark.skipif(
    EMULATOR_DIRECTORY is None or shutil.which("uv") is None,
    reason="set FLEXEMU_DIR to the scanner emulator's checkout (and have uv)")


@pytest.fixture(scope="module")
def binary():
    r = run_make("-C", SRC, "ftwebd_emulated")
    assert r.returncode == 0, r.stdout + r.stderr
    return SRC / "ftwebd_emulated"


@pytest.fixture(scope="module")
def pico_binary():
    r = run_make("-C", SRC, "ftwebd_pico_emulated")
    assert r.returncode == 0, r.stdout + r.stderr
    return SRC / "ftwebd_pico_emulated"


def environment_without_this_virtual_env():
    return {name: value for name, value in os.environ.items()
            if name != "VIRTUAL_ENV"}


class Emulator:

    def __init__(self, cwd, microcode=None, extra=()):
        self.socket_path = Path(cwd) / "scsi.sock"
        self.log_path = Path(cwd) / "emulator.err"
        self.log = open(self.log_path, "wb")
        warm = ["--microcode", str(microcode)] if microcode else []
        listens_within_seconds = WARM_EMULATOR_LISTENS_WITHIN_SECONDS \
            if microcode else EMULATOR_LISTENS_WITHIN_SECONDS
        self.p = subprocess.Popen(
            ["uv", "run", "--project", EMULATOR_DIRECTORY, "python", "-m",
             "flexemu.server", "--socket", str(self.socket_path),
             *UNDUMPED_BOOT_FLASH_READS_AS_ERASED, *warm, *extra],
            cwd=EMULATOR_DIRECTORY, env=environment_without_this_virtual_env(),
            stdout=self.log, stderr=subprocess.STDOUT,
            start_new_session=True)
        started_at = time.time()
        while self.socket_path.exists() is False:
            if self.p.poll() is not None:
                raise RuntimeError("emulator exited: " + self.output())
            if time.time() - started_at > listens_within_seconds:
                raise RuntimeError("emulator did not listen: " + self.output())
            time.sleep(0.05)

    def output(self):
        return self.log_path.read_text(errors="replace")

    def close(self):
        try:
            os.killpg(self.p.pid, signal.SIGTERM)
            self.p.wait(TERMINATE_WITHIN_SECONDS)
        except subprocess.TimeoutExpired:
            os.killpg(self.p.pid, signal.SIGKILL)
            self.p.wait()
        except ProcessLookupError:
            pass
        self.log.close()


@pytest.fixture
def emulator(tmp_path):
    e = Emulator(tmp_path)
    yield e
    e.close()


@pytest.fixture
def warm_emulator(tmp_path):
    if MICROCODE.exists() is False:
        pytest.skip("no MICROCOD.3XX at %s (set FLEXEMU_MICROCODE)" % MICROCODE)
    e = Emulator(tmp_path, microcode=MICROCODE)
    yield e
    e.close()


def microcode_state(s):
    code, body = s.req("GET", "/setup/microcode", token="")
    assert code == 200
    return body


@needs_emulator
def test_ftwebd_emulated_inquiry(binary, emulator, tmp_path):
    s = Server(binary, tmp_path,
               args=("--no-tls", "--state-dir", tmp_path / "state"),
               env={"FTIO_EMU_SOCKET": str(emulator.socket_path)})
    try:
        state = s.wait_for(
            lambda: (lambda body: body["state"] == "failed" and body)(
                microcode_state(s)),
            LOADER_ANSWERS_WITHIN_WALL_SECONDS)
        assert state == {"scanner": "loader", "stored": None,
                         "state": "failed", "error": NO_IMAGE_TO_UPLOAD}, \
            s.output() + emulator.output()
        assert "the scanner is in its loader" in s.output()
        assert "machine stopped" not in emulator.output()
    finally:
        s.close()


PING_THROUGH_QUIET_SCANNER_PHASES_MS = 1000


def emulated_server(binary, emulator, tmp_path):
    return Server(binary, tmp_path,
                  args=("--no-tls", "--state-dir", tmp_path / "state",
                        "--socket-ping-ms", PING_THROUGH_QUIET_SCANNER_PHASES_MS),
                  env={"FTIO_EMU_SOCKET": str(emulator.socket_path)},
                  alive_ms=5000)


def wait_for_the_resident_microcode(s, emulator):
    return s.wait_for(
        lambda: microcode_state(s)["scanner"] == "microcode",
        MICROCODE_FOUND_WITHIN_WALL_SECONDS)


@needs_emulator
def test_ftwebd_emulated_finds_the_warm_scanner(binary, warm_emulator,
                                                tmp_path):
    s = emulated_server(binary, warm_emulator, tmp_path)
    try:
        wait_for_the_resident_microcode(s, warm_emulator)
        assert "FlexTight II" in warm_emulator.output()
        assert "the scanner is in its loader" not in s.output()
        assert "machine stopped" not in warm_emulator.output()
    finally:
        s.close()


def image_records_of_a_preview(s, emulator, wanted):
    tid = s.add(preview(then="wait"))
    data = DataSocket(s)
    assert data.status == 101, data.head
    data.open(tid)
    images = 0
    started_at = time.time()
    while images < wanted:
        assert time.time() - started_at < PREVIEW_LINES_WITHIN_WALL_SECONDS
        record = data.record(PREVIEW_LINES_WITHIN_WALL_SECONDS)
        if record is None or is_last_record_of_task(record):
            break
        data.ack(tid, record[1] + 1)
        images += record[0] == IMAGE
    data.close()
    s.req("DELETE", "/api/tasks/%d" % tid)
    return images


@needs_emulator
@pytest.mark.timeout(PREVIEW_LINES_WITHIN_WALL_SECONDS + 300)
def test_ftwebd_emulated_preview_smoke(binary, warm_emulator, tmp_path):
    s = emulated_server(binary, warm_emulator, tmp_path)
    try:
        s.claim()
        wait_for_the_resident_microcode(s, warm_emulator)
        images = image_records_of_a_preview(s, warm_emulator,
                                            SMOKE_PREVIEW_LINES)
        assert images >= SMOKE_PREVIEW_LINES, \
            s.output()[-3000:] + warm_emulator.output()[-3000:]
    finally:
        s.close()


class IdleEmulatorRecordingFirstSetWindow:
    def __init__(self, cwd):
        self.socket_path = Path(cwd) / "fake.sock"
        self.listener = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        self.listener.bind(str(self.socket_path))
        self.listener.listen(1)
        self.now_ms = 0
        self.set_window_data = None
        self.set_window_seen = threading.Event()
        threading.Thread(target=self.serve, daemon=True).start()

    def exact(self, connection, length_bytes):
        received = b""
        while len(received) < length_bytes:
            chunk = connection.recv(length_bytes - len(received))
            if not chunk:
                raise ConnectionError("client gone")
            received += chunk
        return received

    def answer_command(self, connection):
        cdb = self.exact(connection, self.exact(connection, 1)[0])
        direction, data_bytes = struct.unpack("<BI", self.exact(connection, 5))
        data = self.exact(connection, data_bytes) \
            if direction == TO_DEVICE else b""
        self.exact(connection, 4)
        if cdb[0] == SET_WINDOW_OPCODE and self.set_window_data is None:
            self.set_window_data = data
            self.set_window_seen.set()
        reply = b""
        if direction == FROM_DEVICE:
            reply = bytes(data_bytes)
            if cdb[0] == 0x12:
                reply = (RESIDENT_INQUIRY + bytes(INQUIRY_REPLY_BYTES))[
                    :min(data_bytes, INQUIRY_REPLY_BYTES)]
        result = len(reply) if direction == FROM_DEVICE else len(data)
        connection.sendall(struct.pack("<iBI", result, 0, len(reply)) + reply)

    def answer(self, connection):
        operation = self.exact(connection, 1)[0]
        if operation == OPERATION_COMMAND:
            self.answer_command(connection)
        elif operation == OPERATION_NOW_MS:
            self.now_ms += 1
            connection.sendall(struct.pack("<I", self.now_ms))
        elif operation == OPERATION_SLEEP_MS:
            self.now_ms += struct.unpack("<I", self.exact(connection, 4))[0]
            connection.sendall(b"\x00")
        elif operation == OPERATION_BUS_RESET:
            connection.sendall(b"\x00")

    def serve(self):
        while True:
            try:
                connection, _ = self.listener.accept()
            except OSError:
                return
            with connection:
                try:
                    while True:
                        self.answer(connection)
                except (ConnectionError, OSError):
                    pass

    def close(self):
        self.listener.close()


def test_short_set_window_data_out_is_padded_to_the_cdb_count(binary,
                                                               tmp_path):
    fake = IdleEmulatorRecordingFirstSetWindow(tmp_path)
    s = Server(binary, tmp_path,
               args=("--no-tls", "--state-dir", tmp_path / "state"),
               env={"FTIO_EMU_SOCKET": str(fake.socket_path)}, alive_ms=5000)
    try:
        s.claim()
        s.wait_for(lambda: microcode_state(s)["scanner"] == "microcode", 30)
        s.add(preview(then="wait"))
        assert fake.set_window_seen.wait(30), s.output()[-3000:]
        data = fake.set_window_data
        assert len(data) == SET_WINDOW_COUNT_IN_CDB_BYTES_6_TO_8
        assert data[SET_WINDOW_DESCRIPTOR_BYTES:] == \
            bytes(len(data) - SET_WINDOW_DESCRIPTOR_BYTES)
        assert data[7] == 0x4C
    finally:
        s.close()
        fake.close()


ORPHANED_AFTER_BYTES = 40
DRAINED_BYTES = INQUIRY_REPLY_BYTES - ORPHANED_AFTER_BYTES + 2


@pytest.fixture
def orphaning_warm_emulator(tmp_path):
    if MICROCODE.exists() is False:
        pytest.skip("no MICROCOD.3XX at %s (set FLEXEMU_MICROCODE)" % MICROCODE)
    e = Emulator(tmp_path, microcode=MICROCODE,
                 extra=("--orphan-inquiry-after", str(ORPHANED_AFTER_BYTES)))
    yield e
    e.close()


@needs_emulator
@pytest.mark.timeout(PREVIEW_LINES_WITHIN_WALL_SECONDS + 300)
def test_the_picos_scsi_drains_an_orphaned_transfer_then_previews(
        pico_binary, orphaning_warm_emulator, tmp_path):
    emulator = orphaning_warm_emulator
    assert "INQUIRY orphaned after 40 data-in bytes" in emulator.output()
    s = emulated_server(pico_binary, emulator, tmp_path)
    try:
        s.claim()
        wait_for_the_resident_microcode(s, emulator)
        assert ("scsi: boot check: drained an orphaned transfer: %d bytes, "
                "status 00, phases data-in status message-in"
                % DRAINED_BYTES) in s.output(), s.output()
        images = image_records_of_a_preview(s, emulator, SMOKE_PREVIEW_LINES)
        assert images >= SMOKE_PREVIEW_LINES, \
            s.output()[-3000:] + emulator.output()[-3000:]
        assert "machine stopped" not in emulator.output()
    finally:
        s.close()
