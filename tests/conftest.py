# SPDX-License-Identifier: GPL-2.0-or-later
import fcntl
import os
import shutil
import subprocess
from pathlib import Path

import pytest

from tests.node_scripts import end_node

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

SHARE_WINDOW_PPI = 525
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


def write_synthetic_window_scan(base, ppi):
    lib = ROOT / "libft"
    r = run_make("-C", lib, "test/window_dump")
    assert r.returncode == 0, r.stdout + r.stderr
    subprocess.run([str(lib / "test" / "window_dump"), str(base), str(ppi)],
                   check=True)
    return base


@pytest.fixture(scope="module")
def synthetic_share_window_scan(tmp_path_factory):
    return write_synthetic_window_scan(
        tmp_path_factory.mktemp("window") / "job_win01", SHARE_WINDOW_PPI)

BUILD_ONLY_FIXTURES_EVERY_WORKER_MAY_RUN = {
    "binary", "built", "fake", "ftdev", "tools", "wasm"}
SORT_KEY_SLOWEST_MODULES_FIRST = {"test_ftwebd.py": -2, "test_ftweb.py": -1}


@pytest.fixture(scope="module", autouse=True)
def node_ends_with_its_module():
    yield
    end_node()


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


GREEN_LEDGER = pytest.StashKey[Path]()
NAME_IN_LEDGER = pytest.StashKey[str]()
CALL_PASSED = pytest.StashKey[bool]()


def skip_what_was_green_before_on_this_branch(config, items):
    ledger = subprocess.run([ROOT / "tools" / "green.sh", "ledger"], cwd=ROOT,
                            capture_output=True, text=True).stdout.strip()
    if not ledger:
        return
    config.stash[GREEN_LEDGER] = Path(ledger)
    green_before = set(Path(ledger).read_text().splitlines())
    for item in items:
        item.stash[NAME_IN_LEDGER] = f"pytest {item.nodeid}"
        if item.stash[NAME_IN_LEDGER] in green_before:
            item.add_marker(pytest.mark.skip(
                reason="was green before on this branch: not run again"))


@pytest.hookimpl(wrapper=True)
def pytest_runtest_makereport(item, call):
    report = yield
    if report.when == "call":
        item.stash[CALL_PASSED] = report.passed and not hasattr(report, "wasxfail")
    elif report.when == "teardown" and report.passed and \
            item.stash.get(CALL_PASSED, False) and GREEN_LEDGER in item.config.stash:
        with open(item.config.stash[GREEN_LEDGER], "a") as ledger:
            ledger.write(item.stash[NAME_IN_LEDGER] + "\n")
    return report


@pytest.hookimpl(tryfirst=True)
def pytest_collection_modifyitems(config, items):
    skip_what_was_green_before_on_this_branch(config, items)
    if not getattr(config.option, "loadgroup", False):
        return
    for item in items:
        join_the_xdist_group_of_its_shared_module_fixture(item)
    items.sort(key=lambda item: SORT_KEY_SLOWEST_MODULES_FIRST.get(item.path.name, 0))

