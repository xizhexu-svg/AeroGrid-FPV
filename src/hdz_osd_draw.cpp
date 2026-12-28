// SPDX-License-Identifier: GPL-2.0-only
#include "hdz_osd_draw.h"

#include <algorithm>
#include <filesystem>
#include <string>
#include <vector>

#include "ui_font.h"

namespace fpv {
namespace {

SDL_Texture *g_font = nullptr;
std::string g_font_path;

bool file_exists(const std::filesystem::path &p) {
  std::error_code ec;
  return std::filesystem::is_regular_file(p, ec);
}

std::string find_font_path() {
  std::vector<std::filesystem::path> candidates;
  if (const char *base = SDL_GetBasePath()) {
    const std::filesystem::path exe(base);
    candidates.push_back(exe / "osd" / "BTFL_000.bmp");
    candidates.push_back(exe / "BTFL_000.bmp");
    candidates.push_back(exe / "assets" / "osd" / "BTFL_000.bmp");
    candidates.push_back(exe.parent_path() / "assets" / "osd" / "BTFL_000.bmp");
    candidates.push_back(exe.parent_path() / "MacOS" / "osd" / "BTFL_000.bmp");
    candidates.push_back(exe.parent_path() / "Resources" / "osd" / "BTFL_000.bmp");
    SDL_free(const_cast<char *>(base));
  }
  candidates.emplace_back("assets/osd/BTFL_000.bmp");
  candidates.emplace_back("osd/BTFL_000.bmp");
  candidates.emplace_back("third_party/kepyur/android/app/src/main/assets/osd/BTFL_000.bmp");
  for (const auto &p : candidates) {
    if (file_exists(p)) return p.string();
  }
  return {};
}

}  // namespace

bool hdz_osd_font_init(SDL_Renderer *renderer) {
  hdz_osd_font_shutdown();
  g_font_path = find_font_path();
  if (!renderer || g_font_path.empty()) return false;

  SDL_Surface *loaded = SDL_LoadBMP(g_font_path.c_str());
  if (!loaded) return false;
  SDL_Surface *rgba = SDL_ConvertSurface(loaded, SDL_PIXELFORMAT_RGBA32);
  SDL_DestroySurface(loaded);
  if (!rgba) return false;

  if (!SDL_LockSurface(rgba)) {
    SDL_DestroySurface(rgba);
    return false;
  }
  auto *pixels = static_cast<uint8_t *>(rgba->pixels);
  for (int y = 0; y < rgba->h; y++) {
    uint8_t *row = pixels + y * rgba->pitch;
    for (int x = 0; x < rgba->w; x++) {
      uint8_t *px = row + x * 4;
      if (px[0] == 0x7f && px[1] == 0x7f && px[2] == 0x7f) px[3] = 0;
    }
  }
  SDL_UnlockSurface(rgba);

  g_font = SDL_CreateTextureFromSurface(renderer, rgba);
  SDL_DestroySurface(rgba);
  if (!g_font) return false;
  SDL_SetTextureBlendMode(g_font, SDL_BLENDMODE_BLEND);
  SDL_SetTextureScaleMode(g_font, SDL_SCALEMODE_NEAREST);
  return true;
}

void hdz_osd_font_shutdown() {
  if (g_font) {
    SDL_DestroyTexture(g_font);
    g_font = nullptr;
  }
}

bool hdz_osd_font_ready() { return g_font != nullptr; }

const char *hdz_osd_font_path() { return g_font_path.c_str(); }

void render_hdz_osd_overlay(SDL_Renderer *renderer, float dpi, const SDL_FRect &pic, const SDL_FRect &clip,
                            const HdzOsdSnapshot &osd, bool locked) {
  if (!renderer || !locked || !osd.has_screen()) return;

  SDL_Rect clip_px{static_cast<int>(clip.x), static_cast<int>(clip.y), static_cast<int>(clip.w),
                   static_cast<int>(clip.h)};
  SDL_SetRenderClipRect(renderer, &clip_px);

  const HdzOsdLayout lay = layout_hdz_osd(pic.x, pic.y, pic.w, pic.h, osd.cols, osd.rows);
  if (lay.cell_w <= 0.5f || lay.cell_h <= 0.5f) {
    SDL_SetRenderClipRect(renderer, nullptr);
    return;
  }

  if (g_font) {
    for (int r = 0; r < osd.rows; r++) {
      for (int c = 0; c < osd.cols; c++) {
        const uint16_t v = static_cast<uint16_t>(osd.cell[r][c] & 0x1FF);
        if (!v) continue;
        const SDL_FRect src{static_cast<float>((v % 16) * 24), static_cast<float>((v / 16) * 36), 24.0f, 36.0f};
        const SDL_FRect dst{lay.x0 + static_cast<float>(c) * lay.cell_w, lay.y0 + static_cast<float>(r) * lay.cell_h,
                            lay.cell_w, lay.cell_h};
        SDL_RenderTexture(renderer, g_font, &src, &dst);
      }
    }
  } else if (ui_font_ready()) {
    const float scale = std::max(0.55f, lay.cell_h / 16.0f * 0.72f);
    for (int r = 0; r < osd.rows; r++) {
      for (int c = 0; c < osd.cols; c++) {
        const char ch = osd_cell_ascii(osd.cell[r][c]);
        if (ch == ' ') continue;
        char text[2] = {ch, 0};
        const float x = (lay.x0 + static_cast<float>(c) * lay.cell_w) / dpi;
        const float y = (lay.y0 + static_cast<float>(r) * lay.cell_h) / dpi;
        ui_draw_text(renderer, dpi, x, y, scale, 240, 246, 252, text);
      }
    }
  }

  SDL_SetRenderClipRect(renderer, nullptr);
}

}  // namespace fpv
