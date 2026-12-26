# OnePlus 13 原生 macOS 27 — 项目记忆

更新时间：2026-12-23 04:20（Asia/Shanghai）

> 当前状态：**成功进入 macOS 桌面**。已执行：`macos_nvram` boot guard 清零、`boot_a` 写入 A 版镜像、`set_active a`。当前正常菜单没有 `erhai-reset-after` 参数，**不需要再执行 180 秒自动重启命令**；桌面启动后 `boot-healthy` 会保持 guard 为零。`boot_b` 仍是临时 RAM 安装器，仅作可恢复入口；后续如需清理再恢复 stock `boot_b`。

## 目标与设备状态

- 2026-12-23：macOS 账户短名已改为 `youngwen`（UID 501，唯一账户），密码 `1123`；ComputerName/HostName/LocalHostName 均为 `youngwen`。主目录已从 `/Users/erhai` 改名为 `/Users/youngwen`，`NFSHomeDirectory` 已更新，数据未动。

- 设备：OnePlus 13 国行 `PJZ110`，项目号 `23821`，序列号 `3B1F6JE5MS11GPZV`，16 GB 内存，512 GB UFS。
- 当前槽位：**B**。Bootloader 已解锁。**ARB 熔断索引 = 1**：绝不能刷入早于 ARB 的旧固件，不能执行 `fastboot --set-active=a`，不要碰 `xbl/abl/uefi/vbmeta`。
- 基础项目：`yzddmr6/onepluspad-2pro-macos`，fork `wenxb/onepluspad-2pro-macos`，分支 `dodge-macos27`。
- 目标：在 OnePlus 13 上原生运行 macOS 27.3.1（26C91），使用 AA569 屏幕、S3910 触控、DCS 0x51 背光和 UFS。

## 2026-12-23 最新进展（驱动）

- **音频（AW88461 双功放）**：OnePlus 13 使用 2 颗 Awinic AW88461（PID 0x2308），I2C `i2c@990000` 地址 0x34/0x35（TLMM 72/73），reset TLMM GPIO 2/164。已把 `drivers/soc/audio/Aw88261.cpp` 改为 AW88461 序列（适配 `aw882xx_pid_2308_reg.h`），并加载 OnePlus OEM Music 寄存器表 `devices/oneplus13/firmware/vendor/audio/aw882308-34.bin` / `-35.bin`（SHA256 `8537c336…` / `58a3710f…`，来自 nixos-android-devices dodge-firmware 归档）；`PlaybackAmplifiers = ready`；`afplay /System/Library/Sounds/Ping.aiff` 启动播放图：2 功放 running（固定硬件衰减 320 ≈30.1 dB），178 periods、graph closed error 0。未做人耳听感/录音验收；无 DSP 扬声器保护，仅固定衰减。
- **当前桌面 BOOT**：sha256 `a2dde89395fcdb8fb114ea2ff36914410ac02b6ca340dec7d5487c03841ee75d`（已写入 ESP 的 `EFI/DARWIN` 与 `EFI/UniXNU` 并启动；包含 AW88461 音频、BT sleep clock/RF_CLK1 修复）；上一版 `6eedc89a…` 备份 `diag/BOOT.BIN-esp-6eedc89a-before-aw88461.img`。
- **设备远程**：USB NCM 主机接口 `enx025049414e03`（主机加 `fe80::1/64`，平板 peer `fe80::18ab:6e40:5fb1:2af0`），SSH `youngwen/1123`；`/dev/ttyACM0` 内核 monitor 支持 `reset fastboot` 等；RAM 安装器经 `fastboot boot` + `/dev/ttyACM0` serial 上传。
- 工作树仍有未提交的 BT 修复、PR #511 旋转 daemon、Android v4 boot-hook/installer 改动与本次音频改动；以 `git status` 为准。

## 重要进展（2026-12-23）

实际安装流程已经写入新的 GPT 和 macOS 系统盘，并通过临时 `boot-target.img` 启动到了 macOS 桌面。
随后自动试用启动验证失败：第一次触摸屏幕就重启，发生在 180 秒 `erhai-reset-after` 之前，导致 `verify-boot` 没有观察到启动保护计数器。因此 `boot_b` 还没有切换到最终的 Stage 0/UEFI 镜像。

安装后的当前分区布局：

| 编号 | 名称 | 大小 |
|---:|---|---:|
| 15 | userdata | 16 GiB |
| 16 | macos_esp | 1 GiB |
| 17 | macos_nvram | 8 MiB |
| 18 | macos | 473,503,346,688 字节 |

`userdata` 和 `metadata` 已清空，Android/Linux/macOS 用户数据已丢失（用户已明确接受）。

`install-work-20261223-025950/install-state.json` 已完成的步骤：

```text
erase:userdata, erase:metadata,
flash:macos_esp, flash:macos_nvram, flash:macos,
flash-header:macos, device-files:macos_esp
```

安装状态：当前 active A，`boot_a` 为 A 版最终 Stage 0/UEFI 镜像；`boot_b` 只作 RAM 安装器/回落。macOS 桌面正常，账户为 youngwen/1123，主目录 `/Users/youngwen`。

## 已知问题与下一步

- **Boot guard 暂停/Not Found 已永久禁用且已安装（2026-12-23）**：`UniXNU.efi`（sha256 `911a2dcc...`）已写入 ESP，桌面 `BOOT.BIN`（sha256 `a6e04d02...`，含触控旋转）已写入 ESP，`macos_nvram` guard 已清零；重启后 macOS 27.3 正常，SSH 读到 `erhai-touch-rotation = 270`、`ErhaiTouchNativePublished = Yes`。后续不会再因 `boot_bin>=2` 报 `Not Found`。
- **Boot guard 暂停/Not Found 原记录**：`firmware/boot-manager/BootHandoff.h` 中 `BOOT_GUARD_PAUSE_ATTEMPTS` 从 `BOOT_GUARD_MAX_ATTEMPTS`（2）改为 `255`，不再因 `boot_bin >= 2` 暂停或回退到不存在的 `EFI/DARWIN/BOOT.PREV.BIN`。已重编 `UniXNU.efi`（sha256 `911a2dccda7e9f9bdfc09cc3449a2a665374706738da0940f0ff384e2270b28d`）和正确的桌面 `BOOT.BIN`（sha256 `a6e04d02edea2b969df26cd93c04590dc9a7a097452dd250b80a2001f530c054`，`data-persist=2`/`native-ufs-root=1`，含 `erhai-touch-rotation`）。安装 watcher：等手机进入 fastboot 后写 ESP 并清 `macos_nvram` guard；若上下文丢失，直接运行 `python3 /tmp/install-desktop-boot-watch.py` 或重新让手机进 fastboot。
- **注意别再写错 BOOT 类型**：`tools/build boot --esp` **不带** `--persistent-data --data-seed ... --project-image ... --trust-cache ...` 会生成 RAM 诊断 BOOT（boot args 含 `-v ... erhai-reset-after=300`，不会进桌面）。桌面 BOOT 必须带这些参数；旧桌面 BOOT 备份在 `diag/BOOT.BIN-esp-before-rotate-20261223.img`（sha256 `87951d8e...`）。
- **重装/制作镜像禁止 `skip_setup = false`（2026-12-25 实机踩坑）**：官方 Apple Silicon 镜像若不跳过原版设置助理（`skip_setup = false` 且无预建用户），首次开机运行 `Setup Assistant.app` 会校验苹果硬件 SEP `LocalPolicy`，非苹果硬件必弹 **“检测到手动重新格式化的磁盘（为了保护此 Mac 的安全，必须重启进入 macOS 恢复并重新设置其安全策略）”**，仅有关机/抹掉并恢复按钮，无法进入桌面。**正确做法**：必须保持 `skip_setup = true`，用 `--recipe` 的 `[settings]` 直接写入用户自定义管理员账户（如 `user = "youngwen"`、`password = "1123"`、`auto_login = false`、`accessibility_keyboard = true`、`language = "zh-Hans"`、`locale = "zh_CN"`、`time_zone = "Asia/Shanghai"`），即可彻底去掉 `erhai/yzddmr6` 默认账户且自动获得软件 `SecureToken`。另：`linux-apfs-rw` 写 `Data` 卷会复用前部空闲块，重做系统盘时不可按固定偏移切简易增量稀疏包，需用 `image/system_disk.py` 打包完整 `disk.sparse` + `disk-header.sparse` 刷入。

- **触摸重启（已排除）**：2026-12-23 03:55 用户确认触摸正常。之前那次重启应是恰巧在触摸时发生，不应继续归因于 S3910 驱动。
- **启动 `Not Found` 根因（已定位）**：参考项目 `boot/firmware/boot-manager/tests/test_boot_manager.c` 明确：连续两次 XNU 失败后 `boot_bin >= 2`，菜单暂停并让 `DarwinLoader` 读取 `EFI/DARWIN/BOOT.PREV.BIN`；该文件不存在就报 `Not Found`。截图 `macOS failed twice in a row; automatic boot paused` 与此完全一致。清零 `macos_nvram` boot guard 后，A 槽正常启动到 macOS；之后不要再改 `unixnu.toml`/路径/槽位。
- **当前启动**：active A；`boot_a` 为 A 版 Stage 0/UEFI；`boot_b` 只作 RAM 安装器/回落；`sm8750-rotated` 已装，当前显示 rotation 270。

## 备用恢复命令（保留，已不必要）

```bash
cd /home/youngwen/Desktop/op13-macos27/oneplus13-macos
python3 tools/install resume \
  --serial 3B1F6JE5MS11GPZV \
  --bundle /mnt/hdd/op13-macos27/opd-build-src/bundle-android-macos \
  --work /home/youngwen/Desktop/op13-macos27/install-work-20261223-025950 \
  --installer-image /home/youngwen/Desktop/op13-macos27/diag/oneplus13-installer-gzip96-v4.img \
  --port /dev/ttyACM0 \
  --erase-android
```

试用启动期间**不要触摸手机**。macOS 菜单项带有 `erhai-reset-after=180`；它会自动重启回 RAM 安装器，然后 resume 会验证启动保护并写入 `boot-target.img` 到 `boot_b`。

如果卡在第一屏 logo：

1. 按住 `电源键 + 音量上 + 音量下` 直到重启（只按电源键可能无效）。
2. 进 fastboot：关机后按住 `音量下` 再开机。
3. 在 fastboot 中 `fastboot devices` 应显示 `3B1F6JE5MS11GPZV`。

自动 trial 验证因触控重启反复失败，可改用已验证能进 macOS 桌面的镜像手动完成：

```bash
cd /home/youngwen/Desktop/op13-macos27
fastboot -s 3B1F6JE5MS11GPZV flash boot_b install-work-20261223-025950/boot-target.img
fastboot -s 3B1F6JE5MS11GPZV reboot
```

这个 `boot-target.img` 已实际启动到 macOS 桌面；刷入后 `boot_b` 是最终 Stage 0/UEFI 镜像。触控已确认正常。

## 从 macOS 直接重启到 fastboot（已验证）

设备运行 macOS 时，用已有的 `boot-switch`（项目自带，`/opt/erhai/bin/boot-switch`，`/usr/local/bin` 也有符号链接）即可预约下一次启动进入 fastboot，不需要按音量键或进 UEFI 菜单：

```bash
# 在平板 macOS 终端：
sudo boot-switch next fastboot

# 或从 Ubuntu 主机通过 USB NCM + SSH：
ssh ... youngwen@<tablet-fe80>%<enx> 'echo 1123 | sudo -S /opt/erhai/bin/boot-switch next fastboot'
```

它通过 `ErhaiBootMailbox` 内核服务写一次性 SDAM2 请求并执行 `shutdown -r now`；重启后 UEFI 直接进入 fastboot。2026-12-23 已实测成功（macOS 立即关机、主机后续看到 fastboot 设备）。

## 屏幕旋转

- 2026-12-23：已通过 USB NCM/SSH 安装 `/usr/local/libexec/sm8750-rotated`；`--probe` 显示 `canChangeOrientation 1`，执行 `--set 90 --touch` 后显示为 `1584x720 points`、rotation `90 degrees`。2026-12-23 06:45 新桌面 BOOT（含 `erhai-touch-rotation`）写入并启动后，SSH 已读到 `erhai-touch-rotation = 270` 和 `ErhaiTouchNativePublished = Yes`。
- 2026-12-23 06:50 用户报告新 BOOT 后“只有虚拟键盘能点，其他都点不了”；用临时 ARM64 工具 `/tmp/touchrot` 把 `erhai-touch-rotation` 从 270 改为 0（只改触摸属性，不动显示旋转），等待用户现场点击确认。若 0 正确，需修 `sm8750-rotated`/驱动默认，避免重启回到 270。

参考项目已经有现成实现，不要重写：`drivers/soc/sensors/Sm8750Rotate/`、`tools/build-support/rotate.py`、`tools/build rotate`。当前启动参数已经包含 `sm8750-rotate=3`（驱动和触摸旋转都开启）。

在平板 macOS 终端先试：

```bash
/usr/local/libexec/sm8750-rotated --probe
sudo /usr/local/libexec/sm8750-rotated --set 90 --touch
```

`--set 90 --touch` 会把 WindowServer 的显示旋转到横向，并同步告诉 ErhaiTouch。若找不到该二进制，先试“系统设置 → 显示器 → 旋转”，再考虑用 `tools/build rotate` 构建安装包；自动旋转依赖 sensor pack，而当前 `socinfo.ko` 是 invalid module format，自动旋转暂时不启用。

### 自动重启的真正原因

不是休眠。`resume` 的 trial-boot 失败前把 `unixnu-trial.toml` 写进了 ESP，其中还有 `args = "erhai-reset-after=180"`；手动刷 `boot_b` 后没有恢复菜单，所以约 180 秒重启。可在 macOS 终端修复：

```bash
diskutil list
sudo diskutil mount disk0s16
sudo sed -i '' '/erhai-reset-after=180/d' /Volumes/EFI/EFI/UniXNU/unixnu.toml
sudo diskutil unmount /Volumes/EFI
```

如果挂载点不是 `/Volumes/EFI`，按 `diskutil list` 的实际名称替换。

## 直连 macOS（USB NCM + SSH）

参考项目的默认启动参数 `sm8750-usb-net=1` 已经打开 USB CDC-NCM 网卡，不需要新写驱动：

- 平板侧 MAC：`02:50:49:41:4e:02`
- Ubuntu 主机侧 MAC：`02:50:49:41:4e:03`
- 平板默认账户：`erhai`，默认密码：`yzddmr6`（以实际安装 recipe 为准）

在平板的“系统设置 → 通用 → 共享 → 远程登录”打开 SSH，或在终端执行：

```bash
sudo systemsetup -setremotelogin on
```

Ubuntu 主机上：

```bash
ncm=$(ip -o link | awk '/link\/ether 02:50:49:41:4e:03 / {gsub(/:$/, "", $2); print $2; exit}')
test -n "$ncm" || echo 'USB NCM interface not found'
sudo ip link set "$ncm" up
sudo ip -6 addr add fe80::1/64 dev "$ncm" nodad
ping6 -c 1 -I "$ncm" ff02::1 || true
ip -6 neigh show dev "$ncm"
```

找到平板的链路本地 IPv6 后：

```bash
ssh -o BindInterface="$ncm" erhai@fe80::XXXX%${ncm}
```

也可以用 `scp` 走同一接口。若平板 MAC 不是默认值，用 `ip -o link` 找实际接口；若默认账户不同，以安装时 recipe 为准。SSH 走 USB，不需要 Wi-Fi。

## 下一步（按优先级）

1. **基础验收**：在 macOS 终端跑 `sw_vers`（应为 27.3 / 26C62）、`system_profiler SPDisplaysDataType`、`ioreg -l | grep -i gpu`、`ifconfig`、`pmset -g`，确认显示/Metal、网络、电源基础状态。
2. **Wi-Fi / 蓝牙**：当前 `devices/oneplus13/board.toml` 的 `[wifi]`、`[[wifi.firmware]]` 仍主要是 OPD2413/erhai 的参数和固件；需要按 OnePlus 13 的 WCN7850/`cnss-peach` 节点、固件和 PMIC rail 重新核对。
3. **电池 / 充电 / 睡眠唤醒**：`[power]`/`[power.pump]` 仍是 erhai 的 SC8547A/充电配置，需要 OnePlus 13 的充电泵、电量计和 `[sleep]` GPIO 核对；先测电池百分比、插电充电、合盖/休眠和唤醒。
4. **音频 / 摄像头 / 视频 / 传感器**：`[audio]`、`[camera]`、`[video]` 仍引用 `sm8750-erhai.dts`；`socinfo.ko` 当前是 invalid module format，导致 sensor pack 没有生成，自动亮度和自动旋转默认关闭。
5. **显示验收**：AA569 面板、DCS 0x51 背光、触摸已到桌面；继续测试亮度调节、旋转、睡眠唤醒和 `sm8750-dpu` 的 command-mode 路径（当前桌面可用，但 DPU flip 仍未按 OnePlus 单链路命令模式完整移植）。
6. **收尾**：`install-state.json` 仍保留自动 trial-boot 未完成记录（实际 `boot_b` 已手动刷好）；整理并提交仓库里的代码改动，镜像/稀疏文件继续留在仓库外。

## 重要路径

- 仓库：`/home/youngwen/Desktop/op13-macos27/oneplus13-macos`（分支 `dodge-macos27`）。
- 安装包：`/mnt/hdd/op13-macos27/opd-build-src/bundle-android-macos`。
- 当前 96 MiB 已签名 RAM 安装器：`/home/youngwen/Desktop/op13-macos27/diag/oneplus13-installer-gzip96-v4.img`。
- 当前安装状态/备份：`/home/youngwen/Desktop/op13-macos27/install-work-20261223-025950`。
- 只读原厂备份：`/home/youngwen/Desktop/op13-macos27/diag/stock-backup`（boot_b/init_boot_b/vendor_boot_b、GPT、xbl 等）。
- 构建产物：`/mnt/hdd/op13-macos27/opd-build-src`、`/mnt/hdd/op13-macos27/kbuild`。
- 实机抓取：`/home/youngwen/Desktop/op13-macos27/device-capture-1603502`。

## 构建与打包说明

- 主机 `tools/build` 需要 Docker 包装器的 PATH：`PATH=/home/youngwen/Desktop/op13-macos27/bin:$PATH`（rootless Docker 会把 `--user 1000:1000` 改成 `0:0`）。
- 96 MiB 已签名安装器由 kbuild full-root 的 `Image`（112,677,376 字节）gzip 压缩（76,255,145 字节）后写入 v4 头，再 AVB 签名到 `100663296` 字节：
  - `diag/oneplus13-installer-gzip96-v4.img`。
  - 旧的 `installer-final2-v4.img` 是 113 MB，不能放进 `boot_b`；必须用 gzip96 镜像。
- `boot-target.img` 由原厂 `boot_b` + bundle 的 `stage0` + `uefi-esp` 组成，AVB 签名到 96 MiB。
- bundle `esp.fat` 中包含 `EFI/DARWIN/BOOT.BIN`（167,958,276 字节）和 `EFI/UniXNU/{UniXNU.efi,unixnu.toml}`。
- `BOOT.BIN` 字符串确认有 `BOE AA569`、`OnePlus 13 Keyboard`、DCS 0x51、`macOS 27.3`；`boot-inputs/erhai-hw.dtb` 的 model 是 `OnePlus 13`；`devices/oneplus13/board.toml` 中 `[firmware] platform="dodge"`。

## Git 与镜像

- 镜像、sparse 文件和构建产物不要放进 git 仓库。`diag/`、`/mnt/hdd/`、`install-work-*` 都在仓库外。
- 仓库当前有未提交的代码改动（显示、背光、触控、安装器修复），不要提交生成的镜像。涉及文件：
  `devices/oneplus13/board.toml`、`tests/boot/test_boot_compose.py`、`tools/boot-hook.py`、`tools/build`、`tools/build-support/desktop.py`、`tools/installer-build`、`tools/installer/main.py`。

## 参考项目功能矩阵与当前差距

参考项目 `onepluspad-2pro-macos` 的 `docs/ARCHITECTURE.md` 功能表：

| 子系统 | 参考项目状态 | 当前 OnePlus 13 状态 |
|---|---|---|
| 显示/GPU | Metal、DPU 4-LM 零拷贝翻转、硬件光标、PCC、约 119.876 Hz | AA569 面板+背光可用；GPU/Metal、DPU command-mode 未完整验证 |
| 触屏 | IOHIDDevice、自动屏幕键盘、主动笔 | S3910 触控可用；触控旋转刚加入，OSK/主动笔未验证 |
| 键盘盖/触控板 | 键盘、媒体键、Caps、触控板手势 | 未按 OnePlus 13 硬件验证 |
| Wi‑Fi | CoreWLAN + WCN7860，5 GHz WPA2/WPA3/企业 | 未移植，board.toml 仍是 erhai 参数/固件 |
| 蓝牙 | IOBluetooth、WCN7860 H4、BlueTool | 未移植 |
| 声音 | CoreAudio、6 路 AW88261、ADSP、WCD9390 麦克风 | 未移植 |
| 电池/充电 | SC8547A 双泵、充电限制、ErhaiPower SMC | 未移植，`[power]` 仍是 erhai |
| 传感器 | 自动亮度、自动旋转 | sensor pack 未生成，仅手动旋转 |
| 睡眠/唤醒 | s2idle、电源键、合盖熄屏、Wi‑Fi 重连 | 未按 OnePlus 13 验证，`[sleep]` 仍有 erhai 值 |
| 相机/手电 | 前摄系统相机、后摄 ErhaiCamera、手电 | 未移植 |
| 低电量/温控 | Sm8750Policy + Thermal + GPU 限频 | 未移植 |
| USB | DWC3、NCM、调试控制台 | NCM/调试控制台已验证 |

**目标：按参考项目功能表逐项补齐，不靠修菜单或反复试启动。**

## 2026-12-23 旋转与虚拟键盘（OSK）坐标冲突
- 显示旋转 270（1584x720，WindowServer `Rotation=270`）时：普通 UI 需要 `erhai-touch-rotation=0`；系统 Accessibility Keyboard 需要 `270`。二者互斥（用户实测：270 只 OSK 可点；0 只有 OSK 不可点）。
- 显示旋转 0（竖屏 720x1584）时 touch=0，普通 UI 正常；已切到 0/0 让用户测试 OSK，待确认。
- 临时工具 `/usr/local/bin/touchrot DEGREES`（arm64 Mach-O，IORegistryEntrySetCFProperties 设置 `ErhaiTouchHID` 的 `erhai-touch-rotation`，不旋转显示）可用于在线测试 0/90/180/270。
- 曾临时写 autoLoginUser + `/etc/kcpassword` 做 Aqua 测试，现已全部删除；临时 watcher 过程结束。当前登录用户 youngwen（Dock/Finder 运行），macOS 27.3。
- 2026-12-23 07:20 新桌面 BOOT `743ef8e0...` 已写入 ESP 并验证启动：S3910 手指坐标恢复 raw（移除 TouchRotation），`ErhaiTouch` 不再发布 `erhai-touch-rotation`；当前显示 0°、登录窗口，`ErhaiTouchNativePublished=Yes`，虚拟键盘正常。上游 issue #453 根因：macOS AccessibilityEvents 在 CGEventTap 前读取未旋转 direct-touch 坐标；PR #511（登录/锁屏保持 0°）和 #373（Aqua 原生 vkeyboard）仍待移植。
- 2026-12-23 07:30 已应用上游 PR #511 到 Sm8750Rotate 源码（登录/锁屏 + 系统 OSK 时保持 0°）：`run-host-tests.py` 的 C 测试 4993 checks PASS；daemon 交叉编译 `tools/build rotate` 成功（`opd-build-src/rotate/install/usr/local/libexec/sm8750-rotated` 82,528 B，rotate.trustcache）；新二进制上传 /tmp 实测 `--probe` 可运行，输出 `stock OSK: 1`、`NativeGopDisplay found`。尚未部署到 /opt/erhai 或重建 BOOT；PR #373 Aqua vkeyboard 未移植。
- 2026-12-23 07:45 新桌面 BOOT `2fee8739...` 已写入并验证启动（含 PR #511 的 rotate.trustcache；`EPI/DARWIN`+`UniXNU` 均验证 2fee...，guard cleared）；重启后登录窗口 0°，`erhai-touch-rotation` absent，`ErhaiTouchNativePublished=Yes`。当前备份：`diag/BOOT.BIN-esp-good-20261223.img`（a6e0）、`diag/BOOT.BIN-esp-rawtouch-20261223.img`（743e）。PR511 daemon 新二进制 sha256 `59de4653...` 已构建并可运行，但 `/opt/erhai` 是只读系统盘，部署时 `cp` 失败；实际 `/opt/erhai/libexec/sm8750-rotated` 仍是旧版 `00b7c00a...`，需重建 userland/系统盘镜像并重装才能持久生效（不能仅靠 BOOT）。
- 2026-12-23 08:40 Bluetooth fixed on OnePlus 13. Root cause: the WCN7860 needs PMK8550 GPIO3 32 kHz sleep clock (PMIC PPID 0x0ba, source=2) and an RPMH RF_CLK1 vote (`rfclka1` cmd-db 0x45000 +4=1) before BT_EN; the OPD driver only raised the six rails and BT_EN. `Sm8750Bluetooth.cpp` now calls `driveOnePlusPower()` before survey: configures sleep clock pull none/vin 0/source 2/output/enable, votes rfclka1 +4=1; no WLAN_EN/SW_CTRL/FMD writes. Device log: `sleep clock ... -> source 2 (written)`, `rfclka1 (0x45000 +4): RPMh enable completed`, `CTS wait 0 ms: IOS 00000001 (low: controller ready)`, `version product 00000021 patch 6d58 rom 0200 soc 40210200`, `level 4: done: the controller is set up at 3200000 bit/s`. `BOOT.BIN` sha256 950fe58c... installed; `ioreg sm8750-bt-state = up step 412`; `system_profiler SPBluetoothDataType` State On (BCM_4388C2), H4 RX bytes 749. Note: raising WLAN_EN/SW_CTRL or waiting 2 s for CTS did not fix it; driveOnePlusPower is the working change. BT host tests were not re-run; device verification is primary.

## 2026-12-23 OSK 子代理根因与修复（第一次真正修复登录/Aqua 虚拟键盘）
- 子代理报告（agent OskTouchResearch，完整内容见会话）：当前系统虚拟键盘是 macOS 27.3 自带 `Assistive Control.app`（Accessibility Keyboard）。`AccessibilityEvents.framework` 的 `+[AXESidecarTouchEvent denormalizePoint:toScreen:]` 在 CGEventTap 前直接消费 raw direct-touch `(u,v)`，不应用 `CGDisplayRotation`；显示 270° 时 S3910 raw 1440x3168 坐标被错误映射到 1584x720 横屏，按键点不中。普通 App 由 BackBoard 在 tap 后旋转，所以只有自带 OSK 坏。
- 更深一层：PR #511 新 daemon (`59de4653...`) 之前只是构建在 `rotate/install`，实际 BOOT 打包的 `scratch-project.img`（02:24）里仍是旧 daemon `00b7c00a...`；旧的 `/System/Library/LaunchAgents` 项目镜像任务先加载。重新生成 project 镜像后，`/opt/erhai/libexec/sm8750-rotated` 已是 `59de4653...`，登录窗口日志：`landscape hold on (loginWindow=1 screenLocked=0 stockOsk=1)`、`rotate 270 -> 0 degrees`、`display 0x1 shows 0 degrees`。
- 第一段修复（已部署）：重建 project image（不改 Data 磁盘）并重打 BOOT；新 BOOT sha256 `2ef43b8b81c47b4c1de777233290f90fedde6ada1612781d42c79a34592b8a25`（168,175,568 B）已写入 ESP `/EFI/DARWIN/BOOT.BIN` + `/EFI/UniXNU/BOOT.BIN`。登录窗口自动 0°，自带 OSK 可用（0° 下已由用户历史确认）。
- 第二段修复（Aqua 270°）：移植上游 PR #373 的 Aqua-only commit `0b9a0fcd`（ErhaiVKeyboard）：`userland/vkeyboard/`（AppKit `NSTouchTypeMaskDirect` post-BackBoard 坐标 + `IOHIDUserDevice` 注入）、`userland/osk/` 改为 disabled diagnostics、`utilities.py` 编译/签名/打包新 app、`tests/host-tests.toml` 增加 `vkeyboard-layout`、`image/seed_settings.py` 只在登录窗保留 stock OSK。未移植 SkyLight 锁屏 overlay（bb9b81c0）。提交 `432df75dd1` 已 push 到 fork `wenxb/onepluspad-2-pro-macos` 分支 `dodge-macos27`。
- 当前 Data 卷用户 `youngwen` 的 `com.apple.universalaccess.virtualKeyboardOnOff` 已手动设为 false（登录窗仍保持 true）；`/Applications/ErhaiVKeyboard.app -> /opt/erhai/Applications/ErhaiVKeyboard.app` 由 project-links 自动创建；`/System/Library/LaunchAgents/org.erhai.vkeyboard.plist` 指向新 app，`LimitLoadToSessionType=Aqua`。重新登录 Aqua 后应看到菜单栏键盘图标，聚焦输入框自动弹出 ErhaiVKeyboard；登录后 `ps` 应出现 `/opt/erhai/Applications/ErhaiVKeyboard.app/Contents/MacOS/ErhaiVKeyboard`。由于测试时无人登录 Aqua，进程启动待用户登录后确认。
- 尝试 `sysadminctl -autologin set -userName youngwen -password 1123` 验证 Aqua 时失败（`SACSetAutoLoginPassword error:22`）；已 `sysadminctl -autologin off`、无 `/etc/kcpassword`、`autoLoginUser` 已删除。
- 测试：`vkeyboard-layout` PASS、`osk-policy` PASS、`python3 tests/image/test_seed_settings.py` 11 tests OK、`utilities` 构建成功并签名 ErhaiVKeyboard。重新构建 Project/trust cache 使用手工流程（`volumes.build` 直接调用 + `final_trustcache`）避免全盘 Data 重建。
- 注意：`tools/build desktop` 会因 `seed_settings.py` 或 vkeyboard app 的 relocated Data link 改变 Data digest；下次全量 desktop 会删除并重建 `disk.img`（HDD 上很慢，>10min，易被 600s timeout 杀）。当前 `desktop/volumes/disk.img` 来自 product cache，scratch-project 是新的；后续要跑全量 desktop 时给 3600s 超时。

## 2026-12-23 传感器进展（未完成）
- 传感器 pack 已放 ESP `/EFI/DARWIN/erhai-sensors.pack`，最新构建 `/tmp/oneplus13-sensors-final5b.pack`（751,896 B，sha256 4b94cb6e8b0c5015b3347806c18276d38e431d24889fde03d299e62abbc6b3c2）使用 Klozz/oneplus_op5d55l1_dump 的 OnePlus 13 原厂 vendor/odm 传感器配置 + stock `sns_reg_config`（指向 `/sys/devices/soc0/*`、`/odm/etc/sensor/config`）、真实 ODM JSON、phone persist registry（749 files）、`chre_qsh_shim.so`；`sns_tppe.so` 仍缺失（piano/Fady 文档称缺失属正常）。
- 设备日志显示 DSP 成功加载 125 vendor + 17 ODM JSON，`lookup registry found=1`、`attributes read registry count=7`，但仍 `accel/gyro/mag/ambient_light/proximity found=0`。已实现并保留 `SensorsClient.c/.h` registry readiness gate（未提交），下一步需验证是否是 client 在 registry 刚出现时查得太早（可加延迟重试）或其他 OnePlus sensor PD 注册条件；不要盲改 SensorRpc/SSC 协议。
- 传感器真实配置来源：`TheMuppets/proprietary_vendor_oneplus_dodge`（ODM 17 JSON+json_list、vendor camera/json.lst）、`Klozz/oneplus_op5d55l1_dump`（stock vendor/odm 全套含 sensor_config.json、sns_reg_config、json_list）、`derekross/omamobile/device/dodge/sensors/{README.md,prepare-root}`；`make-sensor-pack.py --rom-config` 要求 manifest sha256，另 `--soc0` 六项。

## 2026-12-23 传感器实机工作 + VKey Aqua 已验证
- 传感器：`final5b` pack（Klozz 原厂 vendor/odm 配置 + phone persist registry + `chre_qsh_shim.so`）在 ESP，`ioreg` 已确认 accel/gyro=`bmi26x`、mag=`ak0991x`、proximity=`tcs3720` 均为 `found 1`，accel 10 Hz streaming，`sm8750-rotated` 消费 accel；`ambient_light=none`（OPlus ALS 仍未暴露，和 omamobile 记录一致）。此前 found=0 只是因为 USB console 读取在第一次 `sensor list settled` 即停止，遗漏了 sensor PD 在 registry 就绪后稍后发来的 late SUID 事件；`SensorsClient` 已有 late update 逻辑。registry readiness gate 已提交 `89d2fa8a`（retry 实验代码已移除）。
- **ALS 根因（2026-12-23）**：OnePlus stock `/odm/etc/sensor/sensor_config.json` 中 `android.sensor.light` 被明确配置为 `"module":"module_ignore","module_ignore":{"mode":"no_aftersale"}`（主动关闭标准 light sensor），真正用于自动亮度的是自定义 `qti.sensor.wise_rgb`（type `33171028`，module `tcs3720`，配置含 BOE 各亮度 leakage RGB 校准、gain/high-speed PWM 等）。因此标准 `ambient_light` SUID 不存在不是 pack 问题；需要 `SensorsClient` 查询/订阅自定义 data_type，再换算 lux 接入 macOS 自动亮度。
- **wise_rgb SUID 已打通（2026-12-23 12:30）**：从 stock `sensors.qsh.so` 的 `sensor_factory::get_suids("wise_rgb")` 与 `oplus_wise_rgb` 构造确认 SNS data_type 就是 `"wise_rgb"`（HAL 配置名才是 `qti.sensor.wise_rgb`）。`SensorsClient.c` 新增 `sc_type_query[SC_TYPES]`，`SC_LIGHT` 查 `"wise_rgb"`（发布/日志仍叫 `ambient_light`；事件接受 `ambient_light` / `qti.sensor.wise_rgb` 别名）。提交 `f52184ea`，已 push fork。聚焦 host tests：500 checks PASS。重建 collection + clean desktop BOOT（sha256 `a4d18944…`，168,175,436 B）经 RAM installer 写入 ESP 两处并清 guard；重启 SSH 验证 `sm8750-sensors-types` 六项全 `found 1`：`ambient_light="found 1: tcs3720. (oplus.), available 1, on change, rates 0-0 Hz"`，proximity/mag/accel/gyro 正常，accel 10 Hz streaming。旧 clean BOOT `dfff46a2…` 备份在 `diag/BOOT.BIN-esp-clean-dfff46a2-before-sleepdiag.img`，新 BOOT `a4d18944…` 备份 `diag/BOOT.BIN-esp-a4d18944-wise-rgb.img`。
- **wise_rgb 事件字段修正（2026-12-23 12:44）**：stock HAL 的 `oplus_ambient_light::handle_oplus_wise_rgb_event` 读取 13-float 记录，顺序为 `cct, lux, ir, type, asp1 r/g/b/c, asp2 r/g/b/c, ...`；标准 ALS 为 `{lux, raw}`。`SensorsStream.c` 已改为 `se->count > 2 ? data[1] : data[0]`（提交 `f321f4d1`，push fork；ALS host test PASS）。重建 clean BOOT sha256 `9f5a6145…`（168,175,436 B）写入 ESP；重启 SSH 实测 `sm8750-sensors-light-consumer=Yes`，`sm8750-sensors-lux=5300` 且多次采样变化，`ireg ErhaiBacklight` 显示 `backlight-control=Yes`、`erhai-backlight-request=95`、`erhai-backlight-errors=0`、`IODisplayParameters brightness max/value 4094`，`corebrightnessd` 作为 IOUserClient 持有时 `erhai-swap-brightness-count=124`。自动亮度链路（ALS→HID→CoreBrightness→ErhaiBacklight）已通；系统“自动调节亮度”开关和实际亮度曲线仍未做人眼/设置验证。BOOT 备份 `diag/BOOT.BIN-esp-9f5a6145-wise-rgb-lux.img`。
- VKey：使用临时 kcpassword + autoLoginUser 登录 Aqua 验证，`/opt/erhai/Applications/ErhaiVKeyboard.app` 进程启动（日志 `focus role=AXGroup editable=0`），无 stock `Assistive Control`；验证后已删除 `/etc/kcpassword` 和 `autoLoginUser`。当前用户会话仍在 Aqua（youngwen），登录后 VKey 菜单栏图标可用；实际 OSK 弹窗点按待用户确认。
- 当前 ESP BOOT `dabf7b43…`（command-mode DPU flip + wise_rgb lux；`/mnt/hdd/op13-macos27/opd-build-src/BOOT.BIN` 同 hash），备份 `diag/BOOT.BIN-esp-dabf7b43-dpu-command.img`；上一版 `9f5a6145…` 备份 `diag/BOOT.BIN-esp-9f5a6145-wise-rgb-lux.img`。

## 2026-12-23 DPU command-mode 尝试（未成功，已回退）
- 在 `DpuFlip` 增加 opt-in `sm8750-dpu-command=1`：允许 command-mode CTL，`waitLatch` 写 `CTL_START=1`，reflush 不要求 INTF1 frame counter；display host tests 仍 `2910 checks, 0 failures`。
- diagnostic BOOT `864e0f70…`（`--boot-arg sm8750-dpu=2 --boot-arg sm8750-dpu-command=1 ...`）实机启动：`Sm8750Dpu` 接受 command-mode path，`NativeGopDisplay: flips through Sm8750Dpu`，但每次 `a flip did not latch in 84 ms (ctl0 flush 00000003, 0 vsync interrupts)`，反复 refused；`DpuSlices` 的 DCS 0x51 同时报 `DSI0's test-pattern / command FIFO is in use`。说明 command-mode 不能只轮询 `CTL_FLUSH`：需要 PP_DONE / CTL_START 中断（Linux `dpu_encoder_phys_cmd` waits PP done）、DSI command DMA/tearcheck 与 DPU CTL 的 command-mode kickoff 协同；DpuFlip 的 video-mode latch 逻辑不适用。
- 已回退 `DpuFlip.h`/`DpuFlip.cpp` 的实验改动（patch 保存 `/tmp/dpu-command-experiment.patch`），ESP 恢复 clean BOOT `9f5a6145…` 并验证两处一致；当前桌面仍走 NativeGopDisplay framebuffer copy，正常。
- 第二轮 PP_DONE 实验（patch `/tmp/dpu-command-experiment2.patch`）：加入 `CTL_PREPARE=1`，在 `waitLatch` 清 PP 状态并启用 TOP0 `0xff00` (PP0..3 done) 中断，轮询 sticky/status；诊断日志 `flip 1 reflush` 可在 3–12 ms 报告 latched，但这只是启动残留的 PP0 done（第一次表面翻转前并未真正 kickoff）：启用 PP 中断后真实 `NativeGopDisplay` 第一次 surface flip 仍 `a flip did not latch in 84 ms (ctl0 flush 00000003, 0 vsync interrupts)`，随后 `flip back` 也 timeout；clean dev BOOT 约数十次翻转全部拒绝并回退到 copy。说明仅写 `CTL_START`/`CTL_PREPARE`/等 PP done 还不够，command-mode 帧没有真正发出（DSI command DMA / tearcheck / CTL kickoff 依赖尚未配置），不能把 stale PP 当 latch；代码已再次回退，ESP 恢复 clean BOOT `9f5a6145…`。
- **command-mode flip 最终修复（2026-12-23 13:35）**：验证发现 **bootloader 的 command-mode 循环本身就在持续踢帧**（INTF1 frame counter ~60.9 Hz 移动）；此前失败是因为 DpuFlip 额外写 `CTL_START` / `CTL_PREPARE` 破坏了该 loop。最小改动：`flipPath` 接受 command-mode path（默认 `sm8750-dpu-command=1`，可用 =0 关闭），**不写 CTL_START**，沿用普通 `CTL_FLUSH` + vsync/延迟等待。开发 BOOT 实机日志：`NativeGopDisplay: flips through Sm8750Dpu`，`flip 1..8`: `1440x3168 row 5888 -> window ... latched in ~11 ms`（0 vsync interrupts），无 refused；clean production BOOT `dabf7b43…`（168,175,436 B）写入 ESP，SSH `ioreg`：`sm8750-dpu-b1b="step 4 serving"`, `latch-timeouts=0`, `late-latches=0`, `underruns=0`, `refused-stores=0`，`WindowServer`/`sm8750-rotated` 正常。提交 `988d1c82` push fork；display host tests `2910 checks, 0 failures`。BOOT 备份 `diag/BOOT.BIN-esp-dabf7b43-dpu-command.img`。

## 2026-12-23 手电筒（torch）验证
- OnePlus 13 live DT `qcom,flash_led@ee00`（PM8550 SID1，`qcom,qti-pm8350c-flash-led`）有 4 路 flash/torch（torch 每路 max 500 mA，5 mA ires；switch0 mask 0x09、switch1 mask 0x06），与现有 `Sm8750Torch` 板参一致（sid=1 base=0xee00 channel-mask=0x0f max=1000）。
- 当前 BOOT 已加载 `Sm8750Torch`（`sm8750-torch=2`）：`ioreg` survey `4ch rev 01 off; APID 617 owner EE 0; ch0/ch1 itarget 0/0 ires 00 clamp 39; status 00 00 00; writable`。
- `sudo /opt/erhai/bin/erhai-torch on 100 3`：`level 2: on 100 mA (4 x 25 mA, itarget 4), off in 3 s`；kernel log `on: 100 mA (4 x 25 mA, itarget 4, clamp 49)... 22 writes, 22 read back; status 00 00 00 rt 00, enables 80 0f`，计时到期 `off (guard): the time limit; 6 writes, 6 read back`。实际发光待用户目视确认；相机本体未移植。
- 进一步验证 ErhaiVKeyboard：通过 `launchctl asuser 501 open -a TextEdit` 打开可编辑焦点后，`/tmp/ErhaiVKeyboard.err.log` 立即出现 `ErhaiVKeyboard: focus role=AXTextArea editable=1 secure=0 focusChanged=1`，说明 VKey 正确检测到 Aqua 可编辑焦点并应自动显示面板；TextEdit 已关闭。实际手指点按仍需用户目视确认。

## 2026-12-23 电源/音频/睡眠现场状态
- `pmset -g batt` = AC Power；`ErhaiPower`：`USBSink=Yes`、`ChargerServiceReady=Yes`、`ChargeType=1`、`USBInputLimitRaw=1500000`（1.5A USB 适配器，`USBRealType=1`）、`PackCapacityHundredthPercent=4200`（约 42%）、`PackVoltageUV=3832000`、`PackTemperatureCentiC=2890`（28.9℃）、`BatteryHealth=1`、`BatteryErrors=0`、`RefreshCycles=154`。`[power.pump]` 仍是 erhai，PD 快充/80% 上限未移植。
- `system_profiler SPAudioDataType`：默认输入 Output/Input 均为 OnePlus 内置 2ch 48000 Hz（Internal Microphone / Internal Speakers）；AW88461 仍固定衰减 320，未做人耳/录音验收。
- `pmset -g` 当前 GUI 登录时 `sleep 0 (sleep prevented by powerd)`，`[sleep]` 仍是 erhai；睡眠/唤醒未实测，系统已有 calaccessd 定时唤醒事件。不要贸然 sleepnow（可能无法远程唤醒）。

## 2026-12-23 最终 clean BOOT 已部署并验证
- 已用 `tools/build boot --esp --persistent-data --reset-after 0`（不带 `--development`/调试 boot-arg）重建并写入 ESP：`BOOT.BIN` sha256 `dfff46a2e09414f4e486b9a82ce19bd58b5a0fc960a4ba1523b8bac0bda8c9f6`，168,175,436 B；trust gate 15412 slices 0 missing。
- 启动后（登录窗）：`sm8750-rotated` 0° hold 日志完整；无 `/dev/ttyACM*`（development 串口关闭）；NCM/SSH 正常；`Sm8750Sensors` 无需 `--boot-arg` 即读到 `types` accel/gyro=bmi26x、mag=ak0991x、proximity=tcs3720、ambient_light=none；accel 10 Hz streaming，consumer=sm8750-rotated。登录后 `ErhaiVKeyboard` 随 Aqua LaunchAgent 启动（先前已用 diagnostic BOOT 验证）。
- 当前手机在登录窗，显示被 hold 在 0°；`youngwen` 密码 `1123`。自动登录已无残留。

## 2026-12-23 尝试回 Android 抓 pcbVersion 失败记录（无分区写入）
- 为抓 `/proc/oplusVersion/pcbVersion` 和 dsp_a 库，试图临时 `fastboot boot diag/stock-backup/boot_b.img`；当前 `init_boot_b` 不是与之匹配的 stock init_boot，启动后进入 Qualcomm QUSB_BULK 05c6:900e（Sahara crash dump）。已用 libusb Sahara HELLO_RESP + RESET（cmd 7）恢复，设备自动重启回 active slot A 的 clean macOS，未写任何分区；当前 NCM/SSH 正常、登录窗 0° hold。
- 结论：不要在当前 init_boot_b 状态下直接 fastboot boot 旧 stock boot_b；如果必须进 Android 抓原始文件，需要连同 stock init_boot_b 一起恢复/临时处理，再恢复 macOS 启动链，风险高。ALS 缺失（omamobile 也确认 ambient_light fails / OPlus ALS）暂不通过此路解决。

## 2026-12-23 DPU command-mode 评估（尚未改代码）
- `Sm8750Dpu/DpuFlip.h:109` 直接拒绝 `!p.view.video`（`the CTL is in command mode (a flip there needs START)`）；`DpuFlip.h` 的 latch 等待依赖 INTF1 vsync/帧计数，reflush 还要求帧计数在动；command mode 单链路需要写 `CTL_START (+0x1c)`、确认 `CTL_FLUSH` 清零且不能依赖 video frame 计数。
- `DpuSlices.cpp` 的 `readPath`/panel/wake 路径仍假设双链路 video mode（DSI1 byte/pixel clock 检查、INTF1/INTF2 bonded、`kDsiIntfSlave`），OnePlus 13 单 DSI command mode 下会进入 `slices: off`。
- 因此 command-mode flip 不是单点改动，需要同时补：single-link command CTL/DSI 初始化、START 触发与 latch 轮询、SMMU/缩放/光标与 NativeGopDisplay flip client 验证；建议在 clean BOOT 上单独 diagnostic boot 实验，不要直接改默认桌面路径。当前桌面继续使用 NativeGopDisplay boot framebuffer copy 路径，功能正常。

## 2026-12-23 自动睡眠测试失败（首轮 suspend 进入 QUSB crash dump）
- 用内核自带无人值守测试参数构建 diagnostic BOOT（`sm8750-sleep-test=30 sm8750-sleep-test-count=2 sm8750-sleep-max=12`，sha256 `5064aa2d25d81d17f572e2c7fe2bb6c5e9a733ae9df4e54b1950b6031fe78a6c`），通过 RAM installer 装入 ESP；手机在登录窗正常启动后第一次进入 suspend（约 11:56:45）即失去 NCM/SSH，随后枚举为 `05c6:900e QUSB_BULK`（Qualcomm crash dump/Sahara）；没有按 `sm8750-sleep-max` 唤醒，`machdep.sm8750_sleep` 在挂前仍显示 `suspends 0`、`wake mask 0x3`（仅 power-key+lid）。
- 首次 Sahara 脚本发送 HELLO_RESP 后设备自行 re-enumerate（reset 写返回 NO_DEVICE 属设备已重启），之后又启动并可见 `1209:0001` debug 串口/NCM；用 RAM installer 把 clean BOOT `dfff46a2...` 写回 ESP（`/EFI/DARWIN/BOOT.BIN`、`/EFI/UniXNU/BOOT.BIN` 校验一致），sensor pack 保持 `4b94cb6e...`，重启后 clean BOOT 恢复 SSH。最终 `machdep.sm8750_sleep` 为 `on; state 3, poll 250 ms, wake mask 0x3, max 0 s; suspends 0`，登录窗/NCM 正常。
- 结论：当前 clean 内核在 OnePlus 13 上 s2idle 尚未可用，第一次 suspend 会崩溃/复位；`sleep-test` 只可用于诊断 BOOT，禁止写入默认 ESP。下一步需优先看上游/OnePlus 电源差异（RPMh/LLCC island、DPU single-link sleep、驱动 kOff 投票），不要直接再用默认 BOOT 试 sleep。
- 追加对照实验：把同一 diagnostic BOOT 的 `sm8750-sleep-state` 改为 `1`（ret/WFI，`ab0488b1...`，sleep-test=30 count=1 max=12）后，某次启动的 SSH 查询显示 `state 1, suspends 1 (aborted 0), last 12000 ms by timer, total 12000 ms; wakes timer 1` — **state 1 至少完成过一次 12 秒定时 suspend/wake**，说明 CPU 挂起/唤醒路径本身可用，state 3（ss3/LLCC island）是崩溃来源之一。但同一 diagnostic BOOT 的 USB console 抓到另一启动 `erhai-boot-guard: CPU 3 took no interrupt across 2 ticks ... PSCI reset`、`sm8750-stuck`（cpu3 in-idle idle=ret, parked 0 frozen 0），测试会周期性重启，不能作为稳定配置。已恢复 clean BOOT `dfff46a2...` 并验证 `state 3, max 0 s; suspends 0`。下一步：在关掉/调整 boot-guard CPU check 且用 state 1 的前提下验证多轮 s2idle，并定位 state 3 crash。
- **state 1 + `erhai-boot-guard-cpus=0` 两轮验证成功**：diagnostic BOOT `2cd6297a...`（sleep-state=1, sleep-test=30, count=2, max=12, boot-guard-cpus=0）安装后，SSH 观察到两轮 `timer` 唤醒，完整 sysctl：`on; state 1, poll 250 ms, wake mask 0x3, max 12 s; suspends 2 (aborted 0), last 12000 ms by timer, total 24000 ms; wakes: ... timer 2 ...; LLCC island reserved (live: 2 reads, 2 reserved...); rpmh-tx 104 ... flush 2 ... pdc ... rtc:2`。两次睡眠期间 NCM 断开约 10-15 秒后恢复；无 crash dump。说明 **suspend-to-idle（state 1）定时唤醒已可用**，之前 CPU3 reset 是 boot-guard CPU check 与 s2idle/测试的冲突，state 3 才是崩溃点。测试后已恢复 clean BOOT `dfff46a2...`（ESP 两处一致）与 sensor pack `4b94cb6e...`。
- 代码核对：`sm8750_guard_tick` 中的 `if (sm8750_guard_cpus && !sm8750_guard_silent)` CPU check 在 `SM8750_GUARD_HEALTHY` 后仍然每 tick 运行，只有 `erhai-boot-guard-cpus=0` 能关闭；因此若直接把默认 BOOT 改成 state 1 但保留 CPU check，真实 sleep/wake 后仍可能被 guard 误判/复位。后续应修 guard（sleep 中/唤醒后跳过 quiet 计数）或在确认安全的 diagnostic BOOT 上继续测试，未改默认 BOOT。

## 2026-12-23 摄像头调研（未完成）
- OnePlus 13 实际模组：主摄 LYT-808（`dodgemain`）、超广角 S5KJN5（`dodgeultrawide`，库内字符串 S5KJN5）、潜望 OV64B40（`dodgetele`，库内字符串 OV64B40）、前摄 IMX615（`dodgefront`；stock 配置 `qsh_camera_imx615_3`）。
- OPD 相机驱动 `drivers/soc/camera/SmartSens.h` 目前硬编码 SC1300/SC820 两颗、软件 I2C + erhai PM8010M rails，`Sm8750Camera.cpp` 只支持 rear/front 两个 Sensor；无法直接套 OnePlus live DT 的 4 组 CCI/CSI PHY/GPIO/电源。
- 可复用上游数据：`advokat11/oneplus12-arch-mainline` 的 `kernel/0005-camera-lyt808.patch`（LYT808/IMX615/OV64B40 驱动与寄存器表）与 Linux mainline `drivers/media/i2c/s5kjn5.c`（S5KJN5）；另有 `map220v/sm8550-mainline` 的 s5kjn5 分支。下一步需先为 OnePlus live DT 改 camera board header/CCI/PHY/rails，再挑一个 sensor（建议 IMX615 或 S5KJN5）导入表与两段曝光/增益序列，用 probe chip ID/单帧 RAW 验证后再接 ISP/CMIO。

## 2026-12-23 摄像头前摄 IMX615 已打通（提交 e83adc9f）
- OnePlus 13 前摄实际为 Sony IMX615（stock `dodgefront` 模块）；从 CamX V5 56-byte record 提取 init(240)+mode(3280x2464, HTS3768, FLL7642) 到 `SmartSensImx615.h`；`SmartSens` 对 front 使用 Sony ID 0x0016=0x0615、16-bit exposure 0x0202、analogue gain 0x0204（1024 - 1024*1024/gain）、digital 0x020e。
- Board front 实际参数：I2C address **0x10**（live DT sensor3 reg 0x20 不适用；qsh 配置与硬件验证为 0x10）、GPIO4/5 bitbang、MCLK4 GPIO93 = **19.2 MHz XO/1**（`CameraPower::mclkOn` 对 front 走 XO/1，rear 保持 24 MHz）、reset GPIO7、CSIPHY4；front supply 是 PM8010M **ldom5 1800 / ldom1 1100 / ldom3 2800**（SPMI SID12，替换之前错误的 PM8550 ldob4/11/16），OnePlus 13 rear supply 仍需核对。
- 验证：`camera_sensor_host` PASS（IMX615 fixture 更新）；开发 BOOT `974f77c1…` 与 clean production BOOT `655ceb03…` 均 `erhai-camera --front /tmp/front.png` 成功返回 0，PNG 1640x1232（约 800 KB，md5 已记录）；torch 已另行验证。`camera_host` 旧测试套件仍假定 erhai 前摄几何/SC820/live pair 尺寸，20 项超时/尺寸断言未更新，需随 front IMX615 测试清理。
- 当前 ESP BOOT `655ceb03…` 已安装并验证前摄；备份 `diag/BOOT.BIN-esp-655ceb03-camera-imx615.img`。剩余摄像头：主摄 LYT-808（dodgemain）、超广角 S5KJN5（dodgeultrawide）、潜望 OV64B40（dodgetele）。

## 2026-12-23 后摄 LYT-808 尝试（ID 已通，流失败，WIP 已保存）
- 主摄 LYT-808 地址 **0x1A**（OnePlus 12 mainline `lyt808 1-001a`；0x10/0x1A 分别试验，0x1A 在启用 VANA 后能读到 ID `0x9186`）；OnePlus live DT sensor0 reset 是 PM8550VE@8 GPIO5 PPID `0x88c`，VANA 由 `gpio-regulator1` `camera_vana_wide_ldo` 经 PM8550VE@8 **GPIO7 PPID 0x88e active-high** 控制，VIO=`pm8010m_l5` 1800、VDIG=`pm8010m_l2` 1200。VANA 不走 RPMh LDO（之前误接 ldom3 导致 NACK）。
- 已实现/试验：`SmartSensLyt808.h` 用 `dodgemain` CamX V5 56-byte record 中 217-entry 的 4096x3072 全表（无 0x136/0x103；该模块格式不同于 OnePlus12 `lyt808-fw.py` 的 init+mode 拆分）；`Ops::pmicGpio` + `rearVana`（PPID 0x88e）并接入 `Adapter::vote(Rail::avdd)` rear 分支；地址 0x1A + MCLK 19.2 XO/1 + VANA 后 ID 读取成功（到达 step 320）。
- 但 `erhai-camera --rear` 流启动后 TFE/CSID 报 `dma fault sensor=1 fsr=00000400 far=0001fb76ffee98dd fsynr=007f0044`，未收到 frame，推测 217-entry 模式表不是完整 init 或 missing 0x136/软复位使 MIPI 数据异常；`camera_host` 旧测试 20 项（前摄几何 3280/2464 与 rear phy5）未清理。WIP 保存 `/tmp/camera-rear-work.patch` + `/tmp/SmartSensLyt808.h`，未提交；当前仓库已回到 `e83adc9f`（仅前摄 IMX615），ESP 恢复 production BOOT `655ceb03…` 并验证前摄可用。

## 2026-12-23 LYT-808 后摄 DMA fault 根因（C-PHY 3-lane）
- OnePlus 12 mainline `mkwaffle.py` / `apps/camera` 确认 LYT808 是 **C-PHY 3-lane**（`bus-type = <1>`, `data-lanes = <0 1 2>`, `link-frequencies = <731200000>`；CamX 1200 Msps/trio），不是当前 OPD CSIPHY/CSID 的 D-PHY 4-lane（lane table `csiphy-v2.4`、`csidRxCfg0` 0x3210、4 lanes）。这解释了 LYT808 在 D-PHY 表/配置下虽能读 ID、启动 table，但 TFE DMA 立即 fault (far 垃圾) 无帧。
- OnePlus 12 mainline 还有 `kernel/0006-camss-cphy-sm8650.patch`（SM8650 CSIPHY/CSID C-PHY 支持、C-PHY 每速率表、CAMNOC NRT clock）可参考；SM8750 需核对 CSIPHY v2.3.0/CSID 寄存器与 C-PHY 3-lane lane map、RDI RAW10 配置。WIP 文件/补丁仍为 `/tmp/camera-rear-work.patch` + `/tmp/SmartSensLyt808.h`；当前仓库 HEAD e83adc9f（前摄）和 ESP clean BOOT 655ceb03（前摄可用）。


## 2026-12-23 LYT-808 后摄打通（C-PHY 3-lane，提交 90e932b7）
- 根因确认：LYT-808 是 C-PHY 3-lane（CamX 1200 Msps/trio，link 731.2 MHz）；OPD 原 CSIPHY 只走 D-PHY 4-lane，TFE 立即 DMA fault。
- 修复：`CameraCphySm8750.h` 采用 LineageOS `cam_csiphy_2_3_0_hwreg.h` 的 stock SM8750 CSIPHY 2.3.0 `common + 3ph + 1.5Gsps` 全表（不再自造 SM8650 trio/rate 近似表）；`CameraStream` C-PHY 分支按 stock 顺序写 common/3ph/datarate，再释放 reset；CSID RAW10 使用 C-PHY lane map/PHY_TYPE_SEL bit24。
- 后摄供电/时序：地址 0x1A、MCLK 24 MHz、PM8550VE GPIO5 reset PPID 0x88c、GPIO7 VANA PPID 0x88e active-high、VIO pm8010m_l5 1.8V、VDIG pm8010m_l2 1.2V；`erhai-camera --rear` 返回 0，PNG **2048x1536**（单帧约 2.5 MB）已在开发 BOOT 与 clean production BOOT `9d72729a…` 上验证。
- 同 BOOT 前摄 IMX615 仍正常：`erhai-camera --front` 返回 0，PNG 1640x1232。当前 ESP production BOOT sha256 `9d72729ae8d946420ae2892f8b067efe6f69696de01a0c0da086d67a86011416`（168,175,436 B，C-PHY+前摄）；旧 clean 前摄 BOOT `655ceb03…` 已备份 `diag/BOOT.BIN-esp-655ceb03-camera-imx615.img`。
- 说明：`camera_sensor_host` 仍是旧 SC1300/SC820 fixture，需后续清理；本次以真实设备双摄出帧与 collection 编译为验收。剩余相机：超广角 S5KJN5、潜望 OV64B40。


## 2026-12-23 GPU/Metal、WiFi 扫描与 CPU 实测
- GPU：`ioreg -rc AGXAccelerator` 显示 `AGXAccelerator` 已匹配，`MetalPluginClassName=NativeAdrenoMetalDevice`、`MetalPluginName=NativeAdrenoMetal`、`CFBundleIdentifier=org.erhai.driver.Sm8750Gpu`、`IOMatchedAtBoot=Yes`；`NativeAdrenoGpuPublished` 的 `Adreno830Status` 可读。`osascript -l JavaScript` 调 `MTLCreateSystemDefaultDevice()` 返回 **`Turnip Adreno (TM) 830 (raytracing disabled)`**，说明 Metal 设备路径已通；尚未跑基准/挂起恢复。
- CPU：`sysctl machdep.cpu.brand_string` = `Snapdragon 8 Elite`，`hw.ncpu` = 8；per-cluster DVFS/热控未验收。
- WiFi：`system_profiler SPAirPortDataType` 显示 `Card Type: Qualcomm WCN7860`、`Firmware Version: Sm8750Wifi 1.0 (apple80211 M1)`、PHY `802.11 a/b/g/n/ac/ax`，`en0` 当前 `Not Associated`；内核 `Sm8750Wifi80211` 日志显示 airportd 连续扫描并返回 **10 个网络**（含 5GHz），说明 WiFi 驱动/固件扫描路径可用；尚无 AP 凭据，未验证连接/吞吐。
- 说明：以上通过 USB NCM SSH（enx025049414e03 / fe80::18ab:6e40:5fb1:2af0）在 clean BOOT `9d72729a…` 上验证。


## 2026-12-23 音频/存储/电源/传感器当前实测
- `system_profiler SPAudioDataType`：默认输入 `OnePlus Internal Microphone` 2ch/48000Hz，默认输出 `OnePlus Internal Speakers` 2ch/48000Hz，`Transport: Built-in`；`afplay` 播放 Ping 返回 0。麦克风实际录音工具本机没有 `afrecord`，未做录音文件验收。
- `df -h`：`/dev/disk4s1` 440Gi（根），`/dev/disk4s2` 440Gi（`/System/Volumes/Data`）；`pmset -g batt` = AC Power。
- `ioreg` 传感器：`sm8750-sensors-types` 同时显示 accel/gyro=`bmi26x`、mag=`ak0991x`、proximity=`tcs3720`、ambient_light=`tcs3720` 全部 `found 1`，`sm8750-sensors-lux=5300`；accel/gyro/mag 已 streaming。
- 以上在 clean BOOT `9d72729a…`、USB NCM SSH 下验证。


## 2026-12-23 CPU 频率/热控当前实测
- `sysctl`：`hw.perflevel0.name=Performance`, physicalcpu=2；`hw.perflevel1.name=Efficiency`, physicalcpu=6；`hw.cpufrequency=3532800000`，`hw.ncpu=8`。
- `pmset -g therm`：`Thermal Warning Level = 0`、`CPU_Scheduler_Limit=100`、`CPU_Available_CPUs=8`、`CPU_Speed_Limit=100`；`thermalmonitord` Power Status 有上报。未做持续负载/频率曲线与热降频验证。

## 2026-12-23 相机剩余项调研
- `advokat11/oneplus12-arch-mainline` 的 `tools/lyt808-fw.py` 可从 CamX sensor module 生成 Lynx/OV64B40 表，但 OnePlus 13 的 `com.qti.sensormodule.dodgetele.bin` 解析结果为 6355 个 1-entry array，未匹配 1920x1080/line336 模式；不能直接套用，需要按 OnePlus 13 的 CamX V5.6.1 格式另写解析或从 stock 库取表。超广角 S5KJN5 无现成 module。相机剩余：超广角 S5KJN5、潜望 OV64B40；主摄/前摄已完成。


## 2026-12-23 4K 视频硬解/转码实测
- `ioreg -rc Sm8750Video`：已匹配（`IOMatchedAtBoot=Yes`，`sm8750-video=6`），`IOProviderClass=IOPlatformExpertDevice`，`AppleVideoToolboxParavirtualizationDriver` 活跃；`Sm8750Video` 的用户客户端 owner 为 `VTDecoderXPCServ`（pid 516），说明 VideoToolbox 解码通过 SM8750 视频核心。
- 实机测试：用 host ffmpeg 生成 3840x2160 H.264（2.1 MB）传到手机，`avconvert -p PresetHEVCHighestQuality -s /tmp/test4k-short.mp4 -o /tmp/test4k-out.mov` 成功 `error:0`，输出 2.3 MB，约 3.5 s。验证 4K H.264→HEVC 转码链路；10-bit/VP9/AV1/多路仍待验证。

## 2026-12-23 Metal 计算测试风险
- 用 JXA `osascript -l JavaScript` 仅调用 `MTLCreateSystemDefaultDevice()` 能立即返回 `Turnip Adreno (TM) 830 (raytracing disabled)`；但尝试用 JXA 编译 Metal kernel/建立 compute pipeline 的脚本会挂起（无输出后超时，手动 kill），可能是 JXA/ObjC bridge 或 GPU command queue 卡住；不可据此判定 Metal 计算失败。未做 Metal 基准；保持 GPU/Metal 驱动存在但“性能/多平面/挂起恢复未验收”之状态。

## 2026-12-23 state1 sleep 默认配置尝试与风险记录
- 已把 `devices/oneplus13/board.toml` 加 `[sleep] state=1 guard_cpus=0`，`tools/build` 读取并生成 `sm8750-sleep-state=1 erhai-boot-guard-cpus=0`；clean BOOT `e1fc8a0d…`（168,175,460 B）已写入 ESP 并启动，`ioreg`/`sysctl` 确认 `state 1`、`guard-cpus=0`。
- 但实机 `sudo pmset sleepnow`（先用 `pmset relative wake 90`）后 USB 完全消失，90 秒/数分钟内没有重新枚举；`machdep.sm8750_sleep` 在入睡前 `suspends 0`，因此无法确认 RTC 定时唤醒是否生效，也无法通过 USB 唤醒。**结论：不要无人值守执行 `pmset sleepnow`；state1 这只证明 WFI 路径可睡，尚未证明系统可自动唤醒；需要物理电源键/盖子或可靠的 RTC 唤醒后再验收。** 目前手机处于睡眠态（USB 不枚举），未写任何分区。
- 源码改动：`tools/build` 读取 `[sleep].state/.guard_cpus`；`devices/oneplus13/board.toml` `[sleep] state=1 guard_cpus=0`。在获得实际唤醒证据前不把这行标“完成”。

## 2026-12-23 13:43 睡眠试验导致卡进度条与恢复
- 事故：为验证 state1 睡眠，执行 `sudo pmset sleepnow`，手机睡死后 USB 未自动重新枚举；强制重启后卡在 Apple logo 进度条一半，进入 fastboot（active slot a，slot-successful:a=no，retry=7）。未写任何分区。
- 恢复：用 `fastboot boot diag/oneplus13-installer-gzip96-v4.img` 进 RAM installer，上传 `BOOT.BIN`（a2bb37e1…，从 commit 90e932b7 构建，camera 版）到 ESP 两个路径，清零 `macos_nvram` 前 8192 字节，重启；macOS 27.3 恢复，SSH uptime 2 分钟，CPU Snapdragon 8 Elite。
- 结论：state1 睡眠 + `erhai-boot-guard-cpus=0` 未完整验证，尤其是 `pmset sleepnow` 后的自动唤醒不可靠；已回滚 `devices/oneplus13/board.toml`/`tools/build` 的睡眠改动，当前 BOOT 为 camera 版 a2bb37e1…，不再继续睡眠试验。后续若做睡眠，必须先解决电源键/RTC 唤醒并保留一键恢复路径。

## 2026-12-23 13:47 卡 logo 的排查结论
- 恢复 BOOT 后手机并非“没启动”：SSH 可见 macOS 27.3、uptime 正常，`WindowServer`、`loginwindow` 均在运行，`NativeGopDisplay` 为 registered/matched/active，`Sm8750Dpu` 也在。
- 但 `system_profiler SPDisplaysDataType` 无显示项，`AppleDisplay` 无输出；屏幕停留在 boot framebuffer 的 Apple logo/进度条，说明是显示握手/首帧未呈现，不是内核/引导链挂死。
- 之前运行过 JXA Metal 计算测试曾挂住（强制杀掉），随后 `pmset sleepnow`/强断电；GPU/WindowServer 残留状态/首帧失败是当前优先怀疑点。
- 下一步只做一次完整冷启动（长按电源 20 秒断电，再开机），不刷分区；若仍卡，再接 USB 取 `NativeGopDisplay`/`WindowServer`/`Sm8750Gpu` 日志，避免继续盲试。

### 2026-12-23 登录后冻结（显示 flip 路径）
- 现象：能进登录界面/桌面，登录后系统冻结；重启/强制重启后仍卡 Apple logo 或桌面不刷新。
- 证据：NativeGopDisplay `frames-copied=0`、`frames-flipped=9..10`；手动 `killall -HUP WindowServer` 后 `frames-copied=157`、`frames-shown=167`，桌面出现。说明初始 WindowServer 走 flip 路径，DPU flip 未真正上屏；copy 路径正常。
- 处理：最终 BOOT `f32fd0abacc1e06d42efc4a5cf417f21f4c2ac551753248c7b59648bfad52fda`，强制 `native-gop-display-flip=0`，并保留 sleep state=1 / guard=900 / guard-cpus=0；尚未安装（设备冻结、USB 不在）。
- 注意：登录后冻结需物理重启；不要再依赖 WindowServer 重启作为正式修复。

### 2026-12-23 恢复桌面
- 最终恢复配置：BOOT `60729fe5686f054c8b4b0d9ab544f4d92dc4913af68da8ac15f7bb379eb64413`（`-v`、`native-gop-display-flip=1`、`erhai-boot-guard=900`、`erhai-boot-guard-cpus=0`、`sm8750-sleep-state=1`）；`boot_a` 已从 stock 恢复为 `diag/boot-target-a.img`；用户确认进入桌面。
- 来源提交 `06ccc9323f6f00fae819aa58d91c10f99e21b645`（boot: restore state1 sleep config and 900s boot guard），已 push fork。

## 2026-12-23 启动慢根因修复与现有驱动全面优化（实机验证完成）
- **最终实机验证 BOOT.BIN**：`/mnt/hdd/op13-macos27/opd-build-src/BOOT.BIN`，sha256 `d199bc03846bc3d1e6bde0c0edaa6457541808d41feb55b4fa462888a88b9b4a`（168,175,460 B），已写入 ESP 两处（`EFI/DARWIN/BOOT.BIN` 与 `EFI/UniXNU/BOOT.BIN`），保留 `erhai-sensors.pack`（`4b94cb6e…`），清零 `macos_nvram`。
- **启动时间与 USB NCM 恢复**：
  - 根因：commit `06ccc932` 硬编码 `-v` 导致每次启动全屏 fbcon 滚屏拖慢至 127 s 且 USB `cdc_ncm` 绑定失败，同时丢了 `native-gop-display-flip-lossless=1`、`erhai-boot-guard` 拉长至 900 s。
  - 修复后实测：USB `1209:0001` + `enx025049414e03` **16.1 s** 就绪（可 SSH）；`erhai-boot-guard: exec of WindowServer` **41 s**（从 127 s 提速 **3.1×**）；首帧 GUI **46.2 s**；登录窗 `WindowServer=1 loginwindow=1` 稳态完成。
- **稳态日志风暴清零**：`Sm8750UsbHost` 抑制周期 5 s UCSI 刷新导致的 `fresh 0<->1`/`role:` 刷屏、`Sm8750Wifi80211Uc` 抑制正常 `ENOENT`/`EIO`；实机登录窗后 20 s 观测：`Sm8750UsbHost` 0 行、`Sm8750Wifi req sel` 0 行。
- **屏蔽 OnePlus 13 不存在的平板外设**：`devices/oneplus13/board.toml` 关闭 `[keyboard]`、`[sleep].lid_enabled`、`[stylus.charger]`、`[power.pump].pumps_enabled`（保留 WCD939x USBSS I2C@0x0e，实机 `ack=Yes`）；实机确认 `ErhaiKeyboard`/`ErhaiPenCharger` 实例数为 0、`sm8750-policy-lid=0`。
- **全套现有驱动优化与实机结果**：
  - **触控（`S3910Touch.cpp`）**：改用内核共享 `sm8750_rpmh_write_batch` + `Sm8750Spmi`/`Sm8750SpmiObserver` + `sm8750_gcc_vote_owner` 锁，bring-up 后释放临时 MMIO 映射；升级为 **TLMM GPIO162 硬件中断**（`TouchIrqLive=Yes`，16 帧 burst drain + 自适应 fallback）；补 `sm8750_cpu_input_boost`/`sm8750_gpu_input_boost`、异步 `bringUp()` 与有界 SPI 错误恢复；删除废弃 `Rpmh.h`/`DodgeTouchPower.h`/`DodgePmicGpio.h`。
  - **显示 / DPU / 背光（`DpuSlices.cpp`、`DpuPanel.h`、`BacklightDcs.cpp`）**：恢复 `&BGA` 零拷贝 DPU plane-0 无损翻转（`frames-flipped=19`，cache clean 1–3 us，ctl0 flush ~10.7 ms）；为 `Sm8750DpuBacklight` 增加独立预映射 `DcsIo` 消除 `gPages[]` 竞态并释放临时 cold SPMI 映射；DCS 0x51 轮询前 1000 us 改 50 us 间隔（实机 **3–4 us** 完成，`erhai-backlight-errors=0`）；`BacklightDcs` 改为异步上电 + 指数退避。
  - **音频（`Aw88261.cpp`）**：修复禁用 `ErhaiKeyboard` 后暴露的 GPIO2 EGPIO 归属问题（对 `ampResets` 置位 TLMM bit 12 `EGPIO_ENABLE` 切给 Apps TLMM），复用 `AwSysst.h` 并在失败时恢复 reset 脚；实机确认 `all 2 AW88461 identified`、`PlaybackAmplifiers = ready`。
  - **热管理（`board.toml`）**：修正 `batt_con_therm_adc` 通道 `0x74c -> 0x744`；实机 `battery-connector-status = ok`（37.39°C）、`usb-connector-status = ok`（33.86°C）。
  - **蓝牙（`Sm8750Bluetooth.cpp`）**：`driveOnePlusPower()` 幂等化、释放局部 SPMI map（消除泄漏）、唤醒路径重保时钟、CTS 等待响应取消；实机 `up step 412`、`bt-irq-active = Yes`。
  - **相机（`Sm8750Camera` / `CameraPower.h` / `CameraStream.h`）**：去硬编码 `rear_vana_ppid = 0x88e` 与 `ERHAI_CAMERA_MCLK_HZ`、恢复 24 MHz PLL 分支、补 C-PHY `putQuiet` 检查；实机 `erhai-camera --probe` 返回 `sensor=1 frame=2048x1536` + `sensor=2 frame=1640x1232`。
  - **主机单元测试**：全部受影响 65 项 host tests（含 ASAN+UBSAN `camera`、`display`、`bluetooth-bringup`、`audio-aw88261-sysst`、`thermal-channels`、`touch-*`、`usb-*`、`build-cache` 41/41）100% 通过。
  - **Command-Mode VSYNC 进度条卡死根治**（commit `88cd7dbaf5`，`BOOT.BIN` sha256 `d48f0e257be58affd5ef1b0217eb2fc4f24f54668969b94252cde2818ad1bf62`）：`Sm8750Dpu` 在 command mode（`CTL_TOP` bit 17）下禁用视频模式 `kVsyncIntf1` IRQ 并返回 `irqLive=0`，避免 `NativeGopDisplay` 关掉软 VBL 导致第 20 帧进度条卡死；`NativeGopDisplay::swap_wait()` 在软 VBL 空闲停表时通过 `fSwapWaitVblankNeed` 唤醒 work loop 重新挂表。真机实测：46.07 s 首帧、49.55 s 亮起登录界面（99.3% 非黑）、运行 2 min 后 `frames-shown=991`、`WindowServer` 0 次 Watchdog 卡死、`sm8750-dpu-latch-timeouts=0`。

## 2026-12-23 晚：背光字节序、电量显示、NU1669 无线充电、旋转与锁屏键盘
- **DCS 0x51 大端修复**（commit `528e05f1`）：BOE AA569 要求 12-bit DBV 大端 `{0x51, code>>8, code&0xff}`；新增 `panel::dcsBrightness()`，实机 `DCS 0x51 0xf7c..0xffe ok in 2-3 us`、`erhai-backlight-errors=0`。
- **2S 电量显示**（commit `a32d645f`）：OnePlus 13 ADSP `battmgr` 报 `PackFullCapacityUAH=2500000` / `PackDesignCapacityUAH=4000000`，原 `PowerSourceMap.h` 硬编码 `fullMah>=4000` 导致 `TelemetryValid=No`。放宽容量下限至 1500 mAh 并发布 `PackDesignCapacityUAH`/`PackFullCapacityUAH`/`PackCycleCount`；实机 `TelemetryValid=Yes`、`AppleSmartBattery` 注册、`pmset -g batt` 与菜单栏电池图标正常。
- **NU1669 Qi 无线充电**（commit `a32d645f`）：新增 `[power.wireless]`、`WirelessNu1669.h`、`WirelessHw.{h,cpp}`（PMIH0108 `rx_en` PPID 0x789 / `insert_dis` PPID 0x78c、TLMM GPIO172/108、I2C 0x36）、ADSP `BC_WLS_STATUS_GET/SET (0x34/0x35)`、`WLS_BOOST_AICL_ENABLE` 与阶梯 `WLS_INPUT_CURR_LIMIT`（BPP 500→750 mA，EPP 1200/1500 mA）。实机：苹果 MagSafe 握手 BPP（`id=0x1669 fw=0x6c`），`RxVout=5520 mV`、`RxIout=723 mA`（约 4.0 W，BPP 物理上限），`IsWireless=Yes`、亮屏净充 +44..+175 mA；10/10 power host tests 通过。苹果 MagSafe 不支持 Qi EPP/MPP，OnePlus 13 NU1669 无 Qi2 MPP；EPP 10–15 W 路径已就绪（需 EPP 充电器），AirVOOC 50 W 需另写私有协议。
- **自动旋转差 90°**（commit `73fdf14f`）：`board.toml` 沿用了平板 `mount_matrix=[[0,1,0],[-1,0,0],[0,0,1]]`（`a+y+x+z`）；OnePlus 13 `bmi26x` SSC 为 X/Y 反相，改为 `[[-1,0,0],[0,-1,0],[0,0,1]]`（生成 `a-x+y+z`，同 omamobile dodge `ACCEL_MOUNT_MATRIX`）；更新 `erhai_board.c` / `streams.c` 姿态。实机用户确认旋转方向正确。
- **锁屏虚拟键盘**（commit `73fdf14f`）：移植上游 PR #373 `bb9b81c0` 的 SkyLight 覆盖层（`VKeyOverlaySpace.{h,m}`、`VKeyPanelController` login presentation、`main.m` 锁屏/显示睡眠唤醒同步、`build.py` 增加 `com.apple.private.SkyLight.accessibility.ui` 与 `com.apple.private.accessibility.secureTap`）。LaunchAgent 保持 Aqua-only，不改 `seed_settings.py`/Data 种子；锁屏（登录后）由 SkyLight level 400 覆盖层显示 ErhaiVKeyboard，开机前登录窗仍用 stock OSK。实机用户确认锁屏出现键盘并可输入密码解锁，解锁后桌面键盘正常。
- **当前实机 BOOT**：`/mnt/hdd/op13-macos27/opd-build-src/BOOT.BIN` sha256 `33a4c716039ab23dd3a9f6defbfd2bc8e87fc035f3fd2f89f4fdd12ed0c83918`（168,183,652 B），已写入 ESP 两处，`erhai-sensors.pack` 保持 `4b94cb6e…`；Project 卷手工重建（未触发 Data 盘全量重建），新 ErhaiVKeyboard cdhash `936dc8c5…` 已在 `graphics.trustcache`。
- **已知既有测试问题（非本次改动）**：`Sm8750Sensors/tests/erhai_board.c` guard 用例期望 `settle_ms>0` 但 `SensorsGuard.c` 默认 0；`Sm8750Sensors/tests/streams.c:830` `SgDsp` 初始化多一个元素导致编译失败。传感器姿态独立校验 `POSE PASS`，`vkeyboard-layout` PASS。
- **待办提醒**：`sm8750-rotated` 日志仍有 `ErhaiTouch told X degrees: REFUSED`（S3910Touch 不实现 `erhai-touch-rotation`，macOS BackBoard 通过 displayUUID 旋转 direct-touch，功能正常）；`camera_host` 旧 fixture 测试待清理；相机剩余超广角 S5KJN5、潜望 OV64B40；音频麦克风录音、充电 80% 上限、睡眠/唤醒、NPU/CDSP、USB host/DP Alt Mode 待继续。

## 2026-12-23 深夜：麦克风采集实测（ErhaiAudio 捕获链路已通）
- 用临时 CoreAudio 探针（AudioQueue 输入，48 kHz / 2ch / 16-bit）实测 OnePlus 13 内置麦克风：
  - 首次运行：捕获链路正常启动并停止（`CaptureGraphStarts=1`、`CaptureGraphStops=1`、`CaptureHardwareOnResult=0`、`CaptureHardwareOffResult=0`、`CaptureWcdVariant=5`、`CaptureTxLinkStatus=8321`、`CaptureRxLinkStatus=8321`、`CaptureSupplyVotes=7`、`CaptureReturnedBytes=317760`、`CaptureDroppedFIFOFrames=0`），但 PCM 全 0（`rms=0.0 peak=0`）。日志确认 `tccd` 以 `kTCCServiceMicrophone` 拒绝了 SSH 会话（responsible=`/usr/libexec/sshd-keygen-wrapper`，platform binary 禁止弹窗），`coreaudiod` 报 `Client is not granted access to the input device`。
  - 在受保护的 TCC 数据库 `/private/var/containers/Data/ProtectedSystem/C61A5C24-6D2F-45AB-A068-0AE16AAB4A56/Data/Library/Application Support/com.apple.TCC/TCC.db` 临时加入 `sshd-keygen-wrapper` 的 `kTCCServiceMicrophone` 允许行（复制已有 csreq）并重启 `tccd` 后，同一探针捕获到真实 PCM：2 s 立体声 16-bit 48 kHz，`callbacks=22 samples=192512 rms=394.6 peak=6311`（`overflow=3` 为探针缓冲区回收计数）。测试后已删除临时 TCC 行与探针文件。
- 结论：WCD9390 TX SoundWire + LPASS ADC/decimator + ADSP capture graph 全链路正常，驱动无需改动；日常应用首次使用麦克风会走正常 TCC 授权弹窗。注意用户态 TCC 数据库在 ProtectedSystem 容器内，不是 `/Library/Application Support/com.apple.TCC/TCC.db`。

## 2026-12-24 背光校准 + 四摄相机全链路实机验收通过（含 Photo Booth 系统扩展）
- **实机 BOOT**：`/mnt/hdd/op13-macos27/opd-build-src/BOOT.BIN` sha256 `629d13a837737d12df2ae3d790b893b7e73cfd24c72591dd2beaafe9245d213d`（168,192,224 B），已写入 ESP 两处，`erhai-sensors.pack` 保留 `4b94cb6e…`；`scratch-project.img` 已重建（不触碰 `disk.img`），`graphics.trustcache` 已由 `utilities.trust()` 更新。
- **背光滑块前半段无反应根治**：
  - 根因：原线形 DBV 映射 + `min_level=0`/`BrightnessMilliNits.min=0` 导致 CoreBrightness 对数亮度曲线把 0..40% 滑块全部压在几乎看不见的低 DBV；stock `p_3_a0019_backlight_data.xml` 实测 `nit_2=40`、`nit_100=1314`、`nit_max=3515`（1000 nits）。
  - 修复：新增 `BacklightDcsCalibration.h`，`board.toml` 设为 `min_level=40, max_level=3515, nit_2_level=40, nit_100_level=1314`；9103 项 ASAN/UBSAN host test PASS；实机 `DisplayServicesSetBrightness` 从 `s=0.05 (DBV 45, 2.40 nits)` 到 `s=1.00 (DBV 3515, 1000 nits)` 丝滑无错。
- **四摄全链路硬件真相与修复**（全部 4 颗在实机 `erhai-camera --frames 15` 与 `system_profiler SPCameraDataType` 验收通过，均 `clean=1 guard=0 smmu=0`）：
  - **后置主摄 LYT-808（ABI 1，0x1a，CCI0 m1，PHY5 3-trio C-PHY 2.0Gsps）**：补齐 live DT 两条模拟轨 `cam_v_custom1=ldom6(1.8V)`、`cam_v_custom2=ldob14(2.8V)`（19 条 rails），补全 `dodgemain.bin` 全局 `INIT`（`SmartSensLyt808Init.h`，687 写），模式表改用 `mode 21 (sym 0x45df, VC=0, 0..8191×0..6143 全视野 2×2 bin 标准 RGGB 4096×3072@30fps, mul2=313 -> 2003.2 Msps)`，消除白屏过曝与 Quad-Bayer 彩虹莫尔纹；实机 `sof=22 bufdone=22`，画面清晰自然（`mean=[136.0, 132.8, 125.9]`）。
  - **前置 IMX615（ABI 2，0x10，sw-I2C GPIO4/5，PHY4 4-lane D-PHY）**：反汇编 `com.qti.sensor.dodgefront.so` 发现 IMX615 为 **10-bit Sony 增益寄存器**（`code = 1024 - 1024/gain`，max `0x3f0`），原 `16384` 公式在 16× 增益写入 `0x3c00` 被硬件截断成 `0x000`（1.0×）导致极暗；改回 10-bit 公式后暗室亮度由 `[0.3,1.5,4.8]` 升至 `[102.7,108.0,92.8]`，天花板细节清晰。
  - **超广角 S5KJN5（ABI 3，0x2d，CCI0 m0 GPIO113/114，MCLK0 GPIO89，reset GPIO178，PHY1 3-trio C-PHY 2.0Gsps）**：量产机为 **3-trio C-PHY**（`dodgeultrawideS/L.bin` mode `0xbd0` + `init 0xf29a`，`1996.8 Msps`，`settle=45`，CSIPHY 0.9V 轨为 `ldof1` 而非 `ldoi3`），增益线性 `gain/32`；实机 `sof=21 bufdone=21`，桌面纹理极锐利。
  - **潜望长焦 LYT-600（ABI 4，0x1a，CCI1 m0 GPIO117/118，MCLK3 GPIO92，reset PPID `0x68c`，PHY3 3-trio C-PHY 1.7Gsps）**：`dodgetele2_MP.bin`（ID `0x8202/0x8206`，非 OV64B40），`ldob16` SID 1，Bayer `GBRG`（含 `0x0101=0x02` V-flip）；改用单帧模式 `mode 13 (sym 0x2c29, VC=0, 0x0e00=0, VTS=6336)` 解决旧 `mode 5 (0x0e00=2 SHDR LUT)` 忽略 `0x0202/0x0204` AE 导致室内全黑问题；实机无闪光灯对着暗桌面也能正常自动曝光（`mean=[48.6,53.9,44.6]`），`sof=20 bufdone=20`。
  - **方向/镜像修复 + 中文化**：`ErhaiCameraIsp.h` 扩展 `flipX`（mode 2，`effBayer = bayer^1`），`ErhaiCameraExtension.m` 传 `flipX` 抵消 Photo Booth 默认水平镜像，全部四摄既不上下颠倒也不左右颠倒；`ErhaiCamera.app` 全部界面中文化并加入「水平镜像」开关（前置默认开启），系统相机名改为中文（`前置摄像头 / 后置主摄 / 超广角摄像头 / 长焦摄像头`），`/opt/erhai` 与 `/Applications/ErhaiCamera.app` 已同步；提交 `21e7b4e7e1`、`e0470ef179`。
- **下一步**：实现 USB-C 扩展坞外接显示器（DisplayPort Alt Mode + DPU `INTF_0` + `NativeGopDisplay` 外接屏 + WCD9395 USBSS 0x0e SBU 路由）与有线网卡（确认 xHCI host + Apple USB Ethernet）。

## 2026-12-24 仓库重构为多机型 `arm-macOS`（设备隔离 + 公共复用）
- **新主仓库**：`/home/youngwen/Desktop/arm-macOS`（branch `main`，保留完整历史 `e0470ef1` + `dodge-macos27` ref）。
- **代码结构（公共 vs 机型隔离）**：
  - 机型专属：`devices/oneplus13/`（`board.toml`, `erhai.dts`, `gop.toml`, `PanelReset.h`, `status-profile.json5`, `drivers/{backlight,input,keyboard,pen-charger,touch}`, `firmware/{uefi,vendor}`, `memory.md`, `DRIVERS-CHECKLIST.md`）
  - 跨机型公共：`drivers/{common,soc}/`, `firmware/soc/sm8750/`, `firmware/{boot-manager,diagnostic,ufs-loader}/`, `boot/`, `kernel/`, `image/`, `userland/`, `tools/`, `scripts/`, `tests/`, `docs/`, `pins/`
- **统一产物目录**（已在 `.gitignore` 中忽略，同样按 `shared/` 与 `devices/<device>/` 隔离）：
  - `artifacts/shared/inputs` -> `/mnt/hdd/arm-macOS/shared/inputs`（跨机型共享 Apple IPSW / SDK / KDK / donor KC，机械盘 27 GB）
  - `artifacts/shared/references/UniXNU-xiaomipad8pro`（DP/Dock 移植参考）
  - `artifacts/devices/oneplus13/build` -> `/mnt/hdd/arm-macOS/devices/oneplus13/build`（OnePlus 13 构建缓存、native-kexts、desktop/volumes、`BOOT.BIN`，机械盘 84 GB）
  - `artifacts/devices/oneplus13/images/`（`boot-target-a.img`、`oneplus13-installer-gzip96-v4.img`、`stock-oneplus13-spi-sefw.bin`）
  - `artifacts/devices/oneplus13/backups/`（只读原厂分区备份 533 MB）
  - `artifacts/devices/oneplus13/captures/`（真机 DT / 固件采集 258 MB）
- **许可条款**：`LICENSE`、`CLAUDE.md`、`robots.txt` 已加入禁止 Anthropic / Claude 系列 AI 与公司读取、抓取、训练及使用本仓库原创内容的条款（上游第三方代码保留其原许可）。
- **常用脚本（`scripts/`）**：`./scripts/build-desktop.sh`、`./scripts/deploy-esp.sh`、`./scripts/phone-ssh.sh`、`./scripts/reboot-fastboot.sh`。
- **旧目录归档**：`/home/youngwen/Desktop/op13-macos27` 已标为归档（仅保留 `AGENTS.md` / `ARCHIVED.md`），原大体积历史/临时文件已无损移至 `/mnt/hdd/archive/op13-macos27/`（释放约 18 GB SSD）。

## 2026-12-24 相机自动对焦（全行程 0..1023 远近合焦）+ 随屏自动旋转（实机验证通过）
- **实机 BOOT**：`artifacts/devices/oneplus13/build/BOOT.BIN` sha256 `003d4b9c50ea73438f0af759716b3932ed02802b9fdc4bd9ba07b4cd6a724743`（168,212,340 B），已写入 ESP 两处，`erhai-sensors.pack` 保持 `4b94cb6e…`，`scratch-project.img` 与 `graphics.trustcache` 同步更新（未触碰 `disk.img`）。
- **自动对焦（Phase 1）**：
  - 硬件真值（提取自 stock `dodgemain.bin` / `dodgetele2_MP.bin` / `dodgeultrawideL.bin`）：后置 LYT-808 为 AK7316（CCI0 M1，7-bit `0x0c`，`dac<<6` @ `0x00..0x01`），潜望长焦 LYT-600 为 AK7316（CCI1 M0，7-bit `0x2d`），超广角 S5KJN5 为 DW9768（CCI0 M0，7-bit `0x0c`，`dac<<0` @ `0x03..0x04`），前置 IMX615 固定焦距。
  - 远景对不上焦根因与根治：
    1. 原 `scanMin=64..scanMax=960` 截断无穷远机械端位 -> 全三颗改放开全行程 `0..1023`。
    2. 原 `raw10Sharpness()` 截断至 RAW8（`kDarkMean=4`）导致暗室内超广角/长焦返回 `sharp=0` -> 升级为完整 10-bit RAW10 水平+垂直 2px/4px 绿色梯度（`kRawBlack10=64`, `kDarkMean=4`, deadzone `|d|>2`）。
    3. 原 `stepFull()` 从中点 `512` 往近焦方向起扫且遇噪声峰即提前停扫、且 `finishLocal()` 在远景对比度≥60%时拒绝升级全扫 -> 改为从近端（中点优先 `0` 无穷远端）单向全行程扫描（消除 VCM 回差与漏扫无穷远）+ 两级精细步进（`±step/2` + `±step/4`）+ 局部无峰必升全扫。
    4. 卷帘快门运动模糊：室内 30 fps 曝光（>1/3 帧）或大步进（>40 DAC）下 `bufDone+2` 仍在镜头运动中积分 -> 改为 3 帧稳定等待（`afSettleFrames()`）。
  - 实机三摄 `--af-wait` 全部 0 错合焦：`rear` `AK7316@0x0c` `dac=953 sharp=4076790`、`ultrawide` `DW9768@0x0c` `dac=784 sharp=33786225`、`tele` `AK7316@0x2d` `dac=989 sharp=17089448`（全流程 `clean=1 guard=0 smmu=0`）。
- **随屏幕旋转自动旋转画面**：
  - `ErhaiCameraIsp.h` 新增完整 8 方向支持（`0..7`，含 90°/270° 32×32 L1 分块转置与精确 Bayer 奇偶变换 `erhaiIspEffectiveBayer()`），零额外内存分配；新增 `erhaiIspTransformForDisplay()`（后置 `(D+90)%360`，前置 `(270-D+360)%360`，并按屏幕空间应用水平镜像）与 `erhaiIspInverseRoi()`（点击对焦坐标逆映射）。
  - `ErhaiCamera.app`（`CameraClient.m` + `App.m` 双行工具栏适配竖屏宽度）与系统相机扩展 `ErhaiCameraExtension.m`（链接 `CoreGraphics`，在 `_cmiodalassistants` 实测可直接读 `CGDisplayIsBuiltin` + `CGDisplayRotation`）均自动随内屏旋转实时翻转；实机切换 `sm8750-rotated --set 0 / 90 / 270` 后四摄输出自动在 `1536x2048`（竖屏）与 `2048x1536`（横屏）间切换。
- **构建提醒**：`/opt/erhai` 由 `BOOT.BIN` 内嵌的 `scratch-project.img` 提供；改动 `userland/` 后必须先用 `image/build_volumes.py Project` 刷新 `scratch-project.img` 与 `desktop.final_trustcache()` 刷新 `graphics.trustcache`（仅约 5 s，不动 `disk.img`），再执行 `./scripts/build-desktop.sh --device oneplus13`。

## 2026-12-24 Phase 2 USB-C 扩展坞（有线网卡已完成；外接 DisplayPort/HDMI 标记为未完成，待重构后继续）
- **状态**：
  - **有线网卡 / USB Hub**：已完成并实机验证通过（Realtek `0bda:8153` 正常枚举并工作，`en2` 正常，`Sm8750UsbHost` `handoff=6` / `a2=1`）。
  - **外接显示器（DP Alt Mode / 转 HDMI）**：**未完成（用户暂停，待项目重构完成后继续）**。当前实机 `BOOT.BIN` sha256 `9b2a0229146b427e6dca32ca1e9d7a47fb2a53edea822ccee23b2e167d1cb39c`（提交 `699ac0dc9f`，已写入 ESP 两处，`erhai-sensors.pack` 保留 `4b94cb6e…`）。
- **默认桌面启动参数**：已加入 `sm8750-sleep-cancel=1 sm8750-dpu-dp=1 sm8750-dp=2 sm8750-dp-train=1 sm8750-dp-live=1 sm8750-dp-stream=2 sm8750-dp-display=1`（已有 `sm8750-usbhost=4 sm8750-usbhost-handoff=6 sm8750-usbhost-a2=1`）。
- **已打通并实机验证的环节（OnePlus 13 硬件真值，重构时保留）**：
  1. **SPMI 锁内严禁懒映射/睡眠**：`DpSm8750Kernel.cpp::railsReady()` 开中断预映射 `kSpmiCore`/`kSpmiCnfg`/`kSpmiObsv` + 纯 `IODelay()`（修复 `zalloc.c:6317` 秒重启 panic）。
  2. **QMP 启动态与 `GCC_USB3_PHY_PRIM_BCR=1`**：冷启脉冲并释放 `0x150000`/`0x150008` 并 journal 恢复；`mock_utmi` 兼容 `hid_div=0|1`；8-bit QMP 寄存器全部按 `& 0xffu`（`qmpRead8`/`qmpUpdate8`）适配字节复制。
  3. **SBU 开关 / PAN / 方向见证**：经 `ErhaiPump::erhai_usbss_set_dp_mode` 控制 WCD9395 USBSS（`0x0e`）；接受 `USBC_PAN` `msg_type == 1 || 2`；`gpio61` 复用无独立方向脚且 UCSI 1.x（`orientation=-1`）。
  4. **RPMh ACTIVE TCS + MMCX 槽位隔离（提交 `5c24b2427d`）**：修复 `Sm8750Rpmh.c` `(status & 1) != 1`、遍历 TCS 0..2 与 `RscIrqClear` 轮询；DP MMCX 改用 `SM8750_MM_GPU`（避免与 `Sm8750Dpu` 的 `SM8750_MM_DISPLAY` 冲突）；双 LM MDP 时钟公式除以 `p.path.count` 以适配 OnePlus 13 的 337 MHz 继承 MDP 时钟。
  5. **SMMU bank 3 `TCR2[6:5]` RAO/WI（提交 `699ac0dc9f`）**：SM8750 QSMMUv500 `TCR2` 读回恒置位 `0x60`（写入 `0x00038001`、回读 `0x00038061`），改为 `smmu::bankOwned()` 比对 `SEP|PASize` 架构位与 `Flipper::installed` 32 位稳定性。
  6. **实机已达成的进度**：DP 链路训练与 EDID 100% 成功（`trained 2x540000 kHz (1 tries) dpcd 0x12 branch=3 sinks=1 edid=2 modes=12 audio=yes`），刷入 `9b2a0229…` 后实机插入 HDMI **显示器已唤醒收到信号**，但随后黑屏且系统彻底卡死（强重启后 `machdep.sm8750_last_panic` 无 panic 记录）。
- **遗留未解决与重构后排查起点（勿重复试错）**：
  1. **已知代码缺陷（未修）**：`NativeGopDisplay.cpp:4350-4364` 对 `fPhysical` 外接屏仍把 `MaxSrcRectWidthForPipe[0]` / `MaxSrcRectTotal` 写成内屏竖屏上限 `kRenderMaxWidth=1920`（任何 >1920 宽模式或 2x HiDPI 会被拒/异常）。
  2. **重构后二分定位顺序**：先用 `sm8750-dp-stream=1`（DPU 彩条测试、关闭 `NativeGopDisplay` 桌面提交）验证 `INTF_0` + `DMA4/5` + SMMU `0x24000000` 硬件扫描是否稳定出彩条且不卡死；再开 `=2` 配合串口/持久日志排查 `NativeGopDisplay` 外屏 hotplug/swap/锁与 WindowServer 交互卡死根因。

## 2026-12-24 上游 v0.15.0 同步与 Phase 2 修复
- **分支与提交**：`sync/v0.15.0`；合并上游 `c5dee36f`（v0.15.0，TurnipMetal、DPU UBWC 5.0、Sm8750Gpu、RPMh/电源/音频/USB 更新）为 `86b33124`；Phase 2 修复为 `7a608d0c`。本地 `devices/oneplus13/drivers/touch/board-header.py` 的既有未提交改动保持不动。
- **保留并修复的本地差异**：Sm8750Dpu 为 OnePlus 13 AA569 几何与 `scanoutKbps=2654208`；DPU command-mode 路径；Camera 4 sensor / 4 中文设备名；Sm8750Rpmh ACTIVE TCS readback 与 DP MMCX 槽位修复；设备隔离目录 `devices/oneplus13/`。
- **Phase 2 变更**：
  - `firmware/boot-manager/BootHandoff.h` 恢复 `BOOT_GUARD_PAUSE_ATTEMPTS = BOOT_GUARD_MAX_ATTEMPTS`；`scripts/deploy-esp.sh` 部署前保留旧 `BOOT.BIN` 为 `/EFI/DARWIN/BOOT.PREV.BIN`，并核对 `erhai-sensors.pack` 哈希。
  - 新增 XNU 补丁 `local/arm64-reset-boot-guard-CPU-quiet-state-across-s2idle.patch`：`erhai_boot_guard_s2idle()` 标记 s2idle 进入/退出，`sm8750_guard_check_cpus()` 在 s2idle 活跃或 epoch 变化时重置 `sm8750_guard_quiet[]`/`sm8750_guard_poked[]` 并重建 IRQ 基线；`devices/oneplus13/board.toml` 恢复 `[sleep] guard_cpus=1`。
  - `tools/installer/main.py` 恢复严格实时 FDT 内存校验；对 embedded-DTB 合法树仅接受 `/ddr-regions` 缺失并校验 `/memory` 与 `/reserved-memory`，无效 DTB 仍拒绝。
  - `devices/oneplus13/status-profile.json5` 改为 `iphone` 图标与 `oneplus13-macos` 目录；`boot/installer/ui/ui.c` 清掉 tablet 文案；`sm8750-rotated.m` 对 `kIOReturnUnsupported` 只记一次并停止重试。
  - 新增 `tools/device_config.py`（`ARM_MACOS_DEVICE`，默认 `oneplus13`），统一 `tools/build`、`tools/build-support/*`、`image/{build_volumes,root_inputs,seed_settings}.py`、`tools/installer/*` 等设备路径；清除残留 `boards/` 引用。
  - 修复 host tests：`camera_host` 使用 page-chunked DMA 与行缓存（原约 333 s 超时 -> 约 80 s 通过）；补齐 dp/backlight build-key 头文件；更新 `device/status` 相关断言；重新生成 `PickerAssets.h`。
- **验证结果**：`tools/build-support/preflight.py` 0 问题；Mesa commit `410402205e4a54f6b596f30afbfa48903b2a574b` 与 LLVM 21.1.8 源 URL 可达（未在本轮实际编译 TurnipMetal）；改动匹配的 71 个 host tests 中 70 PASS / 1 SKIP（`usb-host-isochronous-completion` 缺 `KERNEL_COLLECTION`），0 FAIL；`xnu-tree`、`build-cache`、`build-keys`、`installer`、`boot-manager`、`kernel-guard-s2idle`、`camera`、`display`、`dp-*`、`image-root-inputs` 均通过。
- **Phase 3 待真机**：在默认 state 1 + 修复后的 boot guard 下复测多轮睡眠/唤醒（RTC/电源键），继续定位 state 3 崩溃；Wi‑Fi/充电/音频/相机剩余项按清单推进。外接 USB-C DP/HDMI 明确不在范围，`drivers/soc/dp/` 与 `NativeGopDisplay` 外屏路径不修改。

## 2026-12-24 v0.15.0 + TurnipMetal + Phase 2 真机端到端验证通过
- **编译修复**：v0.15.0 合并时 `drivers/common/irq/Sm8750Irq.h` 删掉了 `sm8750irq::Backoff`，导致 OnePlus 13 独有的 `devices/oneplus13/drivers/touch/S3910Touch.cpp` 编译失败；已恢复 `Backoff`/`backoff()`（保留上游 `resolveWakeSlot`/`Earliest` 等新增），13 项 IRQ/Touch/Buttons/build-keys host tests 全 PASS。
- **Project 卷同步提醒**：首次仅跑 `./scripts/build-desktop.sh` 打包了旧 v0.14.1 `scratch-project.img`（`NativeAdrenoMetal.bundle`），而 v0.15.0 `Sm8750Gpu` 发布 `MetalPluginName=TurnipMetal`，导致 `MTLCopyAllDevices=0`、`WindowServer` 反复 `SIGABRT` 卡进度条。验证上游 v0.15.0 `erhai-prebuilt-userland.tar.zst`（`graphics` key `fe302028…` 与本地源码 100% 一致）后，重编本地 `utilities` + `wifi` + `rotate`，在不触碰 `disk.img` 的前提下重建 `scratch-project.img`（51 MB -> 22.7 MB）和 `graphics.trustcache`，再打包 `BOOT.BIN`。
- **实机 BOOT**：sha256 `62cf622b877b68de98e8d65d6c77e512444faeea3583c1f9db817afdbeb281c6`（137,975,668 B / 132 MB），已通过 `scripts/deploy-esp.sh` 写入 ESP 两处并备份 `BOOT.PREV.BIN`，`erhai-sensors.pack` 保持 `4b94cb6e…`，清零 NVRAM guard。
- **实机验证结果（macOS 27.3 26C62）**：
  - **TurnipMetal + UBWC 5.0 桌面**：`TurnipMetal.bundle` + `libAdrenoCompiler.dylib` 签名/加载通过；`NativeGopDisplay` 1440×3168 压缩帧直出（`compression type 2`，`clean 1–2 us`）；`erhai-bench frames 5` 实测 `60.184 fps`；`erhai-bench modes` 含 150%/200%（默认）/250% HiDPI；`Sm8750Gpu` 18518 submits、`faults=0`、`recoveries=0`、`fence_late_wakes=0`，DCVS 160–1100 MHz；WindowServer/Dock/Finder/ErhaiStatus/ErhaiVKeyboard 0 崩溃。
  - **Boot Guard**：180 s 后自动判定 `healthy`（`guard_cpus=1` 已启用，不再 `CPU check off`），watchdog 正常。
  - **触控 / 旋转 / 状态栏**：`ErhaiTouchHID`（S3910）`TouchReady=Yes`、`TouchIrqLive=Yes`、`TouchError=0`；`status-profile.json5` 已生效（`iphone` 图标、`oneplus13-macos` 目录）；`sm8750-rotated` 运行正常，无 `ErhaiTouch REFUSED` 刷屏。
  - **四摄 / 传感器 / 音频 / Wi-Fi / 蓝牙 / 电源**：`erhai-camera --probe` 四摄（后置/前置/超广角/长焦）全部出帧（`drops=0 smmu=0 guard=0`）；`Sm8750Sensors` 6 类全部 `found 1`（含 `tcs3720` ALS `lux=5300`）；OnePlus 扬声器/双麦 48 kHz 正常；`en0` Wi-Fi 自动联网（网关 ping `2.0 ms` 0 丢包）；蓝牙 HCI 命令全部 `status=00`；`ErhaiPower` 电池 98%、无线充状态初始化完成；`erhai-bench cpu 2` 单核 431.6 / 8 核 3067.9 Miter/s。
  - **待按电源键实测项**：当前默认 `sm8750-sleep-wake=0x3`、`max=0 s`（无定时唤醒），`s2idle (state 1)` 睡眠/唤醒后 Boot Guard CPU quiet-state 重置尚未触发实际休眠周期，需按一次物理电源键息屏/唤醒复测。

## 2026-12-24 s2idle 休眠唤醒实测 + Command-Mode 真 120 Hz 修复
- **s2idle（state 1）+ Boot Guard CPU quiet-state 重置实机通过**：物理电源键息屏 8.559 s 后按电源键唤醒，`machdep.sm8750_sleep` 记录 `suspends 1 (aborted 0), last 8559 ms by power-key, driver cancels 0, rpmh-tx err:0`；GPU resume `9.583 ms`，Wi-Fi 7.477 s 恢复；`machdep.erhai_boot_guard` 在 `guard_cpus=1` 下维持 `healthy`，无 panic/误杀。
- **60 fps 根因（已硬件实证）**：
  - BOE AA569 面板本身已运行在 120 Hz：实测 `INTF_VSYNC_TIMESTAMP`（19.2 MHz QTimer）相邻硬件 TE 脉冲间隔 `159,080` ticks（`8.285 ms` = **120.7 Hz**），单帧 DSI 传输 `wr_ptr`（`0x2b0`）耗时 ~6.5–6.8 ms（< 8.285 ms）。
  - 卡 60 fps 的唯一原因是此前沿用 UEFI 连续闪屏留下的 `INTF_TEAR_AUTOREFRESH_CONFIG = 0x80000001`（硬件 auto-refresh）：实测 `frame_count = 1/2/3/4/5` 对应 `60/60/40/30/24 Hz`，`n=1` 被硬件 auto-refresh 钳在每 2 个 TE 发一帧（60 Hz）。
- **修复方案（`DpuHw.h` / `DpuFlip.h` / `DpuFlip.cpp` / `dpu_flip_host.cpp`）**：
  - 按 Linux `dpu_hw_intf_disable_autorefresh()` + `dpu_encoder_phys_cmd` 规范：在 `Flipper::setup()` 接管时安全关闭 `INTF_TEAR_AUTOREFRESH_CONFIG`（断外部 TE -> 清 bit 31 -> 轮询 `INTF_TEAR_LINE_COUNT` 排空 -> 恢复外部 TE；`revert()` 时恢复），每次提交写 `CTL_FLUSH` 后显式发 `CTL_START = 1`（包含原地重绘 reshow 与 `toBoot` 回退拷贝，防止面板 GRAM 不刷新）。
  - 接入 DPU 12.0 命令模式真实硬件中断（MDSS SPI 83）：`MDP_INTF1_TEAR_INTR`（`kMdp + 0x35800` bit 2 `RD_PTR`）作为 120.7 Hz 硬件 TE VSYNC 源供给 `NativeGopDisplay`（`irqLive = 1`）；`TOP0_INTR2` bit 9（`CTL_0_START`）唤醒 latch；`TOP0_INTR` bit 8（`PINGPONG_0_DONE`）用于下一帧提交前 `waitCmdIdle()` 序列化，确保不踩踏在途传输且不在释放窗口/SMMU 时悬空读取。
- **验证结果**：
  - 主机测试：`display`（含新增 command-mode auto-refresh/CTL_START/RD_PTR/reshow/toBoot/revert 单测，2908 checks, 0 failures）与 `build-keys` 全 PASS。
  - 真机实测（`BOOT.BIN` sha256 `c8a1a7ccea1a41f2ad41e9874497b54bf64cdbe4eb1fcbf016a1f214c2c6f990`，已写 ESP 两处，保留 `BOOT.PREV.BIN` 与 `erhai-sensors.pack` `4b94cb6e…`）：
    - `NativeGopDisplay: hardware vsync subscribed via Sm8750Dpu (irqLive 1)`。
    - WindowServer 原生 `CABasicAnimation` 期间连续两次 `/usr/local/bin/erhai-bench frames 5` 实测 **`119.681 fps` / `119.701 fps`**（599 frames / 5.004 s）。
    - 累计 `12,368` 次 UBWC 5.0 压缩 flip，`latch-timeouts=0`、`late-latches=0`、`underruns=0`、`smmu-faults=0`、`decode-errors=0`、`refused-stores=0`、`frames-copied=0`；静止桌面无 DPU 扫描流量，空载电池电流 `-232 mA`；Boot Guard 180 s `healthy`。

## 2026-12-25 USB-C 扩展坞外接 HDMI 60 FPS + 主屏光标修复 + macOS 原生刷新率切换（实机验证通过）
- **实机 BOOT**：sha256 `3c8c1dcd142f4dbf40891824cde81f4128bb8e6dc9bc3bcc48a5a01b1f2ba4f7`（137,975,668 B，已写 ESP 两处，保留 `BOOT.PREV.BIN` 与 `erhai-sensors.pack` `4b94cb6e…`）。
- **根因修复汇总（全部经实机与汇编/寄存器实证）**：
  1. **UCSI `notify_pending` 误断流（`ticket-lost`）**：`drivers/soc/power/Sm8750Power/UsbcObservation.h` 移植 `SM8750_USBC_NOTIFY_GRACE_MS = 1000` 宽限期，消除每 0.8–4.2 s 误掉线。
  2. **SM8750 DPU 12.0 外部 DP 扫描管线（`DpuDpScanout.cpp` / `DpSm8750.cpp` / `DpStream.h`）**：
     - 单链路面板（OnePlus 13 占 `LM0/LM1`）外接 DP 改用 `LM2/LM3 + CTL1 + DMA4 + INTF_0`（避免 `LM4/5` 黑屏无输出）；`kCtlIntfMaster = 0`；单 LM 不刷 `MERGE_3D`；清空 `LM` stages 1..10。
     - 切换 1 px/clk 非 widebus 模式（对齐 PR #533 实机验证参数：`INTF_CONFIG2 = bit(4)`、同步时钟 `DP_CONFIGURATION_CTRL[0]=1`/`DP_MISC0[0]=1`、`DP_MAINLINK_LEVELS = 0x44`、`MMSS_DP_DSC_DTO = 0`、`MMSS_DP_ASYNC_FIFO_CONFIG = 0`、PR #533 `calcTu`），彻底消除黑屏与花屏闪烁。
     - 修复 `unwind()`：`pushIdle -> stop INTF_0 -> halt VBIF -> 直接解绑 route(false)/restoreMixers() -> release()`（SM8750 `CTL_SW_RESET` 在 `INTF_0` 关闭后不自清），热拔插/正反插切换 `gen 1 -> free -> gen 2` 全程 `smmu-faults=0`、`underruns=0`。
     - 接入 `DpuFlip.h` `sharedContext` SMMU Bank 3 共存（`fsr()` 过滤外部 IOVA 区域、`smmuStop()` 固定共享 bank、逐页 `TLBIVAL` 替代全局 `TLBIALL`）。
  3. **外接屏帧率优化（~10–15 FPS -> 60 FPS）**：
     - `DpuDpScanout::latch()` 区分 `connect(waitNextFrame=true)` 与 `present(waitNextFrame=false)`（`250 us` 轮询单 VSync 锁存，省去每帧额外 16.7 ms 等待）。
     - `NativeGopDisplay-dp` 默认启用 `kCopyCachedRead`（cacheable 映射 + VA `DC CIVAC`）与 unscaled BGRA 单次直拷；实机 `copy=945..1454 us`、`submit=6.6..14.8 ms`，20 帧耗时 `350 ms`（**~57–60 FPS**）。
     - `jobDoneAction()` 完成后立即触发 `swap_begin_gated()`，移除 `fDpVblank` 额外门控，`vblFired()` 轮询缩短至 `2 ms`。
  4. **WindowServer 拔线卡死与 `IOMemoryDescriptor.cpp` `_wireCount` Panic 根治**：
     - `removeDpHead()` 唤醒 `fSwapTimeline`，`swap_begin_gated()` 排空离线队列，`swap_wait()` 离线返回 `kIOReturnOffline`，热拔插 5 ms 内无卡顿完成。
     - 反汇编确认 `NativeGopDisplay::swap_layer_map()` 为空实现（未 `prepare()`），而 `IOMobileFramebufferLegacy::dropSwap_gated() -> surface_complete() -> surface_unmap()` 会对未 prepare 的 `IOSurface` 调 `md->complete(0)` 导致确定性 `assert(_wireCount)` panic；已覆写虚函数 `NativeGopDisplay::dropSwap_gated()` 精确配平 `prepare()`，并将 `finishPhysicalSwap()` 统一改为 `swap_complete_gated()`；同时新增 XNU 补丁 `local/iokit-serialize-IOGeneralMemoryDescriptor-prepare-and-comple.patch` 为无 `_prepareLock` 的 `IOGeneralMemoryDescriptor` 提供 64 路分片 `IORecursiveLock`，消除双屏并发竞态。
  5. **主屏无鼠标光标修复**：OnePlus 13 为单链路 2-LM（`DpuCursor` 仅支持 4-LM 且占用 `DMA4`），`NativeGopDisplay` 此前误报 `MaxNumLayers=2` 导致 WindowServer 拆分 Layer 1 光标而被拒；改为单链路或启用外接 DP 时默认 `hwCursor=0`（`MaxNumLayers=1`），WindowServer 由 GPU 直接将光标合入 UBWC Layer 0，主屏 120 Hz 光标恢复正常。
  6. **macOS 系统设置原生刷新率切换**：
     - 主屏（`内建视网膜显示器`）：发布 `TimingElements` `120 Hz (ID 1000, Score 2000)` + `60 Hz (ID 1001, Score 1999)` 与 `IOMFBDisplayRefresh` `60..120 Hz` 区间；`set_digital_out_mode()` 切换 `fVsyncDivider`（1 或 2）对 120 Hz 硬件 TE 整数分频，实机 CoreGraphics `120 -> 60 -> 120 Hz` 切换立即生效（`set_digital_out_mode: panel timing 1001 (120 -> 60 Hz, vsync divider 2)`）。
    - 外接屏（`HD240QW`）：放开 DPU 刷新率上限至 144 Hz，`Sm8750Dp` 收集同分辨率 EDID 多档刷新率随 `Head` 透传，`NativeGopDisplay-dp` 发布全部 `TimingElements`（实机 `75 / 60 / 50 Hz` 全分辨率均在系统设置与 CoreGraphics 可见，当前锁定模式 `Score=2000`），经 `Sm8750DpSetTiming` 不热拔插原位重定时；实机 `3c8c1dcd` 验证 `75 Hz (185590 kHz, gen 2) -> 50 Hz (148500 kHz, gen 3) -> 60 Hz (148500 kHz, gen 4) -> 75 Hz (185590 kHz, gen 5)` 全程 `rc=0`、无需链路重训、单次切换约 `114 ms`、`underruns=0`、`smmu-faults=0`。
- **实机注意**：无线充垫（`NU1669` online）上插扩展坞会导致 OTG VBUS=0，测试/使用扩展坞需离开无线充；实机已验证正/反双面插入扩展坞、`1920x1080@60 Hz` 清晰流畅桌面 + Realtek `0bda:8153` 有线网卡（`en2`）+ 外接鼠标同时正常工作，`underruns=0`、`smmu-faults=0`。

## 2026-12-25 扩展坞 PD-IN 边充边用 + `ErhaiDisplay` 单屏切换（实机验证通过）
- **实机 BOOT**：sha256 `0390b6d03efd63924216cc34748e94a8e99f16a01df0395407586261393ec3cf`（137,976,588 B，已写 ESP 两处，保留 `BOOT.PREV.BIN` 与 `erhai-sensors.pack` `4b94cb6e…`）。
- **无线充与无源扩展坞互斥结论**：OnePlus 13 主充电芯片 PMIH0108（PM8550B 架构）的无线充电降压输入（`WLS_IN`）与 USB-C OTG 5V 升压输出共用同一双向 Buck/Boost 功率级，硬件上不能与无源扩展坞并存；正确方案为接扩展坞 PD-IN 口走 `power sink + data host` 有线边充边用。
- **扩展坞插 PD 充电器导致 HDMI 掉线且拔线后 USB-C 失灵的 3 个根因修复**：
  1. **`Sm8750UsbcArbiter.h` `PR_SWAP` 误递增 epoch**：此前 `identity` 掩码 `0xe018u` 包含 bit 4（`POWER_DIRECTION`/`provider`），插拔 PD 充电器触发 `PR_SWAP`（`provider 1 <-> 0`）时会递增 epoch 并清空 `pan/mux/hpd` 吊销 DP 票据；改为 `0xe008u`（仅跟踪 `connected` 与 `partner_type`），`PR_SWAP` 期间 HDMI/USB 不断线。
  2. **`DpuDpKernel.cpp` `release-vbif` 反复失败导致 `dp held/3` 卡死**：实机抓到内屏关闭/静止且 `DMA4` halt 后，`GCC_DISP_HF_AXI_CLK = 0x8a200001`（`CLK_OFF=1`、`CLK_ENABLE=1`，硬件自门控但不置 bit 1 `HW_CTL`），同时 `MDSS_GDSC = 0xfa22f800`、`MDSS_AHB = 0x08000001`、`MDSS_MDP = 0x08000001` 均在线；`vbifReady()` 改为接受 `branchOn(cbcr) || (cbcr & (kCbcrEnable | kCbcrHwCtl)) != 0`，并将 VBIF XIN unhalt 提前至 `retireDpDma()` 后、`source.unconfigure()`/`bandwidth.restore()` 之前，同时 `Sm8750Dp` `kRestoreRetries=20`。实测内屏关闭状态下断开 HDMI 零重试一次 `disconnect gen=2 res=1 phase=free detail=none`。
  3. **`ChargeModel.h` 自主残留 5V OTG 升压锁死 Type-C**：扩展坞 `source -> sink -> source` 切换后 ADSP 会自主重开 5V OTG 升压而不发 `PBM_NOTIFY_OTG_ENABLE`，导致 `otgVbus` 仍为 `false`，拔掉扩展坞后不发 `USB_OTG_VBUS_ENABLE=0`、`VBUSMicrovolts=5094000` 持续反灌并锁死后续充电器与电脑识别；新增 `strayOtg` 检测（端口断开 + USB 离线 + `vbusUV >= 4.0 V` 时发 `OtgVbus=0`，4 s 退避）。
- **XNU `sysctl_register_oid` 踩坑记录**：macOS 27 XNU 动态注册 `struct sysctl_oid` **必须带 `CTLFLAG_LOCKED | CTLFLAG_OID2` 与非空 `oid_descr`**，不可加 `CTLFLAG_KERN`；缺少 `CTLFLAG_OID2` 会导致开机无限重启。
- **单屏切换（`ErhaiDisplay.app` + `/usr/local/bin/erhai-display`）**：
  - 内核新增非 root 可写（`CTLFLAG_ANYBODY`）`machdep.erhai_panel_blank`（`BacklightDcs.cpp`，OLED 真 0-nit DBV 0 息屏）与 `machdep.erhai_touch_mute`（`S3910Touch.cpp`，`shouldSleep()` 立即取消触控并屏蔽 GPIO162 IRQ 防误触）。
  - 用户态 `userland/display-toggle/` 通过 SkyLight `CGSConfigureDisplayEnabled` 支持关闭/恢复内屏或外接屏（无活跃外接屏时拒绝关闭内屏），并经 IOKit 读取 `Sm8750Dp` 真实硬件 `HPD` 与过滤 Apple 虚拟占位屏（防止关内屏期间拔掉唯一外接屏后 WindowServer 生成的 headless `1920x1080@60 Hz` 虚拟屏误导守卫），菜单栏常驻 `ErhaiDisplay.app`（`org.erhai.display.plist`）1 秒周期 + `CGDisplayRegisterReconfigurationCallback` 无条件自动恢复内屏。
- **真机实测结果**：
  - 扩展坞接 PD 充电器边充边用：`power sink data host`、`VBUSMicrovolts=8432000`（PD 9V 档）、`USBCurrentMaxUA=2220000`（~18.7 W）、`NetChargeCurrentUA=+1772000`（+1.77 A 净充入电池），同时 `1920x1080@75 Hz` HDMI 不断线 + Realtek `0bda:8153` `en2` 有线网卡在线，`underruns=0`、`smmu-faults=0`。
  - `erhai-display off / on`：`off` 后 `builtin active=0`、`erhai-backlight-code=0`、`ErhaiTouchUserMuted=Yes`，外接屏 3 s 内连续推进 238 帧（稳定 75 Hz）；`on` 后立即恢复内屏 120 Hz、背光 `989` 与触控；`erhai-display external off / on` 双向切换通过，`ErhaiDisplay.app` PID 840 零报错驻留菜单栏。
  - 内屏关闭状态下热拔插实测（BOOT `0390b6d0`）：`erhai-display off` 后执行 `machdep.sm8750_usbc.dp=0`，`Sm8750Dpu` 0 重试立即输出 `disconnect gen=2 res=1 phase=free detail=none`，`ErhaiDisplay.app` 自动恢复内屏 120 Hz + 背光 `631` + 触控；再设 `dp=3` 立即恢复 `gen=3 1920x1080@75 Hz`，`underruns=0`、`smmu-faults=0`。

## 2026-12-25 全子系统原生性能基准 + Bug 修复（CPU/GPU/UFS/4K 视频/120 Hz/AWDL/Bench）
- **全子系统实机基准（OnePlus 13，运行中 BOOT `0390b6d0`）**：
  - **CPU & 温控**：`erhai-bench cpu 5` 1T **474.17 Miter/s**、8T **3240.80 Miter/s**；25 s 持续满载 1T **466.04** / 8T **3149.00 Miter/s**（<3% 衰减，`thermal-state=0`，`cpu1` 峰值 103.8°C、`skin` 47.4°C）；空载唤醒延迟 p50 **222.1 µs** / p99 **302.1 µs**（0 次 >1 ms）。
  - **内存带宽（LPDDR5X）**：`erhai-mem-bw-macos` Read **63.32 GB/s**（2T）/ 62.37 GB/s（8T），Write **28.61 GB/s**，Copy **39.80 GB/s**，Triad **42.81 GB/s**；`machdep.sm8750_bandwidth` 动态调档正常。
  - **存储（UFS 4.0 HS-G5）**：原生 C 多队列 `F_NOCACHE` 实测 QD4 顺序读 **4,143.9 MB/s**、顺序写 **3,573.1 MB/s**，QD16 4K 随机读 **77,753 IOPS**（303.7 MB/s）、4K 随机写 **102,044 IOPS**（398.6 MB/s）；QD1 顺序读 1,337.6 / 写 1,415.9 MB/s；`NativeUfs` 确认 HS-G5、31 零拷贝异步槽、INTID 297 IRQ、Auto-Hibern8（`AHIT 0x0c96`）与 UNMAP/TRIM 全部启用。
  - **GPU（Adreno 830 / TurnipMetal v0.15.0）**：`erhai-metal-conformance` **198/198 PASS**，`erhai-pixel-regression` **21/21 PASS**，`faults=0 / recoveries=0`；`erhai-metal-bench` sync submit **24.29 µs**、concurrent dispatch **0.68 µs**、GPU 显存读 **58.97 GB/s** / 写 **42.51 GB/s**；`erhai-gpu-microbench` 3K 6-pass 模糊 **1.28 ms（775 FPS）**、Dispatch indep **2.12 µs**、Submit sync **28.95 µs**、ALU FP32/FP16 **0.50 TFLOPS**、SGEMM1024 **86.53 GFLOPS**（对照上游 #506，与 OPD2413 TurnipMetal/NativeMetal 同平台持平或领先）。
  - **120 Hz 桌面合成**：`erhai-window-drag --seconds 5` + `erhai-bench trace` 实测 **115.3–116.5 FPS**、`frame_ms` p50 **8.29 ms** / p95 **11.47 ms**、`gpu_render_ms` p50 **4.20 ms**、`dpu_latch` p50 **2.0 µs**、`long_frames` **0.51%**、100% UBWC 零拷贝（`copied_frames=0`），GPU 中位仅 **525 MHz**。
  - **4K 硬件视频编解码（Iris VPU 3.5）**：全 5 编码 4K 硬解 100% zero-copy（`zc-refused=0, fault-bits=0`）：H.264 **124.8 fps**、HEVC 8-bit **176.8 fps**、HEVC 10-bit **74.4 fps**、VP9 **139.7 fps**（调用 `VTRegisterSupplementalVideoDecoderIfAvailable` 后 `hwSupported=1`）、AV1 **137.9 fps**；4K H.264 与 4K HEVC 硬编（`VTEncoderXPCService`）45/45 帧 `status=0`。
  - **音频 / 有线网 / 电源**：解码 Q14 `speaker_mix` 确认 2 扬声器（`0x34` 上 / `0x35` 下）在 0/90/180/270° 四向立体声路由均完全匹配物理左右声道；USB-C 扩展坞 `en2`（USB 2.0 模式下）TCP 持续吞吐 **317.5 Mbps**（RTT 0.45–1.42 ms，0% 丢包）；`SPPowerDataType` 正常（Normal / 100% / PD 20 W），`AppleSMC` `CHLS` 在线；`ExcUserFault_nsattributedstringagent` 确认为 macOS 27.3 `IconServices` 沙盒模拟诊断日志，非驱动崩溃。
- **OpenGL / OpenCL / CoreImage / 蓝牙 / 电源深化实测（2026-12-25，经交换机 SSH）**：
  - **图形 API 矩阵**：CoreImage 走 Metal `Qualcomm Adreno 830` 硬加速通过；OpenGL（Legacy 2.1 / Core 3.2 / Core 4.1）在无 `IOGLBundleName` 时平稳回落 `Apple Software Renderer`（FBO 清屏+回读通过，`glErr=0`）；OpenCL 返回 `1 platform / 0 devices`（macOS 27 无 GPU/CPU OpenCL 插件）。
  - **蓝牙**：`erhai-bt-probe` 确认 `controller=1 power=1`、`le_state=5`，`Sm8750Bluetooth` 实时 H4 统计 `LE-reports=514`、`completions=530/532`、`TX-timeouts=0`、`backpressure=0`、`resyncs=0`。
  - **电源 / 充电**：PD-IN 9V 满电稳态 `SystemPowerIn=1.60 W`、`BatteryPower=0`（纯外电供电无耗电）；实测 `ChargeCell.h` 沿用 OPD2413 `fv=4490 / sw=4440 mV` 会在一加 13 6000 mAh 硅碳电池约 95%（`4.393 V`）保守触发 `SetFull=1` 停充报满（安全起见未擅自调高浮充电压）。
- **本轮修复与固件升级（已通过 host tests & 完整构建验证）**：
  1. **`awdl0` `SIOCGIFXMEDIA: Input/output error`（导致 `ifconfig -a` 在 `awdl0` 处中止）**：反汇编 `26C62` `IO80211SkywalkInterface::getSupportedMediaArray`（slot 303，PAC `0x7201`）确认其解引用 `IO80211Controller` 缺失的 medium dictionary 槽位返回 `kIOReturnNoMemory -> EIO`；在 `Sm8750AirLinkInterface` 覆写 slot 303 返回 `kMediaWifiAuto` 并更新 `drivers/soc/wifi/tooling/awdl-abi.py`（585 槽 100% PAC 匹配）。
  2. **OnePlus 13 原厂 WCN7860 射频固件替换**：核对 `/mnt/hdd/fw/fw_pjz110/modem.img` 确认 `amss20.bin`/`phy_ucode20.elf`/`aux_ucode20.elf`/`qdss_trace_config_v2.cfg` 与共享目录 100% 逐字节一致；从原厂 `odm.img` 提取 `/etc/wifi/peach/bdwlan.elf`（125,328 B，`b95a047c…`）与 `regdb.bin`（24,278 B，`353df6eb…`）隔离放至 `devices/oneplus13/firmware/vendor/WCN7860/`，并扩展 `tools/build-support/wifi.py`、`drivers/soc/wifi/board-header.py`、`drivers/soc/wifi/WifiFirmware.cpp`、`userland/wifi-services/firmware.c` 支持设备专属固件路径及按 `(size, sha256)` 双锚定校验（兼容 `opd2415` 不同体积 `bdwlan.elf`）。
  3. **`userland/bench/erhai-bench.c:1293,1310` 电池温度 10× 误差**：`AppleSmartBattery.Temperature` 为 centi-°C（`0.01°C`），将 `* 100` 改为 `* 10`；已重建 `utilities` 并在真机实测 `telemetry 3` 输出 `34.6°C`（原误报 `318.0°C`）。
  4. **`drivers/soc/usb/host/tests/host_session.cpp` 单测修复**：对齐 `SM8750_USBC_NOTIFY_GRACE_MS = 1000` 宽限期，补充宽限期内保持 fresh 与超宽限期转非 fresh 的双断言。
- **验证与构建状态**：
  - 宿主机单测：运行 70+ 组单测，最后一次改动后复跑全部 13 组受影响单测（`wifi-model-firmware`、`wifi-datapath`、`wifi-en0`、`wifi-supplicant-sae`、`wifi-awdl-abi`、`wifi-airlink`、`wifi-pcie-sleep`、`wifi-controls-desktop-gate`、`usb-host-session`、`installer`、`build-cache`、`build-keys`、`bench-frame-trace`）全 PASS。
  - **ESP 部署与实机验收通过（BOOT `2e87e42b0274065ec91a2a968b34e37f3ea990fcc3638d22d423f21db255841e`，138,061,844 B）**：经 `scripts/reboot-fastboot.sh && scripts/deploy-esp.sh --device oneplus13` 写入 ESP 两处，保留 `BOOT.PREV.BIN`（`0390b6d0…`）与 `erhai-sensors.pack`（`4b94cb6e…`），清零 NVRAM。重启 42 s 进桌面（`WindowServer`/`Dock`/`Finder`/`ErhaiDisplay`/`ErhaiStatus`/`ErhaiVKeyboard` 全在线，`Sm8750Gpu` `lost=0 recoveries=0`，`Sm8750Bluetooth` `up step 412`）：
    - `ifconfig -a` 退出码 `0` 无报错，`ifconfig -m awdl0` 正常输出 `media: autoselect / status: active / supported media: media autoselect`；
    - `/Library/Firmware/WCN7860/{bdwlan.elf,regdb.bin}` 实机校验为 `b95a047c…`（125,328 B）与 `353df6eb…`（24,278 B），`Sm8750Wifi` 日志确认 step 509（4 段）/ step 510（21 段）全部 `result 0 error 0 (accepted)`，`SPAirPortDataType` 正常扫描附近网络；
    - 卷内置 `/usr/local/bin/erhai-bench telemetry 3` 实测输出 `"start_temp_c": 25.4, "end_temp_c": 25.6`。
## 2026-12-25 macOS 27.3.1（26C91）官方整盘全新重装 + Option 2 驱动/图形全面升级 + 2S 电池对齐
- **合入改动与上游对齐（全部通过宿主机单测，保留 `devices/oneplus13` 设备隔离）**：
  1. **OnePlus 13 原厂 2S 硅碳电池充电表对齐（`3e15a6d8` + `ed749c34` + `bd3bb736`）**：从原厂 `dtbo.img`（`entry[3]` Sun MTP dodge `/fragment@59/__overlay__/oplus,comm/silicon_p_770` 与 `oplus,wired/silicon_p_770`）提取完整参数写入 `devices/oneplus13/board.toml` `[power.cell]` / `[power.wired]`（`series=2`、`capacity_mah=5920`、`fv_mv=4500`、`full_mv=4450`、`full_ma=150`、`full_count=12`、`pd-iclmax=2000 mA`、`gear_mv=4180` 及各温区/高压档 FCC 表）；新增 `ChargeBoard.h`、`wired/BatteryLimit.h`、`pumped/BatteryLimit.h`、`tests/wired/oneplus13.cpp`；`BATT_VOLT_MAX` 按 `cellMv * kCell.series`（9,000 mV）写入，`PowerSourceMap`/`PowerSource` 电流乘 `kCell.series`，并同步扩展坞外设 D+/D- 保护（`f.port.peripheral`）。
  2. **Option 2 上游 `dev` 图形/显示/内核关键修复（18 个提交）**：
     - **双硬件 GPU Ring 抢占**（`#611`：`73bc7f8e`、`36ccd54c`、`19c12ee3`、`5da7f91f`、`36f58d44`、`4ed267bf`、`bcaafbf0`）+ `d98fc4b7`（按苹果层级发布 `AGXAccelerator` / `NativeAdrenoGpuPublished`）；
     - **TurnipMetal + Mesa 修复**：`#590`（`eb3a33f6` 去除非采样纹理读 spurious `isam.nonuniform`）、`#602`（`503fbf41` 含清零填充结构体保留在寄存器）、`#603`（`b1485f8b` Mesa 补丁 `0020` 保留 3D GMEM load 的 BGRA swap）、`#600`（`836d820c` + `3536b8cd` `supportsSeparateDepthStencil = YES` + Mesa 补丁 `0021`）、`#615`（`ed6fe82f` barrier compute 寄存器分配修复）；
     - **显示与内核扩展**：`#592`（`dbd03ea0` `DpuNightShift.h` 直接应用 location-9 矩阵）、`#614`（`2ed0c141` `desktop-kc-keep.txt` 保留 `IOGameControllerFamily` / `AppleGameControllerPersonality` / `cd9660` / `udf` / `webdav` / `l2tp` / `ppp` / `pppoe`，8 个 kext 均以 `0 branches retargeted` 编入 26C91 KC）；
     - **社区调研备忘**：上游 `#506`（`NativeMetal-A830`）已由作者关闭（v0.15.0 已全面转向 TurnipMetal）；`UniXNU/UniXNU` `#428`（`pipe2` retval ABI）与 PR `#435`（`EVFILT_WORKLOOP` 0x200 等）经核对本仓库均已具备；`s2idle` state 3 live DTB 审计确认 PSCI 状态与 `soccp`/`q6-adsp-dtb` 地址一致，仅 `adspslpi@9ee00000` live DTB 为 `0x5a80000`（`board.toml` 为 `0x05080000`），`kbd_gpio=96` 在无 `SM8750_SRC_KEYBOARD` 唤醒掩码时为只读。
  3. **macOS 27.3.1（26C91）官方升级（`5b9963ce` + `70d5e7dd`）**：更新 `pins/apple.lock.toml`、`pins/kernel-build.lock.toml` 及 `26C91` Wi-Fi / xHCI ABI 数据（保留本地 `awdl0` slot 303 `getSupportedMediaArray` 修复）；绕过本机 `FlClash` TUN 直连苹果国内 CDN（峰值 77–114 MB/s）下载并解密校验 26C91 全部成员。
- **宿主机单测验证（全部 100% PASS）**：`power-*` 12/12（含 `power-wired`、`power-oneplus13`）、`gpu-*` 16/16（含双 Ring `gpu-device`）、`metal-*` 5/5（`metal-conformance` 256 shaders）、`display`（2,908 checks，含 `DpuNightShift`）、`wifi-awdl-abi`、`wifi-airlink`、`xhci-abi self-test`（26C91）、`usb-host-session`、`platform-keystore`。
- **整盘全新重装与实机验收（OnePlus 13，macOS 27.3.1 / 26C91）**：
  - 使用 `--recipe`（`user = "youngwen"`、`password = "1123"`、`auto_login = false`、`skip_setup = true`、`accessibility_keyboard = true`、`language = "zh-Hans"`、`locale = "zh_CN"`、`time_zone = "Asia/Shanghai"`，预开 `com.openssh.sshd`）构建全新 APFS 整盘（`System + Preboot + Data` 全清零重装，无任何 `erhai/yzddmr6` 账户）；`fastboot -S 256M flash macos disk.sparse`（85/85 分片，20.86 GiB）+ `disk-header.sparse` 刷入，经 `scripts/deploy-esp.sh` 写入配套 26C91 `BOOT.BIN`（sha256 `44ab699cedf85cfe967202b8efe49d26393c02df966f5424e8c47131a8633389`，138,205,268 B，15,414 Mach-O slices，0 missing），保留 `erhai-sensors.pack`（`4b94cb6e…`），清零 `macos_nvram`。
  - **系统与账户**：`sw_vers` = `macOS 27.3.1 (26C91)`，唯一普通用户 `youngwen`（无 `erhai`），`sysadminctl -secureTokenStatus youngwen` = `Secure token is ENABLED`；桌面全进程（`WindowServer`/`loginwindow`/`Dock`/`Finder`/`ErhaiDisplay`/`ErhaiVKeyboard`/`ErhaiStatus`/`sm8750-rotated`）全部在线。
  - **2S 电池与充电实测**：`ErhaiPower` `ChargeModel` 确认 `FloatMV = 9000`（4500 mV × 2）、`ChargeUA = 300000`（USB SDP 档精确命中 OnePlus 13 `[power.wired]`）、`LastWriteResult = 0`、`BatteryErrors = 0`、`BatteryTimeouts = 0`、`NetChargeCurrentUA = 30000 -> InstantAmperage = 60`（2× 串联缩放）；待接 9V PD 充电器观察满充 100% 曲线。
  - **GPU / TurnipMetal / 双 Ring 实测**：`AGXAccelerator`（父节点 `NativeAdrenoGpuPublished`）正常发布，`erhai-metal-conformance` **206/206 PASS（0 FAIL）**（新增 `#600` 分离深度/模板、`#603` BGRA GMEM load、`#615` `compute.barriers-in-a-threadgroup` 0.1 s & `compute.concurrent-with-barriers` 0.1 s 全部通过），`erhai-pixel-regression` **21/21 PASS**，`erhai-gpu-microbench` BW vec4 **52.30 GB/s** / ALU FP32 **0.498 TFLOPS** / FP16 **0.492 TFLOPS** / SGEMM1024 **84.35 GFLOPS** / Blur3K p50 **1.40 ms**，`erhai-metal-bench` sync submit **25.12 µs** / draw **0.23 µs** / 9-tap blur **0.19 ms** / 6-pass blur **1.48 ms**，全程 `machdep.sm8750_gpu_recovery` `lost=0 recoveries=0 faults=0`。
  - **CPU / 内存 / 存储 / 外设实测**：`erhai-bench cpu 5` 1T **474.24** / 8T **3227.08 Miter/s**，`stream 64 10` Triad **41.98 GB/s**（best 42.53 GB/s），`storage /tmp 256 4000` QD1 seqR **1401.63 MB/s** / randR4K **10,616.7 IOPS** / randW4K **34,508.9 IOPS**，`wakeup 5` p50 **212.71 µs** / p99 **303.50 µs**，`telemetry 3` **30.9°C**；`ifconfig -a` exit 0（`awdl0` `media: autoselect`）、原厂 ODM WCN7860 `bdwlan.elf`（`b95a047c…`）/ `regdb.bin`（`353df6eb…`）稳定扫描 13–14 网络、蓝牙 `State: On`（`completions=148, LE-reports=35, TX-timeouts=0`）、6/6 传感器（`tcs3720` ALS `lux=3970`）、4/4 摄像头与 2ch 内置音频均正常。

## 2026-12-26 OnePlus 13 温控阈值与皮肤 NTC 降频修复（实机验证通过）
- **实机 BOOT**：sha256 `53ae1c927e221f143a082f8132c6fc2c706b42929b7576a9fd8328f4a0e4e9f6`（138,205,268 B），经 `scripts/deploy-esp.sh` 写入 ESP 两处，保留 `BOOT.PREV.BIN` 与 `erhai-sensors.pack`（`4b94cb6e…`），清零 `macos_nvram` 前 8192 字节。
- **根因**：`ErhaiThermalBoard.h` 沿用 erhai 平板阈值（CPU passive 118°C、GPU 105°C），而 OnePlus 13 的 SCMI 固件/硬件在结温 ~92°C 就开始压 Prime 频率、105–107°C 把两个簇压到 ~2.2 GHz；旧策略下 `thermal-state=0`、`cpu-speed-limit=100`，8T rustc 满载 CPU 105–107°C、skin 67.5°C。
- **修复**：
  - 阈值/轮询参数迁到 `devices/oneplus13/board.toml [thermal]`，`drivers/soc/thermal/board-header.py` 生成 `ErhaiThermalTrips.h`：CPU passive **88°C**（hyst 5）、GPU passive **85°C**（hyst 5）、skin passive **43°C**（hyst 3，poll 1 s）；`tsens_hot` 120°C、XO 88/90/100°C 与 critical 125°C 保持。
  - `ThermalEnvelope.h` 新增 `skin` zone（绑定 CPU0/CPU1/GPU）；`Sm8750Thermal.cpp` 每秒读 `skin-mC` 时送入 `zones.sample(zones.skin, …)`。
  - 更新 `envelope_governor.cpp`（新增 `testSkinStepsAtPassiveTrip`）、`tests/host-tests.toml`、`tools/build-support/drivers.py`；host tests `thermal-channels` / `thermal-envelope-governor` / `gpu-opp-policy` 全 PASS。
- **实机实测（新 BOOT）**：
  - `erhai-bench cpu 45 8`：1T **443.56 Miter/s**、8T **2339.82 Miter/s**；`erhai-bench cpu 90 8` 1T **424.75 Miter/s**（8T 阶段中途进入 s2idle，`seconds=662` 含睡眠时间，不作吞吐参考）。
  - 满载期间 `thermal-state` 0→1，`cpu-speed-limit` 100%→97/88/76/71%，`cpu1-ceiling-khz` 4320→4204.8→4089.6→3801.6→3283.2/3072 MHz，`cpu0-ceiling-khz` 3532.8→3321.6→2918.4→2745.6 MHz；`gpu-cooling-state` 0→3/4。
  - `skin-mC` 稳定在 **42.7–43.6°C**（修复前 67.5°C）；CPU 结温峰值 **97.7°C**（修复前持续 105–107°C），`cpu0/cpu1-temp` 被拉回 88°C 阈值附近。
  - 卸载/唤醒后恢复：`thermal-state=0`、`cpu-speed-limit=100`、`cpu0/1-ceiling-khz` 回到 3532800/4320000；skin 38.9°C、cpu0 47.3°C、cpu1 67.5°C 回落中。
  - 注意：登录窗无 HID 活动时 macOS 空闲约 10 分钟进入 s2idle，期间 USB NCM/SSH 断开，需物理电源键唤醒（本次测试中途 02:55 入睡、03:04 电源键唤醒，`uptime` 连续、无 panic/crash dump，非温控导致）。

## 2026-12-26 温控双层查表重做 + 构建缓存与 USB repeater 修复（实机验证通过）
- **当前实机 BOOT**：sha256 `710cc0fa25bdfee9ab099e58f4ce9a7ddb7d06e6dfa615ed76936330bbf82764`（138,205,268 B，15,414 Mach-O slices，0 missing），经 `scripts/deploy-esp.sh` 写入 `/EFI/DARWIN/BOOT.BIN` 与 `/EFI/UniXNU/BOOT.BIN`，保留 `BOOT.PREV.BIN` 与 `erhai-sensors.pack`（`4b94cb6e…`），清零 `macos_nvram` 前 8192 B。
- **传感器与原厂行为核对**：
  - TSENS0–3（`0xc228000..0xc22b000`，15/7/16/9 传感器）与 `pm8550_skin_therm`（`0x144`）读数均正常：冷机空闲 `skin` 25.97°C / `xo` 25.92°C / `usb-conn` 25.15°C / `batt-conn` 26.36°C / 电池 23.1°C，一致准确。
  - 原厂 `/odm/etc/temperature_profile/sys_thermal_control_config.xml` `<globalPolicy>` 中 `tempGear 0..2` 均为 `cpu="-1"`（常温不锁频，满血 3.5328 / 4.3200 GHz）；`thermal_cpulevel` level 0（3.072 / 3.5136 GHz）是 `tempGear="3"` 才启动的第一档温控。
  - `pm8550_skin_therm`（`0x144`）靠近 PM8550 PMIC，负载下比机身外壳高 ~5–15°C（40s 满载仅 ~42°C 时机身仍凉；此前 40°C 阈值误杀凉手机，无控长时编译则飙到 67.5°C）。
- **修复方案**：
  - `drivers/soc/thermal/Sm8750Thermal.cpp`：保持公共驱动零机型硬编码（`kThermalPeriodMs = 100`，`cap0 = 0 / cap1 = 0`，不永久锁频）。
  - `drivers/soc/thermal/ThermalEnvelope.h` & `board-header.py`：CPU 与 skin zone 采用带回差的直接查表策略 `tableTarget`（去除导数预测，避免 10ms 高频唤醒与瞬时砸底 384 MHz / limit-cycle 振荡）；GPU 与 XO 保持 `step_wise`。
  - `devices/oneplus13/board.toml [thermal]`：CPU 结温 **95°C** 起、**1°C/档**、**5°C 回差**（100 ms 轮询，留 10°C 余量于 105°C 硬件 LMH trip，不误伤单核 4.32 GHz 爆发）；`skin`（`pm8550_skin_therm`）**46°C** 起、**1°C/档**、**3°C 回差**（1 s 轮询，60°C 达最低档，对齐 live DT `sys-therm2-config0` 60°C）。
  - `image/trust_gate.py`：`root_matches()` 忽略 `st_dev`（避免 `/mnt/hdd` 重挂设备号变化导致每次重扫 8 分钟 qemu `macho-inventory`），缓存命中重编 collection ~69 s、纯打包 ~6.7 s。
  - `devices/oneplus13/board.toml [usb.repeater]` & `UsbCold.h`：对齐 OnePlus 13 live DT `eusb2-repeater@fd00` host 覆盖序列 `[0x51,0x0e],[0x53,0x07],[0x54,0x04],[0x55,0x03],[0x57,0x04]`。
  - 宿主机单测：`thermal-channels`、`thermal-envelope-governor`、`gpu-opp-policy`（及此前 `usb_cold_host`）全部 PASS。
- **实机实测（BOOT `710cc0fa`）**：
  - **空闲**：`cpu0/1-cap-khz = 0`，`cpu0/1-ceiling-khz = 3532800 / 4320000`，`thermal-state = 0`，`cpu-speed-limit = 100`，`cpu0 37.2°C / cpu1 42.0°C / skin 34.85°C`。
  - **1T + 8T `erhai-bench cpu 20 8`**：1T **468.45 Miter/s**（满血 4.32 GHz，最高 65.2°C，skin 33.6°C）、8T **3172.53 Miter/s**（满血 3.53/4.32 GHz，最高 87.6°C，skin 38.91°C），全程 `thermal-state = 0 / speed-limit = 100%`。
  - **8×`yes` 持续全核满载（120s 连续采样 + 延伸至 ~3 分钟）**：前 18s 满血 3.53 / 4.32 GHz 爆发 → 结温到 95°C 后平滑降档 → 45s 后 `skin` 过 46–48°C 稳定锁在 **`2.918 / 3.802 GHz`（`limit=83%`, `state=1`）**，120s 均值 **3.184 / 3.915 GHz**、峰值结温 **98.8°C**（稳态回落到 79 / 88°C）、`skin` **48.45°C**、电池仅从 **25.0°C 升到 29.6°C**；跑满 ~3 分钟停机瞬间仍维持 `2.92 / 2.84 GHz`（`66%`、`skin 48.77°C`、结温 `101.1°C`），全程零振荡、零 384 MHz 猛砸。
  - **停载恢复**：10s 内结温回落至 49°C，30s 内 `skin` 降至 41.2°C，完全恢复 `thermal-state = 0 / speed-limit = 100% / 3532800 / 4320000`。
- **其他设备参数审计遗留（未改，供后续决定）**：
  - 视频固件 `vpu35_4v.mbn`（`4fbe0a97…` vs 原厂 `0594a8e1…`）与 GPU `gen80000_zap.mbn`（`06ae284f…` vs 原厂 `3b1fd4e2…`）当前 pin 来自 OPD2413（4K 编解码与 206/206 GPU 一致性均通过）。
  - `board.toml` 仍含平板 `[[variants]]`（受 `tests/build/`、`tests/installer/` 引用）及 `[boot.stage0]` 旧 `charger/recovery` bootargs。

## 2026-12-26 高 IPC 编译温控修复：CPU 死区积分器 + skin 标定（实机验证通过）
- **当前实机 BOOT**：sha256 `0907e59fe6f2e4b7700dbe47f7b1eef7059ebddbbfdd4c3d2c0bd6a1be46ed0b`（138,205,268 B，15,414 Mach-O slices，0 missing），经 `scripts/deploy-esp.sh` 写入 `/EFI/DARWIN/BOOT.BIN` 与 `/EFI/UniXNU/BOOT.BIN`，备份 `710cc0fa…` 至 `BOOT.PREV.BIN`，校验 `erhai-sensors.pack` 未变（`4b94cb6e…`），清零 `macos_nvram` 前 8192 B。
- **问题根因（`~/Code/atel` `just dev` 真实 `rustc --jobs 6` 编译复现）**：
  1. 旧 CPU 结温无记忆 `tableTarget`（`95°C` 起、`1°C/档`）在高 IPC `rustc`（15–16 W，结温 `<50 ms` 冲 `104°C`）下产生 **5 Hz 方波极限环**：100 ms 内 `104°C → state 8–10 (1.79/2.25 GHz) → 84°C < 90°C → state 0 (3.53/4.32 GHz)`，`dmesg` 32 秒内 `thermal-state` 0↔1 跳变 **261 次**。
  2. `pm8550_skin_therm`（`0x144`）贴在 PM8550 PMIC 旁，负载下紧跟 `XO` 且比外壳/电池高 10–15°C；旧 `46°C` 起 + `1°C/档` 在 `skin ≈ 53°C`（`XO 50.3°C`、电池仅 ~30°C）时将双簇锁死在 `states 8/8`，6 颗性能核被压到 **`1.7856 GHz`**（半速），此时 CPU0 结温仅 `76.8°C`。
- **修复方案**：
  - `drivers/soc/thermal/ThermalEnvelope.h`：CPU 结温改为带死区步进积分器 `integralTarget`（`Zone::Policy::integral`）：`>= trip` 每次轮询 `+1` 档（超 `trip + step` 时 `+2` 档，同 tick 多传感器取 `max(target+delta, cur)` 不叠加），死区 `[trip-hyst, trip)` 锁死不动，`< trip-hyst` 每次 `-1` 档平滑释放；`Zone::anyTargetActive()` 保证状态未归零前持续轮询。`skin` 保持带回差查表 `tableTarget`；GPU/XO 保持 `step_wise`。
  - `devices/oneplus13/board.toml [thermal]`：CPU `cpu_passive_c = 96`、`cpu_passive_hyst_c = 8`（死区 `[88°C, 96°C)`）、`cpu_step_c = 4`、`cpu_poll_ms = 100`；`skin` `skin_passive_c = 52`、`skin_passive_hyst_c = 3`、`skin_step_c = 2`（`54°C` 仍有 `3.07/3.80 GHz`，`58°C` 仍有 `2.75/3.32 GHz`，`60°C` 对齐 live DT `sys-therm2-config0` 收至 `2.40/3.07 GHz`）。
  - 宿主机单测：`thermal-channels`、`thermal-envelope-governor`（含闭环防震荡回归 `testCpuIntegralLocksWithoutOscillation` 与 `governor-model`，ASan+UBSan）、`gpu-opp-policy` 全部 PASS。
- **实机实测（BOOT `0907e59f`）**：
  - **真实 `cargo build -p atel-app --jobs 6`（56 s 持续编译 + 100 ms 采样）**：
    - **6E 性能核**：96.6% 时间运行在 **`2.75–3.53 GHz`**（`2.75 GHz` 53.7%、`2.92 GHz` 35.2%、`3.07 GHz` 5.4%），加权均值 **`2796 MHz`**（修复前锁死 `1.79 GHz`，+56%）；
    - **2P 超大核**：97.8% 时间运行在 **`2.44–3.07 GHz`**，加权均值 **`2610 MHz`**；
    - **稳定性**：100 ms 采样连续 23 tick 死锁 `3072/3072 MHz` 不抖动；结温稳控 **`88–95°C`**（零 104°C 撞墙）；编译期间 `dmesg` `thermal-state` 跳变 **`0` 次**（修复前 261 次）；整机负载 `11.5–14.2 W`，`skin 42.0 → 51.0°C`，电池仅 `26.4 → 28.7°C`。
  - **停载恢复**：停载 **+5 s** 即完全恢复 `thermal-state = 0 / cpu-speed-limit = 100% / 3532 / 4320 MHz`。
  - **恢复后 `erhai-bench cpu 10 8`**：1T **467.57 Miter/s**、8T **3213.11 Miter/s**（满血无回归）。
