// SPDX-License-Identifier: GPL-2.0-only
#include "quad_config.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>

namespace fpv {
namespace {

std::string trim(const std::string &s) {
  size_t a = 0;
  while (a < s.size() && std::isspace(static_cast<unsigned char>(s[a]))) a++;
  size_t b = s.size();
  while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) b--;
  return s.substr(a, b - a);
}

std::string lower_str(std::string s) {
  for (char &c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

bool parse_bool(const std::string &v, bool fallback) {
  const std::string l = lower_str(v);
  if (l == "1" || l == "true" || l == "on" || l == "yes") return true;
  if (l == "0" || l == "false" || l == "off" || l == "no") return false;
  return fallback;
}

}  // namespace

QuadConfig default_quad_config(int slot_count) {
  QuadConfig cfg;
  cfg.slot_count = std::clamp(slot_count, 1, 8);
  cfg.slots.resize(static_cast<size_t>(cfg.slot_count));

  // Non-overlapping Raceband preset for minimal inter-channel interference.
  static constexpr struct {
    int ch_idx;  // 0..7 in Raceband (kBands[0])
    const char *kind;
  } kPresets[8] = {
      {0, "hdzero"},  // Slot 1: R1 5658 MHz
      {2, "hdzero"},  // Slot 2: R3 5732 MHz
      {5, "analog"},  // Slot 3: R6 5843 MHz
      {7, "analog"},  // Slot 4: R8 5917 MHz
      {1, "hdzero"},  // Slot 5: R2 5695 MHz
      {3, "hdzero"},  // Slot 6: R4 5769 MHz
      {4, "analog"},  // Slot 7: R5 5806 MHz
      {6, "analog"},  // Slot 8: R7 5880 MHz
  };

  for (int i = 0; i < cfg.slot_count; i++) {
    ChannelRef ref{0, kPresets[i].ch_idx};
    SlotConfig &sc = cfg.slots[static_cast<size_t>(i)];
    sc.mhz = ref.mhz();
    sc.ch_name = ref.name();
    sc.kind = kPresets[i].kind;
    sc.diversity = "combine";
    sc.gain_auto = true;
    sc.gain_db = 15.0;
    sc.comb = true;
    sc.smooth_lines = true;
    sc.rate_msps = 40;
  }
  return cfg;
}

bool parse_slot_spec(const std::string &spec, int &out_index0, double &out_mhz, ChannelRef &out_ref,
                     kp::Kind &out_kind) {
  const size_t p1 = spec.find(':');
  if (p1 == std::string::npos) return false;
  const size_t p2 = spec.find(':', p1 + 1);
  if (p2 == std::string::npos) return false;

  const std::string idx_s = trim(spec.substr(0, p1));
  const std::string ch_s = trim(spec.substr(p1 + 1, p2 - p1 - 1));
  const std::string kind_s = lower_str(trim(spec.substr(p2 + 1)));

  char *end = nullptr;
  const long idx1 = std::strtol(idx_s.c_str(), &end, 10);
  if (end == idx_s.c_str() || *end != '\0' || idx1 < 1 || idx1 > 8) return false;

  if (!parse_channel_or_mhz(ch_s, out_mhz, &out_ref)) return false;

  if (kind_s == "hdz" || kind_s == "hdzero") {
    out_kind = kp::Kind::Hdz;
  } else if (kind_s == "ana" || kind_s == "analog") {
    out_kind = kp::Kind::Analog;
  } else {
    return false;
  }

  out_index0 = static_cast<int>(idx1 - 1);
  return true;
}

bool load_quad_config(const std::string &path, QuadConfig &out) {
  std::ifstream in(path);
  if (!in.is_open()) return false;

  QuadConfig cfg = default_quad_config(out.slot_count > 0 ? out.slot_count : 1);
  int loaded_version = 1;
  bool saw_unwedge = false;
  bool saw_slot_count = false;
  bool saw_layout_mode = false;
  std::string line;
  while (std::getline(in, line)) {
    line = trim(line);
    if (line.empty() || line[0] == '#' || line[0] == ';') continue;
    const size_t eq = line.find('=');
    if (eq == std::string::npos) continue;
    const std::string k = lower_str(trim(line.substr(0, eq)));
    const std::string v = trim(line.substr(eq + 1));

    if (k == "config_version") {
      loaded_version = std::atoi(v.c_str());
    } else if (k == "slot_count") {
      saw_slot_count = true;
      const int n = std::clamp(std::atoi(v.c_str()), 1, 8);
      if (n > static_cast<int>(cfg.slots.size())) {
        const QuadConfig def = default_quad_config(n);
        cfg.slots.resize(static_cast<size_t>(n));
        for (int i = cfg.slot_count; i < n; i++) cfg.slots[static_cast<size_t>(i)] = def.slots[static_cast<size_t>(i)];
      } else {
        cfg.slots.resize(static_cast<size_t>(n));
      }
      cfg.slot_count = n;
    } else if (k == "layout_mode") {
      saw_layout_mode = true;
      cfg.layout_mode = parse_layout_mode(lower_str(v));
    } else if (k == "usb_depth") {
      cfg.usb_depth = std::atoi(v.c_str());
    } else if (k == "usb_timeout_ms") {
      cfg.usb_timeout_ms = static_cast<unsigned>(std::clamp(std::atoi(v.c_str()), 20, 1000));
    } else if (k == "unwedge_us") {
      cfg.unwedge_us = std::atoi(v.c_str());
      saw_unwedge = true;
    } else if (k == "allow_fallback") {
      cfg.allow_fallback = parse_bool(v, cfg.allow_fallback);
    } else if (k == "vsync") {
      cfg.vsync = parse_bool(v, cfg.vsync);
    } else if (k == "rx_mode" || k == "tdm_quad" || k == "tdm_min_dwell_ms") {
      // v3 single-card multi-path keys are ignored on load.
    } else if (k == "hud_visible") {
      cfg.hud_visible = parse_bool(v, cfg.hud_visible);
    } else if (k == "ui_font_scale_pct") {
      cfg.ui_font_scale_pct = std::clamp(std::atoi(v.c_str()), 80, 150);
    } else if (k == "stream.enabled") {
      cfg.stream_enabled = parse_bool(v, cfg.stream_enabled);
    } else if (k == "stream.proto") {
      const std::string l = lower_str(v);
      if (l == "udp" || l == "rtsp" || l == "rtmp") cfg.stream_proto = l;
    } else if (k == "stream.url") {
      if (!v.empty()) cfg.stream_url = v;
    } else if (k == "stream.bitrate_kbps") {
      cfg.stream_bitrate_kbps = std::clamp(std::atoi(v.c_str()), 1000, 25000);
    } else if (k == "stream.fps") {
      const int f = std::atoi(v.c_str());
      cfg.stream_fps = (f == 30 || f == 90) ? f : 60;
    } else if (k == "stream.slot") {
      cfg.stream_slot = std::clamp(std::atoi(v.c_str()), 0, 3);
    } else if (k.rfind("slot", 0) == 0 && k.size() > 6 && k[4] >= '1' && k[4] <= '8' && k[5] == '.') {
      const int idx = k[4] - '1';
      if (idx >= static_cast<int>(cfg.slots.size())) {
        const QuadConfig def = default_quad_config(idx + 1);
        const size_t old = cfg.slots.size();
        cfg.slots.resize(static_cast<size_t>(idx + 1));
        for (size_t i = old; i < cfg.slots.size(); i++) cfg.slots[i] = def.slots[i];
        cfg.slot_count = static_cast<int>(cfg.slots.size());
      }
      SlotConfig &sc = cfg.slots[static_cast<size_t>(idx)];
      const std::string field = k.substr(6);
      if (field == "mhz") {
        double m = std::strtod(v.c_str(), nullptr);
        if (m >= 5080.0 && m <= 6165.0) {
          sc.mhz = m;
          sc.ch_name = nearest_channel_ref(m).name();
        }
      } else if (field == "ch") {
        double m = 0;
        ChannelRef ref{};
        if (parse_channel_or_mhz(v, m, &ref)) {
          sc.mhz = m;
          sc.ch_name = ref.name();
        }
      } else if (field == "kind") {
        const std::string l = lower_str(v);
        sc.kind = (l == "hdzero" || l == "hdz") ? "hdzero" : "analog";
      } else if (field == "diversity") {
        const std::string l = lower_str(v);
        if (l == "one" || l == "combine" || l == "best") sc.diversity = l;
      } else if (field == "gain_auto") {
        sc.gain_auto = parse_bool(v, sc.gain_auto);
      } else if (field == "gain_db") {
        sc.gain_db = std::clamp(std::strtod(v.c_str(), nullptr), -1.0, 49.0);
      } else if (field == "comb") {
        sc.comb = parse_bool(v, sc.comb);
      } else if (field == "smooth_lines") {
        sc.smooth_lines = parse_bool(v, sc.smooth_lines);
      } else if (field == "rate_msps") {
        const int r = std::atoi(v.c_str());
        sc.rate_msps = (r == 20) ? 20 : 40;
      } else if (field == "usb_key") {
        sc.preferred_usb_key = v;
      }
    } else if (k == "auto_record.enabled") {
      cfg.auto_record.enabled = parse_bool(v, cfg.auto_record.enabled);
    } else if (k == "auto_record.mode") {
      const std::string l = lower_str(v);
      if (l == "diag" || l == "diagonly") cfg.auto_record.mode = quad::AutoRecordMode::DiagOnly;
      else if (l == "both") cfg.auto_record.mode = quad::AutoRecordMode::Both;
      else cfg.auto_record.mode = quad::AutoRecordMode::DvrOnly;
    } else if (k == "auto_record.kind") {
      const std::string l = lower_str(v);
      if (l == "hdzero" || l == "hdz") cfg.auto_record.kind_filter = quad::AutoRecordKindFilter::HdZeroOnly;
      else if (l == "analog") cfg.auto_record.kind_filter = quad::AutoRecordKindFilter::AnalogOnly;
      else cfg.auto_record.kind_filter = quad::AutoRecordKindFilter::All;
    } else if (k == "auto_record.band_mask") {
      cfg.auto_record.band_mask = static_cast<uint8_t>(std::clamp(std::atoi(v.c_str()), 0, 63));
    } else if (k == "auto_record.channels") {
      cfg.auto_record.channel_allowlist = quad::AutoRecordController::parse_csv_list(v);
    } else if (k == "auto_record.slot_mask") {
      cfg.auto_record.slot_mask = static_cast<uint8_t>(std::clamp(std::atoi(v.c_str()), 0, 255));
    } else if (k == "auto_record.lock_hold_ms") {
      cfg.auto_record.lock_hold_ms = static_cast<uint32_t>(std::clamp(std::atoi(v.c_str()), 0, 10000));
    } else if (k == "auto_record.unlock_grace_ms") {
      cfg.auto_record.unlock_grace_ms = static_cast<uint32_t>(std::clamp(std::atoi(v.c_str()), 0, 30000));
    } else if (k == "auto_record.max_segment_sec") {
      cfg.auto_record.max_segment_sec = static_cast<uint32_t>(std::max(0, std::atoi(v.c_str())));
    } else if (k == "auto_record.cooldown_sec") {
      cfg.auto_record.cooldown_sec = static_cast<uint32_t>(std::clamp(std::atoi(v.c_str()), 0, 600));
    } else if (k == "auto_record.snapshot_on_lock") {
      cfg.auto_record.snapshot_on_lock = parse_bool(v, cfg.auto_record.snapshot_on_lock);
    } else if (k == "auto_record.disk_min_free_mb") {
      cfg.auto_record.disk_min_free_mb = static_cast<uint64_t>(std::max(0, std::atoi(v.c_str())));
    } else if (k == "output_dir") {
      cfg.output_dir = v;
    } else if (k == "ffmpeg_path") {
      cfg.ffmpeg_path = v;
    } else if (k == "ffmpeg_codec") {
      cfg.ffmpeg_codec = v;
    } else if (k == "diag_seconds") {
      cfg.diag_seconds = std::clamp(std::strtod(v.c_str(), nullptr), 1.0, 120.0);
    } else if (k == "iq_seconds") {
      cfg.iq_seconds = std::clamp(std::strtod(v.c_str(), nullptr), 0.0, 10.0);
    }
  }

  // Migrate v1 configs that saved the old hardcoded unwedge_us=100 default to auto (-1).
  if (loaded_version < 2 && saw_unwedge && cfg.unwedge_us == 100) {
    cfg.unwedge_us = -1;
  }
  // v2 files keep their stored slot_count (often 4). Missing slot_count stays at the caller's default.
  if (!saw_slot_count && loaded_version >= 2) {
    cfg.slot_count = std::clamp(cfg.slot_count, 1, 8);
  }
  if (loaded_version < 4) {
    cfg.layout_mode = LayoutMode::Auto;
    cfg.vsync = false;
  } else if (!saw_layout_mode) {
    cfg.layout_mode = LayoutMode::Auto;
  }
  cfg.loaded_from_version = loaded_version;
  cfg.config_version = 4;

  out = std::move(cfg);
  return true;
}

bool save_quad_config(const std::string &path, const QuadConfig &cfg) {
  std::ofstream out(path, std::ios::trunc);
  if (!out.is_open()) return false;

  out << "# FPV-QuadRX configuration\n";
  out << "config_version=4\n";
  out << "slot_count=" << cfg.slot_count << "\n";
  out << "layout_mode=" << layout_mode_str(cfg.layout_mode) << "\n";
  out << "usb_depth=" << cfg.usb_depth << "\n";
  out << "usb_timeout_ms=" << cfg.usb_timeout_ms << "\n";
  out << "unwedge_us=" << cfg.unwedge_us << "\n";
  out << "allow_fallback=" << (cfg.allow_fallback ? "1" : "0") << "\n";
  out << "vsync=" << (cfg.vsync ? "1" : "0") << "\n";
  out << "hud_visible=" << (cfg.hud_visible ? "1" : "0") << "\n";
  out << "ui_font_scale_pct=" << std::clamp(cfg.ui_font_scale_pct, 80, 150) << "\n";
  out << "stream.enabled=" << (cfg.stream_enabled ? "1" : "0") << "\n";
  out << "stream.proto=" << cfg.stream_proto << "\n";
  out << "stream.url=" << cfg.stream_url << "\n";
  out << "stream.bitrate_kbps=" << std::clamp(cfg.stream_bitrate_kbps, 1000, 25000) << "\n";
  out << "stream.fps=" << cfg.stream_fps << "\n";
  out << "stream.slot=" << std::clamp(cfg.stream_slot, 0, 3) << "\n";
  out << "output_dir=" << cfg.output_dir << "\n";
  out << "ffmpeg_path=" << cfg.ffmpeg_path << "\n";
  out << "ffmpeg_codec=" << cfg.ffmpeg_codec << "\n";
  out << "diag_seconds=" << cfg.diag_seconds << "\n";
  out << "iq_seconds=" << cfg.iq_seconds << "\n";
  out << "auto_record.enabled=" << (cfg.auto_record.enabled ? "1" : "0") << "\n";
  const char *mode = "dvr";
  if (cfg.auto_record.mode == quad::AutoRecordMode::DiagOnly) mode = "diag";
  else if (cfg.auto_record.mode == quad::AutoRecordMode::Both) mode = "both";
  out << "auto_record.mode=" << mode << "\n";
  const char *kind = "all";
  if (cfg.auto_record.kind_filter == quad::AutoRecordKindFilter::HdZeroOnly) kind = "hdzero";
  else if (cfg.auto_record.kind_filter == quad::AutoRecordKindFilter::AnalogOnly) kind = "analog";
  out << "auto_record.kind=" << kind << "\n";
  out << "auto_record.band_mask=" << static_cast<int>(cfg.auto_record.band_mask) << "\n";
  out << "auto_record.channels=" << quad::AutoRecordController::join_csv_list(cfg.auto_record.channel_allowlist) << "\n";
  out << "auto_record.slot_mask=" << static_cast<int>(cfg.auto_record.slot_mask) << "\n";
  out << "auto_record.lock_hold_ms=" << cfg.auto_record.lock_hold_ms << "\n";
  out << "auto_record.unlock_grace_ms=" << cfg.auto_record.unlock_grace_ms << "\n";
  out << "auto_record.max_segment_sec=" << cfg.auto_record.max_segment_sec << "\n";
  out << "auto_record.cooldown_sec=" << cfg.auto_record.cooldown_sec << "\n";
  out << "auto_record.snapshot_on_lock=" << (cfg.auto_record.snapshot_on_lock ? "1" : "0") << "\n";
  out << "auto_record.disk_min_free_mb=" << cfg.auto_record.disk_min_free_mb << "\n\n";

  for (size_t i = 0; i < cfg.slots.size(); i++) {
    const SlotConfig &sc = cfg.slots[i];
    const std::string prefix = "slot" + std::to_string(i + 1) + ".";
    out << prefix << "ch=" << sc.ch_name << "\n";
    out << prefix << "mhz=" << static_cast<int>(sc.mhz + 0.5) << "\n";
    out << prefix << "kind=" << sc.kind << "\n";
    out << prefix << "diversity=" << sc.diversity << "\n";
    out << prefix << "gain_auto=" << (sc.gain_auto ? "1" : "0") << "\n";
    out << prefix << "gain_db=" << sc.gain_db << "\n";
    out << prefix << "comb=" << (sc.comb ? "1" : "0") << "\n";
    out << prefix << "smooth_lines=" << (sc.smooth_lines ? "1" : "0") << "\n";
    out << prefix << "rate_msps=" << sc.rate_msps << "\n";
    if (!sc.preferred_usb_key.empty()) {
      out << prefix << "usb_key=" << sc.preferred_usb_key << "\n";
    }
    out << "\n";
  }

  return out.good();
}

}  // namespace fpv
