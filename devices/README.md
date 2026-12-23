# Devices

Every target ARM64 device lives in its own self-contained subdirectory under `devices/<device>/`, while SoC drivers (`drivers/soc/`), common platform contracts (`drivers/common/`), shared SoC firmware (`firmware/soc/`), boot/kernel/image/userland/tools remain shared at the repository root.

Likewise, ignored build outputs and large images are strictly separated under `artifacts/`:
- `artifacts/shared/` — Apple IPSW / SDK / KDK / donor KC (`inputs -> /mnt/hdd/arm-macOS/shared/inputs`) and reference repos (`references/`)
- `artifacts/devices/<device>/` — device-specific `build -> /mnt/hdd/arm-macOS/devices/<device>/build`, `images/`, `backups/`, `captures/`

## Supported Devices

| Directory | Model | SoC | Status |
|-----------|-------|-----|--------|
| `devices/oneplus13/` | OnePlus 13 CN (`PJZ110` / `dodge`) | Qualcomm SM8750 | Active daily driver (120 Hz BOE AA569 display & calibrated backlight, S3910 IRQ touch, Adreno 830 Metal + VPU 4K, Wi-Fi/BT, AW88461 speaker + mic, 2S battery + NU1669 Qi wireless, 4 cameras + Photo Booth CMIO, rotation + lock-screen vkeyboard) |

## Adding a New Device

1. Create `devices/<codename>/` containing:
   - `board.toml`, `<board>.dts`, `gop.toml`, `status-profile.json5`
   - `drivers/` for any board-only drivers (panel backlight, touch controller, buttons)
   - `firmware/{uefi,vendor}/` for device-only UEFI patches and vendor calibrations
   - `memory.md` and `DRIVERS-CHECKLIST.md`
2. Reuse `drivers/soc/` and `firmware/soc/<soc>/` whenever the SoC matches.
3. Place stock partition backups, DT captures, and build directory under `artifacts/devices/<codename>/` (with large volumes under `/mnt/hdd/arm-macOS/devices/<codename>/build`).
