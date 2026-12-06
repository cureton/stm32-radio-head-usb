#!/usr/bin/env python3
"""Watch the power button (PA0) on the head link's HID interface.

The firmware sends vendor-defined input report 3, [3, bit 0 = pressed], on
every debounced press and release; it gives the button no meaning itself.
This reads the current state with GET_REPORT, then prints each change.

    tools/power_button.py [--seconds N]

Needs read/write access to the hidraw node (the plugdev udev rule).
"""

import argparse
import fcntl
import os
import select
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from head_link_test import find_device  # noqa: E402

POWER_REPORT_ID = 3
POWER_REPORT_LEN = 2


def hidiocginput(length):
    # _IOC(_IOC_READ | _IOC_WRITE, 'H', 0x0A, len): HIDIOCGINPUT(len)
    return (3 << 30) | (length << 16) | (ord("H") << 8) | 0x0A


def get_state(fd):
    buf = bytearray([POWER_REPORT_ID] + [0] * (POWER_REPORT_LEN - 1))
    fcntl.ioctl(fd, hidiocginput(len(buf)), buf)
    return bool(buf[1] & 1)


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--device", help="hidraw node (default: find it)")
    ap.add_argument("--seconds", type=float, default=0,
                    help="stop after this long (default: run until Ctrl+C)")
    args = ap.parse_args()

    dev = args.device or find_device()
    if not dev:
        sys.exit("no head-link hidraw device found")
    fd = os.open(dev, os.O_RDWR)
    print(f"{dev}: power button {'pressed' if get_state(fd) else 'released'}")
    start = time.monotonic()
    try:
        while not args.seconds or time.monotonic() - start < args.seconds:
            if not select.select([fd], [], [], 0.1)[0]:
                continue
            rep = os.read(fd, 64)
            if len(rep) >= POWER_REPORT_LEN and rep[0] == POWER_REPORT_ID:
                state = "pressed" if rep[1] & 1 else "released"
                print(f"{time.strftime('%H:%M:%S')} power button {state}")
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
