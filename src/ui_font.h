// SPDX-License-Identifier: GPL-2.0-only
// Dynamic Windows CJK font atlas (stb_truetype) for SDL3 HUD / settings text.
#pragma once

#include <SDL3/SDL.h>

#include <string>

namespace fpv {

// Load msyh.ttc, then simhei.ttf. Safe to call once after the renderer exists.
bool ui_font_init(SDL_Renderer *renderer);
void ui_font_shutdown();
bool ui_font_ready();
const char *ui_font_path();

// scale 1.0 ~= 16 px. Falls back to SDL debug text if the CJK font failed to load.
void ui_font_set_user_scale(float scale);
float ui_font_user_scale();
void ui_draw_text(SDL_Renderer *r, float dpi, float x, float y, float scale, Uint8 red, Uint8 g, Uint8 b,
                  const std::string &text);
float ui_text_width(const std::string &text, float scale);
float ui_text_height(float scale);

}  // namespace fpv
