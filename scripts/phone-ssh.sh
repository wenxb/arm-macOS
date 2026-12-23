#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause-Patent
# Connect to macOS on the device via USB NCM (preferred) or Wi-Fi IPv6 link-local.
set -euo pipefail

USER_NAME="${ARM_MACOS_SSH_USER:-youngwen}"
PASS="${ARM_MACOS_SSH_PASS:-1123}"
USB_IFACE="${ARM_MACOS_USB_IFACE:-enx025049414e03}"
WIFI_IFACE="${ARM_MACOS_WIFI_IFACE:-enp6s0}"
HOST="${ARM_MACOS_HOST:-}"

discover_peer() {
    local iface="$1"
    ip link show "$iface" >/dev/null 2>&1 || return 1
    ip -6 neigh show dev "$iface" 2>/dev/null | awk '$1 ~ /^fe80::/ && $1 != "fe80::1" {print $1; exit}'
}

if [[ -z "$HOST" ]]; then
    for iface in "$USB_IFACE" "$WIFI_IFACE"; do
        if ip link show "$iface" >/dev/null 2>&1; then
            ping6 -c 1 -W 1 -I "$iface" ff02::1 >/dev/null 2>&1 || true
            peer="$(discover_peer "$iface" || true)"
            if [[ -n "$peer" ]]; then
                HOST="${peer}%${iface}"
                break
            fi
        fi
    done
fi

if [[ -z "$HOST" ]]; then
    echo "error: no macOS peer discovered on $USB_IFACE or $WIFI_IFACE (set ARM_MACOS_HOST=...)" >&2
    exit 1
fi

ASKPASS="$(mktemp /tmp/arm-macos-askpass.XXXXXX)"
trap 'rm -f "$ASKPASS"' EXIT
cat >"$ASKPASS" <<EOF
#!/bin/sh
printf '%s\n' '$PASS'
EOF
chmod 700 "$ASKPASS"

DISPLAY=:0 SSH_ASKPASS="$ASKPASS" SSH_ASKPASS_REQUIRE=force \
    exec setsid -w ssh -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null \
    -o ConnectTimeout=10 "${USER_NAME}@${HOST}" "$@"
