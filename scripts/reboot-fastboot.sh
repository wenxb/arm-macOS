#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause-Patent
# Reboot running macOS into fastboot mode via /opt/erhai/bin/boot-switch.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
PASS="${ARM_MACOS_SSH_PASS:-1123}"

exec "$ROOT/scripts/phone-ssh.sh" \
    "printf '%s\n' '$PASS' | sudo -S /opt/erhai/bin/boot-switch next fastboot"
