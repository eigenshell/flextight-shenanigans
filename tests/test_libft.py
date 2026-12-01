# SPDX-License-Identifier: GPL-2.0-or-later
import shutil
from pathlib import Path

import pytest

from tests.conftest import run_make

LIBFT = Path(__file__).resolve().parent.parent / "libft"
needs_cc = pytest.mark.skipif(
    shutil.which("make") is None or shutil.which("cc") is None,
    reason="needs make and a C compiler")
SUITES_AT_ONCE_LIGHT_ON_MEMORY = 4


@needs_cc
def test_libft_unit_tests():
    r = run_make("-j%d" % SUITES_AT_ONCE_LIGHT_ON_MEMORY, "-C", LIBFT, "test")
    assert r.returncode == 0, r.stdout + r.stderr

