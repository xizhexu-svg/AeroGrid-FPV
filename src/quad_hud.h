// SPDX-License-Identifier: GPL-2.0-only
// Modern multi-pane HUD and 48-channel picker for FPV-QuadRX.
#pragma once

#include <SDL3/SDL.h>

#include <cstdint>
#include <string>
#include <vector>

#include "auto_card_manager.h"
#include "quad_layout.h"
#include "receiver_slot.h"

namespace fpv {

enum class QuadHudAction {
  None,
  SelectSlot,     // arg0 = slot index
  ZoomSlot,       // arg0 = slot index (toggle zoom)
  TogglePicker,
  OpenSlotPicker, // arg0 = slot index
  ClosePicker,
  SelectChannel,  // arg0 = band (0..5), arg1 = ch (0..7)
  SetKindAnalog,
  SetKindHdz,
  RefreshUsb,
  SetLayoutMode,  // arg0 = 0 auto, 1, 2, 4
  ToggleSettings,
  SlotZoom,
  SlotRecord,
  SlotSnapshot,
  SlotDiag,
  SlotScan,
  ToggleSpectrumZoom,
  TuneSpectrumMhz,  // arg0 = nearest channel MHz
};

struct QuadHitBox {
  SDL_FRect rect{};
  QuadHudAction action = QuadHudAction::None;
  int arg0 = 0;
  int arg1 = 0;
};

struct OccupiedChannel {
  int mhz = 0;
  int slot = 0;
};

struct QuadHudContext {
  bool hud_visible = true;
  bool osd_overlay = true;
  bool picker_open = false;
  bool spectrum_local_zoom = false;
  int selected_slot = 0;
  int zoomed_slot = -1;
  bool vsync = false;
  LayoutMode layout_mode = LayoutMode::Auto;
  bool settings_open = false;
  bool empty_guide = false;
  int placeholder_slot = -1;
  int online_count = 0;
  int slot_count = 1;
  int total_usb_found = 0;
  int usb2_warning_count = 0;
  bool bus_crowded = false;
  std::vector<std::string> topology_warnings;
  std::vector<OccupiedChannel> occupied_channels;
  std::string global_toast;
  uint64_t global_toast_until_ms = 0;
  float mouse_x = -1.0f;
  float mouse_y = -1.0f;
};

void render_quad_top_bar(SDL_Renderer *r, int win_w, float dpi, const QuadHudContext &ctx,
                         std::vector<QuadHitBox> *hits);

void render_quad_toast(SDL_Renderer *r, int win_w, float dpi, const QuadHudContext &ctx, uint64_t now_ms);

void render_empty_guide(SDL_Renderer *r, int win_w, int win_h, float dpi, const QuadHudContext &ctx);

void render_placeholder_card(SDL_Renderer *r, const PaneRect &pane, float dpi, bool selected,
                             const QuadHudContext &ctx);

void render_slot_overlay(SDL_Renderer *r, const PaneRect &pane, float dpi, const ReceiverSlot &slot,
                         bool selected, bool hud_visible, int total_usb_found, uint64_t now_ms,
                         std::vector<QuadHitBox> *hits, const QuadHudContext *ctx = nullptr);

void render_quad_channel_picker(SDL_Renderer *r, int win_w, int win_h, float dpi, const ReceiverSlot &slot,
                                const QuadHudContext &ctx, std::vector<QuadHitBox> *hits);

}  // namespace fpv
