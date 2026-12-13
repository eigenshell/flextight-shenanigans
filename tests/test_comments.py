# SPDX-License-Identifier: GPL-2.0-or-later
import importlib.util
from pathlib import Path

import pytest

spec = importlib.util.spec_from_file_location(
    "comments", Path(__file__).parent.parent / ".forgejo/comments.py")
comments = importlib.util.module_from_spec(spec)
spec.loader.exec_module(comments)


def flagged(path, text):
    return [(number, line.strip())
            for number, line in comments.find_comments(path, text)
            if comments.strip_markers(line) and not comments.is_allowed(line)]


def test_a_line_comment_in_a_wgsl_template_literal_is_found():
    text = ("const DEVELOP_SHADER = `\n"
            "fn f() -> f32 {\n"
            "  // f32 where the C is in double\n"
            "  return 1.0 / 2.0;\n"
            "}\n"
            "`;\n")
    assert flagged("gpu.js", text) == [(3, "// f32 where the C is in double")]


def test_a_block_comment_in_a_wgsl_template_literal_is_found():
    text = ("const pyramidWgsl =\n"
            "  `const SCALES = 5u; /* five */\n"
            "/* and\n"
            "   more */\n"
            "`;\n")
    assert flagged("gpu.js", text) == [(2, "/* five */"), (3, "/* and"),
                                       (4, "more */")]


def test_a_template_literal_a_name_does_not_call_code_is_text():
    text = ("const message = `see https://example.org/a // b`;\n"
            "const objs = `/* not code */`;\n")
    assert flagged("page.js", text) == []


def test_a_url_in_a_string_inside_a_js_template_is_not_a_comment():
    text = 'const workerJs = `const url = "https://example.org/";`;\n'
    assert flagged("gpu.js", text) == []


def test_a_js_comment_in_a_python_string_named_js_is_found():
    text = ('LOST_GPU_IN_NODE_JS = r"""\n'
            "const url = 'https://example.org/';\n"
            "// a GPU that dies on the second band\n"
            "run();\n"
            '"""\n')
    assert flagged("test_x.py", text) == [
        (3, "// a GPU that dies on the second band")]


def test_a_js_comment_in_a_python_string_after_node_e_is_found():
    text = ('import subprocess\n'
            'subprocess.run([NODE, "-e", "run(); /* why */"])\n')
    assert flagged("test_x.py", text) == [(2, "/* why */")]


def test_a_python_string_that_is_not_code_is_text():
    text = ('URL = "https://example.org/a//b"\n'
            'GLOB = "*/*.rec"\n'
            'subprocess.run(["sed", "-e", "s//x/", path])\n')
    assert flagged("test_x.py", text) == []


def test_a_url_in_a_js_string_inside_a_python_js_string_is_not_a_comment():
    text = 'OPEN_JS = "fetch(\'http://127.0.0.1:8080/\')"\n'
    assert flagged("test_x.py", text) == []


@pytest.mark.parametrize("name, language", [
    ("DEVELOP_SHADER", "shader"), ("developShader", "shader"),
    ("common_wgsl", "shader"), ("js", "js"), ("LOST_GPU_IN_NODE_JS", "js"),
    ("calls_with_bytes_as_uint8arrays_js", "js"), ("objs", None),
    ("SHADERS_SEEN", None), ("description", None)])
def test_the_last_word_of_a_name_says_whether_its_string_is_code(
        name, language):
    assert comments.code_language_a_name_says(name) == language


def test_a_js_comment_in_a_string_bound_to_a_js_parameter_is_found():
    text = ("def run(wasm, body_js, data=None):\n"
            "    return body_js\n"
            "run(wasm, \"return 1; // positional\")\n"
            "run(wasm, data=\"// data\",\n"
            "    body_js=\"return 2; /* keyword */\")\n")
    assert flagged("test_x.py", text) == [(3, "// positional"),
                                          (5, "/* keyword */")]


def test_a_string_bound_to_a_parameter_of_an_unknown_function_is_text():
    text = 'other(wasm, "a // b", body_js="c // d")\n'
    assert flagged("test_x.py", text) == []


def test_an_apostrophe_in_a_wgsl_comment_does_not_hide_the_next_one():
    text = ("const DEVELOP_SHADER = `\n"
            "// the print's curve\n"
            "fn f() {}\n"
            "// the C's double\n"
            "`;\n")
    assert flagged("gpu.js", text) == [(2, "// the print's curve"),
                                       (4, "// the C's double")]
    wgsl_file = "// it's\nconst A = 1;\n// that's\n"
    assert flagged("common.wgsl", wgsl_file) == [(1, "// it's"),
                                                 (3, "// that's")]


def test_a_template_opened_below_its_name_counts_lines_from_the_backtick():
    text = ("\"use strict\";\n"
            "\n"
            "const JPEG_SHADER =\n"
            "  `\n"
            "\n"
            "fn g() {}\n"
            "  // seventh line\n"
            "`;\n")
    assert flagged("gpu.js", text) == [(7, "// seventh line")]


def test_an_annotated_name_without_a_value_is_no_code_string():
    assert flagged("tool.py", "page_js: str\n") == []


def test_python_comments_and_docstrings_are_still_found():
    text = '#!/usr/bin/env python3\nx = 1  # why\ndef f():\n    """doc"""\n'
    assert flagged("tool.py", text) == [(2, "# why"), (4, '"""doc"""')]


def test_js_comments_outside_strings_are_still_found_and_regexes_skipped():
    text = ("// SPDX-License-Identifier: GPL-2.0-or-later\n"
            "const r = /a\\/\\/b/; // why\n"
            "const s = 'http://x';\n")
    assert flagged("page.js", text) == [(2, "// why")]


def test_c_comments_and_disabled_blocks_are_still_found():
    text = ("/* SPDX-License-Identifier: GPL-2.0-or-later */\n"
            "int x; /* why */\n#if 0\nint y;\n#endif\n")
    assert [number for number, _ in flagged("a.c", text)] == [2, 3, 4]


def test_a_wgsl_file_is_checked_as_c_like():
    text = "// SPDX-License-Identifier: GPL-2.0-or-later\nconst A = 1; // why\n"
    assert flagged("common.wgsl", text) == [(2, "// why")]
