# arm-macOS — Agent Rules

先查看对应机型的记忆文件（当前活跃机型：`devices/oneplus13/memory.md`）。

## 环境与安全约束
- 启动 macOS 较慢（USB NCM 约 16s，WindowServer 约 40s）。
- macOS (`youngwen`) 和本机 root/sudo 密码均为 `1123`。
- **ARB 熔断红线（OnePlus 13 / dodge）**：`xbl_config_a` / `xbl_config_b` ARB 索引为 `1`；严禁刷入旧固件，严禁动 `xbl` / `abl` / `uefi` / `vbmeta` / `super`，严禁盲切槽位。
- **ESP 保护红线**：更新 `macos_esp` 时只写 `/EFI/DARWIN/BOOT.BIN` 与 `/EFI/UniXNU/BOOT.BIN`，严禁覆盖 `/EFI/DARWIN/erhai-sensors.pack`，并清零 `macos_nvram` 前 8192 字节。

## 目录结构（设备隔离 + 公共复用）
- **机型专属目录** `devices/<device>/`（当前：`devices/oneplus13/`）：
  - `board.toml`, `erhai.dts`, `gop.toml`, `PanelReset.h`, `status-profile.json5`
  - `drivers/`（板级驱动：backlight / input / keyboard / pen-charger / touch）
  - `firmware/{uefi,vendor}/`（机型专属 UEFI 补丁与触控/功放固件）
  - `memory.md`, `DRIVERS-CHECKLIST.md`
- **跨机型公共目录**：
  - `drivers/common/`、`drivers/soc/`（公共契约与 SM8750 SoC 驱动）
  - `firmware/soc/sm8750/`、`firmware/{boot-manager,diagnostic,ufs-loader}/`（公共 SoC 固件与引导加载器）
  - `boot/`、`kernel/`、`image/`、`userland/`、`tools/`、`scripts/`、`tests/`、`docs/`、`pins/`
- **统一产物目录** `artifacts/`（已在 `.gitignore` 中忽略，同样区分共享与机型）：
  - `artifacts/shared/inputs` -> `/mnt/hdd/arm-macOS/shared/inputs`（跨机型共享 Apple IPSW / SDK / KDK / donor KC）
  - `artifacts/shared/references/`（移植参考仓库）
  - `artifacts/devices/<device>/build` -> `/mnt/hdd/arm-macOS/devices/<device>/build`（本机构建缓存、kext、`BOOT.BIN`、持久磁盘镜像）
  - `artifacts/devices/<device>/{images,backups,captures}/`（本机引导镜像、只读原厂备份、真机 DT 采集）

## 常用脚本（`scripts/`）与构建命令
- 构建桌面 `BOOT.BIN`（严禁裸跑 `tools/build boot --esp`）：
  `./scripts/build-desktop.sh --device oneplus13`
- 重启进入 fastboot：
  `./scripts/reboot-fastboot.sh`
- 部署到 ESP（需先进入 fastboot）：
  `./scripts/deploy-esp.sh --device oneplus13`
- 连接设备 SSH：
  `./scripts/phone-ssh.sh [command...]`
- 构建单个 kext 模块示例：
  `PATH="$PWD/tools/bin:$PATH" python3 tools/build <module> --inputs artifacts/shared/inputs --output artifacts/devices/oneplus13/build`
