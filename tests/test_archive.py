# SPDX-License-Identifier: GPL-2.0-or-later
"""Archive mode end to end on ftwebd_fake: an archive task's DNG holds
what ftdev's develop gives for the same window's raw + .cal + .faul
(the share's data stream saved as ft's files),
turned (the archive DNG keeps scan order, Orientation 5), within 1 DN;
its tags; a local archive is only <archive>/<dir>/<NN>.dng."""
import struct
import subprocess
import sys
from pathlib import Path

import numpy as np
import pytest

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tests"))
from test_ftdev import read_dng  # noqa: E402
from test_ftwebd import (WINDOW, Server, archive,  # noqa: E402,F401
                         binary, fake, scan_files, scans, share, sock_all,
                         strip)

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
