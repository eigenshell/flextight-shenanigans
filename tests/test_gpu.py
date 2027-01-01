# SPDX-License-Identifier: GPL-2.0-or-later
import base64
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

from tests.conftest import run_make
from tests.test_cli import (ALIVE_MS_LONGER_THAN_A_PREVIEW, FIRST_RECORD,
                            SCAN_OPTIONS, Server,
                            add_preview_2_whose_only_frame_is_7,
                            address_options, environment,
                            files_and_their_bytes,
                            has_the_first_open_sent_its_inquiry, json_lines,
                            library, scan_record, scanned_at_1220, tools)
from tests.test_ftweb import (PREVIEW_FRAMES_START_LENGTH_MM,
                              SCAN_SERVER_HOLDERS, WASI_SDK,
                              write_synthetic_preview)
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
APP_WINDOW_AS_A_TAB_ALSO_RUNS_THE_OMNIBOX_IN_60_MB = "--app="
RELATIVE_TOLERANCE_F32_ON_GPU_AGAINST_DOUBLE_IN_C = 1e-4
FT_NR_CPU_FUNCTIONS_THE_REFERENCE_RENAMES = (
    "ft_reduce_sensor_noise", "ft_get_noise_reduction_scratch_bytes")


def serve_on_localhost_collecting_posts(path_by_served_name, results):
    class Handler(http.server.BaseHTTPRequestHandler):
        def do_GET(self):
            path = path_by_served_name.get(self.path.lstrip("/"))
            if path is None:
                self.send_error(404)
                return
            body = path.read_bytes()
            self.send_response(200)
            self.send_header("content-type", {
                ".html": "text/html", ".js": "text/javascript",
                ".wasm": "application/wasm"}.get(
                    path.suffix, "application/octet-stream"))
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
    threading.Thread(target=server.serve_forever, args=(0.01,),
                     daemon=True).start()
    return server


def build_reference_with_libft_cpu_nr_renamed_on_cpu(tmp_path):
    clang = [str(WASI_SDK / "bin" / "clang"), "--target=wasm32-wasip1",
             "-std=c99", "-O2"]
    include = [flag for directory in ("science", "core", "codec")
               for flag in ("-I", str(ROOT / "libft" / directory))]
    renamed = tmp_path / "ft_nr_cpu.o"
    subprocess.run([*clang, *include,
                    *("-D%s=%s_on_cpu" % (f, f)
                      for f in FT_NR_CPU_FUNCTIONS_THE_REFERENCE_RENAMES),
                    "-c", "-o", str(renamed),
                    str(ROOT / "libft" / "science" / "ft_nr_cpu.c")], check=True)
    ref = tmp_path / "ref.wasm"
    exports = ["ref_alloc", "ft_get_noise_reduction_scratch_bytes_on_cpu",
               "ft_reduce_sensor_noise", "ft_reduce_sensor_noise_on_cpu"]
    subprocess.run([*clang, *include, "-mexec-model=reactor",
                    *("-Wl,--export=" + name for name in exports),
                    "-o", str(ref), str(FIX / "ref.c"),
                    str(ROOT / "quixote" / "engine" / "qx_gpu.c"),
                    str(renamed), str(ROOT / "libft" / "science" / "ft_nr.c"),
                    str(ROOT / "libft" / "core" / "ft.c"),
                    str(ROOT / "libft" / "science" / "ft_atrous.c"),
                    str(ROOT / "libft" / "core" / "ft_stats.c"), "-lm"],
                   check=True)
    return ref


def assert_adapter_never_silently_falls_back_to_the_cpu(adapter):
    if ON_GPU:
        assert adapter["architecture"] != "swiftshader" and \
            not adapter["fallback"], adapter
    else:
        assert adapter["architecture"] == "swiftshader", adapter


def posted_by_page_in_chromium(tmp_path, page, path_by_served_name,
                               page_path=None, environment=None,
                               webgpu_flags=None, timeout_seconds=30):
    results = queue.Queue()
    server = serve_on_localhost_collecting_posts(
        dict(path_by_served_name, **{page: page_path or FIX / page}), results)
    profile = tempfile.mkdtemp(dir=tmp_path)
    chrome = subprocess.Popen(
        [CHROME, "--headless=new", *(webgpu_flags or WEBGPU_FLAGS),
         *SANDBOX_OFF_AS_CHROMIUM_REFUSES_IT_TO_ROOT_IN_CI_CONTAINERS,
         "--no-first-run", "--disable-extensions", "--user-data-dir=" + profile,
         APP_WINDOW_AS_A_TAB_ALSO_RUNS_THE_OMNIBOX_IN_60_MB +
         "http://127.0.0.1:%d/%s" % (server.server_address[1], page)],
        env=environment, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

    def say_when_chromium_has_ended():
        chrome.wait()
        results.put("")
    threading.Thread(target=say_when_chromium_has_ended, daemon=True).start()
    try:
        result = results.get(timeout=timeout_seconds)
    except queue.Empty:
        result = ""
    finally:
        chrome.kill()
        chrome.wait()
        server.shutdown()
    assert result, "no result from the page"
    return result


def run_check_page_in_chromium(tmp_path, page, ref):
    lines = posted_by_page_in_chromium(tmp_path, page, {
        "ref.wasm": ref,
        "gpu.js": ROOT / "quixote" / "www" / "gpu.js"}).splitlines()
    print("\n".join(lines))
    assert not any(line.startswith("error") for line in lines), lines
    assert lines[0].startswith("adapter "), lines
    assert_adapter_never_silently_falls_back_to_the_cpu(
        json.loads(lines[0][len("adapter "):]))
    return lines[1:]


def test_gpu_noise_reduction_is_libft_c(tmp_path):
    ref = build_reference_with_libft_cpu_nr_renamed_on_cpu(tmp_path)
    lines = run_check_page_in_chromium(tmp_path, "check.html", ref)
    assert len(lines) == 4, lines
    for line in lines:
        name, worst, most_the_c_moved_a_pixel = line.rsplit(" ", 2)
        assert float(worst) < RELATIVE_TOLERANCE_F32_ON_GPU_AGAINST_DOUBLE_IN_C, line
        the_c_left_the_frame_alone = float(most_the_c_moved_a_pixel) == 0
        frame_too_small_to_reduce = name == "small"
        assert the_c_left_the_frame_alone == frame_too_small_to_reduce, line


def build_reference_with_libft_cpu_jpeg_blocks_renamed_on_cpu(tmp_path):
    clang = [str(WASI_SDK / "bin" / "clang"), "--target=wasm32-wasip1",
             "-std=c99", "-O2"]
    include = [flag for directory in ("core", "codec", "science")
               for flag in ("-I", str(ROOT / "libft" / directory))]
    renamed = tmp_path / "ft_jpeg_blocks_cpu.o"
    subprocess.run([*clang, *include,
                    "-Dft_quantise_jpeg_blocks=ft_quantise_jpeg_blocks_on_cpu",
                    "-c", "-o", str(renamed),
                    str(ROOT / "libft" / "codec" / "ft_jpeg_blocks_cpu.c")],
                   check=True)
    ref = tmp_path / "ref.wasm"
    exports = ["ref_alloc", "ft_build_jpeg_block_tables",
               "ft_quantise_jpeg_blocks", "ft_quantise_jpeg_blocks_on_cpu"]
    subprocess.run([*clang, *include, "-mexec-model=reactor",
                    *("-Wl,--export=" + name for name in exports),
                    "-o", str(ref), str(FIX / "ref.c"),
                    str(ROOT / "quixote" / "engine" / "qx_gpu.c"),
                    str(renamed), str(ROOT / "libft" / "codec" / "ft_jpeg.c"),
                    str(ROOT / "libft" / "core" / "ft.c"), "-lm"],
                   check=True)
    return ref


SHARE_OF_BLOCKS_F32_TRELLIS_ON_GPU_MAY_TIE_BREAK_OTHERWISE = 0.02
LARGEST_STEP_A_TIE_BREAK_MOVES_A_COEFFICIENT = 1


def test_gpu_jpeg_blocks_are_libft_c(tmp_path):
    ref = build_reference_with_libft_cpu_jpeg_blocks_renamed_on_cpu(tmp_path)
    lines = run_check_page_in_chromium(tmp_path, "check_jpeg.html", ref)
    assert len(lines) == 7, lines
    for line in lines:
        name, blocks, differing, largest, nonzero = line.rsplit(" ", 4)
        assert int(nonzero) > 0, line
        assert int(differing) <= int(blocks) * \
            SHARE_OF_BLOCKS_F32_TRELLIS_ON_GPU_MAY_TIE_BREAK_OTHERWISE, line
        assert int(largest) <= LARGEST_STEP_A_TIE_BREAK_MOVES_A_COEFFICIENT, line


QX_DEVELOP_CPU_FUNCTIONS_THE_REFERENCE_RENAMES = (
    "qx_develop_open", "qx_develop_band", "qx_develop_close",
    "ft_quantise_jpeg_blocks")
LIBFT_SOURCES_A_PRINT_AND_ITS_OUTPUT_NEED = (
    "core/ft.c", "core/ft_stats.c", "core/ft_image.c", "core/ft_text.c",
    "core/ft_format.c", "core/ft_decimal.c", "codec/ft_output.c",
    "codec/ft_jpeg.c", "codec/ft_output_heap.c",
    "science/ft_print_heap.c", "science/ft_render.c", "science/ft_render_auto.c",
    "science/ft_print.c", "science/ft_tone.c", "science/ft_pm_classic.c",
    "science/ft_pm_stock.c", "science/ft_pm_frontier.c",
    "science/ft_pm_finish.c",
    "science/ft_paper.c", "science/ft_emulsion.c")


def build_reference_with_qx_develop_cpu_renamed_on_cpu(tmp_path):
    clang = [str(WASI_SDK / "bin" / "clang"), "--target=wasm32-wasip1",
             "-std=c99", "-O2"]
    include = [flag for directory in ("core", "codec", "science")
               for flag in ("-I", str(ROOT / "libft" / directory))]
    include += ["-I", str(ROOT / "quixote" / "engine")]
    renames = ["-D%s=%s_on_cpu" % (f, f)
               for f in QX_DEVELOP_CPU_FUNCTIONS_THE_REFERENCE_RENAMES]
    renamed = []
    for source in (ROOT / "quixote" / "engine" / "qx_develop_cpu.c",
                   ROOT / "libft" / "codec" / "ft_jpeg_blocks_cpu.c"):
        renamed.append(tmp_path / (source.stem + ".o"))
        subprocess.run([*clang, *include, *renames, "-c", "-o",
                        str(renamed[-1]), str(source)], check=True)
    ref = tmp_path / "ref.wasm"
    exports = ["ref_alloc", "ref_print_or_null_unless_of_kind",
               "ref_srgb_soft_output", "ref_frame",
               "ref_rgb8_band_qx_develop_cpu_feeds_its_dct",
               "ft_build_jpeg_block_tables",
               *QX_DEVELOP_CPU_FUNCTIONS_THE_REFERENCE_RENAMES[:3],
               *("%s_on_cpu" % f
                 for f in QX_DEVELOP_CPU_FUNCTIONS_THE_REFERENCE_RENAMES[:3])]
    subprocess.run([*clang, *include, "-mexec-model=reactor",
                    *("-Wl,--export=" + name for name in exports),
                    "-o", str(ref), str(FIX / "ref.c"),
                    str(FIX / "ref_develop.c"),
                    str(ROOT / "quixote" / "engine" / "qx_gpu.c"),
                    *map(str, renamed),
                    *(str(ROOT / "libft" / source)
                      for source in LIBFT_SOURCES_A_PRINT_AND_ITS_OUTPUT_NEED),
                    "-lm"], check=True)
    return ref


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


def test_develop_band_on_the_gpu_is_the_c_up_to_f32_rounding(tmp_path):
    ref = build_reference_with_qx_develop_cpu_renamed_on_cpu(tmp_path)
    lines = run_check_page_in_chromium(tmp_path, "check_develop.html", ref)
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


WWW = ROOT / "quixote" / "www"
CLI = ROOT / "quixote" / "cli"
THE_GPU_DID_NOT_OPEN = 3
QX_FOUND_NO_HARDWARE_ADAPTER = ("wgpu-native found no GPU",
                                "wgpu-native runs on the CPU here")
DUST_CASE_COUNT = 2
LARGEST_STEP_TINT_AND_NAGA_ROUND_APART = 1
SHARE_OF_SAMPLES_TINT_AND_NAGA_MAY_ROUND_APART = 0.005
PAGE_FILES_THE_DUST_CHECK_LOADS = ("log.js", "dust.js", "dust.bin",
                                   "ftweb.js", "ftweb.wasm", "gpu.js",
                                   "dust_wgsl.js")


@pytest.fixture(scope="module")
def wgpu_native_build(tmp_path_factory):
    return tmp_path_factory.mktemp("qx-on-wgpu-native")


def build_harness_on_wgpu_native(build, name, cli_units):
    on_wgpu_native = ["-C", CLI, "BUILD=%s" % build,
                      "WGPU_NATIVE_DIR=%s" % WGPU_NATIVE_DIR]
    units = " ".join("$(BUILD)/%s.o" % unit for unit in cli_units)
    r = run_make("-s", *on_wgpu_native, "--eval",
                 "qx-harness-link: ; @echo '$(INC)|%s "
                 "$(GPU_OBJ) $(ENGINE_OBJ) $(LIBFT)/libft.a|$(WGPU_LIBS)'"
                 % units, "qx-harness-link")
    assert r.returncode == 0, r.stdout + r.stderr
    include, inputs, libraries = r.stdout.strip().split("|")
    r = run_make("-j2", *on_wgpu_native, *inputs.split())
    assert r.returncode == 0, r.stdout + r.stderr
    harness = build / name
    subprocess.run(["cc", "-std=c99", "-O2", "-pthread", *include.split(),
                    "-o", str(harness), str(FIX / (name + ".c")),
                    *inputs.split(), *libraries.split(), "-lm"],
                   cwd=CLI, check=True)
    return harness


@pytest.mark.dust
@pytest.mark.skipif(not ON_GPU or not WGPU_NATIVE_DIR,
                    reason="the GPU tier's: FT_TEST_GPU=1 and WGPU_NATIVE_DIR "
                           "(wgpu-native v29.0.1.1, quixote/cli/README.md)")
@pytest.mark.timeout(300)
def test_qx_removes_dust_as_the_page_does_on_the_same_gpu(
        wgpu_native_build, tmp_path):
    harness = build_harness_on_wgpu_native(wgpu_native_build, "qx_dust_frames",
                                           ["qx_cli_dust"])
    cleaned = [tmp_path / ("qx_%d.bin" % n) for n in range(DUST_CASE_COUNT)]
    r = subprocess.run([str(harness), *map(str, cleaned)],
                       env=dict(os.environ, QX_DUST_BIN=str(WWW / "dust.bin")),
                       capture_output=True, text=True, timeout=120)
    if r.returncode == THE_GPU_DID_NOT_OPEN and \
            r.stderr.startswith(QX_FOUND_NO_HARDWARE_ADAPTER):
        pytest.skip("qx has no hardware adapter: " + r.stderr.strip())
    assert r.returncode == 0, r.stderr
    qx_adapter = r.stdout.strip()
    r = run_make("-C", ROOT / "quixote" / "engine", "www",
                 "WASI_SDK=%s" % WASI_SDK)
    assert r.returncode == 0, r.stdout + r.stderr
    served = {name: WWW / name for name in PAGE_FILES_THE_DUST_CHECK_LOADS}
    served.update({path.name: path for path in cleaned})
    page = json.loads(posted_by_page_in_chromium(
        tmp_path, "check_dust.html", served))
    assert "error" not in page, page["error"]
    print("qx on", qx_adapter, "| the page on", page["adapter"])
    assert len(page["outputs"]) == DUST_CASE_COUNT, page
    for case in page["outputs"]:
        print(json.dumps(case))
        assert case["qxSamples"] == case["samples"], case
        assert case["largest"] <= LARGEST_STEP_TINT_AND_NAGA_ROUND_APART, case
        assert case["differing"] <= case["samples"] * \
            SHARE_OF_SAMPLES_TINT_AND_NAGA_MAY_ROUND_APART, case


PAGE_FILES_THE_ORIENT_CHECK_LOADS = ("ftweb.js", "ftweb.wasm", "gpu.js",
                                     "orient_wgsl.js")
GPU_AGAINST_THE_NUMPY_REFERENCE_PER_PROBABILITY = 1e-5
STAND_IN_CUTOFF_THAT_TURNS_EVERY_SURE_FRAME = 0.0
STAND_IN_LOGITS_SPREAD_OVER_CLASSES = 4.0


def three_frame_preview(tmp_path):
    return write_synthetic_preview(
        tmp_path / "pv", PREVIEW_FRAMES_START_LENGTH_MM[:3], lines=2480)


def stand_in_and_preview(tmp_path):
    preview = three_frame_preview(tmp_path)
    stand_in = write_stand_in(tmp_path / "stand_in.bin",
                              STAND_IN_CUTOFF_THAT_TURNS_EVERY_SURE_FRAME,
                              logit_scale=STAND_IN_LOGITS_SPREAD_OVER_CLASSES)
    return stand_in, preview


def page_orients_on_the_gpu(tmp_path, stand_in, preview):
    r = run_make("-C", ROOT / "quixote" / "engine", "www",
                 "WASI_SDK=%s" % WASI_SDK)
    assert r.returncode == 0, r.stdout + r.stderr
    served = {name: WWW / name for name in PAGE_FILES_THE_ORIENT_CHECK_LOADS}
    holders = tmp_path / "holders.json"
    holders.write_text(SCAN_SERVER_HOLDERS)
    served.update({"stand_in.bin": stand_in, "holders.json": holders,
                   "pv.raw": Path(str(preview) + ".raw"),
                   "pv.raw.cal": Path(str(preview) + ".raw.cal"),
                   "pv.raw.txt": Path(str(preview) + ".raw.txt")})
    page = json.loads(posted_by_page_in_chromium(
        tmp_path, "check_orient.html", served))
    assert "error" not in page, page["error"]
    assert len(page["frames"]) == 3, page["frames"]
    return page


@pytest.mark.skipif(not ON_GPU,
                    reason="the GPU tier's: FT_TEST_GPU=1")
@pytest.mark.timeout(300)
def test_the_page_orients_preview_frames_as_the_numpy_reference(tmp_path):
    stand_in, preview = stand_in_and_preview(tmp_path)
    page = page_orients_on_the_gpu(tmp_path, stand_in, preview)
    print("the page on", page["adapter"])
    assert page["adapter"] and len(page["frames"]) == len(page["shown"])
    network = stand_in.read_bytes()
    for frame in page["frames"]:
        shown = page["shown"][str(frame["n"])]
        want = reference_probabilities(network, base64.b64decode(shown["rgba"]),
                                       shown["width"], shown["height"])
        print(frame["n"], frame["p"], want)
        for got, wanted in zip(frame["p"], want):
            assert abs(got - wanted) <= \
                GPU_AGAINST_THE_NUMPY_REFERENCE_PER_PROBABILITY, (frame, want)
        top = max(range(4), key=lambda k: want[k])
        assert frame["rotate"] == 90 * top
    assert page["rotations"] == [f["rotate"] for f in page["frames"]]


@pytest.mark.dust
@pytest.mark.skipif(not ON_GPU or not WGPU_NATIVE_DIR,
                    reason="the GPU tier's: FT_TEST_GPU=1 and WGPU_NATIVE_DIR "
                           "(wgpu-native v29.0.1.1, quixote/cli/README.md)")
@pytest.mark.timeout(300)
def test_qx_turns_preview_frames_as_the_page_does_on_the_same_gpu(
        wgpu_native_build, tmp_path):
    stand_in, preview = stand_in_and_preview(tmp_path)
    harness = build_harness_on_wgpu_native(wgpu_native_build, "qx_orient_frames",
                                           ["qx_cli_orient", "qx_cli_engine"])
    holders = tmp_path / "harness_holders.json"
    holders.write_text(SCAN_SERVER_HOLDERS)
    r = subprocess.run([str(harness), str(preview), str(stand_in),
                        str(holders)],
                       capture_output=True, text=True, timeout=120)
    if r.returncode == THE_GPU_DID_NOT_OPEN and \
            r.stderr.startswith(QX_FOUND_NO_HARDWARE_ADAPTER):
        pytest.skip("qx has no hardware adapter: " + r.stderr.strip())
    assert r.returncode == 0, r.stderr
    qx_adapter, said = r.stdout.strip().split("\n", 1)
    qx = json.loads(said)["frames"]
    page = page_orients_on_the_gpu(tmp_path, stand_in, preview)
    print("qx on", qx_adapter, "| the page on", page["adapter"])
    assert [(f["n"], f["rotate"]) for f in qx] == \
        [(f["n"], f["rotate"]) for f in page["frames"]]
    assert len(qx) == len(page["shown"])
    for ours, theirs in zip(qx, page["frames"]):
        print(json.dumps(ours), json.dumps(theirs))
        for a, b in zip(ours["p"], theirs["p"]):
            assert abs(a - b) <= GPU_AGAINST_THE_NUMPY_REFERENCE_PER_PROBABILITY


@pytest.mark.skipif(not ON_GPU,
                    reason="the GPU tier's: FT_TEST_GPU=1")
@pytest.mark.timeout(300)
def test_an_eight_bit_network_orients_as_its_float_twin(tmp_path):
    eight, twin = write_eight_bit_stand_in_and_its_float_twin(
        tmp_path, STAND_IN_CUTOFF_THAT_TURNS_EVERY_SURE_FRAME)
    preview = three_frame_preview(tmp_path)
    (tmp_path / "eight").mkdir()
    (tmp_path / "twin").mkdir()
    pages = [page_orients_on_the_gpu(tmp_path / name, network, preview)
             for name, network in (("eight", eight), ("twin", twin))]
    assert pages[0]["frames"] == pages[1]["frames"]
    network = eight.read_bytes()
    for frame in pages[0]["frames"]:
        shown = pages[0]["shown"][str(frame["n"])]
        want = reference_probabilities(network, base64.b64decode(shown["rgba"]),
                                       shown["width"], shown["height"])
        for got, wanted in zip(frame["p"], want):
            assert abs(got - wanted) <= \
                GPU_AGAINST_THE_NUMPY_REFERENCE_PER_PROBABILITY, (frame, want)


STAND_IN_CUTOFF_THAT_TURNS_EVERY_FRAME_NOT_UPRIGHT = 0.0
STAND_IN_SURE_LOGITS = 40.0
QX_PREVIEW_OF_THE_TEST_STRIP_MOST_S = 240
TURNS = (90, 180, 270)


@pytest.fixture(scope="module")
def qx_on_wgpu_native(wgpu_native_build):
    build = wgpu_native_build
    on_wgpu_native = ["-C", CLI, "BUILD=%s" % build,
                      "WGPU_NATIVE_DIR=%s" % WGPU_NATIVE_DIR]
    r = run_make("-s", *on_wgpu_native, "--eval",
                 "qx-link: ; @echo '$(BUILD)/qx.o $(CLI_OBJ) $(GPU_OBJ) "
                 "$(ENGINE_OBJ) $(LIBFT)/libft.a $(MBEDTLS_ARCHIVES)|"
                 "$(TLS_LIBS) $(WGPU_LIBS)'", "qx-link")
    assert r.returncode == 0, r.stdout + r.stderr
    inputs, libraries = r.stdout.strip().split("|")
    r = run_make("-j4", *on_wgpu_native, *inputs.split())
    assert r.returncode == 0, r.stdout + r.stderr
    qx_path = build / "qx"
    subprocess.run(["cc", "-pthread", "-o", str(qx_path), *inputs.split(),
                    *libraries.split(), "-lm"], cwd=CLI, check=True)
    return qx_path


@pytest.fixture
def test_strip(tools, tmp_path):
    s = Server(tools[0], tmp_path, alive_ms=ALIVE_MS_LONGER_THAN_A_PREVIEW,
               env={"FTIO_FAKE_FILM": "strip"})
    s.wait_for(lambda: has_the_first_open_sent_its_inquiry(s))
    yield s
    s.close()


def scanned_of(record):
    return [f for f in record["frames"] if f["out"]]


@pytest.mark.dust
@pytest.mark.skipif(not ON_GPU or not WGPU_NATIVE_DIR,
                    reason="the GPU tier's: FT_TEST_GPU=1 and WGPU_NATIVE_DIR "
                           "(wgpu-native v29.0.1.1, quixote/cli/README.md)")
@pytest.mark.timeout(600)
def test_dust_without_a_frame_goes_through_every_preview_of_a_folder(
        tools, scanned_at_1220, qx_on_wgpu_native, tmp_path):
    folder = tmp_path / "library"
    shutil.copytree(scanned_at_1220.parent.parent, folder)
    at = folder / "scans" / scanned_at_1220.name
    add_preview_2_whose_only_frame_is_7(at, FIRST_RECORD, "raw/preview1.dng")
    before = files_and_their_bytes(at)
    r = subprocess.run([str(qx_on_wgpu_native), "--library", str(folder),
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
        tools, qx_on_wgpu_native, test_strip, tmp_path):
    stand_in = write_stand_in(
        tmp_path / "orient.bin",
        STAND_IN_CUTOFF_THAT_TURNS_EVERY_FRAME_NOT_UPRIGHT,
        logit_scale=STAND_IN_SURE_LOGITS)
    folder = library(tools, tmp_path)
    r = subprocess.run(
        [str(qx_on_wgpu_native), *address_options(test_strip), "--json",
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


@pytest.mark.skipif(not ON_GPU,
                    reason="the GPU tier's: FT_TEST_GPU=1")
@pytest.mark.timeout(300)
def test_voting_leaves_a_frame_a_rotation_blind_network_would_turn(tmp_path):
    stand_in = rotation_blind_stand_in_sure_of_90(tmp_path / "blind.bin")
    preview = three_frame_preview(tmp_path)
    page = page_orients_on_the_gpu(tmp_path, stand_in, preview)
    network = stand_in.read_bytes()
    assert page["frames"]
    for frame in page["frames"]:
        shown = page["shown"][str(frame["n"])]
        rgba = base64.b64decode(shown["rgba"])
        single = reference_probabilities(network, rgba, shown["width"],
                                         shown["height"], vote=False)
        assert max(single) == single[1] >= ROTATION_BLIND_CUTOFF
        assert frame["rotate"] == 0
        for got in frame["p"]:
            assert abs(got - 1 / CLASSES) <= \
                GPU_AGAINST_THE_NUMPY_REFERENCE_PER_PROBABILITY, frame
    assert page["rotations"] == [0] * len(page["frames"])
