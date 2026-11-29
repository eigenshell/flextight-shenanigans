#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""A firmware UF2 that also wipes Sancho's state: a Pico from scratch.

  fresh_uf2.py <firmware.uf2> <out.uf2>

The firmware's blocks, then blocks of 0xff over 0x3A0000..0x400000 (the
store and the data partition: sc_pico_flash.h; the saved networks, the
microcode, the TLS key and certificate, the scanner's files). The boot
ROM erases every sector a UF2 writes, so copying out.uf2 onto the
RP2350 drive (BOOTSEL) leaves the unit as new: the setup AP at its next
boot. No picotool needed (it wants USB permissions the drive does not).
The E10 workaround block the SDK puts first (family "absolute") is kept
as it is; the RP2350 blocks are renumbered.
"""
import struct
import sys

MAGIC0, MAGIC1, MAGIC_END = 0x0A324655, 0x9E5D5157, 0x0AB16F30
FLAG_FAMILY = 0x2000
RP2350_ARM_S = 0xE48BFF59
XIP_BASE = 0x10000000
WIPE_FROM, WIPE_TO = 0x3A0000, 0x400000
PAYLOAD = 256


def main():
    firmware, out = sys.argv[1], sys.argv[2]
    data = open(firmware, "rb").read()
    kept, image = [], []
    for at in range(0, len(data), 512):
        block = data[at:at + 512]
        fields = struct.unpack_from("<8I", block)
        if fields[0] != MAGIC0 or fields[1] != MAGIC1:
            sys.exit("fresh_uf2.py: not a UF2: " + firmware)
        if fields[7] == RP2350_ARM_S:
            image.append(block)
        else:
            kept.append(block)
    end = max(struct.unpack_from("<I", b, 12)[0] for b in image) + PAYLOAD
    if end > XIP_BASE + WIPE_FROM:
        sys.exit("fresh_uf2.py: the image reaches into the store")
    wipe = []
    for address in range(XIP_BASE + WIPE_FROM, XIP_BASE + WIPE_TO, PAYLOAD):
        head = struct.pack("<8I", MAGIC0, MAGIC1, FLAG_FAMILY, address,
                           PAYLOAD, 0, 0, RP2350_ARM_S)
        payload = b"\xff" * PAYLOAD + b"\x00" * (476 - PAYLOAD)
        wipe.append(head + payload + struct.pack("<I", MAGIC_END))
    blocks = image + wipe
    with open(out, "wb") as f:
        for block in kept:
            f.write(block)
        for number, block in enumerate(blocks):
            f.write(block[:20] + struct.pack("<II", number, len(blocks)) +
                    block[28:])
    print(f"fresh_uf2.py: {len(image)} firmware + {len(wipe)} wipe blocks")


if __name__ == "__main__":
    main()
