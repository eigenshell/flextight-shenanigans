# SPDX-License-Identifier: GPL-2.0-or-later
"""The page's GPU step (quixote/engine/qx_gpu.c + quixote/www/gpu.js)
against libft's C, in a headless Chromium on SwiftShader's WebGPU (with
FT_TEST_GPU=1 on the machine's GPU): the sensor noise reduction
(Anscombe and Gaussian profiles), whole and in bands, NaN and inf in the
input, a frame too small passed through (f32 on the GPU, double between
steps in C: a relative 1e-4). Skipped without the wasi-sdk or
Chromium."""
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
# WebGPU on SwiftShader (the CPU: the same everywhere, CI included), or
# with FT_TEST_GPU=1 on the machine's GPU: GL through ANGLE on EGL, WebGPU
# on Vulkan, the GPU sandbox kept (Chromium 158 on RADV: ANGLE on Vulkan
# crashes its GPU process; tests/fixtures/ftwebd/page_e2e.mjs has the same)
ON_GPU = os.environ.get("FT_TEST_GPU") == "1"
WEBGPU_FLAGS = (["--enable-unsafe-webgpu", "--ignore-gpu-blocklist",
                 "--use-gl=angle", "--use-angle=gl-egl",
                 "--enable-features=Vulkan"] if ON_GPU
                else ["--disable-gpu", "--enable-unsafe-webgpu"])
# the page's build renames these in ft_nr.c (quixote/engine/Makefile)
GPU_STEPS = ("ft_reduce_sensor_noise", "ft_get_noise_reduction_scratch_bytes",
             "ft_reduce_grain")


def serve(files, results):
    """files (served name -> path) on 127.0.0.1; a POST to /result lands
    in results"""
    class Handler(http.server.BaseHTTPRequestHandler):
        def do_GET(self):
            path = files.get(self.path.lstrip("/"))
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


def build_reference(tmp_path):
    """ref.wasm: qx_gpu.c and libft's NR, its functions renamed *_on_cpu
    (as the page's build renames them away)"""
    clang = [str(WASI_SDK / "bin" / "clang"), "--target=wasm32-wasip1",
             "-std=c99", "-O2"]
    include = ["-I", str(ROOT / "libft" / "science"), "-I",
               str(ROOT / "libft" / "core")]
    renamed = tmp_path / "ft_nr.o"
    subprocess.run([*clang, *include,
                    *("-D%s=%s_on_cpu" % (f, f) for f in GPU_STEPS),
                    "-c", "-o", str(renamed),
                    str(ROOT / "libft" / "science" / "ft_nr.c")], check=True)
    ref = tmp_path / "ref.wasm"
    exports = ["ref_alloc", "ft_get_noise_reduction_scratch_bytes_on_cpu",
               "ft_reduce_sensor_noise", "ft_reduce_sensor_noise_on_cpu"]
    subprocess.run([*clang, *include, "-mexec-model=reactor",
                    *("-Wl,--export=" + name for name in exports),
                    "-o", str(ref), str(FIX / "ref.c"),
                    str(ROOT / "quixote" / "engine" / "qx_gpu.c"),
                    str(renamed), str(ROOT / "libft" / "core" / "ft.c"),
                    str(ROOT / "libft" / "science" / "ft_atrous.c"),
                    str(ROOT / "libft" / "core" / "ft_stats.c"), "-lm"],
                   check=True)
    return ref


def test_gpu_noise_reduction_is_libft_c(tmp_path):
    ref = build_reference(tmp_path)
    results = []
    server = serve({"check.html": FIX / "check.html", "ref.wasm": ref,
                    "gpu.js": ROOT / "quixote" / "www" / "gpu.js"}, results)
    profile = tempfile.mkdtemp(dir=tmp_path)
    chrome = subprocess.Popen(
        [CHROME, "--headless=new", *WEBGPU_FLAGS,
         "--no-first-run", "--user-data-dir=" + profile,
         "http://127.0.0.1:%d/check.html" % server.server_address[1]],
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
    assert len(lines) == 5 and lines[0].startswith("adapter "), lines
    # the adapter asked for: never a silent fall back to the CPU
    adapter = json.loads(lines[0][len("adapter "):])
    if ON_GPU:
        assert adapter["architecture"] != "swiftshader" and \
            not adapter["fallback"], adapter
    else:
        assert adapter["architecture"] == "swiftshader", adapter
    for line in lines[1:]:
        name, worst, moved = line.rsplit(" ", 2)
        assert float(worst) < 1e-4, line
        # the C changed the frame (the small one passes through)
        assert (float(moved) == 0) == (name == "small"), line
