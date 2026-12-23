#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Generate the AW88461 Music register tables from the OnePlus 13 OEM tables."""
import hashlib
import struct
import sys
from pathlib import Path

repo = Path(__file__).resolve().parents[3]
TABLES = {
    0x34: ('8537c3363ca044a9e111400dc3e5abf8d610298a49748f2d0c502ad50e347394', 1),
    0x35: ('58a3710faa414647bcacfa228848d6875295c23019d62a0002591eb64851173a', 2),
}
ALLOWED = (*range(0x03, 0x20), *range(0x30, 0x39), *range(0x3a, 0x40), *range(0x50, 0x6e))
REQUIRED = {0x04, 0x05, 0x06}


def parse(addr, expected_sha, chsel):
    path = repo / f'devices/oneplus13/firmware/vendor/audio/aw882308-{addr:02x}.bin'
    data = path.read_bytes()
    if hashlib.sha256(data).hexdigest() != expected_sha:
        raise ValueError(f'{path}: unexpected digest')
    if len(data) != 74 * 4:
        raise ValueError(f'{path}: expected 74 register pairs')
    pairs = list(struct.iter_unpack('<HH', data))
    seen = set()
    for reg, value in pairs:
        if reg not in ALLOWED or reg in seen:
            raise ValueError(f'{path}: invalid or duplicate register {reg:#x}')
        seen.add(reg)
    if not REQUIRED <= seen:
        raise ValueError(f'{path}: missing required registers')
    if ((dict(pairs)[0x06] >> 10) & 3) != chsel:
        raise ValueError(f'{path}: wrong I2S channel')
    return pairs


rows = []
for addr, (sha, chsel) in sorted(TABLES.items()):
    pairs = parse(addr, sha, chsel)
    rows.append(', '.join(f'{{0x{reg:02x},0x{value:04x}}}' for reg, value in pairs))

Path(sys.argv[1]).write_text(
    '// Generated from devices/oneplus13/firmware/vendor/audio/aw882308-*.bin; see the adjacent .license files.\n'
    'static const struct { unsigned short reg, value; } profile[2][74] = {\n'
    + ''.join('    {' + row + '},\n' for row in rows) + '};\n'
)
