#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause-Patent
# Reboot running macOS into fastboot mode via /opt/erhai/bin/boot-switch.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
PASS="${ARM_MACOS_SSH_PASS:-1123}"

rc=0
"$ROOT/scripts/phone-ssh.sh" \
    "printf '%s\n' '$PASS' | sudo -S /opt/erhai/bin/boot-switch next fastboot" || rc=$?
# SSH exits 255 when the phone drops the USB NCM link during shutdown.
if [[ "$rc" -ne 0 && "$rc" -ne 255 ]]; then
    exit "$rc"
fi
