<#
.SYNOPSIS
  检查 Windows 上已插入的 Realtek RTL8812BU / RTL8822BU USB 网卡状态。
  会检查：硬件 ID、当前驱动 (WinUSB vs RtlWlanu)、USB 速率 (SS=3.0 vs HS=2.0)、以及 Root Hub 带宽分布。
#>

$ErrorActionPreference = 'SilentlyContinue'

Write-Host "==========================================================" -ForegroundColor Cyan
Write-Host "  FPV-QuadRX Windows USB 网卡诊断工具" -ForegroundColor Cyan
Write-Host "==========================================================" -ForegroundColor Cyan
Write-Host ""

$vidPids = @(
    'VID_0BDA&PID_B812', # Generic RTL8812BU / RTL8822BU
    'VID_2357&PID_0138', # TP-Link Archer T3U Plus
    'VID_2357&PID_0115', # TP-Link Archer T4U v3
    'VID_2357&PID_012D', # TP-Link Archer T3U
    'VID_0BDA&PID_C812', # Experimental RTL8812CU
    'VID_0BDA&PID_A81A'  # Experimental RTL8812EU
)

$devices = Get-PnpDevice -PresentOnly | Where-Object {
    $id = $_.InstanceId
    ($vidPids | Where-Object { $id -like "USB\$_*" }).Count -gt 0
}

if (-not $devices -or $devices.Count -eq 0) {
    Write-Host "[!] 未检测到任何兼容的 Realtek RTL8812BU / RTL8822BU USB 网卡。" -ForegroundColor Yellow
    Write-Host "    请确认网卡已插紧，且为以下芯片之一：0BDA:B812, 2357:0138, 2357:0115, 2357:012D"
    exit 1
}

$hubCounts = @{}
$usb2Count = 0
$needZadigCount = 0
$idx = 0

foreach ($dev in $devices) {
    $idx++
    $props = Get-PnpDeviceProperty -InstanceId $dev.InstanceId | Where-Object { $_.Data -ne $null }
    $map = @{}
    foreach ($p in $props) { $map[$p.KeyName] = $p.Data }

    $service = $map['DEVPKEY_Device_Service']
    $parent  = $map['DEVPKEY_Device_Parent']
    $bios    = $map['DEVPKEY_Device_BiosDeviceName']
    $loc     = $map['DEVPKEY_Device_LocationInfo']

    if ($parent) {
        if (-not $hubCounts.ContainsKey($parent)) { $hubCounts[$parent] = 0 }
        $hubCounts[$parent]++
    }

    $isUsb3 = ($bios -match 'SS\d+') -or ($loc -match 'SuperSpeed')
    $isHs   = ($bios -match 'HS\d+')
    $isWinUsb = ($service -eq 'WinUSB')

    if (-not $isUsb3) { $usb2Count++ }
    if (-not $isWinUsb) { $needZadigCount++ }

    Write-Host "[$idx] $($dev.FriendlyName)" -ForegroundColor White
    Write-Host "    实例 ID  : $($dev.InstanceId)"
    Write-Host "    驱动服务 : " -NoNewline
    if ($isWinUsb) {
        Write-Host "$service  [OK - FPV-QuadRX 可直接识别]" -ForegroundColor Green
    } else {
        Write-Host "$service  [需要切换! 请用 Zadig 替换为 WinUSB]" -ForegroundColor Red
    }

    Write-Host "    ACPI端口 : " -NoNewline
    if ($isUsb3) {
        Write-Host "$bios  [OK - USB 3.0 SuperSpeed]" -ForegroundColor Green
    } elseif ($isHs) {
        Write-Host "$bios  [警告 - USB 2.0 HighSpeed! HDZero 必花屏/马赛克]" -ForegroundColor Red
    } else {
        Write-Host "$bios  (请确认是否插在原生 USB 3.0 蓝色/Type-C 接口)" -ForegroundColor Yellow
    }

    Write-Host "    控制器   : $parent"
    Write-Host ""
}

Write-Host "----------------------------------------------------------" -ForegroundColor DarkGray
Write-Host "共检测到 $($devices.Count) 张兼容网卡。" -ForegroundColor Cyan

foreach ($hub in $hubCounts.Keys) {
    $cnt = $hubCounts[$hub]
    if ($cnt -gt 2) {
        Write-Host "[带宽警告] $cnt 张网卡共享同一个 USB 根集线器 ($hub)！" -ForegroundColor Yellow
        Write-Host "           4 路 HDZero 同时接收时每路约需 2.5 Gbps，建议分散插到不同的 USB 3.x 主控制器或 PCIe 扩展卡上。" -ForegroundColor Yellow
    }
}

if ($usb2Count -gt 0) {
    Write-Host ""
    Write-Host "[为什么会满屏马赛克？]" -ForegroundColor Red
    Write-Host "  有 $usb2Count 张网卡当前运行在 USB 2.0 (HSxx) 模式！HDZero 需要 40 MS/s 原始 IQ 采样率，"
    Write-Host "  USB 2.0 实际带宽完全不够，必大量丢包导致马赛克。请更换为电脑原生 USB 3.0 (蓝色) / Type-C 接口，"
    Write-Host "  不要使用 USB 2.0 延长线或廉价扩展坞！"
}

if ($needZadigCount -gt 0) {
    Write-Host ""
    Write-Host "[如何切换到 WinUSB 驱动（Zadig 步骤）]" -ForegroundColor Cyan
    Write-Host "  1. 下载并打开 Zadig: https://zadig.akeo.ie/"
    Write-Host "  2. 菜单勾选: Options -> List All Devices"
    Write-Host "  3. 下拉选择 Realtek 8812BU / 8822BU Wireless LAN 网卡"
    Write-Host "  4. 右侧目标驱动选择 'WinUSB'，点击 'Replace Driver'（每张网卡做一次）"
    Write-Host "  5. 若以后想恢复普通 Wi-Fi 上网：打开设备管理器 -> 通用串行总线设备 -> 右键卸载该设备并勾选删除驱动，重新插拔即可。"
}

Write-Host ""
Write-Host "注：想实现 4 台飞机不同频道同时低延迟接收，需要插入 4 张 RTL8812BU/8822BU USB 3.0 网卡。" -ForegroundColor Cyan
