#!/usr/bin/env python3
"""Pack a z2plus Wi-Fi firmware image for the 8783 firmware update helper.

The output file is meant to be flashed at the 8783 partition_userdata1 base
address (0x704D1000): a 32 byte header followed by the raw z2plus image.

usage: pack-wifi-firmware.py <image.bin> [--offset 0xC000] [-o wifi_fw_img.bin]
"""

import argparse
import struct
import zlib


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("image", help="z2plus firmware image (firmware_is.bin or flash_is.bin)")
    ap.add_argument("--offset", default="0xC000",
                    help="z2plus flash offset to program (default 0xC000 = fw1)")
    ap.add_argument("-o", "--output", default="wifi_fw_img.bin")
    args = ap.parse_args()

    data = open(args.image, "rb").read()
    offset = int(args.offset, 0)
    if offset % 0x1000 != 0:
        raise SystemExit("offset must be 4 KB aligned")
    if not data:
        raise SystemExit("empty image")

    crc = zlib.crc32(data) & 0xFFFFFFFF
    header = struct.pack("<8sIII3I", b"WIFIFW01", len(data), offset, crc, 0, 0, 0)
    with open(args.output, "wb") as f:
        f.write(header + data)

    print(f"{args.output}: {len(data)} bytes, offset 0x{offset:x}, crc32 0x{crc:08x}")


if __name__ == "__main__":
    main()
