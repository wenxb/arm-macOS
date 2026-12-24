# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Resolve the active device directory (ARM_MACOS_DEVICE, default 'oneplus13')."""
import os
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
DEFAULT_DEVICE = 'oneplus13'


def device_name(override=None):
    name = (override or os.environ.get('ARM_MACOS_DEVICE') or DEFAULT_DEVICE).strip()
    if not name or '/' in name or '\\' in name or name in ('.', '..'):
        raise ValueError(f'Invalid device name: {name!r}')
    return name


def device_dir(repo=REPO, device=None):
    return Path(repo) / 'devices' / device_name(device)


def board_toml(repo=REPO, device=None):
    return device_dir(repo, device) / 'board.toml'


def device_rel(subpath='', device=None):
    base = f'devices/{device_name(device)}'
    return f'{base}/{subpath}' if subpath else base
