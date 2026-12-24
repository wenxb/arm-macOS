#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Compile the Sm8750Dp DisplayPort kext using the pinned build environment."""
from pathlib import Path
import runpy
import sys

here = Path(__file__).resolve().parent
drivers = runpy.run_path('/project/tools/build-support/drivers.py')
INCLUDE = drivers['INCLUDE']
DRIVERS = drivers['DRIVERS']
PROJECT = drivers['PROJECT']

drivers['run'](sys.executable, here / 'dp-phy-tables.py', 'header', here, INCLUDE / 'DpQmpTables.h')
drivers['run'](sys.executable, DRIVERS / 'soc/usb/host/board-header.py',
               PROJECT / 'devices/oneplus13/board.toml', INCLUDE / 'ErhaiUsbHostBoard.h')
drivers['run'](sys.executable, DRIVERS / 'soc/display/dpu/board-header.py',
               PROJECT / 'devices/oneplus13/board.toml', INCLUDE / 'ErhaiDpuBoard.h')

sources = [
    here / 'Sm8750Dp.cpp',
    here / 'DpAuxEngine.cpp',
    here / 'DpComboPhy.cpp',
    here / 'DpSm8750.cpp',
    here / 'DpSm8750Kernel.cpp',
]
includes = [
    here,
    INCLUDE,
    DRIVERS / 'soc/display/Sm8750Dpu',
    DRIVERS / 'soc/display/dpu',
    DRIVERS / 'soc/usb/host/Sm8750UsbHost',
    DRIVERS / 'soc/usb/Sm8750Dwc3',
    DRIVERS / 'soc/power/pump',
]
drivers['compile_driver']('Sm8750Dp', sources, includes, descriptor=here / 'Sm8750Dp.json')
