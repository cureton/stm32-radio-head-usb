#!/usr/bin/env python3
"""Loopback test for the head link (HEAD_LINK_LOOPBACK=1 firmware).

Sends random-length chunks of a random byte stream as HID output report 2
and checks that the same stream comes back in input report 2. Telephony
input reports (ID 1) arriving on the same endpoint are counted and skipped.

    tools/head_link_test.py [--bytes N] [--device /dev/hidrawX]

Needs read/write access to the hidraw node (the plugdev udev rule).
"""

import argparse
import glob
import os
import random
import sys
import threading
import time

VID_PID = "00001209:00000002"
REPORT_ID = 2
REPORT_LEN = 63            # after the report ID
CHUNK_MAX = REPORT_LEN - 1


def find_device():
    """The hidraw node of our device whose report descriptor has report 2."""
    for node in sorted(glob.glob("/sys/class/hidraw/hidraw*")):
        try:
            with open(os.path.join(node, "device/uevent")) as f:
                uevent = f.read()
            with open(os.path.join(node, "device/report_descriptor"), "rb") as f:
                rdesc = f.read()
        except OSError:
            continue
        if f"HID_ID=0003:{VID_PID}" in uevent.upper() and \
                bytes([0x85, REPORT_ID]) in rdesc:
            return "/dev/" + os.path.basename(node)
    return None


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--device", help="hidraw node (default: find it)")
    ap.add_argument("--bytes", type=int, default=20000,
                    help="total bytes to loop (default 20000)")
    ap.add_argument("--timeout", type=float, default=5.0)
    args = ap.parse_args()

    dev = args.device or find_device()
    if not dev:
        sys.exit("no head-link hidraw device found (firmware with HEAD_LINK=1?)")
    fd = os.open(dev, os.O_RDWR)

    rng = random.Random(1234)
    sent = bytes(rng.randrange(256) for _ in range(args.bytes))
    received = bytearray()
    other = {"tel": 0, "bad": 0}
    done = threading.Event()

    def reader():
        while not done.is_set() and len(received) < len(sent):
            rep = os.read(fd, 64)
            if not rep:
                continue
            if rep[0] == REPORT_ID and len(rep) >= 2 and rep[1] <= CHUNK_MAX:
                received.extend(rep[2:2 + rep[1]])
            elif rep[0] == 1:
                other["tel"] += 1
            else:
                other["bad"] += 1

    t = threading.Thread(target=reader, daemon=True)
    t.start()

    start = time.monotonic()
    pos = writes = 0
    while pos < len(sent):
        n = min(rng.randint(1, CHUNK_MAX), len(sent) - pos)
        chunk = sent[pos:pos + n]
        report = bytes([REPORT_ID, n]) + chunk + bytes(CHUNK_MAX - n)
        os.write(fd, report)
        pos += n
        writes += 1

    t.join(args.timeout)
    done.set()
    elapsed = time.monotonic() - start
    os.close(fd)

    ok = bytes(received) == sent
    print(f"{dev}: sent {len(sent)} B in {writes} reports, "
          f"got {len(received)} B back in {elapsed:.2f} s "
          f"({len(received) / elapsed / 1000:.1f} kB/s); "
          f"telephony reports {other['tel']}, unexpected {other['bad']}")
    if not ok:
        for i, (a, b) in enumerate(zip(sent, received)):
            if a != b:
                print(f"first mismatch at byte {i}: sent {a:#04x} got {b:#04x}")
                break
        else:
            print("received stream is a prefix of the sent one (bytes lost "
                  "at the end, or timeout)")
    print("PASS" if ok else "FAIL")
    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()
