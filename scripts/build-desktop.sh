#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause-Patent
# Build persistent desktop BOOT.BIN using artifacts/shared/inputs and artifacts/devices/<device>/build.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
DEVICE="${ARM_MACOS_DEVICE:-oneplus13}"
if [[ "${1:-}" == "--device" ]]; then
    DEVICE="$2"
    shift 2
fi

INPUTS="${ARM_MACOS_INPUTS:-$ROOT/artifacts/shared/inputs}"
OUTPUT="${ARM_MACOS_OUTPUT:-$ROOT/artifacts/devices/$DEVICE/build}"
VOLUMES="$OUTPUT/desktop/volumes"

export PATH="$ROOT/tools/bin:$PATH"

for req in "$INPUTS" "$OUTPUT" "$VOLUMES/scratch-disk.img" "$VOLUMES/scratch-project.img" \
           "$VOLUMES/graphics.trustcache" "$VOLUMES/disk.img"; do
    if [[ ! -e "$req" ]]; then
        echo "error: missing required build input/volume: $req" >&2
        exit 1
    fi
done

cd "$ROOT"
exec python3 tools/build boot --esp --persistent-data --reset-after 0 \
    --inputs "$INPUTS" \
    --output "$OUTPUT" \
    --data-seed "$VOLUMES/scratch-disk.img" \
    --project-image "$VOLUMES/scratch-project.img" \
    --trust-cache "$VOLUMES/graphics.trustcache" \
    --root-image "$VOLUMES/disk.img" \
    "$@"
