# SPDX-License-Identifier: GPL-2.0-or-later
import importlib.util
import subprocess
import sys
from pathlib import Path

import pytest

from tests.conftest import ROOT

EMBED_PAGE = ROOT / "sancho" / "pico" / "embed_page.py"
INDEX_HTML = (
    '<head><script src="first.js" defer></script>'
    '<script src="second.js" defer></script></head>\n'
    "<body><script>window.inline = 1;</script></body>\n"
)


def load_embed_page():
    spec = importlib.util.spec_from_file_location("embed_page", EMBED_PAGE)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def write_page(www: Path, index_html=INDEX_HTML):
    (www / "index.html").write_text(index_html)
    (www / "first.js").write_text('"use strict";\nconst one = 1;')
    (www / "second.js").write_text('"use strict";\nconst two = one + 1;\n')
    return sorted(p for p in www.iterdir())


def test_the_deferred_scripts_load_as_one_bundle_in_their_order(tmp_path):
    embed_page = load_embed_page()
    files = write_page(tmp_path)
    by_name = embed_page.page_bytes_by_name(tmp_path, files)
    index_html = by_name["index.html"].decode()
    assert index_html.count("<script src=") == 1
    assert index_html.startswith('<head><script src="page.js" defer></script>')
    assert "<script>window.inline = 1;</script>" in index_html
    assert by_name["page.js"].decode() == (
        '"use strict";\nconst one = 1;\n;\n"use strict";\nconst two = one + 1;\n')


def test_a_bundled_file_stays_served_only_if_a_page_file_loads_it(tmp_path):
    embed_page = load_embed_page()
    files = write_page(tmp_path)
    (tmp_path / "worker.js").write_text('importScripts("second.js");\n')
    files = sorted(tmp_path.iterdir())
    by_name = embed_page.page_bytes_by_name(tmp_path, files)
    assert "first.js" not in by_name
    assert by_name["second.js"] == (tmp_path / "second.js").read_bytes()


def test_a_bundled_file_that_names_itself_as_a_worker_stays_served(tmp_path):
    embed_page = load_embed_page()
    files = write_page(tmp_path)
    (tmp_path / "first.js").write_text('const w = new Worker("first.js");\n')
    by_name = embed_page.page_bytes_by_name(tmp_path, files)
    assert by_name["first.js"] == (tmp_path / "first.js").read_bytes()
    assert "second.js" not in by_name


def test_the_real_page_serves_only_the_bundled_files_its_workers_load():
    embed_page = load_embed_page()
    www = ROOT / "quixote" / "www"
    by_name = embed_page.page_bytes_by_name(
        www, sorted(p for p in www.iterdir() if p.is_file()))
    bundled = embed_page.DEFERRED_LOCAL_SCRIPT.findall(
        (www / "index.html").read_text())
    assert sorted(set(bundled) & set(by_name)) == [
        "clock.js", "retry.js", "stream.js"]


def test_a_page_without_deferred_scripts_is_left_as_it_is(tmp_path):
    embed_page = load_embed_page()
    files = write_page(tmp_path, "<body><script>window.inline = 1;</script></body>\n")
    by_name = embed_page.page_bytes_by_name(tmp_path, files)
    assert "page.js" not in by_name
    assert by_name["index.html"] == (tmp_path / "index.html").read_bytes()


def test_a_page_file_named_like_the_bundle_is_refused(tmp_path):
    embed_page = load_embed_page()
    write_page(tmp_path)
    (tmp_path / "page.js").write_text("")
    with pytest.raises(SystemExit, match="has its own page.js"):
        embed_page.page_bytes_by_name(tmp_path, sorted(tmp_path.iterdir()))


def embed(www: Path, out: Path, *limits):
    return subprocess.run(
        [sys.executable, str(EMBED_PAGE), str(www), str(out), *limits],
        capture_output=True, text=True)


def an_embeddable_page(tmp_path: Path):
    www = tmp_path / "www"
    www.mkdir()
    write_page(www)
    for name in ("ftweb.js", "ftweb.wasm"):
        (www / name).write_bytes(b"")
    done = embed(www, tmp_path / "page.c")
    return www, int(done.stdout.split()[-3])


def test_a_page_over_its_soft_limit_warns_and_still_builds(tmp_path):
    www, total = an_embeddable_page(tmp_path)
    done = embed(www, tmp_path / "page.c", "--max", str(total),
                 "--soft", str(total - 1))
    assert done.returncode == 0
    assert "::warning::" in done.stdout and "soft limit" in done.stdout


def test_a_page_over_its_hard_limit_fails_the_build(tmp_path):
    www, total = an_embeddable_page(tmp_path)
    done = embed(www, tmp_path / "page.c", "--max", str(total - 1),
                 "--soft", str(total - 2))
    assert done.returncode != 0
    assert "hard limit" in done.stderr


def test_a_page_within_both_limits_builds_quietly(tmp_path):
    www, total = an_embeddable_page(tmp_path)
    done = embed(www, tmp_path / "page.c", "--max", str(total),
                 "--soft", str(total))
    assert done.returncode == 0
    assert "::warning::" not in done.stdout
