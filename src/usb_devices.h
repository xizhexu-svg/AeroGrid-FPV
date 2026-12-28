// SPDX-License-Identifier: GPL-2.0-only
// USB adapter discovery, friendly model naming, multi-dongle topology checks,
// and USB 2 -> USB 3 switch helper.
#pragma once

#include <atomic>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace fpv {

struct UsbAdapterInfo {
  int index = 0;
  uint16_t vid = 0;
  uint16_t pid = 0;
  uint16_t rtl_pid = 0;  // wsdr::kPid8812bu / kPid8812cu / kPid8812eu
  int bus = -1;
  std::string port;
  bool superspeed = false;
  std::string chip_name;
  std::string model_name;
  bool continuous_video_capable = true;  // 8822BU supports USB3 20/40 MS/s continuous streaming
};

// Stable bus:port identifier for multi-dongle matching and persistence.
std::string adapter_key(const UsbAdapterInfo &info);

// Returns true if (bus, port) is already present in claimed_bus_ports.
bool is_bus_port_claimed(int bus, const std::string &port,
                         const std::vector<std::pair<int, std::string>> &claimed_bus_ports);

// Enumerate all connected Realtek 88x2 USB adapters supported by wifi-sdr.
std::vector<UsbAdapterInfo> list_usb_adapters();

// Friendly one-line description for CLI listing and HUD display.
std::string format_usb_adapter(const UsbAdapterInfo &info);

// Friendly known model name for a VID:PID pair (pure helper, unit-testable without USB hardware).
std::string known_adapter_model(uint16_t vid, uint16_t pid, uint16_t rtl_pid);

// Inspect connected adapters for USB 2.0 bottlenecks or >2 dongles sharing one USB bus.
std::vector<std::string> analyze_usb_topology(const std::vector<UsbAdapterInfo> &devs);

// If the specified 8822BU adapter is currently at USB 2, request a register-only USB 3 switch
// and wait for OS re-enumeration (which often moves the device onto the USB 3 root hub port).
// Pass claimed_bus_ports so re-enumeration never matches an already-claimed dongle sharing the same VID:PID.
bool ensure_adapter_usb3(const UsbAdapterInfo &target, UsbAdapterInfo *updated_out = nullptr,
                         const std::atomic<bool> *cancel = nullptr,
                         const std::vector<std::pair<int, std::string>> &claimed_bus_ports = {});

}  // namespace fpv
