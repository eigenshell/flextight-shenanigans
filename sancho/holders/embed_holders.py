#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
import os
import re
import sys

BYTES_PER_LINE = 12
HOLDER_COUNT_MAX = 16
HOLDER_FILE_NAME = re.compile(r"[A-Za-z0-9_-][A-Za-z0-9._-]{0,30}\.json\Z")
USAGE = "usage: embed_holders.py HOLDERS_DIR OUT.c\n"


def holder_file_names(folder):
    return sorted(
        name for name in os.listdir(folder)
        if HOLDER_FILE_NAME.match(name)
        and os.path.isfile(os.path.join(folder, name)))


def make_source(folder, names):
    lines = [
        "/* SPDX-License-Identifier: GPL-2.0-or-later */",
        "/* Made by holders/embed_holders.py: do not edit. */",
        '#include "sc_holders.h"',
        "",
    ]
    for index, name in enumerate(names):
        with open(os.path.join(folder, name), "rb") as holder_file:
            content = holder_file.read()
        lines.append("static const uint8_t holder_bytes_%d[] = {" % index)
        for start in range(0, len(content), BYTES_PER_LINE):
            piece = content[start:start + BYTES_PER_LINE]
            lines.append("  " + ", ".join("0x%02x" % b for b in piece) + ",")
        if not content:
            lines.append("  0,")
        lines.append("};")
    lines.append("")
    lines.append("const ft_holder_file sc_embedded_holder_files[] = {")
    for index, name in enumerate(names):
        length = os.path.getsize(os.path.join(folder, name))
        lines.append('  {"%s", holder_bytes_%d, %d},' % (name, index, length))
    if not names:
        lines.append("  {0, 0, 0},")
    lines.append("};")
    lines.append("const uint32_t sc_embedded_holder_file_count = %d;"
                 % len(names))
    return "\n".join(lines) + "\n"


def main(arguments):
    if len(arguments) != 3:
        sys.stderr.write(USAGE)
        return 2
    folder, source_path = arguments[1], arguments[2]
    names = holder_file_names(folder)
    if len(names) > HOLDER_COUNT_MAX:
        sys.stderr.write("embed_holders.py: %d holder files, %d at most\n"
                         % (len(names), HOLDER_COUNT_MAX))
        return 1
    temporary_path = source_path + ".tmp"
    with open(temporary_path, "w", newline="\n") as temporary_file:
        temporary_file.write(make_source(folder, names))
    os.replace(temporary_path, source_path)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
