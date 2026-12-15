# Copyright 2026 Jeff Koftinoff <jeff.koftinoff@statusbar.com>
# SPDX-License-Identifier: MIT
"""Send shell commands to the board's console and print what comes back.

serial_cmd.py <device> <seconds to read after each> <command>...
"""

import os
import re
import select
import sys
import termios
import time


def open_console(device):
    fd = os.open(device, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
    attrs = termios.tcgetattr(fd)
    attrs[0] = 0
    attrs[1] = 0
    attrs[3] = 0
    attrs[2] = termios.CS8 | termios.CREAD | termios.CLOCAL
    attrs[4] = termios.B115200
    attrs[5] = termios.B115200
    termios.tcsetattr(fd, termios.TCSANOW, attrs)
    return fd


def drain(fd, seconds):
    end = time.monotonic() + seconds
    got = b""
    while time.monotonic() < end:
        ready, _, _ = select.select([fd], [], [], 0.1)
        if ready:
            try:
                got += os.read(fd, 4096)
            except BlockingIOError:
                pass
    return got


def main():
    device, wait = sys.argv[1], float(sys.argv[2])
    fd = open_console(device)
    drain(fd, 0.3)
    out = b""
    for command in sys.argv[3:]:
        os.write(fd, (command + "\r").encode())
        out += drain(fd, wait)
    sys.stdout.write(
        re.sub(r"\x1b\[[0-9;]*[A-Za-z]", "", out.decode("utf-8", "replace"))
    )


if __name__ == "__main__":
    main()
