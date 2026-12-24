#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Compile the board's PMIC GLINK battery and USB-C observer."""
import json
from pathlib import Path
import runpy
import tomllib

repo = Path('/project')
work = Path('/build/power')
work.mkdir(exist_ok=True)
here = Path(__file__).resolve().parent
board = tomllib.loads((repo/'devices/oneplus13/board.toml').read_text())['power']
if board['battery_layout'] != 'oplus' or not 1 <= board['ucsi_connector'] <= 127:
    raise ValueError('Unsupported battery layout or UCSI connector')
wls = board.get('wireless', {})
wls_enabled = bool(wls.get('enabled', False))
wls_pins = wls.get('i2c_pins', [70, 71])
if wls_enabled and len(wls_pins) != 2:
    raise ValueError('[power.wireless] i2c_pins must contain [sda, scl]')
(work/'ErhaiPowerBoard.h').write_text(
    '// SPDX-License-Identifier: BSD-2-Clause-Patent\n'
    f'#define ERHAI_PMIC_CHANNEL {json.dumps(board["glink_channel"])}\n'
    f'#define ERHAI_UCSI_CONNECTOR {board["ucsi_connector"]}\n'
    f'#define ERHAI_FIXED_PD_MV {board["fixed_pd_mv"]}\n'
    f'#define ERHAI_PD_INPUT_MAX_UA {board["fixed_pd_max_input_ua"]}\n'
    f'#define ERHAI_PUMP_SOURCE_5V_UA {board["pump_source_5v_input_ua"]}\n'
    f'#define ERHAI_OTG_BOOST_MA {board["otg_boost_ma"]}\n'
    f'#define ERHAI_WLS_ENABLED {1 if wls_enabled else 0}\n'
    f'#define ERHAI_WLS_TLMM {wls.get("tlmm", 0x0f100000):#x}ULL\n'
    f'#define ERHAI_WLS_I2C_ADDR {wls.get("i2c_address", 0x36):#x}u\n'
    f'#define ERHAI_WLS_I2C_SDA {wls_pins[0]}u\n'
    f'#define ERHAI_WLS_I2C_SCL {wls_pins[1]}u\n'
    f'#define ERHAI_WLS_RX_CON_GPIO {wls.get("rx_con_gpio", 172)}u\n'
    f'#define ERHAI_WLS_RX_EVENT_GPIO {wls.get("rx_event_gpio", 108)}u\n'
    f'#define ERHAI_WLS_RX_EN_PPID {wls.get("rx_en_ppid", 0x789):#x}u\n'
    f'#define ERHAI_WLS_INSERT_DIS_PPID {wls.get("insert_dis_ppid", 0x78c):#x}u\n'
    f'#define ERHAI_WLS_BPP_ICL_UA {wls.get("bpp_icl_ua", 750000)}u\n'
    f'#define ERHAI_WLS_EPP_ICL_UA {wls.get("epp_icl_ua", 1200000)}u\n'
    f'#define ERHAI_WLS_EPP_PLUS_ICL_UA {wls.get("epp_plus_icl_ua", 1500000)}u\n')
drivers = runpy.run_path(str(repo/'tools/build-support/drivers.py'))
drivers['compile_driver']('ErhaiPower',
    [here/'ErhaiPower.cpp', here/'ErhaiUsbcArbiter.cpp', here/'AppleSMCBridge.cpp', here/'PowerSource.cpp',
     here/'WirelessHw.cpp', here/'protocol/BatteryBattmgr.c', here/'Sm8750Power/PortEvents.c'],
    [here, here/'protocol', work, here/'Sm8750Power', repo/'drivers/common/tlmm'],
    descriptor=here/'ErhaiPower.json')
