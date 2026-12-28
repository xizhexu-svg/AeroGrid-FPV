// SPDX-License-Identifier: GPL-2.0-only
// Lightweight parser for kp::Radio::status_json().
#pragma once

#include <cstdint>
#include <string>

namespace fpv {

struct RadioStatus {
  bool open = false;
  bool usb3 = false;
  std::string chip;
  std::string rx_state;
  std::string rx_error;
  std::string last_fault;
  std::string mode = "idle";  // idle | scan | watch | test

  double watch_hz = 0;
  std::string watch_kind = "analog";  // analog | hdzero
  std::string watch_name;
  bool watch_locked = false;
  double watch_fps = 0;
  int watch_bars = 0;
  double watch_latency_ms = 0;
  double watch_load = 0;
  uint64_t watch_dropped = 0;
  std::string watch_usb = "ok";

  double gain_db = -1;
  bool gain_auto = true;
  int antennas = 1;
  int ant_active = -1;
  double watch_msps = 0;
  bool fallback = false;
  uint64_t restarts = 0;
  uint64_t reopens = 0;
  uint64_t bank_drops = 0;
  double ship_max_us = 0;

  int scan_step = 0;
  int scan_steps = 0;

  // Analog / HDZero details
  std::string std_name;
  bool colour = false;
  bool holding = false;
  double snr_db = -1;
  bool have_ant_snr = false;
  double ant_snr_a = 0;
  double ant_snr_b = 0;
  std::string hdz_format;
  bool hdz_decoded = true;
  double evm_db = 0;
  std::string aspect;  // "4:3", "16:9", or empty
  double level_a = 0.0;
  bool narrow_no_lock_hint = false;

  // HDZero data link (status JSON "link")
  std::string link_fc;
  int link_cols = 0;
  int link_rows = 0;
  uint64_t link_packets = 0;
  uint64_t link_bad = 0;
  int link_vtx_temp = -1;
};

RadioStatus parse_radio_status(const std::string &json);

// Watch status should report the configured path count. Runtime _ants is reset to 1
// on every watch restart and only returns to 2 after the first HDZero bank.
int reported_watch_antennas(bool watching, int adapter_paths, bool diversity_one, int runtime_ants);

}  // namespace fpv
