// SPDX-License-Identifier: GPL-2.0-only
// Offline bit-exact HDZero IQ replay & periodic-mosaic analyzer.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "blocks.h"
#include "frontend.h"
#include "picture_hooks.h"
#include "recorder.h"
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

bool read_shift_hz_from_json(const std::filesystem::path &json_path, double &out_hz) {
  std::ifstream ifs(json_path);
  if (!ifs) return false;
  std::string s((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
  const std::string key = "\"shift_hz\"";
  const size_t pos = s.find(key);
  if (pos == std::string::npos) return false;
  const size_t colon = s.find(':', pos + key.size());
  if (colon == std::string::npos) return false;
  const char *p = s.c_str() + colon + 1;
  char *end = nullptr;
  const double v = std::strtod(p, &end);
  if (end == p) return false;
  out_hz = v;
  return true;
}

}  // namespace

int main(int argc, char **argv) {
  if (argc < 2) {
    std::fprintf(stderr,
                 "Usage: %s <raw_iq.cs16> [--b <raw_iq-b.cs16>] [--offset <HZ>] [--csv <out.csv>] "
                 "[--seconds <S>] [--max-print <N>] [--strips <R>] [--save-png <out.png>]\n",
                 argv[0]);
    return 2;
  }
  const char *path_a = argv[1];
  const char *path_b = nullptr;
  const char *csv_path = nullptr;
  const char *save_png_path = nullptr;
  double offset_hz = 0.0;
  bool have_offset = false;
  double seconds = 2.0;
  int max_print = 45;
  int strips = 0;
  for (int i = 2; i < argc; i++) {
    std::string k = argv[i];
    if (k == "--b" && i + 1 < argc) path_b = argv[++i];
    else if (k == "--offset" && i + 1 < argc) {
      offset_hz = std::atof(argv[++i]);
      have_offset = true;
    } else if (k == "--csv" && i + 1 < argc) csv_path = argv[++i];
    else if (k == "--save-png" && i + 1 < argc) save_png_path = argv[++i];
    else if (k == "--seconds" && i + 1 < argc) seconds = std::atof(argv[++i]);
    else if (k == "--max-print" && i + 1 < argc) max_print = std::atoi(argv[++i]);
    else if (k == "--strips" && i + 1 < argc) strips = std::atoi(argv[++i]);
  }
  if (!have_offset) {
    const std::filesystem::path sib = std::filesystem::path(path_a).parent_path() / "raw_iq.json";
    if (read_shift_hz_from_json(sib, offset_hz)) {
      have_offset = true;
      std::fprintf(stderr, "hdz_diag_replay: loaded shift_hz=%.0f from %s\n", offset_hz, sib.string().c_str());
    }
  }

  FILE *fa = std::fopen(path_a, "rb");
  if (!fa) {
    std::fprintf(stderr, "cannot open %s\n", path_a);
    return 1;
  }
  FILE *fb = path_b ? std::fopen(path_b, "rb") : nullptr;
  if (path_b && !fb) {
    std::fprintf(stderr, "cannot open %s\n", path_b);
    return 1;
  }

  const int ants = fb ? 2 : 1;
  if (csv_path) fpv_diag_start(csv_path);

  hdz::FrontEnd fe(offset_hz, 8, ants, hdz::Band::Wide);
  if (strips > 0) fe.set_strips(strips);
  hdz::Resampler rs_a(offset_hz, hdz::Band::Wide), rs_b(offset_hz, hdz::Band::Wide);
  if (ants == 2) {
    rs_a.remove_dc();
    rs_b.remove_dc();
  }
  hdz::AntennaPrep prep;
  std::vector<uint8_t> rgbx(static_cast<size_t>(hdz::MAX_W) * hdz::MAX_H * 4, 0);

  int frame_idx = 0;
  int mosaic_count = 0;
  int png_saved = 0;
  double edge_sum = 0.0, edge_max = 0.0;
  double sat_sum = 0.0, sat_max = 0.0;
  size_t last_n_cells = 0;
  auto on_frame = [&](const uint8_t *cells, size_t n_cells, const hdz::Mode &m, int r0, int r1) {
    hdz::decode_rows(m, cells, n_cells, rgbx.data() + static_cast<size_t>(r0) * 8 * m.w * 4, 0, r1 - r0);
    if (r1 != m.rows) return;
    last_n_cells = n_cells;
    double edge = 0.0, sat = 0.0;
    compute_metrics(rgbx.data(), m.w, m.h, edge, sat);
    edge_sum += edge;
    edge_max = std::max(edge_max, edge);
    sat_sum += sat;
    sat_max = std::max(sat_max, sat);
    const bool is_mosaic = (edge > 1.8 || sat > 0.18);
    if (is_mosaic) mosaic_count++;
    if (save_png_path && !png_saved && frame_idx >= 10 && m.w == 720 && m.h == 536) {
      if (fpv::save_png_rgba(save_png_path, rgbx.data(), m.w, m.h)) {
        png_saved = 1;
        std::fprintf(stderr, "hdz_diag_replay: saved sample frame f%03d (%dx%d) to %s\n",
                     frame_idx, m.w, m.h, save_png_path);
      }
    }
    const hdz::Status st = fe.status();
    if (frame_idx < max_print || (is_mosaic && frame_idx < max_print * 2)) {
      std::printf("f%03d | %-11s | %zu/%zu | edge=%.3f sat=%.3f | %-6s | evm=%.1f dB | drop=%llu\n",
                  frame_idx, m.name, n_cells, m.stream(), edge, sat,
                  is_mosaic ? "MOSAIC" : "OK", st.evm_db, static_cast<unsigned long long>(st.dropped));
    }
    frame_idx++;
  };

  constexpr size_t kChunk = 8192;  // match bank size (40 MS/s, 8192 pairs/bank)
  std::vector<int16_t> buf_a(kChunk * 2), buf_b(kChunk * 2);
  std::vector<std::complex<float>> ya, yb;
  const uint64_t max_pairs = static_cast<uint64_t>(seconds * 40e6);
  uint64_t done = 0;
  while (done < max_pairs) {
    const size_t want = static_cast<size_t>(std::min<uint64_t>(kChunk, max_pairs - done));
    const size_t got_a = std::fread(buf_a.data(), 4, want, fa);
    if (got_a == 0) break;
    size_t n = got_a;
    if (fb) {
      const size_t got_b = std::fread(buf_b.data(), 4, got_a, fb);
      if (got_b < n) n = got_b;
      if (n == 0) break;
      prep.process(buf_b.data(), n);
    }
    ya.resize(rs_a.capacity(n));
    const size_t na = rs_a.process(buf_a.data(), n, ya.data());
    ya.resize(na);
    if (fb) {
      yb.resize(rs_b.capacity(n));
      rs_b.process(buf_b.data(), n, yb.data());
      yb.resize(na);
      fe.push_resampled(ya.data(), na, on_frame, yb.data());
    } else {
      fe.push_resampled(ya.data(), na, on_frame, nullptr);
    }
    done += n;
  }

  if (csv_path) fpv_diag_stop();
  std::fclose(fa);
  if (fb) std::fclose(fb);
  if (save_png_path && !png_saved && frame_idx > 0) {
    const hdz::Mode &m = *fe.status().mode;
    if (fpv::save_png_rgba(save_png_path, rgbx.data(), m.w, m.h)) {
      std::fprintf(stderr, "hdz_diag_replay: saved fallback last frame (%dx%d) to %s\n",
                   m.w, m.h, save_png_path);
    }
  }
  const hdz::Status st = fe.status();
  const hdz::Osd &o = fe.osd();
  const double fn = frame_idx ? static_cast<double>(frame_idx) : 1.0;
  std::printf("SUMMARY ants=%d offset=%.0f frames=%d mosaic=%d (%.1f%%) fe_frames=%llu fe_dropped=%llu evm=%.2f dB "
              "edge_avg=%.3f edge_max=%.3f sat_avg=%.4f sat_max=%.4f mode=%s status0=0x%02x pkts=%llu bad=%llu\n",
              ants, offset_hz, frame_idx, mosaic_count, frame_idx ? 100.0 * mosaic_count / frame_idx : 0.0,
              static_cast<unsigned long long>(st.frames), static_cast<unsigned long long>(st.dropped),
              st.evm_db, edge_sum / fn, edge_max, sat_sum / fn, sat_max,
              st.mode->name, o.have_status ? o.status[0] : 0,
              static_cast<unsigned long long>(o.packets), static_cast<unsigned long long>(o.bad));
  return 0;
}
