# AeroGrid-FPV (FPV-QuadRX) macOS 使用说明

> **提示**：
> - **Apple Silicon（M1 / M2 / M3 / M4）**：请直接下载 Releases 中的 **`AeroGrid-FPV-macOS-arm64.zip`**（免编译 `.app` 打包版，**macOS 13+** 开箱即用）。
> - **Intel Mac (`x86_64`) / 开发者自行编译**：请下载 **`AeroGrid-FPV-macOS-src.zip`** 并按下方“从源码编译”步骤生成 `.app`。

---

## 一、Apple Silicon（M 系列芯片）直接使用

1. 解压 `AeroGrid-FPV-macOS-arm64.zip`，得到 `FPV-QuadRX.app`（已内置 SDL3、libusb、FFmpeg 与 Betaflight OSD 字库）。
2. 若首次双击时系统提示“无法打开”或“已损坏”（macOS 隔离属性 / ad-hoc 签名），在终端执行：

   ```bash
   xattr -dr com.apple.quarantine "FPV-QuadRX.app"
   ```

   （也可以在终端输入 `xattr -dr com.apple.quarantine ` 后，把 `FPV-QuadRX.app` 拖进终端窗口再按回车。）

3. 启动应用：

   ```bash
   open "FPV-QuadRX.app"
   ```

   或者直接双击打开（建议拖到「应用程序」目录后再运行）。

---

## 二、接收与硬件说明

插入 **RTL8812BU / RTL8822BU** USB 网卡即可使用。**macOS 不需要 Zadig**。冷启动若枚举成 USB 2，程序会尝试切到 USB 3；HDZero 需要 USB 3（5 Gbps SuperSpeed）。

> **重要硬件规则**：**单卡只能实时接收 1 路图传**，多路同时低延迟接收需要多张独立 USB 3.0 网卡（**多卡多路：1 卡 1 路、2 卡 2 路、4 卡 4 路，最高 8 卡 8 路**）；单卡无法实现双路同时直收，仅支持分时轮询双路 / 多路（TDM）。

录像和截图默认写到 `~/Movies/FPV-QuadRX`。

---

## 三、常用按键

与 Windows 版相同：`1`–`8` 选通道，`C` / `Space` 打开频点选择器，`M` 切换 HDZero / 模拟，`I` 开关 HDZero OSD 叠加，`S` 扫描，`A` 天线分集，`V` 录像（DVR），`P` 截图，`T` 单卡轮询模式，`H` 开关 HUD，`O` 打开设置，`F11` 全屏，`Q` 退出。

---

## 四、Intel Mac / 从源码自行编译

### 1. 安装依赖

```bash
brew install cmake pkg-config libusb sdl3 ffmpeg
```

`ffmpeg` 用于 DVR 录像。打包脚本如果找到 Homebrew 的 `ffmpeg`，会一并放进 `.app`。

### 2. 编译并打包

在解压后的源码目录执行：

```bash
chmod +x scripts/build-macos-quadrx.sh scripts/build-macos-app.sh
./scripts/build-macos-quadrx.sh
```

成功后会得到：

- `build-macos/FPV-QuadRX.app`
- `dist/FPV-QuadRX-macOS-arm64.zip` 或 `dist/FPV-QuadRX-macOS-x86_64.zip`

启动与移除隔离属性：

```bash
xattr -dr com.apple.quarantine "build-macos/FPV-QuadRX.app"
open "build-macos/FPV-QuadRX.app"
```

查看设备（源码编译目录）：

```bash
./build-macos/fpv-quadrx --list-devices
```
