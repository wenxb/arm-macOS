#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Compile the board's PMIC GLINK battery and USB-C observer."""
import json
from pathlib import Path
import re
import runpy
import sys
import tomllib

# The fields of ChargeBoard.h, in order; board.toml has them in snake case.
CELL = ('series', 'capacity_mah', 'temp_bounds', 'fv_mv', 'full_mv', 'recharge_mv', 'full_ma', 'full_count',
        'unqualified_fv_mv', 'unqualified_full_mv', 'unqualified_recharge_mv', 'unqualified_ma', 'overvoltage_mv',
        'aged_cycles', 'aged_drop_mv', 'ffc_temp_bounds', 'ffc_skip_mv', 'ffc_fv_mv', 'ffc_ma', 'ffc_full_mv', 'ffc_full_ma')
WIRED = ('gear_mv', 'gear_drop_mv', 'fcc_ma')


def literal(value):
    return '{' + ', '.join(map(literal, value)) + '}' if isinstance(value, list) else str(value)


def constant(kind, name, table, fields):
    rows = [f'    .{re.sub("_(.)", lambda m: m[1].upper(), field)} = {literal(table[field])},' for field in fields]
    return [f'constexpr {kind} {name} = {{', *rows, '};']


def write_board_header(board_toml, output):
    board = tomllib.loads(board_toml.read_text())['power']
    if board['battery_layout'] != 'oplus' or not 1 <= board['ucsi_connector'] <= 127:
        raise ValueError('Unsupported battery layout or UCSI connector')
    wls = board.get('wireless', {})
    wls_enabled = bool(wls.get('enabled', False))
    wls_pins = wls.get('i2c_pins', [70, 71])
    if wls_enabled and len(wls_pins) != 2:
        raise ValueError('[power.wireless] i2c_pins must contain [sda, scl]')
    output.write_text('\n'.join([
        '// SPDX-License-Identifier: BSD-2-Clause-Patent',
        '// Generated from board.toml [power].',
        '#pragma once',
        '#include "ChargeBoard.h"',
        f'#define ERHAI_PMIC_CHANNEL {json.dumps(board["glink_channel"])}',
        f'#define ERHAI_UCSI_CONNECTOR {board["ucsi_connector"]}',
        f'#define ERHAI_FIXED_PD_MV {board["fixed_pd_mv"]}',
        f'#define ERHAI_PD_INPUT_MAX_UA {board["fixed_pd_max_input_ua"]}',
        f'#define ERHAI_PUMP_SOURCE_5V_UA {board["pump_source_5v_input_ua"]}',
        f'#define ERHAI_OTG_BOOST_MA {board["otg_boost_ma"]}',
        f'#define ERHAI_WLS_ENABLED {1 if wls_enabled else 0}',
        f'#define ERHAI_WLS_TLMM {wls.get("tlmm", 0x0f100000):#x}ULL',
        f'#define ERHAI_WLS_I2C_ADDR {wls.get("i2c_address", 0x36):#x}u',
        f'#define ERHAI_WLS_I2C_SDA {wls_pins[0]}u',
        f'#define ERHAI_WLS_I2C_SCL {wls_pins[1]}u',
        f'#define ERHAI_WLS_RX_CON_GPIO {wls.get("rx_con_gpio", 172)}u',
        f'#define ERHAI_WLS_RX_EVENT_GPIO {wls.get("rx_event_gpio", 108)}u',
        f'#define ERHAI_WLS_RX_EN_PPID {wls.get("rx_en_ppid", 0x789):#x}u',
        f'#define ERHAI_WLS_INSERT_DIS_PPID {wls.get("insert_dis_ppid", 0x78c):#x}u',
        f'#define ERHAI_WLS_BPP_ICL_UA {wls.get("bpp_icl_ua", 750000)}u',
        f'#define ERHAI_WLS_EPP_ICL_UA {wls.get("epp_icl_ua", 1200000)}u',
        f'#define ERHAI_WLS_EPP_PLUS_ICL_UA {wls.get("epp_plus_icl_ua", 1500000)}u',
        'namespace erhaipower {',
        *constant('CellData', 'kCell', board['cell'], CELL),
        *(constant('WiredData', 'kWired', board['wired'], WIRED) if 'wired' in board else []),
        '}', '']))
    return board


def main():
    if len(sys.argv) == 4 and sys.argv[1] == '--header':
        write_board_header(Path(sys.argv[2]), Path(sys.argv[3]))
        return
    repo = Path('/project')
    work = Path('/build/power')
    work.mkdir(exist_ok=True)
    here = Path(__file__).resolve().parent
    drivers = runpy.run_path(str(repo / 'tools/build-support/drivers.py'))
    board = write_board_header(drivers['BOARD_TOML'], work / 'ErhaiPowerBoard.h')
    # BatteryLimit.h: by the pumps' charge curves, or by the stock table of a board that charges through the PMIC alone.
    pumps_enabled = bool(board.get('pump', {}).get('pumps_enabled', True)) and 'pump' in board
    limit = here / 'wired' if ('wired' in board and not pumps_enabled) else here / 'pumped'
    drivers['compile_driver']('ErhaiPower',
        [here / 'ErhaiPower.cpp', here / 'ErhaiUsbcArbiter.cpp', here / 'AppleSMCBridge.cpp', here / 'PowerSource.cpp',
         here / 'WirelessHw.cpp', here / 'protocol/BatteryBattmgr.c', here / 'Sm8750Power/PortEvents.c'],
        [here, here / 'protocol', work, here / 'Sm8750Power', repo / 'drivers/common/tlmm', limit],
        descriptor=here / 'ErhaiPower.json')


if __name__ == '__main__':
    main()
