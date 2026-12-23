# arm-macOS — Agent Rules

先查看 `memory.md`（位于仓库根目录）。

## 环境与安全约束
- 启动 macOS 较慢（USB NCM 约 16s，WindowServer 约 40s）。
- macOS (`youngwen`) 和本机 root/sudo 密码均为 `1123`。
- **ARB 熔断红线（OnePlus 13 / dodge）**：`xbl_config_a` / `xbl_config_b` ARB 索引为 `1`；严禁刷入旧固件，严禁动 `xbl` / `abl` / `uefi` / `vbmeta` / `super`，严禁盲切槽位。
- **ESP 保护红线**：更新 `macos_esp` 时只写 `/EFI/DARWIN/BOOT.BIN` 与 `/EFI/UniXNU/BOOT.BIN`，严禁覆盖 `/EFI/DARWIN/erhai-sensors.pack`，并清零 `macos_nvram` 前 8192 字节。

## 目录约定
- `boards/<device>/`：各机型硬件配置与板级清单（当前包含 `erhai` = OnePlus 13 / PJZ110 / SM8750；新增机型按 `boards/README.md` 扩展）。
- `drivers/soc/`：可复用的 SoC 驱动；`drivers/board/`：板级驱动；`drivers/common/`：公共契约与平台层。
- `artifacts/`（已在 `.gitignore` 中忽略）：统一产物与大文件目录：
  - `artifacts/inputs` -> `/mnt/hdd/arm-macOS/inputs`（Apple IPSW / SDK / KDK / donor KC）
  - `artifacts/build` -> `/mnt/hdd/arm-macOS/build`（构建缓存、kext、`BOOT.BIN`、持久磁盘镜像）
  - `artifacts/images/<device>/`（当前在用的引导/安装器镜像）
  - `artifacts/backups/<device>-stock/`（只读原厂分区备份）
  - `artifacts/captures/<device>/`（真机 DT / 固件采集）
  - `artifacts/references/`（移植参考仓库）

## 构建与部署
- 构建桌面 `BOOT.BIN`（严禁裸跑 `tools/build boot --esp`）：
  `./tools/build-desktop.sh`
- 部署到 OnePlus 13 ESP（需先进入 fastboot，再由脚本引导 RAM installer 并写入两份 `BOOT.BIN`）：
  `./tools/deploy-esp.sh`
- 构建单个 kext 模块示例：
  `PATH="$PWD/tools/bin:$PATH" python3 tools/build <module> --inputs artifacts/inputs --output artifacts/build`
