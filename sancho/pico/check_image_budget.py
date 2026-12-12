#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
import argparse
import json
import pathlib
import re
import sys

PAGE_GZIPPED_BYTES = re.compile(
    r"const uint32_t sc_pico_page_gzipped_bytes = ([0-9]+)u;")
C_STRING = r'"(?:[^"\\]|\\.)*"'
PAGE_FILE_ROW = re.compile(
    r'^  \{"([^"]+)", ' + C_STRING + ", " + C_STRING +
    r", file_[0-9]+, ([0-9]+)u\},$", re.MULTILINE)


def page_sizes(page_c):
    text = pathlib.Path(page_c).read_text()
    found = PAGE_GZIPPED_BYTES.search(text)
    if found is None:
        sys.exit(f"check_image_budget.py: {page_c} names no page size")
    by_name = {name: int(n) for name, n in PAGE_FILE_ROW.findall(text)}
    if sum(by_name.values()) != int(found.group(1)):
        sys.exit(f"check_image_budget.py: {page_c}'s files add up to "
                 f"{sum(by_name.values())}, not its {found.group(1)}")
    return int(found.group(1)), by_name


def over_budget(image_bytes, page_bytes, slot_bytes, firmware_max_bytes):
    firmware_bytes = image_bytes - page_bytes
    faults = []
    if firmware_bytes > firmware_max_bytes:
        faults.append(f"the firmware without the page is {firmware_bytes} "
                      f"bytes, over its limit of {firmware_max_bytes}")
    if image_bytes > slot_bytes:
        faults.append(f"the image is {image_bytes} bytes, over an OTA "
                      f"slot's {slot_bytes}")
    return firmware_bytes, faults


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("image_bin")
    parser.add_argument("page_c")
    parser.add_argument("--slot", dest="slot_bytes", type=int, required=True)
    parser.add_argument("--firmware-max", dest="firmware_max_bytes", type=int,
                        required=True)
    parser.add_argument("--page-soft", dest="page_soft_bytes", type=int,
                        default=0)
    parser.add_argument("--page-hard", dest="page_hard_bytes", type=int,
                        default=0)
    parser.add_argument("--report", default="")
    args = parser.parse_args()
    image_bytes = pathlib.Path(args.image_bin).stat().st_size
    page_bytes, page_file_bytes = page_sizes(args.page_c)
    firmware_bytes, faults = over_budget(image_bytes, page_bytes,
                                         args.slot_bytes,
                                         args.firmware_max_bytes)
    print(f"check_image_budget.py: image {image_bytes} of an OTA slot's "
          f"{args.slot_bytes}: firmware {firmware_bytes} of "
          f"{args.firmware_max_bytes}, page {page_bytes} gzipped")
    if args.report:
        report = {
            "slot_bytes": args.slot_bytes,
            "image_bytes": image_bytes,
            "firmware_bytes": firmware_bytes,
            "firmware_max_bytes": args.firmware_max_bytes,
            "page_bytes": page_bytes,
            "page_soft_bytes": args.page_soft_bytes,
            "page_hard_bytes": args.page_hard_bytes,
            "page_file_bytes": page_file_bytes,
        }
        pathlib.Path(args.report).write_text(
            json.dumps(report, indent=1, sort_keys=True) + "\n")
    if faults:
        sys.exit("check_image_budget.py: " + "; ".join(faults))


if __name__ == "__main__":
    main()
