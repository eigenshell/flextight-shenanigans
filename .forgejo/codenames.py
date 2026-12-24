#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
import re
import subprocess
import sys

CODENAME = re.compile(r"sancho|quixote", re.IGNORECASE)
OLD_APP_NAME = re.compile(r"flex[ _-]?tight", re.IGNORECASE)
THE_SCANNER_ITSELF = re.compile(
    r'(Imacon +)?Flextight( +Precision)? +II\b|"Imacon", "Flextight"',
    re.IGNORECASE)
CODENAME_ADVICE = ("internal codename", "say scan server, scan client or "
                   "Scanner, or put a path or identifier in backticks")
OLD_APP_NAME_ADVICE = ("old app name", "the app is vd_stack; the scanner is "
                       "the Flextight Precision II, in full")
STRING_LITERAL = re.compile(r'"(?:[^"\\\n]|\\.)*"|\'(?:[^\'\\\n]|\\.)*\'|`(?:[^`\\]|\\.)*`')
WHOLE_FILE_SHOWN = (".html", ".css", ".json", ".service")
LITERALS_SHOWN = (".c", ".h", ".js")
SHIPPED_TREES = ("libft/", "sancho/", "quixote/", "tools/site/")
NOT_SHIPPED = re.compile(r"(^|/)test/|^sancho/pico/.*\.py$|^quixote/lint/")

BUILD_FILE = re.compile(r"(^|/)(Makefile|CMakeLists\.txt)$|\.(mk|cmake)$")
DEFINE_FORWARDED_INTO_THE_BUILD = re.compile(
    r'[A-Z_][A-Z0-9_]*=\\?"[^"\n]*"|-D[A-Z_][A-Z0-9_]*=\S+')

DOCS_USERS_READ = re.compile(r"(^|/)README\.md$|^FEATURES\.md$")
MARKDOWN_FENCE = re.compile(r"^\s*(```|~~~)")
MARKDOWN_CODE_INDENT = 4
MARKDOWN_LIST_ITEM = re.compile(r"^\s*([-*+]|\d+[.)])\s+")
MARKDOWN_NAMES_NOT_PROSE = re.compile(
    r"`[^`]*`|\]\([^)\n]*\)|<!--.*?-->|https?://\S+", re.DOTALL)

STORED_OR_WIRE_FORMAT_KEPT = {
    ("sancho/pico/sc_pico_wifi.c", '"sancho-ap:"'),
    ("sancho/posix/ftwebd.c", '"sancho.key"'),
    ("sancho/posix/ftwebd.c", '"sancho.crt"'),
    ("sancho/posix/platform.c", '"sancho.tls"'),
    ("sancho/windows/platform_windows.c", '"sancho.tls"'),
    ("quixote/engine/qx_scan.c", '"sancho"'),
    ("quixote/engine/qx_scan_record.c", '"sancho"'),
    ("quixote/cli/qx_cli_scan.c", '"sancho"'),
    ("quixote/cli/qx.c", '"--sancho"'),
    ("quixote/cli/qx.c", '"SANCHO_URL"'),
    ("quixote/cli/qx_cli_trust.c", '"qx/known_sanchos"'),
    ("quixote/engine/qx_library.h", '"flextight-library"'),
    ("quixote/www/develop.js",
     '"https://github.com/eigenshell/flextight-shenanigans/blob/main/docs/'
     'webgpu.md"'),
}


def advice_against(text):
    if CODENAME.search(text):
        return CODENAME_ADVICE
    if OLD_APP_NAME.search(THE_SCANNER_ITSELF.sub("", text)):
        return OLD_APP_NAME_ADVICE
    return None


def tracked(*trees):
    return subprocess.run(["git", "ls-files", *trees], check=True,
                          capture_output=True, text=True).stdout.split()


def lines_of(path):
    with open(path, encoding="utf-8") as source:
        return enumerate(source.read().split("\n"), 1)


def shown_code_hits(path):
    for number, line in lines_of(path):
        if line.lstrip().startswith("#include"):
            continue
        if path.endswith(WHOLE_FILE_SHOWN):
            if advice_against(line):
                yield number, line.strip()
            continue
        for literal in STRING_LITERAL.findall(line):
            if advice_against(literal) and \
                    (path, literal) not in STORED_OR_WIRE_FORMAT_KEPT:
                yield number, literal


def build_define_hits(path):
    for number, line in lines_of(path):
        for define in DEFINE_FORWARDED_INTO_THE_BUILD.findall(line):
            value = define.split("=", 1)[1]
            if advice_against(value):
                yield number, define


def doc_prose_lines(path):
    in_fence = in_indented_code = after_blank = False
    prose_indent = 0
    for number, line in lines_of(path):
        if MARKDOWN_FENCE.match(line):
            in_fence = not in_fence
            continue
        if in_fence:
            continue
        if not line.strip():
            after_blank = True
            continue
        indent = len(line) - len(line.lstrip(" "))
        in_indented_code = (after_blank or in_indented_code) and \
            indent >= prose_indent + MARKDOWN_CODE_INDENT
        after_blank = False
        if in_indented_code:
            continue
        item = MARKDOWN_LIST_ITEM.match(line)
        prose_indent = len(item.group(0)) if item else indent
        yield number, line


def only_line_breaks_of(match):
    return "\n" * match.group(0).count("\n")


def doc_prose_hits(path):
    numbered = list(doc_prose_lines(path))
    prose = MARKDOWN_NAMES_NOT_PROSE.sub(
        only_line_breaks_of, "\n".join(line for _, line in numbered))
    for (number, line), words in zip(numbered, prose.split("\n")):
        if advice_against(words):
            yield number, words.strip()


def every_hit():
    for path in tracked(*SHIPPED_TREES):
        if NOT_SHIPPED.search(path):
            continue
        if path.endswith(WHOLE_FILE_SHOWN + LITERALS_SHOWN):
            for number, text in shown_code_hits(path):
                yield path, number, text, "shown to the user"
    for path in tracked():
        if BUILD_FILE.search(path):
            for number, text in build_define_hits(path):
                yield path, number, text, "forwarded into a build"
        if DOCS_USERS_READ.search(path):
            for number, text in doc_prose_hits(path):
                yield path, number, text, "in a doc users read"


def main():
    found = 0
    for path, number, text, where in every_hit():
        name, advice = advice_against(text)
        print(f"::error file={path},line={number}::{path}:{number}: "
              f"{name} {where}: {text}; {advice}")
        found += 1
    if found:
        sys.exit(1)
    print("codenames: ok")


main()
