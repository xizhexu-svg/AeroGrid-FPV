# AeroGrid-FPV (FPV-QuadRX) macOS 使用说明

> **提示**：当前提供的是 **源码编译包**，需在 **macOS 13 或更新版本** 上自行编译；免编译 `.app` 打包版本待后续补充上传至 GitHub Releases。

这份压缩包是 **AeroGrid-FPV** 的当前源码包，包含多路 HDZero / 模拟图传地面站、HDZero OSD 叠加和 macOS 打包脚本。  
Windows 电脑不能生成可在 Mac 上直接运行的 `.app`，需要在 macOS 13 或更新版本上编译。

## 1. 安装依赖

```bash
brew install cmake pkg-config libusb sdl3 ffmpeg
```

`ffmpeg` 用于 DVR 录像。打包脚本如果找到 Homebrew 的 `ffmpeg`，会一并放进 `.app`。

## 2. 编译并打包

在解压后的 `FPV-QuadRX` 目录执行：

```bash
chmod +x scripts/build-macos-quadrx.sh scripts/build-macos-app.sh
./scripts/build-macos-quadrx.sh
```

成功后会得到：

- `build-macos/FPV-QuadRX.app`
- `dist/FPV-QuadRX-macOS-arm64.zip` 或 `dist/FPV-QuadRX-macOS-x86_64.zip`

启动：

```bash
open "build-macos/FPV-QuadRX.app"
```

如果系统提示无法打开，先执行：

```bash
xattr -dr com.apple.quarantine "build-macos/FPV-QuadRX.app"
```

## 3. 接收

插入 RTL8812BU / RTL8822BU USB 网卡。macOS 不需要 Zadig。冷启动若枚举成 USB 2，程序会尝试切到 USB 3。HDZero 需要 USB 3。

> **注意**：**单卡只能实时接收 1 路图传**，多路同时低延迟接收需要多张独立 USB 3.0 网卡（**多卡多路，1 卡 1 路**）；单卡无法实现双路同时直收，仅支持分时轮询双路 / 多路（TDM）。

查看设备：

```bash
./build-macos/fpv-quadrx --list-devices
```

录像和截图默认写到 `~/Movies/FPV-QuadRX`。

## 4. 常用按键

与 Windows 版相同：`1`–`8` 选通道，`M` 切换 HDZero / 模拟，`I` 开关 HDZero OSD 叠加，`H` 开关 HUD，`O` 打开设置，`Q` 退出。
