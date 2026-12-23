# Boards

Each subdirectory under `boards/<codename>/` defines one target ARM64 device so the shared SoC drivers (`drivers/soc/`), kernel/image tooling (`kernel/`, `image/`, `tools/`), and userland (`userland/`) can build native macOS images for multiple models without duplicating SoC code.

## Current Boards

| Board dir | Device | SoC | Status |
|-----------|--------|-----|--------|
| `erhai/` | OnePlus 13 CN (`PJZ110` / `dodge`) | Qualcomm SM8750 | Active daily bring-up (display 120 Hz, touch, backlight, GPU/VPU, Wi-Fi/BT, audio/mic, 2S battery + Qi wireless, 4 cameras, sensors/rotation, lock-screen vkeyboard) |

## Adding a New Device

1. Create `boards/<codename>/board.toml` capturing panel timing/backlight, touch controller, audio amps, power/charging layout, camera sensors/rails, and USB-C mux wiring from the device's stock device tree.
2. Add any board-only kexts under `drivers/board/<codename>/`, reusing `drivers/soc/` and `drivers/common/` wherever the SoC matches.
3. Place device-specific stock backups, DT captures, and built images under the ignored `artifacts/{backups,captures,images}/<device>/` directories (large volumes on `/mnt/hdd/arm-macOS/`).
