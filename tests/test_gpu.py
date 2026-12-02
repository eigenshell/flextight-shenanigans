# SPDX-License-Identifier: GPL-2.0-or-later
import http.server
import json
import os
import shutil
import subprocess
import tempfile
import threading
from pathlib import Path

import pytest

from tests.test_ftweb import WASI_SDK

ROOT = Path(__file__).resolve().parent.parent
FIX = ROOT / "tests" / "fixtures" / "gpu"
CHROME = next((c for c in (shutil.which(n) for n in (
    "chromium", "chromium-browser", "google-chrome", "google-chrome-stable"))
    if c), None)
pytestmark = pytest.mark.skipif(
    CHROME is None or not (WASI_SDK / "bin" / "clang").exists(),
    reason="needs Chromium and the wasi-sdk (WASI_SDK)")
ON_GPU = os.environ.get("FT_TEST_GPU") == "1"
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
RELATIVE_TOLERANCE_F32_ON_GPU_AGAINST_DOUBLE_IN_C = 1e-4
FT_NR_CPU_FUNCTIONS_THE_REFERENCE_RENAMES = (
    "ft_reduce_sensor_noise", "ft_get_noise_reduction_scratch_bytes",
             "ft_reduce_grain")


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
                ".wasm": "application/wasm"}[path.suffix])
            self.end_headers()
            self.wfile.write(body)

        def do_POST(self):
            length = int(self.headers["content-length"])
            results.append(self.rfile.read(length).decode())
            self.send_response(200)
            self.end_headers()

        def log_message(self, *args):
            pass

    server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    threading.Thread(target=server.serve_forever, daemon=True).start()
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


def run_check_page_in_chromium(tmp_path, page, ref):
    results = []
    server = serve_on_localhost_collecting_posts({
        page: FIX / page, "ref.wasm": ref,
        "gpu.js": ROOT / "quixote" / "www" / "gpu.js"}, results)
    profile = tempfile.mkdtemp(dir=tmp_path)
    chrome = subprocess.Popen(
        [CHROME, "--headless=new", *WEBGPU_FLAGS,
         *SANDBOX_OFF_AS_CHROMIUM_REFUSES_IT_TO_ROOT_IN_CI_CONTAINERS,
         "--no-first-run", "--user-data-dir=" + profile,
         "http://127.0.0.1:%d/%s" % (server.server_address[1], page)],
        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    try:
        for _ in range(1200):
            if results or chrome.poll() is not None:
                break
            threading.Event().wait(0.1)
    finally:
        chrome.kill()
        chrome.wait()
        server.shutdown()
    assert results, "no result from the page"
    lines = results[0].splitlines()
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
