#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
import gzip
import os
import sys

BYTES_PER_LINE = 12
DEFAULT_PORTAL_PAGE_SYMBOL = "sc_portal_page_gzip"
DEFAULT_PORTAL_PAGE_HEADER = "sc_portal_page.h"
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


def write_whole_file_or_none(path, text):
    temporary_path = path + ".tmp"
    with open(temporary_path, "w", newline="\n") as temporary_file:
        temporary_file.write(text)
    os.replace(temporary_path, path)


def main(arguments):
    if len(arguments) not in (3, 5):
        sys.stderr.write(USAGE)
        return 2
    page_path, source_path = arguments[1], arguments[2]
    symbol, header = DEFAULT_PORTAL_PAGE_SYMBOL, DEFAULT_PORTAL_PAGE_HEADER
    if len(arguments) == 5:
        symbol, header = arguments[3], arguments[4]
    with open(page_path, "rb") as page_file:
        page = page_file.read()
    packed = gzip.compress(page, compresslevel=9, mtime=0)
    source = make_source(packed, os.path.basename(page_path), symbol, header)
    write_whole_file_or_none(source_path, source)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
