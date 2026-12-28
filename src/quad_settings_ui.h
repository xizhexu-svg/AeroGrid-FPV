// SPDX-License-Identifier: GPL-2.0-only
// Modal settings panel: layout / adapters / recording+diagnostics.
#pragma once

#include <SDL3/SDL.h>

#include <string>
#include <vector>

#include "quad_config.h"
#include "quad_hud.h"
#include "usb_devices.h"

namespace fpv {

enum class SettingsTab { General = 0, Adapters = 1, Record = 2, Stream = 3 };

struct SettingsUiState {
  bool open = false;
  SettingsTab tab = SettingsTab::General;
  int focus_field = -1;  // 0=output_dir, 1=ffmpeg_path, 2=ffmpeg_codec, 3=channels, 4=stream_url
  std::string ffmpeg_status;
  std::string stream_status;
  std::vector<UsbAdapterInfo> adapters;
  std::vector<std::string> topology_warnings;
  std::vector<std::string> slot_keys;  // bound or preferred bus:port per slot
};

void refresh_ffmpeg_status(SettingsUiState &st, const QuadConfig &cfg);

// Returns true if cfg was modified.
bool handle_settings_click(SettingsUiState &st, QuadConfig &cfg, float mx, float my, int win_w, int win_h);

// Keyboard while settings is open. Returns true if the event was consumed.
bool handle_settings_key(SettingsUiState &st, QuadConfig &cfg, SDL_Keycode key, const char *text_input);

void render_settings_panel(SDL_Renderer *r, int win_w, int win_h, float dpi, const QuadConfig &cfg,
                           const SettingsUiState &st, float mouse_x, float mouse_y,
                           std::vector<QuadHitBox> *hits);

}  // namespace fpv
