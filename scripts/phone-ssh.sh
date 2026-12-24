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
    local self
    self="$(ip -6 addr show dev "$iface" scope link 2>/dev/null | awk '/inet6/{sub(/\/.*/,"",$2); print $2; exit}')"
    local peer
    peer="$(ping6 -c 2 -W 1 -I "$iface" ff02::1 2>/dev/null | awk -v self="$self" '
        /bytes from fe80::/ {
            addr = $4
            sub(/%.*/, "", addr)
            sub(/:$/, "", addr)
            if (addr != self && addr != "fe80::1") { print addr; exit }
        }')"
    if [[ -n "$peer" ]]; then
        printf '%s\n' "$peer"
        return 0
    fi
    ip -6 neigh show dev "$iface" 2>/dev/null | awk -v self="$self" '$1 ~ /^fe80::/ && $1 != self && $1 != "fe80::1" && $NF != "FAILED" {print $1; exit}'
}

if [[ -z "$HOST" ]]; then
    if ip link show "$USB_IFACE" >/dev/null 2>&1; then
        if ! ip -6 addr show dev "$USB_IFACE" scope link 2>/dev/null | grep -q 'inet6 fe80::'; then
            printf '%s\n' "$PASS" | sudo -S ip link set "$USB_IFACE" up >/dev/null 2>&1 || true
            printf '%s\n' "$PASS" | sudo -S ip -6 addr replace fe80::1/64 dev "$USB_IFACE" nodad >/dev/null 2>&1 || true
        fi
        peer="$(discover_peer "$USB_IFACE" || true)"
        [[ -n "$peer" ]] && HOST="${peer}%${USB_IFACE}"
    elif ip link show "$WIFI_IFACE" >/dev/null 2>&1; then
        peer="$(discover_peer "$WIFI_IFACE" || true)"
        [[ -n "$peer" ]] && HOST="${peer}%${WIFI_IFACE}"
    fi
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
