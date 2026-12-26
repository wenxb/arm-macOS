#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Generate the board's connector thermistor channels and thermal envelope trips for Sm8750Thermal.

Usage: board-header.py <board.toml> <out-dir>
Writes ErhaiThermalConnectors.h and ErhaiThermalTrips.h into <out-dir>.
"""
import json
from pathlib import Path
import sys
import tomllib

ROLES = ('connector', 'connector2')
thermal = tomllib.loads(Path(sys.argv[1]).read_text())['thermal']
out = Path(sys.argv[2])
out.mkdir(parents=True, exist_ok=True)

connectors = thermal['connectors']
rows = [f'    {{{json.dumps(c["name"])}, {json.dumps(c["label"])}, "", {c["reg"]:#x}, Gen::gen{c["gen"]}, '
        f'{c["decimation"]}, {c["settle_us"]}, Role::{role}}},' for c, role in zip(connectors, ROLES, strict=True)]
(out / 'ErhaiThermalConnectors.h').write_text('\n'.join([
    '// SPDX-License-Identifier: BSD-2-Clause-Patent',
    '// Generated from devices/oneplus13/board.toml [thermal].',
    '#pragma once',
    'namespace sm8750thermal::adc {',
    'constexpr ChannelDesc connectors[] = {', *rows, '};', '}', '']))


def trip(name):
    return f'{{{int(round(thermal[f"{name}_c"] * 1000))}, {int(round(thermal[f"{name}_hyst_c"] * 1000))}}}'

assert thermal["cpu_step_c"] > 0 and thermal["skin_step_c"] > 0, "table step_c must be positive"


trips = [
    f'constexpr Trip tsensHot{trip("tsens_hot")};',
    f'constexpr Trip cpuPassive{trip("cpu_passive")};',
    f'constexpr Trip gpuPassive{trip("gpu_passive")};',
    f'constexpr Trip xoPassive0{trip("xo_passive0")};',
    f'constexpr Trip xoPassive1{trip("xo_passive1")};',
    f'constexpr Trip xoHot{trip("xo_hot")};',
    f'constexpr Trip skinPassive{trip("skin_passive")};',
    f'constexpr int criticalMilliC = {int(round(thermal["critical_c"] * 1000))};',
    f'constexpr unsigned cpuPollMs = {int(thermal["cpu_poll_ms"])}, gpuPollMs = {int(thermal["gpu_poll_ms"])}, '
    f'xoPollMs = {int(thermal["xo_poll_ms"])}, skinPollMs = {int(thermal["skin_poll_ms"])};',
    f'constexpr int cpuStepMilliC = {int(round(thermal["cpu_step_c"] * 1000))}, '
    f'skinStepMilliC = {int(round(thermal["skin_step_c"] * 1000))};',
    f'constexpr unsigned xoGpuLowerState = {int(thermal["xo_gpu_lower_state"])};',
]
(out / 'ErhaiThermalTrips.h').write_text('\n'.join([
    '// SPDX-License-Identifier: BSD-2-Clause-Patent',
    '// Generated from devices/oneplus13/board.toml [thermal].',
    '#pragma once',
    'namespace erhai {',
    *trips,
    '}', '']))
