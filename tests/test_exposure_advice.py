# SPDX-License-Identifier: GPL-2.0-or-later
import struct
import subprocess
from pathlib import Path

import pytest

from tests.conftest import ROOT, needs_cc, run_make

FTWEB = ROOT / "quixote" / "engine"
PX = 64
LINES = 80
DENSE_LINES = 40
DARK = (300, 310, 320)
SPAN = 3000
DMAX_TXT = ("# scale dark_lines white_lines dark_r dark_g dark_b span_r"
            " span_g span_b sigma_r sigma_g sigma_b taken\n"
            "6300 200 50 300 310 320 3000 3000 3000 3.0 3.0 3.0"
            " 2026-12-05\n")


@pytest.fixture(scope="module")
def ftdev():
    r = run_make("-s", "-C", FTWEB, "ftdev")
    assert r.returncode == 0, r.stdout + r.stderr
    return FTWEB / "ftdev"


def write_u16(path, values):
    Path(path).write_bytes(struct.pack("<%dH" % len(values), *values))


def write_preview_dense_on_top(base):
    calibration = []
    for line in range(250):
        for _ in range(PX):
            for channel in range(3):
                calibration.append(DARK[channel] + (SPAN if line >= 200 else 0))
    write_u16(str(base) + ".cal", calibration)
    image = []
    for line in range(LINES):
        transmittance = 0.0005 if line < DENSE_LINES else 0.5
        for _ in range(PX):
            for channel in range(3):
                image.append(round(DARK[channel] + transmittance * SPAN))
    write_u16(base, image)
    Path(str(base) + ".txt").write_text("px=%d\nppi=525\nbin=12\nx=2\n" % PX)


def advise(ftdev, *args):
    r = subprocess.run([str(ftdev), "--exposure-advice", *map(str, args)],
                       capture_output=True, text=True)
    keys = dict(line.split("=", 1) for line in r.stdout.splitlines())
    return r, keys


@needs_cc
def test_a_dense_preview_asks_for_more_light_a_clear_frame_does_not(
        ftdev, tmp_path):
    table = tmp_path / "dmax.txt"
    table.write_text(DMAX_TXT)
    preview = tmp_path / "pv.raw"
    write_preview_dense_on_top(preview)

    r, whole = advise(ftdev, table, 6300, preview)
    assert r.returncode == 0, r.stderr
    shares = [float(x) for x in whole["share_below_snr_10"].split()]
    assert all(0.4 < share < 0.6 for share in shares)
    assert whole["floor_density"].split() == ["3.000"] * 3
    assert whole["exposure"] == "225"

    r, dense = advise(ftdev, table, 6300, preview, 0, 4, PX, 24)
    assert r.returncode == 0, r.stderr
    assert dense["share_below_snr_10"].split() == ["1.0000"] * 3
    assert dense["exposure"] == "225"

    r, clear = advise(ftdev, table, 6300, preview, 0, 48, PX, 24)
    assert r.returncode == 0, r.stderr
    assert clear["share_below_snr_10"].split() == ["0.0000"] * 3
    assert clear["exposure"] == "100"


@needs_cc
def test_bad_calls_say_why(ftdev, tmp_path):
    table = tmp_path / "dmax.txt"
    table.write_text(DMAX_TXT)
    preview = tmp_path / "pv.raw"
    write_preview_dense_on_top(preview)

    r, _ = advise(ftdev, table, 6300)
    assert r.returncode == 2

    Path(str(preview) + ".cal").unlink()
    r, _ = advise(ftdev, table, 6300, preview)
    assert r.returncode == 1
    assert "cannot read it, its .cal or its .txt" in r.stderr

    write_preview_dense_on_top(preview)
    r, _ = advise(ftdev, table, 6300, preview, PX, 0, 1, 1)
    assert r.returncode == 1
    assert "not inside the preview" in r.stderr
