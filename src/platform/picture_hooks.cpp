// SPDX-License-Identifier: GPL-2.0-only
#include "picture_hooks.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace {
struct UsbTarget {
  uint16_t pid = 0xb812;  // wsdr::kPid8812bu
  int bus = -1;
  std::string port;
};

std::atomic<bool> g_smooth_lines{true};
std::atomic<int> g_usb_depth{768};
// Keep upstream's 200 ms default to avoid false restarts (sync flicker) on transient USB hub jitter.
std::atomic<unsigned> g_usb_pkt_timeout_ms{200};
// -1.0 = use receiver.cpp default unless WSDR_SKIP_LATE_US is set.
std::atomic<double> g_usb_skip_late_us{-1.0};
// Disabled by default: on hosts prone to RTL8822BU C2H stalls (e.g. some USB-C controllers/hubs),
// falling back from 40 MS/s to 20 MS/s increases inter-bank idle gaps unless unwedge is active.
std::atomic<bool> g_allow_rate_fallback{false};
// -1 = auto (arm 100 us on USB 3 once a C2H wedge is observed on this host).
std::atomic<int> g_usb_unwedge_us{-1};
std::atomic<bool> g_c2h_wedge_seen{false};
std::atomic<uint64_t> g_unwedge_pulses{0};

std::atomic<bool> g_diag_active{false};
std::mutex g_diag_m;
FILE *g_diag_fp = nullptr;
const void *g_diag_owner = nullptr;
std::chrono::steady_clock::time_point g_diag_t0{};

std::mutex g_usb_m;
UsbTarget g_default_target{};
std::unordered_map<const void *, UsbTarget> g_radio_targets;
std::mutex g_open_m;

UsbTarget lookup_locked(const void *radio_id) {
  if (radio_id) {
    if (auto it = g_radio_targets.find(radio_id); it != g_radio_targets.end()) {
      return it->second;
    }
  }
  return g_default_target;
}
}  // namespace

bool fpv_smooth_lines_enabled() { return g_smooth_lines.load(std::memory_order_relaxed); }

void fpv_set_smooth_lines(bool on) { g_smooth_lines.store(on, std::memory_order_relaxed); }

void fpv_set_target_usb(uint16_t rtl_pid, int bus, const std::string &port) {
  std::lock_guard<std::mutex> lk(g_usb_m);
  g_default_target.pid = rtl_pid ? rtl_pid : 0xb812;
  g_default_target.bus = bus;
  g_default_target.port = port;
}

uint16_t fpv_target_usb_pid() {
  std::lock_guard<std::mutex> lk(g_usb_m);
  return g_default_target.pid;
}

int fpv_target_usb_bus() {
  std::lock_guard<std::mutex> lk(g_usb_m);
  return g_default_target.bus;
}

std::string fpv_target_usb_port() {
  std::lock_guard<std::mutex> lk(g_usb_m);
  return g_default_target.port;
}

void fpv_set_radio_usb_target(const void *radio_id, uint16_t rtl_pid, int bus, const std::string &port) {
  if (!radio_id) return;
  std::lock_guard<std::mutex> lk(g_usb_m);
  g_radio_targets[radio_id] = UsbTarget{rtl_pid ? rtl_pid : static_cast<uint16_t>(0xb812), bus, port};
}

void fpv_clear_radio_usb_target(const void *radio_id) {
  if (!radio_id) return;
  std::lock_guard<std::mutex> lk(g_usb_m);
  g_radio_targets.erase(radio_id);
}

uint16_t fpv_radio_usb_pid(const void *radio_id) {
  std::lock_guard<std::mutex> lk(g_usb_m);
  return lookup_locked(radio_id).pid;
}

int fpv_radio_usb_bus(const void *radio_id) {
  std::lock_guard<std::mutex> lk(g_usb_m);
  return lookup_locked(radio_id).bus;
}

std::string fpv_radio_usb_port(const void *radio_id) {
  std::lock_guard<std::mutex> lk(g_usb_m);
  return lookup_locked(radio_id).port;
}

std::mutex &fpv_usb_open_mutex() { return g_open_m; }

int fpv_usb_depth() { return g_usb_depth.load(std::memory_order_relaxed); }

void fpv_set_usb_depth(int depth) {
  g_usb_depth.store(std::clamp(depth, 32, 1024), std::memory_order_relaxed);
}

unsigned fpv_usb_pkt_timeout_ms() { return g_usb_pkt_timeout_ms.load(std::memory_order_relaxed); }

void fpv_set_usb_pkt_timeout_ms(unsigned ms) {
  g_usb_pkt_timeout_ms.store(std::clamp(ms, 20u, 1000u), std::memory_order_relaxed);
}

double fpv_usb_skip_late_us() {
  if (const char *e = std::getenv("WSDR_SKIP_LATE_US")) {
    const double v = std::atof(e);
    return v <= 0.0 ? 0.0 : std::clamp(v, 5.0, 1000.0);
  }
  const double v = g_usb_skip_late_us.load(std::memory_order_relaxed);
  if (v < 0.0) return -1.0;
  return v == 0.0 ? 0.0 : std::clamp(v, 5.0, 1000.0);
}

void fpv_set_usb_skip_late_us(double us) {
  if (us < 0.0) {
    g_usb_skip_late_us.store(-1.0, std::memory_order_relaxed);
  } else if (us == 0.0) {
    g_usb_skip_late_us.store(0.0, std::memory_order_relaxed);
  } else {
    g_usb_skip_late_us.store(std::clamp(us, 5.0, 1000.0), std::memory_order_relaxed);
  }
}

bool fpv_allow_rate_fallback() { return g_allow_rate_fallback.load(std::memory_order_relaxed); }

void fpv_set_allow_rate_fallback(bool allow) {
  g_allow_rate_fallback.store(allow, std::memory_order_relaxed);
}

int fpv_usb_unwedge_us() { return g_usb_unwedge_us.load(std::memory_order_relaxed); }

void fpv_set_usb_unwedge_us(int us) {
  if (us < 0) {
    g_usb_unwedge_us.store(-1, std::memory_order_relaxed);
  } else if (us == 0) {
    g_usb_unwedge_us.store(0, std::memory_order_relaxed);
  } else {
    g_usb_unwedge_us.store(std::clamp(us, 50, 5000), std::memory_order_relaxed);
  }
}

unsigned fpv_effective_unwedge_us(bool superspeed) {
  if (!superspeed) return 0;  // USB 2 packets take ~350 us and never hit the USB 3 C2H wedge
  if (const char *e = std::getenv("WSDR_WEDGE_US")) {
    const int v = std::atoi(e);
    return v <= 0 ? 0u : static_cast<unsigned>(std::clamp(v, 50, 5000));
  }
  const int configured = g_usb_unwedge_us.load(std::memory_order_relaxed);
  if (configured == 0) return 0;
  if (configured > 0) return static_cast<unsigned>(configured);
  // Auto mode (-1):
#ifdef _WIN32
  // Pre-arm 100 us on Windows USB 3.0 to avoid an initial C2H wedge restart.
  // Measured live on RTL8822BU (bus 2 port 21): 400 us exceeds one 204.8 us bank period,
  // yielding 0 packets mended and hundreds of chip-skipped banks (3.3%-7.6% drop_ratio),
  // whereas 100 us mends stuck packets in-place (250+ mended/3s) and minimizes skipped banks.
  return 100u;
#else
  // Stay off on clean hosts; arm 100 us immediately once a wedge is seen.
  return g_c2h_wedge_seen.load(std::memory_order_relaxed) ? 100u : 0u;
#endif
}

void fpv_note_c2h_wedge() { g_c2h_wedge_seen.store(true, std::memory_order_relaxed); }

bool fpv_c2h_wedge_seen() { return g_c2h_wedge_seen.load(std::memory_order_relaxed); }

void fpv_note_unwedge_pulse(uint64_t count) {
  if (count) g_unwedge_pulses.fetch_add(count, std::memory_order_relaxed);
}

uint64_t fpv_unwedge_pulse_count() { return g_unwedge_pulses.load(std::memory_order_relaxed); }

namespace {
bool open_diag_csv_locked(const std::string &csv_path) {
  FILE *f = std::fopen(csv_path.c_str(), "w");
  if (!f) {
    g_diag_owner = nullptr;
    g_diag_active.store(false, std::memory_order_release);
    return false;
  }
  g_diag_fp = f;
  g_diag_t0 = std::chrono::steady_clock::now();
  std::fprintf(f,
               "t_ms,event,mode,row0,row1,n_cells,expected_cells,"
               "frame_syms,frame_bad,frame_noise,frame_zero,"
               "strip_syms,strip_bad,strip_noise,"
               "evm_db,sym_pow,avg_pow,frame_sched,frame_corrupt,consec_corrupt,frames,dropped\n");
  std::fflush(f);
  return true;
}
}  // namespace

void fpv_diag_start(const std::string &csv_path) {
  std::lock_guard<std::mutex> lk(g_diag_m);
  if (g_diag_fp) {
    std::fclose(g_diag_fp);
    g_diag_fp = nullptr;
  }
  g_diag_owner = nullptr;
  if (!open_diag_csv_locked(csv_path)) return;
  g_diag_active.store(true, std::memory_order_release);
}

bool fpv_diag_try_start(const void *owner, const std::string &csv_path) {
  std::lock_guard<std::mutex> lk(g_diag_m);
  if (g_diag_fp != nullptr && g_diag_owner != owner) return false;
  if (g_diag_fp) {
    std::fclose(g_diag_fp);
    g_diag_fp = nullptr;
  }
  if (!open_diag_csv_locked(csv_path)) return false;
  g_diag_owner = owner;
  g_diag_active.store(true, std::memory_order_release);
  return true;
}

void fpv_diag_stop(const void *owner) {
  std::lock_guard<std::mutex> lk(g_diag_m);
  if (owner != nullptr && g_diag_owner != owner) return;
  g_diag_active.store(false, std::memory_order_release);
  if (g_diag_fp) {
    std::fflush(g_diag_fp);
    std::fclose(g_diag_fp);
    g_diag_fp = nullptr;
  }
  g_diag_owner = nullptr;
}

void fpv_diag_stop() { fpv_diag_stop(nullptr); }

bool fpv_diag_active() { return g_diag_active.load(std::memory_order_relaxed); }

void fpv_diag_log_event(const char *event, const char *mode, int row0, int row1,
                        size_t n_cells, size_t expected_cells,
                        int frame_syms, int frame_bad, int frame_noise, int frame_zero,
                        int strip_syms, int strip_bad, int strip_noise,
                        double evm_db, double sym_pow, double avg_pow,
                        int frame_sched, int frame_corrupt, int consec_corrupt,
                        uint64_t frames, uint64_t dropped) {
  if (!g_diag_active.load(std::memory_order_acquire)) return;
  std::lock_guard<std::mutex> lk(g_diag_m);
  if (!g_diag_fp) return;
  const double t_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - g_diag_t0).count();
  std::fprintf(g_diag_fp,
               "%.2f,%s,%s,%d,%d,%zu,%zu,%d,%d,%d,%d,%d,%d,%d,%.2f,%.4g,%.4g,%d,%d,%d,%llu,%llu\n",
               t_ms, event ? event : "", mode ? mode : "", row0, row1, n_cells, expected_cells,
               frame_syms, frame_bad, frame_noise, frame_zero,
               strip_syms, strip_bad, strip_noise,
               evm_db, sym_pow, avg_pow, frame_sched, frame_corrupt, consec_corrupt,
               static_cast<unsigned long long>(frames), static_cast<unsigned long long>(dropped));
}

namespace {
constexpr int kSpecN = FpvSpectrumSnapshot::kLocalBins;
constexpr double kSpecPi = 3.14159265358979323846;

struct SpectrumEntry {
  FpvSpectrumSnapshot snap;
  std::chrono::steady_clock::time_point last_live{};
  bool has_live_time = false;
};

std::atomic<bool> g_spectrum_active{false};
std::mutex g_spectrum_m;
std::unordered_map<const void *, SpectrumEntry> g_spectrum_map;

const std::array<float, kSpecN> &spec_hann_window() {
  static const std::array<float, kSpecN> w = [] {
    std::array<float, kSpecN> arr{};
    for (int i = 0; i < kSpecN; ++i) {
      arr[i] = static_cast<float>(0.5 * (1.0 - std::cos(2.0 * kSpecPi * i / (kSpecN - 1))));
    }
    return arr;
  }();
  return w;
}

float spec_hann_sum() {
  static const float s = [] {
    const auto &w = spec_hann_window();
    double sum = 0.0;
    for (float v : w) sum += v;
    return static_cast<float>(sum > 0.0 ? sum : 1.0);
  }();
  return s;
}

void spec_fft_inplace(float *re, float *im, int n) {
  for (int i = 1, j = 0; i < n; ++i) {
    int bit = n >> 1;
    for (; j & bit; bit >>= 1) j ^= bit;
    j ^= bit;
    if (i < j) {
      std::swap(re[i], re[j]);
      std::swap(im[i], im[j]);
    }
  }
  for (int len = 2; len <= n; len <<= 1) {
    const double ang = -2.0 * kSpecPi / static_cast<double>(len);
    const float wlen_r = static_cast<float>(std::cos(ang));
    const float wlen_i = static_cast<float>(std::sin(ang));
    for (int i = 0; i < n; i += len) {
      float wr = 1.0f, wi = 0.0f;
      const int half = len >> 1;
      for (int j = 0; j < half; ++j) {
        const float ur = re[i + j];
        const float ui = im[i + j];
        const float vr = re[i + j + half] * wr - im[i + j + half] * wi;
        const float vi = re[i + j + half] * wi + im[i + j + half] * wr;
        re[i + j] = ur + vr;
        im[i + j] = ui + vi;
        re[i + j + half] = ur - vr;
        im[i + j + half] = ui - vi;
        const float nwr = wr * wlen_r - wi * wlen_i;
        wi = wr * wlen_i + wi * wlen_r;
        wr = nwr;
      }
    }
  }
}

void spec_map_band_locked(FpvSpectrumSnapshot &snap, double centre_mhz, double fs_mhz,
                          const float *db, size_t n, uint8_t valid_tag) {
  if (!db || n < 2 || fs_mhz <= 1.0) return;
  const double half_fs = fs_mhz * 0.5;
  const double usable = half_fs * 0.85;  // inner 85% avoids analog IF filter roll-off edges
  const double f_lo = centre_mhz - usable;
  const double f_hi = centre_mhz + usable;
  const int b0 = std::max(FpvSpectrumSnapshot::kBandMinMhz, static_cast<int>(std::floor(f_lo)));
  const int b1 = std::min(FpvSpectrumSnapshot::kBandMaxMhz, static_cast<int>(std::ceil(f_hi)));
  for (int mhz = b0; mhz <= b1; ++mhz) {
    const double frac = (static_cast<double>(mhz) - (centre_mhz - half_fs)) / fs_mhz;
    const int k = std::clamp(static_cast<int>(std::llround(frac * static_cast<double>(n - 1))),
                             0, static_cast<int>(n - 1));
    const int idx = mhz - FpvSpectrumSnapshot::kBandMinMhz;
    const float v = std::clamp(db[k], -100.0f, 10.0f);
    if (snap.band_valid[idx] == 0) {
      snap.band_db[idx] = v;
      snap.band_valid[idx] = valid_tag;
    } else if (valid_tag == 2) {
      // Live IQ smoothly updates and upgrades scan bins to live.
      snap.band_db[idx] = (snap.band_valid[idx] == 2) ? (0.35f * v + 0.65f * snap.band_db[idx]) : v;
      snap.band_valid[idx] = 2;
    } else if (snap.band_valid[idx] == 1) {
      snap.band_db[idx] = 0.5f * v + 0.5f * snap.band_db[idx];
    }
  }
}

void spec_update_stats_locked(FpvSpectrumSnapshot &snap) {
  if (snap.local_db.empty()) return;
  std::array<float, kSpecN> tmp{};
  const size_t n = std::min(snap.local_db.size(), tmp.size());
  float mx = -120.0f;
  for (size_t i = 0; i < n; ++i) {
    tmp[i] = snap.local_db[i];
    if (tmp[i] > mx) mx = tmp[i];
  }
  const size_t p15 = n * 15 / 100;
  std::nth_element(tmp.begin(), tmp.begin() + p15, tmp.begin() + n);
  snap.noise_floor_db = tmp[p15];
  snap.peak_db = mx;
}

template <typename SampleGetter>
void spec_push_live_impl(const void *radio_id, double centre_hz, double fs_hz,
                         size_t pairs, float inv_scale, SampleGetter &&get_sample) {
  if (!radio_id || !g_spectrum_active.load(std::memory_order_relaxed)) return;
  if (pairs < static_cast<size_t>(kSpecN) || fs_hz <= 1e5) return;

  const auto now = std::chrono::steady_clock::now();
  {
    std::lock_guard<std::mutex> lk(g_spectrum_m);
    auto &ent = g_spectrum_map[radio_id];
    if (ent.has_live_time &&
        std::chrono::duration_cast<std::chrono::milliseconds>(now - ent.last_live).count() < 50) {
      return;
    }
    ent.last_live = now;
    ent.has_live_time = true;
  }

  // Average up to 4 overlapping 256-sample Hann-windowed frames (uses at most 640..1024 samples).
  const size_t use_pairs = std::min<size_t>(pairs, 1024);
  const auto &win = spec_hann_window();
  const float norm = inv_scale / spec_hann_sum();
  std::array<double, kSpecN> acc{};
  std::array<float, kSpecN> re{}, im{};
  int frames = 0;
  for (size_t off = 0; off + kSpecN <= use_pairs && frames < 4; off += kSpecN / 2) {
    for (int i = 0; i < kSpecN; ++i) {
      float sr = 0.0f, si = 0.0f;
      get_sample(off + i, sr, si);
      const float ww = win[i] * norm;
      re[i] = sr * ww;
      im[i] = si * ww;
    }
    spec_fft_inplace(re.data(), im.data(), kSpecN);
    for (int k = 0; k < kSpecN; ++k) {
      const int s = (k + kSpecN / 2) & (kSpecN - 1);  // fftshift: bin 0 = -fs/2
      acc[s] += static_cast<double>(re[k]) * re[k] + static_cast<double>(im[k]) * im[k];
    }
    ++frames;
  }
  if (frames == 0) return;

  std::array<float, kSpecN> cur_db{};
  const double inv_f = 1.0 / static_cast<double>(frames);
  for (int k = 0; k < kSpecN; ++k) {
    const double p = std::max(acc[k] * inv_f, 1e-10);
    cur_db[k] = std::clamp(static_cast<float>(10.0 * std::log10(p)), -100.0f, 10.0f);
  }

  const double centre_mhz = centre_hz / 1e6;
  const double fs_mhz = fs_hz / 1e6;
  std::lock_guard<std::mutex> lk(g_spectrum_m);
  auto &ent = g_spectrum_map[radio_id];
  auto &snap = ent.snap;
  const bool same_view = (snap.local_db.size() == kSpecN &&
                          std::fabs(snap.center_mhz - centre_mhz) < 0.5 &&
                          std::fabs(snap.fs_mhz - fs_mhz) < 0.5);
  if (!same_view) {
    snap.local_db.assign(cur_db.begin(), cur_db.end());
  } else {
    for (int k = 0; k < kSpecN; ++k) {
      snap.local_db[k] = 0.35f * cur_db[k] + 0.65f * snap.local_db[k];
    }
  }
  snap.center_mhz = centre_mhz;
  snap.fs_mhz = fs_mhz;
  spec_map_band_locked(snap, centre_mhz, fs_mhz, snap.local_db.data(), kSpecN, 2);
  spec_update_stats_locked(snap);
  snap.seq++;
}
}  // namespace

void fpv_spectrum_set_active(bool on) { g_spectrum_active.store(on, std::memory_order_relaxed); }

bool fpv_spectrum_active() { return g_spectrum_active.load(std::memory_order_relaxed); }

void fpv_spectrum_push_iq16(const void *radio_id, double centre_hz, double fs_hz,
                            const int16_t *iq, size_t pairs) {
  if (!iq) return;
  spec_push_live_impl(radio_id, centre_hz, fs_hz, pairs, 1.0f / 32768.0f,
                      [iq](size_t i, float &sr, float &si) {
                        sr = static_cast<float>(iq[2 * i]);
                        si = static_cast<float>(iq[2 * i + 1]);
                      });
}

void fpv_spectrum_push_cf(const void *radio_id, double centre_hz, double fs_hz,
                          const float *iq_interleaved, size_t pairs) {
  if (!iq_interleaved) return;
  spec_push_live_impl(radio_id, centre_hz, fs_hz, pairs, 1.0f / 2048.0f,
                      [iq_interleaved](size_t i, float &sr, float &si) {
                        sr = iq_interleaved[2 * i];
                        si = iq_interleaved[2 * i + 1];
                      });
}

void fpv_spectrum_push_psd(const void *radio_id, double centre_hz, double fs_hz,
                           const float *db, size_t n) {
  if (!radio_id || !db || n < 2 || fs_hz <= 1e5) return;
  // Convert kepyur Psd::db() (raw LA counts) onto the same ~dBFS scale as push_iq16/push_cf.
  // Psd uses raw 12-bit LA values (max ~2048 -> 20*log10(2048) ~= 66.2 dB).
  const double centre_mhz = centre_hz / 1e6;
  const double fs_mhz = fs_hz / 1e6;
  std::vector<float> scaled(n);
  for (size_t i = 0; i < n; ++i) {
    scaled[i] = std::clamp(db[i] - 66.2f, -100.0f, 10.0f);
  }
  std::lock_guard<std::mutex> lk(g_spectrum_m);
  auto &ent = g_spectrum_map[radio_id];
  spec_map_band_locked(ent.snap, centre_mhz, fs_mhz, scaled.data(), n, 1);
  if (ent.snap.local_db.empty()) {
    ent.snap.center_mhz = centre_mhz;
    ent.snap.fs_mhz = fs_mhz;
  }
  ent.snap.seq++;
}

bool fpv_spectrum_get(const void *radio_id, FpvSpectrumSnapshot &out) {
  if (!radio_id) return false;
  std::lock_guard<std::mutex> lk(g_spectrum_m);
  const auto it = g_spectrum_map.find(radio_id);
  if (it == g_spectrum_map.end() || it->second.snap.seq == 0) return false;
  out = it->second.snap;
  return true;
}

void fpv_spectrum_clear(const void *radio_id) {
  if (!radio_id) return;
  std::lock_guard<std::mutex> lk(g_spectrum_m);
  g_spectrum_map.erase(radio_id);
}
