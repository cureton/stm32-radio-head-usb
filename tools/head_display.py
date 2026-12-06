#!/usr/bin/env python3
"""Drive the FT-9700 head through the head link and watch its keypad.

Sends a 42-byte display frame as HID output report 2 when the display should
change, and resends it every RESEND_S as a keepalive: the firmware shows
dashes if it gets no frame for 1.5 s (app crashed or hung). On exit it sends
a length-0 report, which shows the dashes at once. Prints each keypad frame
(13 bytes, starting 0x80) from the head when it changes.

    tools/head_display.py on       # every segment and the backlight on
    tools/head_display.py off      # everything off
    tools/head_display.py blink    # alternate on/off every second
    tools/head_display.py watch    # send nothing (head shows dashes), print keypad
    tools/head_display.py release  # send only the release report, then exit

Needs read/write access to the hidraw node (the plugdev udev rule).
"""

import argparse
import os
import select
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from head_link_test import find_device, REPORT_ID, CHUNK_MAX  # noqa: E402

FRAME_LEN = 42
KEY_FRAME_LEN = 13
KEY_SYNC = 0x80

# Bit 7 marks a frame's first byte only; the other 7 bits of each byte are
# display segments (see radio-display's DisplayState.h).
FRAME_ON = bytes([0xFF] + [0x7F] * (FRAME_LEN - 1))
FRAME_OFF = bytes([0x80] + [0x00] * (FRAME_LEN - 1))

# Keepalive: well inside the firmware's 1.5 s timeout.
RESEND_S = 0.5


def send_frame(fd, frame):
    os.write(fd, bytes([REPORT_ID, len(frame)]) + frame +
             bytes(CHUNK_MAX - len(frame)))


def send_release(fd):
    """Length-0 display report: the firmware shows dashes at once."""
    send_frame(fd, b"")


class KeyFrames:
    """Reassembles 13-byte keypad frames from the raw byte stream."""

    def __init__(self):
        self.buf = bytearray()
        self.last = None
        self.count = 0

    def feed(self, data):
        self.buf.extend(data)
        while True:
            try:
                start = self.buf.index(KEY_SYNC)
            except ValueError:
                self.buf.clear()
                return
            del self.buf[:start]
            if len(self.buf) < KEY_FRAME_LEN:
                return
            frame = bytes(self.buf[:KEY_FRAME_LEN])
            del self.buf[:KEY_FRAME_LEN]
            self.count += 1
            if frame != self.last:
                print(f"{time.strftime('%H:%M:%S')} keypad: {frame.hex(' ')}")
                self.last = frame


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("mode", choices=["on", "off", "blink", "watch", "release"])
    ap.add_argument("--device", help="hidraw node (default: find it)")
    ap.add_argument("--seconds", type=float, default=0,
                    help="stop after this long (default: run until Ctrl+C)")
    args = ap.parse_args()

    dev = args.device or find_device()
    if not dev:
        sys.exit("no head-link hidraw device found")
    fd = os.open(dev, os.O_RDWR)
    if args.mode == "release":
        send_release(fd)
        print("display released")
        return

    keys = KeyFrames()
    start = time.monotonic()
    next_blink = start
    next_resend = start
    frame = {"on": FRAME_ON, "off": FRAME_OFF}.get(args.mode)
    sent = 0

    try:
        while not args.seconds or time.monotonic() - start < args.seconds:
            now = time.monotonic()
            if args.mode == "blink" and now >= next_blink:
                frame = FRAME_OFF if frame == FRAME_ON else FRAME_ON
                next_blink += 1.0
                next_resend = now       # changed: send now
            if frame is not None and now >= next_resend:
                send_frame(fd, frame)
                sent += 1
                next_resend = now + RESEND_S
            if select.select([fd], [], [], 0.05)[0]:
                rep = os.read(fd, 64)
                if rep and rep[0] == REPORT_ID and rep[1] <= CHUNK_MAX:
                    keys.feed(rep[2:2 + rep[1]])
    except KeyboardInterrupt:
        pass
    finally:
        if frame is not None:
            send_release(fd)
    elapsed = time.monotonic() - start
    print(f"{sent} display frame(s) sent; {keys.count} keypad frames "
          f"received in {elapsed:.1f} s")


if __name__ == "__main__":
    main()
