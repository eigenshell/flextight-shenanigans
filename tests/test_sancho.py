# SPDX-License-Identifier: GPL-2.0-or-later
"""Run Sancho's C tests (each component's test/: the window on the fake
scanner, the queue, the ledger, the session, the API, the setup and the
update) from pytest."""
import subprocess

from tests.conftest import ROOT, needs_cc

SANCHO = ROOT / "sancho"


@needs_cc
def test_sancho_unit_tests():
    r = subprocess.run(["make", "-C", str(SANCHO), "test"],
                       capture_output=True, text=True)
    assert r.returncode == 0, r.stdout + r.stderr
