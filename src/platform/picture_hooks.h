// SPDX-License-Identifier: GPL-2.0-only
// Runtime hooks allowing fpv-display / fpv-quadrx to configure smooth_lines (ELA deinterlacer),
// race-free per-instance USB adapter selection (for 4+ simultaneous radios), and RTL8822BU
// USB 3 C2H RX-DMA unwedge recovery without modifying upstream submodules.
#pragma once

#include <array>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

bool fpv_smooth_lines_enabled();
void fpv_set_smooth_lines(bool on);

// Legacy single-radio global USB target fallback.
void fpv_set_target_usb(uint16_t rtl_pid, int bus, const std::string &port);
uint16_t fpv_target_usb_pid();
int fpv_target_usb_bus();
std::string fpv_target_usb_port();

// Race-free per-instance USB target registry (keyed by kp::Radio* `this`).
void fpv_set_radio_usb_target(const void *radio_id, uint16_t rtl_pid, int bus, const std::string &port);
void fpv_clear_radio_usb_target(const void *radio_id);
uint16_t fpv_radio_usb_pid(const void *radio_id);
int fpv_radio_usb_bus(const void *radio_id);
std::string fpv_radio_usb_port(const void *radio_id);

// Serializes only USB open / firmware-upload handshakes across multiple radios; streaming & DSP run 100% in parallel.
std::mutex &fpv_usb_open_mutex();

int fpv_usb_depth();
void fpv_set_usb_depth(int depth);

unsigned fpv_usb_pkt_timeout_ms();
void fpv_set_usb_pkt_timeout_ms(unsigned ms);

// Optional override for chip-side early-skip threshold (us).
// Returns < 0.0 to keep receiver.cpp's computed default; >= 0.0 overrides c.skip_late_us (0.0 = disabled).
// Environment variable WSDR_SKIP_LATE_US overrides this when set.
double fpv_usb_skip_late_us();
void fpv_set_usb_skip_late_us(double us);

bool fpv_allow_rate_fallback();
void fpv_set_allow_rate_fallback(bool allow);

// On-chip C2H RX-DMA unwedge wait (microseconds):
//   -1 (default, auto): 0 until a C2H wedge is detected on this host, then 100 us on USB 3
//    0                : disabled (wait forever in SEND, as upstream)
//   >0 (50..5000)     : armed from the very first bank on USB 3
// Environment variable WSDR_WEDGE_US overrides this when set.
int fpv_usb_unwedge_us();
void fpv_set_usb_unwedge_us(int us);

// Effective unwedge_us to seed into stream8822b.S for a run on the given link speed.
unsigned fpv_effective_unwedge_us(bool superspeed);

// Process-wide C2H wedge memory and pulse telemetry.
void fpv_note_c2h_wedge();
bool fpv_c2h_wedge_seen();
void fpv_note_unwedge_pulse(uint64_t count = 1);
uint64_t fpv_unwedge_pulse_count();

// Zero-overhead HDZero FrontEnd diagnostic CSV logging (fast-path atomic bool when disabled).
void fpv_diag_start(const std::string &csv_path);
bool fpv_diag_try_start(const void *owner, const std::string &csv_path);
void fpv_diag_stop();
void fpv_diag_stop(const void *owner);
bool fpv_diag_active();
void fpv_diag_log_event(const char *event, const char *mode, int row0, int row1,
                        size_t n_cells, size_t expected_cells,
                        int frame_syms, int frame_bad, int frame_noise, int frame_zero,
                        int strip_syms, int strip_bad, int strip_noise,
                        double evm_db, double sym_pow, double avg_pow,
                        int frame_sched, int frame_corrupt, int consec_corrupt,
                        uint64_t frames, uint64_t dropped);

// Zero-overhead 5.8 GHz band spectrum snapshot & tap API (gated by fpv_spectrum_active() for live IQ).
struct FpvSpectrumSnapshot {
  static constexpr int kBandMinMhz = 5350;
  static constexpr int kBandMaxMhz = 5960;
  static constexpr int kBandBins = kBandMaxMhz - kBandMinMhz + 1;  // 611 bins (1 MHz/bin)
  static constexpr int kLocalBins = 256;

  double center_mhz = 0.0;
  double fs_mhz = 0.0;
  std::vector<float> local_db;  // 256 fftshifted bins
  float noise_floor_db = -60.0f;
  float peak_db = -20.0f;
  uint64_t seq = 0;
  std::array<float, kBandBins> band_db{};
  std::array<uint8_t, kBandBins> band_valid{};  // 0=none, 1=scan, 2=live
};

void fpv_spectrum_set_active(bool on);
bool fpv_spectrum_active();
void fpv_spectrum_push_iq16(const void *radio_id, double centre_hz, double fs_hz,
                            const int16_t *iq, size_t pairs);
void fpv_spectrum_push_cf(const void *radio_id, double centre_hz, double fs_hz,
                          const float *iq_interleaved, size_t pairs);
void fpv_spectrum_push_psd(const void *radio_id, double centre_hz, double fs_hz,
                           const float *db, size_t n);
bool fpv_spectrum_get(const void *radio_id, FpvSpectrumSnapshot &out);
void fpv_spectrum_clear(const void *radio_id);
