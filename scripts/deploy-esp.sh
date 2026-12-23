#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause-Patent
# Safely deploy BOOT.BIN to both ESP paths via RAM installer,
# preserving /EFI/DARWIN/erhai-sensors.pack and clearing NVRAM header.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
DEVICE="${ARM_MACOS_DEVICE:-oneplus13}"
if [[ "${1:-}" == "--device" ]]; then
    DEVICE="$2"
    shift 2
fi

SERIAL="${ARM_MACOS_SERIAL:-3B1F6JE5MS11GPZV}"
INSTALLER="${ARM_MACOS_INSTALLER:-$ROOT/artifacts/devices/$DEVICE/images/oneplus13-installer-gzip96-v4.img}"
BOOT_BIN="${ARM_MACOS_BOOT_BIN:-$ROOT/artifacts/devices/$DEVICE/build/BOOT.BIN}"
TTY="${ARM_MACOS_TTY:-/dev/ttyACM0}"

for req in "$INSTALLER" "$BOOT_BIN"; do
    if [[ ! -f "$req" ]]; then
        echo "error: missing file: $req" >&2
        exit 1
    fi
done

echo "==> Booting RAM installer for $DEVICE on $SERIAL ..."
fastboot -s "$SERIAL" boot "$INSTALLER"

echo "==> Waiting for $TTY ..."
for _ in $(seq 1 60); do
    [[ -e "$TTY" ]] && break
    sleep 0.5
done
[[ -e "$TTY" ]] || { echo "error: $TTY did not appear" >&2; exit 1; }

PYTHONPATH="$ROOT/tools/installer" python3 - "$BOOT_BIN" "$TTY" <<'PY'
import hashlib, sys
from pathlib import Path
from transport import Serial

boot_path, tty = Path(sys.argv[1]), sys.argv[2]
sha = hashlib.sha256(boot_path.read_bytes()).hexdigest()
print(f"==> Uploading {boot_path.name} ({boot_path.stat().st_size} B, sha256={sha[:16]}...)")

s = Serial(path=tty)
try:
    s.run("mkdir -p /mnt && (mount /dev/block/by-name/macos_esp /mnt || mount /dev/disk/by-partlabel/macos_esp /mnt)")
    print(s.run("ls -la /mnt/EFI/DARWIN/erhai-sensors.pack"))
    s.upload(boot_path, "/mnt/EFI/DARWIN/BOOT.BIN")
    s.upload(boot_path, "/mnt/EFI/UniXNU/BOOT.BIN")
    verify = s.run("sha256sum /mnt/EFI/DARWIN/BOOT.BIN /mnt/EFI/UniXNU/BOOT.BIN /mnt/EFI/DARWIN/erhai-sensors.pack")
    print(verify)
    if verify.count(sha) != 2:
        raise RuntimeError(f"BOOT.BIN sha256 mismatch on ESP: expected 2 matches of {sha}")
    s.run("dd if=/dev/zero of=/dev/block/by-name/macos_nvram bs=8192 count=1 conv=fsync 2>/dev/null || "
          "dd if=/dev/zero of=/dev/disk/by-partlabel/macos_nvram bs=8192 count=1 conv=fsync")
    s.run("sync && umount /mnt")
    print("==> ESP updated safely, rebooting into macOS...")
    s.run("(sleep 1; reboot) >/dev/null 2>&1 &")
finally:
    s.close()
PY
