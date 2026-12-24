# OnePlus 13 原生 macOS 27 驱动清单

> 目标：按参考项目 `onepluspad-2pro-macos` 的完整功能表逐项移植，不靠改菜单/反复试启动。
>
> 文档位置在仓库外，不把镜像或大文件放进 git。
>
> 清单来源：参考项目 `docs/ARCHITECTURE.md` + `https://apple.sqlsec.com/#hardware`（只取功能条目与验收方向，**不采用**其 Yoga Slim 7x / X1E-78-100 机型参数；硬件与验收条件按 OnePlus 13 / SM8750 实际情况适配）。

## 当前状态

- 设备：OnePlus 13 CN，PJZ110 / dodge，SM8750，16 GB + 512 GB
- 系统：macOS 27.3（26C62），当前 active slot **A**
- 启动：`boot_a` 为 A 版 Stage 0/UEFI；`boot_b` 只作 RAM 安装器/回退
- 账户：`youngwen` / 密码 `1123`；主目录 `/Users/youngwen`
- 远程：USB NCM + SSH，macOS 侧主机名 `youngwen`
- 仓库：`/home/youngwen/Desktop/op13-macos27/oneplus13-macos`，分支 `dodge-macos27`
- 构建输出：`/mnt/hdd/op13-macos27/opd-build-src`

## 已完成并验证

- [x] UFS/APFS、`macos` 系统盘启动
- [x] AA569 面板显示、GOP framebuffer、zero-copy `&BGA` DPU plane-0 无损翻转（`native-gop-display-flip-lossless=1`）、DCS 0x51 背光（3–4 us，专用 `DcsIo` 无竞态）
- [x] S3910 触控（`ErhaiTouch`）：TLMM GPIO162 硬件中断（`TouchIrqLive=Yes`）、共享 RPMh/SPMI/GCC 锁、CPU/GPU input boost、异步初始化与 SPI 自动恢复
- [x] USB DWC3 NCM + `/dev/ttyACM0` 调试控制台
- [x] `sm8750-rotated` 手动安装；支持 0/90/270 旋转，raw-touch BOOT 后在 0° 下普通 UI / 虚拟键盘正常（用户已确认）
- [x] 启动 `Not Found` 根因定位：boot guard 计数 + 缺 `BOOT.PREV.BIN`；已通过清零 `macos_nvram` 解决
- [x] S3910 raw direct-touch（当前桌面 `BOOT.BIN` `a2dde893…` 已写入并启动）；显示 0° 时普通 UI / 虚拟键盘均正常（用户已确认全部正常）
- [x] 蓝牙修复并验证（2026-12-23）：增加 PMK8550 GPIO3 32 kHz sleep clock（PPID 0x0ba, source 2）与 RPMH RF_CLK1（`rfclka1` 0x45000 +4）投票；ROM 返回 product 0x21 / SoC 0x40210200 / patch 0x6d58；HCI 运行 3.2 Mbaud；`ioreg` 为 `up step 412`，`system_profiler` Bluetooth State On，H4 RX 749 bytes
- [x] AW88461 双功放（I2C 0x34/0x35，reset TLMM 2/164）移植并验证（2026-12-23）：加载 OnePlus OEM Music 寄存器表，`PlaybackAmplifiers = ready`；`afplay` 触发播放图 2 功放 running（固定硬件衰减 320，约 30.1 dB），178 periods，graph closed error 0
- [x] 登录/锁屏 Accessibility Keyboard 修复（2026-12-23）：子代理确认真实原因为 stock `AccessibilityEvents` 在 `BackBoard` 旋转前消费 raw direct-touch，且旧 `BOOT.BIN` 的 project image 仍打包旧 `sm8750-rotated`（`00b7c00a…`）。重建 project image 后 `/opt/erhai/libexec/sm8750-rotated` 为 `59de4653…`，登录窗口日志 `landscape hold on` + `rotate 270 -> 0 degrees` + `display 0x1 shows 0 degrees`；`ErhaiTouchNativePublished=Yes`
- [x] Aqua 270° 原生虚拟键盘（2026-12-23）：移植上游 PR #373 Aqua-only `0b9a0fcd` 为 `ErhaiVKeyboard`（`userland/vkeyboard/`，AppKit post-BackBoard `NSTouch` + `IOHIDUserDevice`），`userland/osk` 改为 disabled diagnostics；`/Applications/ErhaiVKeyboard.app -> /opt/erhai/Applications/ErhaiVKeyboard.app` 和 `System/Library/LaunchAgents/org.erhai.vkeyboard.plist` 已进 project image，trust cache 0 missing；当前用户 `youngwen` 的 stock OSK 偏好已设 false，登录窗保留 stock OSK。提交 `432df75d`；已用临时 kcpassword/autoLoginUser 登录 Aqua 验证：`ErhaiVKeyboard` 进程以 `youngwen` 启动（pid 1017），无 `Assistive Control`，日志 `ErhaiVKeyboard: focus role=AXGroup editable=0`，临时自动登录已清理；打开 TextEdit 后日志立即变为 `focus role=AXTextArea editable=1`，验证可编辑焦点自动唤出逻辑；实际手指点按待用户确认
- [x] 传感器部分可用（2026-12-23）：ESP 已放 `erhai-sensors.pack`（751,896 B，sha256 `4b94cb6e…`，Klozz OnePlus 13 stock vendor/odm 配置 + phone persist registry + `chre_qsh_shim.so`）。`ioreg` 显示 accel/gyro = `bmi26x`、mag = `ak0991x`、proximity = `tcs3720` 均 `found 1`，accel 以 10 Hz streaming 给 `sm8750-rotated`；`ambient_light` 也已 `found 1: tcs3720. (oplus.), available 1, on change, rates 0-0 Hz`。OnePlus stock `odm/etc/sensor/sensor_config.json` 主动关闭标准 `android.sensor.light`（`module=module_ignore / mode=no_aftersale`），真实环境光是自定义 `qti.sensor.wise_rgb`（type 33171028，module `tcs3720`，带 BOE 亮度泄漏/RGB 校准）；已把 `SensorsClient` 的 `SC_LIGHT` 查询改为 SNS `wise_rgb`（提交 `f52184ea`），并把 13-float 记录中的 lux 取 `data[1]`（`SensorsStream.c`，提交 `f321f4d1`；BOOT `9f5a6145…`）；`sm8750-sensors-lux=5300` 实时变化，`sm8750-sensors-light-consumer=Yes`，`corebrightnessd` 持有 `ErhaiBacklight`（`backlight-control=Yes`、`erhai-backlight-request=95`、`errors=0`、`erhai-swap-brightness-count=124`），自动亮度链路已通；系统“自动调节亮度”开关与实际亮度曲线待验证

## 关键状态

- 新 `BOOT.BIN`：`/mnt/hdd/op13-macos27/opd-build-src/BOOT.BIN`
  - 当前 ESP 已写入（clean desktop，优化版）：sha256 `d199bc03846bc3d1e6bde0c0edaa6457541808d41feb55b4fa462888a88b9b4a`（168,175,460 B；去除 `-v` 后 `WindowServer` 从 127 s 降至 **41 s**、USB NCM 16.1 s 就绪、稳态 USB/WiFi 日志刷屏归零；禁用无硬件的 keyboard/pen-charger/SC8547A/lid；Touch GPIO162 IRQ + Audio GPIO2 EGPIO + Thermal `batt_con` `0x744` + DPU 无损翻转 + DCS 3–4 us + 相机双摄 probe 全部实机验证通过）
  - 历史备份保留于 `diag/`（`9d72729a…`、`655ceb03…` 等）
  - 上一版：`49702b5f…`（diagnostic sensor retry kernel）、`2ef43b8b…`（vkeyboard project + PR511）
- 旧/当前系统启动：`boot_a` A 版目标；`boot_b` RAM 安装器，只用于更新/恢复
- 驱动更新不需要重装 macOS：重建 `BOOT.BIN` 后写回 `macos_esp/EFI/DARWIN/BOOT.BIN`；但 macOS 运行态看不到 ESP，必须经 RAM 安装器写入
- `sm8750-rotated` 已由 project image 提供到 `/opt/erhai/libexec`（`59de4653…`）；`ErhaiVKeyboard` 在 `/opt/erhai/Applications/ErhaiVKeyboard.app`
- `desktop/volumes/disk.img` 从 product cache 复用；`scratch-project.img` sha256 `681aa78a…`，`graphics.trustcache` sha256 `5291efc2…`；scratch-disk seed 未含新 vkeyboard Data symlink，但 project-links 在运行态创建 `/Applications/ErhaiVKeyboard.app` 成功

## 完整硬件/功能清单（参考项目 + apple.sqlsec.com 硬件清单）

### 计算、图形与媒体

| 项目 | 参考实现 / OnePlus 13 要点 | 当前状态 | 下一步 / 验收 |
|---|---|---|---|
| Oryon CPU / 调频 | `drivers/common/`, `drivers/soc/thermal/`；SM8750 8 核 Oryon（2 prime + 6 performance），按簇调频、负载提频与过热降频 | `sysctl` 已识别 `hw.perflevel0` Performance 2 核 + `hw.perflevel1` Efficiency 6 核，`hw.cpufrequency=3.5328 GHz`，`hw.ncpu=8`；`pmset -g therm` 显示 Thermal Warning Level=0、CPU_Speed_Limit=100、CPU_Available_CPUs=8；`thermalmonitord` 有 Power Status 上报。未做持续负载/频率曲线 | 用 `powermetrics`/持续负载记录各簇频率、温度、降频与 CPU idle；验证热控限频 |
| Adreno GPU / Metal | `drivers/soc/gpu/`, `userland/turnip/`, `userland/metal/`；Adreno 830 原生 Metal/OpenCL 加速桌面合成 | 驱动已加载：`ioreg` 有 `AGXAccelerator`（`MetalPluginClassName=NativeAdrenoMetalDevice`、`CFBundleIdentifier=org.erhai.driver.Sm8750Gpu`，`IOMatchedAtBoot=Yes`）；`osascript` Metal 查询返回 `Turnip Adreno (TM) 830 (raytracing disabled)`；`system_profiler` 显示 `Snapdragon 8 Elite`/8 核。尚未做 Metal 基准与挂起恢复 | 跑 Metal/OpenCL 基准、桌面合成/多窗口 120 Hz 实测、GPU 频率/显存与挂起恢复；记录帧率与温度 |
| 桌面流畅度 | WindowServer / compositor / display link；目标 120 Hz 拖窗与多窗口 | 未测量；当前显示走 NativeGopDisplay boot framebuffer 路径 | 拖窗、多窗口、Safari 滚动测 FPS；修好 DPU command-mode flip 后复核 120 Hz 流畅度 |
| 4K 视频硬加速 | `drivers/soc/video/`, `userland/`；H.264/HEVC 硬编解码，10-bit HEVC、VP9、AV1 硬解 | `Sm8750Video` 已 `IOMatchedAtBoot=Yes`（`sm8750-video=6`）；实机 `avconvert` 将 4K H.264 样片转 HEVC 成功（`error:0`，约 3.5 s，输出 2.3 MB）；`VTDecoderXPCServ` 打开 `Sm8750Video` 用户客户端，证明 VideoToolbox 走 SM8750 视频核心。10-bit/VP9/AV1/多路尚未逐项验证 | 用 10-bit HEVC、VP9、AV1、4K 多路样片验收；记录硬件解码/编码占用与功耗 |
| Hexagon NPU | `drivers/soc/npu/`, CDSP / FastRPC；SM8750 Hexagon NPU（live DT 有 `cdsp_region`、`qcom,smp2p-cdsp`） | 未移植 | 补 CDSP/NPU 驱动、固件与用户态接口；跑推理/超分/人脸等测试并记录延迟 |
| Metal 与 NPU 协同 | NPU offload 与 Metal 同任务并行调度 | 未移植，依赖 GPU + NPU | GPU/NPU 就绪后切换协同开关做 A/B 基准，确认并行解码/推理与性能提升 |
| 低电量 / 温控 | `drivers/common/policy/`, `drivers/soc/thermal/`, `drivers/soc/gpu/`；Sm8750Policy/Thermal/GPU 限频 | 未移植 | 补低电量策略、热区/降频与 GPU 限频；高负载与充电时验证温控行为 |

### 显示、触控与输入

| 项目 | 参考实现 / OnePlus 13 要点 | 当前状态 | 下一步 / 验收 |
|---|---|---|---|
| OLED 显示与环境光 | AA569 1440×3168 120 Hz 10-bit 面板；HiDPI 多档、自动亮度、原彩显示 | 显示/GOP framebuffer/DCS 0x51 背光可用；自动亮度/原彩/10-bit 校验未完成（真实 ALS 是 `qti.sensor.wise_rgb` type 33171028 自定义传感器，标准 `android.sensor.light` 已被 OnePlus 关闭） | 接 ALS 与调光曲线，验证自动亮度、原彩显示、HiDPI 各档与系统信息面板参数/10-bit 模式 |
| DPU / 扫描与翻转 | `drivers/soc/display/`；4-LM DPU、PCC、硬件光标、command-mode 扫描/翻转 | 已修复并验证（2026-12-23）：command-mode path 默认启用（`sm8750-dpu-command=1`），不写 `CTL_START`，沿用 bootloader 的 command-mode frame loop + `CTL_FLUSH` 等待；开发 BOOT 日志 `flip 1..8` 全部 ~11 ms latched、0 refused；clean BOOT `dabf7b43…` SSH `sm8750-dpu-b1b="step 4 serving"`，`latch-timeouts=0/late-latches=0/underruns=0/refused-stores=0`；提交 `988d1c82`；display host tests `2910 checks, 0 failures` | 验证连续高帧率桌面/视频翻转、PCC 与硬件光标/多平面；当前 flips 已由 DPU 承担 |
| 外接显示器 | USB-C DP Alt Mode / 转 HDMI 扩展坞输出（扩展/镜像/热插拔，INTF_0 独立管线） | 已完成全栈实现与主机测试，实机已就绪（2026-12-24，BOOT `4b06b0e7…`）：`ErhaiPower` USB-C 仲裁器 + `Sm8750Dpu` INTF_0 外屏扫描（`0x24000000` SMMU）+ `NativeGopDisplayPhysicalDp` 可移除第二显示头（`DisplayPortCount=2`）+ `Sm8750Dp`（WCD9395 USBSS、QMP 8-bit 字节复制适配、RBR–HBR3、DP-to-HDMI `DFP_PRESENT`/`SINK_COUNT`/`IRQ_HPD`、`I2C_DEFER` EDID、Pin D 2-lane 带宽降档与 USB2/网口共存）；6 组 ASAN/UBSAN 主机测试全过，实机 `dp waiting/3`、`host waiting/2`、内屏 0 回归 | 插入实体 USB-C 扩展坞（HDMI/DP 显示器 + 网线）验证实机热插拔、外屏分辨率与有线网共存 |
| 一线通触控显示器 | 单根 USB-C 同时传 DP + USB 数据 + 触控 | 未验证 | 接 USB-C 触控屏验证画面/触控/USB 同线、触控只作用外屏、最多 10 点 |
| 内置触屏 / OSK | `devices/oneplus13/drivers/touch/`, `userland/osk/`, `userland/vkeyboard/`；Synaptics S3910 HBP，1440×3168，最多 10 点 | S3910 raw direct-touch 可用；登录窗由 PR #511 强制 0°（日志已确认）；Aqua 已装 `ErhaiVKeyboard` 原生旋转键盘（PR #373 `0b9a0fcd`），当前用户 stock OSK 已关闭 | 登录 Aqua 后确认 `ErhaiVKeyboard` 进程/弹窗与 270° 点按；实测双指缩放/多指手势与笔/手套模式 |
| 主动笔 | `devices/oneplus13/drivers/touch/`, `userland/stylus/`；S3910 笔协议 | 未移植；需确认 OnePlus 13 是否支持主动笔 | 确认硬件/协议后补笔事件、压感、侧键与悬浮；无硬件则标 N/A |
| 键盘 | `devices/oneplus13/drivers/keyboard/`, HID；硬件中断优化按键、功能键/macOS 组合键、背光 | OnePlus 13 无内置键盘；外接 USB/蓝牙 HID 未完整验收 | 验证外接键盘按键响应、功能键/组合键与背光（若有）；无内置键盘记形态不适用 |
| 触控板 | `devices/oneplus13/drivers/keyboard/`, HID；轻触/按压点击、双指滚动、捏合缩放、多指手势 | OnePlus 13 无内置触控板；参考项目为 OPD 键盘盖触控板 | 如接入外接触控板/键盘盖，验证点击/滚动/缩放/多指；否则标 N/A |
| 灵动岛 / 菜单栏 | macOS 27 系统 UI 项：隔空投送/屏幕共享按需唤出灵动岛，菜单栏高度可选 45→35 pt | 非硬件驱动；未核对 | 随显示与连续互通功能就绪后核对系统 UI 行为，不阻塞驱动移植 |

### 音频、相机与传感器

| 项目 | 参考实现 / OnePlus 13 要点 | 当前状态 | 下一步 / 验收 |
|---|---|---|---|
| 内置扬声器与麦克风 | `drivers/soc/adsp/`, `audio/`, `audio-output/`, `audio-input/`；OnePlus 13 为 `i2c@990000` 上 2× AW88461（PID 0x2308）@0x34/@0x35（sound-channel 0/1，reset TLMM 2/164）+ WCD9390 | 已移植 AW88461 驱动：OEM Music 表加载成功，`PlaybackAmplifiers = ready`；`afplay` 返回 0，播放图 2 功放 running（固定衰减 320 ≈30.1 dB），178 periods、graph closed error 0；`system_profiler SPAudioDataType` 实测默认输入=OnePlus `Internal Microphone` 2ch/48kHz，默认输出=OnePlus `Internal Speakers` 2ch/48kHz，均 `Transport: Built-in`。未做人耳听感/实际麦克风录音 | 验证实际外放听感/音量与静音键、麦克风录音、耳机切换；接入扬声器保护/校准（当前无 DSP 保护，仅固定衰减） |
| 内置摄像头 | `drivers/soc/camera/`, `userland/camera/`；OnePlus 13 live DT 有 `cam-sensor0..3`（前后多摄）、EEPROM/actuator/PHY 与 flash；实际：主摄 LYT-808、超广角 S5KJN5、潜望 OV64B40、前摄 IMX615 | **前摄 IMX615 + 主摄 LYT-808 已打通并实测：** 前摄 `SmartSensImx615.h`、0x10/19.2MHz/PM8010M ldom5/1/3，`erhai-camera --front` 返回 0、PNG 1640x1232；主摄 `SmartSensLyt808.h`、0x1A/24MHz/PM8550VE GPIO5 reset+GPIO7 VANA、3-lane C-PHY（stock SM8750 CSIPHY 2.3.0 表），`erhai-camera --rear` 返回 0、PNG 2048x1536；提交 `e83adc9f`/`90e932b7`，clean BOOT `9d72729a…`。超广角/潜望未移植；`camera_host` 旧测试 20 项需更新 | 继续主摄 LYT-808（dodgemain 模块无 0x136 EXCK，需确认 LYT808 init/mode 方案）与 S5KJN5/OV64B40；先 probe/chip ID，再单帧 RAW/ISP/CMIO 验证；清理 camera_host 前摄几何断言 |
| 手电筒 | `drivers/soc/camera/`, `userland/torch/`；flash LED 驱动 | 已验证（2026-12-23）：OnePlus live DT flash 为 PM8550 SID1 `0xee00` `qcom,qti-pm8350c-flash-led`，与 `Sm8750Torch` 板参完全一致；`sm8750-torch=2` 已加载，`ioreg` survey `4ch rev 01 off; APID 617 owner EE 0; writable`；`sudo erhai-torch on 100 3` 成功 22 writes/22 read back、enables `80 0f`、status 0，3 s 定时自动 off（6 writes/read back）；实际 LED 发光可由用户目视复核 | 验证默认亮度/温控降档；相机传感器本体与 ISP/CSI 仍待移植（见上） |
| 照片与 Color LCD | Photos 缩略图修复与 Color LCD/Display P3 色彩描述文件 | 未验证；AA569 使用 Display P3 校准数据 | 保留 Color LCD/Display P3 描述文件，验证照片 App「所有照片/月/年」缩略图与色彩显示 |
| 传感器 pack | `drivers/soc/sensors/`, `userland/`；ALS/距离/加速度/陀螺/磁力（含自动亮度、旋转） | pack 已装 ESP（`4b94cb6e…`，stock OnePlus ODM/vendor 配置 + persist registry + `chre_qsh_shim.so`）；`ioreg`：accel/gyro=`bmi26x found 1`、mag=`ak0991x found 1`、proximity=`tcs3720 found 1`、`ambient_light=tcs3720 found 1`，accel 10 Hz streaming，`sm8750-rotated` 已消费 accel；registry readiness gate 已提交 `89d2fa8a`；wise_rgb SUID 查询已提交 `f52184ea`（clean BOOT `a4d18944…`） | 解析/验证 wise_rgb lux 曲线与 CoreBrightness 自动亮度开关；旋转已由 accel 验证；清理并提交传感器源码改动 |

### 无线、连接与连续互通

| 项目 | 参考实现 / OnePlus 13 要点 | 当前状态 | 下一步 / 验收 |
|---|---|---|---|
| Wi‑Fi | `drivers/soc/wifi/`, `userland/wifi-services/`；WCN7860，WPA2/WPA3、菜单栏选网、开机自动重连 | 驱动已加载并实测扫描：`system_profiler SPAirPortDataType` 显示 Card Type `Qualcomm WCN7860`、Firmware `Sm8750Wifi 1.0`、PHY `802.11 a/b/g/n/ac/ax`，`en0` 状态 `Not Associated`，已扫描到 10 个网络（含 5GHz）；`Sm8750Wifi80211` 日志持续服务 `airportd`。尚未连上 AP | 用已保存/手动凭据连接 WPA2/WPA3，验证 DHCP、断线重连、吞吐；确认是否替换 OPD C.34 `bdwlan/regdb` |
| 蓝牙 | `drivers/soc/bluetooth/`, `userland/bt-probe/`；WCN7860 BT，HCI 3.2 Mbaud | 已修复并验证（2026-12-23）：PMK8550 GPIO3 32 kHz sleep clock（PPID 0x0ba, source 2）+ RPMH `rfclka1` 0x45000 +4 投票；`ioreg` `up step 412`，`system_profiler` State On，H4 RX 749 bytes | 测 LE 扫描/配对、蓝牙鼠标、蓝牙耳机音乐；耳机通话与休眠恢复继续验证 |
| 隔空投送 / AirDrop | AWDL + Wi‑Fi/BT 连续互通；与 Mac 双向收发文件、高速传输 | 未移植/未验证 | 补 AWDL 驱动与 AirDrop 服务，验证双向收发与传输速率 |
| 屏幕共享高性能模式 | 屏幕共享 + HEVC 硬件编解码；Apple 芯片 Mac 查看本机桌面 | 未验证，依赖视频硬编/硬解与稳定 Wi‑Fi | 视频硬件加速就绪后验证 HEVC 硬编/远端解码、画面延迟与性能模式 |
| iPhone 镜像 | macOS 连续互通：在 OnePlus 13 的 macOS 上查看/操作 iPhone | 待验证 | Wi‑Fi/BT 稳定后验证配对、显示与操作 iPhone |
| iPad 随航 / Sidecar | macOS 连续互通：iPad 作为第二屏幕 | 待验证 | 验证有线/无线 Sidecar 扩展与触控输入 |
| 接力 / Handoff | macOS 连续互通：文档/网页跨设备继续 | 待验证 | Wi‑Fi/BT/AWDL 就绪后验证 Handoff |
| USB 2.0 / 3.x 外设 | `drivers/soc/usb/`；DWC3 host/device 角色、NCM、USB Hub、有线网卡（RTL8153/ASIX/CDC-ECM/NCM） | NCM + 调试 ACM 可用；`Sm8750UsbHost`（`handoff=6`、`a2=1`）已接入 `Sm8750UsbComboLease` 与 `ErhaiPower` 仲裁器，`Sm8750UsbHostStackA2` + `desktop-kc-keep.txt` 已内置 `AppleUSBXHCI`/`AppleUSBHub`/`cdc.ncm`/`cdc.ecm`/`ethernet.asix`/`realtek8153patcher`，实机 `host waiting/2` 就绪 | 插入实体扩展坞验证有线网卡 DHCP/吞吐、键鼠/U 盘与 Pin D 外接显示器并行工作 |
| USB4 / 雷电 | USB4/Thunderbolt 控制器、40 Gb/s、热插拔、网络/TCP | 待确认硬件能力；OnePlus 13 / SM8750 未见 USB4/雷电控制器 | 查证 DWC3/QMP 的实际能力；若有则验证链路/热插拔，若无则标硬件不支持 |

### 存储、电源与睡眠

| 项目 | 参考实现 / OnePlus 13 要点 | 当前状态 | 下一步 / 验收 |
|---|---|---|---|
| 内置存储（UFS/APFS） | `drivers/soc/ufs/`；UFS 存储 + APFS，只允许写入指定 APFS/iSC 分区 | UFS/APFS `macos` 系统盘启动与读写已验证；写范围限制/TRIM/健康度未验收 | 验证分区写保护范围、性能、挂载/休眠恢复与错误恢复 |
| 电池信息 | `drivers/soc/power/`；电量、循环次数、健康度、最大容量、PowerLog | 已验证基础读值（2026-12-23）：`pmset -g batt` 为 AC Power；`ErhaiPower` `USBSink=Yes`、`ChargerServiceReady=Yes`、`ChargeType=1`、`PackCapacityHundredthPercent=4200`（约 42%）、`PackVoltageUV=3832000`、`PackTemperatureCentiC=2890`（28.9℃）、`BatteryHealth=1`、`BatteryErrors=0`、`RefreshCycles=154`；`[power]` 仍是 erhai，满充/循环/健康度完整验收待做 | 按 OnePlus 13 电量计/充电芯片替换；验证电量、循环次数、健康度、最大容量与 PowerLog 记录 |
| 充电 / 充电上限 | `drivers/soc/power/`；充电泵/电量计、80% 上限、75% 恢复、冷启动自动恢复 | USB 充电通路已见 `USBSink=Yes`/`ChargerServiceReady=Yes`/`USBInputLimitRaw=1500000`（1.5A USB 适配器，`USBRealType=1`）；`[power.pump]` 仍是 erhai（SC8547A 在 OnePlus 13 不存在），PD 快充/80% 上限未移植 | 补 OnePlus 充电泵/电量计与充电限制服务；实测 80% 停充、75% 恢复充电与冷启动恢复上限 |
| 睡眠与唤醒 | `kernel/`, `devices/oneplus13/drivers/input/`, `drivers/soc/power/`；s2idle、电源键、合盖/霍尔、唤醒源 | 2026-12-23 实测：state 3（ss3）首次 suspend 后无法 timer 唤醒并进入 QUSB_BULK `05c6:900e` crash dump；对照 state 1 + `erhai-boot-guard-cpus=0` 已完成 2 轮定时 suspend/wake（`suspends 2, last 12000 ms by timer, wakes timer 2`，期间 NCM 短暂断开后恢复、无 crash）；state 1 但 CPU check 开启时出现 `sm8750-stuck: cpu3 in-idle ret` 复位；已恢复 clean BOOT `dfff46a2...`（`state 3, max 0 s; suspends 0`） | 先解决 boot-guard CPU check 与 s2idle 冲突并定位 state 3（ss3/LLCC）崩溃；再用 state 1 测 power-key/霍尔/USB 唤醒与默认桌面睡眠；2026-12-23 追加：默认已改 state1+guard-cpus=0 并写入 BOOT `e1fc8a0d…`；但无人值守 `pmset sleepnow` 后 USB 未在 90s/数分钟内重新枚举，**RTC 自动唤醒未证明，禁止无人值守睡眠测试**，需物理电源键/盖子唤醒后再验收 |

## 当前 `board.toml` 中仍是 erhai 的参数

- 需要按 OnePlus 13 live DTS 和 stock 固件逐项替换的段落：
  - `[wifi]`：GPIO/rails 已基本对齐，但 `bdwlan.elf` 仍是 OPD C.34 固件，需 OnePlus stock `bdwlan/regdb`。
  - `[audio.capture]`：麦克风/录音路径尚未按 OnePlus 13 验证；`[audio]` 已改为 `i2c_pins=[[72,73]]`、`amp_channels=[[0,1]]`、`amp_reset_pins=[2,164]` 并使用 AW88461 OEM 表。
  - `[power]` / `[power.pump]`：仍是 erhai SC8547A，需按 OnePlus 13 实际充电 IC/电量计/充电限制配置替换。
  - `[camera]`：仍是 erhai 2 摄与 PM8010M rails；OnePlus 13 live DT 有 `cam-sensor0..3` 与独立 flash。
  - `[sensors]`：pack 已生成并放 ESP；accel/gyro/mag/proximity 工作，ambient_light/ALS 仍未找到，soc0 由 pack 内 `/sys/devices/soc0/*` 提供（不再依赖 socinfo.ko）。
  - `[sleep]`、`[video]`、`[gpu]`：仍是 erhai 参数，需要按 OnePlus 13 重新核对。
- 已改成 OnePlus 13 的：`[display.panel]`、`[display.backlight]`、`[display.hidpi]` 的部分、`[keyboard]` 的字符串/部分硬件值、`[audio]`（2× AW88461 @0x34/0x35，reset GPIO 2/164）；`[firmware] platform = "dodge"`。

## 驱动构建与写入流程

```bash
cd /home/youngwen/Desktop/op13-macos27/oneplus13-macos
PATH=/home/youngwen/Desktop/op13-macos27/bin:/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin \
  python3 tools/build collection --inputs /mnt/hdd/op13-macos27/opd-inputs \
  --output /mnt/hdd/op13-macos27/opd-build-src

PATH=/home/youngwen/Desktop/op13-macos27/bin:/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin \
  python3 tools/build boot --esp --inputs /mnt/hdd/op13-macos27/opd-inputs \
  --output /mnt/hdd/op13-macos27/opd-build-src
```

写入 ESP 需要 RAM 安装器（macOS 运行态看不到 `macos_esp`）：

1. `fastboot flash boot_b diag/oneplus13-installer-gzip96-v4.img`
2. 进入 RAM 安装器，挂 `macos_esp`；
3. 把新 `BOOT.BIN` 写到 `EFI/DARWIN/BOOT.BIN`；
4. 恢复 `boot_a` A 版 target（或当前最终镜像），重启。

## 验证约定

- 每个驱动必须给出可观察结果：`ioreg`/`system_profiler`、日志、实际输入/输出。
- 不再用“改菜单/换槽位/反复 fastboot”代替驱动验证。
- 任何 `BOOT.BIN` 替换前保留上一版路径和 hash。
