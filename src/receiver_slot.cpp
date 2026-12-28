// SPDX-License-Identifier: GPL-2.0-only
#include "receiver_slot.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>

#include "hdz_osd.h"
#include "log.h"
#include "picture_hooks.h"

namespace fpv {

ReceiverSlot::ReceiverSlot(int index, const SlotConfig &cfg, std::string output_dir)
    : _index(index), _cfg(cfg), _output_dir(std::move(output_dir)) {
  _radio = std::make_unique<kp::Radio>([this](const kp::Frame &f) { on_frame(f); });
}

ReceiverSlot::~ReceiverSlot() {
  unbind();
  if (_tex) {
    SDL_DestroyTexture(_tex);
    _tex = nullptr;
  }
  fpv_spectrum_clear(_radio.get());
  fpv_clear_radio_usb_target(_radio.get());
}

void ReceiverSlot::on_frame(const kp::Frame &f) {
  if (!f.data || f.width <= 0 || f.height <= 0 || f.width > 4096 || f.height > 4096) return;
  const size_t w = static_cast<size_t>(f.width);
  const size_t h = static_cast<size_t>(f.height);
  const size_t row_bytes = w * 4;
  const size_t total = row_bytes * h;
  const int y0 = std::clamp(f.y0, 0, f.height);
  const int y1 = std::clamp(f.y1, y0, f.height);
  const bool is_hdz = (f.std == nullptr);

  bool push_dvr = false;
  bool push_diag = false;
  bool push_stream = false;
  {
    std::lock_guard<std::mutex> lk(_shared.m);
    const bool hold_disp = _tdm_hold_display.load(std::memory_order_relaxed);
    // Direct strip-by-strip update matching PlayRX/kepyur: a skipped strip keeps the previous
    // frame's clean pixels in that band instead of discarding the whole frame, and lowers latency.
    const bool resized = (_shared.width != f.width || _shared.height != f.height || _shared.pixels.size() != total);
    if (resized) {
      _shared.pixels.resize(total);
      _shared.width = f.width;
      _shared.height = f.height;
      std::memcpy(_shared.pixels.data(), f.data, total);
      if (!hold_disp) {
        _shared.dirty_y0 = 0;
        _shared.dirty_y1 = f.height;
        _shared.full_refresh = true;
        _shared.dirty = true;
      } else {
        _shared.dirty = false;
        _shared.dirty_y0 = 0;
        _shared.dirty_y1 = 0;
        _shared.full_refresh = false;
      }
    } else if (y1 > y0) {
      const size_t offset = static_cast<size_t>(y0) * row_bytes;
      const size_t end_bytes = static_cast<size_t>(y1) * row_bytes;
      if (end_bytes <= _shared.pixels.size()) {
        std::memcpy(_shared.pixels.data() + offset,
                    f.data + offset,
                    end_bytes - offset);
        if (!hold_disp) {
          if (!_shared.dirty) {
            _shared.dirty_y0 = y0;
            _shared.dirty_y1 = y1;
          } else {
            _shared.dirty_y0 = std::min(_shared.dirty_y0, y0);
            _shared.dirty_y1 = std::max(_shared.dirty_y1, y1);
          }
          _shared.dirty = true;
        }
      }
    }
    _shared.is_hdz = is_hdz;
    _shared.seq++;
    _shared.last_rx = std::chrono::steady_clock::now();
    if (f.finished()) {
      _finished_frames.fetch_add(1, std::memory_order_relaxed);
      const uint64_t hop_t0 = _hop_t0_ms.load(std::memory_order_relaxed);
      if (hop_t0 > 0 && !_hop_latency_logged.exchange(true, std::memory_order_relaxed)) {
        const double ms = static_cast<double>(SDL_GetTicks() - hop_t0);
        _hop_first_frame_ms.store(ms, std::memory_order_relaxed);
        KP_LOGI("tdm: hop-to-first-frame %.1f ms (slot %d)", ms, _index + 1);
      }
      if (!hold_disp && _auto_diag_armed.load(std::memory_order_relaxed) && !_diag.is_active()) {
        _auto_diag_armed.store(false, std::memory_order_relaxed);
        _diag_trigger_req.store(true, std::memory_order_release);
      }
      push_dvr = !hold_disp && _dvr.is_recording();
      push_diag = !hold_disp && _diag.is_active();
      push_stream = !hold_disp && _streamer.is_streaming();
      if (push_dvr || push_diag || push_stream) {
        if (_export_pixels.size() != total) _export_pixels.resize(total);
        std::memcpy(_export_pixels.data(), _shared.pixels.data(), total);
      }
    }
  }
  if (push_dvr) {
    _dvr.push_frame(_export_pixels.data(), f.width, f.height);
  }
  if (push_stream) {
    _streamer.push_frame(_export_pixels.data(), f.width, f.height);
  }
  if (push_diag) {
    if (_diag_raw_dual.load(std::memory_order_acquire)) {
      _diag.on_frame_slot(0, _export_pixels.data(), f.width, f.height, true);
    } else {
      _diag.on_frame(_export_pixels.data(), f.width, f.height, true);
    }
  } else if (f.finished()) {
    ReceiverSlot *owner = _raw_dual_diag_owner.load(std::memory_order_acquire);
    if (owner && owner != this && owner->diag_is_raw_dual()) {
      std::vector<uint8_t> copy;
      int w = 0, h = 0;
      if (copy_latest_frame(copy, w, h)) {
        owner->feed_diag_slot_frame(_index, copy.data(), w, h);
      }
    }
  }
}

void ReceiverSlot::apply_radio_settings_locked() {
  if (!_radio) return;
  _radio->set_diversity(_cfg.diversity_enum());
  _radio->set_comb(_cfg.comb);
  _radio->set_strips(true);
  _radio->set_blind_spot_repair(true);
  _radio->set_watch_rate(_cfg.rate_msps == 20 ? 2 : 1);
  _radio->set_gain(_cfg.gain_auto ? kp::Radio::kGainAuto : _cfg.gain_db);
}

void ReceiverSlot::apply_radio_settings() {
  std::lock_guard<std::mutex> lk(_radio_m);
  apply_radio_settings_locked();
}

void ReceiverSlot::join_open_thread() {
  if (_open_cancel) _open_cancel->store(true, std::memory_order_release);
  if (_open_thread.joinable()) _open_thread.join();
}

void ReceiverSlot::bind_adapter_async(const UsbAdapterInfo &adapter, bool auto_usb3,
                                      const std::vector<std::pair<int, std::string>> &claimed_bus_ports,
                                      const std::atomic<bool> *cancel) {
  if (_opening.load(std::memory_order_relaxed)) return;
  join_open_thread();

  auto local_cancel = std::make_shared<std::atomic<bool>>(false);
  _open_cancel = local_cancel;
  _bound.store(true, std::memory_order_relaxed);
  _opening.store(true, std::memory_order_relaxed);
  _bound_ss.store(adapter.superspeed, std::memory_order_relaxed);
  {
    std::lock_guard<std::mutex> lk(_meta_m);
    _bound_key = adapter_key(adapter);
    _bound_model = adapter.model_name;
    _open_error.clear();
  }

  const SlotConfig cfg_snap = _cfg;
  _open_thread = std::thread([this, adapter, auto_usb3, claimed_bus_ports, cancel, local_cancel, cfg_snap]() {
    auto cancelled = [&]() {
      return local_cancel->load(std::memory_order_acquire) ||
             (cancel && cancel->load(std::memory_order_relaxed));
    };
    try {
      UsbAdapterInfo target = adapter;
      {
        // Serialize only USB open / firmware-upload handshakes across dongles.
        std::lock_guard<std::mutex> open_lk(fpv_usb_open_mutex());
        if (cancelled()) {
          _open_cached.store(false, std::memory_order_release);
          _opening.store(false, std::memory_order_relaxed);
          return;
        }
        if (auto_usb3 && !target.superspeed && target.continuous_video_capable) {
          ensure_adapter_usb3(target, &target, local_cancel.get(), claimed_bus_ports);
        }
        if (cancelled()) {
          _open_cached.store(false, std::memory_order_release);
          _opening.store(false, std::memory_order_relaxed);
          return;
        }

        {
          std::lock_guard<std::mutex> rlk(_radio_m);
          fpv_set_radio_usb_target(_radio.get(), target.rtl_pid, target.bus, target.port);
          _radio->set_diversity(cfg_snap.diversity_enum());
          _radio->set_comb(cfg_snap.comb);
          _radio->set_strips(true);
          _radio->set_blind_spot_repair(true);
          _radio->set_watch_rate(cfg_snap.rate_msps == 20 ? 2 : 1);
          _radio->set_gain(cfg_snap.gain_auto ? kp::Radio::kGainAuto : cfg_snap.gain_db);
        }
        {
          std::lock_guard<std::mutex> lk(_meta_m);
          _bound_key = adapter_key(target);
          _bound_model = target.model_name;
        }
        _bound_ss.store(target.superspeed, std::memory_order_relaxed);

        _radio->open(-1);
      }

      if (cancelled()) {
        std::lock_guard<std::mutex> rlk(_radio_m);
        if (_radio) _radio->close();
        _open_cached.store(false, std::memory_order_release);
        _opening.store(false, std::memory_order_relaxed);
        return;
      }

      {
        std::lock_guard<std::mutex> rlk(_radio_m);
        if (!_radio || !_radio->is_open()) {
          _open_cached.store(false, std::memory_order_release);
          _bound.store(false, std::memory_order_relaxed);
          _opening.store(false, std::memory_order_relaxed);
          return;
        }
        _open_cached.store(true, std::memory_order_release);
        _bound_ss.store(_radio->superspeed(), std::memory_order_relaxed);
        _radio->watch(cfg_snap.mhz * 1e6, cfg_snap.kind_enum());
      }
      set_toast("通道" + std::to_string(_index + 1) + " 已在线：" + cfg_snap.ch_name + " " +
                (cfg_snap.kind_enum() == kp::Kind::Hdz ? "HDZero" : "模拟"));
      KP_LOGI("slot %d: opened %s (%s) -> %.0f MHz %s", _index + 1, target.model_name.c_str(),
              adapter_key(target).c_str(), cfg_snap.mhz, cfg_snap.kind.c_str());
    } catch (const std::exception &e) {
      {
        std::lock_guard<std::mutex> rlk(_radio_m);
        if (_radio) _radio->close();
      }
      std::lock_guard<std::mutex> lk(_meta_m);
      _open_error = e.what();
      _open_cached.store(false, std::memory_order_release);
      _bound.store(false, std::memory_order_relaxed);
      KP_LOGE("slot %d: open failed: %s", _index + 1, e.what());
    }
    _opening.store(false, std::memory_order_relaxed);
  });
}

void ReceiverSlot::unbind() {
  _diag.stop();
  _diag_raw_dual.store(false, std::memory_order_release);
  _raw_dual_diag_owner.store(nullptr, std::memory_order_release);
  _dvr.stop();
  _streamer.stop();
  join_open_thread();
  {
    std::lock_guard<std::mutex> rlk(_radio_m);
    if (_radio) {
      _radio->close();
      fpv_spectrum_clear(_radio.get());
      fpv_clear_radio_usb_target(_radio.get());
    }
    _open_cached.store(false, std::memory_order_release);
  }
  _bound.store(false, std::memory_order_relaxed);
  _opening.store(false, std::memory_order_relaxed);
  _bound_ss.store(false, std::memory_order_relaxed);
  {
    std::lock_guard<std::mutex> slk(_shared.m);
    _hdz_build_next_y = 0;
    _hdz_build_valid = false;
  }
  std::lock_guard<std::mutex> lk(_meta_m);
  _bound_key.clear();
  _bound_model.clear();
  _status = RadioStatus{};
  _last_health = RadioStatus{};
  _osd = HdzOsdSnapshot{};
  _last_health_poll_ms = 0;
  _last_osd_poll_ms = 0;
}

std::string ReceiverSlot::bound_key() const {
  std::lock_guard<std::mutex> lk(_meta_m);
  return _bound_key;
}

std::string ReceiverSlot::bound_model() const {
  std::lock_guard<std::mutex> lk(_meta_m);
  return _bound_model;
}

std::string ReceiverSlot::open_error() const {
  std::lock_guard<std::mutex> lk(_meta_m);
  return _open_error;
}

bool ReceiverSlot::bound_superspeed() const { return _bound_ss.load(std::memory_order_relaxed); }

void ReceiverSlot::tune(const ChannelRef &ref, double mhz, kp::Kind kind) {
  _cfg.ch_name = ref.name();
  _cfg.mhz = mhz;
  _cfg.kind = SlotConfig::kind_str(kind);
  {
    std::lock_guard<std::mutex> slk(_shared.m);
    _hdz_build_next_y = 0;
    _hdz_build_valid = false;
  }
  {
    std::lock_guard<std::mutex> rlk(_radio_m);
    if (_radio && _radio->is_open()) {
      apply_radio_settings_locked();
      _radio->watch(mhz * 1e6, kind);
    }
  }
  char mhz_buf[16];
  std::snprintf(mhz_buf, sizeof(mhz_buf), "%.0f", mhz);
  set_toast("通道" + std::to_string(_index + 1) + " 已切到 " + _cfg.ch_name + " " + mhz_buf + "M（" +
            (kind == kp::Kind::Hdz ? "HDZero" : "模拟") + "）");
}

void ReceiverSlot::toggle_kind() {
  const kp::Kind next = (_cfg.kind_enum() == kp::Kind::Hdz) ? kp::Kind::Analog : kp::Kind::Hdz;
  tune(nearest_channel_ref(_cfg.mhz), _cfg.mhz, next);
}

void ReceiverSlot::step_channel(int delta) {
  ChannelRef cur = nearest_channel_ref(_cfg.mhz);
  const int total = static_cast<int>(kBands.size()) * 8;
  int flat = cur.band * 8 + cur.ch;
  flat = (flat + delta) % total;
  if (flat < 0) flat += total;
  ChannelRef next{flat / 8, flat % 8};
  tune(next, next.mhz(), _cfg.kind_enum());
}

void ReceiverSlot::scan(int systems) {
  std::unique_lock<std::mutex> rlk(_radio_m);
  if (!_radio || !_radio->is_open()) {
    rlk.unlock();
    set_toast("通道" + std::to_string(_index + 1) + " 没有可用 USB 网卡");
    return;
  }
  if (_status.mode == "scan") {
    _radio->stop_scan();
    rlk.unlock();
    set_toast("通道" + std::to_string(_index + 1) + " 扫描已停止");
  } else {
    _radio->scan(systems, _cfg.mhz * 1e6, _cfg.kind_enum());
    rlk.unlock();
    set_toast("通道" + std::to_string(_index + 1) + " 正在扫描...");
  }
}

void ReceiverSlot::cycle_diversity() {
  kp::Diversity next = kp::Diversity::Combine;
  switch (_cfg.diversity_enum()) {
    case kp::Diversity::Combine: next = kp::Diversity::Best; break;
    case kp::Diversity::Best: next = kp::Diversity::One; break;
    case kp::Diversity::One: next = kp::Diversity::Combine; break;
  }
  _cfg.diversity = SlotConfig::diversity_str(next);
  {
    std::lock_guard<std::mutex> rlk(_radio_m);
    if (_radio && _radio->is_open()) {
      _radio->set_diversity(next);
      _radio->watch(_cfg.mhz * 1e6, _cfg.kind_enum());
    }
  }
  const char *ant = "合并";
  switch (next) {
    case kp::Diversity::Combine: ant = "合并"; break;
    case kp::Diversity::Best: ant = "择优"; break;
    case kp::Diversity::One: ant = "单天线"; break;
  }
  set_toast("通道" + std::to_string(_index + 1) + " 天线：" + ant);
}

void ReceiverSlot::toggle_comb() {
  _cfg.comb = !_cfg.comb;
  {
    std::lock_guard<std::mutex> rlk(_radio_m);
    if (_radio && _radio->is_open()) {
      _radio->set_comb(_cfg.comb);
      if (_cfg.kind_enum() == kp::Kind::Analog) _radio->watch(_cfg.mhz * 1e6, kp::Kind::Analog);
    }
  }
  set_toast("通道" + std::to_string(_index + 1) + " 梳状滤波：" + (_cfg.comb ? "开" : "关"));
}

void ReceiverSlot::toggle_smooth() {
  _cfg.smooth_lines = !_cfg.smooth_lines;
  fpv_set_smooth_lines(_cfg.smooth_lines);
  set_toast(std::string("扫描线平滑：") + (_cfg.smooth_lines ? "开" : "关"));
}

void ReceiverSlot::set_rate(int rate_msps) {
  _cfg.rate_msps = (rate_msps == 20) ? 20 : 40;
  {
    std::lock_guard<std::mutex> rlk(_radio_m);
    if (_radio && _radio->is_open()) {
      _radio->set_watch_rate(_cfg.rate_msps == 20 ? 2 : 1);
      if (_cfg.kind_enum() == kp::Kind::Analog) _radio->watch(_cfg.mhz * 1e6, kp::Kind::Analog);
    }
  }
  set_toast("通道" + std::to_string(_index + 1) + " 采样率：" + std::to_string(_cfg.rate_msps) + " MS/s");
}

void ReceiverSlot::stop_dvr() {
  if (!_dvr.is_recording()) return;
  _dvr.stop();
  set_toast("通道" + std::to_string(_index + 1) + " 录像已保存");
}

void ReceiverSlot::start_dvr() {
  if (_dvr.is_recording()) return;
  toggle_dvr();
}

void ReceiverSlot::toggle_dvr() {
  if (_dvr.is_recording()) {
    stop_dvr();
    return;
  }
  int w = 0, h = 0;
  {
    std::lock_guard<std::mutex> lk(_shared.m);
    w = _shared.width;
    h = _shared.height;
  }
  if (w <= 0 || h <= 0) {
    set_toast("通道" + std::to_string(_index + 1) + " 暂无画面可录");
    return;
  }
  std::error_code ec;
  std::filesystem::create_directories(_output_dir, ec);
  const std::string stem = make_capture_stem("CH" + std::to_string(_index + 1) + "_" + _cfg.ch_name, _cfg.mhz);
  const std::string path = (std::filesystem::path(_output_dir) / (stem + ".mp4")).string();
  std::string err;
  const int fps = _cfg.kind_enum() == kp::Kind::Hdz ? 60 : 30;
  if (!_dvr.start(path, w, h, fps, _cfg.kind_enum() == kp::Kind::Hdz ? "16:9" : "4:3", &err)) {
    set_toast("录像失败: " + err, 3500);
    return;
  }
  set_toast("通道" + std::to_string(_index + 1) + " 开始录像");
}

void ReceiverSlot::take_screenshot() {
  std::vector<uint8_t> copy;
  int w = 0, h = 0;
  {
    std::lock_guard<std::mutex> lk(_shared.m);
    if (_shared.pixels.empty() || _shared.width <= 0 || _shared.height <= 0) {
      set_toast("通道" + std::to_string(_index + 1) + " 暂无画面");
      return;
    }
    copy = _shared.pixels;
    w = _shared.width;
    h = _shared.height;
  }
  std::error_code ec;
  std::filesystem::create_directories(_output_dir, ec);
  const std::string stem = make_capture_stem("CH" + std::to_string(_index + 1) + "_" + _cfg.ch_name, _cfg.mhz);
  const std::string path = (std::filesystem::path(_output_dir) / (stem + ".png")).string();
  std::string err;
  if (save_png_rgba(path, copy.data(), w, h, &err)) {
    set_toast("已保存：" + stem + ".png", 2800);
  } else {
    set_toast("截图失败：" + err, 3000);
  }
}

void ReceiverSlot::arm_auto_diag(double seconds, double iq_seconds) {
  _auto_diag_s = std::clamp(seconds, 1.0, 120.0);
  _auto_diag_iq_s = std::max(0.0, iq_seconds);
  _auto_diag_armed.store(true, std::memory_order_relaxed);
}

bool ReceiverSlot::take_auto_diag_request() {
  return _diag_trigger_req.exchange(false, std::memory_order_acq_rel);
}

void ReceiverSlot::start_diag_capture(double seconds, double iq_seconds) {
  if (_diag.is_active()) return;
  DiagCaptureConfig dc;
  dc.base_dir = _output_dir;
  dc.duration_s = std::clamp(seconds, 1.0, 120.0);
  dc.iq_seconds = std::max(0.0, iq_seconds);
  dc.ch_name = _cfg.ch_name;
  dc.mhz = _cfg.mhz;
  dc.kind = _cfg.kind;
  dc.mode = "watch";
  std::string err;
  if (_diag.start(dc, _radio.get(), &err)) {
    _diag_raw_dual.store(false, std::memory_order_release);
    KP_LOGI("diag: started %.0fs capture -> %s", dc.duration_s, _diag.dir().c_str());
    set_toast("诊断抓包已开始 " + std::to_string(static_cast<int>(dc.duration_s)) + "s", 3000);
  } else {
    KP_LOGE("diag: start failed: %s", err.c_str());
    set_toast("诊断抓包失败：" + err, 3500);
  }
}

void ReceiverSlot::start_raw_dual_diag(double seconds, double iq_seconds, double lo_mhz,
                                       const std::string &ch1, double mhz1, const std::string &kind1) {
  if (_diag.is_active()) return;
  DiagCaptureConfig dc;
  dc.base_dir = _output_dir;
  dc.duration_s = std::clamp(seconds, 1.0, 120.0);
  dc.iq_seconds = std::max(0.0, iq_seconds);
  dc.ch_name = _cfg.ch_name;
  dc.mhz = _cfg.mhz;
  dc.kind = _cfg.kind;
  dc.mode = "raw_dual";
  dc.lo_mhz = lo_mhz;
  dc.ch_name1 = ch1;
  dc.mhz1 = mhz1;
  dc.kind1 = kind1;
  std::string err;
  kp::Radio *radio = nullptr;
  {
    std::lock_guard<std::mutex> rlk(_radio_m);
    radio = _radio.get();
  }
  if (_diag.start(dc, radio, &err)) {
    _diag_raw_dual.store(true, std::memory_order_release);
    KP_LOGI("diag: started %.0fs raw_dual capture lo=%.3f -> %s", dc.duration_s, dc.lo_mhz,
            _diag.dir().c_str());
    set_toast("双路诊断抓包已开始 " + std::to_string(static_cast<int>(dc.duration_s)) + "s", 3000);
  } else {
    _diag_raw_dual.store(false, std::memory_order_release);
    KP_LOGE("diag: raw_dual start failed: %s", err.c_str());
    set_toast("双路诊断抓包失败：" + err, 3500);
  }
}

void ReceiverSlot::stop_diag_capture() {
  if (!_diag.is_active()) return;
  const std::string base = std::filesystem::path(_diag.dir()).filename().string();
  _diag.stop();
  _diag_raw_dual.store(false, std::memory_order_release);
  KP_LOGI("diag: saved %s", _diag.summary_line().c_str());
  set_toast("诊断已保存：" + base, 4500);
}

void ReceiverSlot::feed_diag_slot_frame(int slot, const uint8_t *rgba, int width, int height) {
  if (!_diag.is_active()) return;
  _diag.on_frame_slot(slot, rgba, width, height, true);
}

void ReceiverSlot::feed_raw_dual_status(double lo_mhz, uint64_t bank_drops, const DiagDualBranchStatus &b0,
                                        const DiagDualBranchStatus &b1) {
  if (!_diag.is_active() || !_diag_raw_dual.load(std::memory_order_acquire)) return;
  _diag.on_dual_status(lo_mhz, bank_drops, b0, b1);
}

void ReceiverSlot::service_diag_capture() {
  if (!_diag.is_active()) return;
  if (!_diag.tick()) {
    _diag_raw_dual.store(false, std::memory_order_release);
    const std::string base = std::filesystem::path(_diag.dir()).filename().string();
    KP_LOGI("diag: auto-complete %s", _diag.summary_line().c_str());
    set_toast("诊断已保存：" + base, 5000);
  }
}

bool ReceiverSlot::copy_latest_frame(std::vector<uint8_t> &rgba, int &width, int &height) const {
  std::lock_guard<std::mutex> lk(_shared.m);
  if (_shared.pixels.empty() || _shared.width <= 0 || _shared.height <= 0) return false;
  rgba = _shared.pixels;
  width = _shared.width;
  height = _shared.height;
  return true;
}

void ReceiverSlot::set_raw_dual_diag_owner(ReceiverSlot *owner) {
  _raw_dual_diag_owner.store(owner, std::memory_order_release);
}

void ReceiverSlot::configure_local_stream(bool enabled, const std::string &proto, const std::string &url,
                                          int bitrate_kbps, int fps) {
  bool need_stop = false;
  {
    std::lock_guard<std::mutex> lk(_stream_cfg_m);
    const bool changed = (proto != _stream_proto || url != _stream_url ||
                          bitrate_kbps != _stream_bitrate_kbps || fps != _stream_fps);
    if (!enabled || changed) need_stop = true;
    _stream_want = enabled;
    _stream_proto = proto;
    _stream_url = url;
    _stream_bitrate_kbps = bitrate_kbps;
    _stream_fps = fps;
    if (changed || !enabled) _stream_last_try_ms = 0;
  }
  if (need_stop) _streamer.stop();
}

void ReceiverSlot::service_local_stream() {
  bool want = false;
  std::string proto, url;
  int bitrate = 6000, fps = 60;
  uint64_t last_try = 0;
  {
    std::lock_guard<std::mutex> lk(_stream_cfg_m);
    want = _stream_want;
    proto = _stream_proto;
    url = _stream_url;
    bitrate = _stream_bitrate_kbps;
    fps = _stream_fps;
    last_try = _stream_last_try_ms;
  }
  if (!want) {
    if (_streamer.is_streaming()) _streamer.stop();
    return;
  }
  int w = 0, h = 0;
  bool ready = false;
  {
    std::lock_guard<std::mutex> slk(_shared.m);
    if (_shared.seq > 0 && _shared.width > 0 && _shared.height > 0 && !_shared.pixels.empty()) {
      w = _shared.width;
      h = _shared.height;
      ready = true;
    }
  }
  if (!ready) return;
  if (_streamer.is_streaming()) {
    if (_streamer.stream_w() == w && _streamer.stream_h() == h) return;
    _streamer.stop();
  }
  const uint64_t now = SDL_GetTicks();
  if (last_try > 0 && now - last_try < 2000) return;  // avoid spamming ffmpeg relaunch on failure
  {
    std::lock_guard<std::mutex> lk(_stream_cfg_m);
    _stream_last_try_ms = now;
  }
  std::string err;
  if (_streamer.start(proto, url, w, h, fps, bitrate, &err)) {
    KP_LOGI("stream: CH%d started %dx%d@%d %dkbps -> %s", _index + 1, w, h, fps, bitrate, url.c_str());
    set_toast("本地推流已启动", 2500);
  } else {
    KP_LOGE("stream: CH%d start failed: %s", _index + 1, err.c_str());
  }
}

std::string ReceiverSlot::local_stream_status() const {
  bool want = false;
  std::string url;
  {
    std::lock_guard<std::mutex> lk(_stream_cfg_m);
    want = _stream_want;
    url = _stream_url;
  }
  if (_streamer.is_streaming()) {
    char buf[160];
    std::snprintf(buf, sizeof(buf), "推流中 %dx%d  ·  已发 %llu 帧  丢 %llu  ·  %s",
                  _streamer.stream_w(), _streamer.stream_h(),
                  static_cast<unsigned long long>(_streamer.frames_sent()),
                  static_cast<unsigned long long>(_streamer.frames_dropped()),
                  url.c_str());
    return buf;
  }
  if (want) {
    const std::string err = _streamer.last_error();
    if (!err.empty()) return "推流异常：" + err;
    return "等待 CH" + std::to_string(_index + 1) + " 锁定画面后自动推流...";
  }
  return "推流未开启";
}

bool ReceiverSlot::spectrum_snapshot(FpvSpectrumSnapshot &out) const {
  std::lock_guard<std::mutex> rlk(_radio_m);
  if (!_radio) return false;
  return fpv_spectrum_get(_radio.get(), out);
}

bool ReceiverSlot::poll_status(bool sync_cfg_from_radio, bool allow_auto_diag) {
  if (!is_open()) return false;
  if (allow_auto_diag && _diag_trigger_req.exchange(false, std::memory_order_acq_rel)) {
    if (!_tdm_hold_display.load(std::memory_order_relaxed) &&
        !_suppress_auto_diag.load(std::memory_order_relaxed)) {
      start_diag_capture(_auto_diag_s, _auto_diag_iq_s);
    } else {
      _auto_diag_armed.store(true, std::memory_order_relaxed);
    }
  }
  const uint64_t now = SDL_GetTicks();
  if (now - _last_poll_ms < 100) return false;
  _last_poll_ms = now;
  std::string raw_json;
  std::vector<kp::Pilot> pilots_copy;
  {
    std::lock_guard<std::mutex> rlk(_radio_m);
    if (!_radio || !_radio->is_open()) {
      _open_cached.store(false, std::memory_order_release);
      return false;
    }
    raw_json = _radio->status_json();
    pilots_copy = _radio->pilots();
  }
  _status = parse_radio_status(raw_json);
  _open_cached.store(_status.open, std::memory_order_release);
  _pilots = std::move(pilots_copy);
  if (_diag.is_active()) {
    if (!_diag_raw_dual.load(std::memory_order_acquire)) {
      _diag.on_status_json(raw_json);
    }
    service_diag_capture();
  }
  // During single-dongle TDM, slot 0's radio is tuned to whichever pane is live.
  // Keep slot 0's own channel so the dual-path headers stay truthful.
  if (sync_cfg_from_radio && !_tdm_hold_display.load(std::memory_order_relaxed) && _status.mode == "watch" &&
      _status.watch_hz > 0) {
    _cfg.mhz = _status.watch_hz / 1e6;
    if (!_status.watch_name.empty()) _cfg.ch_name = _status.watch_name;
    else _cfg.ch_name = nearest_channel_ref(_cfg.mhz).name();
    _cfg.kind = _status.watch_kind;
  }
  return true;
}

bool ReceiverSlot::poll_osd() {
  if (!is_open()) {
    _osd = HdzOsdSnapshot{};
    return false;
  }
  if (_cfg.kind_enum() != kp::Kind::Hdz) {
    _osd = HdzOsdSnapshot{};
    return false;
  }
  const uint64_t now = SDL_GetTicks();
  if (now - _last_osd_poll_ms < 50) return false;
  _last_osd_poll_ms = now;
  hdz::Osd raw{};
  uint32_t gen = 0;
  {
    std::lock_guard<std::mutex> rlk(_radio_m);
    if (!_radio || !_radio->is_open()) {
      _osd = HdzOsdSnapshot{};
      return false;
    }
    gen = _radio->osd(raw);
  }
  _osd = snapshot_from_hdz(raw, gen);
  return true;
}

bool ReceiverSlot::poll_usb_health(RadioStatus &out_health) {
  if (!is_open()) return false;
  const uint64_t now = SDL_GetTicks();
  if (now - _last_health_poll_ms < 100) {
    out_health = _last_health;
    return false;
  }
  _last_health_poll_ms = now;
  std::string raw_json;
  {
    std::lock_guard<std::mutex> rlk(_radio_m);
    if (!_radio || !_radio->is_open()) {
      _open_cached.store(false, std::memory_order_release);
      return false;
    }
    raw_json = _radio->status_json();
  }
  RadioStatus parsed = parse_radio_status(raw_json);
  _open_cached.store(parsed.open, std::memory_order_release);
  _last_health = parsed;
  out_health = parsed;
  return true;
}

bool ReceiverSlot::pull_texture(SDL_Renderer *renderer) {
  int fw = 0, fh = 0, dy0 = 0, dy1 = 0;
  bool full_ref = false;
  std::chrono::steady_clock::time_point rx_tp{};
  {
    std::lock_guard<std::mutex> lk(_shared.m);
    if (!_shared.dirty) return false;
    if (_shared.width <= 0 || _shared.height <= 0 ||
        _shared.pixels.size() < static_cast<size_t>(_shared.width) * static_cast<size_t>(_shared.height) * 4) {
      _shared.dirty = false;
      _shared.full_refresh = false;
      return false;
    }
    fw = _shared.width;
    fh = _shared.height;
    const bool tex_resized = (!_tex || _tex_w != fw || _tex_h != fh);
    full_ref = _shared.full_refresh || tex_resized;
    dy0 = full_ref ? 0 : _shared.dirty_y0;
    dy1 = full_ref ? fh : _shared.dirty_y1;
    dy0 = std::clamp(dy0, 0, fh);
    dy1 = std::clamp(dy1, dy0, fh);
    if (dy1 <= dy0) {
      _shared.dirty = false;
      _shared.full_refresh = false;
      return false;
    }
    const size_t row_bytes = static_cast<size_t>(fw) * 4;
    const size_t copy_bytes = static_cast<size_t>(dy1 - dy0) * row_bytes;
    _upload_buf.resize(copy_bytes);
    std::memcpy(_upload_buf.data(), _shared.pixels.data() + static_cast<size_t>(dy0) * row_bytes, copy_bytes);
    _shared.dirty = false;
    _shared.full_refresh = false;
    rx_tp = _shared.last_rx;
  }

  if (!_tex || _tex_w != fw || _tex_h != fh) {
    if (_tex) SDL_DestroyTexture(_tex);
    _tex = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STREAMING, fw, fh);
    if (_tex) SDL_SetTextureScaleMode(_tex, SDL_SCALEMODE_LINEAR);
    _tex_w = fw;
    _tex_h = fh;
    full_ref = true;
  }
  if (!_tex) return false;

  const int pitch = fw * 4;
  if (full_ref && dy0 == 0 && dy1 == fh) {
    SDL_UpdateTexture(_tex, nullptr, _upload_buf.data(), pitch);
  } else if (dy1 > dy0) {
    const SDL_Rect rc{0, dy0, fw, dy1 - dy0};
    SDL_UpdateTexture(_tex, &rc, _upload_buf.data(), pitch);
  }
  const double disp_ms =
      std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - rx_tp).count();
  _last_display_ms = disp_ms;
  {
    std::unique_lock<std::mutex> rlk(_radio_m, std::try_to_lock);
    if (rlk.owns_lock() && _radio && _radio->is_open()) _radio->note_display(disp_ms);
  }
  return true;
}

bool ReceiverSlot::has_fresh_frame(double max_age_s) const {
  if (!_tex) return false;
  std::lock_guard<std::mutex> lk(_shared.m);
  if (_shared.seq == 0) return false;
  const double age = std::chrono::duration<double>(std::chrono::steady_clock::now() - _shared.last_rx).count();
  return age < max_age_s;
}

bool ReceiverSlot::has_any_frame() const {
  std::lock_guard<std::mutex> lk(_shared.m);
  return _shared.seq > 0 && !_shared.pixels.empty();
}

uint64_t ReceiverSlot::frame_seq() const {
  std::lock_guard<std::mutex> lk(_shared.m);
  return _shared.seq;
}

void ReceiverSlot::note_tdm_hop() {
  _hop_finished_base.store(_finished_frames.load(std::memory_order_relaxed), std::memory_order_relaxed);
  _hop_t0_ms.store(SDL_GetTicks(), std::memory_order_relaxed);
  _hop_first_frame_ms.store(-1.0, std::memory_order_relaxed);
  _hop_latency_logged.store(false, std::memory_order_relaxed);
}

uint64_t ReceiverSlot::finished_since_hop() const {
  const uint64_t now = _finished_frames.load(std::memory_order_relaxed);
  const uint64_t base = _hop_finished_base.load(std::memory_order_relaxed);
  return now >= base ? now - base : 0;
}

void ReceiverSlot::copy_frame_from(const ReceiverSlot &other) {
  if (&other == this) return;
  std::scoped_lock lk(other._shared.m, _shared.m);
  if (other._shared.width <= 0 || other._shared.height <= 0) return;
  const size_t need = static_cast<size_t>(other._shared.width) * static_cast<size_t>(other._shared.height) * 4;
  if (other._shared.pixels.size() < need) return;
  _shared.pixels = other._shared.pixels;
  _shared.width = other._shared.width;
  _shared.height = other._shared.height;
  _shared.dirty_y0 = 0;
  _shared.dirty_y1 = _shared.height;
  _shared.dirty = true;
  _shared.full_refresh = true;
  _shared.is_hdz = other._shared.is_hdz;
  _shared.seq++;
  _shared.last_rx = other._shared.last_rx;
}

void ReceiverSlot::update_status_from_tdm(const RadioStatus &src_status, bool is_active_tdm) {
  _status = src_status;
  _tdm_frozen = !is_active_tdm;
}

void ReceiverSlot::push_external_frame(const kp::Frame &f) { on_frame(f); }

void ReceiverSlot::update_status_from_simultaneous(const RadioStatus &st) {
  _status = st;
  _tdm_frozen = false;
}

std::string ReceiverSlot::last_toast() const {
  std::lock_guard<std::mutex> lk(_meta_m);
  return _toast;
}

void ReceiverSlot::set_toast(const std::string &msg, uint64_t ms) {
  std::lock_guard<std::mutex> lk(_meta_m);
  _toast = msg;
  _toast_until_ms = SDL_GetTicks() + ms;
}

}  // namespace fpv
