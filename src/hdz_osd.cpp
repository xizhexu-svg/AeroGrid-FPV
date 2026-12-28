// SPDX-License-Identifier: GPL-2.0-only
#include "hdz_osd.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

#include "mode.h"

namespace fpv {

std::string osd_fc_name(const uint8_t status[15], bool have_status) {
  std::string fc;
  if (!have_status || !status) return fc;
  for (int i = 1; i < 5; i++) {
    if (status[i] > 0x20 && status[i] < 0x7f) fc.push_back(static_cast<char>(status[i]));
  }
  return fc;
}

std::string osd_firmware(const uint8_t status[15], bool have_status) {
  if (!have_status || !status) return {};
  char buf[24];
  std::snprintf(buf, sizeof(buf), "%u.%u.%u", status[12], status[13], status[14]);
  return buf;
}

int osd_vtx_temp_level(const uint8_t status[15], bool have_status) {
  if (!have_status || !status) return -1;
  if (status[6] >= 0x80) return static_cast<int>(status[6] - 0x80);
  return static_cast<int>(status[6]);
}

HdzOsdSnapshot snapshot_from_hdz(const hdz::Osd &src, uint32_t gen) {
  HdzOsdSnapshot out;
  out.gen = gen;
  out.serial = src.serial;
  out.cols = std::clamp(src.cols, 0, hdz::Osd::COLS);
  out.rows = std::clamp(src.rows, 0, hdz::Osd::ROWS);
  std::memcpy(out.cell, src.cell, sizeof(out.cell));
  out.have_status = src.have_status;
  std::memcpy(out.status, src.status, sizeof(out.status));
  out.packets = src.packets;
  out.bad = src.bad;
  out.fc = osd_fc_name(out.status, out.have_status);
  out.firmware = osd_firmware(out.status, out.have_status);
  out.vtx_temp_level = osd_vtx_temp_level(out.status, out.have_status);
  out.fc_lock = out.have_status && out.status[10] != 0;
  out.ratio_43 = out.have_status && out.status[11] == 0xAA;
  out.ratio_169 = out.have_status && out.status[11] == 0x55;
  if (out.have_status) {
    if (const hdz::StatusMode *mode = hdz::status_mode(out.status[0])) out.format_name = mode->name;
  }
  return out;
}

char osd_cell_ascii(uint16_t cell) {
  if (cell == 0) return ' ';
  const uint16_t code = static_cast<uint16_t>(cell & 0xFF);
  if (cell >= 256) return '#';
  if (code >= 0x20 && code < 0x7f) return static_cast<char>(code);
  return '#';
}

std::string osd_row_text(const HdzOsdSnapshot &osd, int row) {
  std::string line;
  if (row < 0 || row >= osd.rows || osd.cols <= 0) return line;
  line.reserve(static_cast<size_t>(osd.cols));
  for (int c = 0; c < osd.cols; c++) line.push_back(osd_cell_ascii(osd.cell[row][c]));
  while (!line.empty() && line.back() == ' ') line.pop_back();
  const auto first = line.find_first_not_of(' ');
  if (first == std::string::npos) return {};
  return line.substr(first);
}

std::string osd_preview_text(const HdzOsdSnapshot &osd, int max_rows) {
  std::string out;
  int kept = 0;
  for (int r = 0; r < osd.rows && kept < max_rows; r++) {
    const std::string row = osd_row_text(osd, r);
    if (row.empty()) continue;
    if (!out.empty()) out += " | ";
    out += row;
    kept++;
  }
  return out;
}

std::string osd_hud_line(const HdzOsdSnapshot &osd) {
  if (!osd.has_link()) return {};
  char buf[128];
  if (osd.has_screen()) {
    std::snprintf(buf, sizeof(buf), "OSD %dx%d  %s  %llu/%llu", osd.cols, osd.rows,
                  osd.fc.empty() ? "--" : osd.fc.c_str(), static_cast<unsigned long long>(osd.packets),
                  static_cast<unsigned long long>(osd.bad));
  } else if (osd.have_status) {
    std::snprintf(buf, sizeof(buf), "LINK %s  %llu/%llu", osd.fc.empty() ? "--" : osd.fc.c_str(),
                  static_cast<unsigned long long>(osd.packets), static_cast<unsigned long long>(osd.bad));
  } else {
    std::snprintf(buf, sizeof(buf), "LINK %llu/%llu", static_cast<unsigned long long>(osd.packets),
                  static_cast<unsigned long long>(osd.bad));
  }
  std::string line = buf;
  if (osd.vtx_temp_level >= 0) {
    char tbuf[24];
    std::snprintf(tbuf, sizeof(tbuf), "  T%d", osd.vtx_temp_level);
    line += tbuf;
  }
  return line;
}

HdzOsdLayout layout_hdz_osd(float pic_x, float pic_y, float pic_w, float pic_h, int cols, int rows) {
  HdzOsdLayout lay;
  if (pic_w <= 1.0f || pic_h <= 1.0f || cols <= 0 || rows <= 0) return lay;
  const float s = std::min(pic_h / 720.0f, pic_w / 1280.0f);
  lay.canvas_w = 1280.0f * s;
  lay.canvas_h = 720.0f * s;
  lay.canvas_x = pic_x + (pic_w - lay.canvas_w) * 0.5f;
  lay.canvas_y = pic_y + (pic_h - lay.canvas_h) * 0.5f;
  lay.cell_w = 24.0f * s;
  lay.cell_h = 36.0f * s;
  lay.x0 = lay.canvas_x + lay.canvas_w * 0.5f + s * (cols == 50 ? 20.0f - 640.0f : -static_cast<float>(cols) * 12.0f);
  lay.y0 = lay.canvas_y + lay.canvas_h * 0.5f + s * (rows == 18 ? 40.0f - 360.0f : -static_cast<float>(rows) * 18.0f);
  return lay;
}

}  // namespace fpv
