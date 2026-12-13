# SPDX-License-Identifier: GPL-2.0-or-later
import importlib.util
from pathlib import Path

import pytest

spec = importlib.util.spec_from_file_location(
    "develop_time", Path(__file__).parent.parent / "tools/develop_time.py")
develop_time = importlib.util.module_from_spec(spec)
spec.loader.exec_module(develop_time)


def test_a_develop_time_line_parses_with_its_adapter_name_whole():
    assert develop_time.parse_develop_time_line(
        "6300 53.1 4.20 3.90 AMD Radeon Graphics (RADV RAPHAEL_MENDOCINO)\n") == {
        "ppi": 6300, "megapixels": 53.1, "seconds": 4.2, "warm_seconds": 3.9,
        "adapter": "AMD Radeon Graphics (RADV RAPHAEL_MENDOCINO)"}


def test_a_develop_time_line_formats_and_parses_back():
    line = develop_time.format_develop_time_line(1730, 4.0, 0.4567, 0.3, "RAPHAEL")
    assert line == "1730 4.0 0.46 0.30 RAPHAEL"
    assert develop_time.parse_develop_time_line(line)["seconds"] == 0.46


@pytest.mark.parametrize("line", ["", "1730 4.0 0.46", "x 4.0 0.4 0.3 A"])
def test_a_line_that_is_not_a_develop_time_is_refused(line):
    with pytest.raises(ValueError):
        develop_time.parse_develop_time_line(line)
