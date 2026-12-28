// SPDX-License-Identifier: GPL-2.0-only
// Persistent configuration for multi-channel (1..8 slots) FPV-QuadRX ground station.
#pragma once

#include <algorithm>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "auto_record_controller.h"
#include "channels.h"
#include "radio.h"

namespace fpv {

enum class LayoutMode { Auto = 0, One = 1, Two = 2, Four = 4 };

inline LayoutMode parse_layout_mode(const std::string &s) {
  if (s == "1") return LayoutMode::One;
  if (s == "2") return LayoutMode::Two;
  if (s == "4") return LayoutMode::Four;
  return LayoutMode::Auto;
}

inline const char *layout_mode_str(LayoutMode m) {
  switch (m) {
    case LayoutMode::One:
      return "1";
    case LayoutMode::Two:
      return "2";
    case LayoutMode::Four:
      return "4";
    case LayoutMode::Auto:
      return "auto";
  }
  return "auto";
}

inline void layout_mode_never(LayoutMode m) {
  switch (m) {
    case LayoutMode::Auto:
    case LayoutMode::One:
    case LayoutMode::Two:
    case LayoutMode::Four:
      break;
  }
}

struct SlotConfig {
  double mhz = 5658.0;
  std::string ch_name = "R1";
  std::string kind = "hdzero";       // "hdzero" | "analog"
  std::string diversity = "combine"; // "one" | "combine" | "best"
  bool gain_auto = true;
  double gain_db = 15.0;
  bool comb = true;
  bool smooth_lines = true;
  int rate_msps = 40;
  std::string preferred_usb_key;     // optional "bus:port" pin

  kp::Kind kind_enum() const { return (kind == "hdzero" || kind == "hdz") ? kp::Kind::Hdz : kp::Kind::Analog; }
  kp::Diversity diversity_enum() const {
    if (diversity == "one" || diversity == "1" || diversity == "a") return kp::Diversity::One;
    if (diversity == "best") return kp::Diversity::Best;
    return kp::Diversity::Combine;
  }
  static std::string diversity_str(kp::Diversity d) {
    switch (d) {
      case kp::Diversity::One: return "one";
      case kp::Diversity::Best: return "best";
      case kp::Diversity::Combine: return "combine";
    }
    return "combine";
  }
  static std::string kind_str(kp::Kind k) { return k == kp::Kind::Hdz ? "hdzero" : "analog"; }
};

struct QuadConfig {
  int config_version = 4;    // v4: layout_mode, one dongle per slot, no single-card multi-path
  int loaded_from_version = 0;  // file version before in-memory upgrade; 0 = not loaded
  int slot_count = 1;        // 1..8 display panes; auto layout updates this at runtime
  LayoutMode layout_mode = LayoutMode::Auto;
  int usb_depth = 0;         // 0 = auto (768 for 1 live card; 512 when >=2 live cards)
  unsigned usb_timeout_ms = 200;
  int unwedge_us = -1;       // -1 = auto (0 on clean hosts; only arms 100 us after a real 200 ms C2H wedge)
  bool allow_fallback = false;
  bool vsync = false;        // OFF by default for lowest glass-to-glass latency
  bool hud_visible = true;
  int ui_font_scale_pct = 100;       // 80..150, step 10
  std::vector<SlotConfig> slots;

  bool stream_enabled = false;
  std::string stream_proto = "udp";  // "udp" | "rtsp" | "rtmp"
  std::string stream_url = "udp://127.0.0.1:1234?pkt_size=1316";
  int stream_bitrate_kbps = 6000;    // 1000..25000, step 1000
  int stream_fps = 60;               // 30 | 60 | 90
  int stream_slot = 0;               // 0..3

  quad::AutoRecordConfig auto_record;
  std::string output_dir;            // empty = exe_dir/captures
  std::string ffmpeg_path;           // empty = FPV_FFMPEG / PATH
  std::string ffmpeg_codec;          // empty = default libx264
  double diag_seconds = 10.0;
  double iq_seconds = 2.0;

  int effective_usb_depth(int live_card_count) const {
    if (usb_depth > 0) return std::clamp(usb_depth, 32, 1024);
    return (live_card_count >= 2) ? 512 : 768;
  }
  int effective_usb_depth() const {
    if (usb_depth > 0) return std::clamp(usb_depth, 32, 1024);
    return effective_usb_depth(1);
  }
};

// Build default config with non-overlapping Raceband channels:
// Slot 1: R1 (5658) HDZero, Slot 2: R3 (5732) HDZero, Slot 3: R6 (5843) Analog, Slot 4: R8 (5917) Analog
// (Slots 5..8 continue with R2, R4, R5, R7).
QuadConfig default_quad_config(int slot_count = 1);

// Parse CLI --slot spec "<N>:<CH|MHz>:<hdz|analog>" (1-based N).
bool parse_slot_spec(const std::string &spec, int &out_index0, double &out_mhz, ChannelRef &out_ref,
                     kp::Kind &out_kind);

bool load_quad_config(const std::string &path, QuadConfig &out);
bool save_quad_config(const std::string &path, const QuadConfig &cfg);

}  // namespace fpv
