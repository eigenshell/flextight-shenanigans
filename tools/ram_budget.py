# SPDX-License-Identifier: GPL-2.0-or-later
import argparse
import subprocess
import sys

DESCRIPTION = "The static RAM of the code the Pico will run (notes: the Pico port"

EXCLUDED_WITH_REASON = {
    "g_pad": "sancho/posix/io_scsi_posix.c: SG_IO's padding (the Pico's driver is "
             "io_scsi_pico)",
    "_GLOBAL_OFFSET_TABLE_": "the host's dynamic-linking table: one entry per "
                             "libc call (the Pico links statically)",
}
NM_BSS_AND_DATA_TYPES = {"b", "B", "d", "D"}
SHOWN_MIN = 1024
LEFT_OUT_REASON = ("linked statically from MBEDTLS_36_DIR; CI links it as a "
                   "shared library, outside the count")


def bss_and_data_symbols(binary):
    out = subprocess.run(["nm", "--size-sort", "-S", "-t", "d", binary],
                         capture_output=True, text=True, check=True).stdout
    symbols = []
    for line in out.splitlines():
        parts = line.split()
        if len(parts) == 4 and parts[2] in NM_BSS_AND_DATA_TYPES:
            symbols.append((int(parts[1]), parts[3]))
    return symbols


def names_defined_in(archives):
    if not archives:
        return set()
    out = subprocess.run(["nm", "--defined-only", *archives],
                         capture_output=True, text=True, check=True).stdout
    return {parts[2] for parts in map(str.split, out.splitlines())
            if len(parts) == 3}


def main():
    parser = argparse.ArgumentParser(description=DESCRIPTION)
    parser.add_argument("binary")
    parser.add_argument("--budget", type=int)
    parser.add_argument("--leave-out", action="append", default=[],
                        metavar="ARCHIVE", help=LEFT_OUT_REASON)
    args = parser.parse_args()
    symbols = bss_and_data_symbols(args.binary)
    left_out = names_defined_in(args.leave_out)
    counted = [(size, name) for size, name in symbols
               if name not in EXCLUDED_WITH_REASON and name not in left_out]
    total = sum(size for size, _ in counted)
    for size, name in sorted(counted, reverse=True):
        if size >= SHOWN_MIN:
            print("%9d  %s" % (size, name))
    for name, why in EXCLUDED_WITH_REASON.items():
        print("excluded: %s (%s)" % (name, why))
    for archive in args.leave_out:
        print("left out: %s's symbols (%s)" % (archive, LEFT_OUT_REASON))
    print("%9d  total, .bss + .data" % total)
    if args.budget is not None and total > args.budget:
        print("ram_budget: %d B over the budget of %d B; the budget never "
              "rises, so free that much static RAM" %
              (total - args.budget, args.budget), file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
