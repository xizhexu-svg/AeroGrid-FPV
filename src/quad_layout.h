// SPDX-License-Identifier: GPL-2.0-only
// Pure grid layout & hit-testing calculator for 1..8 simultaneous receiver panes.
#pragma once

#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <vector>

namespace fpv {

inline constexpr int kUiTopBarH = 44;
inline constexpr int kUiBottomBarH = 0;
inline constexpr float kUiCanvasMargin = 10.0f;
inline constexpr float kUiGridGap = 8.0f;

struct GridDims {
  int cols = 2;
  int rows = 2;
};

struct PaneRect {
  int slot_index = 0;
  SDL_FRect rect{};
};

GridDims compute_grid_dims(int slot_count);

std::vector<PaneRect> compute_pane_layout(int win_w, int win_h, int top_bar_h, int bottom_bar_h, int slot_count,
                                          int zoomed_slot, float gap = kUiGridGap, float margin = kUiCanvasMargin);

// Returns slot index under logical point (x, y), or -1 if outside panes.
int slot_at_point(float x, float y, int win_w, int win_h, int top_bar_h, int bottom_bar_h, int slot_count,
                  int zoomed_slot, float gap = kUiGridGap, float margin = kUiCanvasMargin);

// Fit an image with target aspect ratio centered inside bounds.
SDL_FRect fit_aspect_in_rect(const SDL_FRect &bounds, float aspect);

}  // namespace fpv
