#!/usr/bin/env python3
"""Print the application's USB bcdDevice (e.g. 3.09) from its .elf and .bin.

    fw_version.py src/microphone.elf src/microphone.bin

The version a host sees is the device descriptor's bcdDevice, which the
build computes from the options (src/usb_descriptors.c). The release
workflow checks it against the tag (v3.09). Reads the address of
dev_descriptor from the ELF symbol table and bcdDevice from the .bin, so it
is the value actually flashed.
"""

import os
import struct
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import app_image  # noqa: E402

BCD_DEVICE_OFFSET = 12      # in struct usb_device_descriptor


def symbol_address(elf, name):
    nm = os.environ.get("NM", "arm-none-eabi-nm")
    out = subprocess.run([nm, elf], check=True, capture_output=True, text=True).stdout
    for line in out.splitlines():
        parts = line.split()
        if len(parts) == 3 and parts[2] == name:
            return int(parts[0], 16)
    sys.exit("%s: no symbol %s" % (elf, name))


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__.strip().split("\n\n")[1])
    elf, bin_path = sys.argv[1:]
    with open(bin_path, "rb") as f:
        image = f.read()
    image += b"\xff" * (-len(image) % 4)
    try:
        app_image.check_image(image)
    except ValueError as e:
        sys.exit("%s: %s" % (bin_path, e))
    off = symbol_address(elf, "dev_descriptor") - app_image.APP_START + BCD_DEVICE_OFFSET
    if not 0 <= off <= len(image) - 2:
        sys.exit("dev_descriptor is not in %s" % bin_path)
    bcd, = struct.unpack_from("<H", image, off)
    print("%x.%02x" % (bcd >> 8, bcd & 0xFF))


if __name__ == "__main__":
    main()
