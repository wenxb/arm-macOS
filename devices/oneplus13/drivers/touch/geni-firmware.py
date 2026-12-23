#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Generate the C byte array embedding the pinned OnePlus 13 QUP4 SPI SEFW."""
from pathlib import Path
import hashlib
import struct
import sys

PIN = "3ea1a3aa89bd68e76491e3a2a55f46ba674cf4f96f11b1eb10a46c5fe853951e"


def main():
    source, output = Path(sys.argv[1]), Path(sys.argv[2])
    data = source.read_bytes()
    if len(data) != 2141 or hashlib.sha256(data).hexdigest() != PIN:
        raise SystemExit("stock-spi-sefw.bin differs from the pinned OnePlus 13 QUP4 SPI SEFW")
    header = struct.unpack_from("<III8H", data)
    if header != (0x57464553, 1, 0x40000000, 1, 2818, 9, 442, 28, 69, 2072, 1796):
        raise SystemExit("unexpected SEFW header")
    lines = [
        "// SPDX-License-Identifier: BSD-2-Clause-Patent",
        "// Generated from devices/oneplus13/firmware/vendor/S3910/stock-spi-sefw.bin; do not edit.",
        "#include <stdint.h>",
        "const uint8_t oneplus13_geni_spi_firmware[2141] = {",
    ]
    for offset in range(0, len(data), 12):
        lines.append("    " + ", ".join(f"0x{byte:02x}" for byte in data[offset:offset + 12]) + ",")
    lines += [
        "};",
        "const uint32_t oneplus13_geni_spi_firmware_size = 2141;",
        "",
    ]
    output.write_text("\n".join(lines))


if __name__ == "__main__":
    main()
