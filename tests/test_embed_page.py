# SPDX-License-Identifier: GPL-2.0-or-later
import importlib.util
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


def test_the_bundled_files_stay_served_for_workers_that_load_them(tmp_path):
    embed_page = load_embed_page()
    files = write_page(tmp_path)
    by_name = embed_page.page_bytes_by_name(tmp_path, files)
    assert by_name["first.js"] == (tmp_path / "first.js").read_bytes()
    assert by_name["second.js"] == (tmp_path / "second.js").read_bytes()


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
