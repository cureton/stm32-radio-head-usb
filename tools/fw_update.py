#!/usr/bin/env python3
"""Update the radio head adapter's application over USB (HID bootloader).

    fw_update.py src/microphone.bin     update (enters the bootloader if needed)
    fw_update.py --info                 show the bootloader's info
    fw_update.py --boot                 leave the bootloader, start the app
    fw_update.py --enter                only switch the app into the bootloader

The image is the application .bin from `make` in src/ (its header is filled
in by tools/app_image.py; this tool checks it before writing). If the
application is running, it is asked to enter the bootloader (feature report
4, "BOOT"); the board comes back as the bootloader with the same serial
number. Erase, write, CRC check of what was written, then reset into the new
application. If anything fails part way, the board stays in the bootloader
(its header check fails), so just run this again.

Linux only (hidraw, no extra packages). The protocol is in
common/boot_shared.h. Needs read/write access to the hidraw devices for
1209:0002 and 1209:0003 (tools/70-radio-head.rules).
"""

import argparse
import errno
import fcntl
import glob
import os
import select
import struct
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import app_image  # noqa: E402

VID = 0x1209
APP_PID = 0x0002
BOOTLOADER_PID = 0x0003

REPORT_LEN = 64
CMD_INFO, CMD_ERASE, CMD_WRITE, CMD_READ, CMD_CRC, CMD_BOOT = range(1, 7)
STATUS = {0: "ok", 1: "unknown command", 2: "bad address", 3: "bad length",
          4: "flash error"}
STAY = {1: "asked by the application", 2: "button held at reset",
        3: "no valid application"}

BOOT_ENTRY_REPORT = bytes([4]) + b"BOOT"


def hidiocsfeature(length):
    """_IOWR('H', 0x06, len): send a feature report."""
    return (3 << 30) | (length << 16) | (ord("H") << 8) | 0x06


def find_hidraw(pid, serial=None):
    """[(path, serial)] of hidraw nodes for VID:pid (optionally one serial)."""
    found = []
    for node in sorted(glob.glob("/sys/class/hidraw/hidraw*")):
        info = {}
        try:
            with open(os.path.join(node, "device", "uevent")) as f:
                for line in f:
                    key, _, value = line.strip().partition("=")
                    info[key] = value
        except OSError:
            continue
        hid_id = info.get("HID_ID", "").split(":")
        if len(hid_id) != 3 or int(hid_id[1], 16) != VID or int(hid_id[2], 16) != pid:
            continue
        uniq = info.get("HID_UNIQ", "")
        if serial is None or uniq == serial:
            found.append(("/dev/" + os.path.basename(node), uniq))
    return found


def pick_one(devices, what):
    if len(devices) > 1:
        sys.exit("more than one %s found (%s): use --serial"
                 % (what, ", ".join(s for _, s in devices)))
    return devices[0] if devices else None


class Bootloader:
    def __init__(self, path):
        self.fd = os.open(path, os.O_RDWR)
        self.seq = 0
        # Drop anything left over from an earlier, interrupted run.
        while select.select([self.fd], [], [], 0)[0]:
            os.read(self.fd, REPORT_LEN)

    def close(self):
        os.close(self.fd)

    def request(self, cmd, addr=0, data=b"", length=None, timeout=5.0):
        self.seq = (self.seq + 1) & 0xFF
        if length is None:
            length = len(data)
        req = struct.pack("<BBBBI", cmd, self.seq, length, 0, addr) + data
        os.write(self.fd, b"\x00" + req.ljust(REPORT_LEN, b"\x00"))
        deadline = time.monotonic() + timeout
        while True:
            left = deadline - time.monotonic()
            if left <= 0 or not select.select([self.fd], [], [], left)[0]:
                raise RuntimeError("no reply to command 0x%02x" % cmd)
            reply = os.read(self.fd, REPORT_LEN)
            if len(reply) >= 4 and reply[0] == cmd and reply[1] == self.seq:
                break
        status, n = reply[2], reply[3]
        if status:
            raise RuntimeError("command 0x%02x at 0x%08x: %s"
                               % (cmd, addr, STATUS.get(status, status)))
        return reply[4:4 + n]

    def info(self):
        (protocol, version, app_start, app_max, data_max, app_valid,
         stay) = struct.unpack("<HHIIHBB", self.request(CMD_INFO)[:18])
        return dict(protocol=protocol, version=version, app_start=app_start,
                    app_max=app_max, data_max=data_max, app_valid=bool(app_valid),
                    stay=stay)

    def erase(self, addr):
        start, size = struct.unpack("<II", self.request(CMD_ERASE, addr, timeout=10.0))
        return start, size

    def write(self, addr, data):
        self.request(CMD_WRITE, addr, data)

    def crc(self, addr, length):
        return struct.unpack("<I", self.request(CMD_CRC, addr,
                                                struct.pack("<I", length)))[0]

    def boot(self):
        return bool(self.request(CMD_BOOT)[0])


def enter_bootloader(serial):
    """Ask the running application to reset into the bootloader."""
    app = pick_one(find_hidraw(APP_PID, serial), "application")
    if app is None:
        return None
    path, serial = app
    print("asking the application (%s, serial %s) to enter the bootloader"
          % (path, serial))
    fd = os.open(path, os.O_RDWR)
    try:
        buf = bytearray(BOOT_ENTRY_REPORT)
        fcntl.ioctl(fd, hidiocsfeature(len(buf)), buf)
    except OSError as e:
        # The device may leave the bus before the ioctl returns.
        if e.errno not in (errno.EPIPE, errno.ENODEV, errno.EIO, errno.ESHUTDOWN):
            raise
    finally:
        os.close(fd)
    return serial


def open_bootloader(serial, enter=True, wait_s=10.0):
    found = pick_one(find_hidraw(BOOTLOADER_PID, serial), "bootloader")
    if found is None and enter:
        serial = enter_bootloader(serial)
        if serial is None:
            sys.exit("no application (1209:%04x) or bootloader (1209:%04x) found"
                     % (APP_PID, BOOTLOADER_PID))
        deadline = time.monotonic() + wait_s
        while found is None and time.monotonic() < deadline:
            time.sleep(0.1)
            found = pick_one(find_hidraw(BOOTLOADER_PID, serial), "bootloader")
    if found is None:
        sys.exit("bootloader (1209:%04x) not found" % BOOTLOADER_PID)

    path, serial = found
    # udev may not have set the permissions yet.
    deadline = time.monotonic() + 3.0
    while True:
        try:
            return Bootloader(path), serial
        except PermissionError:
            if time.monotonic() > deadline:
                sys.exit("%s: permission denied (install tools/70-radio-head.rules)"
                         % path)
            time.sleep(0.1)


def print_info(info, serial):
    print("bootloader %x.%02x (protocol %d), serial %s"
          % (info["version"] >> 8, info["version"] & 0xFF, info["protocol"], serial))
    print("  application area 0x%08x, %d KB; application %s"
          % (info["app_start"], info["app_max"] // 1024,
             "valid" if info["app_valid"] else "NOT valid"))
    print("  in the bootloader because: %s" % STAY.get(info["stay"], info["stay"]))


def load_image(path):
    with open(path, "rb") as f:
        image = f.read()
    if path.endswith(".elf"):
        sys.exit("give the .bin, not the .elf")
    image += b"\xff" * (-len(image) % 4)
    try:
        size, crc = app_image.check_image(image)
    except ValueError as e:
        sys.exit("%s: %s" % (path, e))
    return image, crc


def progress(what, done, total):
    sys.stdout.write("\r  %-7s %3d%%" % (what, 100 * done // total))
    sys.stdout.flush()
    if done == total:
        sys.stdout.write("\n")


def update(bl, info, image, crc):
    start = info["app_start"]
    if len(image) > info["app_max"]:
        sys.exit("image is %d bytes, application area %d" % (len(image), info["app_max"]))
    t0 = time.monotonic()

    # Erase whole sectors from the start of the application area until the
    # image is covered. The sector holding the header goes first, so from
    # here until the end the board will not start a half-written image.
    addr, end = start, start + len(image)
    while addr < end:
        progress("erase", addr - start, len(image))
        sector, size = bl.erase(addr)
        addr = sector + size
    progress("erase", len(image), len(image))

    step = info["data_max"]
    for off in range(0, len(image), step):
        chunk = image[off:off + step]
        if chunk.count(0xFF) != len(chunk):
            bl.write(start + off, chunk)
        if off % (step * 64) == 0:
            progress("write", off, len(image))
    progress("write", len(image), len(image))

    # The whole image as written, with no header rule: must equal the CRC of
    # the file's bytes as they are.
    want = app_image.crc32_stm32(app_image.image_words(image))
    got = bl.crc(start, len(image))
    if got != want:
        sys.exit("verify FAILED: flash CRC 0x%08x, file 0x%08x" % (got, want))
    print("  verify  ok (%d bytes in %.1f s, image CRC 0x%08x)"
          % (len(image), time.monotonic() - t0, crc))

    if not bl.info()["app_valid"]:
        sys.exit("bootloader does not accept the image header; staying in the bootloader")


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("image", nargs="?", help="application .bin")
    ap.add_argument("--serial", help="board serial number, if more than one")
    ap.add_argument("--info", action="store_true", help="show bootloader info")
    ap.add_argument("--boot", action="store_true", help="start the application")
    ap.add_argument("--enter", action="store_true", help="only enter the bootloader")
    ap.add_argument("--no-boot", action="store_true",
                    help="stay in the bootloader after updating")
    args = ap.parse_args()

    if not (args.image or args.info or args.boot or args.enter):
        ap.error("give an image, or --info / --boot / --enter")

    image = None
    if args.image:
        image, crc = load_image(args.image)

    bl, serial = open_bootloader(args.serial, enter=not args.boot)
    try:
        info = bl.info()
        print_info(info, serial)
        if image is not None:
            update(bl, info, image, crc)
        if args.boot or (image is not None and not args.no_boot):
            valid = bl.boot()
            print("starting the application" if valid else
                  "resetting (no valid application: it will stay in the bootloader)")
    finally:
        bl.close()


if __name__ == "__main__":
    main()
