#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
import fcntl
import glob
import os
import struct
import sys
import termios
import time

SANCHO_SERIAL_GLOB = "/dev/serial/by-id/usb-Scanner_*"
TIOCMBIS = 0x5416
DTR_AND_RTS = 0x006
POLL_SECONDS = 0.05


def sancho_port():
    ports = glob.glob(SANCHO_SERIAL_GLOB)
    return ports[0] if ports else None


def open_port(port):
    fd = os.open(port, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
    attributes = termios.tcgetattr(fd)
    attributes[4] = attributes[5] = termios.B115200
    termios.tcsetattr(fd, termios.TCSANOW, attributes)
    fcntl.ioctl(fd, TIOCMBIS, struct.pack("I", DTR_AND_RTS))
    return fd


def main():
    if len(sys.argv) != 3:
        sys.exit("usage: serial_log.py SECONDS OUT  (OUT under $CLAUDE_SCRATCH for agents)")
    seconds, out_path = float(sys.argv[1]), sys.argv[2]
    deadline = time.time() + seconds
    fd = None
    with open(out_path, "ab") as out:
        def mark(event):
            out.write(b"\n[%s %s]\n" % (event, time.strftime("%Y-%m-%d %H:%M:%S").encode()))
            out.flush()

        def drop():
            nonlocal fd
            mark(b"gone")
            os.close(fd)
            fd = None

        while time.time() < deadline:
            port = sancho_port()
            if fd is None:
                try:
                    fd = open_port(port) if port else None
                except OSError:
                    fd = None
                if fd is None:
                    time.sleep(POLL_SECONDS)
                    continue
                mark(b"open")
            try:
                data = os.read(fd, 4096)
            except BlockingIOError:
                data = b""
            except OSError:
                drop()
                continue
            if data:
                out.write(data)
                out.flush()
            elif port is None:
                drop()
            else:
                time.sleep(POLL_SECONDS)


main()
