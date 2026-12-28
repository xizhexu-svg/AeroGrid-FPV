# AeroGrid-FPV (FPV-QuadRX) 中文使用说明

**AeroGrid-FPV**（原开发代号 `FPV-QuadRX`）是基于开源项目 `nkozawa/fpv-display`（整合 `kepyur`、`wifi-sdr`、`devourer` 和 `Auburn/fpvDROID` 的 C2H RX-DMA 防卡死恢复机制）深度改良优化的 **多路低延迟 5.8 GHz FPV 图传地面站**，同时支持 **HDZero 数字图传** 与 **模拟图传（NTSC / PAL）**。HDZero 还会解码图传旁边的数据链路，把飞控 OSD 字符和 VTX 状态叠到画面上。模拟图传的 OSD 已经画在视频里，接收端直接显示。

---

## 一、关于“4 台不同频道同时低延迟接收”的重要硬件说明

一块 **RTL8812BU / RTL8822BU** 芯片在同一时刻只能锁定一个中心频点（最高 40 MHz 带宽）：

- **真正 4 路同时实时、低延迟接收**：需要插入 **4 张** RTL8812BU / RTL8822BU USB 3.0 网卡（每张负责 1 路独立通道，各自拥有独立的 `kp::Radio`、DSP 管线、GPU 纹理和 DVR 录像，互不阻塞）。
- **多核并行优化**：程序已在 Windows 上实现按核轮询亲和性绑定（跳过 CPU 0 留给 UI/系统中断），4 路接收线程会自动分散到不同逻辑核心并行运行；默认关闭 VSync 并使用 `timeBeginPeriod(1)` 1ms 定时精度与局部条带（dirty-strip）纹理上传以压低显示延迟。
- **单卡双路（`sim40m`）**：点顶栏 **单卡双路** 后切到双屏，只绑定 1 张网卡。两路频点跨度不超过 40 MS/s 窗口时同时直收；超出时停在待配对。双 HDZero 需要窄带，且 Raceband 邻频如 R1+R2 不能同收。可同收的例子是 F1+F2。
- **单网卡应急轮询模式（TDM）**：点顶栏 **轮询**，或按 `T`，或加参数 `--tdm-quad` 开启单卡分时轮询监看。双屏 live 路径最小驻留默认 250 ms；配置里的双屏驻留仍是模拟约 220 ms、HDZero 约 280 ms。其他路数模拟约 500 ms、HDZero 约 700 ms。当前接收路标「轮询接收」，另一路标「轮询冻结」（**仅适合检查画面，不适合同时低延迟飞行**）。四路轮询仍可打开，但它只是分时检查，不是四路同时接收。

---

## 二、快速开始

### 1. 运行 USB 诊断脚本（必做）
在 PowerShell 中运行：
```powershell
powershell -ExecutionPolicy Bypass -File .\check_usb_windows.ps1
```
重点确认两项：
- **驱动服务** 必须为 **`WinUSB`**（如果是 `RtlWlanu`，需用 Zadig 切换）
- **ACPI 端口** 尽量为 **`SSxx`（USB 3.0 SuperSpeed）**；如果是 `HSxx`（USB 2.0 HighSpeed），**HDZero 40 MS/s 带宽不够，必出现大量马赛克/花屏！**

### 2. 用 Zadig 切换 WinUSB 驱动（每张网卡仅需一次）
1. 下载打开 [Zadig](https://zadig.akeo.ie/)
2. 菜单点击 **Options → List All Devices**
3. 下拉选择 `Realtek 8812BU Wireless LAN ...`（确认 VID:PID 为 `0BDA:B812` 或 `2357:0138` 等）
4. 右侧目标驱动选 **`WinUSB`**，点击 **Replace Driver**
5. *如何恢复普通 Wi-Fi 上网*：设备管理器 → 通用串行总线设备 → 右键卸载该设备（勾选删除驱动程序）→ 拔插网卡即可恢复。

### 3. 启动 FPV-QuadRX
当前中文界面程序是 `build\fpv-quadrx.exe`。运行 `build_win.cmd` 成功后，同一份程序、`SDL3.dll` 和 `ffmpeg.exe` 会复制到 `dist\`，因此也可以启动重新编译后的 `dist\fpv-quadrx.exe`。请在仓库根目录启动，或进入对应目录后双击该 exe。

窗口标题为 **FPV-QuadRX — 多路 HDZero / 模拟图传地面站**。顶栏按钮为 **单屏 / 双屏 / 四屏 / 频点 / 设置 / 单卡双路 / 轮询 / 扫描USB / 垂直同步**；按 `O` 也可打开设置。默认单屏。顶栏左侧显示当前是多网卡并行、单卡双路同时直收、待配对，还是单卡轮询。若不想沿用已保存配置，请加 `--reset-config`。当前已保存配置是双屏 `sim40m`、R1+R2；这一对超出 40 MS/s 窗口，会停在待配对。

```powershell
# 查看 libusb 可见的 WinUSB 网卡与 USB 拓扑警告
.\build\fpv-quadrx.exe --list-devices
# 重新编译并复制之后，也可：
.\dist\fpv-quadrx.exe --list-devices

# 默认单屏（Raceband R1 HDZero）
.\build\fpv-quadrx.exe

# 忽略已保存的 quad_config.ini，回到默认单屏
.\build\fpv-quadrx.exe --reset-config

# 自定义 4 路全部 HDZero（建议分散到不同 USB 3.x 主控制器）
.\build\fpv-quadrx.exe --slot 1:R1:hdz --slot 2:R3:hdz --slot 3:R6:hdz --slot 4:R8:hdz

# 自定义 4 路全部模拟
.\build\fpv-quadrx.exe --slot 1:R1:analog --slot 2:R3:analog --slot 3:R6:analog --slot 4:R8:analog

# 支持 1~8 路（如 2 路或 6 路）
.\build\fpv-quadrx.exe --slots 2
.\build\fpv-quadrx.exe --slots 6
```

---

## 三、常用快捷键与鼠标操作

| 按键 / 操作 | 功能 |
| :--- | :--- |
| `1` ~ `8` / 单击标题栏 | 选中对应通道（青色高亮边框） |
| 多屏时单击画面 / `F` / `ESC` | 放大该路 / 返回当前分屏 |
| `C` / `Space` | 打开/关闭当前通道的 48 频点可视化选择器 |
| `M` | 切换当前通道制式：**HDZero ↔ 模拟（Analog）** |
| `[` / `]` 或 `↑` / `↓` | 微调切换上/下一个频道 |
| `S` | 扫描当前通道所在频段。单卡双路正在同时直收时会拒绝扫描 |
| `A` | 切换天线分集模式：**合并 / 择优 / 单天线**。单卡双路同时直收时固定单天线路径 A |
| `D` | 开始/停止诊断抓包。单卡双路已同时直收时抓双路 `raw_dual`，不暂停同时直收 |
| `V` | 开始/停止当前通道 DVR MP4 录像（使用程序旁的 `ffmpeg.exe`，也可走系统 PATH） |
| `P` | 保存当前通道 PNG 截图 |
| 顶栏 **单卡双路** | 切到双屏并进入 40 MS/s 同时直收。跨度不够时显示待配对，需选绿框邻频或点一键配对 |
| 顶栏 **轮询** / `T` | 开启/关闭单网卡 TDM 轮询模式 |
| `R` | 重新扫描并绑定新插入的 WinUSB 网卡 |
| `H` | 显示/隐藏 HUD 叠加层 |
| `I` | 打开/关闭 HDZero 飞控 OSD 叠加（数据链路解码，默认开） |
| `O` | 打开/关闭设置 |
| `F11` | 窗口全屏切换 |
| `Q` | 保存配置并退出 |

---

## 四、防马赛克 / 降延迟排查清单

1. **检查 USB 2.0 (`HSxx`)**：HDZero 需要 ~40 MS/s 连续带宽。如果插在 USB 2.0 口、延长线或劣质扩展坞上，窗口顶部和对应通道会显示红色 **`USB2!`** 警告，请立即换到主板/机身原生 USB 3.0 蓝色接口或 USB-C 接口。
2. **多卡带宽分散**：单条 USB 3.0 5 Gbps 根控制器同时跑 3~4 路 HDZero 会逼近带宽上限，建议分散插在电脑不同侧的 USB 3.x 主控制器上（或使用独立主控的 PCIe USB 3.0 扩展卡）。
3. **C2H RX-DMA 自适应恢复（`--unwedge-us auto`）**：默认是 **`auto`**。正常主机保持关闭芯片内脉冲复位，避免误触发 100 µs RX-DMA 复位造成丢包和马赛克；检测到约 200 ms C2H 引擎卡死后，才在 USB 3 上启用 100 µs 恢复。若你遇到极少数会卡死的主控，也可手动用 `--unwedge-us 300` 测试。
4. **队列深度调节**：单卡或单路默认 768，多网卡默认 512。如仍偶发丢包（HUD 上 `D:` 计数增长），可尝试 `--usb-depth 768`；追求极限低延迟可尝试 `--usb-depth 256`。
5. **射频过载 / 频点偏移**：图传天线与网卡距离过近（< 50 cm）且发射功率过高时，会导致前端削顶和 HDZero 马赛克；测试时建议把 VTX 调至 **25 mW / Pit Mode** 并保持 1 米以上距离，同时拧紧两根接收天线。
6. **坏帧不再上屏**：HDZero 损坏帧会被丢掉，界面保持上一张完整画面。链路持续损坏时，画面会停住，直到下一张好帧到来。
