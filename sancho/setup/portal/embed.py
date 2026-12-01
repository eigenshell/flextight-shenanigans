#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""A page as gzipped C bytes: the setup portal's for sancho/setup/sc_portal.h
by default, any other with its own symbol and header.

    python3 embed.py setup.html sc_portal_page.c
    python3 embed.py microcode.html sc_microcode_page.c \
        sc_microcode_page sc_microcode_page.h

Gzips the page at level 9 with no file name and time 0 (as gzip -9 -n),
so the same page always makes the same bytes, and writes them as a C
array named SYMBOL (its length SYMBOL_bytes), declared in HEADER.
Python's standard library only: sancho/Makefile and the Pico's CMake
run the same command."""

import gzip
import os
import sys

BYTES_PER_LINE = 12
# the portal page's names, when none are given
DEFAULT_SYMBOL = "sc_portal_page"
DEFAULT_HEADER = "sc_portal.h"
USAGE = "usage: embed.py PAGE OUT.c [SYMBOL HEADER]\n"


def make_source(packed, page_name, symbol, header):
    lines = [
        "/* SPDX-License-Identifier: GPL-2.0-or-later */",
        "/* Made by portal/embed.py from %s (gzip -9 -n): do not edit. */"
        % page_name,
        '#include "%s"' % header,
        "",
        "const uint8_t %s[] = {" % symbol,
    ]
    for start in range(0, len(packed), BYTES_PER_LINE):
        piece = packed[start:start + BYTES_PER_LINE]
        lines.append("  " + ", ".join("0x%02x" % byte for byte in piece) + ",")
    lines.append("};")
    lines.append("const uint32_t %s_bytes = %d;" % (symbol, len(packed)))
    return "\n".join(lines) + "\n"


def main(arguments):
    if len(arguments) not in (3, 5):
        sys.stderr.write(USAGE)
        return 2
    page_path, source_path = arguments[1], arguments[2]
    symbol, header = DEFAULT_SYMBOL, DEFAULT_HEADER
    if len(arguments) == 5:
        symbol, header = arguments[3], arguments[4]
    with open(page_path, "rb") as page_file:
        page = page_file.read()
    packed = gzip.compress(page, compresslevel=9, mtime=0)
    source = make_source(packed, os.path.basename(page_path), symbol, header)
    # a whole file or none: written beside, then renamed over
    temporary_path = source_path + ".tmp"
    with open(temporary_path, "w", newline="\n") as source_file:
        source_file.write(source)
    os.replace(temporary_path, source_path)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
