// SPDX-License-Identifier: GPL-2.0-only
// FPV-QuadRX: Windows-native low-latency multi-channel (4+ simultaneous receivers)
// HDZero & Analog 5.8 GHz FPV ground station.
// Derived from nkozawa/fpv-display (kepyur + wifi-sdr + devourer + C2H unwedge).

#include <SDL3/SDL.h>
#ifdef _WIN32
#include <SDL3/SDL_system.h>
#endif

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <mmsystem.h>
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "auto_card_manager.h"
#include "auto_record_controller.h"
#include "channels.h"
#include "diag_capture.h"
#include "hdz_osd_draw.h"
#include "log.h"
#include "picture_hooks.h"
#include "quad_config.h"
#include "quad_hud.h"
#include "quad_layout.h"
#include "quad_settings_ui.h"
#include "radio.h"
#include "receiver_slot.h"
#include "recorder.h"
#include "status_parse.h"
#include "stream_test_gate.h"
#include "ui_draw.h"
#include "ui_font.h"
#include "usb_devices.h"

namespace {

struct SlotOverride {
  int index0 = 0;
  double mhz = 5658.0;
  fpv::ChannelRef ref{};
  kp::Kind kind = kp::Kind::Hdz;
};

struct CliOptions {
  int slot_count = -1;
  int usb_depth = -1;
  unsigned usb_timeout_ms = 0;
  int unwedge_us = -999;
  bool allow_fallback = false;
  bool has_allow_fallback = false;
  bool vsync = false;
  bool has_vsync = false;
  bool has_layout_mode = false;
  fpv::LayoutMode layout_mode = fpv::LayoutMode::Auto;
  bool auto_usb3 = true;
  bool fullscreen = false;
  bool no_hud = false;
  bool list_devices = false;
  double stream_test_s = 0.0;
  int stream_test_rate = 40;
  double diag_capture_s = 0.0;
  double wait_lock_s = 10.0;
  double iq_sec = 2.0;
  double auto_record_s = 0.0;
  bool verbose = false;
  bool reset_config = false;
  std::string output_dir;
  std::vector<SlotOverride> slot_overrides;
};

void print_usage(const char *prog) {
  std::fprintf(stderr,
               "FPV-QuadRX — 多路 HDZero / 模拟 5.8 GHz 图传地面站\n"
               "用法: %s [选项]\n"
               "  --slots <1..8>              接收路数（默认 1 = 单屏）\n"
               "  --slot <N>:<CH|MHz>:<kind>  配置第 N 路（从 1 起），例如 --slot 1:R1:hdz --slot 3:R6:analog\n"
               "  --list-devices              列出已连接的 Realtek 88x2 WinUSB 网卡及拓扑警告\n"
               "  --stream-test <seconds>     对第一张网卡做无界面 USB 收流压力测试\n"
               "  --rate <20|40|80>           --stream-test 的采样率（兆采样/秒，默认 40）\n"
               "  --diag-capture <seconds>    无界面诊断抓包（视频+CSV+JSONL+PNG+IQ）\n"
               "  --wait-lock <seconds>       等待画面锁定的最长时间（默认 10 秒）\n"
               "  --iq-sec <seconds>          双天线原始 IQ 时长（默认 2 秒，0=关闭）\n"
               "  --auto-record <seconds>     界面首次锁定后自动抓包时长（默认 0=关闭，如 --auto-record 10）\n"
               "  --usb-depth <32..1024>      每张网卡的 USB 接收队列深度（默认：多路 512，单路 768）\n"
               "  --usb-timeout <20..1000>    USB 卡住超时（毫秒，默认 200）\n"
               "  --unwedge-us <auto|0|us>    芯片内 C2H 接收卡死复位脉冲（默认 auto）\n"
               "  --allow-fallback            USB 反复卡住时允许采样率从 40 降到 20\n"
               "  --no-usb3-switch            跳过自动从 USB 2 切换到 USB 3\n"
               "  --layout <auto|1|2|4>       画面布局（默认 auto，按在线网卡数自动切换）\n"
               "  --vsync                     开启垂直同步（默认关闭以降低延迟）\n"
               "  --fullscreen                以全屏启动\n"
               "  --no-hud                    启动时隐藏叠加界面\n"
               "  --output-dir <DIR>          录像 MP4 与截图 PNG 的输出目录\n"
               "  --reset-config              忽略已保存的 quad_config.ini\n"
               "  -v                          向 stderr 输出详细射频/解调日志\n"
               "  -h, --help                  显示本帮助\n",
               prog);
}

bool parse_cli(int argc, char **argv, CliOptions &opt) {
  for (int i = 1; i < argc; i++) {
    const std::string k = argv[i];
    if (k == "-h" || k == "--help") {
      print_usage(argv[0]);
      std::exit(0);
    } else if (k == "--slots" && i + 1 < argc) {
      opt.slot_count = std::clamp(std::atoi(argv[++i]), 1, 8);
    } else if (k == "--slot" && i + 1 < argc) {
      SlotOverride ov;
      if (!fpv::parse_slot_spec(argv[++i], ov.index0, ov.mhz, ov.ref, ov.kind)) {
        std::fprintf(stderr, "错误：--slot 格式无效（应为 <N>:<频点|MHz>:<hdz|analog>）\n");
        return false;
      }
      opt.slot_overrides.push_back(ov);
    } else if (k == "--list-devices") {
      opt.list_devices = true;
    } else if (k == "--stream-test" && i + 1 < argc) {
      opt.stream_test_s = std::clamp(std::atof(argv[++i]), 0.5, 120.0);
    } else if (k == "--rate" && i + 1 < argc) {
      const int rate = std::atoi(argv[++i]);
      opt.stream_test_rate = (rate >= 80) ? 80 : ((rate <= 20) ? 20 : 40);
    } else if (k == "--diag-capture" && i + 1 < argc) {
      opt.diag_capture_s = std::clamp(std::atof(argv[++i]), 1.0, 120.0);
    } else if (k == "--wait-lock" && i + 1 < argc) {
      opt.wait_lock_s = std::clamp(std::atof(argv[++i]), 1.0, 60.0);
    } else if (k == "--iq-sec" && i + 1 < argc) {
      opt.iq_sec = std::clamp(std::atof(argv[++i]), 0.0, 10.0);
    } else if (k == "--auto-record" && i + 1 < argc) {
      opt.auto_record_s = std::clamp(std::atof(argv[++i]), 0.0, 120.0);
    } else if (k == "--usb-depth" && i + 1 < argc) {
      opt.usb_depth = std::clamp(std::atoi(argv[++i]), 32, 1024);
    } else if (k == "--usb-timeout" && i + 1 < argc) {
      opt.usb_timeout_ms = static_cast<unsigned>(std::clamp(std::atoi(argv[++i]), 20, 1000));
    } else if (k == "--unwedge-us" && i + 1 < argc) {
      const std::string v = argv[++i];
      opt.unwedge_us = (v == "auto") ? -1 : std::atoi(v.c_str());
    } else if (k == "--allow-fallback") {
      opt.allow_fallback = true;
      opt.has_allow_fallback = true;
    } else if (k == "--no-usb3-switch") {
      opt.auto_usb3 = false;
    } else if (k == "--vsync") {
      opt.vsync = true;
      opt.has_vsync = true;
    } else if (k == "--layout" && i + 1 < argc) {
      opt.has_layout_mode = true;
      opt.layout_mode = fpv::parse_layout_mode(argv[++i]);
    } else if (k == "--fullscreen") {
      opt.fullscreen = true;
    } else if (k == "--no-hud") {
      opt.no_hud = true;
    } else if (k == "--output-dir" && i + 1 < argc) {
      opt.output_dir = argv[++i];
    } else if (k == "--reset-config") {
      opt.reset_config = true;
    } else if (k == "-v") {
      opt.verbose = true;
    } else {
      std::fprintf(stderr, "错误：未知选项：%s\n", k.c_str());
      print_usage(argv[0]);
      return false;
    }
  }
  return true;
}

std::string resolve_config_path() {
  if (char *pref = SDL_GetPrefPath("FPV-QuadRX", "FPV-QuadRX")) {
    std::string p = (std::filesystem::path(pref) / "quad_config.ini").string();
    SDL_free(pref);
    return p;
  }
  return "quad_config.ini";
}

#ifdef _WIN32
std::atomic<bool> g_usb_hotplug_dirty{false};
std::atomic<uint64_t> g_usb_hotplug_ts_ms{0};

bool SDLCALL fpv_win_msg_hook(void *, MSG *msg) {
  if (msg && msg->message == WM_DEVICECHANGE) {
    g_usb_hotplug_dirty.store(true, std::memory_order_release);
    g_usb_hotplug_ts_ms.store(SDL_GetTicks(), std::memory_order_relaxed);
  }
  return true;
}

char g_crash_dirs[2][MAX_PATH] = {"captures", "captures"};
std::atomic<int> g_crash_dir_idx{0};
volatile LONG g_in_crash_handler = 0;

#pragma pack(push, 4)
struct LocalMiniDumpExceptionInfo {
  DWORD ThreadId;
  PEXCEPTION_POINTERS ExceptionPointers;
  BOOL ClientPointers;
};
#pragma pack(pop)

using MiniDumpWriteDumpFn = BOOL(WINAPI *)(HANDLE hProcess, DWORD ProcessId, HANDLE hFile,
                                           DWORD DumpType,
                                           LocalMiniDumpExceptionInfo *ExceptionParam,
                                           void *UserStreamParam, void *CallbackParam);

void set_crash_dump_dir(const std::string &dir) {
  if (dir.empty()) return;
  size_t len = dir.size();
  if (len >= MAX_PATH) len = MAX_PATH - 1;
  const int next = 1 - g_crash_dir_idx.load(std::memory_order_relaxed);
  std::memcpy(g_crash_dirs[next], dir.data(), len);
  g_crash_dirs[next][len] = '\0';
  g_crash_dir_idx.store(next, std::memory_order_release);
}

LONG WINAPI fpv_unhandled_exception_filter(EXCEPTION_POINTERS *ep) {
  if (InterlockedCompareExchange(&g_in_crash_handler, 1, 0) != 0) {
    return EXCEPTION_EXECUTE_HANDLER;
  }

  const char *crash_dir = g_crash_dirs[g_crash_dir_idx.load(std::memory_order_acquire)];
  CreateDirectoryA(crash_dir, nullptr);

  SYSTEMTIME st{};
  GetLocalTime(&st);
  char stamp[32];
  std::snprintf(stamp, sizeof(stamp), "%04u%02u%02u_%02u%02u%02u",
                static_cast<unsigned>(st.wYear), static_cast<unsigned>(st.wMonth),
                static_cast<unsigned>(st.wDay), static_cast<unsigned>(st.wHour),
                static_cast<unsigned>(st.wMinute), static_cast<unsigned>(st.wSecond));

  char txt_path[MAX_PATH + 64];
  char dmp_path[MAX_PATH + 64];
  std::snprintf(txt_path, sizeof(txt_path), "%s\\crash_%s.txt", crash_dir, stamp);
  std::snprintf(dmp_path, sizeof(dmp_path), "%s\\crash_%s.dmp", crash_dir, stamp);

  const DWORD tid = GetCurrentThreadId();
  const DWORD exc_code = (ep && ep->ExceptionRecord) ? ep->ExceptionRecord->ExceptionCode : 0u;
  const DWORD exc_flags = (ep && ep->ExceptionRecord) ? ep->ExceptionRecord->ExceptionFlags : 0u;
  void *exc_addr = (ep && ep->ExceptionRecord) ? ep->ExceptionRecord->ExceptionAddress : nullptr;

  char mod_path[MAX_PATH] = "<unknown>";
  uintptr_t rva = 0;
  HMODULE mod = nullptr;
  if (exc_addr &&
      GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                             GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                         static_cast<LPCSTR>(exc_addr), &mod) &&
      mod) {
    const DWORD n = GetModuleFileNameA(mod, mod_path, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) {
      std::snprintf(mod_path, sizeof(mod_path), "<unknown>");
    }
    rva = reinterpret_cast<uintptr_t>(exc_addr) - reinterpret_cast<uintptr_t>(mod);
  }

  HANDLE htxt = CreateFileA(txt_path, GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS,
                            FILE_ATTRIBUTE_NORMAL, nullptr);
  if (htxt != INVALID_HANDLE_VALUE) {
    char report[1536];
#if defined(_M_X64)
    const unsigned long long rip = (ep && ep->ContextRecord) ? ep->ContextRecord->Rip : 0ULL;
    const unsigned long long rsp = (ep && ep->ContextRecord) ? ep->ContextRecord->Rsp : 0ULL;
    const unsigned long long rbp = (ep && ep->ContextRecord) ? ep->ContextRecord->Rbp : 0ULL;
    const int n = std::snprintf(
        report, sizeof(report),
        "FPV-QuadRX Unhandled Exception\r\n"
        "Timestamp: %s\r\n"
        "ExceptionCode: 0x%08lX\r\n"
        "ExceptionFlags: 0x%08lX\r\n"
        "ExceptionAddress: 0x%p\r\n"
        "ThreadId: %lu\r\n"
        "FaultModule: %s\r\n"
        "RVA: 0x%llX\r\n"
        "Rip: 0x%016llX\r\n"
        "Rsp: 0x%016llX\r\n"
        "Rbp: 0x%016llX\r\n",
        stamp, static_cast<unsigned long>(exc_code), static_cast<unsigned long>(exc_flags),
        exc_addr, static_cast<unsigned long>(tid), mod_path,
        static_cast<unsigned long long>(rva), rip, rsp, rbp);
#else
    const int n = std::snprintf(
        report, sizeof(report),
        "FPV-QuadRX Unhandled Exception\r\n"
        "Timestamp: %s\r\n"
        "ExceptionCode: 0x%08lX\r\n"
        "ExceptionFlags: 0x%08lX\r\n"
        "ExceptionAddress: 0x%p\r\n"
        "ThreadId: %lu\r\n"
        "FaultModule: %s\r\n"
        "RVA: 0x%llX\r\n",
        stamp, static_cast<unsigned long>(exc_code), static_cast<unsigned long>(exc_flags),
        exc_addr, static_cast<unsigned long>(tid), mod_path,
        static_cast<unsigned long long>(rva));
#endif
    if (n > 0) {
      DWORD written = 0;
      const int max_write = static_cast<int>(sizeof(report)) - 1;
      const DWORD to_write = static_cast<DWORD>(n < max_write ? n : max_write);
      WriteFile(htxt, report, to_write, &written, nullptr);
    }
    CloseHandle(htxt);
  }

  HMODULE dbghelp = LoadLibraryW(L"dbghelp.dll");
  if (dbghelp) {
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wcast-function-type-mismatch"
#endif
    auto write_dump = reinterpret_cast<MiniDumpWriteDumpFn>(GetProcAddress(dbghelp, "MiniDumpWriteDump"));
#if defined(__clang__)
#pragma clang diagnostic pop
#endif
    if (write_dump) {
      HANDLE hdmp = CreateFileA(dmp_path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                FILE_ATTRIBUTE_NORMAL, nullptr);
      if (hdmp != INVALID_HANDLE_VALUE) {
        LocalMiniDumpExceptionInfo info{};
        info.ThreadId = tid;
        info.ExceptionPointers = ep;
        info.ClientPointers = FALSE;
        constexpr DWORD kDumpFlags = 0x00000001u | 0x00001000u;  // MiniDumpWithDataSegs | MiniDumpWithThreadInfo
        write_dump(GetCurrentProcess(), GetCurrentProcessId(), hdmp, kDumpFlags,
                   ep ? &info : nullptr, nullptr, nullptr);
        CloseHandle(hdmp);
      }
    }
    FreeLibrary(dbghelp);
  }

  return EXCEPTION_EXECUTE_HANDLER;
}

void install_crash_handler(const std::string &captures_dir) {
  set_crash_dump_dir(captures_dir);
  SetUnhandledExceptionFilter(fpv_unhandled_exception_filter);
}
#endif
}  // namespace

int main(int argc, char **argv) {
#ifdef _WIN32
  install_crash_handler("captures");
  timeBeginPeriod(1);
  SetPriorityClass(GetCurrentProcess(), HIGH_PRIORITY_CLASS);
#endif
  struct TimerGuard {
    ~TimerGuard() {
#ifdef _WIN32
      timeEndPeriod(1);
#endif
    }
  } timer_guard;

  CliOptions cli;
  if (!parse_cli(argc, argv, cli)) return 2;

  if (cli.list_devices) {
    const auto devs = fpv::list_usb_adapters();
    if (devs.empty()) {
#ifdef _WIN32
      std::printf("No compatible Realtek 88x2 WinUSB adapters visible via libusb.\n");
      std::printf("On Windows, replace the Realtek Wi-Fi driver (RtlWlanu) with WinUSB using Zadig:\n");
#else
      std::printf("No compatible Realtek 88x2 adapters visible via libusb.\n");
      std::printf("On macOS, plug in an RTL8812BU / RTL8822BU adapter. USB 2 devices are switched to USB 3 automatically.\n");
#endif
#ifdef _WIN32
      std::printf("  1. Run scripts/check_usb_windows.ps1 to inspect port speed (SSxx=USB3 vs HSxx=USB2).\n");
      std::printf("  2. Open Zadig -> Options -> List All Devices -> select RTL8812BU/8822BU -> WinUSB.\n");
#endif
      std::printf("Supported IDs: 0bda:b812, 2357:0138, 2357:0115, 2357:012d (exp: 0bda:c812, 0bda:a81a).\n");
      return 1;
    }
    for (const auto &d : devs) {
      std::printf("%s\n", fpv::format_usb_adapter(d).c_str());
    }
    for (const auto &w : fpv::analyze_usb_topology(devs)) {
      std::printf("%s\n", w.c_str());
    }
    return 0;
  }

  kp::set_log_debug(cli.verbose);

  if (cli.stream_test_s > 0.0) {
    const int depth = cli.usb_depth > 0 ? cli.usb_depth : 768;
    const unsigned timeout_ms = cli.usb_timeout_ms > 0 ? cli.usb_timeout_ms : 200u;
    const int unwedge_us = cli.unwedge_us != -999 ? cli.unwedge_us : -1;
    fpv_set_usb_depth(depth);
    fpv_set_usb_pkt_timeout_ms(timeout_ms);
    fpv_set_usb_unwedge_us(unwedge_us);

    auto devs = fpv::list_usb_adapters();
    if (devs.empty()) {
      std::fprintf(stderr, "stream-test: no compatible Realtek 88x2 WinUSB adapter found\n");
      return 1;
    }
    fpv::UsbAdapterInfo dev = devs.front();
    std::printf("stream-test: found %s\n", fpv::format_usb_adapter(dev).c_str());
    if (cli.auto_usb3 && !dev.superspeed && dev.continuous_video_capable) {
      std::printf("stream-test: switching adapter to USB 3.0...\n");
      fpv::UsbAdapterInfo updated;
      if (fpv::ensure_adapter_usb3(dev, &updated)) {
        dev = updated;
        std::printf("stream-test: switched -> %s\n", fpv::format_usb_adapter(dev).c_str());
      } else {
        std::fprintf(stderr, "stream-test: WARNING could not switch to USB 3.0\n");
      }
    }

    kp::Radio radio([](const kp::Frame &) {});
    fpv_set_radio_usb_target(&radio, dev.rtl_pid, dev.bus, dev.port);
    try {
      radio.open(-1);
    } catch (const std::exception &e) {
      std::fprintf(stderr, "stream-test: radio.open failed: %s\n", e.what());
      fpv_clear_radio_usb_target(&radio);
      return 1;
    }
    const int rate_sel = (cli.stream_test_rate >= 80) ? 0 : ((cli.stream_test_rate <= 20) ? 2 : 1);
    std::printf("stream-test: opened (usb3=%s, rate=%d MS/s, depth=%d, timeout=%ums, unwedge=%d, skip_late_us=%.1f)\n",
                radio.superspeed() ? "true" : "false", cli.stream_test_rate, depth, timeout_ms, unwedge_us,
                fpv_usb_skip_late_us());
    radio.stream_test(rate_sel, cli.stream_test_s);

    const auto deadline = std::chrono::steady_clock::now() +
                          std::chrono::duration<double>(cli.stream_test_s + 15.0);
    std::string last_json;
    std::string test_json;
    bool done = false;
    while (std::chrono::steady_clock::now() < deadline) {
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
      last_json = radio.status_json();
      const size_t tp = last_json.find("\"test\":");
      if (tp != std::string::npos) {
        const size_t vs = tp + 7;
        if (vs < last_json.size() && last_json[vs] == '{') {
          const size_t ve = last_json.find('}', vs);
          if (ve != std::string::npos) {
            test_json = last_json.substr(vs, ve - vs + 1);
            if (test_json.find("\"done\":true") != std::string::npos) {
              done = true;
              break;
            }
          }
        }
      }
    }
    const fpv::RadioStatus st = fpv::parse_radio_status(last_json);
    radio.close();
    fpv_clear_radio_usb_target(&radio);

    auto extract_num = [](const std::string &j, const char *key) -> double {
      const std::string k = std::string("\"") + key + "\":";
      const size_t p = j.find(k);
      if (p == std::string::npos) return -1.0;
      return std::strtod(j.c_str() + p + k.size(), nullptr);
    };
    const double expected = extract_num(test_json, "expected");
    const double banks = extract_num(test_json, "banks");
    std::printf("stream-test: test=%s bank_drops=%llu ship_max_us=%.1f restarts=%llu done=%s\n",
                test_json.empty() ? "null" : test_json.c_str(),
                static_cast<unsigned long long>(st.bank_drops),
                st.ship_max_us,
                static_cast<unsigned long long>(st.restarts),
                done ? "true" : "false");
    fpv::StreamTestGateInput gate_in{};
    gate_in.done = done;
    gate_in.banks = banks;
    gate_in.expected = expected;
    gate_in.bank_drops = static_cast<double>(st.bank_drops);
    gate_in.restarts = st.restarts;
    const fpv::StreamTestGateResult gate = fpv::evaluate_stream_test(gate_in);
    std::printf(
        "stream-test: banks=%.0f expected=%.0f coverage=%.4f drop_ratio=%.4f restarts=%llu %s reason=%s\n",
        banks, expected, gate.coverage, gate.drop_ratio,
        static_cast<unsigned long long>(st.restarts), gate.pass ? "pass" : "fail", gate.reason);
    return gate.pass ? 0 : 1;
  }

  if (cli.diag_capture_s > 0.0) {
    const std::string config_path = resolve_config_path();
    fpv::QuadConfig cfg = fpv::default_quad_config();
    if (!cli.reset_config) fpv::load_quad_config(config_path, cfg);
    for (const auto &ov : cli.slot_overrides) {
      if (ov.index0 >= static_cast<int>(cfg.slots.size())) {
        const fpv::QuadConfig def = fpv::default_quad_config(ov.index0 + 1);
        const size_t old = cfg.slots.size();
        cfg.slots.resize(static_cast<size_t>(ov.index0 + 1));
        for (size_t i = old; i < cfg.slots.size(); i++) cfg.slots[i] = def.slots[i];
        cfg.slot_count = static_cast<int>(cfg.slots.size());
      }
      auto &sc = cfg.slots[static_cast<size_t>(ov.index0)];
      sc.mhz = ov.mhz;
      sc.ch_name = ov.ref.name();
      sc.kind = fpv::SlotConfig::kind_str(ov.kind);
    }
    if (cfg.slots.empty()) cfg = fpv::default_quad_config(1);
    double mhz = cfg.slots[0].mhz;
    std::string ch_name = cfg.slots[0].ch_name;
    kp::Kind kind = cfg.slots[0].kind_enum();
    std::string base_dir = cli.output_dir;
    if (base_dir.empty()) {
      std::error_code ec;
      const auto exe_dir = std::filesystem::absolute(argv[0], ec).parent_path();
      base_dir = exe_dir.empty() ? "captures" : (exe_dir / "captures").string();
    }
#ifdef _WIN32
    set_crash_dump_dir(base_dir);
#endif
    const int depth = cli.usb_depth > 0 ? cli.usb_depth : 768;
    const unsigned timeout_ms = cli.usb_timeout_ms > 0 ? cli.usb_timeout_ms : 200u;
    const int unwedge_us = cli.unwedge_us != -999 ? cli.unwedge_us : -1;
    fpv_set_usb_depth(depth);
    fpv_set_usb_pkt_timeout_ms(timeout_ms);
    fpv_set_usb_unwedge_us(unwedge_us);
    fpv_set_allow_rate_fallback(cli.allow_fallback);

    auto devs = fpv::list_usb_adapters();
    if (devs.empty()) {
      std::fprintf(stderr, "diag-capture: no compatible Realtek 88x2 WinUSB adapter found\n");
      return 1;
    }
    fpv::UsbAdapterInfo dev = devs.front();
    if (cli.auto_usb3 && !dev.superspeed && dev.continuous_video_capable) {
      fpv::UsbAdapterInfo updated;
      if (fpv::ensure_adapter_usb3(dev, &updated)) dev = updated;
    }

    fpv::DiagCapture diag;
    std::mutex fm;
    std::vector<uint8_t> frame_buf;
    int fw = 0, fh = 0;
    std::atomic<bool> got_first{false};
    kp::Radio radio([&](const kp::Frame &f) {
      if (!f.data || f.width <= 0 || f.height <= 0) return;
      const size_t row_bytes = static_cast<size_t>(f.width) * 4;
      const size_t total = row_bytes * static_cast<size_t>(f.height);
      const int y0 = std::clamp(f.y0, 0, f.height);
      const int y1 = std::clamp(f.y1, y0, f.height);
      bool done = f.finished();
      std::vector<uint8_t> copy;
      {
        std::lock_guard<std::mutex> lk(fm);
        if (fw != f.width || fh != f.height || frame_buf.size() != total) {
          fw = f.width;
          fh = f.height;
          frame_buf.assign(f.data, f.data + total);
        } else if (y1 > y0) {
          std::memcpy(frame_buf.data() + static_cast<size_t>(y0) * row_bytes,
                      f.data + static_cast<size_t>(y0) * row_bytes,
                      static_cast<size_t>(y1 - y0) * row_bytes);
        }
        if (done) {
          got_first.store(true, std::memory_order_release);
          if (diag.is_active()) copy = frame_buf;
        }
      }
      if (!copy.empty()) diag.on_frame(copy.data(), f.width, f.height, true);
    });

    fpv_set_radio_usb_target(&radio, dev.rtl_pid, dev.bus, dev.port);
    radio.set_diversity(cfg.slots[0].diversity_enum());
    radio.set_comb(cfg.slots[0].comb);
    radio.set_strips(true);
    radio.set_blind_spot_repair(true);
    radio.set_watch_rate(cfg.slots[0].rate_msps == 20 ? 2 : 1);
    radio.set_gain(cfg.slots[0].gain_auto ? kp::Radio::kGainAuto : cfg.slots[0].gain_db);
    try {
      radio.open(-1);
    } catch (const std::exception &e) {
      std::fprintf(stderr, "diag-capture: radio.open failed: %s\n", e.what());
      fpv_clear_radio_usb_target(&radio);
      return 1;
    }

    radio.watch(mhz * 1e6, kind);
    std::printf("diag-capture: watching %s %.0f MHz (%s), waiting up to %.1fs for video lock...\n",
                ch_name.c_str(), mhz, kind == kp::Kind::Hdz ? "hdzero" : "analog", cli.wait_lock_s);
    std::fflush(stdout);

    const auto lock_deadline = std::chrono::steady_clock::now() + std::chrono::duration<double>(cli.wait_lock_s);
    while (!got_first.load(std::memory_order_acquire) && std::chrono::steady_clock::now() < lock_deadline) {
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }

    fpv::DiagCaptureConfig dc;
    dc.base_dir = base_dir;
    dc.duration_s = cli.diag_capture_s;
    dc.iq_seconds = cli.iq_sec;
    dc.ch_name = ch_name;
    dc.mhz = mhz;
    dc.kind = (kind == kp::Kind::Hdz) ? "hdzero" : "analog";
    std::string err;
    if (!diag.start(dc, &radio, &err)) {
      std::fprintf(stderr, "diag-capture: failed to start: %s\n", err.c_str());
      radio.close();
      fpv_clear_radio_usb_target(&radio);
      return 1;
    }
    std::printf("diag-capture: recording %.1fs (%s) -> %s\n", dc.duration_s,
                got_first.load() ? "VIDEO LOCKED" : "NO LOCK YET - capturing RF/USB telemetry anyway",
                diag.dir().c_str());
    std::fflush(stdout);

    while (diag.tick()) {
      diag.on_status_json(radio.status_json());
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    const std::string summary = diag.summary_line();
    const std::string out_dir = diag.dir();
    radio.close();
    fpv_clear_radio_usb_target(&radio);
    std::printf("diag-capture: DONE %s\n", summary.c_str());
    std::printf("diag-capture: DIR=%s\n", out_dir.c_str());
    return got_first.load() ? 0 : 2;
  }

  if (!SDL_Init(SDL_INIT_VIDEO)) {
    std::fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
    return 1;
  }
#ifdef _WIN32
  SDL_SetWindowsMessageHook(fpv_win_msg_hook, nullptr);
#endif

  const std::string config_path = resolve_config_path();
  fpv::QuadConfig cfg = fpv::default_quad_config(8);
  bool loaded_saved_config = false;
  if (!cli.reset_config) {
    loaded_saved_config = fpv::load_quad_config(config_path, cfg);
  }
  if (cfg.slots.size() < 8) {
    const fpv::QuadConfig def = fpv::default_quad_config(8);
    const size_t old = cfg.slots.size();
    cfg.slots.resize(8);
    for (size_t i = old; i < 8; i++) cfg.slots[i] = def.slots[i];
  }
  for (const auto &ov : cli.slot_overrides) {
    auto &sc = cfg.slots[static_cast<size_t>(ov.index0)];
    sc.mhz = ov.mhz;
    sc.ch_name = ov.ref.name();
    sc.kind = fpv::SlotConfig::kind_str(ov.kind);
  }
  if (cli.usb_depth > 0) cfg.usb_depth = cli.usb_depth;
  if (cli.usb_timeout_ms > 0) cfg.usb_timeout_ms = cli.usb_timeout_ms;
  if (cli.unwedge_us != -999) cfg.unwedge_us = cli.unwedge_us;
  if (cli.has_allow_fallback) cfg.allow_fallback = cli.allow_fallback;
  if (cli.has_vsync) cfg.vsync = cli.vsync;
  if (cli.has_layout_mode) cfg.layout_mode = cli.layout_mode;
  if (cli.slot_count == 1) cfg.layout_mode = fpv::LayoutMode::One;
  else if (cli.slot_count == 2) cfg.layout_mode = fpv::LayoutMode::Two;
  else if (cli.slot_count == 4) cfg.layout_mode = fpv::LayoutMode::Four;
  if (cli.no_hud) cfg.hud_visible = false;

  std::string output_dir = cli.output_dir;
  if (output_dir.empty()) output_dir = cfg.output_dir;
  if (output_dir.empty()) {
#ifdef __APPLE__
    output_dir = fpv::default_capture_dir();
#else
    std::error_code ec;
    const auto exe_dir = std::filesystem::absolute(argv[0], ec).parent_path();
    output_dir = exe_dir.empty() ? fpv::default_capture_dir() : (exe_dir / "captures").string();
#endif
  }
#ifdef _WIN32
  set_crash_dump_dir(output_dir);
#endif
  fpv::set_ffmpeg_path_override(cfg.ffmpeg_path);
  fpv::set_ffmpeg_codec_override(cfg.ffmpeg_codec);

  fpv_set_usb_depth(cfg.effective_usb_depth());
  fpv_set_usb_pkt_timeout_ms(cfg.usb_timeout_ms);
  fpv_set_usb_unwedge_us(cfg.unwedge_us);
  fpv_set_allow_rate_fallback(cfg.allow_fallback);
  fpv_set_smooth_lines(true);

  SDL_Window *window = nullptr;
  SDL_Renderer *renderer = nullptr;
  if (!SDL_CreateWindowAndRenderer("FPV-QuadRX — 多路 HDZero / 模拟图传地面站", 1440, 860,
                                   SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY, &window, &renderer)) {
    std::fprintf(stderr, "SDL_CreateWindowAndRenderer failed: %s\n", SDL_GetError());
    SDL_Quit();
    return 1;
  }
  SDL_SetRenderVSync(renderer, cfg.vsync ? 1 : 0);
  fpv::ui_font_init(renderer);
  fpv::hdz_osd_font_init(renderer);
  if (cli.fullscreen) SDL_SetWindowFullscreen(window, true);

  std::vector<std::unique_ptr<fpv::ReceiverSlot>> slots;
  slots.reserve(8);
  for (int i = 0; i < 8; i++) {
    slots.push_back(std::make_unique<fpv::ReceiverSlot>(i, cfg.slots[static_cast<size_t>(i)], output_dir));
  }
  if (cli.auto_record_s > 0.0 && !slots.empty()) {
    slots[0]->arm_auto_diag(cli.auto_record_s, cli.iq_sec);
  }

  std::atomic<bool> quit_flag{false};
  fpv::AutoCardManager cards;
  cards.set_layout_mode(cfg.layout_mode);
  fpv::CardTickResult last_tick;
  std::vector<fpv::UsbAdapterInfo> last_devs;

  fpv::QuadHudContext hud_ctx;
  hud_ctx.hud_visible = cfg.hud_visible;
  hud_ctx.slot_count = 1;
  hud_ctx.vsync = cfg.vsync;
  hud_ctx.layout_mode = cfg.layout_mode;
  fpv::SettingsUiState settings_ui;
  fpv::ui_font_set_user_scale(static_cast<float>(cfg.ui_font_scale_pct) / 100.0f);
  fpv::refresh_ffmpeg_status(settings_ui, cfg);
  std::vector<quad::AutoRecordController> auto_ctls(8);
  for (auto &c : auto_ctls) c.set_config(cfg.auto_record);

  auto set_global_toast = [&](const std::string &msg, uint64_t ms = 2600) {
    hud_ctx.global_toast = msg;
    hud_ctx.global_toast_until_ms = SDL_GetTicks() + ms;
  };

  auto persist_config = [&]() {
    for (size_t i = 0; i < slots.size(); i++) cfg.slots[i] = slots[i]->config();
    cfg.vsync = hud_ctx.vsync;
    cfg.hud_visible = hud_ctx.hud_visible;
    cfg.layout_mode = hud_ctx.layout_mode;
    cfg.slot_count = std::max(1, hud_ctx.slot_count);
    fpv::save_quad_config(config_path, cfg);
  };

  auto find_adapter = [&](const std::string &key) -> const fpv::UsbAdapterInfo * {
    for (const auto &d : last_devs) {
      if (fpv::adapter_key(d) == key) return &d;
    }
    return nullptr;
  };

  auto claimed_ports = [&]() {
    std::vector<std::pair<int, std::string>> claimed;
    for (const auto &s : slots) {
      if (!s->is_bound()) continue;
      const std::string k = s->bound_key();
      const size_t colon = k.find(':');
      if (colon != std::string::npos) {
        claimed.emplace_back(std::atoi(k.substr(0, colon).c_str()), k.substr(colon + 1));
      }
    }
    return claimed;
  };

  auto apply_card_tick = [&](bool show_msg) {
    last_devs = fpv::list_usb_adapters();
    std::vector<fpv::CardSlotView> views;
    views.reserve(slots.size());
    for (const auto &s : slots) {
      fpv::CardSlotView v;
      v.index = s->index();
      v.bound_key = s->is_bound() ? s->bound_key() : std::string();
      v.preferred_key = s->config().preferred_usb_key;
      views.push_back(std::move(v));
    }
    last_tick = cards.tick(SDL_GetTicks(), last_devs, views);
    hud_ctx.total_usb_found = last_tick.online_count;
    hud_ctx.online_count = last_tick.online_count;
    hud_ctx.usb2_warning_count = last_tick.usb2_count;
    hud_ctx.bus_crowded = last_tick.bus_crowded;
    hud_ctx.topology_warnings = last_tick.topology_warnings;
    hud_ctx.empty_guide = last_tick.empty_guide;
    hud_ctx.placeholder_slot = last_tick.placeholder_slot;
    hud_ctx.slot_count = std::max(1, last_tick.pane_count);
    hud_ctx.layout_mode = cards.layout_mode();
    cfg.layout_mode = cards.layout_mode();
    cfg.slot_count = hud_ctx.slot_count;
    fpv_set_usb_depth(cfg.effective_usb_depth(std::max(1, last_tick.online_count)));

    for (int idx : last_tick.unbind_slots) {
      if (idx < 0 || idx >= static_cast<int>(slots.size())) continue;
      auto &slot = *slots[static_cast<size_t>(idx)];
      slot.stop_dvr();
      slot.stop_diag_capture();
      slot.unbind();
    }
    auto claimed = claimed_ports();
    int bound_now = 0;
    for (const auto &op : last_tick.bind) {
      if (op.slot < 0 || op.slot >= static_cast<int>(slots.size())) continue;
      const fpv::UsbAdapterInfo *dev = find_adapter(op.key);
      if (!dev) continue;
      if (slots[static_cast<size_t>(op.slot)]->is_bound()) continue;
      slots[static_cast<size_t>(op.slot)]->mutable_config().preferred_usb_key = op.key;
      slots[static_cast<size_t>(op.slot)]->bind_adapter_async(*dev, cli.auto_usb3, claimed, &quit_flag);
      claimed.emplace_back(dev->bus, dev->port);
      bound_now++;
    }
    settings_ui.adapters = last_devs;
    settings_ui.topology_warnings = last_tick.topology_warnings;
    settings_ui.slot_keys.assign(slots.size(), {});
    for (size_t i = 0; i < slots.size(); i++) {
      settings_ui.slot_keys[i] = slots[i]->is_bound() ? slots[i]->bound_key() : slots[i]->config().preferred_usb_key;
    }
    if (hud_ctx.selected_slot >= hud_ctx.slot_count) hud_ctx.selected_slot = 0;
    if (hud_ctx.zoomed_slot >= hud_ctx.slot_count) hud_ctx.zoomed_slot = -1;

    if (show_msg) {
      if (last_devs.empty()) {
        set_global_toast("未找到 WinUSB RTL8812BU，请运行 check_usb_windows.ps1", 3500);
      } else if (bound_now > 0) {
        set_global_toast("已绑定 " + std::to_string(bound_now) + " 张新网卡");
      } else {
        set_global_toast("USB 扫描：检测到 " + std::to_string(last_devs.size()) + " 张网卡");
      }
    }
  };

  auto apply_runtime_settings = [&]() {
    hud_ctx.hud_visible = cfg.hud_visible;
    hud_ctx.vsync = cfg.vsync;
    hud_ctx.layout_mode = cfg.layout_mode;
    fpv::ui_font_set_user_scale(static_cast<float>(cfg.ui_font_scale_pct) / 100.0f);
    cards.set_layout_mode(cfg.layout_mode);
    SDL_SetRenderVSync(renderer, cfg.vsync ? 1 : 0);
    fpv_set_usb_pkt_timeout_ms(cfg.usb_timeout_ms);
    fpv_set_usb_unwedge_us(cfg.unwedge_us);
    fpv_set_allow_rate_fallback(cfg.allow_fallback);
    if (!cfg.output_dir.empty()) {
      output_dir = cfg.output_dir;
#ifdef _WIN32
      set_crash_dump_dir(output_dir);
#endif
    }
    fpv::set_ffmpeg_path_override(cfg.ffmpeg_path);
    fpv::set_ffmpeg_codec_override(cfg.ffmpeg_codec);
    fpv::refresh_ffmpeg_status(settings_ui, cfg);
    for (size_t i = 0; i < slots.size(); i++) {
      slots[i]->set_output_dir(output_dir);
      slots[i]->configure_local_stream(cfg.stream_enabled && static_cast<int>(i) == cfg.stream_slot,
                                       cfg.stream_proto, cfg.stream_url, cfg.stream_bitrate_kbps, cfg.stream_fps);
      if (!cfg.slots.empty()) {
        auto &sc = slots[i]->mutable_config();
        sc.comb = cfg.slots[0].comb;
        sc.smooth_lines = cfg.slots[0].smooth_lines;
        sc.rate_msps = cfg.slots[0].rate_msps;
        sc.diversity = cfg.slots[0].diversity;
        slots[i]->apply_radio_settings();
      }
    }
    for (auto &c : auto_ctls) c.set_config(cfg.auto_record);
    apply_card_tick(false);
  for (size_t i = 0; i < slots.size(); i++) {
    slots[i]->configure_local_stream(cfg.stream_enabled && static_cast<int>(i) == cfg.stream_slot,
                                     cfg.stream_proto, cfg.stream_url, cfg.stream_bitrate_kbps, cfg.stream_fps);
  }
    persist_config();
  };

  if (loaded_saved_config && cfg.loaded_from_version > 0 && cfg.loaded_from_version < 4) {
    set_global_toast("已迁移到多卡自动布局，垂直同步已关闭", 4500);
  }

  apply_card_tick(false);
  for (size_t i = 0; i < slots.size(); i++) {
    slots[i]->configure_local_stream(cfg.stream_enabled && static_cast<int>(i) == cfg.stream_slot,
                                     cfg.stream_proto, cfg.stream_url, cfg.stream_bitrate_kbps, cfg.stream_fps);
  }

  uint64_t last_render_ms = 0;
  uint64_t last_usb_poll_ms = SDL_GetTicks();
  uint64_t cached_disk_mb = fpv::disk_free_mb(output_dir);
  uint64_t last_disk_poll_ms = SDL_GetTicks();
  std::vector<fpv::QuadHitBox> hit_boxes;

  auto active_edit_slot = [&]() -> fpv::ReceiverSlot & {
    const int idx = std::clamp(hud_ctx.selected_slot, 0, static_cast<int>(slots.size()) - 1);
    return *slots[static_cast<size_t>(idx)];
  };

  auto apply_channel_pick = [&](int band, int ch) {
    if (band < 0 || band >= static_cast<int>(fpv::kBands.size()) || ch < 0 || ch >= 8) return;
    fpv::ChannelRef ref{band, ch};
    auto &s = active_edit_slot();
    s.tune(ref, ref.mhz(), s.config().kind_enum());
    persist_config();
  };

  while (!quit_flag.load()) {
    const uint64_t now_ms = SDL_GetTicks();
    const int top_bar_h = hud_ctx.hud_visible ? fpv::kUiTopBarH : 0;
    const int bot_bar_h = fpv::kUiBottomBarH;
    hud_ctx.settings_open = settings_ui.open;

    int win_w = 1440, win_h = 860, out_w = 1440, out_h = 860;
    SDL_GetWindowSize(window, &win_w, &win_h);
    SDL_GetCurrentRenderOutputSize(renderer, &out_w, &out_h);
    const float dpi = (win_w > 0) ? static_cast<float>(out_w) / static_cast<float>(win_w) : 1.0f;

    bool any_bound_disconnected = false;
    bool any_open_failed = false;
    for (const auto &s : slots) {
      if (s->is_bound() && !s->is_open() && !s->is_opening()) {
        any_bound_disconnected = true;
      }
      if (!s->is_open() && !s->is_opening() && !s->open_error().empty()) {
        any_open_failed = true;
      }
    }
    bool need_usb_poll = false;
    if (hud_ctx.online_count == 0) {
      need_usb_poll = (now_ms - last_usb_poll_ms >= 1000);
    } else if ((any_bound_disconnected || any_open_failed) &&
               (now_ms - last_usb_poll_ms >= 5000)) {
      need_usb_poll = true;
    }
#ifdef _WIN32
    if (!need_usb_poll && g_usb_hotplug_dirty.load(std::memory_order_acquire) &&
        (now_ms - g_usb_hotplug_ts_ms.load(std::memory_order_relaxed) >= 600)) {
      g_usb_hotplug_dirty.store(false, std::memory_order_release);
      need_usb_poll = true;
    }
#endif
    if (need_usb_poll) {
      last_usb_poll_ms = now_ms;
      apply_card_tick(false);
  for (size_t i = 0; i < slots.size(); i++) {
    slots[i]->configure_local_stream(cfg.stream_enabled && static_cast<int>(i) == cfg.stream_slot,
                                     cfg.stream_proto, cfg.stream_url, cfg.stream_bitrate_kbps, cfg.stream_fps);
  }
    }

    if (now_ms - last_disk_poll_ms >= 2000) {
      last_disk_poll_ms = now_ms;
      cached_disk_mb = fpv::disk_free_mb(output_dir);
    }

    for (auto &s : slots) {
      s->poll_status(true, true);
      s->poll_osd();
      s->service_local_stream();
    }
    if (cfg.stream_slot >= 0 && cfg.stream_slot < static_cast<int>(slots.size())) {
      settings_ui.stream_status = slots[static_cast<size_t>(cfg.stream_slot)]->local_stream_status();
    } else {
      settings_ui.stream_status = "推流未开启";
    }

    hud_ctx.occupied_channels.clear();
    for (const auto &s : slots) {
      if (!s->is_bound() && !s->is_open()) continue;
      hud_ctx.occupied_channels.push_back(
          fpv::OccupiedChannel{static_cast<int>(s->config().mhz + 0.5), s->index()});
    }

    const int diag_slot = [&]() {
      for (size_t i = 0; i < slots.size(); i++) {
        if (slots[i]->diag_active()) return static_cast<int>(i);
      }
      return -1;
    }();

    for (size_t i = 0; i < slots.size() && i < auto_ctls.size(); i++) {
      auto &slot = *slots[i];
      if (!slot.is_bound()) continue;
      quad::AutoRecordInput in;
      in.now_ms = now_ms;
      in.slot_index = static_cast<int>(i);
      in.ch_code = slot.config().ch_name;
      in.is_hdzero = slot.config().kind_enum() == kp::Kind::Hdz;
      in.locked = slot.status().watch_locked;
      in.tdm_frozen = false;
      in.dvr_active = slot.dvr_recording();
      in.diag_active = slot.diag_active();
      in.disk_free_mb = cached_disk_mb;
      const auto act = auto_ctls[i].update(in);
      if (act.stop_dvr) slot.stop_dvr();
      if (act.start_dvr) slot.start_dvr();
      if (act.stop_diag) slot.stop_diag_capture();
      if (act.start_diag) {
        if (diag_slot < 0) slot.start_diag_capture(cfg.diag_seconds, cfg.iq_seconds);
      }
      if (act.take_snapshot) slot.take_screenshot();
      if (act.disk_low_alert) {
        set_global_toast(act.reason_cn.empty() ? "磁盘剩余空间不足，已暂停自动录制" : act.reason_cn, 3500);
      } else if (!act.reason_cn.empty() &&
                 (act.start_dvr || act.stop_dvr || (act.start_diag && slot.diag_active()) || act.stop_diag)) {
        set_global_toast(act.reason_cn);
      }
    }

    bool had_events = false;
    SDL_Event ev;
    while (SDL_PollEvent(&ev)) {
      had_events = true;
      if (ev.type == SDL_EVENT_QUIT) {
        quit_flag.store(true);
      } else if (ev.type == SDL_EVENT_MOUSE_MOTION) {
        hud_ctx.mouse_x = ev.motion.x;
        hud_ctx.mouse_y = ev.motion.y;
      } else if (ev.type == SDL_EVENT_TEXT_INPUT && settings_ui.open) {
        fpv::handle_settings_key(settings_ui, cfg, SDLK_UNKNOWN, ev.text.text);
        apply_runtime_settings();
      } else if (ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN && ev.button.button == SDL_BUTTON_LEFT) {
        const float mx = ev.button.x;
        const float my = ev.button.y;
        if (settings_ui.open) {
          if (fpv::handle_settings_click(settings_ui, cfg, mx, my, win_w, win_h)) apply_runtime_settings();
          if (settings_ui.open) SDL_StartTextInput(window);
          else SDL_StopTextInput(window);
          continue;
        }
        bool handled = false;
        for (auto it = hit_boxes.rbegin(); it != hit_boxes.rend(); ++it) {
          if (mx >= it->rect.x && mx <= it->rect.x + it->rect.w && my >= it->rect.y &&
              my <= it->rect.y + it->rect.h) {
            handled = true;
            switch (it->action) {
              case fpv::QuadHudAction::None:
                break;
              case fpv::QuadHudAction::SelectSlot:
                hud_ctx.selected_slot = std::clamp(it->arg0, 0, std::max(0, hud_ctx.slot_count - 1));
                break;
              case fpv::QuadHudAction::ZoomSlot:
              case fpv::QuadHudAction::SlotZoom:
                hud_ctx.selected_slot = it->arg0;
                hud_ctx.zoomed_slot = (hud_ctx.zoomed_slot == it->arg0) ? -1 : it->arg0;
                break;
              case fpv::QuadHudAction::TogglePicker:
                hud_ctx.picker_open = !hud_ctx.picker_open;
                break;
              case fpv::QuadHudAction::OpenSlotPicker:
                hud_ctx.selected_slot = it->arg0;
                hud_ctx.picker_open = true;
                break;
              case fpv::QuadHudAction::ClosePicker:
                hud_ctx.picker_open = false;
                break;
              case fpv::QuadHudAction::SelectChannel:
                apply_channel_pick(it->arg0, it->arg1);
                hud_ctx.picker_open = false;
                break;
              case fpv::QuadHudAction::SetKindAnalog: {
                auto &s = active_edit_slot();
                s.tune(fpv::nearest_channel_ref(s.config().mhz), s.config().mhz, kp::Kind::Analog);
                persist_config();
                break;
              }
              case fpv::QuadHudAction::SetKindHdz: {
                auto &s = active_edit_slot();
                s.tune(fpv::nearest_channel_ref(s.config().mhz), s.config().mhz, kp::Kind::Hdz);
                persist_config();
                break;
              }
              case fpv::QuadHudAction::RefreshUsb:
                apply_card_tick(true);
                break;
              case fpv::QuadHudAction::SetLayoutMode:
                if (it->arg0 == 1) cfg.layout_mode = fpv::LayoutMode::One;
                else if (it->arg0 == 2) cfg.layout_mode = fpv::LayoutMode::Two;
                else if (it->arg0 == 4) cfg.layout_mode = fpv::LayoutMode::Four;
                else cfg.layout_mode = fpv::LayoutMode::Auto;
                apply_runtime_settings();
                break;
              case fpv::QuadHudAction::ToggleSettings:
                settings_ui.open = !settings_ui.open;
                hud_ctx.settings_open = settings_ui.open;
                fpv::refresh_ffmpeg_status(settings_ui, cfg);
                if (settings_ui.open) SDL_StartTextInput(window);
                else SDL_StopTextInput(window);
                break;
              case fpv::QuadHudAction::SlotRecord:
                hud_ctx.selected_slot = it->arg0;
                slots[static_cast<size_t>(it->arg0)]->toggle_dvr();
                break;
              case fpv::QuadHudAction::SlotSnapshot:
                hud_ctx.selected_slot = it->arg0;
                slots[static_cast<size_t>(it->arg0)]->take_screenshot();
                break;
              case fpv::QuadHudAction::SlotDiag:
                hud_ctx.selected_slot = it->arg0;
                slots[static_cast<size_t>(it->arg0)]->start_diag_capture(cfg.diag_seconds, cfg.iq_seconds);
                break;
              case fpv::QuadHudAction::SlotScan:
                hud_ctx.selected_slot = it->arg0;
                slots[static_cast<size_t>(it->arg0)]->scan(kp::kBoth);
                break;
              case fpv::QuadHudAction::ToggleSpectrumZoom:
                hud_ctx.spectrum_local_zoom = !hud_ctx.spectrum_local_zoom;
                break;
              case fpv::QuadHudAction::TuneSpectrumMhz: {
                auto &s = active_edit_slot();
                const double mhz = static_cast<double>(it->arg0);
                s.tune(fpv::nearest_channel_ref(mhz), mhz, s.config().kind_enum());
                persist_config();
                break;
              }
              default: {
                const fpv::QuadHudAction unhandled = it->action;
                (void)unhandled;
                break;
              }
            }
            break;
          }
        }
        if (!handled && !hud_ctx.picker_open && !settings_ui.open && !hud_ctx.empty_guide) {
          const int hit_slot = fpv::slot_at_point(mx, my, win_w, win_h, top_bar_h, bot_bar_h, hud_ctx.slot_count,
                                                  hud_ctx.zoomed_slot);
          if (hit_slot >= 0) {
            hud_ctx.selected_slot = hit_slot;
            if (hud_ctx.slot_count >= 2) {
              if (hud_ctx.zoomed_slot >= 0) hud_ctx.zoomed_slot = -1;
              else hud_ctx.zoomed_slot = hit_slot;
            }
          }
        }
      } else if (ev.type == SDL_EVENT_KEY_DOWN) {
        const SDL_Keycode key = ev.key.key;
        if (settings_ui.open) {
          fpv::handle_settings_key(settings_ui, cfg, key, nullptr);
          hud_ctx.settings_open = settings_ui.open;
          if (!settings_ui.open) SDL_StopTextInput(window);
          apply_runtime_settings();
          continue;
        }
        if (key == SDLK_Q) {
          quit_flag.store(true);
        } else if (key == SDLK_ESCAPE) {
          if (hud_ctx.picker_open) hud_ctx.picker_open = false;
          else if (hud_ctx.zoomed_slot >= 0) hud_ctx.zoomed_slot = -1;
        } else if (key == SDLK_O) {
          settings_ui.open = !settings_ui.open;
          hud_ctx.settings_open = settings_ui.open;
          fpv::refresh_ffmpeg_status(settings_ui, cfg);
          if (settings_ui.open) SDL_StartTextInput(window);
          else SDL_StopTextInput(window);
        } else if (key >= SDLK_1 && key <= SDLK_8) {
          const int idx = static_cast<int>(key - SDLK_1);
          if (idx < hud_ctx.slot_count) hud_ctx.selected_slot = idx;
        } else if (key == SDLK_F) {
          hud_ctx.zoomed_slot = (hud_ctx.zoomed_slot == hud_ctx.selected_slot) ? -1 : hud_ctx.selected_slot;
        } else if (key == SDLK_C || key == SDLK_SPACE) {
          hud_ctx.picker_open = !hud_ctx.picker_open;
        } else if (key == SDLK_M) {
          active_edit_slot().toggle_kind();
          persist_config();
        } else if (key == SDLK_LEFTBRACKET || key == SDLK_DOWN) {
          active_edit_slot().step_channel(-1);
          persist_config();
        } else if (key == SDLK_RIGHTBRACKET || key == SDLK_UP) {
          active_edit_slot().step_channel(1);
          persist_config();
        } else if (key == SDLK_S) {
          active_edit_slot().scan(kp::kBoth);
        } else if (key == SDLK_A) {
          active_edit_slot().cycle_diversity();
          persist_config();
        } else if (key == SDLK_D) {
          const int existing_diag = diag_slot;
          if (existing_diag >= 0) slots[static_cast<size_t>(existing_diag)]->stop_diag_capture();
          else active_edit_slot().start_diag_capture(cfg.diag_seconds, cfg.iq_seconds);
        } else if (key == SDLK_V) {
          active_edit_slot().toggle_dvr();
        } else if (key == SDLK_P) {
          active_edit_slot().take_screenshot();
        } else if (key == SDLK_R) {
          apply_card_tick(true);
        } else if (key == SDLK_H) {
          hud_ctx.hud_visible = !hud_ctx.hud_visible;
          persist_config();
        } else if (key == SDLK_I) {
          hud_ctx.osd_overlay = !hud_ctx.osd_overlay;
          set_global_toast(hud_ctx.osd_overlay ? "HDZero OSD 叠加已打开" : "HDZero OSD 叠加已关闭");
        } else if (key == SDLK_F11) {
          const bool fs = (SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN) != 0;
          SDL_SetWindowFullscreen(window, !fs);
        }
      }
    }

    bool any_update = false;
    for (auto &s : slots) {
      if (s->pull_texture(renderer)) any_update = true;
    }

    if (!cfg.vsync && !any_update && !had_events && (now_ms - last_render_ms < 8)) {
      SDL_Delay(1);
      continue;
    }

    hit_boxes.clear();
    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(renderer, 0x0B, 0x0E, 0x14, 255);
    SDL_RenderClear(renderer);

    if (hud_ctx.empty_guide) {
      fpv::render_empty_guide(renderer, win_w, win_h, dpi, hud_ctx);
    } else {
      const auto panes = fpv::compute_pane_layout(win_w, win_h, top_bar_h, bot_bar_h, hud_ctx.slot_count,
                                                  hud_ctx.zoomed_slot);
      for (const auto &pane : panes) {
        if (pane.slot_index == hud_ctx.placeholder_slot) {
          fpv::render_placeholder_card(renderer, pane, dpi, pane.slot_index == hud_ctx.selected_slot, hud_ctx);
          continue;
        }
        auto &slot = *slots[static_cast<size_t>(pane.slot_index)];
        const SDL_FRect dst_px{pane.rect.x * dpi, pane.rect.y * dpi, pane.rect.w * dpi, pane.rect.h * dpi};
        const bool show_video = slot.texture() && slot.has_fresh_frame() && slot.status().watch_locked;
        if (show_video) {
          float aspect = (slot.config().kind_enum() == kp::Kind::Hdz) ? (16.0f / 9.0f) : (4.0f / 3.0f);
          if (slot.status().aspect == "4:3") aspect = 4.0f / 3.0f;
          else if (slot.status().aspect == "16:9") aspect = 16.0f / 9.0f;
          else if (slot.tex_w() > 0 && slot.tex_h() > 0) {
            aspect = static_cast<float>(slot.tex_w()) / static_cast<float>(slot.tex_h());
          }
          const SDL_FRect fit = fpv::fit_aspect_in_rect(dst_px, aspect);
          SDL_RenderTexture(renderer, slot.texture(), nullptr, &fit);
          if (hud_ctx.osd_overlay && slot.config().kind_enum() == kp::Kind::Hdz) {
            fpv::render_hdz_osd_overlay(renderer, dpi, fit, dst_px, slot.osd(), slot.status().watch_locked);
          }
        }
        fpv::render_slot_overlay(renderer, pane, dpi, slot, pane.slot_index == hud_ctx.selected_slot,
                                 hud_ctx.hud_visible, hud_ctx.total_usb_found, now_ms, &hit_boxes, &hud_ctx);
      }
    }

    fpv::render_quad_top_bar(renderer, win_w, dpi, hud_ctx, &hit_boxes);
    fpv::render_quad_toast(renderer, win_w, dpi, hud_ctx, now_ms);

    const bool show_picker = hud_ctx.picker_open && !hud_ctx.empty_guide;
    fpv_spectrum_set_active(show_picker);
    if (show_picker) {
      fpv::render_quad_channel_picker(renderer, win_w, win_h, dpi, active_edit_slot(), hud_ctx, &hit_boxes);
    }
    if (settings_ui.open) {
      fpv::render_settings_panel(renderer, win_w, win_h, dpi, cfg, settings_ui, hud_ctx.mouse_x, hud_ctx.mouse_y,
                                 &hit_boxes);
    }

    SDL_RenderPresent(renderer);
    last_render_ms = now_ms;
  }

  quit_flag.store(true);
  persist_config();
  for (auto &s : slots) s->unbind();
  fpv::hdz_osd_font_shutdown();
  fpv::ui_font_shutdown();
  SDL_DestroyRenderer(renderer);
  SDL_DestroyWindow(window);
#ifdef _WIN32
  SDL_SetWindowsMessageHook(nullptr, nullptr);
#endif
  SDL_Quit();
  return 0;
}
