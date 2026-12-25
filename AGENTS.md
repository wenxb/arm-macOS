# arm-macOS — Agent Rules

先查看对应机型的记忆文件（当前活跃机型：`devices/oneplus13/memory.md`）。

任何决策之前先参考在线资料、参考项目是否已有更好的做法、实现，避免造轮子

## 环境与安全约束
- 启动 macOS 较慢（USB NCM 约 16s，WindowServer 约 40s）。
- macOS (`youngwen`) 和本机 root/sudo 密码均为 `1123`。
- **ARB 熔断红线（OnePlus 13 / dodge）**：`xbl_config_a` / `xbl_config_b` ARB 索引为 `1`；严禁刷入旧固件，严禁动 `xbl` / `abl` / `uefi` / `vbmeta` / `super`，严禁盲切槽位。
- **ESP 保护红线**：更新 `macos_esp` 时只写 `/EFI/DARWIN/BOOT.BIN`、`/EFI/DARWIN/BOOT.PREV.BIN` 与 `/EFI/UniXNU/BOOT.BIN`，严禁覆盖 `/EFI/DARWIN/erhai-sensors.pack`，并清零 `macos_nvram` 前 8192 字节；部署脚本必须校验 `erhai-sensors.pack` 未变。

## 架构路线与范围 guardrails
- **独立分支路线**：保持 Linux/Docker 主机 + macOS 26C62 的独立构建架构；**不要迁移到 UniXNU format 2**（该路线需要 macOS/Xcode 宿主与不同系统版本，且无 OnePlus 13/SM8750 支持）。
- **范围约束**：外接 USB-C DisplayPort/HDMI 显示输出**已移出范围**；不得主动修改 `drivers/soc/dp/`、`drivers/soc/display/NativeGopDisplay/NativeGopDisplay.cpp` 的外屏 `MaxSrcRectWidthForPipe` 路径，除非用户重新明确授权。
- **设备隔离**：板级文件只放 `devices/<device>/`；工具与脚本通过 `tools/device_config.py` 和 `ARM_MACOS_DEVICE`（默认 `oneplus13`）解析路径，禁止新增硬编码 `devices/oneplus13` 或 `boards/` 引用。
- **上游同步**：保留本地 OnePlus 13 修复（DPU command-mode、RPMh ACTIVE TCS/DP MMCX、4 摄/中文相机、触控/旋转/音频/背光/电源私有补丁）；TurnipMetal 以 `pins/mesa.lock.toml` + `pins/metal-compiler.lock.toml` 为准，不回退 metal2vulkan/Turnip 桥。
- **Boot Guard**：保持 `BOOT_GUARD_PAUSE_ATTEMPTS == BOOT_GUARD_MAX_ATTEMPTS`（2U）；s2idle 前后通过 boot-guard reset 机制避免把 parked CPU 误判为挂死。
- **测试约束**：禁止高并发跑全量 host tests（`gpu-device` 单测 RSS 可达 7 GiB，`platform-keystore` 约 450 MiB）；GPU/keystore 等重测必须单独串行，优先运行与改动匹配的 `tests/host-tests.toml` 子集。
- **真机状态**：未在设备上实测的功能不得写成“已完成”；实时状态以 `devices/oneplus13/memory.md` 为准。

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
