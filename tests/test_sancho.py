# SPDX-License-Identifier: GPL-2.0-or-later
"""Run Sancho's C tests (sancho/test: the window on the fake scanner,
the queue, the ledger, the session) from pytest."""
import shutil
import subprocess
from pathlib import Path

import pytest

SANCHO = Path(__file__).resolve().parent.parent / "sancho"
needs_cc = pytest.mark.skipif(
    shutil.which("make") is None or shutil.which("cc") is None,
    reason="needs make and a C compiler")


@needs_cc
def test_sancho_unit_tests():
    r = subprocess.run(["make", "-C", str(SANCHO), "test"],
                       capture_output=True, text=True)
    assert r.returncode == 0, r.stdout + r.stderr
