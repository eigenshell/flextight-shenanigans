# SPDX-License-Identifier: GPL-2.0-or-later
import base64
import contextlib
import hashlib
import http.server
import json
import os
import queue
import shutil
import subprocess
import tempfile
import threading
from pathlib import Path

import pytest

from tests.conftest import (SHARE_WINDOW_PPI, run_make,
                            write_synthetic_window_scan)
from tests.test_cli import (FIRST_RECORD, SCAN_OPTIONS,
                            add_preview_2_whose_only_frame_is_7,
                            address_options, environment,
                            files_and_their_bytes, film_server, json_lines,
                            library, qx, scan_record)
from tests.test_ftweb import (FTWEB, SCAN_SERVER_HOLDERS, WASI_SDK,
                              dng_columns_and_rows, dng_run, make,
                              write_half_frames)
from tests.test_ftwebd import SRC as SANCHO_POSIX
from tests.test_orient import (CLASSES, network_bytes, stand_in_layers,
                               reference_probabilities,
                               write_eight_bit_stand_in_and_its_float_twin,
                               write_stand_in)

ROOT = Path(__file__).resolve().parent.parent
FIX = ROOT / "tests" / "fixtures" / "gpu"
CHROME = next((c for c in (shutil.which(n) for n in (
    "chromium", "chromium-browser", "google-chrome", "google-chrome-stable"))
    if c), None)
pytestmark = pytest.mark.skipif(
    CHROME is None or not (WASI_SDK / "bin" / "clang").exists(),
    reason="needs Chromium and the wasi-sdk (WASI_SDK)")
ON_GPU = os.environ.get("FT_TEST_GPU") == "1"
WGPU_NATIVE_DIR = os.environ.get("WGPU_NATIVE_DIR")
GL_ON_ANGLE_ON_EGL_AS_ANGLE_ON_VULKAN_CRASHES_CHROMIUM_158_ON_RADV = [
    "--use-gl=angle", "--use-angle=gl-egl"]
MACHINE_GPU_WEBGPU_FLAGS = [
    "--enable-unsafe-webgpu", "--ignore-gpu-blocklist",
    *GL_ON_ANGLE_ON_EGL_AS_ANGLE_ON_VULKAN_CRASHES_CHROMIUM_158_ON_RADV,
    "--enable-features=Vulkan"]
SWIFTSHADER_SAME_EVERYWHERE_WEBGPU_FLAGS = ["--disable-gpu",
                                            "--enable-unsafe-webgpu"]
WEBGPU_FLAGS = (MACHINE_GPU_WEBGPU_FLAGS if ON_GPU
                else SWIFTSHADER_SAME_EVERYWHERE_WEBGPU_FLAGS)
SANDBOX_OFF_AS_CHROMIUM_REFUSES_IT_TO_ROOT_IN_CI_CONTAINERS = (
    ["--no-sandbox"] if os.getuid() == 0 else [])
NOTHING_BUT_THE_PAGE_AS_MEMORY_IS_SHORT = [
    "--disable-component-update", "--disable-background-networking",
    "--disable-features="
    "SpareRendererForSitePerProcess,BackForwardCache"]
APP_WINDOW_AS_A_TAB_ALSO_RUNS_THE_OMNIBOX_IN_60_MB = "--app="
RELATIVE_TOLERANCE_F32_ON_GPU_AGAINST_DOUBLE_IN_C = 1e-4


WWW = ROOT / "quixote" / "www"
CLI = ROOT / "quixote" / "cli"
THE_GPU_DID_NOT_OPEN = 3
QX_FOUND_NO_HARDWARE_ADAPTER = ("wgpu-native found no GPU",
                                "wgpu-native runs on the CPU here")


def on_wgpu_native(program):
    build = "build/on_wgpu_native"
    r = run_make("-s", "-C", CLI, "-f", "Makefile", "-f",
                 FIX / "on_wgpu_native.mk",
                 "WGPU_NATIVE_DIR=%s" % WGPU_NATIVE_DIR, build + "/" + program)
    assert r.returncode == 0, r.stdout + r.stderr
    return CLI / build / program


STAND_IN_CUTOFF_THAT_TURNS_EVERY_FRAME_NOT_UPRIGHT = 0.0
STAND_IN_SURE_LOGITS = 40.0
QX_PREVIEW_OF_THE_TEST_STRIP_MOST_S = 240
TURNS = (90, 180, 270)


@pytest.fixture(scope="module")
def tools():
    make("-C", SANCHO_POSIX, "ftwebd_simulated")
    return SANCHO_POSIX / "ftwebd_simulated", on_wgpu_native("qx")


FULL_FRAME_MM = "36"


@pytest.fixture
def test_strip(tools, tmp_path):
    with film_server(tools, tmp_path, frame_mm=FULL_FRAME_MM) as s:
        yield s


def small_frame_dng(tmp_path):
    make("-C", FTWEB)
    window = write_synthetic_window_scan(tmp_path / "window", SHARE_WINDOW_PPI)
    dngs, _, r = dng_run(FTWEB / "ftdev", tmp_path, [str(window) + ".raw"])
    assert r.returncode == 0, r.stderr
    return (dngs / "dng_frame01.dng").read_bytes()


def give_every_frame(dng, at):
    record = scan_record(at, FIRST_RECORD)
    for frame in scanned_of(record):
        (at / frame["raw"]["file"]).write_bytes(dng)
        frame["raw"].update(bytes=len(dng), **dng_columns_and_rows(dng),
                            sha256=hashlib.sha256(dng).hexdigest())
    (at / FIRST_RECORD).write_text(json.dumps(record))


def scanned_of(record):
    return [f for f in record["frames"] if f["out"]]


@pytest.mark.dust
@pytest.mark.skipif(not ON_GPU or not WGPU_NATIVE_DIR,
                    reason="the GPU tier's: FT_TEST_GPU=1 and WGPU_NATIVE_DIR "
                           "(wgpu-native v29.0.1.1, quixote/cli/README.md)")
@pytest.mark.timeout(600)
def test_dust_without_a_frame_goes_through_every_preview_of_a_folder(
        tools, test_strip, tmp_path):
    folder = library(tools, tmp_path)
    r = qx(tools, test_strip, "scan", "--frames", "1-2", "--emulsion",
           "generic-neg", "--ppi", str(SHARE_WINDOW_PPI),
           "--library", str(folder), config=tmp_path,
           env={"XDG_CACHE_HOME": str(tmp_path / "cache")})
    assert r.returncode == 0, r.stderr
    [at] = (folder / "scans").iterdir()
    give_every_frame(small_frame_dng(tmp_path), at)
    add_preview_2_whose_only_frame_is_7(at, FIRST_RECORD, "raw/preview1.dng")
    before = files_and_their_bytes(at)
    r = subprocess.run([str(tools[1]), "--library", str(folder),
                        "dust", at.name],
                       capture_output=True, text=True, timeout=300,
                       env=dict(environment(tmp_path),
                                QX_DUST_BIN=str(WWW / "dust.bin")))
    if r.returncode != 0 and r.stderr.startswith(QX_FOUND_NO_HARDWARE_ADAPTER):
        pytest.skip("qx has no hardware adapter: " + r.stderr.strip())
    assert r.returncode == 0, r.stderr
    after = files_and_their_bytes(at)
    first, second = (scan_record(at, name)
                     for name in (FIRST_RECORD, "preview2.json"))
    assert [(f["n"], f["dust"]) for f in scanned_of(first)] == \
        [(1, True), (2, True)]
    assert [(f["n"], f["dust"]) for f in scanned_of(second)] == [(7, True)]
    assert not [f for f in first["frames"] if not f["out"] and f["dust"]]
    assert set(before) <= set(after)
    assert {p for p in after if p not in before} == {
        "out/1_01-2.jpg", "out/1_02-2.jpg", "out/2_07-2.jpg"}
    assert [f["out"]["file"] for f in scanned_of(first) + scanned_of(second)] \
        == ["out/1_01-2.jpg", "out/1_02-2.jpg", "out/2_07-2.jpg"]
    assert {p for p in before if before[p] != after[p]} == {
        FIRST_RECORD, "preview2.json", "out/thumbs/1_01.jpg",
        "out/thumbs/1_02.jpg", "out/thumbs/2_07.jpg"}


@pytest.mark.dust
@pytest.mark.skipif(not ON_GPU or not WGPU_NATIVE_DIR,
                    reason="the GPU tier's: FT_TEST_GPU=1 and WGPU_NATIVE_DIR "
                           "(wgpu-native v29.0.1.1, quixote/cli/README.md)")
@pytest.mark.timeout(600)
def test_a_preview_on_a_gpu_writes_each_turned_frame_into_scan_json(
        tools, test_strip, tmp_path):
    stand_in = write_stand_in(
        tmp_path / "orient.bin",
        STAND_IN_CUTOFF_THAT_TURNS_EVERY_FRAME_NOT_UPRIGHT,
        logit_scale=STAND_IN_SURE_LOGITS)
    folder = library(tools, tmp_path)
    r = subprocess.run(
        [str(tools[1]), *address_options(test_strip), "--json",
         *SCAN_OPTIONS, "--library", str(folder)],
        capture_output=True, text=True,
        timeout=QX_PREVIEW_OF_THE_TEST_STRIP_MOST_S,
        env=dict(environment(tmp_path), XDG_CACHE_HOME=str(tmp_path / "cache"),
                 QX_ORIENT_BIN=str(stand_in),
                 QX_TEST_ORIENT_WITHOUT_DIGEST_CHECK="1"))
    assert r.returncode == 0, r.stderr
    events = json_lines(r.stdout)
    [made] = [e for e in events if e["event"] == "scan"]
    found = [e["data"]["n"] for e in events if e["event"] == "frame"]
    assert found and not [e for e in events if e["event"] == "error"]
    scan = json.loads((folder / "scans" / made["id"] / "preview1.json")
                      .read_text())
    assert scan["frames"] and {f["n"] for f in scan["frames"]} <= set(found)
    for entry in scan["frames"]:
        assert entry["rotate"] in TURNS, entry
        assert {"focus_probe", "dust", "detail"} <= entry.keys(), entry


NEXT_PAGE_ON_THE_OTHER_HOST_NAME_FOR_A_NEW_RENDERER_WITHOUT_THE_OLD_MEMORY = b"""
<script>fetch("/next").then(r => r.text()).then(page => {
  const other = { "localhost": "127.0.0.1", "127.0.0.1": "localhost" };
  location.replace("//" + other[location.hostname] + ":" + location.port + "/" + page);
});</script>"""


def serve_on_localhost_collecting_posts(path_by_served_name, pages, results):
    class Handler(http.server.BaseHTTPRequestHandler):
        def do_GET(self):
            name = self.path.lstrip("/")
            if name == "next":
                self.answer("text/plain", pages.get().encode())
                return
            if name == "":
                self.answer("text/html",
    NEXT_PAGE_ON_THE_OTHER_HOST_NAME_FOR_A_NEW_RENDERER_WITHOUT_THE_OLD_MEMORY)
                return
            path = path_by_served_name.get(name)
            if path is None:
                self.send_error(404)
                return
            body = path.read_bytes()
            if path.suffix == ".html":
                body += \
    NEXT_PAGE_ON_THE_OTHER_HOST_NAME_FOR_A_NEW_RENDERER_WITHOUT_THE_OLD_MEMORY
            self.answer({".html": "text/html", ".js": "text/javascript",
                         ".wasm": "application/wasm"}.get(
                             path.suffix, "application/octet-stream"), body)

        def answer(self, content_type, body):
            self.send_response(200)
            self.send_header("content-type", content_type)
            self.send_header("cache-control", "no-store")
            self.end_headers()
            self.wfile.write(body)

        def do_POST(self):
            length = int(self.headers["content-length"])
            results.put(self.rfile.read(length).decode())
            self.send_response(200)
            self.end_headers()

        def log_message(self, *args):
            pass

    server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    server.daemon_threads = True
    threading.Thread(target=server.serve_forever, args=(0.01,),
                     daemon=True).start()
    return server


def reference_wasm(name):
    fixtures = ["-s", "-C", FIX, "WASI_SDK=%s" % WASI_SDK]
    r = run_make(*fixtures, "build/%s.wasm" % name)
    assert r.returncode == 0, r.stdout + r.stderr
    return FIX / "build" / (name + ".wasm")


def assert_adapter_never_silently_falls_back_to_the_cpu(adapter):
    if ON_GPU:
        assert adapter["architecture"] != "swiftshader" and \
            not adapter["fallback"], adapter
    else:
        assert adapter["architecture"] == "swiftshader", adapter


@contextlib.contextmanager
def chromium_posting_for_pages(environment=None, webgpu_flags=None):
    pages, results = queue.Queue(), queue.Queue()
    path_by_served_name = {}
    server = serve_on_localhost_collecting_posts(path_by_served_name, pages,
                                                 results)
    profile = tempfile.mkdtemp()
    chrome = subprocess.Popen(
        [CHROME, "--headless=new", *(webgpu_flags or WEBGPU_FLAGS),
         *SANDBOX_OFF_AS_CHROMIUM_REFUSES_IT_TO_ROOT_IN_CI_CONTAINERS,
         "--no-first-run", "--disable-extensions",
         *NOTHING_BUT_THE_PAGE_AS_MEMORY_IS_SHORT, "--user-data-dir=" + profile,
         APP_WINDOW_AS_A_TAB_ALSO_RUNS_THE_OMNIBOX_IN_60_MB +
         "http://127.0.0.1:%d/" % server.server_address[1]],
        env=environment, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

    def say_when_chromium_has_ended():
        chrome.wait()
        results.put("")
    threading.Thread(target=say_when_chromium_has_ended, daemon=True).start()

    def posted_by(page, served, page_path=None, timeout_seconds=30):
        path_by_served_name.update(served, **{page: page_path or FIX / page})
        pages.put(page)
        try:
            result = results.get(timeout=timeout_seconds)
        except queue.Empty:
            result = ""
        assert result, "no result from the page"
        return result
    try:
        yield posted_by
    finally:
        chrome.kill()
        chrome.wait()
        server.shutdown()
        shutil.rmtree(profile, ignore_errors=True)


def posted_by_page_in_chromium(tmp_path, page, path_by_served_name,
                               page_path=None, environment=None,
                               webgpu_flags=None, timeout_seconds=30):
    with chromium_posting_for_pages(environment, webgpu_flags) as posted_by:
        return posted_by(page, path_by_served_name, page_path, timeout_seconds)


FIXTURES_WHERE_QX_RUNS_ALONE_AS_MEMORY_FITS_NO_CHROMIUM_BESIDE_IT = (
    "qx_cleaned", "qx_turned")


@pytest.fixture(scope="module")
def posted_by_page(request):
    if ON_GPU and WGPU_NATIVE_DIR:
        for name in \
                FIXTURES_WHERE_QX_RUNS_ALONE_AS_MEMORY_FITS_NO_CHROMIUM_BESIDE_IT:
            request.getfixturevalue(name)
    with chromium_posting_for_pages() as posted_by:
        yield posted_by


def run_check_page(posted_by_page, page, reference):
    lines = posted_by_page(page, {
        "ref.wasm": reference_wasm(reference),
        "gpu.js": ROOT / "quixote" / "www" / "gpu.js"}).splitlines()
    print("\n".join(lines))
    assert not any(line.startswith("error") for line in lines), lines
    assert lines[0].startswith("adapter "), lines
    assert_adapter_never_silently_falls_back_to_the_cpu(
        json.loads(lines[0][len("adapter "):]))
    return lines[1:]


PAGE_FILES_THE_ORIENT_CHECK_LOADS = ("ftweb.js", "ftweb.wasm", "gpu.js",
                                     "orient_wgsl.js")
GPU_AGAINST_THE_NUMPY_REFERENCE_PER_PROBABILITY = 1e-5
STAND_IN_CUTOFF_THAT_TURNS_EVERY_SURE_FRAME = 0.0
STAND_IN_LOGITS_SPREAD_OVER_CLASSES = 4.0


@pytest.fixture(scope="module")
def three_frame_preview(tmp_path_factory):
    preview = write_half_frames(tmp_path_factory.mktemp("preview"), 3)
    preview.with_name("holders.json").write_text(SCAN_SERVER_HOLDERS)
    return preview


ROTATION_BLIND_CUTOFF = 0.5
ROTATION_BLIND_LOGIT_OF_90 = 3.0


def rotation_blind_stand_in_sure_of_90(path):
    layers, parameters = stand_in_layers(271, 1.0)
    weights, _ = parameters[-1]
    parameters[-1] = ([0.0] * len(weights),
                      [ROTATION_BLIND_LOGIT_OF_90 if k == 1 else 0.0
                       for k in range(CLASSES)])
    path.write_bytes(network_bytes(1, ROTATION_BLIND_CUTOFF, layers,
                                   parameters))
    return path


@pytest.fixture(scope="module")
def networks(tmp_path_factory):
    folder = tmp_path_factory.mktemp("networks")
    eight, twin = write_eight_bit_stand_in_and_its_float_twin(
        folder, STAND_IN_CUTOFF_THAT_TURNS_EVERY_SURE_FRAME)
    return {
        "stand_in": write_stand_in(
            folder / "stand_in.bin",
            STAND_IN_CUTOFF_THAT_TURNS_EVERY_SURE_FRAME,
            logit_scale=STAND_IN_LOGITS_SPREAD_OVER_CLASSES),
        "eight_bit": eight, "float_twin": twin,
        "rotation_blind": rotation_blind_stand_in_sure_of_90(
            folder / "blind.bin")}


@pytest.fixture(scope="module")
def qx_turned(networks, three_frame_preview):
    return subprocess.run(
        [str(on_wgpu_native("qx_orient_frames")), str(three_frame_preview),
         str(networks["stand_in"]),
         str(three_frame_preview.with_name("holders.json"))],
        capture_output=True, text=True, timeout=120)


def said_by_qx_on_a_gpu(ran):
    if ran.returncode == THE_GPU_DID_NOT_OPEN and \
            ran.stderr.startswith(QX_FOUND_NO_HARDWARE_ADAPTER):
        pytest.skip("qx has no hardware adapter: " + ran.stderr.strip())
    assert ran.returncode == 0, ran.stderr
    return ran.stdout


@pytest.fixture(scope="module")
def page(posted_by_page, networks, three_frame_preview):
    make("-C", FTWEB, "www", "WASI_SDK=%s" % WASI_SDK)
    names = three_frame_preview.with_name("networks.json")
    names.write_text(json.dumps(list(networks)))
    served = {name: WWW / name for name in PAGE_FILES_THE_ORIENT_CHECK_LOADS}
    served.update(networks)
    served.update({name: three_frame_preview.with_name(name)
                   for name in ("networks.json", "holders.json")})
    served.update({"pv" + ending: Path(str(three_frame_preview) + ending)
                   for ending in (".raw", ".raw.cal", ".raw.txt")})
    page = json.loads(posted_by_page("check_orient.html", served))
    assert "error" not in page, page["error"]
    for name in networks:
        assert len(page["byNetwork"][name]["frames"]) == 3, page["byNetwork"]
    return page


@pytest.mark.skipif(not ON_GPU,
                    reason="the GPU tier's: FT_TEST_GPU=1")
@pytest.mark.timeout(300)
def test_the_page_orients_preview_frames_as_the_numpy_reference(
        networks, page):
    oriented = page["byNetwork"]["stand_in"]
    print("the page on", page["adapter"])
    assert page["adapter"] and len(oriented["frames"]) == len(page["shown"])
    network = networks["stand_in"].read_bytes()
    for frame in oriented["frames"]:
        shown = page["shown"][str(frame["n"])]
        want = reference_probabilities(network, base64.b64decode(shown["rgba"]),
                                       shown["width"], shown["height"])
        print(frame["n"], frame["p"], want)
        for got, wanted in zip(frame["p"], want):
            assert abs(got - wanted) <= \
                GPU_AGAINST_THE_NUMPY_REFERENCE_PER_PROBABILITY, (frame, want)
        top = max(range(4), key=lambda k: want[k])
        assert frame["rotate"] == 90 * top
    assert oriented["rotations"] == [f["rotate"] for f in oriented["frames"]]


@pytest.mark.dust
@pytest.mark.skipif(not ON_GPU or not WGPU_NATIVE_DIR,
                    reason="the GPU tier's: FT_TEST_GPU=1 and WGPU_NATIVE_DIR "
                           "(wgpu-native v29.0.1.1, quixote/cli/README.md)")
@pytest.mark.timeout(300)
def test_qx_turns_preview_frames_as_the_page_does_on_the_same_gpu(
        qx_turned, page):
    qx_adapter, said = said_by_qx_on_a_gpu(qx_turned).strip().split("\n", 1)
    qx = json.loads(said)["frames"]
    page_frames = page["byNetwork"]["stand_in"]["frames"]
    print("qx on", qx_adapter, "| the page on", page["adapter"])
    assert [(f["n"], f["rotate"]) for f in qx] == \
        [(f["n"], f["rotate"]) for f in page_frames]
    assert len(qx) == len(page["shown"])
    for ours, theirs in zip(qx, page_frames):
        print(json.dumps(ours), json.dumps(theirs))
        for a, b in zip(ours["p"], theirs["p"]):
            assert abs(a - b) <= GPU_AGAINST_THE_NUMPY_REFERENCE_PER_PROBABILITY


@pytest.mark.skipif(not ON_GPU,
                    reason="the GPU tier's: FT_TEST_GPU=1")
@pytest.mark.timeout(300)
def test_an_eight_bit_network_orients_as_its_float_twin(networks, page):
    eight = page["byNetwork"]["eight_bit"]
    assert eight == page["byNetwork"]["float_twin"]
    network = networks["eight_bit"].read_bytes()
    for frame in eight["frames"]:
        shown = page["shown"][str(frame["n"])]
        want = reference_probabilities(network, base64.b64decode(shown["rgba"]),
                                       shown["width"], shown["height"])
        for got, wanted in zip(frame["p"], want):
            assert abs(got - wanted) <= \
                GPU_AGAINST_THE_NUMPY_REFERENCE_PER_PROBABILITY, (frame, want)


@pytest.mark.skipif(not ON_GPU,
                    reason="the GPU tier's: FT_TEST_GPU=1")
@pytest.mark.timeout(300)
def test_voting_leaves_a_frame_a_rotation_blind_network_would_turn(
        networks, page):
    oriented = page["byNetwork"]["rotation_blind"]
    network = networks["rotation_blind"].read_bytes()
    for frame in oriented["frames"]:
        shown = page["shown"][str(frame["n"])]
        rgba = base64.b64decode(shown["rgba"])
        single = reference_probabilities(network, rgba, shown["width"],
                                         shown["height"], vote=False)
        assert max(single) == single[1] >= ROTATION_BLIND_CUTOFF
        assert frame["rotate"] == 0
        for got in frame["p"]:
            assert abs(got - 1 / CLASSES) <= \
                GPU_AGAINST_THE_NUMPY_REFERENCE_PER_PROBABILITY, frame
    assert oriented["rotations"] == [0] * len(oriented["frames"])


SHARE_OF_BLOCKS_F32_TRELLIS_ON_GPU_MAY_TIE_BREAK_OTHERWISE = 0.02
LARGEST_STEP_A_TIE_BREAK_MOVES_A_COEFFICIENT = 1


def test_gpu_jpeg_blocks_are_libft_c(posted_by_page):
    lines = run_check_page(posted_by_page, "check_jpeg.html", "jpeg")
    assert len(lines) == 7, lines
    for line in lines:
        name, blocks, differing, largest, nonzero = line.rsplit(" ", 4)
        assert int(nonzero) > 0, line
        assert int(differing) <= int(blocks) * \
            SHARE_OF_BLOCKS_F32_TRELLIS_ON_GPU_MAY_TIE_BREAK_OTHERWISE, line
        assert int(largest) <= LARGEST_STEP_A_TIE_BREAK_MOVES_A_COEFFICIENT, line


def test_gpu_noise_reduction_is_libft_c(posted_by_page):
    lines = run_check_page(posted_by_page, "check.html", "noise")
    assert len(lines) == 4, lines
    for line in lines:
        name, worst, most_the_c_moved_a_pixel = line.rsplit(" ", 2)
        assert float(worst) < RELATIVE_TOLERANCE_F32_ON_GPU_AGAINST_DOUBLE_IN_C, line
        the_c_left_the_frame_alone = float(most_the_c_moved_a_pixel) == 0
        frame_too_small_to_reduce = name == "small"
        assert the_c_left_the_frame_alone == frame_too_small_to_reduce, line


DEVELOP_CASES_WITH_A_THUMBNAIL = 6 * 6
DEVELOP_CASES_WITHOUT_A_THUMBNAIL = 1
DEVELOP_CASE_COUNT = (DEVELOP_CASES_WITH_A_THUMBNAIL
                      + DEVELOP_CASES_WITHOUT_A_THUMBNAIL)
FUSED_COEFFICIENTS_MATCH_THE_GPU_SHADER_NOT_THE_C = (
    "the fused pass must quantise exactly as the page's standalone "
    "quantise_blocks does on the same RGB8 band; that shader's f32 trellis, "
    "already shipping, tie-breaks apart from the C's double on about 2 % of "
    "these blocks on SwiftShader and 5 % on a Radeon (step 1), which the "
    "parity lines bound")
SHARE_OF_DEVELOPED_BLOCKS_F32_TRELLIS_ON_GPU_MAY_TIE_BREAK_OTHERWISE = 0.08
SHARE_OF_SAMPLES_F32_ON_GPU_MAY_ROUND_APART_FROM_THE_C = 0.01
LARGEST_STEP_F32_ON_GPU_MOVES_A_SAMPLE = 1
RELATIVE_TOLERANCE_THUMB_SUMS_IN_F32 = 1e-4


def test_develop_band_on_the_gpu_is_the_c_up_to_f32_rounding(posted_by_page):
    lines = run_check_page(posted_by_page, "check_develop.html", "develop")
    assert len(lines) == 4 * DEVELOP_CASE_COUNT, lines
    blocks_of_every_case = blocks_apart_from_the_c = 0
    for line in lines:
        stage, name, *numbers = line.split()
        if stage == "rgb8":
            samples, differing, largest = map(int, numbers)
            assert differing <= \
                SHARE_OF_SAMPLES_F32_ON_GPU_MAY_ROUND_APART_FROM_THE_C * \
                samples, line
            assert largest <= LARGEST_STEP_F32_ON_GPU_MOVES_A_SAMPLE, line
        elif stage == "coefficients":
            blocks, differing, largest = map(int, numbers)
            assert differing == 0 and largest == 0, (
                line, FUSED_COEFFICIENTS_MATCH_THE_GPU_SHADER_NOT_THE_C)
        elif stage == "parity":
            blocks, differing, largest = map(int, numbers)
            blocks_of_every_case += blocks
            blocks_apart_from_the_c += differing
            assert largest <= LARGEST_STEP_A_TIE_BREAK_MOVES_A_COEFFICIENT, line
        else:
            assert stage == "thumb", line
            assert float(numbers[0]) <= \
                RELATIVE_TOLERANCE_THUMB_SUMS_IN_F32, line
    assert blocks_apart_from_the_c <= blocks_of_every_case * \
        SHARE_OF_DEVELOPED_BLOCKS_F32_TRELLIS_ON_GPU_MAY_TIE_BREAK_OTHERWISE, (
        blocks_apart_from_the_c, blocks_of_every_case)


DUST_CASE_COUNT = 2
LARGEST_STEP_TINT_AND_NAGA_ROUND_APART = 1
SHARE_OF_SAMPLES_TINT_AND_NAGA_MAY_ROUND_APART = 0.005
PAGE_FILES_THE_DUST_CHECK_LOADS = ("log.js", "dust.js", "dust.bin",
                                   "ftweb.js", "ftweb.wasm", "gpu.js",
                                   "dust_wgsl.js")


@pytest.fixture(scope="module")
def qx_cleaned(tmp_path_factory):
    folder = tmp_path_factory.mktemp("cleaned")
    cleaned = [folder / ("qx_%d.bin" % n) for n in range(DUST_CASE_COUNT)]
    return subprocess.run(
        [str(on_wgpu_native("qx_dust_frames")), *map(str, cleaned)],
        env=dict(os.environ, QX_DUST_BIN=str(WWW / "dust.bin")),
        capture_output=True, text=True, timeout=120), cleaned


@pytest.mark.dust
@pytest.mark.skipif(not ON_GPU or not WGPU_NATIVE_DIR,
                    reason="the GPU tier's: FT_TEST_GPU=1 and WGPU_NATIVE_DIR "
                           "(wgpu-native v29.0.1.1, quixote/cli/README.md)")
@pytest.mark.timeout(300)
def test_qx_removes_dust_as_the_page_does_on_the_same_gpu(
        qx_cleaned, posted_by_page):
    ran, cleaned = qx_cleaned
    qx_adapter = said_by_qx_on_a_gpu(ran).strip()
    r = run_make("-C", ROOT / "quixote" / "engine", "www",
                 "WASI_SDK=%s" % WASI_SDK)
    assert r.returncode == 0, r.stdout + r.stderr
    served = {name: WWW / name for name in PAGE_FILES_THE_DUST_CHECK_LOADS}
    served.update({path.name: path for path in cleaned})
    page = json.loads(posted_by_page("check_dust.html", served))
    assert "error" not in page, page["error"]
    print("qx on", qx_adapter, "| the page on", page["adapter"])
    assert len(page["outputs"]) == DUST_CASE_COUNT, page
    for case in page["outputs"]:
        print(json.dumps(case))
        assert case["qxSamples"] == case["samples"], case
        assert case["largest"] <= LARGEST_STEP_TINT_AND_NAGA_ROUND_APART, case
        assert case["differing"] <= case["samples"] * \
            SHARE_OF_SAMPLES_TINT_AND_NAGA_MAY_ROUND_APART, case
