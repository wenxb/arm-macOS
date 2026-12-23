#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Generate camera board constants from the supplied board.toml."""
import json
from pathlib import Path
import sys
import tomllib

def generate(source, target):
    c = tomllib.loads(Path(source).read_text())['camera']
    names = ['rear_address','rear_sda','rear_scl','rear_mclk','rear_mclk_gpio','rear_reset_ppid','rear_phy','rear_link_hz',
             'front_address','front_sda','front_scl','front_mclk','front_mclk_gpio','front_reset_gpio','front_phy','front_link_hz',
             'ultrawide_address','ultrawide_sda','ultrawide_scl','ultrawide_mclk','ultrawide_mclk_gpio','ultrawide_reset_gpio',
             'ultrawide_phy','ultrawide_link_hz','ultrawide_lanes',
             'tele_address','tele_sda','tele_scl','tele_mclk','tele_mclk_gpio','tele_reset_ppid','tele_phy','tele_link_hz','tele_lanes',
             'mclk_hz','lanes']
    lines = ['// SPDX-License-Identifier: BSD-2-Clause-Patent', '// Generated from board.toml; do not edit.', '#pragma once']
    for name in names:
        lines.append(f'#define ERHAI_CAMERA_{name.upper()} {int(c[name])}u')
    lines.append(f'#define ERHAI_CAMERA_REAR_VANA_PPID {int(c.get("rear_vana_ppid", 0))}u')
    if len(c['rails']) != 19:
        raise ValueError('Expected 19 sensor/CSIPHY rail records')
    for i, (name, sid, ldo, mv) in enumerate(c['rails']):
        lines.append(f'#define ERHAI_CAMERA_RAIL_{i} {{{json.dumps(name)}, {json.dumps(name)}, {json.dumps(name)}, {int(sid)}, {int(ldo)}, {int(mv)}, true}}')
    Path(target).parent.mkdir(parents=True, exist_ok=True)
    Path(target).write_text('\n'.join(lines)+'\n')
if __name__ == '__main__':
    generate(*sys.argv[1:])
