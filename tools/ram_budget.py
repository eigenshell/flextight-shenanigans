# SPDX-License-Identifier: GPL-2.0-or-later
"""The static RAM of the code the Pico will run (notes: the Pico port
spec, Part A): the .bss and .data symbols of a host build of ftwebd, by
nm, less the POSIX-only glue the Pico never links. Prints every symbol
of 1 KiB or more, largest first, and the total.

    python3 tools/ram_budget.py sancho/server/ftwebd [--budget BYTES]

--budget: exit 1 when the total passes it (make -C sancho/server test).
Host sizes (x86-64): pointers are 8 bytes here, 4 on the RP2350, so the
Pico's own numbers come out a little smaller; the buffers dominate."""
import argparse
import subprocess
import sys

# symbol -> why the Pico does not have it
EXCLUDED = {
    "g_pad": "ftio/io_scsi_posix.c: SG_IO's padding (the Pico's ftio is "
             "io_scsi_pico)",
}
# nm's types of RAM: .bss (b) and .data (d), local or global
RAM_TYPES = {"b", "B", "d", "D"}
SHOWN_MIN = 1024


def ram_symbols(binary):
    """[(size, name)] of the binary's .bss and .data symbols"""
    out = subprocess.run(["nm", "--size-sort", "-S", "-t", "d", binary],
                         capture_output=True, text=True, check=True).stdout
    symbols = []
    for line in out.splitlines():
        parts = line.split()
        if len(parts) == 4 and parts[2] in RAM_TYPES:
            symbols.append((int(parts[1]), parts[3]))
    return symbols


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("binary")
    parser.add_argument("--budget", type=int)
    args = parser.parse_args()
    symbols = ram_symbols(args.binary)
    counted = [(size, name) for size, name in symbols
               if name not in EXCLUDED]
    total = sum(size for size, _ in counted)
    for size, name in sorted(counted, reverse=True):
        if size >= SHOWN_MIN:
            print("%9d  %s" % (size, name))
    for name, why in EXCLUDED.items():
        print("excluded: %s (%s)" % (name, why))
    print("%9d  total, .bss + .data" % total)
    if args.budget is not None and total > args.budget:
        print("ram_budget: %d B over the budget of %d B" %
              (total - args.budget, args.budget), file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
