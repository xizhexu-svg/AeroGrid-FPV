# FPV-QuadRX 项目文档

文档日期：2026-12-22  
项目路径：`FPV-QuadRX/`  
许可证：GPL-2.0-only

本文按当前仓库源码、构建脚本、已保存配置、已有说明和 2026-12-22 诊断抓包整理，覆盖产品定位、架构、目录、模块、构建、使用、配置、诊断、测试、第三方依赖和已知差异。最新会话记录见 `docs/单卡双路-最新记录-20261222.md`。

---

## 1. 项目是什么

**FPV-QuadRX** 是一套 Windows 原生、低延迟、多路 5.8 GHz FPV 图传地面站。它把 Realtek **RTL8812BU / RTL8822BU** USB 网卡当作软件无线电（SDR）接收机，同时接收：

- **HDZero** 数字图传
- **模拟图传**（NTSC / PAL 彩色）

一块 88x2 芯片同一时刻只能锁定一个中心频点（最高约 40 MHz 带宽）。因此：

- **真正多路同时低延迟接收**：需要多张网卡。切到四屏时，理想配置是 4 张 USB 3.0 网卡，每张负责 1 路。无配置或 `--reset-config` 时默认单屏。
- **单网卡 TDM 轮询**：只有 1 张网卡时，可用顶栏轮询、`T` 或 `--tdm-quad` 在各通道之间分时切换。非当前通道冻结最后一帧。该模式适合检查画面，不适合同时低延迟飞行。
- **单卡双路当前 live 效果**：点顶栏 **单卡双路** 进入 `rx_mode=sim40m`。双屏、只绑第 1 张网卡。两路频点跨度落在 40 MS/s 窗口内时，按居中 LO 同时直收；跨度超出时停在待配对，不会自动改去轮询。双 HDZero 按 Narrow 17 MHz 规划。最新抓包与配图见 `docs/单卡双路-最新记录-20261222.md`。

程序窗口标题为：

```text
FPV-QuadRX — 多路 HDZero / 模拟图传地面站
```

界面为中文。顶栏按钮为 **单屏 / 双屏 / 四屏 / 频点 / 设置 / 单卡双路 / 轮询关 / 扫描USB / 垂直同步**；按 `O` 也可打开设置。

默认窗口尺寸 **1440×860**。

当前已保存配置是双屏、`rx_mode=tdm`、槽位 R2+R1 HDZero、`vsync=1`。R2+R1 的 Narrow 跨度是 54 MHz，超过 40 MS/s 实收上限 38 MHz。若再点 **单卡双路**，会停在待配对：第 1 路继续 watch 当前槽位 1 频点，第 2 路只显示待配对卡片。

### 1.1 与上游的关系

本仓库的 Git 远程仍指向：

```text
https://github.com/nkozawa/fpv-display.git
```

上游 `fpv-display` 是单通道桌面接收器（macOS 为主，兼 Linux / Windows）。当前工作树在其之上做了深度改造，形成 Windows 多路地面站 **FPV-QuadRX**：

| 层次 | 来源 | 作用 |
| :--- | :--- | :--- |
| 应用层 | 本仓库 `src/main_quad.cpp` 等 | 多路分屏、HUD、TDM、诊断抓包 |
| 射频 / DSP | `gilankpam/kepyur` | `kp::Radio`、模拟 NTSC/PAL、HDZero 前端 |
| 原始 IQ 流 | `snokvist/wifi-sdr` | RTL88xx 会话、接收循环、片上 MIPS 流固件 |
| USB HAL | `OpenIPC/devourer` | Jaguar2/3：8822B / 8822C / 8822E |
| C2H 防卡死 | `Auburn/fpvDROID` | 片上 RX-DMA unwedge 与主机侧重组 |

上游单通道程序 `fpv-display` 仍保留在 `src/main.cpp`，默认不编译。`README.md` 与 `docs/` 中大量内容仍描述上游单通道产品；QuadRX 用户说明见 `README_QUAD_CN.md`。

当前 Git 状态：分支 `main` 跟踪 `origin/main`。最近提交仍是上游 `fpv-display` 历史（最新一条为 macOS USB 2→3 启动冻结修复，版本 1.0.1）。QuadRX 多路源码、Ninja 构建脚本、诊断模块等目前是未提交改动。

---

## 2. 硬件与驱动

### 2.1 已识别网卡

| VID:PID | 型号 | 说明 |
| :--- | :--- | :--- |
| `0BDA:B812` | 通用 RTL8812BU / RTL8822BU | 主力芯片 |
| `2357:0138` | TP-Link Archer T3U Plus | 上游在 macOS 上验证过 USB 3 / 40 MS/s |
| `2357:0115` | TP-Link Archer T4U v3 | 支持 |
| `2357:012D` | TP-Link Archer T3U | 支持 |
| `0BDA:C812` | RTL8812CU | 实验性，偏 USB 2 |
| `0BDA:A81A` | RTL8812EU | 实验性，偏 USB 2 |

连续视频流能力主要面向 **RTL8822BU**。HDZero 40 MS/s 需要 **USB 3.0 SuperSpeed（5 Gbps）**。插在 USB 2.0 口时，界面会显示红色 `USB2!`，HDZero 容易花屏。

### 2.2 Windows 驱动要求

网卡必须绑定 **WinUSB**，不能使用 Realtek 自带的 `RtlWlanu`。每张网卡只需用 [Zadig](https://zadig.akeo.ie/) 替换一次：

1. 打开 Zadig → **Options → List All Devices**
2. 选择对应 Realtek 设备
3. 目标驱动选 **WinUSB** → **Replace Driver**

恢复普通 Wi-Fi：设备管理器卸载该设备并勾选删除驱动，再拔插网卡。

运行前建议先执行：

```powershell
powershell -ExecutionPolicy Bypass -File .\scripts\check_usb_windows.ps1
```

该脚本检查：硬件 ID、当前驱动（WinUSB / RtlWlanu）、USB 速率（`SSxx` = USB 3，`HSxx` = USB 2）、以及 Root Hub 带宽分布。

### 2.3 多卡带宽

单条 USB 3.0 5 Gbps 根控制器同时跑 3～4 路 HDZero 会逼近带宽上限。建议把网卡分散到不同 USB 3.x 主控制器，或使用独立主控的 PCIe USB 3.0 扩展卡。程序在 `--list-devices` 和 HUD 中会提示 USB 2 瓶颈，以及同一总线上超过 2 张网卡的情况。

---

## 3. 系统架构

```text
WinUSB Bulk-IN (EP 0x84)
        │
        ▼
wsdrcore
  Stream8822b 片上流固件
  BankAssembler 银行重组 / C2H unwedge
        │
        ▼
kp::Radio  （每路独立；sim40m / TDM 时仅槽位 0 打开网卡）
  ├─ watch_analog  → kepyur_dsp（NTSC/PAL、梳状滤波、ELA）
  ├─ watch_hdz     → hdz_dsp FrontEnd
  └─ RawDual       → 40 MS/s 原始 bank
        │
        ▼
SimultaneousDualRx（仅 sim40m 且规划通过）
  两路 DdcKeep40（混频 + 低通，保持 40 MS/s）
  再分别送 HDZero / 模拟前端
        │
        ▼
kp::Frame（可按行条带 y0/y1 局部更新）
        │
        ▼
ReceiverSlot::on_frame / push_external_frame
  合并到共享像素缓冲（互斥锁，无帧队列）
        │
        ▼
主线程 pull_texture
  只上传 dirty strip 到 SDL3 纹理
        │
        ▼
SDL3 渲染 + QuadHud
```

每一路槽位拥有独立的：

- `kp::Radio`
- DSP 管线
- GPU 纹理
- DVR 录像
- 诊断抓包

USB 打开 / 固件上传通过 `fpv_usb_open_mutex()` **串行**；打开之后的流传输和 DSP **并行**。

### 3.1 线程模型

| 线程 | 职责 |
| :--- | :--- |
| 主线程（SDL） | 事件、约 10 Hz 状态轮询、纹理上传、渲染、TDM 换频、`sim40m` 状态机、约每 2 秒 USB 热插拔检查 |
| `ReceiverSlot` 打开线程 | USB 打开、可选 USB 2→3 切换、`radio.open()`、初始 `watch()` |
| `kp::Radio` 内部线程 | USB 流 + DSP 解码；Windows 上按核绑定 |
| `SimultaneousDualRx` 两路工作线程 | `sim40m` 下对原始 bank 做 DDC 与解码 |
| TDM 控制线程 | 把换频命令串行交给槽位 0 |
| `DiagCapture` PNG 线程 | 异步 PNG 编码 |
| `DvrRecorder` 工作线程 | 向 ffmpeg stdin 写帧 |

Windows 启动时还会：

- `timeBeginPeriod(1)`：1 ms 定时精度
- `SetPriorityClass(..., HIGH_PRIORITY_CLASS)`
- 默认关闭 VSync（当前已保存配置是 `vsync=1`）
- CPU 亲和：逻辑核 ≥ 4 时跳过 CPU 0（留给 UI / 系统中断），其余核轮询分配给接收线程

### 3.2 低延迟策略

- 无帧队列：DSP 回调直接写入共享缓冲，UI 拉取最新条带
- Dirty-strip 纹理上传，避免整帧重传
- 默认 VSync 关闭
- 多网卡默认 USB 队列深度 512；单路以及单卡模式 768
- WinUSB RAW_IO 打在 Bulk-IN 端点 `0x84`，避免 40 MS/s 时 16 KiB 分片被逐个交给主机控制器而丢包

### 3.3 TDM 单卡轮询与单卡双路

live 拓扑由 `RxSessionStateMachine` 管理，配置键为 `rx_mode`：`multi`、`sim40m`、`tdm`。

**单卡双路 `sim40m`**：仅槽位 0 绑定网卡。`plan_live_simultaneous_40m()` 按两路占用跨度判断能否同收。上限 38 MHz，LO 对齐后边缘偏移上限 19.5 MHz。通过后槽位 0 进入 `RawDual`，按规划 LO 收 40 MS/s 原始 bank；两路 `DdcKeep40` 混频低通后仍保持 40 MS/s，再分别解码。双 HDZero 固定 Narrow。`RawDual` 运行中按 `D` 或 `--diag-capture` 会继续同时直收，并写 `mode=raw_dual` 诊断。Raceband 邻频如 R1+R2 间隔 37 MHz、Narrow 跨度 54 MHz，超出窗口，会停在待配对。Fatshark 邻频如 F1+F2 跨度 37 MHz，可以通过规划。

**单卡轮询 `tdm`**：仅槽位 0 保持绑定。`TdmScheduler::apply_profile()` 按路数选择驻留时间。四路轮询保持原节奏，不扩展。双屏 live 路径走 `tick_live()`：`tdm_min_dwell_ms` 默认 250 ms；已锁定且本段已完成至少 3 帧、并且已经过最小驻留，可提前切走；未锁定访问至少等待 `max(380 ms, min_dwell)`。

双屏（`slot_count == 2`）快速轮询：

| 条件 | 驻留 |
| :--- | :--- |
| 模拟且已锁定 | 220 ms |
| HDZero 且已锁定 | 280 ms |
| 模拟且未锁定 | 120 ms |
| HDZero 且未锁定 | 160 ms |

其他路数：

| 条件 | 驻留 |
| :--- | :--- |
| 模拟且已锁定 | 500 ms |
| HDZero 且已锁定 | 700 ms |
| 模拟且未锁定 | 250 ms |
| HDZero 且未锁定 | 450 ms |

未锁定槽位会更快跳过。切槽时槽位 0 按目标槽配置重新 `watch()`。非当前槽 `set_tdm_frozen(true)`，频率匹配且帧序号前进时可从槽位 0 复制画面。TDM 换到其他路时，槽位 0 不再把当前射频频点写回自己的通道配置，避免通道 1 标题被改成通道 2 的频点。

顶栏 **单卡双路** 的行为：

1. 若当前不是双屏，先切到 2 路。
2. 进入 `sim40m`，只绑定第 1 张网卡。
3. 频点可同收时，顶栏显示 `单卡双路真同时 40M · … (LO …M)`；否则显示 `单卡双路待配对 · 请选绿框邻频或点一键配对`。
4. 再点一次则退出，恢复多网卡并行绑定。

`sim40m` 已进入 `RawDual` 时按 `D` 会继续同时直收，并记录双路诊断。待配对时第二路卡片会写出实测跨度与 38 MHz 上限，并提供 **切到轮询(TDM)**。按 `S` 扫描会被拒绝。按 `A` 会提示同时直收固定使用单天线路径 A。双 HDZero 若强信号超过约 3 秒仍未锁定，画面提示需要两台图传切到 540p60 窄带。

`Radio::retune_fast()` 只用于双槽、两路都是 HDZero、都是 40 MS/s、分集相同的 TDM 快跳：不走完整 `watch()` 重置，换频后丢弃约 20 个 bank（约 4 ms）。若快跳条件不满足，退回普通 `watch()`。用户在 TDM 下改当前路频点时，当前代码走完整重调。`sim40m` 不走 `retune_fast`，走 `watch_raw_40m` + DDC。

80 MS/s 同时直收仍不可用，原因见 `docs/单卡双路HDZero-80MSps可行性报告.md`。当前仓库里没有 `mode=raw_dual` 的 2026-12-22 诊断抓包。

---

## 4. 目录结构

```text
FPV-QuadRX/
├── CMakeLists.txt              跨平台 CMake 构建
├── build_win.cmd               Windows 一键：生成 Ninja + 编译
├── README.md                   上游 fpv-display 英/日说明
├── README_QUAD_CN.md           QuadRX 中文使用说明
├── LICENSE                     GPL-2.0-only
├── .gitmodules                 子模块 kepyur
├── .github/workflows/ci.yml    macOS / Linux CI（仍按上游 fpv-display）
├── cmake/FindPkgConfig.cmake
├── docs/
│   ├── setup-platforms.md      三平台安装
│   ├── usb3-stability.md       USB 3 缓冲、unwedge、物理连接
│   ├── FPV-QuadRX-项目文档.md  本文
│   ├── 单卡双路HDZero-80MSps可行性报告.md
│   ├── 单卡双路-最新记录-20261222.md
│   └── records/20261222/       当日代表 PNG
├── src/                        第一方应用与平台适配
├── tests/                      单元测试与 HDZero 离线回放
├── scripts/                    Windows Ninja、USB 诊断、固件生成、macOS 打包
├── generated/wsdr_fw/          预生成 MIPS16e2 片上流固件头
├── packaging/macos/            上游 .app 的 Info.plist
├── deps/                       Windows 预编译 / 源码依赖
│   ├── libusb
│   ├── libusb-src              Ninja 构建用的 libusb 1.0.29 源码（会打补丁）
│   ├── sdl3/SDL3-3.2.10
│   ├── zlib/zlib-1.3.1
│   └── stb/stb_truetype.h     中文字体光栅化
├── third_party/kepyur/         DSP + Radio；内含 wifi-sdr 与 devourer
├── build/                      Ninja 构建产物与 patched/ 补丁副本
├── dist/                       可分发的 fpv-quadrx.exe、DLL、说明、抓包
└── captures/                   本地诊断抓包与回放 CSV
```

`build/`、`*.cs16` 等在 `.gitignore` 中。`deps/`、`dist/`、QuadRX 新源码当前未纳入 Git。

---

## 5. 第一方源码模块

### 5.1 应用入口与多路核心

| 文件 | 职责 |
| :--- | :--- |
| `src/main_quad.cpp` | `fpv-quadrx` 入口：命令行、SDL 主循环、槽位绑定、拓扑切换、渲染、无头 `--stream-test` / `--diag-capture` |
| `src/rx_topology.h/.cpp` | `RxTopology` 与 `RxSessionStateMachine`：`sim40m` 子状态、诊断暂停、待配对 |
| `src/receiver_slot.h/.cpp` | 单路封装：异步绑定网卡、`kp::Radio`、脏条带帧缓冲、纹理上传、DVR、诊断、TDM 冻结、`watch_raw_40m` |
| `src/quad_config.h/.cpp` | `QuadConfig` / `SlotConfig`、`quad_config.ini` 读写、`rx_mode`、`--slot` 解析、Raceband 默认预设 |
| `src/quad_layout.h/.cpp` | 1～8 路网格布局、点击命中、按宽高比居中适配 |
| `src/quad_hud.h/.cpp` | 中文顶栏 / 底栏、每路叠加层、48 频点选择器、绿框邻频、一键配对 |
| `src/ui_font.h/.cpp` | stb_truetype 中文字体图集，优先 `msyh.ttc`，其次 `simhei.ttf` |
| `src/quad_settings_ui.h/.cpp` | 三页设置：基础与画面、硬件与接收、录制与诊断 |
| `src/auto_record_controller.h/.cpp` | 锁定后自动录像 / 诊断、磁盘保护、白名单 |
| `src/tdm_scheduler.h/.cpp` | 单卡 TDM 调度，含双屏 `tick_live()` |
| `src/dual_path_ui.h/.cpp` | 拓扑状态文案 |
| `src/stream_test_gate.h` | `--stream-test` 通过条件：完成、覆盖率、丢包比例、重启次数 |
| `src/dual_hd/dual_hd_planner.h/.cpp` | 离线双路规划，以及 live `plan_live_simultaneous_40m()` |
| `src/dual_hd/dual_ddc.h/.cpp` | `DdcDecim2`（80→40）与 `DdcKeep40`（40→40） |
| `src/dual_hd/simultaneous_dual_rx.h/.cpp` | live 双路原始 bank 分发、DDC、解码 |
| `src/diag_capture.h/.cpp` | 同步诊断会话：CSV / JSONL / PNG / IQ / 可选 MP4 |
| `src/channels.h` | 48 频点表，解析 `R4` 或 5080–6165 MHz |
| `src/status_parse.h/.cpp` | 解析 `kp::Radio::status_json()` 为 `RadioStatus` |
| `src/recorder.h/.cpp` | zlib PNG 截图、ffmpeg 管道 MP4、默认输出目录 |
| `src/usb_devices.h/.cpp` | libusb 枚举、型号名、拓扑告警、USB 2→3 切换 |

### 5.2 平台适配

| 文件 | 职责 |
| :--- | :--- |
| `src/platform/picture_hooks.h/.cpp` | 注入第三方：按 `Radio*` 指定 USB 目标、队列深度、超时、unwedge、平滑行、HDZ 诊断 CSV |
| `src/platform/cores_platform.cpp` | Windows CPU 亲和轮询；非 Linux 平台替代 kepyur 的 `cores.cpp` |
| `src/platform/win32_compat.h` | 给打过补丁的 `radio.cpp` 提供 POSIX 垫片 |
| `src/platform/macos_compat.h` | macOS 垫片 |
| `src/platform/win_libusb_env.cpp` | 若环境变量未设置，启动时写入 `LIBUSB_WINUSB_RAW_IO=0x84` |

### 5.3 USB 流与防卡死

| 文件 | 职责 |
| :--- | :--- |
| `src/wsdr_unwedge/bank_assembler.h/.cpp` | 主机侧银行重组；处理 unwedge 脉冲造成的重复 / 截断包 |
| `src/wsdr_unwedge/stream88xx.cpp` | 流循环调优：USB 3 LPM 关闭、Cut-D PHY、与 wifi-sdr 对接 |
| `src/fw/stream8822b.S` | RTL8822B 片上 MIPS16e2 流固件源码，SEND 宏内监视 C2H 卡死 |
| `generated/wsdr_fw/stream8822b.h` | 预生成 8822B 固件头（加载地址 `0x80000230`） |
| `generated/wsdr_fw/stream8822c.h` | 预生成 8822C 固件头（加载地址 `0x8003003c`） |

### 5.4 上游单通道遗留

| 文件 | 职责 |
| :--- | :--- |
| `src/main.cpp` | 单通道 `fpv-display` |
| `src/hud.h/.cpp` | 单通道 HUD |
| `src/config.h/.cpp` | 单通道 `UserConfig` INI |

这些文件仍被 `fpv_unit_tests` 使用。CMake 仅在 `FPV_BUILD_LEGACY_DISPLAY=ON` 时编译 `fpv-display`。

### 5.5 关键类型

**`SlotConfig`**：每路频点、制式、分集、增益、梳状滤波、平滑行、采样率、可选 USB `bus:port` 绑定。

**`QuadConfig`**：

- `config_version = 3`
- `slot_count` 1～8，默认 1
- `rx_mode`：`multi` / `sim40m` / `tdm`
- `usb_depth = 0` 表示自动：单卡模式或 1 路用 768，≥2 张已绑定网卡用 512
- `usb_timeout_ms = 200`
- `unwedge_us = -1`（auto）
- `allow_fallback = false`
- `vsync = false`
- `tdm_quad` 与 `rx_mode==tdm` 同步
- `tdm_min_dwell_ms = 250`
- `hud_visible = true`
- `auto_record.*`、`ffmpeg_path`、`ffmpeg_codec`、`diag_seconds`、`iq_seconds`
- 读到 v1/v2 配置时保留原 `slot_count`，并在界面提示可用 `--reset-config` 恢复单屏

**`ReceiverSlot` 主要接口**：`bind_adapter_async`、`unbind`、`tune`、`toggle_kind`、`step_channel`、`scan`、`cycle_diversity`、`toggle_dvr`、`take_screenshot`、`start_diag_capture`、`poll_status`、`pull_texture`、`copy_frame_from`、`push_external_frame`、`watch_raw_40m_safe`、`apply_tdm_hop`。

**`picture_hooks`（C 接口，供补丁后的第三方调用）**：

- `fpv_set_radio_usb_target` / `fpv_radio_usb_*`：多卡无竞态 USB 定位
- `fpv_usb_depth`：32～1024
- `fpv_usb_pkt_timeout_ms`：20～1000，默认 200
- `fpv_usb_unwedge_us`：`-1` auto，`0` 关闭，`>0` 微秒
- `fpv_allow_rate_fallback`
- `fpv_diag_start` / `fpv_diag_log_event`：HDZero 前端事件

**`RadioStatus` 主要字段**：打开状态、USB3、芯片、模式、锁定、FPS、延迟、丢帧、增益、天线、采样率、`bank_drops`、`ship_max_us`、模拟 SNR、HDZero EVM / 格式 / 宽高比。

---

## 6. 频点表

6 个波段 × 8 频道 = **48 频点**。频率单位 MHz。

| 波段 | 代码 | CH1 | CH2 | CH3 | CH4 | CH5 | CH6 | CH7 | CH8 |
| :--- | :--- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Raceband | R | 5658 | 5695 | 5732 | 5769 | 5806 | 5843 | 5880 | 5917 |
| Fatshark | F | 5740 | 5760 | 5780 | 5800 | 5820 | 5840 | 5860 | 5880 |
| Band E | E | 5705 | 5685 | 5665 | 5645 | 5885 | 5905 | 5925 | 5945 |
| Band B | B | 5733 | 5752 | 5771 | 5790 | 5809 | 5828 | 5847 | 5866 |
| Band A | A | 5865 | 5845 | 5825 | 5805 | 5785 | 5765 | 5745 | 5725 |
| Lowband | L | 5362 | 5399 | 5436 | 5473 | 5510 | 5547 | 5584 | 5621 |

也可直接输入 5080～6165 MHz。步进时会吸附到最近标准频点。

Raceband 频道间隔 37 MHz。双 HDZero 走 Narrow 17 MHz 时，相邻 Raceband 占用跨度 54 MHz，超出 40 MS/s 的 38 MHz 上限。Fatshark 相邻间隔 20 MHz，F1+F2 的 Narrow 跨度 37 MHz，可以进入 live 同时直收规划。

### 四路预设（互不重叠 Raceband）

| 槽位 | 频道 | 频率 | 制式 |
| :--- | :--- | :--- | :--- |
| 1 | R1 | 5658 | HDZero |
| 2 | R3 | 5732 | HDZero |
| 3 | R6 | 5843 | Analog |
| 4 | R8 | 5917 | Analog |
| 5 | R2 | 5695 | HDZero |
| 6 | R4 | 5769 | HDZero |
| 7 | R5 | 5806 | Analog |
| 8 | R7 | 5880 | Analog |

每路默认：分集 `combine`、自动增益、梳状滤波开、平滑行开、40 MS/s。

### 分屏网格

| 路数 | 网格 |
| :--- | :--- |
| 1 | 1×1 |
| 2 | 2×1 |
| 3～4 | 2×2 |
| 5～6 | 3×2 |
| 7～8 | 4×2 |

放大某一路时，该路占满顶栏与底栏之间的区域。

---

## 7. 构建

### 7.1 Windows（当前主路径）

依赖本机：

- Visual Studio 2022 Community
- 其自带 Clang / LLVM
- Ninja
- Python 3

`build_win.cmd` 流程：

1. 调用 `vcvars64.bat`
2. `python scripts\gen_ninja.py`
3. `ninja -f build\build.ninja -j 24`
4. 复制 `SDL3.dll` 和 `ffmpeg.exe` 到 `build\`
5. 将 `build\fpv-quadrx.exe`、`SDL3.dll` 与 `ffmpeg.exe` 复制到 `dist\`

`gen_ninja.py` 会：

1. 把第三方源码复制到 `build/patched/` 并打补丁，**不改** `third_party/` 原文件
2. 生成 `build/build.ninja`（路径相对项目根，避免中文父目录破坏命令行）
3. 编译静态库：`zlib`、`libusb_rawio`、`devourer`、`wsdrcore`、`kepyur_dsp`、`hdz_dsp`、`kepyur_radio`
4. 链接可执行文件：`fpv-quadrx`、`fpv_unit_tests`、`fpv_quad_tests`、`hdz_diag_replay`、`hdz_dual_replay`

编译器路径写死为：

```text
C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Tools\Llvm\x64\bin
```

Windows 依赖目录：

- `deps/libusb`
- `deps/libusb-src/libusb-1.0.29`
- `deps/sdl3/SDL3-3.2.10`
- `deps/zlib/zlib-1.3.1`
- `deps/stb/stb_truetype.h`

片上流固件默认使用 `generated/wsdr_fw/` 中的预生成头。若安装了 `mipsel-linux-gnu-as` 等工具，CMake 也可现场汇编。

### 7.2 CMake（macOS / Linux / 可选 Windows MinGW）

```bash
git submodule update --init third_party/kepyur
git -C third_party/kepyur submodule update --init third_party/wifi-sdr
git -C third_party/kepyur/third_party/wifi-sdr submodule update --init external/devourer

cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build -R fpv_unit_tests --output-on-failure
```

CMake 选项：

| 选项 | 默认 | 含义 |
| :--- | :--- | :--- |
| `FPV_BUILD_CLI_TOOLS` | OFF | 额外编译 `kp_live`、`kp_replay`、`wsdr_usbmode` |
| `FPV_BUILD_LEGACY_DISPLAY` | OFF | 额外编译单通道 `fpv-display` |
| `FPV_FETCH_SDL3` | OFF | 系统没有 SDL3 时用 FetchContent 拉取 3.2.10 |

CMake 会在配置阶段给 `receiver.cpp`、`watch_analog.cpp`、`radio.cpp` 打一部分补丁。

**重要差异：** 当前 `CMakeLists.txt` 的 `fpv-quadrx` 目标 **没有** 列入 `src/diag_capture.cpp`、`src/platform/win_libusb_env.cpp`、`src/ui_font.cpp`、`src/quad_settings_ui.cpp`、`src/auto_record_controller.cpp`、`src/dual_path_ui.cpp`、`src/rx_topology.cpp`、`src/dual_hd/*`。`fpv_quad_tests` 的 CMake 目标也缺少 `rx_topology.cpp`、`dual_path_ui.cpp`、`dual_hd/*`。因此 **Windows 上应以 Ninja 路径为准**；直接用现有 CMake 编 QuadRX 可能链接失败。CMake 的补丁集合也小于 Ninja（libusb RAW_IO、HDZero 抗马赛克、`retune_fast`、`RawDual` 等主要在 `gen_ninja.py`）。

CI（`.github/workflows/ci.yml`）仍按上游构建 macOS / Linux 的 `fpv-display` 与 `fpv_unit_tests`，不跑 `fpv_quad_tests`，也不产出 `fpv-quadrx`。

### 7.3 其他脚本

| 脚本 | 作用 |
| :--- | :--- |
| `scripts/check_usb_windows.ps1` | Windows USB 诊断 |
| `scripts/gen_ninja.py` | 生成 Windows Ninja 构建，并把第三方补丁写到 `build/patched/` |
| `scripts/synth_dual_hdz_iq.py` | 用两份 40 MS/s IQ 合成 80 MS/s 双路 HDZero 台架文件 |
| `scripts/gen-mips-fw.sh` | 从 `.S` 重新生成固件头 |
| `scripts/build-macos-app.sh` | 打包上游 `FPV Display.app` |
| `build-dmg.sh` | 上游 macOS DMG |

### 7.4 构建产物

Ninja 成功后典型产物：

```text
build/fpv-quadrx.exe
build/fpv_unit_tests.exe
build/fpv_quad_tests.exe
build/hdz_diag_replay.exe
build/hdz_dual_replay.exe
build/SDL3.dll
build/libusb-1.0.dll   （若构建脚本复制）
```

当前中文界面可执行文件是 `build\fpv-quadrx.exe`。`build_win.cmd` 成功后会把该 exe 与 `SDL3.dll` 复制到 `dist/`，因此重新编译后也可运行 `dist\fpv-quadrx.exe`。

`dist/` 中的可运行包：

- `fpv-quadrx.exe`（由最近一次成功构建复制）
- `SDL3.dll`
- `ffmpeg.exe`（Windows 录像用，来自 `deps/ffmpeg`）
- `ffmpeg-LICENSE.txt`
- `README_QUAD_CN.md`
- `check_usb_windows.ps1`
- `captures/diag_*`

---

## 8. 第三方补丁（Ninja 完整集）

补丁只写入 `build/patched/`。

| 源文件 | 改动 |
| :--- | :--- |
| `wifi-sdr/receiver.cpp` | 包超时改为 `fpv_usb_pkt_timeout_ms()`；USB3 且 ≥30 MS/s 时 `skip_late_us=160`；允许钩子覆盖 |
| `wifi-sdr/session.cpp` | Windows 上 `fw_table_offload=3`；可用 `WSDR_FW_TABLE_OFLD` 覆盖；RTL8822B 关闭 USB3 链路休眠 |
| `kepyur/watch_analog.cpp` | 注入 `smooth_lines`；40→20 MS/s 回退受 `fpv_allow_rate_fallback()` 控制 |
| `kepyur/radio.cpp` | 按实例打开指定 PID/bus/port；队列深度走 `fpv_usb_depth()`；状态 JSON 增加 `bank_drops`、`ship_max_us`；40 MS/s 时 gap fill 从 250 改为 19；去掉 Windows 不可用的 POSIX 头；增加 `retune_fast`、双 HDZero 前端、`watch_raw_40m` / `RawDual` |
| `kepyur/dsp/hdz/frontend.h/.cpp` | 抗马赛克：记录符号功率、坏符号、零功率、连续损坏；损坏或不完整帧一律丢弃，损坏条带不再放出；输出 `fpv_diag_*` 事件；可用 `FPV_HDZ_TRACE_SYMS` 跟踪前 30 帧符号。GUI 侧 HDZero 只在完整帧后刷新显示 |
| `kepyur/radio/rules.h` | HDZero AGC 滞回从约 85–260 放宽到 **60–300** rms，减轻 RTL8822B 在 8↔13 dB LNA 档位来回跳 |
| `libusb windows_winusb.c` | 对 `LIBUSB_WINUSB_RAW_IO` 列出的端点启用 RAW_IO |
| `libusb windows_common.c` | 提高 IOCP 线程优先级、MMCSS “Pro Audio”、批量完成 |
| `devourer/UsbTransport.cpp` | Windows 上 EP0 默认同步；仅当 `DEVOURER_USB_PIPELINE=1` 才允许异步 |
| 配套头文件 / `hdz.cpp` / `blocks.cpp` / `rules.cpp` | 复制到 `build/patched/`，保证所有编译单元看到同一套结构体 ABI |

第一方还自带 C2H unwedge：`src/wsdr_unwedge/*`、`src/fw/stream8822b.S`。`fpv_effective_unwedge_us()` 在 auto 模式下，USB 3 上一旦见过卡死，后续运行使用 100 µs 片上脉冲。

---

## 9. 使用方法

### 9.1 启动

在仓库根目录运行当前中文界面程序 `build\fpv-quadrx.exe`，或运行重新编译并复制后的 `dist\fpv-quadrx.exe`。窗口标题为 **FPV-QuadRX — 多路 HDZero / 模拟图传地面站**。顶栏为 **单屏 / 双屏 / 四屏 / 频点 / 设置 / 单卡双路 / 轮询 / 扫描USB / 垂直同步**，`O` 打开设置。顶栏左侧会显示 `多网卡并行`、`单卡双路真同时 40M`、`单卡双路待配对` 或 `单卡轮询：通道N · 非同时直收`。若不想沿用已保存的双屏 `tdm` 配置，加 `--reset-config`。

```powershell
.\build\fpv-quadrx.exe --list-devices
.\build\fpv-quadrx.exe
.\build\fpv-quadrx.exe --reset-config
.\build\fpv-quadrx.exe --slot 1:R1:hdz --slot 2:R3:hdz --slot 3:R6:hdz --slot 4:R8:hdz
.\build\fpv-quadrx.exe --slots 2
.\build\fpv-quadrx.exe --slots 6
.\dist\fpv-quadrx.exe
```

`--slot` 格式：`<N>:<频道或MHz>:<hdz|analog>`，N 从 1 开始。

### 9.2 命令行参数

| 参数 | 含义 |
| :--- | :--- |
| `--slots <1..8>` | 路数，默认 1 |
| `--slot <N>:<CH\|MHz>:<kind>` | 覆盖某一路 |
| `--list-devices` | 列出 libusb 可见的 WinUSB 网卡及拓扑警告 |
| `--stream-test <seconds>` | 无头 USB Bulk-IN 浸泡测试，见下方通过条件 |
| `--rate <20\|40\|80>` | `--stream-test` 采样率，默认 40。请求 80 不等于连续 80 MS/s 可用 |
| `--diag-capture <seconds>` | 无头诊断抓包，1～120 秒。`sim40m` 且频点可同收时抓 `raw_dual`；否则抓槽位 0 普通 `watch` |
| `--rx-mode <multi\|sim40m\|tdm>` | 覆盖已保存的 `rx_mode` |
| `--wait-lock <seconds>` | 诊断前等待锁定，默认 10 |
| `--iq-sec <seconds>` | 原始 IQ 时长，默认 2，0 关闭 |
| `--auto-record <seconds>` | GUI 首次锁定后自动诊断；帮助文本写默认 0=关闭 |
| `--usb-depth <32..1024>` | 每卡队列深度 |
| `--usb-timeout <20..1000>` | 超时毫秒，默认 200 |
| `--unwedge-us <auto\|0\|us>` | 片上 C2H 恢复，默认 auto |
| `--allow-fallback` | 允许反复 USB 故障时从 40 降到 20 MS/s |
| `--no-usb3-switch` | 跳过 USB 2→3 自动切换 |
| `--tdm-quad` | 启动时进入单卡分时轮询（`rx_mode=tdm`） |
| `--vsync` | 打开垂直同步 |
| `--fullscreen` | 启动即全屏 |
| `--no-hud` | 初始隐藏 HUD |
| `--output-dir <DIR>` | DVR / 截图 / 诊断输出目录 |
| `--reset-config` | 忽略已保存的 `quad_config.ini` |
| `-v` | 详细日志 |
| `-h` / `--help` | 帮助 |

可用 `--rx-mode multi|sim40m|tdm` 覆盖已保存拓扑。未指定时，用已保存的 `rx_mode`，或启动后点顶栏 **单卡双路**。

`--stream-test` 结束后由 `evaluate_stream_test()` 判定：必须 `done=true`；`coverage = banks / expected` ≥ 0.95；`drop_ratio = bank_drops / expected` < 0.05；`restarts` 必须为 0。全部满足才 `pass` 且退出码 0，否则退出码 1。gapped 80 MS/s 即使丢包很少，也会因为覆盖率不足失败。

### 9.3 键盘与鼠标（以 `main_quad.cpp` 为准）

| 操作 | 功能 |
| :--- | :--- |
| `1`～`8` / 单击标题栏 | 选中对应通道 |
| 多屏时单击画面 / `F` | 放大该路 / 再点返回分屏 |
| `ESC` | 关闭选择器，或退出放大 |
| `C` / `Space` / 顶栏 **频点** | 打开 / 关闭当前通道 48 频点选择器 |
| `M` | 当前通道 HDZero ↔ 模拟 |
| `[` / `]` 或 `↓` / `↑` | 上一 / 下一频道 |
| `S` | 扫描当前通道频段；`sim40m` 正在同时直收时拒绝扫描 |
| `A` | 分集：合并 A+B / 择优 / 单天线 A；`sim40m` 运行中固定单天线路径 A |
| `D` | 开始 / 停止诊断抓包。`sim40m` 且已进入 `RawDual` 时抓双路，不暂停同时直收 |
| `V` | 开始 / 停止当前通道 **DVR MP4**（需要 ffmpeg） |
| `P` | 保存当前通道 PNG 截图 |
| 顶栏 **单卡双路** | 切到双屏并进入 40 MS/s 同时直收；跨度不够时待配对；再点关闭 |
| 顶栏 **轮询** 或 `T` | 开关单卡 TDM |
| `R` / 顶栏 **扫描USB** | 重新扫描并绑定新插入的网卡 |
| `H` | 显示 / 隐藏 HUD |
| `O` | 打开 / 关闭设置 |
| 顶栏垂直同步按钮 | 开关 VSync |
| `F11` | 窗口全屏 |
| `Q` | 保存配置并退出 |

底栏帮助行会写：`D诊断抓包  V录像  O设置  单卡双路按钮  T单卡轮询`。当前代码里 **`D` 是诊断抓包，`V` 才是 DVR**。

### 9.3.1 如何确认单卡双路有没有打开

看这三处即可：

1. 顶栏左侧状态：多网卡时是 `多网卡并行`；单卡双路同收时是 `单卡双路真同时 40M · … (LO …M)`；跨度不够时是 `单卡双路待配对 · 请选绿框邻频或点一键配对`。
2. 顶栏 **轮询** 才是分时切换。轮询打开后，当前路标 **轮询接收**，另一路标 **轮询冻结**。
3. 单卡双路待配对时，第二路会写出实测跨度与 38 MHz 上限，提示 `同时直收请用 Narrow 17MHz + F1/F2 类 20MHz 邻频，Wide 540p90 请切轮询(TDM)`，并提供 **切到轮询(TDM)**。

设置 → **硬件与接收** 的单卡状态行与顶栏使用同一句 `rx_topology_status_cn` 文案。

当前保存配置是槽位 1 = R2、槽位 2 = R1、`rx_mode=tdm`。这一对超出 40 MS/s 窗口；若改开单卡双路，会停在待配对，第二路不会出图。只有轮询会轮流刷新两路，非当前路冻帧。

### 9.3.2 中文界面与设置

HUD 用 stb_truetype 绘制中文，优先加载 `C:\Windows\Fonts\msyh.ttc`，其次 `msyh.ttf`，再其次 `simhei.ttf`。按 `O` 或点 **设置** 打开三页：

- **基础与画面**：HUD、垂直同步、模拟梳状滤波 / 平滑行、分集
- **硬件与接收**：USB 队列、超时、卡死复位、40→20 回退、单卡双路状态、采样率
- **录制与诊断**：ffmpeg 检测、自动录制、ffmpeg 路径和编码参数

### 9.4 配置持久化

配置文件路径：

```text
SDL_GetPrefPath("FPV-QuadRX", "FPV-QuadRX") / quad_config.ini
```

若无法取得偏好目录，则回退到当前目录的 `quad_config.ini`。退出或改频、改制式、改分集、改 HUD、改 TDM 时自动保存。

主要键：

```text
config_version=3
slot_count=1
usb_depth=0
usb_timeout_ms=200
unwedge_us=-1
allow_fallback=0
vsync=0
rx_mode=multi
tdm_quad=0
tdm_min_dwell_ms=250
hud_visible=1
output_dir=
ffmpeg_path=
ffmpeg_codec=
diag_seconds=10
iq_seconds=2
auto_record.enabled=0
auto_record.mode=dvr
auto_record.kind=all
auto_record.band_mask=63
auto_record.channels=
auto_record.slot_mask=255
auto_record.lock_hold_ms=800
auto_record.unlock_grace_ms=3000
auto_record.max_segment_sec=0
auto_record.cooldown_sec=5
auto_record.snapshot_on_lock=0
auto_record.disk_min_free_mb=1024
slot1.ch=R1
slot1.mhz=5658
slot1.kind=hdzero
slot1.diversity=combine
slot1.gain_auto=1
slot1.gain_db=15
slot1.comb=1
slot1.smooth_lines=1
slot1.rate_msps=40
slot1.usb_key=bus:port
```

增益限制在 −1～49 dB。采样率只接受 20 或 40。从 v1 配置读到旧默认 `unwedge_us=100` 时，会迁移为 `-1`（auto），避免在正常 Windows 主机上误触发 RX-DMA 复位。旧文件只有 `tdm_quad=1`、没有 `rx_mode` 时，加载后迁移为 `tdm`。

2026-12-22 02:25 之后的实际保存文件是双屏、`rx_mode=tdm`、槽位 R2+R1、`vsync=1`。

### 9.5 输出目录

未指定 `--output-dir` 时，GUI 默认写到可执行文件旁的 `captures/`。单通道遗留逻辑的默认目录是 `~/Videos/FPV-Display`（macOS 为 `~/Movies/FPV-Display`）。

DVR 文件名形如 `fpv_YYYYMMDD_HHMMSS_<CH>_<MHz>MHz`。ffmpeg 查找顺序：设置中的路径、环境变量 `FPV_FFMPEG`、可执行文件旁的 `ffmpeg.exe`、PATH、macOS Homebrew 常见路径。编码器附加参数可用 `FPV_FFMPEG_CODEC`。

### 9.6 环境变量

| 变量 | 作用 |
| :--- | :--- |
| `LIBUSB_WINUSB_RAW_IO` | WinUSB RAW_IO 端点列表；未设置时程序默认 `0x84`；设为空字符串可关闭 |
| `WSDR_SKIP_LATE_US` | 覆盖过期包跳过阈值 |
| `WSDR_WEDGE_US` | 覆盖 unwedge 微秒数 |
| `WSDR_FW_TABLE_OFLD` | 固件表卸载级别 |
| `DEVOURER_USB_PIPELINE` | 设为 `1` 才允许 Windows 异步 EP0 |
| `FPV_FFMPEG` | ffmpeg 路径 |
| `FPV_FFMPEG_CODEC` | 额外编码参数 |
| `FPV_HDZ_TRACE_SYMS` | HDZero 前端符号跟踪 |

---

## 10. USB 3 稳定性要点

详细分析见 `docs/usb3-stability.md`。与 QuadRX 直接相关的结论：

1. **银行大小**：8192 个复采样 = 64 KiB。40 MS/s 时一银行 204.8 µs；20 MS/s 时 409.6 µs。每银行 5 次 Bulk-IN（4×16376 B 数据 + 192 B 拖车）。
2. **队列深度**：单路以及单卡模式默认 768。多网卡自动 512。HUD 上 `D:` 增长时可试 768；追求更低延迟可试 256。过浅队列在上游实测中更容易误超时。
3. **超时**：默认 200 ms。
4. **40→20 回退默认关闭**。20 MS/s 时 C2H 卡死往往更频繁，且接收带宽从 BW40 收到 BW20。
5. **`--unwedge-us auto`**：正常主机保持 0，避免误脉冲造成丢包和马赛克；检测到约 200 ms C2H 卡死后才启用 100 µs 恢复。个别会卡死的主控可手动 `--unwedge-us 100` 或 `300`。
6. **USB 3 LPM**：启动流之前关闭 U1/U2。RTL8822B Cut-D 会写 USB 3 PHY 均衡参数。
7. **物理连接**：延长线、劣质扩展坞、接触不良会造成非整包传输和持续掉银行。优先主板原生 USB 3 / USB-C。

射频过载也会造成 HDZero 马赛克：天线与网卡距离过近（小于约 50 cm）且发射功率过高时，前端会削顶。测试时建议 VTX 用 25 mW / Pit Mode，保持 1 米以上距离。

---

## 11. 诊断抓包与离线回放

### 11.1 如何抓

- GUI：选中通道后按 `D`
- 首次锁定自动抓：`--auto-record`
- 无头：`--diag-capture <秒> [--wait-lock 秒] [--iq-sec 秒]`

`sim40m` 已进入 `RawDual` 时，按 `D` 或 `--diag-capture` 会继续同时直收，`summary.txt` 与 `status.jsonl` 写 `mode=raw_dual`、LO、两路帧数/锁定/EVM/`block_edge` 和总 `bank_drops`，并异步保存两路周期 PNG。待配对时仍抓槽位 0 的普通 `watch`。现有 2026-12-22 诊断目录里的 `raw_iq.json` 若写 `source=kepyur watch`，表示那份 IQ 不是 `RawDual` 原始双路流。

会话目录：

```text
{base_dir}/diag_YYYYMMDD_HHMMSS/
```

### 11.2 产物

| 文件 | 内容 |
| :--- | :--- |
| `frontend_events.csv` | HDZero 前端事件：`t_ms,event,mode,row0,row1,n_cells,...`。事件含 `strip_emit`、`strip_skip`、`frame_emit`、`frame_drop_*`、`lock` / `unlock` |
| `status.jsonl` | 每行 `{"t_ms":...,"status":{...}}`，最高约 10 Hz |
| `visual_frames.csv` | `t_ms,frame_idx,w,h,block_edge,chroma_sat,frame_diff,png_tag` |
| `frames/*.png` | 每 0.5 s 一张周期图；异常帧另存，最多 25 张 |
| `raw_iq.cs16` / `raw_iq-b.cs16` / `raw_iq.json` | 双天线 int16 IQ |
| `video.mp4` | 找到 ffmpeg 时录制 |
| `summary.txt` | 汇总 |

画面指标：

- `block_edge`：8 像素块边界亮度差 / 块内亮度差，用于衡量块状马赛克
- `chroma_sat`：高饱和像素比例
- `frame_diff`：降采样后的帧间差

实时抓包的异常判定（相对滑动基线）：

- `block_edge > max(1.45, 基线 × 1.55)`
- 或 `frame_diff > max(25.0, 基线 × 2.2)`
- 或 `chroma_sat > 基线 + 0.15`

异常 PNG 文件名带 `_ANOM_e<edge>_d<diff>`。

### 11.3 离线回放

```text
build\hdz_diag_replay.exe <raw_iq.cs16> [--b raw_iq-b.cs16] [--csv out.csv] [--seconds S] [--max-print N] [--strips N]
build\hdz_dual_replay.exe <dual_iq.cs16>
```

`hdz_diag_replay` 按 40 MS/s、每块 8192 对 IQ 重跑 `hdz::FrontEnd`。回放工具的马赛克判定是：

```text
edge > 1.8  或  sat > 0.18
```

这与实时抓包的自适应阈值不同。

`hdz_dual_replay`：80 MS/s 输入走 `DdcDecim2` 抽到 40 MS/s；40 MS/s 输入走 `DdcKeep40`，保持 40 MS/s。

### 11.4 仓库内已有抓包

| 目录 | 结果摘要 |
| :--- | :--- |
| `captures/diag_20261221_220149` | R7 / 5880 MHz HDZero，10 s，**0 帧**，有 IQ，无 MP4 |
| `captures/diag_20261221_224232` | 同上，5 s，**0 帧**，未录 IQ |
| `dist/captures/diag_20261221_231226` | 10 s，**811 帧** 720×536，`block_edge_max=2.611`，4 张异常图 |
| `dist/captures/diag_20261221_232121` | 10 s，**774 帧** 720×536，`block_edge_max=2.912`，`frame_diff_max=90.3`，3 张异常图 |

后两次已经能出图，但仍有周期性块效应 / 帧差尖峰。早期两次只有状态、没有画面，说明当时链路未锁定或前端未出帧。这些抓包是后续抗马赛克回归的基线，不是“已经完全干净”的结论。

2026-12-22 仍保留的主要会话见 `docs/单卡双路-最新记录-20261222.md`：

| 目录 | 结果摘要 |
| :--- | :--- |
| `dist/captures/diag_20261222_004046` | R7 `watch`，742 帧，结束时锁定，15 张异常图 |
| `dist/captures/diag_20261222_004123` | R2 `watch`，无 `summary.txt`；曾锁定，结束时失锁；目录内 20 张异常 PNG |
| `dist/captures/diag_20261222_011553` | R7 `watch`，640 帧，6 张异常图 |
| `dist/captures/diag_20261222_013408` | 目前最新 GUI 诊断，R7 `watch`，741 帧，1 张异常图 |

02:01–02:05 另有无头 `watch` 探测（`r2_probe_now`、`scan_now_R1`–`R8`、`r2_probe_now2`、`r1_probe_now2`、`r7_probe_now2`），全部 0 帧、未锁定。这些抓包都不是 `raw_dual`。R2 那次的异常与失锁只记录现象，本文不判定根因。

`captures/` 下还有 `replay_*.csv`、`trace_syms.txt`，用于对照回放与符号跟踪。

---

## 12. 测试

均不需要真实网卡（`hdz_diag_replay` / `hdz_dual_replay` 需要事先抓好的 IQ 文件）。`--stream-test` 需要真实网卡。

| 程序 | 覆盖 |
| :--- | :--- |
| `fpv_unit_tests` | 频点解析、状态 JSON、`BankAssembler`、PNG / 录像辅助、单通道配置、USB 钩子、拓扑辅助 |
| `fpv_quad_tests` | 网格布局与点击、默认 1 路、INI v3 与 `rx_mode` 迁移、TDM 调度与 `tick_live`、`--stream-test` 门限、单卡双路状态文案、live 40 MS/s 规划、`DdcDecim2` / `DdcKeep40`、`RxSessionStateMachine`、`SimultaneousDualRx` 重配置、自动录制、并发 USB 目标注册 |
| `hdz_diag_replay` | 离线 HDZero 解码与马赛克统计 |
| `hdz_dual_replay` | 离线双路 HDZero：80 MS/s 走抽取 DDC，40 MS/s 走 keep-rate DDC |

运行示例：

```powershell
.\build\fpv_unit_tests.exe
.\build\fpv_quad_tests.exe
.\build\fpv-quadrx.exe --stream-test 8 --rate 40
.\build\hdz_diag_replay.exe .\dist\captures\diag_20261222_013408\raw_iq.cs16 --csv replay.csv
.\build\hdz_dual_replay.exe .\dist\captures\dual_hdz_synth\dual_eq.cs16
```

CMake / CTest 目前只注册了 `fpv_unit_tests` 和 `fpv_quad_tests`，且 CMake 的 QuadRX 源列表不完整。`hdz_diag_replay` 与 `hdz_dual_replay` 由 Ninja 构建。

本次文档更新没有重新跑上述测试，因此不把历史通过记录写成新的实测结果。

---

## 13. 依赖一览

| 依赖 | 位置 | 用途 |
| :--- | :--- | :--- |
| kepyur | `third_party/kepyur` | Radio、模拟 DSP、HDZero DSP |
| wifi-sdr | `third_party/kepyur/third_party/wifi-sdr` | RTL88xx 会话与接收 |
| devourer | `.../wifi-sdr/external/devourer` | USB HAL，仅启用 8822B/C/E |
| libusb 1.0 | `deps/libusb` 与 `deps/libusb-src` | WinUSB 访问；Ninja 使用打过 RAW_IO 补丁的静态库 |
| SDL3 3.2.10 | `deps/sdl3` | 窗口、渲染、输入 |
| zlib 1.3.1 | `deps/zlib` | PNG |
| stb_truetype | `deps/stb/stb_truetype.h` | 中文 HUD 字体光栅化 |
| ffmpeg | `deps/ffmpeg/ffmpeg.exe`，构建时复制到 `build\` 与 `dist\` | MP4 录像 |
| C++20 | — | 语言标准 |
| winmm | Windows | `timeBeginPeriod` |

许可证均为 GPL-2.0 兼容链：本项目、kepyur、wifi-sdr、devourer、fpvDROID 移植代码。

---

## 14. 已知限制与文档差异

1. **一路网卡的 40 MS/s 同时直收只覆盖窄跨度频点对。** 双 HDZero 按 Narrow 规划，占用跨度须不超过 38 MHz。R1+R2 这类 Raceband 邻频超出窗口。80 MS/s 连续采集仍不可用。更宽的同时接收需要两张网卡。
2. **双 HDZero 的 `sim40m` 按 Narrow 规划。** 图传若仍是 540p90 / 720p60 Wide，即使频点跨度看起来接近，也可能锁不住。
3. **HDZero 40 MS/s 必须 USB 3。** USB 2 会标 `USB2!`。
4. **多路 HDZero 不要挤在同一条 5 Gbps 根控制器上。**
5. **8812CU / 8812EU 仍是实验支持。**
6. **DVR / 诊断 MP4 依赖 ffmpeg。** Windows 包会带上 `ffmpeg.exe`。此前抓包因系统 PATH 中没有 ffmpeg 而未生成 MP4。
7. **Windows 完整功能以 Ninja 构建为准。** CMake 的 QuadRX 目标缺少诊断、中文字体、设置、自动录制、拓扑状态机和双路模块，补丁也不完整。
8. **CI 仍是上游 fpv-display 流程。**
9. **`README.md`、`docs/setup-platforms.md`、`docs/usb3-stability.md` 仍以上游单通道 / macOS 为主。** QuadRX 操作以本文和 `README_QUAD_CN.md` 为准，冲突时以源码为准。
10. **设置页硬件状态已与顶栏对齐。** 它读取当前 `rx_mode` 与 `RxSessionStateMachine`，不再只看旧的 `tdm_quad`。
11. **`--unwedge-us auto`：** 未见卡死前为 0，见过卡死后在 USB 3 上启用 100 µs。
12. **HDZero 马赛克曾能直接上屏。** 旧路径会立刻绘制条带，并且连续损坏 6 帧后仍放出坏帧。2026-12-22 已改为损坏帧一律丢弃，HDZero 只在完整帧到达后刷新显示。02:26 之后的 R1 复测没有锁定画面，修复后的 live 对照还要等图传重新锁定。
13. **现有 2026-12-22 抓包仍全部是单路 `watch`。** 代码已允许在 `RawDual` 下抓 `mode=raw_dual`，但仓库里还没有这样的真机记录。
14. **当前保存配置是 R2+R1 + `tdm`。** 这组频点若改开单卡双路会待配对。要用单卡同时直收，需改到绿框邻频，例如 F1+F2，并确认两台图传都是 540p60 窄带。R1+R2 要同时低延迟接收，需要两张网卡。
15. **旧 `dist\fpv-quadrx.exe` 曾长期落后于 `build\`。** 现在 `build_win.cmd` 会在编译成功后复制 exe 和 `SDL3.dll` 到 `dist\`。若界面仍是英文，先确认启动的是刚编过的程序。

---

## 15. 建议的日常工作流

1. 插好 USB 3 网卡，确认已换成 WinUSB。
2. 运行 `check_usb_windows.ps1`，确认 `WinUSB` 和 `SSxx`。
3. 用 `build_win.cmd` 编译后运行 `build\fpv-quadrx.exe`，或运行复制到 `dist\` 后的 `dist\fpv-quadrx.exe`。
4. `build\fpv-quadrx.exe --list-devices` 确认 libusb 能看到网卡。
5. 需要时先跑 `.\build\fpv-quadrx.exe --stream-test 8 --rate 40`，确认 coverage / drop_ratio / restarts 门限通过。
6. 启动地面站。多路同时低延迟就插对应数量的网卡。只有一张卡时，要同时看两路就开 **单卡双路**，并选绿框邻频、确认图传为 540p60 窄带；R1+R2 这类 Raceband 邻频只能开 **轮询** 轮流检查，画面会按驻留窗口刷新。
7. 出图异常时按 `D` 抓诊断包，再用 `hdz_diag_replay` 回放 `raw_iq.cs16`。`sim40m` 已进入 `RawDual` 时，这次抓包是双路 `raw_dual`。
8. 改代码后重新运行 `python scripts\gen_ninja.py` 再 `ninja -C build`，因为补丁在生成阶段写入 `build/patched/`。

---

## 16. 关键常量速查

| 项目 | 值 |
| :--- | :--- |
| 频点数 | 48（6×8） |
| 采样率 | live 接收 40 或 20 MS/s；`sim40m` 采集与 DDC 输出都是 40 MS/s；`--stream-test --rate 80` 可请求 80，当前 RTL8822BU 连续 80 MS/s 未通过 |
| live 40 MS/s 双路跨度上限 | 38 MHz；LO 边缘偏移上限 19.5 MHz |
| 双 HDZero live 带宽假设 | Narrow 17 MHz，低通 9.5 MHz |
| 默认路数 | 1 |
| 最大路数 | 8 |
| USB 深度 | 单卡 / 单路 768，多网卡 512；可调 32～1024 |
| USB 超时 | 200 ms |
| 银行 | 8192 IQ 对，40 MS/s 下 204.8 µs |
| TDM 驻留 | 双屏：模拟 220 ms / HDZero 280 ms；`tick_live` 最小驻留默认 250 ms；其他路数：模拟 500 ms / HDZero 700 ms（已锁定） |
| `retune_fast` | 仅双槽 HDZero 40 MS/s 且分集相同的 TDM 快跳；换频后丢约 20 bank |
| `--stream-test` 通过 | `done` 且 coverage ≥ 0.95 且 drop_ratio < 0.05 且 restarts = 0 |
| 单卡双路 live | `sim40m`：跨度合格时 40 MS/s 同时直收，否则待配对 |
| 默认窗口 | 1440×860 |
| 配置版本 | 3 |
| 当前保存 `rx_mode` | `tdm` |
| unwedge 默认 | `-1`（auto） |
| 许可证 | GPL-2.0-only |
