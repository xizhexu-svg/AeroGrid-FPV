// SPDX-License-Identifier: GPL-2.0-only
// SDL3 geometry primitives: anti-aliased rounded rects, circles, pills, toggles.
#pragma once

#include <SDL3/SDL.h>

#include <cstdint>
#include <string>

namespace fpv {

struct UiColor {
  Uint8 r = 255, g = 255, b = 255, a = 255;
};

inline constexpr UiColor kUiCanvas{0x0B, 0x0E, 0x14, 255};
inline constexpr UiColor kUiCard{0x14, 0x19, 0x23, 255};
inline constexpr UiColor kUiButton{0x1C, 0x23, 0x33, 255};
inline constexpr UiColor kUiBorder{0x25, 0x2E, 0x42, 255};
inline constexpr UiColor kUiAccent{0x2F, 0x81, 0xF7, 255};
inline constexpr UiColor kUiGreen{0x2E, 0xA0, 0x43, 255};
inline constexpr UiColor kUiAmber{0xD2, 0x99, 0x22, 255};
inline constexpr UiColor kUiRed{0xF8, 0x51, 0x49, 255};
inline constexpr UiColor kUiText{0xF0, 0xF6, 0xFC, 255};
inline constexpr UiColor kUiMuted{0x8B, 0x94, 0x9E, 255};
inline constexpr UiColor kUiFrost{0x11, 0x16, 0x20, 255};

inline constexpr float kUiTitlePx = 18.0f;
inline constexpr float kUiBodyPx = 14.0f;
inline constexpr float kUiTelePx = 12.0f;
inline constexpr float kUiTitleScale = 18.0f / 16.0f;
inline constexpr float kUiBodyScale = 14.0f / 16.0f;
inline constexpr float kUiTeleScale = 12.0f / 16.0f;

void ui_fill_rect(SDL_Renderer *r, float dpi, const SDL_FRect &rc, UiColor c);
void ui_fill_round_rect(SDL_Renderer *r, float dpi, const SDL_FRect &rc, float radius, UiColor c);
void ui_stroke_round_rect(SDL_Renderer *r, float dpi, const SDL_FRect &rc, float radius, float thickness,
                          UiColor c);
void ui_fill_circle(SDL_Renderer *r, float dpi, float cx, float cy, float radius, UiColor c);
void ui_fill_pill(SDL_Renderer *r, float dpi, const SDL_FRect &rc, UiColor c);
void ui_draw_toggle(SDL_Renderer *r, float dpi, const SDL_FRect &rc, bool on, bool hovered);
void ui_fill_overlay(SDL_Renderer *r, float dpi, int win_w, int win_h, UiColor c);
void ui_draw_label(SDL_Renderer *r, float dpi, float x, float y, float scale, UiColor c, const std::string &text);
void ui_draw_label_centered(SDL_Renderer *r, float dpi, const SDL_FRect &rc, float scale, UiColor c,
                            const std::string &text);

}  // namespace fpv
