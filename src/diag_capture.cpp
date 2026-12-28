// SPDX-License-Identifier: GPL-2.0-only
#include "diag_capture.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <string>
#include <vector>

#include "picture_hooks.h"
#include "radio.h"

namespace fpv {
namespace {

std::string make_diag_folder_name() {
  const std::time_t now = std::time(nullptr);
  std::tm tm{};
#ifdef _WIN32
  localtime_s(&tm, &now);
#else
  localtime_r(&now, &tm);
#endif
  char ts[48];
  std::strftime(ts, sizeof(ts), "diag_%Y%m%d_%H%M%S", &tm);
  return ts;
}

std::string json_escape(const std::string &s) {
  std::string out;
  out.reserve(s.size() + 8);
  for (unsigned char c : s) {
    switch (c) {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\b': out += "\\b"; break;
      case '\f': out += "\\f"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      default:
        if (c < 0x20) {
          char buf[8];
          std::snprintf(buf, sizeof(buf), "\\u%04x", c);
          out += buf;
        } else {
          out.push_back(static_cast<char>(c));
        }
        break;
    }
  }
  return out;
}

bool json_has_mode_raw_dual(const std::string &json) {
  return json.find("\"mode\":\"raw_dual\"") != std::string::npos ||
         json.find("\"mode\": \"raw_dual\"") != std::string::npos;
}

inline int luma(const uint8_t *p) {
  return (p[0] * 77 + p[1] * 150 + p[2] * 29) >> 8;
}

struct VisualMetrics {
  double block_edge = 0.0;
  double chroma_sat = 0.0;
  double frame_diff = 0.0;
};

VisualMetrics compute_visual_metrics(const uint8_t *rgba, int w, int h,
                                     std::vector<uint8_t> &prev_small, int &small_w, int &small_h) {
  VisualMetrics vm;
  if (!rgba || w < 16 || h < 16) return vm;

  double edge_sum = 0.0, inner_sum = 0.0;
  uint64_t edge_n = 0, inner_n = 0;

  // Vertical 8-pixel boundaries vs interior horizontal diffs (sampled every 2nd row for speed).
  for (int y = 0; y < h; y += 2) {
    const uint8_t *row = rgba + static_cast<size_t>(y) * static_cast<size_t>(w) * 4;
    for (int x = 1; x < w; x++) {
      const int d = std::abs(luma(row + static_cast<size_t>(x) * 4) - luma(row + static_cast<size_t>(x - 1) * 4));
      if ((x & 7) == 0) {
        edge_sum += d;
        edge_n++;
      } else if ((x & 3) == 0) {
        inner_sum += d;
        inner_n++;
      }
    }
  }
  // Horizontal 8-pixel boundaries vs interior vertical diffs (sampled every 4th col).
  for (int y = 1; y < h; y++) {
    const uint8_t *row = rgba + static_cast<size_t>(y) * static_cast<size_t>(w) * 4;
    const uint8_t *prow = rgba + static_cast<size_t>(y - 1) * static_cast<size_t>(w) * 4;
    const bool is_edge = ((y & 7) == 0);
    if (!is_edge && (y & 3) != 0) continue;
    for (int x = 0; x < w; x += 4) {
      const int d = std::abs(luma(row + static_cast<size_t>(x) * 4) - luma(prow + static_cast<size_t>(x) * 4));
      if (is_edge) {
        edge_sum += d;
        edge_n++;
      } else {
        inner_sum += d;
        inner_n++;
      }
    }
  }
  const double edge_mean = edge_n ? edge_sum / static_cast<double>(edge_n) : 0.0;
  const double inner_mean = inner_n ? inner_sum / static_cast<double>(inner_n) : 0.0;
  vm.block_edge = edge_mean / (inner_mean + 1.0);

  // Chroma saturation fraction + 4x4 downsampled frame diff.
  const int sw = w / 4;
  const int sh = h / 4;
  std::vector<uint8_t> cur(static_cast<size_t>(sw) * static_cast<size_t>(sh) * 3);
  uint64_t sat_hits = 0, sat_n = 0;
  for (int sy = 0; sy < sh; sy++) {
    const uint8_t *row = rgba + static_cast<size_t>(sy * 4) * static_cast<size_t>(w) * 4;
    uint8_t *dst = cur.data() + static_cast<size_t>(sy) * static_cast<size_t>(sw) * 3;
    for (int sx = 0; sx < sw; sx++) {
      const uint8_t *p = row + static_cast<size_t>(sx * 4) * 4;
      const uint8_t r = p[0], g = p[1], b = p[2];
      dst[0] = r;
      dst[1] = g;
      dst[2] = b;
      dst += 3;
      const int mx = std::max({r, g, b});
      const int mn = std::min({r, g, b});
      if (mx - mn > 120) sat_hits++;
      sat_n++;
    }
  }
  vm.chroma_sat = sat_n ? static_cast<double>(sat_hits) / static_cast<double>(sat_n) : 0.0;

  if (small_w == sw && small_h == sh && prev_small.size() == cur.size()) {
    uint64_t diff_sum = 0;
    for (size_t i = 0; i < cur.size(); i++) {
      diff_sum += static_cast<uint64_t>(std::abs(static_cast<int>(cur[i]) - static_cast<int>(prev_small[i])));
    }
    vm.frame_diff = cur.empty() ? 0.0 : static_cast<double>(diff_sum) / static_cast<double>(cur.size());
  }
  prev_small = std::move(cur);
  small_w = sw;
  small_h = sh;
  return vm;
}

}  // namespace

DiagCapture::~DiagCapture() { stop(); }

bool DiagCapture::start(const DiagCaptureConfig &cfg, kp::Radio *radio, std::string *err) {
  stop();
  _cfg = cfg;
  if (_cfg.base_dir.empty()) _cfg.base_dir = "captures";
  _cfg.duration_s = std::clamp(_cfg.duration_s, 1.0, 120.0);
  if (_cfg.mode != "raw_dual") _cfg.mode = "watch";
  if (_cfg.lo_mhz <= 0.0) _cfg.lo_mhz = _cfg.mhz;

  namespace fs = std::filesystem;
  std::error_code ec;
  fs::path base(_cfg.base_dir);
  fs::path dir = base / make_diag_folder_name();
  // Ensure uniqueness if started twice within the same second.
  for (int suffix = 1; fs::exists(dir, ec) && suffix < 100; suffix++) {
    dir = base / (make_diag_folder_name() + "_" + std::to_string(suffix));
  }
  fs::path frames_dir = dir / "frames";
  fs::create_directories(frames_dir, ec);
  if (ec) {
    if (err) *err = "failed to create capture dir: " + ec.message();
    return false;
  }
  if (_cfg.mode == "raw_dual") {
    fs::create_directories(frames_dir / "slot0", ec);
    fs::create_directories(frames_dir / "slot1", ec);
    if (ec) {
      if (err) *err = "failed to create dual-path frame dirs: " + ec.message();
      return false;
    }
  }

  FILE *sfp = std::fopen((dir / "status.jsonl").string().c_str(), "w");
  FILE *vfp = std::fopen((dir / "visual_frames.csv").string().c_str(), "w");
  if (!sfp || !vfp) {
    if (sfp) std::fclose(sfp);
    if (vfp) std::fclose(vfp);
    if (err) *err = "failed to open diagnostic log files";
    return false;
  }
  if (!fpv_diag_try_start(this, (dir / "frontend_events.csv").string())) {
    std::fclose(sfp);
    std::fclose(vfp);
    if (err) *err = "另一路正在诊断抓包";
    return false;
  }

  if (_cfg.mode == "raw_dual") {
    std::fprintf(vfp, "t_ms,slot,frame_idx,w,h,block_edge,chroma_sat,frame_diff,png_tag\n");
  } else {
    std::fprintf(vfp, "t_ms,frame_idx,w,h,block_edge,chroma_sat,frame_diff,png_tag\n");
  }
  std::fflush(vfp);

  {
    std::lock_guard<std::mutex> lk(_m);
    _dir = dir.string();
    _frames_dir = frames_dir.string();
    _summary_line.clear();
    _status_fp = sfp;
    _visual_fp = vfp;
    _t0 = std::chrono::steady_clock::now();
    _last_status_tp = {};
    _last_periodic_png_tp = {};
    _last_anomaly_png_tp = {};
    reset_slot_visual_locked();
    _frame_idx = 0;
    _last_w = _last_h = 0;
    _periodic_pngs = _anomaly_pngs = 0;
    _status_rows = 0;
    _iq_started = false;
    _dvr_attempted = false;
    _dvr_started = false;
    _last_dual_b0 = DiagDualBranchStatus{};
    _last_dual_b1 = DiagDualBranchStatus{};
    _last_bank_drops = 0;
    _last_lo_mhz = _cfg.lo_mhz;
    _have_dual_status = false;
  }
  _png_dropped.store(0, std::memory_order_relaxed);
  _frames_dropped.store(0, std::memory_order_relaxed);

  if (radio && _cfg.iq_seconds > 0.0) {
    try {
      radio->record(_cfg.iq_seconds, (dir / "raw_iq").string());
      std::lock_guard<std::mutex> lk(_m);
      _iq_started = true;
    } catch (...) {
      // Keep capture running even if IQ recording fails.
    }
  }

  {
    std::lock_guard<std::mutex> plk(_pm);
    _png_queue.clear();
    _png_quit = false;
  }
  {
    std::lock_guard<std::mutex> flk(_fm);
    _frame_queue.clear();
    _frame_pool.clear();
    _frame_quit = false;
  }
  _png_thread = std::thread([this] { png_worker_loop(); });
  _frame_thread = std::thread([this] { frame_worker_loop(); });
  _session_gen.fetch_add(1, std::memory_order_release);
  _active.store(true, std::memory_order_release);
  return true;
}

void DiagCapture::reset_slot_visual_locked() {
  for (int i = 0; i < kMaxSlots; ++i) {
    _slot_vis[i] = SlotVisualState{};
  }
}

void DiagCapture::frame_worker_loop() {
  for (;;) {
    FrameJob job;
    {
      std::unique_lock<std::mutex> flk(_fm);
      _fcv.wait(flk, [&] { return !_frame_queue.empty() || _frame_quit; });
      if (_frame_quit) return;
      job = std::move(_frame_queue.front());
      _frame_queue.pop_front();
    }

    const int slot = (job.slot >= 0 && job.slot < kMaxSlots) ? job.slot : 0;
    SlotVisualState &vis = _slot_vis[slot];
    const VisualMetrics vm =
        compute_visual_metrics(job.rgba.data(), job.width, job.height, vis.prev_small, vis.small_w, vis.small_h);

    bool enqueue_png = false;
    std::string png_path;
    std::string png_tag;
    bool start_dvr = false;
    bool push_dvr = false;
    std::string dvr_path;
    const std::string slot_kind = (slot == 1 && !_cfg.kind1.empty()) ? _cfg.kind1 : _cfg.kind;
    const int dvr_fps = (slot_kind == "analog") ? 30 : 60;
    const std::string dvr_aspect = (slot_kind == "analog") ? "4:3" : "16:9";
    bool has_visual_fp = false;
    const bool raw_dual = (_cfg.mode == "raw_dual");

    {
      std::lock_guard<std::mutex> lk(_m);
      if (_visual_fp) {
        has_visual_fp = true;
        const double t_ms = std::chrono::duration<double, std::milli>(job.ts - _t0).count();
        const uint64_t idx = vis.frame_idx++;
        vis.last_w = job.width;
        vis.last_h = job.height;
        vis.last_block_edge = vm.block_edge;
        _frame_idx++;
        if (slot == 0) {
          _last_w = job.width;
          _last_h = job.height;
        }

        vis.sum_edge += vm.block_edge;
        vis.max_edge = std::max(vis.max_edge, vm.block_edge);
        vis.sum_diff += vm.frame_diff;
        vis.max_diff = std::max(vis.max_diff, vm.frame_diff);
        vis.sum_sat += vm.chroma_sat;
        vis.max_sat = std::max(vis.max_sat, vm.chroma_sat);

        bool is_anomaly = false;
        if (idx < 10) {
          const double a = 1.0 / static_cast<double>(idx + 1);
          vis.base_edge += (vm.block_edge - vis.base_edge) * a;
          vis.base_diff += (vm.frame_diff - vis.base_diff) * a;
          vis.base_sat += (vm.chroma_sat - vis.base_sat) * a;
        } else {
          is_anomaly =
              (vm.block_edge > std::max(1.45, vis.base_edge * 1.55)) ||
              (vm.frame_diff > std::max(25.0, vis.base_diff * 2.2)) ||
              (vm.chroma_sat > vis.base_sat + 0.15);
          if (!is_anomaly) {
            vis.base_edge += (vm.block_edge - vis.base_edge) * 0.02;
            vis.base_diff += (vm.frame_diff - vis.base_diff) * 0.02;
            vis.base_sat += (vm.chroma_sat - vis.base_sat) * 0.02;
          }
        }

        const bool periodic_due =
            idx == 0 ||
            std::chrono::duration<double>(job.ts - vis.last_periodic_png_tp).count() >= _cfg.periodic_png_s;
        const bool anomaly_due =
            is_anomaly && vis.anomaly_pngs < _cfg.max_anomaly_pngs &&
            std::chrono::duration<double>(job.ts - vis.last_anomaly_png_tp).count() >= 0.10;

        if (anomaly_due || periodic_due) {
          char name[96];
          if (anomaly_due) {
            png_tag = "anomaly";
            std::snprintf(name, sizeof(name), "f%04llu_%05.0fms_ANOM_e%.2f_d%.1f.png",
                          static_cast<unsigned long long>(idx), t_ms, vm.block_edge, vm.frame_diff);
            vis.anomaly_pngs++;
            vis.last_anomaly_png_tp = job.ts;
          } else {
            png_tag = "periodic";
            std::snprintf(name, sizeof(name), "f%04llu_%05.0fms.png",
                          static_cast<unsigned long long>(idx), t_ms);
            vis.periodic_pngs++;
          }
          vis.last_periodic_png_tp = job.ts;
          _periodic_pngs = _slot_vis[0].periodic_pngs + _slot_vis[1].periodic_pngs;
          _anomaly_pngs = _slot_vis[0].anomaly_pngs + _slot_vis[1].anomaly_pngs;
          std::filesystem::path png_dir(_frames_dir);
          if (raw_dual) png_dir /= (slot == 0 ? "slot0" : "slot1");
          png_path = (png_dir / name).string();
          enqueue_png = true;
        }

        if (raw_dual) {
          std::fprintf(_visual_fp, "%.2f,%d,%llu,%d,%d,%.4f,%.4f,%.3f,%s\n",
                       t_ms, slot, static_cast<unsigned long long>(idx), job.width, job.height,
                       vm.block_edge, vm.chroma_sat, vm.frame_diff, png_tag.c_str());
        } else {
          std::fprintf(_visual_fp, "%.2f,%llu,%d,%d,%.4f,%.4f,%.3f,%s\n",
                       t_ms, static_cast<unsigned long long>(idx), job.width, job.height,
                       vm.block_edge, vm.chroma_sat, vm.frame_diff, png_tag.c_str());
        }
        if ((_frame_idx % 30) == 0) std::fflush(_visual_fp);

        if (!raw_dual && slot == 0) {
          if (!_dvr_attempted) {
            _dvr_attempted = true;
            if (!find_ffmpeg().empty()) {
              start_dvr = true;
              dvr_path = (std::filesystem::path(_dir) / "video.mp4").string();
            }
          } else if (_dvr_started && _dvr.is_recording()) {
            push_dvr = true;
          }
        }
      }
    }

    if (!has_visual_fp) {
      std::lock_guard<std::mutex> flk(_fm);
      if (_frame_pool.size() < kMaxFramePool) _frame_pool.push_back(std::move(job.rgba));
      break;
    }

    if (enqueue_png) {
      std::vector<uint8_t> copy(job.rgba);
      bool notify_png = false;
      {
        std::lock_guard<std::mutex> plk(_pm);
        if (_png_queue.size() < 16) {
          _png_queue.push_back(PngJob{std::move(png_path), std::move(copy), job.width, job.height});
          notify_png = true;
        } else {
          _png_dropped.fetch_add(1, std::memory_order_relaxed);
        }
      }
      if (notify_png) _pcv.notify_one();
    }

    if (start_dvr) {
      std::string derr;
      if (_dvr.start(dvr_path, job.width, job.height, dvr_fps, dvr_aspect, &derr)) {
        {
          std::lock_guard<std::mutex> lk(_m);
          _dvr_started = true;
        }
        _dvr.push_frame(job.rgba.data(), job.width, job.height);
      }
    } else if (push_dvr) {
      _dvr.push_frame(job.rgba.data(), job.width, job.height);
    }

    {
      std::lock_guard<std::mutex> flk(_fm);
      if (_frame_pool.size() < kMaxFramePool) {
        _frame_pool.push_back(std::move(job.rgba));
      }
    }
  }
}

void DiagCapture::png_worker_loop() {
  for (;;) {
    PngJob job;
    {
      std::unique_lock<std::mutex> lk(_pm);
      _pcv.wait(lk, [&] { return !_png_queue.empty() || _png_quit; });
      if (_png_queue.empty()) return;
      job = std::move(_png_queue.front());
      _png_queue.pop_front();
    }
    save_png_rgba(job.path, job.rgba.data(), job.width, job.height, nullptr);
  }
}

void DiagCapture::enqueue_frame(int slot, const uint8_t *rgba, int width, int height, bool finished) {
  if (!_active.load(std::memory_order_acquire) || !finished || !rgba ||
      width <= 0 || height <= 0 || width > 4096 || height > 4096) {
    return;
  }
  if (slot < 0 || slot >= kMaxSlots) return;
  if (_cfg.mode != "raw_dual") slot = 0;

  const auto now = std::chrono::steady_clock::now();
  const uint64_t gen = _session_gen.load(std::memory_order_acquire);
  const size_t nbytes = static_cast<size_t>(width) * static_cast<size_t>(height) * 4;
  std::vector<uint8_t> buf;

  {
    std::unique_lock<std::mutex> flk(_fm, std::try_to_lock);
    if (!flk.owns_lock() || _frame_quit || _frame_queue.size() >= kMaxFrameQueue) {
      _frames_dropped.fetch_add(1, std::memory_order_relaxed);
      return;
    }
    if (!_frame_pool.empty()) {
      buf = std::move(_frame_pool.back());
      _frame_pool.pop_back();
    }
  }

  buf.resize(nbytes);
  std::memcpy(buf.data(), rgba, nbytes);

  bool notify = false;
  {
    std::lock_guard<std::mutex> flk(_fm);
    if (_session_gen.load(std::memory_order_acquire) == gen &&
        _active.load(std::memory_order_acquire) && !_frame_quit && _frame_queue.size() < kMaxFrameQueue) {
      _frame_queue.push_back(FrameJob{std::move(buf), width, height, slot, now});
      notify = true;
    } else {
      if (_frame_pool.size() < kMaxFramePool) {
        _frame_pool.push_back(std::move(buf));
      }
      _frames_dropped.fetch_add(1, std::memory_order_relaxed);
    }
  }
  if (notify) _fcv.notify_one();
}

void DiagCapture::on_frame(const uint8_t *rgba, int width, int height, bool finished) {
  enqueue_frame(0, rgba, width, height, finished);
}

void DiagCapture::on_frame_slot(int slot, const uint8_t *rgba, int width, int height, bool finished) {
  enqueue_frame(slot, rgba, width, height, finished);
}

void DiagCapture::on_status_json(const std::string &json) {
  if (!_active.load(std::memory_order_relaxed) || json.empty()) return;
  const auto now = std::chrono::steady_clock::now();
  std::lock_guard<std::mutex> lk(_m);
  if (!_status_fp) return;
  if (_status_rows > 0 && std::chrono::duration<double>(now - _last_status_tp).count() < 0.095) return;
  _last_status_tp = now;
  const double t_ms = std::chrono::duration<double, std::milli>(now - _t0).count();
  if (_cfg.mode == "raw_dual") {
    if (json_has_mode_raw_dual(json) && !json.empty() && json.front() == '{') {
      std::fprintf(_status_fp, "{\"t_ms\":%.2f,\"mode\":\"raw_dual\",\"lo_mhz\":%.3f,\"status\":%s}\n",
                   t_ms, _cfg.lo_mhz, json.c_str());
    } else {
      std::fprintf(_status_fp,
                   "{\"t_ms\":%.2f,\"mode\":\"raw_dual\",\"lo_mhz\":%.3f,\"bank_drops\":%llu,\"status\":%s}\n",
                   t_ms, _cfg.lo_mhz, static_cast<unsigned long long>(_last_bank_drops), json.c_str());
    }
  } else {
    std::fprintf(_status_fp, "{\"t_ms\":%.2f,\"status\":%s}\n", t_ms, json.c_str());
  }
  std::fflush(_status_fp);
  _status_rows++;
}

void DiagCapture::on_dual_status(double lo_mhz, uint64_t bank_drops, const DiagDualBranchStatus &b0,
                                 const DiagDualBranchStatus &b1) {
  if (!_active.load(std::memory_order_relaxed)) return;
  const auto now = std::chrono::steady_clock::now();
  std::lock_guard<std::mutex> lk(_m);
  if (!_status_fp) return;
  if (_status_rows > 0 && std::chrono::duration<double>(now - _last_status_tp).count() < 0.095) return;
  _last_status_tp = now;
  const double t_ms = std::chrono::duration<double, std::milli>(now - _t0).count();
  const double lo = (lo_mhz > 0.0) ? lo_mhz : _cfg.lo_mhz;
  DiagDualBranchStatus s0 = b0;
  DiagDualBranchStatus s1 = b1;
  if (s0.ch_name.empty()) s0.ch_name = _cfg.ch_name;
  if (s1.ch_name.empty()) s1.ch_name = _cfg.ch_name1;
  if (s0.mhz <= 0.0) s0.mhz = _cfg.mhz;
  if (s1.mhz <= 0.0) s1.mhz = _cfg.mhz1;
  if (s0.kind.empty()) s0.kind = _cfg.kind;
  if (s1.kind.empty()) s1.kind = _cfg.kind1.empty() ? _cfg.kind : _cfg.kind1;
  s0.block_edge = _slot_vis[0].last_block_edge;
  s1.block_edge = _slot_vis[1].last_block_edge;
  _last_dual_b0 = s0;
  _last_dual_b1 = s1;
  _last_bank_drops = bank_drops;
  _last_lo_mhz = lo;
  _have_dual_status = true;

  const std::string n0 = json_escape(s0.ch_name);
  const std::string n1 = json_escape(s1.ch_name);
  const std::string k0 = json_escape(s0.kind);
  const std::string k1 = json_escape(s1.kind);
  std::fprintf(
      _status_fp,
      "{\"t_ms\":%.2f,\"mode\":\"raw_dual\",\"lo_mhz\":%.3f,\"bank_drops\":%llu,"
      "\"slot0\":{\"ch\":\"%s\",\"mhz\":%.3f,\"kind\":\"%s\",\"locked\":%s,\"fps\":%.2f,\"evm_db\":%.2f,"
      "\"frames\":%llu,\"dropped\":%llu,\"block_edge\":%.4f},"
      "\"slot1\":{\"ch\":\"%s\",\"mhz\":%.3f,\"kind\":\"%s\",\"locked\":%s,\"fps\":%.2f,\"evm_db\":%.2f,"
      "\"frames\":%llu,\"dropped\":%llu,\"block_edge\":%.4f}}\n",
      t_ms, lo, static_cast<unsigned long long>(bank_drops), n0.c_str(), s0.mhz, k0.c_str(),
      s0.locked ? "true" : "false", s0.fps, s0.evm_db, static_cast<unsigned long long>(s0.frames),
      static_cast<unsigned long long>(s0.dropped), s0.block_edge, n1.c_str(), s1.mhz, k1.c_str(),
      s1.locked ? "true" : "false", s1.fps, s1.evm_db, static_cast<unsigned long long>(s1.frames),
      static_cast<unsigned long long>(s1.dropped), s1.block_edge);
  std::fflush(_status_fp);
  _status_rows++;
}

double DiagCapture::last_block_edge(int slot) const {
  if (slot < 0 || slot >= kMaxSlots) return 0.0;
  std::lock_guard<std::mutex> lk(_m);
  return _slot_vis[slot].last_block_edge;
}

bool DiagCapture::tick() {
  if (!_active.load(std::memory_order_relaxed)) return false;
  if (elapsed_s() >= _cfg.duration_s) {
    stop();
    return false;
  }
  return true;
}

void DiagCapture::write_summary_locked() {
  if (_dir.empty()) return;
  const SlotVisualState &v0 = _slot_vis[0];
  const SlotVisualState &v1 = _slot_vis[1];
  const double n0 = v0.frame_idx ? static_cast<double>(v0.frame_idx) : 1.0;
  const double n1 = v1.frame_idx ? static_cast<double>(v1.frame_idx) : 1.0;
  const double n = _frame_idx ? static_cast<double>(_frame_idx) : 1.0;
  const double sum_edge = v0.sum_edge + v1.sum_edge;
  const double max_edge = std::max(v0.max_edge, v1.max_edge);
  const double sum_diff = v0.sum_diff + v1.sum_diff;
  const double max_diff = std::max(v0.max_diff, v1.max_diff);
  const double sum_sat = v0.sum_sat + v1.sum_sat;
  const double max_sat = std::max(v0.max_sat, v1.max_sat);
  const int periodic_pngs = v0.periodic_pngs + v1.periodic_pngs;
  const int anomaly_pngs = v0.anomaly_pngs + v1.anomaly_pngs;
  const double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - _t0).count();
  const uint64_t frames_dropped = _frames_dropped.load(std::memory_order_relaxed);
  const int png_dropped = _png_dropped.load(std::memory_order_relaxed);
  const bool raw_dual = (_cfg.mode == "raw_dual");
  const double lo = (_last_lo_mhz > 0.0) ? _last_lo_mhz : _cfg.lo_mhz;
  char line[768];
  if (raw_dual) {
    std::snprintf(line, sizeof(line),
                  "dir=%s mode=raw_dual lo_mhz=%.3f frames=%llu drop_frames=%llu status_rows=%llu "
                  "pngs=%d(periodic)+%d(anomaly) drop_png=%d bank_drops=%llu "
                  "slot0_frames=%llu slot0_locked=%s slot0_evm=%.2f slot0_block_edge=%.4f "
                  "slot1_frames=%llu slot1_locked=%s slot1_evm=%.2f slot1_block_edge=%.4f "
                  "iq=%s elapsed=%.2fs",
                  _dir.c_str(), lo, static_cast<unsigned long long>(_frame_idx),
                  static_cast<unsigned long long>(frames_dropped),
                  static_cast<unsigned long long>(_status_rows), periodic_pngs, anomaly_pngs, png_dropped,
                  static_cast<unsigned long long>(_last_bank_drops),
                  static_cast<unsigned long long>(_have_dual_status ? _last_dual_b0.frames : v0.frame_idx),
                  _last_dual_b0.locked ? "yes" : "no", _last_dual_b0.evm_db, v0.last_block_edge,
                  static_cast<unsigned long long>(_have_dual_status ? _last_dual_b1.frames : v1.frame_idx),
                  _last_dual_b1.locked ? "yes" : "no", _last_dual_b1.evm_db, v1.last_block_edge,
                  _iq_started ? "yes" : "no", elapsed);
  } else {
    std::snprintf(line, sizeof(line),
                  "dir=%s frames=%llu (%dx%d) drop_frames=%llu status_rows=%llu pngs=%d(periodic)+%d(anomaly) drop_png=%d "
                  "edge_avg=%.3f edge_max=%.3f diff_avg=%.2f diff_max=%.2f sat_avg=%.3f sat_max=%.3f "
                  "iq=%s mp4=%s elapsed=%.2fs",
                  _dir.c_str(), static_cast<unsigned long long>(_frame_idx), _last_w, _last_h,
                  static_cast<unsigned long long>(frames_dropped),
                  static_cast<unsigned long long>(_status_rows), periodic_pngs, anomaly_pngs, png_dropped,
                  sum_edge / n, max_edge, sum_diff / n, max_diff, sum_sat / n, max_sat,
                  _iq_started ? "yes" : "no", _dvr_started ? "yes" : "no", elapsed);
  }
  _summary_line = line;
  _periodic_pngs = periodic_pngs;
  _anomaly_pngs = anomaly_pngs;

  FILE *fp = std::fopen((std::filesystem::path(_dir) / "summary.txt").string().c_str(), "w");
  if (!fp) return;
  std::fprintf(fp, "FPV-QuadRX Diagnostic Capture Summary\n");
  std::fprintf(fp, "mode=%s\n", raw_dual ? "raw_dual" : "watch");
  if (raw_dual) {
    std::fprintf(fp, "lo_mhz=%.3f\n", lo);
    std::fprintf(fp, "channel0=%s mhz0=%.1f kind0=%s\n", _cfg.ch_name.c_str(), _cfg.mhz, _cfg.kind.c_str());
    std::fprintf(fp, "channel1=%s mhz1=%.1f kind1=%s\n", _cfg.ch_name1.c_str(), _cfg.mhz1,
                 _cfg.kind1.empty() ? _cfg.kind.c_str() : _cfg.kind1.c_str());
    std::fprintf(fp, "bank_drops=%llu\n", static_cast<unsigned long long>(_last_bank_drops));
    std::fprintf(fp, "slot0 frames=%llu locked=%s evm_db=%.2f block_edge=%.4f visual_frames=%llu\n",
                 static_cast<unsigned long long>(_have_dual_status ? _last_dual_b0.frames : v0.frame_idx),
                 _last_dual_b0.locked ? "yes" : "no", _last_dual_b0.evm_db, v0.last_block_edge,
                 static_cast<unsigned long long>(v0.frame_idx));
    std::fprintf(fp, "slot1 frames=%llu locked=%s evm_db=%.2f block_edge=%.4f visual_frames=%llu\n",
                 static_cast<unsigned long long>(_have_dual_status ? _last_dual_b1.frames : v1.frame_idx),
                 _last_dual_b1.locked ? "yes" : "no", _last_dual_b1.evm_db, v1.last_block_edge,
                 static_cast<unsigned long long>(v1.frame_idx));
    std::fprintf(fp, "slot0 block_edge_avg=%.4f block_edge_max=%.4f\n", v0.sum_edge / n0, v0.max_edge);
    std::fprintf(fp, "slot1 block_edge_avg=%.4f block_edge_max=%.4f\n", v1.sum_edge / n1, v1.max_edge);
  } else {
    std::fprintf(fp, "channel=%s mhz=%.1f kind=%s\n", _cfg.ch_name.c_str(), _cfg.mhz, _cfg.kind.c_str());
  }
  std::fprintf(fp, "duration_target_s=%.2f elapsed_s=%.2f\n", _cfg.duration_s, elapsed);
  std::fprintf(fp, "frames=%llu size=%dx%d frames_dropped=%llu\n",
               static_cast<unsigned long long>(_frame_idx), _last_w, _last_h,
               static_cast<unsigned long long>(frames_dropped));
  std::fprintf(fp, "status_rows=%llu\n", static_cast<unsigned long long>(_status_rows));
  std::fprintf(fp, "png_periodic=%d png_anomaly=%d png_dropped=%d\n", periodic_pngs, anomaly_pngs, png_dropped);
  std::fprintf(fp, "block_edge_avg=%.4f block_edge_max=%.4f\n", sum_edge / n, max_edge);
  std::fprintf(fp, "frame_diff_avg=%.3f frame_diff_max=%.3f\n", sum_diff / n, max_diff);
  std::fprintf(fp, "chroma_sat_avg=%.4f chroma_sat_max=%.4f\n", sum_sat / n, max_sat);
  std::fprintf(fp, "raw_iq_requested_s=%.2f started=%s\n", _cfg.iq_seconds, _iq_started ? "yes" : "no");
  if (raw_dual) {
    std::fprintf(fp, "video_mp4_recorded=no (raw_dual capture keeps simultaneous decode; DVR stays off)\n");
  } else {
    std::fprintf(fp, "video_mp4_recorded=%s\n", _dvr_started ? "yes" : "no (ffmpeg not found)");
  }
  std::fprintf(fp, "files:\n");
  std::fprintf(fp, "  - frontend_events.csv\n");
  std::fprintf(fp, "  - status.jsonl\n");
  std::fprintf(fp, "  - visual_frames.csv\n");
  if (raw_dual) {
    std::fprintf(fp, "  - frames/slot0/*.png\n");
    std::fprintf(fp, "  - frames/slot1/*.png\n");
  } else {
    std::fprintf(fp, "  - frames/*.png\n");
  }
  if (_iq_started) std::fprintf(fp, "  - raw_iq.cs16 / raw_iq-b.cs16 / raw_iq.json\n");
  if (_dvr_started) std::fprintf(fp, "  - video.mp4\n");
  std::fclose(fp);
}

void DiagCapture::stop() {
  const bool was_active = _active.exchange(false, std::memory_order_acq_rel);
  if (!was_active) {
    if (_frame_thread.joinable()) _frame_thread.join();
    if (_png_thread.joinable()) _png_thread.join();
    return;
  }

  {
    std::lock_guard<std::mutex> flk(_fm);
    _frame_quit = true;
  }
  _fcv.notify_all();
  if (_frame_thread.joinable()) _frame_thread.join();

  _dvr.stop();

  {
    std::lock_guard<std::mutex> plk(_pm);
    _png_quit = true;
  }
  _pcv.notify_all();
  if (_png_thread.joinable()) _png_thread.join();

  fpv_diag_stop(this);

  std::lock_guard<std::mutex> lk(_m);
  if (_status_fp) {
    std::fflush(_status_fp);
    std::fclose(_status_fp);
    _status_fp = nullptr;
  }
  if (_visual_fp) {
    std::fflush(_visual_fp);
    std::fclose(_visual_fp);
    _visual_fp = nullptr;
  }
  write_summary_locked();
}

double DiagCapture::elapsed_s() const {
  if (!_active.load(std::memory_order_relaxed)) return 0.0;
  std::lock_guard<std::mutex> lk(_m);
  return std::chrono::duration<double>(std::chrono::steady_clock::now() - _t0).count();
}

std::string DiagCapture::dir() const {
  std::lock_guard<std::mutex> lk(_m);
  return _dir;
}

std::string DiagCapture::summary_line() const {
  std::lock_guard<std::mutex> lk(_m);
  return _summary_line;
}

}  // namespace fpv
