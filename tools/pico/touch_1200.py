#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
import glob
import os
import sys
import termios
import time

SANCHO_SERIAL_GLOB = "/dev/serial/by-id/usb-Scanner_*"
WAIT_FOR_PORT_SECONDS = 60
HOLD_1200_BAUD_SECONDS = 0.3

deadline = time.time() + WAIT_FOR_PORT_SECONDS
while time.time() < deadline:
    ports = glob.glob(SANCHO_SERIAL_GLOB)
    if ports:
        try:
            fd = os.open(ports[0], os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
            attributes = termios.tcgetattr(fd)
            attributes[4] = attributes[5] = termios.B1200
            termios.tcsetattr(fd, termios.TCSANOW, attributes)
            time.sleep(HOLD_1200_BAUD_SECONDS)
            os.close(fd)
            print("touched: Pico reboots into BOOTSEL")
            sys.exit(0)
        except OSError:
            pass
    time.sleep(0.1)
sys.exit(f"no {SANCHO_SERIAL_GLOB} in {WAIT_FOR_PORT_SECONDS} s")
