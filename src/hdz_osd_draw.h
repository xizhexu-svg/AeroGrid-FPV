// SPDX-License-Identifier: GPL-2.0-only
// Draw decoded HDZero OSD glyphs over the live picture.
#pragma once

#include <SDL3/SDL.h>

#include "hdz_osd.h"

namespace fpv {

bool hdz_osd_font_init(SDL_Renderer *renderer);
void hdz_osd_font_shutdown();
bool hdz_osd_font_ready();
const char *hdz_osd_font_path();

// Draw the OSD grid over the fitted picture. clip is the pane in the same pixel
// space as pic. Falls back to ASCII HUD text when the Betaflight font is missing.
void render_hdz_osd_overlay(SDL_Renderer *renderer, float dpi, const SDL_FRect &pic, const SDL_FRect &clip,
                            const HdzOsdSnapshot &osd, bool locked);

}  // namespace fpv
