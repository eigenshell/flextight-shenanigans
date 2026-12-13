#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
import argparse
import json
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
WWW = ROOT / "quixote" / "www"
ENGINE = ROOT / "quixote" / "engine"
LIBFT = ROOT / "libft"
ROWS_PER_BAND = 64
THUMB_LONG_SIDE_PIXELS = 256
DESCRIPTION = ("Time re-developing a frame from its DNG on the page's engine, "
               "on the GPU.")
OUTPUT_LINE_FORMAT_HELP = (
    "prints one line per ppi: \"ppi megapixels seconds warm_seconds adapter\"; "
    "seconds runs from renderBegin to the end of renderEnd, as the page's "
    "worker does it, once the DNG is in the page; warm_seconds is the same "
    "frame again in the same page")
LINE = re.compile(r"(\d+) (\d+(?:\.\d+)?) (\d+(?:\.\d+)?) (\d+(?:\.\d+)?) (\S.*)")

PAGE = """<!doctype html>
<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<script src="gpu.js"></script>
<script>
"use strict";
const post = (body) => fetch("/result", { method: "POST", body: JSON.stringify(body) });
(async () => {
  try {
    const opened = await QxGpu.open();
    if (!opened.gpu) throw new Error(opened.error + ": " + opened.detail);
    if (QxGpu.isSoftwareAdapter(opened.gpu)) throw new Error("software adapter: " + opened.gpu.adapterName);
    const adapter = opened.gpu.adapterName;
    const worker = new Worker("ftweb.js"), waits = new Map();
    let next = 1;
    worker.onmessage = (m) => {
      const [ok, no] = waits.get(m.data.id);
      waits.delete(m.data.id);
      if (m.data.err) no(new Error(m.data.err)); else ok(m.data.r);
    };
    const ft = (op, transfer, ...a) => new Promise((ok, no) => {
      const id = next++;
      waits.set(id, [ok, no]);
      worker.postMessage({ id, op, a }, transfer);
    });
    const state = await ft("gpuState", []);
    if (!state.canDevelop) throw new Error("the page cannot develop on the GPU: " + state.why);
    const proxy = new Uint8Array(await (await fetch("proxy.bin")).arrayBuffer()),
      dng = new Uint8Array(await (await fetch("frame.bin")).arrayBuffer()),
      headBytes = await ft("dngHeadBytes", []),
      recipe = { frame: 1, emulsion: "generic-neg", paper: "", cmyd: [0, 0, 0, 0], rotate: 0, job: null,
                 thumb: %(thumb)d };
    const develop = async () => {
      const proxyCopy = proxy.slice(), head = dng.slice(0, headBytes), started = performance.now();
      const layout = await ft("renderBegin", [proxyCopy.buffer, head.buffer], recipe, proxyCopy, head, dng.length);
      const band = (row) => {
        const at = layout.data + row * layout.rowBytes,
          want = Math.min(%(rows)d, layout.rows - row) * layout.rowBytes;
        return dng.slice(at, at + want);
      };
      for (const op of ["renderMeasure", "renderRows"]) {
        let left = layout.rows;
        for (let row = 0; row < layout.rows; row += %(rows)d) {
          const rows = band(row);
          left = (await ft(op, [rows.buffer], rows)).left;
        }
        if (left) throw new Error(op + ": the engine still waits for " + left + " rows");
      }
      const end = await ft("renderEnd", []);
      if (!end.jpg.length) throw new Error("renderEnd made no JPEG");
      return { seconds: (performance.now() - started) / 1000, layout };
    };
    const cold = await develop(), warm = await develop();
    post({ adapter, seconds: cold.seconds, warm_seconds: warm.seconds,
           megapixels: cold.layout.columns * cold.layout.rows / 1e6 });
  } catch (e) {
    post({ error: String(e && e.message || e) });
  }
})();
</script>
"""


def format_develop_time_line(ppi, megapixels, seconds, warm_seconds, adapter):
    return "%d %.1f %.2f %.2f %s" % (ppi, megapixels, seconds, warm_seconds,
                                     adapter)


def parse_develop_time_line(line):
    found = LINE.fullmatch(line.strip())
    if not found:
        raise ValueError("not a develop time line: %r" % line)
    return {"ppi": int(found[1]), "megapixels": float(found[2]),
            "seconds": float(found[3]), "warm_seconds": float(found[4]),
            "adapter": found[5]}


def refuse_unless_the_test_helpers_import():
    sys.path.insert(0, str(ROOT))
    try:
        import numpy  # noqa: F401
        import tests.test_ftweb  # noqa: F401
        import tests.test_gpu  # noqa: F401
    except ImportError as e:
        raise SystemExit("develop_time: %s: run it as: uv run --extra test "
                         "python tools/develop_time.py ..." % e)


def make_the_engine():
    from tests.test_ftweb import WASI_SDK
    for cwd, *target in ((ENGINE,), (ENGINE, "www", "WASI_SDK=%s" % WASI_SDK),
                         (LIBFT, "test/window_dump")):
        subprocess.run(["make", "-s", "-C", str(cwd), *target], check=True)
    return ENGINE / "ftdev"


def make_the_proxy(ftdev, directory):
    from tests.test_ftweb import (PREVIEW_FRAMES_START_LENGTH_MM, stream_proxy,
                                  write_synthetic_preview)
    preview = write_synthetic_preview(
        directory / "preview", PREVIEW_FRAMES_START_LENGTH_MM[:3], lines=2480)
    stream_proxy(ftdev, preview, directory / "proxy.bin")
    return directory / "proxy.bin"


def make_the_dng(ftdev, directory, ppi):
    subprocess.run([str(LIBFT / "test" / "window_dump"),
                    str(directory / "job_win01"), str(ppi)], check=True)
    (directory / "strip.print").write_text(
        "emulsion = generic-neg\n\n[frame 1]\ncmyd = 0 0 0 0\n")
    (directory / "dng").mkdir()
    subprocess.run([str(ftdev), "--dng", "--frame", "1", "--print",
                    str(directory / "strip.print"), "-o", str(directory / "dng"),
                    str(directory / "job_win01.raw")],
                   check=True, capture_output=True)
    (directory / "job_win01.raw").unlink()
    return (directory / "dng" / "dng_frame01.dng").rename(
        directory / "frame.bin")


def develop_time_in_chromium(directory, proxy, dng, vk_device):
    from tests.test_gpu import (CHROME, MACHINE_GPU_WEBGPU_FLAGS,
                                posted_by_page_in_chromium)
    import os
    if CHROME is None:
        raise SystemExit("develop_time: needs Chromium")
    page = directory / "develop_time.html"
    page.write_text(PAGE % {"rows": ROWS_PER_BAND,
                            "thumb": THUMB_LONG_SIDE_PIXELS})
    environment = dict(os.environ)
    if vk_device:
        environment["MESA_VK_DEVICE_SELECT"] = vk_device + "!"
        environment["MESA_VK_DEVICE_SELECT_FORCE_DEFAULT_DEVICE"] = "1"
    posted = posted_by_page_in_chromium(
        directory, "develop_time.html",
        {"ftweb.js": WWW / "ftweb.js", "gpu.js": WWW / "gpu.js",
         "ftweb.wasm": WWW / "ftweb.wasm", "proxy.bin": proxy,
         "frame.bin": dng}, page_path=page, environment=environment,
        webgpu_flags=MACHINE_GPU_WEBGPU_FLAGS,
        timeout_seconds=1800)
    return json.loads(posted)


def main(argv=None):
    parser = argparse.ArgumentParser(
        usage="uv run --extra test python tools/develop_time.py [-h] "
        "[--ppi PPI [PPI ...]] [--vk-device VK_DEVICE]",
        description=DESCRIPTION, epilog=OUTPUT_LINE_FORMAT_HELP)
    parser.add_argument("--ppi", type=int, nargs="+", default=[1730, 6300])
    parser.add_argument("--vk-device", help="vendor:device of the Vulkan "
                        "device to run on, e.g. 1002:164e (default: the "
                        "system's)")
    args = parser.parse_args(argv)
    refuse_unless_the_test_helpers_import()
    ftdev = make_the_engine()
    for ppi in args.ppi:
        directory = Path(tempfile.mkdtemp(prefix="develop_time_"))
        try:
            proxy = make_the_proxy(ftdev, directory)
            dng = make_the_dng(ftdev, directory, ppi)
            said = develop_time_in_chromium(directory, proxy, dng,
                                            args.vk_device)
        finally:
            shutil.rmtree(directory, ignore_errors=True)
        if "error" in said:
            raise SystemExit("develop_time: %d ppi: %s" % (ppi, said["error"]))
        print(format_develop_time_line(ppi, said["megapixels"],
                                       said["seconds"], said["warm_seconds"],
                                       said["adapter"]), flush=True)


if __name__ == "__main__":
    main()
