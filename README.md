# AeroGrid-FPV

> 跨平台原生多路低延迟 5.8 GHz FPV 图传地面站（支持 **HDZero 数字图传 + 飞控 OSD 解码叠加** 与 **模拟图传 NTSC / PAL**）  
> Cross-platform, multi-channel, low-latency 5.8 GHz HDZero & Analog FPV SDR Ground Station (Windows / macOS)

**AeroGrid-FPV**（原开发代号 `FPV-QuadRX`，基于开源项目 [nkozawa/fpv-display](https://github.com/nkozawa/fpv-display) 深度改良优化）可将廉价的 Realtek **RTL8812BU / RTL8822BU** USB 3.0 无线网卡（如 **TP-Link Archer T3U Plus**）变成高性能多路 5.8 GHz SDR 图传接收地面站。

---

## 一、下载与版本说明

| 平台 | 文件 | 当前状态 | 使用说明 |
| :--- | :--- | :--- | :--- |
| **Windows (x64)** | `AeroGrid-FPV-win64.zip` | ✅ **开箱即用（免安装）** | 解压后完成一次 Zadig `WinUSB` 驱动替换即可直接双击 `fpv-quadrx.exe` 使用（已内置 `SDL3.dll`、`ffmpeg.exe`、Betaflight OSD 字库 `osd/BTFL_000.bmp` 及 USB 诊断脚本） |
| **macOS (Apple Silicon / M1–M4)** | `AeroGrid-FPV-macOS-arm64.zip` | ✅ **开箱即用（`.app` 打包版）** | 适用于 **macOS 13+** Apple Silicon 芯片，解压后如遇门禁提示先执行 `xattr -dr com.apple.quarantine "FPV-QuadRX.app"` 即可直接双击打开；无需 Zadig，已内置 SDL3、libusb、FFmpeg 与 Betaflight OSD 字库 |
| **macOS (Intel `x86_64` / 自行编译)** | `AeroGrid-FPV-macOS-src.zip` | 🛠️ **源码编译包** | Intel Mac 或开发者如需自行编译，请下载源码包并在 macOS 13+ 上执行 `./scripts/build-macos-quadrx.sh` |

请前往 **[GitHub Releases](https://github.com/xizhexu-svg/AeroGrid-FPV/releases)** 下载对应压缩包。

---

## 二、核心特性

> **核心硬件原则：单卡只能一路，多卡才能多路**
> - **单卡只能一路**：1 张 RTL8812BU / RTL8822BU 网卡同一时刻只能锁定 1 个频点，**只能实时接收 1 路图传**；**无法实现单卡双路同时直收**，单卡看双路/多路本质上只能算**单卡分时轮询（TDM）**（交替切频、另一路冻结，仅适合检查画面，不适合同时低延迟飞行）。
> - **多卡多路**：想要几路同时低延迟接收，就需要插几张独立 USB 3.0 网卡（**1 卡 1 路、2 卡 2 路、4 卡 4 路，最高支持 8 卡 8 路**）。

- **1~8 路多网卡真正并行低延迟接收**：插入多张 RTL8812BU / RTL8822BU USB 3.0 网卡时，每张网卡拥有独立的 `kp::Radio`、DSP 管线、GPU 纹理和 DVR 录像，互不阻塞。Windows 端按核轮询亲和性绑定（跳过 CPU 0 留给 UI/系统中断），默认关闭 VSync 并使用 `timeBeginPeriod(1)` 1ms 定时精度与局部条带（dirty-strip）纹理上传压低显示延迟。
- **单卡分时轮询双路 / 多路监看（TDM）**：受单张 RTL8812BU / RTL8822BU 芯片硬件带宽与单 LO 限制，**无法实现真正的单卡双路同时直收**；仅插入 1 张网卡时，只能通过**单卡轮询双路 / 多路**（点顶栏 **轮询**、按 `T` 或启动加 `--tdm-quad`）分时切换频点监看（当前接收路标「轮询接收」，其余路冻结上一帧，仅适合检查画面，不适合同时低延迟飞行）。真正多路同时低延迟接收必须插入多张独立 USB 3.0 网卡（1 卡 1 路）。
- **HDZero 数字图传增强与 Betaflight 飞控 OSD**：
  - 解码 HDZero 伴随数据链路（含 misaligned `place_` 卡死修复），将飞控 OSD 字符与 VTX 状态实时叠加至画面（默认开启，可按 `I` 开关）。
  - 防马赛克优化：坏帧 / 零包丢弃保护（避免花屏上屏）、无效亮度块邻块修补、偏频 DC-Notch 1 阶 HPF 自适应逆滤波、宽滞后 AGC 减少 RTL8822B LNA 阶跃抖动。
  - C2H RX-DMA 自适应防卡死恢复（`--unwedge-us auto`），正常主机保持关闭避免误触发丢包，检测到约 200 ms 卡死才在 USB 3 上启用恢复。
- **模拟图传（NTSC / PAL 彩色）**：3 行自适应梳状滤波（去除 OSD 彩色毛边）、5 方向边缘自适应去隔行（ELA）与 DC 盲点修复。
- **交互界面与 DVR 工具**：
  - 48 频点可视化选择器（`C` / `Space`）、中文化顶栏（单屏 / 双屏 / 四屏 / 频点 / 设置 / 单卡双路 / 轮询 / 扫描USB / 垂直同步）。
  - 内置 DVR MP4 录像（调用程序旁 `ffmpeg.exe` 或系统 `ffmpeg`）、PNG 截图与诊断抓包（`D`）。
- **Windows 低延迟 USB 优化**：静态编译定制 `libusb 1.0.29`，支持 WinUSB `RAW_IO`、IOCP 线程 `THREAD_PRIORITY_TIME_CRITICAL` + MMCSS `Pro Audio` 与批量完成队列 `GetQueuedCompletionStatusEx`。

---

## 三、支持硬件

| VID:PID | 型号 / 芯片 | 说明 |
| :--- | :--- | :--- |
| `0BDA:B812` | 通用 RTL8812BU / RTL8822BU | 主力推荐芯片 |
| `2357:0138` | TP-Link Archer T3U Plus (RTL8822BU) | 已验证 USB 3 / 40 MS/s 连续接收 |
| `2357:0115` | TP-Link Archer T4U v3 | 支持 |
| `2357:012D` | TP-Link Archer T3U | 支持 |
| `0BDA:C812` | RTL8812CU | 实验性（偏 USB 2） |
| `0BDA:A81A` | RTL8812EU | 实验性（偏 USB 2） |

> **重要提示**：
> - **单卡只能一路，多卡才能多路**：一块 RTL8812BU / RTL8822BU 芯片同一时刻只能锁定一个中心频点（最高 ~40 MHz 带宽），**无法实现真正的单卡双路同时直收**（单卡双路本质上只能做**单卡分时轮询双路**）。**1 卡 = 1 路，2 卡 = 2 路，4 卡 = 4 路，真正多路同时低延迟接收需要对应数量的独立 USB 3.0 网卡**。
> - **HDZero 必须插在原生 USB 3.0（5 Gbps / SuperSpeed，`SSxx`）接口**。插在 USB 2.0 口、普通延长线或劣质扩展坞上会显示红色 `USB2!` 警告并严重花屏/马赛克。
> - 多卡同时接收 3~4 路 HDZero 时，建议分散插入主板不同侧的 USB 3.x 主控制器，或使用独立主控的 PCIe USB 3.0 扩展卡。

---

## 四、Windows 快速上手（免安装版）

### 1. 解压压缩包
将 `AeroGrid-FPV-win64.zip` 解压到任意英文路径或无特殊权限的目录（不要直接在压缩包内双击运行）。

### 2. 运行 USB 诊断脚本（必做）
在解压目录中打开 PowerShell 运行：

```powershell
powershell -ExecutionPolicy Bypass -File .\check_usb_windows.ps1
```

重点确认：
- **驱动服务** 必须为 **`WinUSB`**（若为 `RtlWlanu`，请按下一步替换）
- **ACPI 端口** 应为 **`SSxx`（USB 3.0 SuperSpeed）**；若是 `HSxx`（USB 2.0 HighSpeed），请更换主板蓝色 USB 3.0 / USB-C 接口。

### 3. 用 Zadig 切换 WinUSB 驱动（每张网卡仅需一次）
1. 下载并打开 [Zadig](https://zadig.akeo.ie/)
2. 菜单点击 **Options → List All Devices**
3. 下拉选择 `Realtek 8812BU Wireless LAN ...`（确认 VID:PID 为 `0BDA:B812` 或 `2357:0138` 等）
4. 右侧目标驱动选择 **`WinUSB`**，点击 **Replace Driver**
5. *如何恢复普通 Wi-Fi 上网*：设备管理器 → 通用串行总线设备 → 右键卸载该设备（勾选删除驱动程序）→ 重新拔插网卡即可恢复。

### 4. 启动程序
直接双击 `fpv-quadrx.exe`，或在命令行指定参数启动：

```powershell
# 查看 libusb 可见的 WinUSB 网卡与 USB 拓扑警告
.\fpv-quadrx.exe --list-devices

# 默认启动（默认单屏，若存在已保存配置则自动恢复）
.\fpv-quadrx.exe

# 忽略已保存的 quad_config.ini，回到默认单屏
.\fpv-quadrx.exe --reset-config

# 自定义 4 路全部 HDZero
.\fpv-quadrx.exe --slot 1:R1:hdz --slot 2:R3:hdz --slot 3:R6:hdz --slot 4:R8:hdz

# 自定义 4 路全部模拟
.\fpv-quadrx.exe --slot 1:R1:analog --slot 2:R3:analog --slot 3:R6:analog --slot 4:R8:analog

# 指定槽位数量（支持 1~8 路）
.\fpv-quadrx.exe --slots 2
.\fpv-quadrx.exe --slots 6

# 单张网卡开启 TDM 轮询监看
.\fpv-quadrx.exe --tdm-quad
```

更多细节可查看 [README_QUAD_CN.md](README_QUAD_CN.md)。

---

## 五、macOS 使用与编译指南

### 方式一：Apple Silicon（M1 / M2 / M3 / M4）免编译直接使用（推荐）

1. 前往 [Releases](https://github.com/xizhexu-svg/AeroGrid-FPV/releases) 下载 **`AeroGrid-FPV-macOS-arm64.zip`** 并解压（要求 **macOS 13+**）。
2. 如首次双击时系统提示“无法打开”或“已损坏”，请在终端中对解压出的应用执行一次移除隔离属性命令：
   ```bash
   xattr -dr com.apple.quarantine "FPV-QuadRX.app"
   ```
   （如不在当前目录，可先输入 `xattr -dr com.apple.quarantine ` 后直接把 `FPV-QuadRX.app` 拖入终端窗口再回车。）
3. 双击 `FPV-QuadRX.app` 或执行 `open "FPV-QuadRX.app"` 启动。
4. 插入 RTL8812BU / RTL8822BU USB 3.0 网卡即可接收；**macOS 无需 Zadig**，冷启动若网卡枚举成 USB 2，程序会自动尝试切到 USB 3（HDZero 必须运行在 USB 3 下）。录像和截图默认保存到 `~/Movies/FPV-QuadRX`。

### 方式二：Intel Mac (`x86_64`) 或从源码自行编译

#### 1. 安装依赖（Homebrew）
```bash
brew install cmake pkg-config libusb sdl3 ffmpeg
```
（`ffmpeg` 用于 MP4 DVR 录像；若检测到 Homebrew 的 `ffmpeg`，打包脚本会一并打入 `.app`。）

#### 2. 获取源码
- **方式 A**：解压 `AeroGrid-FPV-macOS-src.zip` 并进入解压目录（源码包已包含子模块代码，无需再执行 `git submodule update`）。
- **方式 B**：克隆 GitHub 仓库并初始化嵌套子模块：
  ```bash
  git clone https://github.com/xizhexu-svg/AeroGrid-FPV.git
  cd AeroGrid-FPV
  git submodule update --init third_party/kepyur
  git -C third_party/kepyur submodule update --init third_party/wifi-sdr
  git -C third_party/kepyur/third_party/wifi-sdr submodule update --init external/devourer
  ```

#### 3. 一键编译并打包 `.app`
```bash
chmod +x scripts/build-macos-quadrx.sh scripts/build-macos-app.sh
./scripts/build-macos-quadrx.sh
```

成功后生成：
- `build-macos/FPV-QuadRX.app`
- `dist/FPV-QuadRX-macOS-arm64.zip` 或 `dist/FPV-QuadRX-macOS-x86_64.zip`

#### 4. 启动与查看设备
```bash
open "build-macos/FPV-QuadRX.app"
# 如系统提示无法打开：
xattr -dr com.apple.quarantine "build-macos/FPV-QuadRX.app"
# 查看设备：
./build-macos/fpv-quadrx --list-devices
```

详见 [README_MAC_CN.md](README_MAC_CN.md)。

---

## 六、常用快捷键与鼠标操作

| 按键 / 操作 | 功能 |
| :--- | :--- |
| `1` ~ `8` / 单击标题栏 | 选中对应通道（青色高亮边框） |
| 多屏时单击画面 / `F` / `ESC` | 放大该路 / 返回当前分屏 |
| `C` / `Space` | 打开/关闭当前通道的 48 频点可视化选择器 |
| `M` | 切换当前通道制式：**HDZero ↔ 模拟（Analog）** |
| `[` / `]` 或 `↑` / `↓` | 微调切换上/下一个频道 |
| `S` | 扫描当前通道所在频段 |
| `A` | 切换天线分集模式：**合并 / 择优 / 单天线** |
| `D` | 开始/停止诊断抓包 |
| `V` | 开始/停止当前通道 DVR MP4 录像 |
| `P` | 保存当前通道 PNG 截图 |
| 顶栏 **单卡双路** | （实验性残留入口，硬件无法实现真正单卡双路同时直收；单卡双路监看请使用 **轮询** / `T`） |
| 顶栏 **轮询** / `T` | 开启/关闭单网卡 TDM 轮询双路 / 多路监看模式 |
| `R` | 重新扫描并绑定新插入的 WinUSB 网卡 |
| `H` | 显示/隐藏 HUD 叠加层 |
| `I` | 打开/关闭 HDZero 飞控 OSD 叠加（默认开） |
| `O` | 打开/关闭设置面板 |
| `F11` | 窗口全屏切换 |
| `Q` | 保存配置并退出 |

---

## 七、防马赛克 / 降延迟排查清单

1. **检查 USB 2.0 (`HSxx`)**：HDZero 需要 ~40 MS/s 连续带宽，如顶部出现红色 **`USB2!`** 警告，请立即更换原生 USB 3.0 蓝色接口或 USB-C 接口。
2. **多卡带宽分散**：单条 USB 3.0 5 Gbps 根控制器同时跑 3~4 路 HDZero 会逼近带宽上限，请分散到不同主控制器。
3. **C2H RX-DMA 自适应恢复（`--unwedge-us auto`）**：默认 `auto`，检测到约 200 ms 卡死才触发 100 µs 复位；少数易卡死主控可手动测试 `--unwedge-us 300`。
4. **队列深度调节**：单卡或单路默认 768，多网卡默认 512。如 HUD `D:` 丢包计数增长可尝试 `--usb-depth 768`；追求极限低延迟可尝试 `--usb-depth 256`。
5. **射频过载 / 频点偏移**：图传天线距网卡过近（< 50 cm）且高功率时可能导致前端削顶马赛克；测试时建议把 VTX 调至 **25 mW / Pit Mode** 并保持 1 米以上距离，拧紧接收天线。
6. **坏帧过滤**：HDZero 损坏帧会被丢弃并保持上一张完整画面，链路持续损坏时画面暂停直到下一张好帧到达。

---

## 八、Windows 源码构建（开发者）

仓库使用 `scripts/apply_patches.py` 在构建期自动向 `build/patched/` 应用第三方源码补丁，不污染子模块。

1. 安装 **Visual Studio 2022 Community**（含 LLVM/Clang 与 Ninja 组件）和 **Python 3**。
2. 初始化嵌套子模块（同上）。
3. 准备二进制依赖（因体积较大未纳入 git 仓库）：
   - 将 SDL3 3.2.10 x64 开发包解压至 `deps/sdl3/SDL3-3.2.10/`
   - （可选，用于 DVR 录像）将 `ffmpeg.exe` 与 `LICENSE.txt` 放入 `deps/ffmpeg/`
4. 运行构建脚本：
   ```cmd
   build_win.cmd
   ```
   成功后可执行文件及运行库会输出到 `build/` 与 `dist/`。

技术架构与深度设计文档见 [docs/FPV-QuadRX-项目文档.md](docs/FPV-QuadRX-项目文档.md)。

---

## 九、开源致谢与许可证

本项目采用 **GPL-2.0-only** 许可证（见 [LICENSE](LICENSE)），第三方组件版权声明与 `ffmpeg.exe`（GPL-3.0）对应源码获取信息见 [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)。构建于以下优秀开源项目之上：

- [nkozawa/fpv-display](https://github.com/nkozawa/fpv-display) — 上游桌面端 SDL3 接收器框架
- [gilankpam/kepyur](https://github.com/gilankpam/kepyur) — 模拟 NTSC/PAL 与 HDZero DSP / Radio 引擎
- [snokvist/wifi-sdr](https://github.com/snokvist/wifi-sdr) — RTL88xx 原始 IQ 流与片上 MIPS16e2 固件
- [OpenIPC/devourer](https://github.com/OpenIPC/devourer) — Realtek Jaguar2/3 USB HAL
- [Auburn/fpvDROID](https://github.com/Auburn/fpvDROID) — RTL8822B C2H RX-DMA unwedge 防卡死恢复机制

---

## English Summary

**AeroGrid-FPV** (formerly `FPV-QuadRX`, forked and heavily enhanced from [nkozawa/fpv-display](https://github.com/nkozawa/fpv-display)) is a native, cross-platform, multi-channel, low-latency 5.8 GHz FPV SDR ground station supporting **HDZero** (with decoded Betaflight OSD overlay) and **Analog FPV (NTSC/PAL)** via Realtek **RTL8812BU / RTL8822BU** USB 3.0 Wi-Fi adapters.

> **Hardware rule**: **1 adapter = 1 simultaneous live channel; N adapters = N simultaneous channels** (up to 8). True single-adapter simultaneous dual-channel reception is not achievable — single-adapter dual/multi-channel is **TDM polling only**.

### Downloads ([Releases](https://github.com/xizhexu-svg/AeroGrid-FPV/releases))
- **Windows (x64) Portable**: `AeroGrid-FPV-win64.zip` — **ready to run** (includes `fpv-quadrx.exe`, `SDL3.dll`, `ffmpeg.exe`, `osd/BTFL_000.bmp`, and `check_usb_windows.ps1`). Run `check_usb_windows.ps1` and switch adapter driver to `WinUSB` using [Zadig](https://zadig.akeo.ie/), then launch `fpv-quadrx.exe`.
- **macOS (Apple Silicon, M1–M4)**: `AeroGrid-FPV-macOS-arm64.zip` — **ready to run** `.app` bundle for macOS 13+ (includes SDL3, libusb, FFmpeg, and Betaflight OSD font; no Zadig needed). If Gatekeeper warns on first launch, run `xattr -dr com.apple.quarantine "FPV-QuadRX.app"`.
- **macOS Source Pack (Intel / build from source)**: `AeroGrid-FPV-macOS-src.zip` — build on macOS 13+ via `brew install cmake pkg-config libusb sdl3 ffmpeg && ./scripts/build-macos-quadrx.sh`.

Licensed under **GPL-2.0-only**. See [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) for third-party licenses and FFmpeg corresponding source information.
