#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
import re
import subprocess
import sys

CODENAME = re.compile(r"sancho|quixote", re.IGNORECASE)
STRING_LITERAL = re.compile(r'"(?:[^"\\\n]|\\.)*"|\'(?:[^\'\\\n]|\\.)*\'|`(?:[^`\\]|\\.)*`')
WHOLE_FILE_SHOWN = (".html",)
LITERALS_SHOWN = (".c", ".h", ".js")
SHIPPED_TREES = ("libft/", "sancho/", "quixote/")
NOT_SHIPPED = re.compile(r"(^|/)test/|^sancho/pico/.*\.py$")

STORED_OR_WIRE_FORMAT_KEPT = {
    ("sancho/pico/sc_pico_wifi.c", '"sancho-ap:"'),
    ("sancho/posix/ftwebd.c", '"sancho.key"'),
    ("sancho/posix/ftwebd.c", '"sancho.crt"'),
    ("sancho/posix/platform.c", '"sancho.tls"'),
    ("sancho/windows/platform_windows.c", '"sancho.tls"'),
    ("quixote/engine/qx_scan.c", '"sancho"'),
    ("quixote/engine/qx_scan_record.c", '"sancho"'),
    ("quixote/cli/qx.c", '"--sancho"'),
    ("quixote/cli/qx.c", '"SANCHO_URL"'),
    ("quixote/cli/qx_cli_trust.c", '"qx/known_sanchos"'),
}


def shipped_files():
    listed = subprocess.run(["git", "ls-files", *SHIPPED_TREES], check=True,
                            capture_output=True, text=True).stdout.split()
    return [p for p in listed if not NOT_SHIPPED.search(p)
            and p.endswith(WHOLE_FILE_SHOWN + LITERALS_SHOWN)]


def codename_hits(path):
    with open(path, encoding="utf-8") as source:
        lines = source.read().split("\n")
    for number, line in enumerate(lines, 1):
        if line.lstrip().startswith("#include"):
            continue
        if path.endswith(WHOLE_FILE_SHOWN):
            if CODENAME.search(line):
                yield number, line.strip()
            continue
        for literal in STRING_LITERAL.findall(line):
            if CODENAME.search(literal) and \
                    (path, literal) not in STORED_OR_WIRE_FORMAT_KEPT:
                yield number, literal


def main():
    found = 0
    for path in shipped_files():
        for number, text in codename_hits(path):
            print(f"::error file={path},line={number}::{path}:{number}: "
                  f"internal codename shown to the user: {text}; say "
                  f"Scanner, or name the identifier without it")
            found += 1
    if found:
        sys.exit(1)
    print("codenames: ok")


main()
