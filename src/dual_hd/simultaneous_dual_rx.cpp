#include "dual_hd/simultaneous_dual_rx.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <complex>
#include <cstring>
#include <memory>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include "blocks.h"
#include "dual_hd/dual_ddc.h"
#include "frontend.h"
#include "log.h"
#include "mode.h"
#include "radio.h"
#include "resample.h"
#include "stream_cu.h"

namespace fpv {

SimultaneousDualRx::~SimultaneousDualRx() {
  stop();
  std::lock_guard<std::mutex> plk(*_pool_m);
  for (auto *p : *_pool) delete p;
  _pool->clear();
}

std::shared_ptr<std::vector<int16_t>> SimultaneousDualRx::acquire_iq_buffer(size_t elem_count) {
  std::vector<int16_t> *raw = nullptr;
  {
    std::lock_guard<std::mutex> plk(*_pool_m);
    if (!_pool->empty()) {
      raw = _pool->back();
      _pool->pop_back();
    }
  }
  if (!raw) raw = new std::vector<int16_t>();
  if (raw->size() != elem_count) raw->resize(elem_count);
  auto pool_m = _pool_m;
  auto pool = _pool;
  return std::shared_ptr<std::vector<int16_t>>(
      raw, [pool_m, pool](std::vector<int16_t> *p) {
        if (!p) return;
        std::lock_guard<std::mutex> plk(*pool_m);
        if (pool->size() < kMaxPool) {
          pool->push_back(p);
        } else {
          delete p;
        }
      });
}

void SimultaneousDualRx::start(const SimultaneousBranchConfig &cfg0,
                               const SimultaneousBranchConfig &cfg1) {
  std::lock_guard<std::mutex> lifecycle_lk(_lifecycle_m);
  stop_unlocked();
  start_unlocked(cfg0, cfg1);
}

void SimultaneousDualRx::start_unlocked(const SimultaneousBranchConfig &cfg0,
                                        const SimultaneousBranchConfig &cfg1) {
  const uint64_t next_gen = _session_gen.fetch_add(1, std::memory_order_acq_rel) + 1;
  const std::array<SimultaneousBranchConfig, 2> cfgs = {cfg0, cfg1};
  for (int i = 0; i < 2; ++i) {
    auto &b = _branch[i];
    b.cfg = cfgs[i];
    {
      std::lock_guard<std::mutex> qlk(b.qm);
      b.pending_cfg = cfgs[i];
      b.cfg_gen = 0;
      b.queue.clear();
      b.session_gen = next_gen;
      b.quit = false;
    }
    b.queue_dropped.store(0, std::memory_order_relaxed);
    {
      std::lock_guard<std::mutex> slk(b.st_m);
      b.st_cfg_gen = 0;
      b.st = SimultaneousBranchStatus{};
    }
    {
      std::lock_guard<std::mutex> flk(b.frame_m);
      b.last_rgba.clear();
      b.last_w = 0;
      b.last_h = 0;
      b.last_frame_seq = 0;
    }
  }

  _running.store(true, std::memory_order_release);
  for (int i = 0; i < 2; ++i) {
    _branch[i].worker = std::thread([this, i] { branch_loop(i); });
  }
}

void SimultaneousDualRx::reconfigure(const SimultaneousBranchConfig &cfg0,
                                     const SimultaneousBranchConfig &cfg1) {
  std::lock_guard<std::mutex> lifecycle_lk(_lifecycle_m);
  if (!_running.load(std::memory_order_acquire)) {
    start_unlocked(cfg0, cfg1);
    return;
  }

  const std::array<SimultaneousBranchConfig, 2> cfgs = {cfg0, cfg1};
  for (int i = 0; i < 2; ++i) {
    auto &b = _branch[i];
    uint64_t new_cfg_gen = 0;
    {
      std::lock_guard<std::mutex> qlk(b.qm);
      b.pending_cfg = cfgs[i];
      new_cfg_gen = ++b.cfg_gen;
      b.queue.clear();
    }
    b.qcv.notify_one();
    b.queue_dropped.store(0, std::memory_order_relaxed);
    {
      std::lock_guard<std::mutex> slk(b.st_m);
      b.st_cfg_gen = new_cfg_gen;
      b.st = SimultaneousBranchStatus{};
    }
    {
      std::unique_lock<std::mutex> flk(b.frame_m, std::try_to_lock);
      if (flk.owns_lock()) {
        b.last_rgba.clear();
        b.last_w = 0;
        b.last_h = 0;
      }
    }
  }
}

void SimultaneousDualRx::stop() {
  std::lock_guard<std::mutex> lifecycle_lk(_lifecycle_m);
  stop_unlocked();
}

void SimultaneousDualRx::stop_unlocked() {
  _running.store(false, std::memory_order_release);
  _session_gen.fetch_add(1, std::memory_order_acq_rel);
  for (int i = 0; i < 2; ++i) {
    auto &b = _branch[i];
    {
      std::lock_guard<std::mutex> qlk(b.qm);
      b.quit = true;
      b.queue.clear();
    }
    b.qcv.notify_all();
  }
  for (int i = 0; i < 2; ++i) {
    if (_branch[i].worker.joinable()) {
      _branch[i].worker.join();
    }
  }
}

bool SimultaneousDualRx::is_running() const {
  return _running.load(std::memory_order_acquire);
}

void SimultaneousDualRx::push_raw_bank(const uint8_t *data, size_t n_bytes, uint32_t gen, double fs,
                                       double centre_hz, double shift_hz) {
  if (!_running.load(std::memory_order_acquire) || !data || n_bytes < 8 || (n_bytes % 8) != 0 ||
      fs <= 0.0) {
    return;
  }

  const uint64_t sess_gen = _session_gen.load(std::memory_order_acquire);
  const size_t ns = n_bytes / 8;
  auto iq = acquire_iq_buffer(ns * 2);
  int16_t *dst = iq->data();
  for (size_t i = 0; i < ns; ++i) {
    uint64_t w = 0;
    std::memcpy(&w, data + 8 * i, 8);
    dst[2 * i] = static_cast<int16_t>(wsdr::la_i(w) * 16);
    dst[2 * i + 1] = static_cast<int16_t>(wsdr::la_q(w) * 16);
  }

  RawBankItem item{std::move(iq), gen, fs, centre_hz, shift_hz};
  for (int i = 0; i < 2; ++i) {
    auto &b = _branch[i];
    {
      std::lock_guard<std::mutex> qlk(b.qm);
      if (b.quit || b.session_gen != sess_gen) continue;
      if (b.queue.size() >= kMaxQueue) {
        b.queue.pop_front();
        b.queue_dropped.fetch_add(1, std::memory_order_relaxed);
      }
      b.queue.push_back(item);
    }
    b.qcv.notify_one();
  }
}

SimultaneousBranchStatus SimultaneousDualRx::status(int branch) const {
  if (branch < 0 || branch >= 2) {
    return SimultaneousBranchStatus{};
  }
  const auto &b = _branch[branch];
  SimultaneousBranchStatus out;
  {
    std::lock_guard<std::mutex> slk(b.st_m);
    out = b.st;
  }
  out.queue_dropped = b.queue_dropped.load(std::memory_order_relaxed);
  return out;
}

void SimultaneousDualRx::tap_last_frame(int idx, const uint8_t *rgba, int width, int height) {
  if (idx < 0 || idx >= 2 || !rgba || width <= 0 || height <= 0 || width > 4096 || height > 4096) {
    return;
  }
  auto &b = _branch[idx];
  std::unique_lock<std::mutex> flk(b.frame_m, std::try_to_lock);
  if (!flk.owns_lock()) return;
  const size_t nbytes = static_cast<size_t>(width) * static_cast<size_t>(height) * 4;
  b.last_rgba.resize(nbytes);
  std::memcpy(b.last_rgba.data(), rgba, nbytes);
  b.last_w = width;
  b.last_h = height;
  b.last_frame_seq++;
}

bool SimultaneousDualRx::copy_last_frame(int branch, std::vector<uint8_t> &rgba, int &width,
                                         int &height) const {
  if (branch < 0 || branch >= 2) return false;
  const auto &b = _branch[branch];
  std::unique_lock<std::mutex> flk(b.frame_m, std::try_to_lock);
  if (!flk.owns_lock()) return false;
  if (b.last_w <= 0 || b.last_h <= 0 || b.last_rgba.empty()) return false;
  rgba = b.last_rgba;
  width = b.last_w;
  height = b.last_h;
  return true;
}

void SimultaneousDualRx::branch_loop(int idx) {
#ifdef _WIN32
  SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
#endif

  auto &b = _branch[idx];
  SimultaneousBranchConfig cfg;
  uint64_t local_cfg_gen = 0;
  {
    std::lock_guard<std::mutex> qlk(b.qm);
    cfg = b.pending_cfg;
    local_cfg_gen = b.cfg_gen;
  }

  quad::dual_hd::DdcKeep40 ddc;
  std::vector<int16_t> ddc_out;
  std::vector<std::complex<float>> y;
  std::vector<kp::cf> cf_buf;
  std::vector<uint8_t> rgbx;
  const hdz::Mode *last_mode = nullptr;

  uint64_t banks_processed = 0;
  double raw_rms = 0.0;
  uint64_t frame_count = 0;
  uint64_t last_frame_count = 0;
  double fps = 0.0;
  auto last_stat_t = std::chrono::steady_clock::now();
  auto unlock_since_t = last_stat_t;

  std::unique_ptr<hdz::Resampler> rs;
  std::unique_ptr<hdz::FrontEnd> fe;
  std::unique_ptr<kp::FrontEnd> analog_fe;

  const hdz::FrontEnd::FrameFn on_cells =
      [&](const uint8_t *cells, size_t n_cells, const hdz::Mode &m, int r0, int r1) {
        if (!cells || r0 < 0 || r1 <= r0 || r1 > m.rows || m.w <= 0 || m.h <= 0 ||
            m.w > hdz::MAX_W || m.h > hdz::MAX_H) {
          return;
        }
        if (&m != last_mode) {
          std::fill(rgbx.begin(), rgbx.end(), 0);
          last_mode = &m;
        }
        hdz::decode_rows(m, cells, n_cells,
                         rgbx.data() + static_cast<size_t>(r0) * 8 * static_cast<size_t>(m.w) * 4,
                         0, r1 - r0);
        if (cfg.on_frame) {
          cfg.on_frame(kp::Frame{rgbx.data(), m.w, m.h, nullptr, 8 * r0, std::min(8 * r1, m.h)});
        }
        if (r1 == m.rows) {
          ++frame_count;
          tap_last_frame(idx, rgbx.data(), m.w, m.h);
        }
      };

  const kp::FrameSink wrapped_on_frame = [&](const kp::Frame &f) {
    if (f.finished()) {
      ++frame_count;
      if (f.data && f.width > 0 && f.height > 0) {
        tap_last_frame(idx, f.data, f.width, f.height);
      }
    }
    if (cfg.on_frame) {
      cfg.on_frame(f);
    }
  };

  bool ddc_ready = false;
  double cur_centre_hz = 0.0;
  double cur_fs = 0.0;
  uint32_t cur_gen = ~0u;

  while (true) {
    RawBankItem bank;
    bool have_bank = false;
    bool config_changed = false;
    {
      std::unique_lock<std::mutex> qlk(b.qm);
      b.qcv.wait(qlk, [&] { return b.quit || b.cfg_gen != local_cfg_gen || !b.queue.empty(); });
      if (b.quit) break;
      if (b.cfg_gen != local_cfg_gen) {
        cfg = b.pending_cfg;
        local_cfg_gen = b.cfg_gen;
        config_changed = true;
      }
      if (!b.queue.empty()) {
        bank = std::move(b.queue.front());
        b.queue.pop_front();
        have_bank = true;
      }
    }

    if (config_changed) {
      ddc_ready = false;
      banks_processed = 0;
      frame_count = 0;
      last_frame_count = 0;
      fps = 0.0;
      raw_rms = 0.0;
      cur_centre_hz = 0.0;
      cur_fs = 0.0;
      cur_gen = ~0u;
      unlock_since_t = std::chrono::steady_clock::now();
      last_stat_t = unlock_since_t;
      rs.reset();
      fe.reset();
      analog_fe.reset();
      last_mode = nullptr;
      if (!have_bank) {
        continue;
      }
    }

    if (!have_bank || !bank.iq || bank.iq->size() < 2 || bank.fs <= 0.0) {
      continue;
    }

    if (cur_gen != ~0u && bank.gen != cur_gen) {
      KP_LOGW("sim_dual_rx[%d]: stream restarted (gen %u -> %u), decoder keeps going", idx,
              cur_gen, bank.gen);
    }
    cur_gen = bank.gen;

    if (!ddc_ready || std::fabs(bank.centre_hz - cur_centre_hz) > 1.0 ||
        std::fabs(bank.fs - cur_fs) > 1.0) {
      const double df_mhz = (cfg.target_mhz * 1e6 - bank.centre_hz) / 1e6;
      ddc.configure(df_mhz, bank.fs / 1e6, 1.0f, cfg.cutoff_mhz);

      rs.reset();
      fe.reset();
      analog_fe.reset();
      last_mode = nullptr;
      frame_count = 0;
      last_frame_count = 0;
      fps = 0.0;
      last_stat_t = std::chrono::steady_clock::now();
      unlock_since_t = last_stat_t;

      if (cfg.kind == kp::Kind::Hdz) {
        rs = std::make_unique<hdz::Resampler>(0.0, cfg.hdz_band);
        fe = std::make_unique<hdz::FrontEnd>(0.0, 8, 1, cfg.hdz_band);
        fe->set_strips(kp::Radio::kHdzStripRows);
        rgbx.assign(static_cast<size_t>(hdz::MAX_W) * hdz::MAX_H * 4, 0);
      } else {
        analog_fe = std::make_unique<kp::FrontEnd>(
            bank.fs, 0.0, wrapped_on_frame, kp::DecoderOpts{},
            kp::PictureOpts{.comb = cfg.comb, .smooth_lines = cfg.smooth_lines, .strips = true});
      }

      cur_centre_hz = bank.centre_hz;
      cur_fs = bank.fs;
      ddc_ready = true;
    }

    const size_t n_pairs = bank.iq->size() / 2;
    ++banks_processed;

    ddc_out.resize(n_pairs * 2);
    const size_t n_out = ddc.process_cs16(bank.iq->data(), n_pairs, ddc_out.data());
    if (n_out > 0) {
      // Measure channelized post-DDC RMS so an unpowered branch is not falsely flagged by the other VTX.
      double sum_sq = 0.0;
      size_t cnt = 0;
      for (size_t k = 0; k < n_out; k += 32) {
        const double re = static_cast<double>(ddc_out[2 * k]);
        const double im = static_cast<double>(ddc_out[2 * k + 1]);
        sum_sq += re * re + im * im;
        ++cnt;
      }
      if (cnt > 0) raw_rms = std::sqrt(sum_sq / static_cast<double>(cnt));
    }
    if (n_out > 0) {
      if (cfg.kind == kp::Kind::Hdz) {
        y.resize(rs->capacity(n_out));
        const size_t ny = rs->process(ddc_out.data(), n_out, y.data());
        y.resize(ny);
        fe->push_resampled(y.data(), ny, on_cells, nullptr);
      } else {
        cf_buf.resize(n_out);
        for (size_t i = 0; i < n_out; ++i) {
          cf_buf[i] = kp::cf(static_cast<float>(ddc_out[2 * i]) / 16.0f,
                             static_cast<float>(ddc_out[2 * i + 1]) / 16.0f);
        }
        analog_fe->feed(cf_buf.data(), n_out);
      }
    }

    const auto now = std::chrono::steady_clock::now();
    const auto elapsed_ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(now - last_stat_t).count();
    if (banks_processed == 1 || elapsed_ms >= 250) {
      if (elapsed_ms >= 250) {
        const double dt_s = static_cast<double>(elapsed_ms) * 1e-3;
        fps = (dt_s > 0.0) ? static_cast<double>(frame_count - last_frame_count) / dt_s : 0.0;
        last_frame_count = frame_count;
        last_stat_t = now;
      }

      SimultaneousBranchStatus next_st;
      next_st.fps = fps;
      next_st.queue_dropped = b.queue_dropped.load(std::memory_order_relaxed);
      next_st.banks_processed = banks_processed;
      next_st.raw_rms = raw_rms;

      if (cfg.kind == kp::Kind::Hdz && fe) {
        const hdz::Status fst = fe->status();
        next_st.locked = (fst.locked && fps > 0.0);
        next_st.evm_db = fst.evm_db;
        next_st.hdz_format = fst.mode ? fst.mode->name : "";
        const char *aspect =
            fst.mode ? hdz::picture_aspect(*fst.mode, fe->osd()) : nullptr;
        next_st.aspect = aspect ? aspect : "";
        next_st.frames = fst.frames;
        next_st.dropped = fst.dropped;
      } else if (analog_fe) {
        const kp::DecoderStats ast = analog_fe->stats();
        next_st.locked = (!ast.acquiring && fps > 0.0);
        next_st.analog_std = ast.std_name ? ast.std_name : "";
        next_st.aspect = "4:3";
        next_st.frames = ast.frames;
        next_st.dropped = 0;
      }

      if (cfg.kind == kp::Kind::Hdz && cfg.hdz_band == hdz::Band::Narrow) {
        if (next_st.locked) {
          unlock_since_t = now;
          next_st.narrow_no_lock_hint = false;
        } else {
          const auto unlock_ms =
              std::chrono::duration_cast<std::chrono::milliseconds>(now - unlock_since_t).count();
          next_st.narrow_no_lock_hint = (unlock_ms >= 3000 && raw_rms > 600.0);
        }
      } else {
        unlock_since_t = now;
        next_st.narrow_no_lock_hint = false;
      }

      std::lock_guard<std::mutex> slk(b.st_m);
      if (local_cfg_gen == b.st_cfg_gen) {
        b.st = std::move(next_st);
      }
    }
  }
}

}  // namespace fpv
