// SPDX-License-Identifier: GPL-2.0-only
// HDZero data-link OSD snapshot, status decode, and goggle-style layout.
#pragma once

#include <cstdint>
#include <string>

#include "datalink.h"

namespace fpv {

struct HdzOsdSnapshot {
  uint32_t gen = 0;
  uint32_t serial = 0;
  int cols = 0;
  int rows = 0;
  uint16_t cell[hdz::Osd::ROWS][hdz::Osd::COLS] = {};
  bool have_status = false;
  uint8_t status[15] = {};
  uint64_t packets = 0;
  uint64_t bad = 0;
  std::string fc;
  std::string firmware;
  std::string format_name;
  int vtx_temp_level = -1;
  bool fc_lock = false;
  bool ratio_43 = false;
  bool ratio_169 = false;

  bool has_screen() const { return cols > 0 && rows > 0; }
  bool has_link() const { return have_status || packets > 0 || has_screen(); }
};

struct HdzOsdLayout {
  float canvas_x = 0;
  float canvas_y = 0;
  float canvas_w = 0;
  float canvas_h = 0;
  float x0 = 0;
  float y0 = 0;
  float cell_w = 0;
  float cell_h = 0;
};

HdzOsdSnapshot snapshot_from_hdz(const hdz::Osd &src, uint32_t gen);
std::string osd_fc_name(const uint8_t status[15], bool have_status);
std::string osd_firmware(const uint8_t status[15], bool have_status);
int osd_vtx_temp_level(const uint8_t status[15], bool have_status);
char osd_cell_ascii(uint16_t cell);
std::string osd_row_text(const HdzOsdSnapshot &osd, int row);
std::string osd_preview_text(const HdzOsdSnapshot &osd, int max_rows = 3);
std::string osd_hud_line(const HdzOsdSnapshot &osd);

// Goggles layout: 1280x720 canvas as tall as the picture and centred on it.
// 50x18 sits at (20, 40); other grids are centred. Coordinates are in the same
// pixel space as the fitted picture rectangle.
HdzOsdLayout layout_hdz_osd(float pic_x, float pic_y, float pic_w, float pic_h, int cols, int rows);

}  // namespace fpv
