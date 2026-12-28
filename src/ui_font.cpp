// SPDX-License-Identifier: GPL-2.0-only
#include "ui_font.h"

#define STB_TRUETYPE_IMPLEMENTATION
#include "stb_truetype.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <unordered_map>
#include <vector>

namespace fpv {
namespace {

constexpr int kAtlas = 2048;
constexpr float kBasePx = 16.0f;

struct Glyph {
  int x = 0, y = 0, w = 0, h = 0;
  float xoff = 0, yoff = 0, advance = 0;
};

SDL_Renderer *g_renderer = nullptr;
SDL_Texture *g_atlas = nullptr;
std::vector<uint8_t> g_atlas_rgba;
std::vector<uint8_t> g_font_bytes;
stbtt_fontinfo g_info{};
bool g_ready = false;
std::string g_font_path;
float g_scale_px = 1.0f;
int g_ascent = 0;
int g_pack_x = 1;
int g_pack_y = 1;
int g_row_h = 0;
std::unordered_map<uint32_t, Glyph> g_glyphs;

bool read_file(const std::string &path, std::vector<uint8_t> &out) {
  std::ifstream in(path, std::ios::binary);
  if (!in) return false;
  in.seekg(0, std::ios::end);
  const auto n = static_cast<size_t>(in.tellg());
  if (n < 16) return false;
  in.seekg(0, std::ios::beg);
  out.resize(n);
  in.read(reinterpret_cast<char *>(out.data()), static_cast<std::streamsize>(n));
  return static_cast<bool>(in) || in.eof();
}

uint32_t next_cp(const std::string &s, size_t &i) {
  if (i >= s.size()) return 0;
  const unsigned char c = static_cast<unsigned char>(s[i++]);
  if (c < 0x80) return c;
  if ((c & 0xE0) == 0xC0 && i < s.size()) {
    const unsigned char c1 = static_cast<unsigned char>(s[i++]);
    return (static_cast<uint32_t>(c & 0x1F) << 6) | (c1 & 0x3F);
  }
  if ((c & 0xF0) == 0xE0 && i + 1 < s.size()) {
    const unsigned char c1 = static_cast<unsigned char>(s[i++]);
    const unsigned char c2 = static_cast<unsigned char>(s[i++]);
    return (static_cast<uint32_t>(c & 0x0F) << 12) | ((c1 & 0x3F) << 6) | (c2 & 0x3F);
  }
  if ((c & 0xF8) == 0xF0 && i + 2 < s.size()) {
    const unsigned char c1 = static_cast<unsigned char>(s[i++]);
    const unsigned char c2 = static_cast<unsigned char>(s[i++]);
    const unsigned char c3 = static_cast<unsigned char>(s[i++]);
    return (static_cast<uint32_t>(c & 0x07) << 18) | ((c1 & 0x3F) << 12) | ((c2 & 0x3F) << 6) | (c3 & 0x3F);
  }
  return '?';
}

bool upload_atlas() {
  if (!g_atlas) return false;
  return SDL_UpdateTexture(g_atlas, nullptr, g_atlas_rgba.data(), kAtlas * 4);
}

bool pack_glyph(uint32_t cp, Glyph &g) {
  int w = 0, h = 0, xoff = 0, yoff = 0;
  unsigned char *bmp = stbtt_GetCodepointBitmap(&g_info, 0, g_scale_px, static_cast<int>(cp), &w, &h, &xoff, &yoff);
  int adv = 0, lsb = 0;
  stbtt_GetCodepointHMetrics(&g_info, static_cast<int>(cp), &adv, &lsb);
  g.advance = adv * g_scale_px;
  g.xoff = static_cast<float>(xoff);
  g.yoff = static_cast<float>(yoff);
  g.w = w;
  g.h = h;
  if (w <= 0 || h <= 0) {
    if (bmp) stbtt_FreeBitmap(bmp, nullptr);
    g.x = g.y = 0;
    return true;
  }
  if (g_pack_x + w + 1 >= kAtlas) {
    g_pack_x = 1;
    g_pack_y += g_row_h + 1;
    g_row_h = 0;
  }
  if (g_pack_y + h + 1 >= kAtlas) {
    if (bmp) stbtt_FreeBitmap(bmp, nullptr);
    return false;
  }
  g.x = g_pack_x;
  g.y = g_pack_y;
  for (int y = 0; y < h; y++) {
    for (int x = 0; x < w; x++) {
      const uint8_t a = bmp[y * w + x];
      const size_t di = (static_cast<size_t>(g.y + y) * kAtlas + static_cast<size_t>(g.x + x)) * 4;
      g_atlas_rgba[di + 0] = 255;
      g_atlas_rgba[di + 1] = 255;
      g_atlas_rgba[di + 2] = 255;
      g_atlas_rgba[di + 3] = a;
    }
  }
  if (bmp) stbtt_FreeBitmap(bmp, nullptr);
  g_pack_x += w + 1;
  g_row_h = std::max(g_row_h, h);
  return upload_atlas();
}

const Glyph *glyph_for(uint32_t cp) {
  auto it = g_glyphs.find(cp);
  if (it != g_glyphs.end()) return &it->second;
  Glyph g;
  if (!pack_glyph(cp, g)) {
    if (cp != '?') return glyph_for('?');
    return nullptr;
  }
  auto [ins, _] = g_glyphs.emplace(cp, g);
  return &ins->second;
}

bool try_load(const std::string &path) {
  std::vector<uint8_t> bytes;
  if (!read_file(path, bytes)) return false;
  const int offset = stbtt_GetFontOffsetForIndex(bytes.data(), 0);
  if (offset < 0) return false;
  stbtt_fontinfo info{};
  if (!stbtt_InitFont(&info, bytes.data(), offset)) return false;
  g_font_bytes = std::move(bytes);
  g_info = info;
  g_font_path = path;
  g_scale_px = stbtt_ScaleForPixelHeight(&g_info, kBasePx);
  int ascent = 0, descent = 0, line_gap = 0;
  stbtt_GetFontVMetrics(&g_info, &ascent, &descent, &line_gap);
  g_ascent = ascent;
  return true;
}

}  // namespace

bool ui_font_init(SDL_Renderer *renderer) {
  ui_font_shutdown();
  g_renderer = renderer;
  const char *candidates[] = {
#ifdef _WIN32
      "C:\\Windows\\Fonts\\msyh.ttc",
      "C:\\Windows\\Fonts\\msyh.ttf",
      "C:\\Windows\\Fonts\\simhei.ttf",
#elif defined(__APPLE__)
      "/System/Library/Fonts/PingFang.ttc",
      "/System/Library/Fonts/STHeiti Medium.ttc",
      "/System/Library/Fonts/STHeiti Light.ttc",
      "/System/Library/Fonts/Supplemental/Songti.ttc",
      "/Library/Fonts/Arial Unicode.ttf",
#else
      "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc",
      "/usr/share/fonts/truetype/noto/NotoSansCJK-Regular.ttc",
      "/usr/share/fonts/truetype/wqy/wqy-zenhei.ttc",
#endif
  };
  bool loaded = false;
  for (const char *p : candidates) {
    if (try_load(p)) {
      loaded = true;
      break;
    }
  }
  if (!loaded) {
    std::fprintf(stderr, "ui_font: failed to load msyh.ttc / simhei.ttf, falling back to SDL debug text\n");
    return false;
  }
  g_atlas_rgba.assign(static_cast<size_t>(kAtlas) * kAtlas * 4, 0);
  g_atlas = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, kAtlas, kAtlas);
  if (!g_atlas) {
    std::fprintf(stderr, "ui_font: SDL_CreateTexture failed: %s\n", SDL_GetError());
    return false;
  }
  SDL_SetTextureBlendMode(g_atlas, SDL_BLENDMODE_BLEND);
  SDL_SetTextureScaleMode(g_atlas, SDL_SCALEMODE_LINEAR);
  g_ready = true;
  glyph_for('A');
  glyph_for(0x4E2D);  // 中
  std::fprintf(stderr, "ui_font: loaded %s\n", g_font_path.c_str());
  return true;
}

void ui_font_shutdown() {
  if (g_atlas) {
    SDL_DestroyTexture(g_atlas);
    g_atlas = nullptr;
  }
  g_glyphs.clear();
  g_atlas_rgba.clear();
  g_font_bytes.clear();
  g_ready = false;
  g_renderer = nullptr;
  g_pack_x = 1;
  g_pack_y = 1;
  g_row_h = 0;
}

bool ui_font_ready() { return g_ready; }
const char *ui_font_path() { return g_font_path.c_str(); }

namespace {
float g_user_scale = 1.0f;
}  // namespace

void ui_font_set_user_scale(float scale) { g_user_scale = std::clamp(scale, 0.75f, 1.60f); }
float ui_font_user_scale() { return g_user_scale; }

float ui_text_height(float scale) { return kBasePx * scale * g_user_scale; }

float ui_text_width(const std::string &text, float scale) {
  const float eff = scale * g_user_scale;
  if (!g_ready) return static_cast<float>(text.size()) * 8.0f * eff;
  float w = 0;
  size_t i = 0;
  while (i < text.size()) {
    const uint32_t cp = next_cp(text, i);
    const Glyph *g = glyph_for(cp);
    w += g ? g->advance * eff : 8.0f * eff;
  }
  return w;
}

void ui_draw_text(SDL_Renderer *r, float dpi, float x, float y, float scale, Uint8 red, Uint8 g, Uint8 b,
                  const std::string &text) {
  if (text.empty()) return;
  const float eff = scale * g_user_scale;
  if (!g_ready || !g_atlas) {
    const float s = eff * dpi;
    SDL_SetRenderScale(r, s, s);
    SDL_SetRenderDrawColor(r, 0, 0, 0, 215);
    SDL_RenderDebugText(r, x / eff + 1.0f, y / eff + 1.0f, text.c_str());
    SDL_SetRenderDrawColor(r, red, g, b, 255);
    SDL_RenderDebugText(r, x / eff, y / eff, text.c_str());
    SDL_SetRenderScale(r, 1.0f, 1.0f);
    return;
  }

  auto draw_pass = [&](float ox, float oy, Uint8 cr, Uint8 cg, Uint8 cb, Uint8 ca) {
    SDL_SetTextureColorMod(g_atlas, cr, cg, cb);
    SDL_SetTextureAlphaMod(g_atlas, ca);
    float cx = (x + ox) * dpi;
    const float baseline = (y + oy) * dpi + (g_ascent * g_scale_px) * eff * dpi;
    size_t i = 0;
    while (i < text.size()) {
      const uint32_t cp = next_cp(text, i);
      const Glyph *gl = glyph_for(cp);
      if (!gl) continue;
      if (gl->w > 0 && gl->h > 0) {
        const SDL_FRect src{static_cast<float>(gl->x), static_cast<float>(gl->y), static_cast<float>(gl->w),
                            static_cast<float>(gl->h)};
        const SDL_FRect dst{cx + gl->xoff * eff * dpi, baseline + gl->yoff * eff * dpi,
                            static_cast<float>(gl->w) * eff * dpi, static_cast<float>(gl->h) * eff * dpi};
        SDL_RenderTexture(r, g_atlas, &src, &dst);
      }
      cx += gl->advance * eff * dpi;
    }
  };

  draw_pass(1.0f, 1.0f, 0, 0, 0, 200);
  draw_pass(0.0f, 0.0f, red, g, b, 255);
  SDL_SetTextureColorMod(g_atlas, 255, 255, 255);
  SDL_SetTextureAlphaMod(g_atlas, 255);
}

}  // namespace fpv
