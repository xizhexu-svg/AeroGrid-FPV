// SPDX-License-Identifier: GPL-2.0-only
// Synchronized diagnostic capture: FrontEnd CSV + 10 Hz status JSONL + visual mosaic metrics
// + periodic/anomaly lossless PNG snapshots + optional MP4 DVR + raw dual-antenna IQ.
#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "recorder.h"

namespace kp {
class Radio;
}

namespace fpv {

struct DiagCaptureConfig {
  std::string base_dir;
  double duration_s = 10.0;
  double iq_seconds = 2.0;
  double periodic_png_s = 0.5;
  int max_anomaly_pngs = 25;
  std::string ch_name;
  double mhz = 5880.0;
  std::string kind = "hdzero";
  // "watch" (default) or "raw_dual". raw_dual records both simultaneous branches.
  std::string mode = "watch";
  double lo_mhz = 0.0;
  std::string ch_name1;
  double mhz1 = 0.0;
  std::string kind1;
};

struct DiagDualBranchStatus {
  std::string ch_name;
  double mhz = 0.0;
  std::string kind;
  bool locked = false;
  double fps = 0.0;
  double evm_db = 0.0;
  uint64_t frames = 0;
  uint64_t dropped = 0;
  double block_edge = 0.0;
};

class DiagCapture {
 public:
  DiagCapture() = default;
  ~DiagCapture();
  DiagCapture(const DiagCapture &) = delete;
  DiagCapture &operator=(const DiagCapture &) = delete;

  bool start(const DiagCaptureConfig &cfg, kp::Radio *radio, std::string *err = nullptr);
  void stop();

  // Feed complete RGBA32 video frames (non-blocking; visual analysis, CSV, DVR, and PNG encode run async).
  void on_frame(const uint8_t *rgba, int width, int height, bool finished);
  // Dual-path feed. slot 0/1 map to the two simultaneous branches. Watch mode treats this as slot 0.
  void on_frame_slot(int slot, const uint8_t *rgba, int width, int height, bool finished);
  // Feed radio.status_json() snapshots (throttled to <=10 Hz).
  void on_status_json(const std::string &json);
  // Write a composed raw_dual status row (mode, LO, per-branch metrics, bank_drops).
  void on_dual_status(double lo_mhz, uint64_t bank_drops, const DiagDualBranchStatus &b0,
                      const DiagDualBranchStatus &b1);
  bool is_raw_dual() const { return _cfg.mode == "raw_dual"; }
  double last_block_edge(int slot) const;
  // Returns true while still running; automatically calls stop() when elapsed >= duration_s.
  bool tick();

  bool is_active() const { return _active.load(std::memory_order_relaxed); }
  double elapsed_s() const;
  double duration_s() const { return _cfg.duration_s; }
  std::string dir() const;
  std::string summary_line() const;

 private:
  struct FrameJob {
    std::vector<uint8_t> rgba;
    int width = 0;
    int height = 0;
    int slot = 0;
    std::chrono::steady_clock::time_point ts{};
  };
  struct SlotVisualState {
    uint64_t frame_idx = 0;
    int last_w = 0;
    int last_h = 0;
    std::vector<uint8_t> prev_small;
    int small_w = 0;
    int small_h = 0;
    double base_edge = 0.0;
    double base_diff = 0.0;
    double base_sat = 0.0;
    double sum_edge = 0.0;
    double max_edge = 0.0;
    double sum_diff = 0.0;
    double max_diff = 0.0;
    double sum_sat = 0.0;
    double max_sat = 0.0;
    double last_block_edge = 0.0;
    int periodic_pngs = 0;
    int anomaly_pngs = 0;
    std::chrono::steady_clock::time_point last_periodic_png_tp{};
    std::chrono::steady_clock::time_point last_anomaly_png_tp{};
  };
  struct PngJob {
    std::string path;
    std::vector<uint8_t> rgba;
    int width = 0;
    int height = 0;
  };
  static constexpr size_t kMaxFrameQueue = 6;
  static constexpr size_t kMaxFramePool = 8;
  static constexpr int kMaxSlots = 2;

  void frame_worker_loop();
  void png_worker_loop();
  void write_summary_locked();
  void enqueue_frame(int slot, const uint8_t *rgba, int width, int height, bool finished);
  void reset_slot_visual_locked();

  DiagCaptureConfig _cfg;
  std::atomic<bool> _active{false};

  mutable std::mutex _m;
  std::string _dir;
  std::string _frames_dir;
  std::string _summary_line;
  FILE *_status_fp = nullptr;
  FILE *_visual_fp = nullptr;
  std::chrono::steady_clock::time_point _t0{};
  std::chrono::steady_clock::time_point _last_status_tp{};
  std::chrono::steady_clock::time_point _last_periodic_png_tp{};
  std::chrono::steady_clock::time_point _last_anomaly_png_tp{};

  // Visual metrics state (only mutated by frame_worker_loop while running)
  SlotVisualState _slot_vis[kMaxSlots];
  uint64_t _frame_idx = 0;
  int _last_w = 0;
  int _last_h = 0;
  int _periodic_pngs = 0;
  int _anomaly_pngs = 0;
  DiagDualBranchStatus _last_dual_b0;
  DiagDualBranchStatus _last_dual_b1;
  uint64_t _last_bank_drops = 0;
  double _last_lo_mhz = 0.0;
  bool _have_dual_status = false;
  std::atomic<int> _png_dropped{0};
  std::atomic<uint64_t> _frames_dropped{0};
  std::atomic<uint64_t> _session_gen{0};
  uint64_t _status_rows = 0;
  bool _iq_started = false;
  bool _dvr_attempted = false;
  bool _dvr_started = false;

  DvrRecorder _dvr;

  // Async frame analysis & DVR queue (decouples DSP decode thread from metrics/IO/ffmpeg)
  std::mutex _fm;
  std::condition_variable _fcv;
  std::deque<FrameJob> _frame_queue;
  std::vector<std::vector<uint8_t>> _frame_pool;
  bool _frame_quit = false;
  std::thread _frame_thread;

  // Async PNG writer
  std::mutex _pm;
  std::condition_variable _pcv;
  std::deque<PngJob> _png_queue;
  bool _png_quit = false;
  std::thread _png_thread;
};

}  // namespace fpv
