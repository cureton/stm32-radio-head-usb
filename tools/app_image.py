#!/usr/bin/env python3
"""Fill in the application header (common/boot_shared.h) after linking.

    app_image.py microphone.elf

Computes the image size and CRC the bootloader checks before starting the
application, and writes them into the ELF's .app_header section in place, so
both `make flash` (ST-Link, programs the ELF) and the .bin made from it for
tools/fw_update.py carry a valid header.

The image is what programming the ELF puts in flash: its loadable segments
from APP_START (gaps between sections inside a segment are the linker's zero
fill), padded with 0xFF to a multiple of 4. It must equal the flat binary
`objcopy -O binary` makes, which fw_update.py writes; this is checked. Also
importable: fw_update.py uses crc32_stm32() and check_image().
"""

import os
import struct
import subprocess
import sys
import tempfile

APP_START = 0x08004000
APP_MAX_SIZE = 512 * 1024 - 16 * 1024
APP_HEADER_OFFSET = 0x200
APP_HEADER_MAGIC = 0x50414852
APP_HEADER_VERSION = 1
APP_HEADER_LEN = 32
APP_HEADER_CRC_WORD = (APP_HEADER_OFFSET + 12) // 4

OBJCOPY = os.environ.get("OBJCOPY", "arm-none-eabi-objcopy")


def _crc_table():
    table = []
    for i in range(256):
        c = i << 24
        for _ in range(8):
            c = ((c << 1) ^ 0x04C11DB7) if c & 0x80000000 else (c << 1)
        table.append(c & 0xFFFFFFFF)
    return table


_TABLE = _crc_table()


def crc32_stm32(words, crc=0xFFFFFFFF):
    """The STM32 CRC unit: CRC-32/MPEG-2 over 32-bit words, MSB first."""
    for w in words:
        for shift in (24, 16, 8, 0):
            crc = ((crc << 8) & 0xFFFFFFFF) ^ _TABLE[((crc >> 24) ^ (w >> shift)) & 0xFF]
    return crc


def image_words(image):
    return struct.unpack("<%dI" % (len(image) // 4), image)


def image_crc(image):
    """CRC of an image as the bootloader computes it (crc field read as 0)."""
    words = list(image_words(image))
    words[APP_HEADER_CRC_WORD] = 0
    return crc32_stm32(words)


def check_image(image):
    """Raises ValueError unless image is a complete application image."""
    if len(image) < APP_HEADER_OFFSET + APP_HEADER_LEN or len(image) % 4:
        raise ValueError("image too short or not a multiple of 4 bytes")
    magic, version, size, crc = struct.unpack_from("<4I", image, APP_HEADER_OFFSET)
    if magic != APP_HEADER_MAGIC or version != APP_HEADER_VERSION:
        raise ValueError("no application header (is this a bootloader build?)")
    if size != len(image):
        raise ValueError("header size %d, file %d bytes" % (size, len(image)))
    if size > APP_MAX_SIZE:
        raise ValueError("image larger than the application area")
    if image_crc(image) != crc:
        raise ValueError("CRC mismatch: header not filled in or file damaged")
    return size, crc


def segment_image(elf):
    """The application area as programming the ELF leaves it: loadable
    segments' file bytes at their load addresses, 0xFF (erased) between.
    Fails if a segment lies outside the application area: `make flash`
    programs segments, and one below APP_START would overwrite the
    bootloader (e.g. ELF headers mapped into a page-aligned segment)."""
    with open(elf, "rb") as f:
        data = f.read()
    if data[:4] != b"\x7fELF" or data[4] != 1:
        raise ValueError("not a 32-bit ELF file")
    phoff, = struct.unpack_from("<I", data, 28)
    phentsize, phnum = struct.unpack_from("<HH", data, 42)
    image = bytearray()
    for i in range(phnum):
        p_type, offset, _, paddr, filesz = struct.unpack_from(
            "<5I", data, phoff + i * phentsize)
        if p_type != 1 or not filesz:
            continue
        if not (APP_START <= paddr and paddr + filesz <= APP_START + APP_MAX_SIZE):
            raise ValueError("loadable segment at 0x%08x-0x%08x is outside the "
                             "application area" % (paddr, paddr + filesz))
        start, end = paddr - APP_START, paddr - APP_START + filesz
        if len(image) < end:
            image += b"\xff" * (end - len(image))
        image[start:end] = data[offset:offset + filesz]
    return bytes(image) + b"\xff" * (-len(image) % 4)


def elf_to_bin(elf):
    """The flat binary the Makefile's .bin rule makes (padded to 4)."""
    with tempfile.TemporaryDirectory() as tmp:
        out = os.path.join(tmp, "image.bin")
        subprocess.run([OBJCOPY, "-O", "binary", elf, out], check=True)
        with open(out, "rb") as f:
            image = f.read()
    return image + b"\xff" * (-len(image) % 4)


def elf_to_image(elf):
    """The image, checked to be the same whether written from the ELF
    (ST-Link) or from the .bin (fw_update.py)."""
    image = segment_image(elf)
    if elf_to_bin(elf) != image:
        raise ValueError("the .bin differs from what the ELF programs "
                         "(a gap between loadable segments?)")
    return image


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    elf = sys.argv[1]

    try:
        image = bytearray(elf_to_image(elf))
    except ValueError as e:
        os.remove(elf)          # never leave it for `make flash`
        sys.exit("%s: %s" % (elf, e))
    magic, version = struct.unpack_from("<2I", image, APP_HEADER_OFFSET)
    if magic != APP_HEADER_MAGIC or version != APP_HEADER_VERSION:
        sys.exit("%s: no application header at offset 0x%x" % (elf, APP_HEADER_OFFSET))
    if len(image) > APP_MAX_SIZE:
        sys.exit("%s: %d bytes, more than the %d-byte application area"
                 % (elf, len(image), APP_MAX_SIZE))

    struct.pack_into("<4I", image, APP_HEADER_OFFSET,
                     APP_HEADER_MAGIC, APP_HEADER_VERSION, len(image), 0)
    crc = image_crc(bytes(image))
    header = struct.pack("<4I16x", APP_HEADER_MAGIC, APP_HEADER_VERSION, len(image), crc)

    with tempfile.TemporaryDirectory() as tmp:
        hdr = os.path.join(tmp, "header.bin")
        with open(hdr, "wb") as f:
            f.write(header)
        subprocess.run([OBJCOPY, "--update-section", ".app_header=" + hdr, elf],
                       check=True)

    check_image(elf_to_image(elf))   # what will be flashed checks out
    print("  app header: %d bytes, CRC 0x%08x" % (len(image), crc))


if __name__ == "__main__":
    main()
