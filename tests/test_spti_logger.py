# SPDX-License-Identifier: GPL-2.0-or-later
import importlib.util
import json
import struct
import sys
from pathlib import Path

import pytest

TOOL_DIR = Path(__file__).parent.parent / "tools/spti_logger"


def load_tool(name):
    spec = importlib.util.spec_from_file_location(name, TOOL_DIR / f"{name}.py")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


sidecar_corr = load_tool("sidecar_corr")
merge_trace = load_tool("merge_trace")

pytestmark = pytest.mark.tools

SCANNER_SRB = "0x190012"


def srb_head(cdb_opcode):
    head = bytearray(44)
    head[20] = cdb_opcode
    return head.hex()


def ioctl_record(pid, seq, ok=1, err=0, cdb_opcode=0x12):
    return {"h": "0x1c", "pid": pid, "seq": seq, "t": 100 + seq,
            "code": SCANNER_SRB, "in_len": 44, "in_head": srb_head(cdb_opcode),
            "ok": ok, "err": err, "out_len": 0, "out_head": ""}


def sidecar_record(pid, seq, when, cand, payload):
    return struct.pack("<IIBBH", pid, seq, when, cand, len(payload)) + payload


def write_trace(d, records, sidecar):
    (d / "flextrace_ioctl.jsonl").write_text(
        "".join(json.dumps(r) + "\n" for r in records))
    (d / "flextrace_bufs.bin").write_bytes(sidecar)


def run(module, monkeypatch, capsys, *argv):
    monkeypatch.setattr(sys, "argv", [module.__name__, *argv])
    module.main()
    return capsys.readouterr().out


def test_sidecar_corr_pairs_payloads_by_pid_and_seq_across_two_processes(
        tmp_path, monkeypatch, capsys):
    write_trace(tmp_path,
                [ioctl_record(100, 7), ioctl_record(200, 7)],
                sidecar_record(100, 7, 1, 0x60, b"Imacon")
                + sidecar_record(200, 7, 1, 0x60, b"Flextight"))
    out = run(sidecar_corr, monkeypatch, capsys, str(tmp_path)).splitlines()
    assert out == [
        "pid=100 seq=7 cdb=12 ok=1 err=0 out_len=0 out_head=",
        f"  when=1 cand=0x60 len=6 {b'Imacon'.hex()}",
        "pid=200 seq=7 cdb=12 ok=1 err=0 out_len=0 out_head=",
        f"  when=1 cand=0x60 len=9 {b'Flextight'.hex()}",
    ]


def test_sidecar_corr_matches_a_record_without_pid_by_seq_as_old_traces_have(
        tmp_path, monkeypatch, capsys):
    record = ioctl_record(100, 7)
    del record["pid"]
    write_trace(tmp_path, [record], sidecar_record(100, 7, 1, 0x60, b"Imacon"))
    out = run(sidecar_corr, monkeypatch, capsys, str(tmp_path)).splitlines()
    assert out == [
        "pid=None seq=7 cdb=12 ok=1 err=0 out_len=0 out_head=",
        f"  when=1 cand=0x60 len=6 {b'Imacon'.hex()}",
    ]


def test_sidecar_corr_lists_an_overlapped_answer_dumped_at_the_next_srb(
        tmp_path, monkeypatch, capsys):
    pending = ioctl_record(100, 7, ok=0, err=997)
    write_trace(tmp_path, [pending],
                sidecar_record(100, 7, 0, 0x60, b"\x00" * 6)
                + sidecar_record(100, 7, 2, 0x60, b"Imacon"))
    out = run(sidecar_corr, monkeypatch, capsys, str(tmp_path)).splitlines()
    assert out == [
        "pid=100 seq=7 cdb=12 ok=0 err=997 out_len=0 out_head=",
        "  when=0 cand=0x60 len=6 000000000000",
        f"  when=2 cand=0x60 len=6 {b'Imacon'.hex()}",
    ]


def test_sidecar_corr_skips_control_records_that_carry_no_seq(
        tmp_path, monkeypatch, capsys):
    hook_loaded = {"tag": "hook_loaded", "target": "DeviceIoControl",
                   "status": "ok", "prologue": "e9_thunk", "pid": 100}
    write_trace(tmp_path, [hook_loaded, ioctl_record(100, 1)],
                sidecar_record(100, 1, 0, 0x36, b"\x01\x00"))
    out = run(sidecar_corr, monkeypatch, capsys, str(tmp_path)).splitlines()
    assert out == ["pid=100 seq=1 cdb=12 ok=1 err=0 out_len=0 out_head=",
                   "  when=0 cand=0x36 len=2 0100"]


def test_merge_trace_shows_the_error_of_a_failed_call_in_its_own_line(
        tmp_path, monkeypatch, capsys):
    write_trace(tmp_path,
                [ioctl_record(100, 3, ok=0, err=997, cdb_opcode=0xdf),
                 ioctl_record(100, 4, cdb_opcode=0x24)], b"")
    out = run(merge_trace, monkeypatch, capsys, str(tmp_path), "--scsi-only")
    assert out.splitlines() == [
        "[t=103] SCSI pid=100 seq=3 cdb=df(VENDOR_POLL) ok=0 err=997 out_len=0",
        "[t=104] SCSI pid=100 seq=4 cdb=24(STATUS?) ok=1 out_len=0",
    ]


def test_merge_trace_reads_a_trace_from_before_pid_and_err(
        tmp_path, monkeypatch, capsys):
    failed = ioctl_record(100, 3, ok=0, cdb_opcode=0xdf)
    del failed["pid"], failed["err"]
    last_error = {"tag": "lasterr", "seq": 3, "h": "0x1c",
                  "code": SCANNER_SRB, "err": 31}
    write_trace(tmp_path, [last_error, failed], b"")
    out = run(merge_trace, monkeypatch, capsys, str(tmp_path), "--scsi-only")
    assert out.splitlines() == [
        "[t=103] SCSI pid=None seq=3 cdb=df(VENDOR_POLL) ok=0 err=None "
        "out_len=0",
    ]
