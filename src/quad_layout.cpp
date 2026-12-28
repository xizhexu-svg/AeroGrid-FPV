// SPDX-License-Identifier: GPL-2.0-only
#include "quad_layout.h"

namespace fpv {

GridDims compute_grid_dims(int slot_count) {
  slot_count = std::clamp(slot_count, 1, 8);
  if (slot_count == 1) return {1, 1};
  if (slot_count == 2) return {2, 1};
  if (slot_count <= 4) return {2, 2};
  if (slot_count <= 6) return {3, 2};
  return {4, 2};
}

std::vector<PaneRect> compute_pane_layout(int win_w, int win_h, int top_bar_h, int bottom_bar_h, int slot_count,
                                          int zoomed_slot, float gap, float margin) {
  std::vector<PaneRect> panes;
  slot_count = std::clamp(slot_count, 1, 8);
  const float m = std::max(0.0f, margin);
  const float area_x = m;
  const float area_y = static_cast<float>(std::max(0, top_bar_h)) + m;
  const float area_w = static_cast<float>(std::max(1, win_w)) - 2.0f * m;
  const float area_h = static_cast<float>(std::max(1, win_h - top_bar_h - bottom_bar_h)) - 2.0f * m;

  if (zoomed_slot >= 0 && zoomed_slot < slot_count) {
    panes.push_back(PaneRect{zoomed_slot, SDL_FRect{area_x, area_y, std::max(1.0f, area_w), std::max(1.0f, area_h)}});
    return panes;
  }

  const GridDims dims = compute_grid_dims(slot_count);
  const float total_gx = gap * static_cast<float>(dims.cols - 1);
  const float total_gy = gap * static_cast<float>(dims.rows - 1);
  const float cell_w = std::max(1.0f, (area_w - total_gx) / static_cast<float>(dims.cols));
  const float cell_h = std::max(1.0f, (area_h - total_gy) / static_cast<float>(dims.rows));

  panes.reserve(static_cast<size_t>(slot_count));
  for (int i = 0; i < slot_count; i++) {
    const int c = i % dims.cols;
    const int r = i / dims.cols;
    const float x = area_x + static_cast<float>(c) * (cell_w + gap);
    const float y = area_y + static_cast<float>(r) * (cell_h + gap);
    panes.push_back(PaneRect{i, SDL_FRect{x, y, cell_w, cell_h}});
  }
  return panes;
}

int slot_at_point(float x, float y, int win_w, int win_h, int top_bar_h, int bottom_bar_h, int slot_count,
                  int zoomed_slot, float gap, float margin) {
  const auto panes = compute_pane_layout(win_w, win_h, top_bar_h, bottom_bar_h, slot_count, zoomed_slot, gap, margin);
  for (const auto &p : panes) {
    if (x >= p.rect.x && x < p.rect.x + p.rect.w && y >= p.rect.y && y < p.rect.y + p.rect.h) {
      return p.slot_index;
    }
  }
  return -1;
}

SDL_FRect fit_aspect_in_rect(const SDL_FRect &bounds, float aspect) {
  if (bounds.w <= 0.0f || bounds.h <= 0.0f || aspect <= 0.0f) return bounds;
  const float dst_aspect = bounds.w / bounds.h;
  if (dst_aspect > aspect) {
    const float h = bounds.h;
    const float w = h * aspect;
    return SDL_FRect{bounds.x + (bounds.w - w) * 0.5f, bounds.y, w, h};
  }
  const float w = bounds.w;
  const float h = w / aspect;
  return SDL_FRect{bounds.x, bounds.y + (bounds.h - h) * 0.5f, w, h};
}

}  // namespace fpv
