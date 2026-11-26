# SPDX-License-Identifier: GPL-2.0-or-later
"""The tests' shared helpers (ROOT, needs_cc, jpeg_size; the window_scan
fixture). pytest -n (pytest-xdist): the C builds the tests' fixtures
make, made once by the controller before the workers start, so no two
workers write the same objects at once (each worker's make then finds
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

# the share window's ppi: half window_dump's 1500 (a quarter of the
# pixels; the share size halves with it, still a downscale)
WIN_PPI = 750


def jpeg_size(b):
    """a JPEG's (width, height) from its SOF0 marker"""
    i = b.index(b"\xff\xc0")
    return int.from_bytes(b[i + 7:i + 9], "big"), \
        int.from_bytes(b[i + 5:i + 7], "big")


@pytest.fixture(scope="module")
def window_scan(tmp_path_factory):
    """A synthetic share window scan (libft/test/window_dump.c): one full
    frame at holder 100..136 mm, scanned WIN_PPI bin 1 over 99..139 mm,
    the preview box 1 mm off; a bare film-base patch at 105..110 mm along,
    10..14 mm across. Made once a module: copy it before changing it."""
    lib = ROOT / "libft"
    r = subprocess.run(["make", "-C", str(lib), "test/window_dump"],
                       capture_output=True, text=True)
    assert r.returncode == 0, r.stdout + r.stderr
    base = tmp_path_factory.mktemp("window") / "job_win01"
    subprocess.run([str(lib / "test" / "window_dump"), str(base),
                    str(WIN_PPI)], check=True)
    return base

# (directory, targets): every make target a fixture or test asks for that
# another test's make could also write
BUILDS = [
    ("libft", ["libft.a", "libft_scanner.a", "tests", "test/window_dump",
               "test/stream_dump"]),
    ("sancho", ["libsancho.a"]),
    ("ft", ["ft_fake"]),
    ("sancho/server", ["ftwebd_fake"]),
    ("quixote/engine", ["all"]),
]
WASM = ("quixote/engine", ["wasm", "www", "WASI_SDK=%s" % WASI_SDK])


def pytest_configure(config):
    if hasattr(config, "workerinput"):          # an xdist worker
        return
    if not getattr(config.option, "numprocesses", None):
        return                                  # no -n: the fixtures build
    if shutil.which("make") is None or shutil.which("cc") is None:
        return
    builds = BUILDS + ([WASM] if (WASI_SDK / "bin" / "clang").exists()
                       else [])
    for directory, targets in builds:
        # a failed build is left to the test that needs it to report
        subprocess.run(["make", "-s", "-C", str(ROOT / directory), *targets],
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


# module fixtures that only build (cheap once the controller built):
# every worker may run them
BUILD_FIXTURES = {"binary", "built", "fake", "tools", "wasm"}
# the slowest modules (serial: test_page ~13 min, test_ftwebd ~3 min)
# handed out first; the rest keep their order
SLOW_FIRST = {"test_page.py": -3, "test_ftwebd.py": -2, "test_ftweb.py": -1,
              "test_libft.py": -1}


@pytest.hookimpl(optionalhook=True)
def pytest_configure_node(node):
    """(controller) the workers group the tests that share a module
    fixture (loadgroup); see pytest_collection_modifyitems"""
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


@pytest.hookimpl(tryfirst=True)
def pytest_collection_modifyitems(config, items):
    """(worker) each test that uses a module fixture other than a build
    joins that fixture's xdist_group; the slow modules first, so the
    page's sessions do not start last"""
    workerinput = getattr(config, "workerinput", None)
    if not workerinput or not workerinput.get("ft_loadgroup"):
        return
    config.option.loadgroup = True
    for item in items:
        info = getattr(item, "_fixtureinfo", None)
        if info is None:
            continue
        shared = sorted(
            "%s::%s" % (item.module.__name__, name)
            for name, defs in info.name2fixturedefs.items()
            if name not in BUILD_FIXTURES and
            defs[-1].scope in ("module", "session"))
        if shared:
            item.add_marker(pytest.mark.xdist_group(shared[0]))
    items.sort(key=lambda item: SLOW_FIRST.get(item.path.name, 0))
