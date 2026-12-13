# SPDX-License-Identifier: GPL-2.0-or-later
import json
import subprocess
import sys

from tests.conftest import ROOT

CHECK = ROOT / "sancho" / "pico" / "check_image_budget.py"
EMBED_PAGE = ROOT / "sancho" / "pico" / "embed_page.py"
SLOT_BYTES = 1000
FIRMWARE_MAX_BYTES = 600


def check(tmp_path, image_bytes, page_bytes):
    image = tmp_path / "sancho_pico.bin"
    image.write_bytes(b"\0" * image_bytes)
    page_c = tmp_path / "sc_pico_page.c"
    page_c.write_text(
        f'  {{"a.js", "text/javascript", "\\"00\\"", file_0, {page_bytes}u}},\n'
        f"const uint32_t sc_pico_page_gzipped_bytes = {page_bytes}u;\n")
    return subprocess.run(
        [sys.executable, str(CHECK), str(image), str(page_c),
         "--slot", str(SLOT_BYTES), "--firmware-max", str(FIRMWARE_MAX_BYTES)],
        capture_output=True, text=True)


def test_an_image_within_its_slot_and_firmware_limit_passes(tmp_path):
    done = check(tmp_path, image_bytes=1000, page_bytes=400)
    assert done.returncode == 0
    assert "firmware 600 of 600" in done.stdout


def test_firmware_over_its_limit_fails_even_with_room_in_the_slot(tmp_path):
    done = check(tmp_path, image_bytes=900, page_bytes=299)
    assert done.returncode != 0
    assert "firmware without the page is 601" in done.stderr


def test_an_image_over_its_ota_slot_fails(tmp_path):
    done = check(tmp_path, image_bytes=1001, page_bytes=500)
    assert done.returncode != 0
    assert "over an OTA slot's 1000" in done.stderr


def test_a_page_c_without_its_size_fails(tmp_path):
    image = tmp_path / "sancho_pico.bin"
    image.write_bytes(b"\0")
    page_c = tmp_path / "sc_pico_page.c"
    page_c.write_text("")
    done = subprocess.run(
        [sys.executable, str(CHECK), str(image), str(page_c),
         "--slot", "1", "--firmware-max", "1"], capture_output=True, text=True)
    assert done.returncode != 0
    assert "names no page size" in done.stderr


def test_the_report_carries_the_sizes_of_a_real_embedded_page(tmp_path):
    www = tmp_path / "www"
    www.mkdir()
    for name, text in (("index.html", "<p>hi</p>"), ("ftweb.js", "x"),
                       ("ftweb.wasm", "")):
        (www / name).write_text(text)
    page_c = tmp_path / "sc_pico_page.c"
    subprocess.run([sys.executable, str(EMBED_PAGE), str(www), str(page_c)],
                   check=True, capture_output=True)
    image = tmp_path / "sancho_pico.bin"
    image.write_bytes(b"\0" * 5000)
    out = tmp_path / "flash_budget.json"
    subprocess.run(
        [sys.executable, str(CHECK), str(image), str(page_c), "--slot",
         "9000", "--firmware-max", "9000", "--page-soft", "4000",
         "--page-hard", "4500", "--report", str(out)],
        check=True, capture_output=True)
    report = json.loads(out.read_text())
    assert set(report["page_file_bytes"]) == {"index.html", "ftweb.js",
                                              "ftweb.wasm"}
    assert sum(report["page_file_bytes"].values()) == report["page_bytes"]
    assert report["firmware_bytes"] == 5000 - report["page_bytes"]
    assert (report["page_soft_bytes"], report["page_hard_bytes"]) == (4000,
                                                                      4500)


def test_embedding_the_same_page_twice_gives_the_same_bytes(tmp_path):
    www = tmp_path / "www"
    www.mkdir()
    for name, text in (("index.html", "<p>hi</p>"), ("ftweb.js", "x" * 999),
                       ("ftweb.wasm", "")):
        (www / name).write_text(text)
    outputs = []
    for run in range(2):
        out = tmp_path / f"page{run}.c"
        subprocess.run([sys.executable, str(EMBED_PAGE), str(www), str(out)],
                       check=True, capture_output=True)
        outputs.append(out.read_bytes())
    assert outputs[0] == outputs[1]


def test_a_page_whose_files_miss_its_total_fails(tmp_path):
    image = tmp_path / "sancho_pico.bin"
    image.write_bytes(b"\0")
    page_c = tmp_path / "sc_pico_page.c"
    page_c.write_text("const uint32_t sc_pico_page_gzipped_bytes = 5u;\n")
    done = subprocess.run(
        [sys.executable, str(CHECK), str(image), str(page_c),
         "--slot", "9", "--firmware-max", "9"], capture_output=True, text=True)
    assert done.returncode != 0
    assert "add up to 0, not its 5" in done.stderr
