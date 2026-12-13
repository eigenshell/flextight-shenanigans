# SPDX-License-Identifier: GPL-2.0-or-later
import fcntl
import os
import shutil
import subprocess
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parent.parent
WASI_SDK = Path(os.environ.get(
    "WASI_SDK", Path.home() / ".local/opt/wasi-sdk-34.0-x86_64-linux"))
FC403_MICROCOD = Path(os.environ.get(
    "FC403_DATA", Path.home() / "Projects/flexcolor_decomp/extracted/fc403_data")
) / "Program_Executable_Files/Firmware/MICROCOD.3XX"
ONE_MAKE_AT_A_TIME_LOCK = ROOT / "Makefile"
needs_cc = pytest.mark.skipif(
    shutil.which("make") is None or shutil.which("cc") is None,
    reason="needs make and a C compiler")

WINDOW_DUMP_FULL_PPI = 1500
SHARE_WINDOW_PPI = WINDOW_DUMP_FULL_PPI // 2
JPEG_SOF0_MARKER = b"\xff\xc0"


def cpus_this_container_may_use():
    try:
        quota, period = Path("/sys/fs/cgroup/cpu.max").read_text().split()
        if quota != "max":
            return max(1, min(len(os.sched_getaffinity(0)),
                              int(quota) // int(period)))
    except (OSError, ValueError):
        pass
    return len(os.sched_getaffinity(0))


def run_make(*args):
    with open(ONE_MAKE_AT_A_TIME_LOCK) as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        return subprocess.run(
            ["make", "-j%d" % cpus_this_container_may_use(), *map(str, args)],
            capture_output=True, text=True)


def jpeg_size(jpeg_bytes):
    i = jpeg_bytes.index(JPEG_SOF0_MARKER)
    width = int.from_bytes(jpeg_bytes[i + 7:i + 9], "big")
    height = int.from_bytes(jpeg_bytes[i + 5:i + 7], "big")
    return width, height


@pytest.fixture(scope="module")
def synthetic_share_window_scan(tmp_path_factory):
    lib = ROOT / "libft"
    r = run_make("-C", lib, "test/window_dump")
    assert r.returncode == 0, r.stdout + r.stderr
    base = tmp_path_factory.mktemp("window") / "job_win01"
    subprocess.run([str(lib / "test" / "window_dump"), str(base),
                    str(SHARE_WINDOW_PPI)], check=True)
    return base

BUILD_ONLY_FIXTURES_EVERY_WORKER_MAY_RUN = {"binary", "built", "fake", "tools", "wasm"}
SORT_KEY_SLOWEST_MODULES_FIRST = {"test_page.py": -3, "test_ftwebd.py": -2, "test_ftweb.py": -1}


def join_the_xdist_group_of_its_shared_module_fixture(item):
    info = getattr(item, "_fixtureinfo", None)
    if info is None:
        return
    shared = sorted(
        "%s::%s" % (item.module.__name__, name)
        for name, defs in info.name2fixturedefs.items()
        if name not in BUILD_ONLY_FIXTURES_EVERY_WORKER_MAY_RUN and
        defs[-1].scope in ("module", "session"))
    fixtures_the_others_build_on = {
        "%s::%s" % (item.module.__name__, arg)
        for name, defs in info.name2fixturedefs.items()
        for arg in defs[-1].argnames}
    roots = [name for name in shared if name in fixtures_the_others_build_on]
    if shared:
        item.add_marker(pytest.mark.xdist_group((roots or shared)[0]))


@pytest.hookimpl(tryfirst=True)
def pytest_collection_modifyitems(config, items):
    if not getattr(config.option, "loadgroup", False):
        return
    for item in items:
        join_the_xdist_group_of_its_shared_module_fixture(item)
    items.sort(key=lambda item: SORT_KEY_SLOWEST_MODULES_FIRST.get(item.path.name, 0))

