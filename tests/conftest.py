# SPDX-License-Identifier: GPL-2.0-or-later
"""The tests' shared helpers (ROOT, needs_cc, jpeg_size; the
synthetic_share_window_scan fixture). pytest -n (pytest-xdist): the C builds
the tests' fixtures make, made once by the controller before the workers start,
so no two workers write the same objects at once (each worker's make then finds
them up to date). A plain pytest builds in the fixtures, as before."""
import os
import shutil
import subprocess
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parent.parent
WASI_SDK = Path(os.environ.get(
    "WASI_SDK", Path.home() / ".local/opt/wasi-sdk-34.0-x86_64-linux"))
needs_cc = pytest.mark.skipif(
    shutil.which("make") is None or shutil.which("cc") is None,
    reason="needs make and a C compiler")

WINDOW_DUMP_FULL_PPI = 1500
SHARE_WINDOW_PPI = WINDOW_DUMP_FULL_PPI // 2
JPEG_SOF0_MARKER = b"\xff\xc0"


def jpeg_size(jpeg_bytes):
    i = jpeg_bytes.index(JPEG_SOF0_MARKER)
    width = int.from_bytes(jpeg_bytes[i + 7:i + 9], "big")
    height = int.from_bytes(jpeg_bytes[i + 5:i + 7], "big")
    return width, height


@pytest.fixture(scope="module")
def synthetic_share_window_scan(tmp_path_factory):
    lib = ROOT / "libft"
    r = subprocess.run(["make", "-C", str(lib), "test/window_dump"],
                       capture_output=True, text=True)
    assert r.returncode == 0, r.stdout + r.stderr
    base = tmp_path_factory.mktemp("window") / "job_win01"
    subprocess.run([str(lib / "test" / "window_dump"), str(base),
                    str(SHARE_WINDOW_PPI)], check=True)
    return base

MAKE_TARGETS_TWO_TESTS_COULD_WRITE_AT_ONCE_BY_DIRECTORY = [
    ("libft", ["libft.a", "libft_scanner.a", "tests", "test/window_dump",
               "test/stream_dump"]),
    ("sancho", ["libsancho.a"]),
    ("ft", ["ft_fake"]),
    ("sancho/server", ["ftwebd_fake"]),
    ("quixote/engine", ["all"]),
]
WASM_MAKE_TARGETS_BY_DIRECTORY = ("quixote/engine", ["wasm", "www", "WASI_SDK=%s" % WASI_SDK])


def build_leaving_any_failure_to_the_test_that_needs_it(directory, targets):
    subprocess.run(["make", "-s", "-C", str(ROOT / directory), *targets],
                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def pytest_configure(config):
    is_xdist_worker = hasattr(config, "workerinput")
    if is_xdist_worker:
        return
    runs_with_xdist_workers = getattr(config.option, "numprocesses", None)
    if not runs_with_xdist_workers:
        return
    if shutil.which("make") is None or shutil.which("cc") is None:
        return
    builds = MAKE_TARGETS_TWO_TESTS_COULD_WRITE_AT_ONCE_BY_DIRECTORY + (
        [WASM_MAKE_TARGETS_BY_DIRECTORY]
        if (WASI_SDK / "bin" / "clang").exists() else [])
    for directory, targets in builds:
        build_leaving_any_failure_to_the_test_that_needs_it(directory, targets)


BUILD_ONLY_FIXTURES_EVERY_WORKER_MAY_RUN = {"binary", "built", "fake", "tools", "wasm"}
SORT_KEY_SLOWEST_MODULES_FIRST = {"test_page.py": -3, "test_ftwebd.py": -2, "test_ftweb.py": -1,
              "test_libft.py": -1}


@pytest.hookimpl(optionalhook=True)
def pytest_configure_node(node):
    node.workerinput["ft_loadgroup"] = \
        node.config.getvalue("dist") in ("load", "loadgroup")


@pytest.hookimpl(optionalhook=True)
def pytest_xdist_make_scheduler(config, log):
    """-n's default (--dist load) as loadgroup: a test is anywhere, but
    the tests of one expensive module fixture (a whole page session in
    test_page.py) go to one worker, which sets it up once"""
    if config.getvalue("dist") != "load":
        return None
    from xdist.scheduler import LoadGroupScheduling
    return LoadGroupScheduling(config, log)


def join_the_xdist_group_of_its_shared_module_fixture(item):
    info = getattr(item, "_fixtureinfo", None)
    if info is None:
        return
    shared = sorted(
        "%s::%s" % (item.module.__name__, name)
        for name, defs in info.name2fixturedefs.items()
        if name not in BUILD_ONLY_FIXTURES_EVERY_WORKER_MAY_RUN and
        defs[-1].scope in ("module", "session"))
    if shared:
        item.add_marker(pytest.mark.xdist_group(shared[0]))


@pytest.hookimpl(tryfirst=True)
def pytest_collection_modifyitems(config, items):
    workerinput = getattr(config, "workerinput", None)
    if not workerinput or not workerinput.get("ft_loadgroup"):
        return
    config.option.loadgroup = True
    for item in items:
        join_the_xdist_group_of_its_shared_module_fixture(item)
    items.sort(key=lambda item: SORT_KEY_SLOWEST_MODULES_FIRST.get(item.path.name, 0))
