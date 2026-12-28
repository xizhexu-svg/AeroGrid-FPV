// SPDX-License-Identifier: GPL-2.0-only
// Offline dual-channel HDZero replay verifier:
//   80 MS/s: DualDdc DdcDecim2 (2x 40 MS/s) -> 2x independent hdz::FrontEnd + decode_rows
//   40 MS/s: DualDdc DdcKeep40 (mix + 9.5 MHz LPF, keep 40 MS/s) -> same decode path
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <string>
#include <vector>

#include "band.h"
#include "blocks.h"
#include "dual_hd/dual_ddc.h"
#include "frontend.h"
#include "resample.h"

namespace {

inline int luma(const uint8_t *p) { return (p[0] * 77 + p[1] * 150 + p[2] * 29) >> 8; }

void compute_metrics(const uint8_t *rgba, int w, int h, double &block_edge, double &chroma_sat) {
  double edge_sum = 0.0, inner_sum = 0.0;
  uint64_t edge_n = 0, inner_n = 0;
  for (int y = 0; y < h; y += 2) {
    const uint8_t *row = rgba + static_cast<size_t>(y) * w * 4;
    for (int x = 1; x < w; x++) {
      const int d = std::abs(luma(row + x * 4) - luma(row + (x - 1) * 4));
      if ((x & 7) == 0) edge_sum += d, edge_n++;
      else if ((x & 3) == 0) inner_sum += d, inner_n++;
    }
  }
  for (int y = 1; y < h; y++) {
    const uint8_t *row = rgba + static_cast<size_t>(y) * w * 4;
    const uint8_t *prow = rgba + static_cast<size_t>(y - 1) * w * 4;
    const bool is_edge = ((y & 7) == 0);
    if (!is_edge && (y & 3) != 0) continue;
    for (int x = 0; x < w; x += 4) {
      const int d = std::abs(luma(row + x * 4) - luma(prow + x * 4));
      if (is_edge) edge_sum += d, edge_n++;
      else inner_sum += d, inner_n++;
    }
  }
  block_edge = (edge_n ? edge_sum / edge_n : 0.0) / ((inner_n ? inner_sum / inner_n : 0.0) + 1.0);

  uint64_t sat_hits = 0, sat_n = 0;
  for (int y = 0; y < h; y += 4) {
    const uint8_t *row = rgba + static_cast<size_t>(y) * w * 4;
    for (int x = 0; x < w; x += 4) {
      const uint8_t *p = row + x * 4;
      const int mx = std::max({p[0], p[1], p[2]});
      const int mn = std::min({p[0], p[1], p[2]});
      if (mx - mn > 120) sat_hits++;
      sat_n++;
    }
  }
  chroma_sat = sat_n ? static_cast<double>(sat_hits) / sat_n : 0.0;
}

struct Branch {
  hdz::FrontEnd fe;
  hdz::Resampler rs;
  std::vector<std::complex<float>> y;
  std::vector<uint8_t> rgbx;
  int frames = 0;
  int mosaic = 0;
  double edge_sum = 0.0;
  double edge_max = 0.0;
  double sat_sum = 0.0;
  double sat_max = 0.0;
  std::function<void(const uint8_t *, size_t, const hdz::Mode &, int, int)> on_frame;

  explicit Branch(hdz::Band band = hdz::Band::Wide) : fe(0.0, 8, 1, band), rs(0.0, band),
             rgbx(static_cast<size_t>(hdz::MAX_W) * hdz::MAX_H * 4, 0) {
    on_frame = [this](const uint8_t *cells, size_t n_cells, const hdz::Mode &m, int r0, int r1) {
      hdz::decode_rows(m, cells, n_cells, rgbx.data() + static_cast<size_t>(r0) * 8 * m.w * 4, 0, r1 - r0);
      if (r1 != m.rows) return;
      double edge = 0.0, sat = 0.0;
      compute_metrics(rgbx.data(), m.w, m.h, edge, sat);
      frames++;
      edge_sum += edge;
      edge_max = std::max(edge_max, edge);
      sat_sum += sat;
      sat_max = std::max(sat_max, sat);
      if (edge > 1.8 || sat > 0.18) mosaic++;
    };
  }

  void push(const int16_t *iq, size_t pairs) {
    y.resize(rs.capacity(pairs));
    const size_t ny = rs.process(iq, pairs, y.data());
    y.resize(ny);
    fe.push_resampled(y.data(), ny, on_frame, nullptr);
  }
};

}  // namespace

int main(int argc, char **argv) {
  if (argc < 2) {
    std::fprintf(stderr,
                 "Usage: %s <dual.cs16> [--fs-in 80] [--df0 -18.5] [--df1 18.5] [--gain0 1.0] [--gain1 1.0] [--seconds 2.0] [--narrow]\n",
                 argv[0]);
    return 2;
  }
  const char *path = argv[1];
  double fs_in = 80.0;
  double df0 = -18.5;
  double df1 = 18.5;
  float gain0 = 1.0f;
  float gain1 = 1.0f;
  double seconds = 2.0;
  bool narrow = false;

  for (int i = 2; i < argc; i++) {
    std::string k = argv[i];
    if (k == "--fs-in" && i + 1 < argc) fs_in = std::atof(argv[++i]);
    else if (k == "--df0" && i + 1 < argc) df0 = std::atof(argv[++i]);
    else if (k == "--df1" && i + 1 < argc) df1 = std::atof(argv[++i]);
    else if (k == "--gain0" && i + 1 < argc) gain0 = static_cast<float>(std::atof(argv[++i]));
    else if (k == "--gain1" && i + 1 < argc) gain1 = static_cast<float>(std::atof(argv[++i]));
    else if (k == "--seconds" && i + 1 < argc) seconds = std::atof(argv[++i]);
    else if (k == "--narrow") narrow = true;
  }

  FILE *fp = std::fopen(path, "rb");
  if (!fp) {
    std::fprintf(stderr, "cannot open %s\n", path);
    return 1;
  }

  // 40 MS/s capture (including --narrow --fs-in 40): keep native rate. 80 MS/s stays DdcDecim2.
  const bool keep40 = fs_in < 60.0;
  quad::dual_hd::DualDdc ddc;
  ddc.configure(df0, df1, fs_in, gain0, gain1, keep40);

  const hdz::Band band = narrow ? hdz::Band::Narrow : hdz::Band::Wide;
  Branch br[2] = {Branch(band), Branch(band)};
  constexpr size_t kChunk = 65536;  // complex input samples
  std::vector<int16_t> in_iq(kChunk * 2);
  // keep-40 emits one complex sample per input sample: kChunk*2 int16; decim2 emits half
  std::vector<int16_t> out0(keep40 ? kChunk * 2 : kChunk);
  std::vector<int16_t> out1(keep40 ? kChunk * 2 : kChunk);

  const uint64_t max_pairs = static_cast<uint64_t>(seconds * fs_in * 1e6);
  uint64_t total_in = 0;
  double ddc_s = 0.0;
  double dsp_s = 0.0;

  while (total_in < max_pairs) {
    const size_t want = static_cast<size_t>(std::min<uint64_t>(kChunk, max_pairs - total_in));
    size_t got = std::fread(in_iq.data(), 4, want, fp);
    if (!keep40) got &= ~size_t(1);  // keep even for 2:1 decimation
    if (got == 0) break;

    const auto t0 = std::chrono::steady_clock::now();
    const size_t n_out = ddc.process_cs16(in_iq.data(), got, out0.data(), out1.data());
    const auto t1 = std::chrono::steady_clock::now();
    br[0].push(out0.data(), n_out);
    br[1].push(out1.data(), n_out);
    const auto t2 = std::chrono::steady_clock::now();

    ddc_s += std::chrono::duration<double>(t1 - t0).count();
    dsp_s += std::chrono::duration<double>(t2 - t1).count();
    total_in += got;
  }
  std::fclose(fp);

  const double dur_s = total_in / (fs_in * 1e6);
  const double ddc_msps = ddc_s > 0.0 ? (total_in / 1e6) / ddc_s : 0.0;
  std::printf("FILE=%s duration=%.3fs fs_in=%.1f MS/s df0=%+.2f df1=%+.2f\n",
              path, dur_s, fs_in, df0, df1);
  std::printf("DDC  wall=%.3fs throughput=%.1f MS/s (%.2fx real-time) clips=[%llu, %llu]\n",
              ddc_s, ddc_msps, ddc_s > 0.0 ? dur_s / ddc_s : 0.0,
              static_cast<unsigned long long>(ddc.clip_count0()),
              static_cast<unsigned long long>(ddc.clip_count1()));
  std::printf("DSP  wall=%.3fs (%.2fx real-time both branches)\n",
              dsp_s, dsp_s > 0.0 ? dur_s / dsp_s : 0.0);

  for (int i = 0; i < 2; i++) {
    const hdz::Status st = br[i].fe.status();
    const hdz::Osd &o = br[i].fe.osd();
    const double n = br[i].frames ? static_cast<double>(br[i].frames) : 1.0;
    std::printf("CH%d  frames=%d mosaic=%d (%.1f%%) fe_drop=%llu evm=%.2f dB mode=%s status0=0x%02x pkts=%llu edge_avg=%.3f edge_max=%.3f sat_avg=%.3f sat_max=%.3f\n",
                i, br[i].frames, br[i].mosaic,
                br[i].frames ? 100.0 * br[i].mosaic / br[i].frames : 0.0,
                static_cast<unsigned long long>(st.dropped), st.evm_db, st.mode->name,
                o.have_status ? o.status[0] : 0, static_cast<unsigned long long>(o.packets),
                br[i].edge_sum / n, br[i].edge_max, br[i].sat_sum / n, br[i].sat_max);
  }
  return 0;
}
