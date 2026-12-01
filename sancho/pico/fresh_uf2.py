#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
import struct
import sys

UF2_MAGIC_START0, UF2_MAGIC_START1 = 0x0A324655, 0x9E5D5157
UF2_MAGIC_END = 0x0AB16F30
UF2_FLAG_FAMILY_ID_PRESENT = 0x2000
UF2_FAMILY_RP2350_ARM_S = 0xE48BFF59
XIP_BASE = 0x10000000
STORE_PARTITION_OFFSET, FLASH_CHIP_BYTES = 0x3A0000, 0x400000
UF2_PAYLOAD_BYTES = 256
UF2_DATA_FIELD_BYTES = 476


def main():
    firmware, out = sys.argv[1], sys.argv[2]
    data = open(firmware, "rb").read()
    other_family_blocks, image = [], []
    for at in range(0, len(data), 512):
        block = data[at:at + 512]
        fields = struct.unpack_from("<8I", block)
        if fields[0] != UF2_MAGIC_START0 or fields[1] != UF2_MAGIC_START1:
            sys.exit("fresh_uf2.py: not a UF2: " + firmware)
        if fields[7] == UF2_FAMILY_RP2350_ARM_S:
            image.append(block)
        else:
            other_family_blocks.append(block)
    end = (max(struct.unpack_from("<I", b, 12)[0] for b in image) +
           UF2_PAYLOAD_BYTES)
    if end > XIP_BASE + STORE_PARTITION_OFFSET:
        sys.exit("fresh_uf2.py: the image reaches into the store")
    wipe = []
    for address in range(XIP_BASE + STORE_PARTITION_OFFSET,
                         XIP_BASE + FLASH_CHIP_BYTES, UF2_PAYLOAD_BYTES):
        head = struct.pack("<8I", UF2_MAGIC_START0, UF2_MAGIC_START1,
                           UF2_FLAG_FAMILY_ID_PRESENT, address,
                           UF2_PAYLOAD_BYTES, 0, 0, UF2_FAMILY_RP2350_ARM_S)
        payload = (b"\xff" * UF2_PAYLOAD_BYTES +
                   b"\x00" * (UF2_DATA_FIELD_BYTES - UF2_PAYLOAD_BYTES))
        wipe.append(head + payload + struct.pack("<I", UF2_MAGIC_END))
    blocks = image + wipe
    with open(out, "wb") as f:
        for block in other_family_blocks:
            f.write(block)
        for number, block in enumerate(blocks):
            f.write(block[:20] + struct.pack("<II", number, len(blocks)) +
                    block[28:])
    print(f"fresh_uf2.py: {len(image)} firmware + {len(wipe)} wipe blocks")


if __name__ == "__main__":
    main()
