# OnePlus 13 原生 macOS 27 驱动清单

> 目标：按参考项目 `onepluspad-2pro-macos` 的完整功能表逐项移植，不靠改菜单/反复试启动。
>
> 文档位置在仓库外，不把镜像或大文件放进 git。
>
> 清单来源：参考项目 `docs/ARCHITECTURE.md` + `https://apple.sqlsec.com/#hardware`（只取功能条目与验收方向，**不采用**其 Yoga Slim 7x / X1E-78-100 机型参数；硬件与验收条件按 OnePlus 13 / SM8750 实际情况适配）。

## 当前状态

- 设备：OnePlus 13 CN，PJZ110 / dodge，SM8750，16 GB + 512 GB
- 系统：macOS 27.3.1（26C91，官方整盘全新重装），当前 active slot **A**
- 启动：`boot_a` 为 A 版 Stage 0/UEFI；`boot_b` 只作 RAM 安装器/回退
- 账户：`youngwen` / 密码 `1123`（UID 501，唯一账户，无预置 `erhai`，自带软件 `SecureToken`）；主目录 `/Users/youngwen`
- 远程：USB NCM + SSH，macOS 侧主机名 `OnePlus-13.local`
- 仓库：`/home/youngwen/Desktop/arm-macOS`，分支 `sync/v0.15.0`（基于上游 v0.15.0，独立移植分支）
- 构建输出：`artifacts/devices/oneplus13/build` -> `/mnt/hdd/arm-macOS/devices/oneplus13/build`
- 文档基准：本文件为历史功能清单，实时状态以 `devices/oneplus13/memory.md` 为准

## 已完成并验证

- [x] UFS/APFS、`macos` 系统盘启动
- [x] AA569 面板显示、GOP framebuffer、zero-copy `&BGA` DPU plane-0 无损翻转（`native-gop-display-flip-lossless=1`）、DCS 0x51 背光（3–4 us，专用 `DcsIo` 无竞态）
- [x] S3910 触控（`ErhaiTouch`）：TLMM GPIO162 硬件中断（`TouchIrqLive=Yes`）、共享 RPMh/SPMI/GCC 锁、CPU/GPU input boost、异步初始化与 SPI 自动恢复
- [x] USB DWC3 NCM + `/dev/ttyACM0` 调试控制台
- [x] `sm8750-rotated` 手动安装；支持 0/90/270 旋转，raw-touch BOOT 后在 0° 下普通 UI / 虚拟键盘正常（用户已确认）
- [x] 启动 `Not Found` 根因定位：boot guard 计数 + 缺 `BOOT.PREV.BIN`；已恢复 `BOOT_GUARD_PAUSE_ATTEMPTS = BOOT_GUARD_MAX_ATTEMPTS`，`scripts/deploy-esp.sh` 部署时保留 `BOOT.PREV.BIN` 并校验 `erhai-sensors.pack`
- [x] S3910 raw direct-touch（当前桌面 `BOOT.BIN` `a2dde893…` 已写入并启动）；显示 0° 时普通 UI / 虚拟键盘均正常（用户已确认全部正常）
- [x] 蓝牙修复并验证（2026-12-23）：增加 PMK8550 GPIO3 32 kHz sleep clock（PPID 0x0ba, source 2）与 RPMH RF_CLK1（`rfclka1` 0x45000 +4）投票；ROM 返回 product 0x21 / SoC 0x40210200 / patch 0x6d58；HCI 运行 3.2 Mbaud；`ioreg` 为 `up step 412`，`system_profiler` Bluetooth State On，H4 RX 749 bytes
- [x] AW88461 双功放（I2C 0x34/0x35，reset TLMM 2/164）移植并验证（2026-12-23）：加载 OnePlus OEM Music 寄存器表，`PlaybackAmplifiers = ready`；`afplay` 触发播放图 2 功放 running（固定硬件衰减 320，约 30.1 dB），178 periods，graph closed error 0
- [x] 登录/锁屏 Accessibility Keyboard 修复（2026-12-23）：子代理确认真实原因为 stock `AccessibilityEvents` 在 `BackBoard` 旋转前消费 raw direct-touch，且旧 `BOOT.BIN` 的 project image 仍打包旧 `sm8750-rotated`（`00b7c00a…`）。重建 project image 后 `/opt/erhai/libexec/sm8750-rotated` 为 `59de4653…`，登录窗口日志 `landscape hold on` + `rotate 270 -> 0 degrees` + `display 0x1 shows 0 degrees`；`ErhaiTouchNativePublished=Yes`
- [x] Aqua 270° 原生虚拟键盘（2026-12-23）：移植上游 PR #373 Aqua-only `0b9a0fcd` 为 `ErhaiVKeyboard`（`userland/vkeyboard/`，AppKit post-BackBoard `NSTouch` + `IOHIDUserDevice`），`userland/osk` 改为 disabled diagnostics；`/Applications/ErhaiVKeyboard.app -> /opt/erhai/Applications/ErhaiVKeyboard.app` 和 `System/Library/LaunchAgents/org.erhai.vkeyboard.plist` 已进 project image，trust cache 0 missing；当前用户 `youngwen` 的 stock OSK 偏好已设 false，登录窗保留 stock OSK。提交 `432df75d`；已用临时 kcpassword/autoLoginUser 登录 Aqua 验证：`ErhaiVKeyboard` 进程以 `youngwen` 启动（pid 1017），无 `Assistive Control`，日志 `ErhaiVKeyboard: focus role=AXGroup editable=0`，临时自动登录已清理；打开 TextEdit 后日志立即变为 `focus role=AXTextArea editable=1`，验证可编辑焦点自动唤出逻辑；实际手指点按待用户确认
- [x] 传感器部分可用（2026-12-23）：ESP 已放 `erhai-sensors.pack`（751,896 B，sha256 `4b94cb6e…`，Klozz OnePlus 13 stock vendor/odm 配置 + phone persist registry + `chre_qsh_shim.so`）。`ioreg` 显示 accel/gyro = `bmi26x`、mag = `ak0991x`、proximity = `tcs3720` 均 `found 1`，accel 以 10 Hz streaming 给 `sm8750-rotated`；`ambient_light` 也已 `found 1: tcs3720. (oplus.), available 1, on change, rates 0-0 Hz`。OnePlus stock `odm/etc/sensor/sensor_config.json` 主动关闭标准 `android.sensor.light`（`module=module_ignore / mode=no_aftersale`），真实环境光是自定义 `qti.sensor.wise_rgb`（type 33171028，module `tcs3720`，带 BOE 亮度泄漏/RGB 校准）；已把 `SensorsClient` 的 `SC_LIGHT` 查询改为 SNS `wise_rgb`（提交 `f52184ea`），并把 13-float 记录中的 lux 取 `data[1]`（`SensorsStream.c`，提交 `f321f4d1`；BOOT `9f5a6145…`）；`sm8750-sensors-lux=5300` 实时变化，`sm8750-sensors-light-consumer=Yes`，`corebrightnessd` 持有 `ErhaiBacklight`（`backlight-control=Yes`、`erhai-backlight-request=95`、`errors=0`、`erhai-swap-brightness-count=124`），自动亮度链路已通；系统“自动调节亮度”开关与实际亮度曲线待验证

## 关键状态

- 构建与部署脚本：`./scripts/build-desktop.sh --device oneplus13` 与 `./scripts/deploy-esp.sh --device oneplus13`（部署自动备份 `BOOT.PREV.BIN`、校验 `erhai-sensors.pack` 未变、清零 `macos_nvram` 前 8192 B）
- 当前 ESP 已刷写运行并实机验证的 `BOOT.BIN`：sha256 `44ab699cedf85cfe967202b8efe49d26393c02df966f5424e8c47131a8633389`（138,205,268 B，macOS 27.3.1 / 26C91，`15414 Mach-O slices, 0 missing`；含双硬件 GPU Ring、TurnipMetal `#590/#600/#602/#603/#615`、`DpuNightShift` `#592`、GameController/ISO/WebDAV/VPN kext `#614`、OnePlus 13 原厂 2S 硅碳电池充电表、原厂 ODM WCN7860 固件与 `awdl0` 修复；`erhai-sensors.pack` 保持 `4b94cb6e…`）
- 旧/当前系统启动：`boot_a` A 版目标；`boot_b` RAM 安装器，只用于更新/恢复
- 驱动更新不需要重装 macOS：重建 `BOOT.BIN` 后经 `scripts/deploy-esp.sh` 写回 `macos_esp/EFI/DARWIN/BOOT.BIN`
- `sm8750-rotated` 与 `ErhaiVKeyboard` 由 `Project` 卷提供（`/opt/erhai/libexec/sm8750-rotated`、`/opt/erhai/Applications/ErhaiVKeyboard.app`）；`utilities` 中 `erhai-bench` 电池温度单位 bug 已修复并在真机验证
## 完整硬件/功能清单（参考项目 + apple.sqlsec.com 硬件清单）

### 计算、图形与媒体

| 项目 | 参考实现 / OnePlus 13 要点 | 当前状态 | 下一步 / 验收 |
|---|---|---|---|
| Oryon CPU / 调频 | `drivers/common/`, `drivers/soc/thermal/`；SM8750 8 核 Oryon（2 prime 4.32 GHz + 6 perf 3.53 GHz），SCMI fast-switch 调频与过热降频 | **已满血实测（2026-12-25）**：`erhai-bench cpu 5` 1T **474.17 Miter/s** / 8T **3240.80 Miter/s**；空载唤醒延迟 p50 **222 µs** / p99 **302 µs**（0 次 >1 ms）；LPDDR5X 实测 Read **63.32 GB/s**、Write **28.61 GB/s**、Copy **39.80 GB/s**、Triad **42.81 GB/s**，动态 DDR 带宽投票正常。**温控修复实机验证（2026-12-26，BOOT `53ae1c92…`）**：CPU passive 88°C / GPU 85°C / skin NTC 43°C 生效，8T 满载 `thermal-state=1`、`speed-limit` 97→71%、`skin` 42.7–43.6°C、CPU 峰值 97.7°C（旧 erhai 阈值 105–107°C / skin 67.5°C 且 `thermal-state=0`）；`erhai-bench cpu 45 8` 1T **443.56** / 8T **2339.82 Miter/s**，卸载后恢复 `thermal-state=0` / `speed-limit=100` / 满频 | 长时间满载功耗曲线与低电量模式实测 |
| Adreno GPU / Metal | `drivers/soc/gpu/`, `userland/metal/`；Adreno 830（160–1100 MHz，GMU+ACD+IFPC+slumber，**双硬件 Ring 抢占**）TurnipMetal v0.15.0+dev | **已在 macOS 27.3.1（26C91）全面实测（2026-12-25）**：合入双硬件 GPU Ring（`#611`）、`AGXAccelerator` 发布（`d98fc4b7`）及 `#590/#600/#602/#603/#615` 全部修复；`erhai-metal-conformance` **206/206 PASS（0 FAIL）**（含分离深度/模板、BGRA GMEM load、barrier compute 0.1 s），`erhai-pixel-regression` **21/21 PASS**，全程 `faults=0 / recoveries=0 / lost=0`；`erhai-metal-bench` sync submit **25.12 µs**、draw **0.23 µs**、9-tap blur **0.19 ms**、6-pass blur **1.48 ms**；`erhai-gpu-microbench` BW vec4 **52.30 GB/s**、Blur3K p50 **1.40 ms**、ALU FP32 **0.498 TFLOPS** / FP16 **0.492 TFLOPS**、SGEMM1024 **84.35 GFLOPS**；CoreImage 硬加速、OpenGL 软件回落正常；s2idle 恢复 9.58 ms | 真实 3D 游戏 / Safari WebGPU 回归 |
| 桌面流畅度 | WindowServer / compositor / display link；目标 120 Hz 拖窗与多窗口 | **已实测（2026-12-25）**：`erhai-window-drag --seconds 5` + `erhai-bench trace` 实测 **115.3–116.5 FPS**、`frame_ms` p50 **8.29 ms** / p95 **11.47 ms**、`gpu_render_ms` p50 **4.20 ms**、`dpu_latch` p50 **2.0 µs**、`long_frames` **0.51%**、100% UBWC 零拷贝（`copied_frames=0`），GPU 中位仅 **525 MHz** | 多窗口并发与 Safari MotionMark 基准 |
| 4K 视频硬加速 | `drivers/soc/video/`, `userland/video-service/`；Iris VPU 3.5，H.264/HEVC（8/10-bit）/VP9/AV1 硬解 + H.264/HEVC 硬编 | **全 5 编码 4K 硬解 + 双编码 4K 硬编实测通过（2026-12-25）**：`vt_probe` + `Sm8750Video` 日志确认 100% zero-copy（`zc-refused=0, fault-bits=0`）：4K H.264 **124.8 fps**、4K HEVC 8-bit **176.8 fps**、4K HEVC 10-bit **74.4 fps**、4K VP9 **139.7 fps**（需调用 `VTRegisterSupplementalVideoDecoderIfAvailable`）、4K AV1 **137.9 fps**；4K H.264 & HEVC 硬编（`VTEncoderXPCService` HFI）45/45 帧 `status=0` | 多路并发 4K 解码功耗实测 |
| Hexagon NPU | `drivers/soc/npu/`, CDSP / FastRPC；SM8750 Hexagon NPU（live DT 有 `cdsp_region`、`qcom,smp2p-cdsp`） | 未移植 | 补 CDSP/NPU 驱动、固件与用户态接口 |
| Metal 与 NPU 协同 | NPU offload 与 Metal 同任务并行调度 | 未移植，依赖 GPU + NPU | GPU/NPU 就绪后做协同基准 |
| 低电量 / 温控 | `drivers/common/policy/`, `drivers/soc/thermal/`, `drivers/soc/gpu/`；Sm8750Policy/Thermal/GPU 限频 | **已实机验证（2026-12-26）**：阈值迁到 `devices/oneplus13/board.toml [thermal]` 生成 `ErhaiThermalTrips.h`，CPU 88°C / GPU 85°C / skin NTC 43°C 绑定 CPU0/CPU1/GPU；8T 满载 `thermal-state=1`、`speed-limit` 97→71%、`skin` 42.7–43.6°C、CPU 峰值 97.7°C，卸载/唤醒后恢复 `thermal-state=0`、`speed-limit=100`、满频；host tests (`thermal-channels`, `thermal-envelope-governor`, `gpu-opp-policy`) 全 PASS | 低电量模式实测与长时间满载功耗/温度曲线 |
### 显示、触控与输入

| 项目 | 参考实现 / OnePlus 13 要点 | 当前状态 | 下一步 / 验收 |
|---|---|---|---|
| OLED 显示与环境光 | AA569 1440×3168 120 Hz 10-bit 面板；HiDPI 多档、自动亮度、原彩显示 | 显示/GOP framebuffer/DCS 0x51 背光可用；自动亮度/原彩/10-bit 校验未完成（真实 ALS 是 `qti.sensor.wise_rgb` type 33171028 自定义传感器，标准 `android.sensor.light` 已被 OnePlus 关闭） | 接 ALS 与调光曲线，验证自动亮度、原彩显示、HiDPI 各档与系统信息面板参数/10-bit 模式 |
| DPU / 扫描与翻转 | `drivers/soc/display/`；4-LM DPU、PCC、硬件光标、command-mode 扫描/翻转 | 已修复并验证（2026-12-25）：command-mode 真 120 Hz（显式 `CTL_START` + 硬件 RD_PTR TE VSYNC，`119.7 fps`）、UBWC 5.0 压缩直出、`MaxNumLayers=1` 修复主屏 GPU 合成光标、macOS 系统设置原生 `120 Hz / 60 Hz` TE 分频切换已实测通过；`sm8750-dpu-underruns=0`、`smmu-faults=0` | 验证 PCC / 原彩 / 自动亮度长期稳定性 |
| 外接显示器 | USB-C DP Alt Mode / 转 HDMI 扩展坞输出（扩展/镜像/热插拔，INTF_0 独立管线） | **已打通并实机验证（2026-12-25，BOOT `0bef702d`）**：`LM2/CTL1/DMA4/INTF_0` 1 px/clk 非 widebus 管线 + SMMU Bank 3 共存；实机 `HAN HD240QW` `1920x1080` 清晰桌面、正反插热拔插零卡死零 panic、`copy=0.95..1.45 ms`、`~57–60 FPS`、`underruns=0`、`smmu-faults=0`；支持 macOS 原生 EDID **`75 / 60 / 50 Hz`** 原位切换、**扩展坞 PD-IN 18.7W 有线边充边用（`PR_SWAP` 不断 HDMI）**、以及菜单栏 **`ErhaiDisplay.app` / `erhai-display` 一键开关内屏（OLED 0-nit 息屏 + 触控防误触 + 拔线自动恢复）或外接屏** | 补测外接 DP 音频与 4K/2K 显示器 |
| 一线通触控显示器 | 单根 USB-C 同时传 DP + USB 数据 + 触控 | 未验证 | 接 USB-C 触控屏验证画面/触控/USB 同线、触控只作用外屏、最多 10 点 |
| 内置触屏 / OSK | `devices/oneplus13/drivers/touch/`, `userland/osk/`, `userland/vkeyboard/`；Synaptics S3910 HBP，1440×3168，最多 10 点 | S3910 raw direct-touch 可用；登录窗由 PR #511 强制 0°（日志已确认）；Aqua 已装 `ErhaiVKeyboard` 原生旋转键盘（PR #373 `0b9a0fcd`），当前用户 stock OSK 已关闭 | 登录 Aqua 后确认 `ErhaiVKeyboard` 进程/弹窗与 270° 点按；实测双指缩放/多指手势与笔/手套模式 |
| 主动笔 | `devices/oneplus13/drivers/touch/`, `userland/stylus/`；S3910 笔协议 | 未移植；需确认 OnePlus 13 是否支持主动笔 | 确认硬件/协议后补笔事件、压感、侧键与悬浮；无硬件则标 N/A |
| 键盘 | `devices/oneplus13/drivers/keyboard/`, HID；硬件中断优化按键、功能键/macOS 组合键、背光 | OnePlus 13 无内置键盘；外接 USB/蓝牙 HID 未完整验收 | 验证外接键盘按键响应、功能键/组合键与背光（若有）；无内置键盘记形态不适用 |
| 触控板 | `devices/oneplus13/drivers/keyboard/`, HID；轻触/按压点击、双指滚动、捏合缩放、多指手势 | OnePlus 13 无内置触控板；参考项目为 OPD 键盘盖触控板 | 如接入外接触控板/键盘盖，验证点击/滚动/缩放/多指；否则标 N/A |
| 灵动岛 / 菜单栏 | macOS 27 系统 UI 项：隔空投送/屏幕共享按需唤出灵动岛，菜单栏高度可选 45→35 pt | 非硬件驱动；未核对 | 随显示与连续互通功能就绪后核对系统 UI 行为，不阻塞驱动移植 |

### 音频、相机与传感器

| 项目 | 参考实现 / OnePlus 13 要点 | 当前状态 | 下一步 / 验收 |
|---|---|---|---|
| 内置扬声器与麦克风 | `drivers/soc/adsp/`, `audio/`, `audio-output/`, `audio-input/`；OnePlus 13 为 `i2c@990000` 上 2× AW88461（PID 0x2308）@0x34/@0x35（sound-channel 0/1，reset TLMM 2/164）+ WCD9390 | **已验证（2026-12-25）**：AW88461 OEM Music 表加载成功，`PlaybackAmplifiers = ready`；`afplay` 2 功放 running（固定安全衰减 320 ≈ -30.1 dB，无 DSP 保护防烧音圈），graph closed error 0；已解码 Q14 `speaker_mix` 矩阵并核实 0°/90°/180°/270° 四向立体声路由均准确对应上（`0x34`）/下（`0x35`）扬声器物理左右声道；默认输入/输出均为 OnePlus 2ch/48kHz Built-in | 人耳外放听感/音量、实际麦克风录音、耳机切换 |
| 内置摄像头 | `drivers/soc/camera/`, `userland/camera/`；OnePlus 13 四摄（主摄 LYT-808、前摄 IMX615、超广角 S5KJN5、潜望 OV64B40）+ `ErhaiCameraExtension` CMIO | **四摄全部打通并实测（2026-12-25）**：`erhai-camera --probe` 4 颗传感器全部出帧（`sensor=1 2048x1536`、`sensor=2 1640x1232`、`sensor=3 2048x1536`、`sensor=4 2048x1536`，`drops=0, smmu=0, guard=0`）；`ErhaiCamera.app` + CMIO 扩展已打包，host tests (`camera`, `camera-extension-isp`) 全 PASS | 验证视频通话 App（FaceTime/浏览器）CMIO 选摄与画质/对焦 |
| 手电筒 | `drivers/soc/camera/`, `userland/torch/`；flash LED 驱动 | 已验证（2026-12-23）：OnePlus live DT flash 为 PM8550 SID1 `0xee00` `qcom,qti-pm8350c-flash-led`，与 `Sm8750Torch` 板参完全一致；`sm8750-torch=2` 已加载，`ioreg` survey `4ch rev 01 off; APID 617 owner EE 0; writable`；`sudo erhai-torch on 100 3` 成功 22 writes/22 read back、enables `80 0f`、status 0，3 s 定时自动 off（6 writes/read back）；实际 LED 发光可由用户目视复核 | 验证默认亮度/温控降档；相机传感器本体与 ISP/CSI 仍待移植（见上） |
| 照片与 Color LCD | Photos 缩略图修复与 Color LCD/Display P3 色彩描述文件 | 未验证；AA569 使用 Display P3 校准数据 | 保留 Color LCD/Display P3 描述文件，验证照片 App「所有照片/月/年」缩略图与色彩显示 |
| 传感器 pack | `drivers/soc/sensors/`, `userland/`；ALS/距离/加速度/陀螺/磁力（含自动亮度、旋转） | pack 已装 ESP（`4b94cb6e…`，stock OnePlus ODM/vendor 配置 + persist registry + `chre_qsh_shim.so`）；`ioreg`：accel/gyro=`bmi26x found 1`、mag=`ak0991x found 1`、proximity=`tcs3720 found 1`、`ambient_light=tcs3720 found 1`，accel 10 Hz streaming，`sm8750-rotated` 已消费 accel；registry readiness gate 已提交 `89d2fa8a`；wise_rgb SUID 查询已提交 `f52184ea`（clean BOOT `a4d18944…`） | 解析/验证 wise_rgb lux 曲线与 CoreBrightness 自动亮度开关；旋转已由 accel 验证；清理并提交传感器源码改动 |

### 无线、连接与连续互通

| 项目 | 参考实现 / OnePlus 13 要点 | 当前状态 | 下一步 / 验收 |
|---|---|---|---|
| Wi‑Fi | `drivers/soc/wifi/`, `userland/wifi-services/`；WCN7860，WPA2/WPA3、菜单栏选网、开机自动重连 | **已换用 OnePlus 13 原厂 ODM 射频固件并实机验证（2026-12-25，BOOT `2e87e42b`）**：`bdwlan.elf`（125,328 B，`b95a047c…`，21 segments）与 `regdb.bin`（24,278 B，`353df6eb…`，4 segments）隔离于 `devices/oneplus13/firmware/vendor/WCN7860/`，实机 WCN7860 QMI 加载全部 `result 0 error 0 (accepted)`，其余 4 固件与原厂 `modem.img` 逐字节一致；`Qualcomm WCN7860`、`Country Code: CN`、`802.11 a/b/g/n/ac/ax`，2.4/5 GHz 扫描正常；**`awdl0` `SIOCGIFXMEDIA` EIO 已实机修复**（`ifconfig -a` 退出码 0，`ifconfig -m awdl0` 正常显示 `media autoselect / status: active`） | 实测 Wi-Fi 联机吞吐与信号强度 |
| 蓝牙 | `drivers/soc/bluetooth/`, `userland/bt-probe/`；WCN7860 BT，HCI 3.2 Mbaud | **已验证控制器与 BLE 实时扫描（2026-12-25）**：PMK8550 GPIO3 32 kHz + RPMH `rfclka1`；`erhai-bt-probe` 确认 `controller=1 power=1`、`le_state=5 (PoweredOn)`，`Sm8750Bluetooth` H4 累计收发正常（**`LE-reports=514`、`completions=530/532`、`TX-timeouts=0`、`backpressure=0`、`resyncs=0`**） | 实测经典蓝牙配对（鼠标/耳机音频与通话）及休眠恢复 |
| 隔空投送 / AirDrop | AWDL + Wi‑Fi/BT 连续互通；与 Mac 双向收发文件、高速传输 | 未移植/未验证 | 补 AWDL 驱动与 AirDrop 服务，验证双向收发与传输速率 |
| 屏幕共享高性能模式 | 屏幕共享 + HEVC 硬件编解码；Apple 芯片 Mac 查看本机桌面 | 未验证，依赖视频硬编/硬解与稳定 Wi‑Fi | 视频硬件加速就绪后验证 HEVC 硬编/远端解码、画面延迟与性能模式 |
| iPhone 镜像 | macOS 连续互通：在 OnePlus 13 的 macOS 上查看/操作 iPhone | 待验证 | Wi‑Fi/BT 稳定后验证配对、显示与操作 iPhone |
| iPad 随航 / Sidecar | macOS 连续互通：iPad 作为第二屏幕 | 待验证 | 验证有线/无线 Sidecar 扩展与触控输入 |
| 接力 / Handoff | macOS 连续互通：文档/网页跨设备继续 | 待验证 | Wi‑Fi/BT/AWDL 就绪后验证 Handoff |
| USB 2.0 / 3.x 外设 | `drivers/soc/usb/`；DWC3 host/device 角色、NCM、USB Hub、有线网卡（RTL8153/ASIX/CDC-ECM/NCM） | **已实测（2026-12-25）**：NCM + 调试 ACM 可用；`Sm8750UsbHost` + `ErhaiPower` 仲裁器与外接 HDMI 及 **PD-IN 边充边用扩展坞**并行稳定（PD 9V/20W + RTL8153 `en2` + USB 鼠标 + `1920x1080@75 Hz` HDMI）；实测 `en2`（USB 2.0 模式下）TCP 持续吞吐 **317.5 Mbps**、RTT **0.45–1.42 ms**（0% 丢包）；修复 `usb-host-session` 宿主机单测以匹配 `SM8750_USBC_NOTIFY_GRACE_MS` | 纯 USB3 模式（无 DP 占道）千兆网卡与 USB3 U 盘实测 |
| USB4 / 雷电 | USB4/Thunderbolt 控制器、40 Gb/s、热插拔、网络/TCP | 待确认硬件能力；OnePlus 13 / SM8750 未见 USB4/雷电控制器 | 查证 DWC3/QMP 的实际能力；若有则验证链路/热插拔，若无则标硬件不支持 |

### 存储、电源与睡眠

| 项目 | 参考实现 / OnePlus 13 要点 | 当前状态 | 下一步 / 验收 |
|---|---|---|---|
| 内置存储（UFS/APFS） | `drivers/soc/ufs/`；UFS 4.0 HS-G5 2-Lane + APFS，31 零拷贝异步槽 + INTID 297 IRQ + Auto-Hibern8 + UNMAP/TRIM | **已达原生满速实测（2026-12-25）**：原生 C 多队列直写/直读（`F_NOCACHE`）实测 QD4 顺序读 **4,143.9 MB/s**、顺序写 **3,573.1 MB/s**，QD16 4K 随机读 **77,753 IOPS**（303.7 MB/s）、4K 随机写 **102,044 IOPS**（398.6 MB/s）；单线程 QD1 顺序读 **1,337.6 MB/s** / 写 **1,415.9 MB/s**；`NativeUfs` 确认 HS-G5、31 零拷贝槽、Auto-Hibern8 (`AHIT 0x0c96`)、UNMAP/TRIM 已启用，UFS/RamBlock 全部 host tests PASS | 长周期写入磨损与休眠恢复压测 |
| 电池信息 | `drivers/soc/power/`；电量、循环次数、健康度、最大容量、`AppleSMC` | **已实测（2026-12-25）**：`system_profiler SPPowerDataType` 正常上报 `Condition: Normal`、`Maximum Capacity: 100%`、`Cycle Count: 5`、`Charging: Yes`、`Wattage: 20 W`；`ErhaiPower` 实时读出 2S 电池电压/电流/温度；已修复 `erhai-bench telemetry` 温度 10× 换算 bug（`318.0°C` -> `34.6°C`）并在真机实测通过 | 完整 0–100% 放电循环与 PowerLog 精度核对 |
| 充电 / 充电上限 | `drivers/soc/power/`；PMIH0108 + PD 9V + `NU1669` 无线充 + `AppleSMC` `CHLS`（80% 充电上限） | **已对齐 OnePlus 13 原厂 2S 硅碳电池表并实机验证（2026-12-25，26C91）**：移植原厂 `dtbo.img`（`silicon_p_770`）`[power.cell]` / `[power.wired]`（`series=2`、`capacity_mah=5920`、`fv=4500 mV × 2 = 9.0 V`、`full_ma=150 mA`、`full_count=12`、`pd-iclmax=2000 mA`）及扩展坞 D+/D- 保护；12/12 `power-*` 宿主机单测全 PASS；真机确认 `FloatMV=9000`、`ChargeUA=300000`（USB SDP）、`LastWriteResult=0`、`BatteryErrors=0`、电流 2× 串联缩放准确；无线充 `NU1669` 与 `AppleSMC` `CHLS` 在线 | 接 9V PD 充电器验证 95%→100% 满充截止与 80% 充电上限保持 |
| 睡眠与唤醒 | `kernel/`, `devices/oneplus13/drivers/input/`, `drivers/soc/power/`；s2idle、电源键、唤醒源 | **s2idle (state 1) 实机通过（2026-12-24）**：物理电源键息屏 8.56 s 后正常唤醒，`suspends=1 (aborted 0), driver cancels 0, rpmh-tx err:0`，GPU 恢复 9.58 ms，Wi-Fi 恢复 7.48 s，Boot Guard (`guard_cpus=1`) 维持 `healthy` 零误杀 | 多轮长休眠耗电统计；state 3 单独诊断（禁止无人值守 `pmset sleepnow`） |

## 当前 `board.toml` 剩余可继续完善的项

- `[wifi]`：已全面替换为 OnePlus 13 原厂 ODM `bdwlan.elf` / `regdb.bin`（BOOT `2e87e42b` 实机通过），剩余仅待测联机吞吐；`awdl0` `SIOCGIFXMEDIA` 已实机通过。
- `[power.pump]`：OnePlus 13 无 SC8547A（已禁用），当前走 PMIH0108 PD 9V 20 W；如需更高瓦数直充需单独调研 OPLUS 充电泵协议。
- `Hexagon NPU` / 连续互通（AirDrop 登录态、Sidecar、Handoff）：尚待后续阶段移植与验证。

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
