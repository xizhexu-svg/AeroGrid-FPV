// SPDX-License-Identifier: GPL-2.0-only
// Encapsulates one independent FPV receiver slot (kp::Radio + dirty-strip GPU texture + DVR).
#pragma once

#include <SDL3/SDL.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "channels.h"
#include "diag_capture.h"
#include "hdz_osd.h"
#include "picture_hooks.h"
#include "quad_config.h"
#include "radio.h"
#include "recorder.h"
#include "status_parse.h"
#include "usb_devices.h"

namespace fpv {

struct SharedSlotFrame {
  mutable std::mutex m;
  std::vector<uint8_t> pixels;
  int width = 0;
  int height = 0;
  int dirty_y0 = 0;
  int dirty_y1 = 0;
  bool dirty = false;
  bool full_refresh = false;
  bool is_hdz = false;
  uint64_t seq = 0;
  std::chrono::steady_clock::time_point last_rx{};
};

class ReceiverSlot {
 public:
  explicit ReceiverSlot(int index, const SlotConfig &cfg, std::string output_dir);
  ~ReceiverSlot();
  ReceiverSlot(const ReceiverSlot &) = delete;
  ReceiverSlot &operator=(const ReceiverSlot &) = delete;

  int index() const { return _index; }
  const SlotConfig &config() const { return _cfg; }
  SlotConfig &mutable_config() { return _cfg; }

  // Bind a specific USB adapter asynchronously (switches USB2->USB3 if requested, opens kp::Radio).
  void bind_adapter_async(const UsbAdapterInfo &adapter, bool auto_usb3,
                          const std::vector<std::pair<int, std::string>> &claimed_bus_ports,
                          const std::atomic<bool> *cancel);
  void unbind();

  bool is_bound() const { return _bound.load(std::memory_order_relaxed); }
  bool is_opening() const { return _opening.load(std::memory_order_relaxed); }
  bool is_open() const { return _open_cached.load(std::memory_order_acquire); }
  std::string bound_key() const;
  std::string bound_model() const;
  std::string open_error() const;
  bool bound_superspeed() const;

  void tune(const ChannelRef &ref, double mhz, kp::Kind kind);
  void toggle_kind();
  void step_channel(int delta);
  void scan(int systems = kp::kBoth);
  void cycle_diversity();
  void toggle_comb();
  void toggle_smooth();
  void set_rate(int rate_msps);
  void toggle_dvr();
  void start_dvr();
  void stop_dvr();
  void set_output_dir(std::string dir) { _output_dir = std::move(dir); }
  const std::string &output_dir() const { return _output_dir; }
  void take_screenshot();
  void arm_auto_diag(double seconds = 10.0, double iq_seconds = 2.0);
  bool take_auto_diag_request();
  void start_diag_capture(double seconds = 10.0, double iq_seconds = 2.0);
  // Slot 0 owns the session DiagCapture for sim40m RawDual. Does not pause decode.
  void start_raw_dual_diag(double seconds, double iq_seconds, double lo_mhz, const std::string &ch1,
                           double mhz1, const std::string &kind1);
  void stop_diag_capture();
  bool diag_active() const { return _diag.is_active(); }
  bool diag_is_raw_dual() const {
    return _diag_raw_dual.load(std::memory_order_acquire) && _diag.is_active();
  }
  double diag_elapsed_s() const { return _diag.elapsed_s(); }
  double diag_duration_s() const { return _diag.duration_s(); }
  void feed_diag_slot_frame(int slot, const uint8_t *rgba, int width, int height);
  void feed_raw_dual_status(double lo_mhz, uint64_t bank_drops, const DiagDualBranchStatus &b0,
                            const DiagDualBranchStatus &b1);
  void service_diag_capture();
  bool copy_latest_frame(std::vector<uint8_t> &rgba, int &width, int &height) const;
  void set_raw_dual_diag_owner(ReceiverSlot *owner);

  // Poll status from kp::Radio (call at ~5-10 Hz from UI thread). Returns true when a poll ran.
  bool poll_status(bool sync_cfg_from_radio = true, bool allow_auto_diag = true);
  bool poll_osd();
  bool poll_usb_health(RadioStatus &out_health);
  const RadioStatus &last_usb_health() const { return _last_health; }
  const RadioStatus &status() const { return _status; }
  const HdzOsdSnapshot &osd() const { return _osd; }
  const std::vector<kp::Pilot> &pilots() const { return _pilots; }
  bool spectrum_snapshot(FpvSpectrumSnapshot &out) const;
  double last_display_ms() const { return _last_display_ms; }

  // Upload any dirty strip to GPU texture; returns true if texture was updated.
  bool pull_texture(SDL_Renderer *renderer);
  SDL_Texture *texture() const { return _tex; }
  int tex_w() const { return _tex_w; }
  int tex_h() const { return _tex_h; }
  bool has_fresh_frame(double max_age_s = 1.5) const;
  bool has_any_frame() const;
  uint64_t frame_seq() const;
  // Lock-free counters updated from the radio frame callback (on_frame). TDM uses these so a
  // slot switch does not wait for the 10 Hz poll_status path.
  void note_tdm_hop();
  uint64_t finished_frames() const { return _finished_frames.load(std::memory_order_relaxed); }
  uint64_t finished_since_hop() const;
  double hop_first_frame_ms() const { return _hop_first_frame_ms.load(std::memory_order_relaxed); }

  // Snapshot the latest frame (used for single-dongle TDM preview pane).
  void copy_frame_from(const ReceiverSlot &other);
  void update_status_from_tdm(const RadioStatus &src_status, bool is_active_tdm);
  void push_external_frame(const kp::Frame &f);
  void update_status_from_simultaneous(const RadioStatus &st);
  bool tdm_frozen() const { return _tdm_frozen; }
  void set_tdm_frozen(bool frozen) { _tdm_frozen = frozen; }
  void set_tdm_hold_display(bool hold) { _tdm_hold_display.store(hold, std::memory_order_relaxed); }
  void set_suppress_auto_diag(bool suppress) { _suppress_auto_diag.store(suppress, std::memory_order_relaxed); }

  bool dvr_recording() const { return _dvr.is_recording(); }
  double dvr_elapsed_s() const { return _dvr.elapsed_s(); }
  void configure_local_stream(bool enabled, const std::string &proto, const std::string &url,
                              int bitrate_kbps, int fps);
  void service_local_stream();
  bool local_stream_active() const { return _streamer.is_streaming(); }
  std::string local_stream_status() const;
  std::string last_toast() const;
  uint64_t last_toast_ms() const { return _toast_until_ms; }

  // Apply current config flags to kp::Radio.
  void apply_radio_settings();

  kp::Radio &radio() { return *_radio; }

 private:
  void apply_radio_settings_locked();
  void on_frame(const kp::Frame &f);
  void set_toast(const std::string &msg, uint64_t ms = 2200);
  void join_open_thread();

  int _index = 0;
  SlotConfig _cfg;
  std::string _output_dir;

  mutable std::mutex _radio_m;
  std::unique_ptr<kp::Radio> _radio;
  SharedSlotFrame _shared;
  std::vector<uint8_t> _hdz_build;
  int _hdz_build_w = 0;
  int _hdz_build_h = 0;
  int _hdz_build_next_y = 0;
  bool _hdz_build_valid = false;
  DvrRecorder _dvr;
  LocalStreamer _streamer;
  mutable std::mutex _stream_cfg_m;
  bool _stream_want = false;
  std::string _stream_proto = "udp";
  std::string _stream_url;
  int _stream_bitrate_kbps = 6000;
  int _stream_fps = 60;
  uint64_t _stream_last_try_ms = 0;
  DiagCapture _diag;
  std::atomic<bool> _diag_raw_dual{false};
  std::atomic<ReceiverSlot *> _raw_dual_diag_owner{nullptr};
  std::atomic<bool> _auto_diag_armed{false};
  std::atomic<bool> _diag_trigger_req{false};
  double _auto_diag_s = 10.0;
  double _auto_diag_iq_s = 2.0;

  SDL_Texture *_tex = nullptr;
  int _tex_w = 0;
  int _tex_h = 0;
  std::vector<uint8_t> _upload_buf;
  std::vector<uint8_t> _export_pixels;
  double _last_display_ms = 0.0;

  std::atomic<bool> _bound{false};
  std::atomic<bool> _opening{false};
  std::atomic<bool> _bound_ss{false};
  std::atomic<bool> _open_cached{false};
  std::shared_ptr<std::atomic<bool>> _open_cancel;
  mutable std::mutex _meta_m;
  std::string _bound_key;
  std::string _bound_model;
  std::string _open_error;
  std::string _toast;
  uint64_t _toast_until_ms = 0;
  std::thread _open_thread;

  RadioStatus _status;
  RadioStatus _last_health;
  HdzOsdSnapshot _osd;
  std::vector<kp::Pilot> _pilots;
  uint64_t _last_poll_ms = 0;
  uint64_t _last_osd_poll_ms = 0;
  uint64_t _last_health_poll_ms = 0;
  bool _tdm_frozen = false;
  std::atomic<bool> _tdm_hold_display{false};
  std::atomic<bool> _suppress_auto_diag{false};
  std::atomic<uint64_t> _finished_frames{0};
  std::atomic<uint64_t> _hop_finished_base{0};
  std::atomic<uint64_t> _hop_t0_ms{0};
  std::atomic<double> _hop_first_frame_ms{-1.0};
  std::atomic<bool> _hop_latency_logged{false};
};

}  // namespace fpv
