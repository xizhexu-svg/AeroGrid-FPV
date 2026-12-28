// SPDX-License-Identifier: GPL-2.0-only
#include "ui_draw.h"

#include <algorithm>
#include <cmath>
#include <vector>

#include "ui_font.h"

namespace fpv {
namespace {

constexpr float kPi = 3.14159265358979323846f;

SDL_FColor to_fcolor(UiColor c) {
  return SDL_FColor{c.r / 255.0f, c.g / 255.0f, c.b / 255.0f, c.a / 255.0f};
}

void emit_fan(SDL_Renderer *r, const std::vector<SDL_Vertex> &verts) {
  if (verts.size() < 3) return;
  std::vector<int> idx;
  idx.reserve((verts.size() - 2) * 3);
  for (size_t i = 1; i + 1 < verts.size(); i++) {
    idx.push_back(0);
    idx.push_back(static_cast<int>(i));
    idx.push_back(static_cast<int>(i + 1));
  }
  SDL_RenderGeometry(r, nullptr, verts.data(), static_cast<int>(verts.size()), idx.data(),
                     static_cast<int>(idx.size()));
}

void add_arc(std::vector<SDL_FPoint> &pts, float cx, float cy, float radius, float a0, float a1, int steps) {
  for (int i = 0; i <= steps; i++) {
    const float t = a0 + (a1 - a0) * (static_cast<float>(i) / static_cast<float>(steps));
    pts.push_back(SDL_FPoint{cx + std::cos(t) * radius, cy + std::sin(t) * radius});
  }
}

std::vector<SDL_FPoint> round_rect_points(const SDL_FRect &rc, float radius, int steps) {
  const float rad = std::max(0.0f, std::min(radius, 0.5f * std::min(rc.w, rc.h)));
  std::vector<SDL_FPoint> pts;
  if (rad <= 0.5f) {
    pts.push_back({rc.x, rc.y});
    pts.push_back({rc.x + rc.w, rc.y});
    pts.push_back({rc.x + rc.w, rc.y + rc.h});
    pts.push_back({rc.x, rc.y + rc.h});
    return pts;
  }
  add_arc(pts, rc.x + rc.w - rad, rc.y + rad, rad, -0.5f * kPi, 0.0f, steps);
  add_arc(pts, rc.x + rc.w - rad, rc.y + rc.h - rad, rad, 0.0f, 0.5f * kPi, steps);
  add_arc(pts, rc.x + rad, rc.y + rc.h - rad, rad, 0.5f * kPi, kPi, steps);
  add_arc(pts, rc.x + rad, rc.y + rad, rad, kPi, 1.5f * kPi, steps);
  return pts;
}

}  // namespace

void ui_fill_rect(SDL_Renderer *r, float dpi, const SDL_FRect &rc, UiColor c) {
  SDL_SetRenderScale(r, dpi, dpi);
  SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_BLEND);
  SDL_SetRenderDrawColor(r, c.r, c.g, c.b, c.a);
  SDL_RenderFillRect(r, &rc);
  SDL_SetRenderScale(r, 1.0f, 1.0f);
}

void ui_fill_round_rect(SDL_Renderer *r, float dpi, const SDL_FRect &rc, float radius, UiColor c) {
  SDL_SetRenderScale(r, dpi, dpi);
  SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_BLEND);
  const auto pts = round_rect_points(rc, radius, 8);
  std::vector<SDL_Vertex> verts;
  verts.reserve(pts.size() + 1);
  const SDL_FColor fc = to_fcolor(c);
  verts.push_back(SDL_Vertex{{rc.x + rc.w * 0.5f, rc.y + rc.h * 0.5f}, fc, {0, 0}});
  for (const auto &p : pts) verts.push_back(SDL_Vertex{p, fc, {0, 0}});
  verts.push_back(SDL_Vertex{pts.front(), fc, {0, 0}});
  emit_fan(r, verts);

  // Soft fringe for anti-aliasing.
  UiColor fringe = c;
  fringe.a = static_cast<Uint8>(std::max(0, static_cast<int>(c.a) / 3));
  const SDL_FColor ff = to_fcolor(fringe);
  std::vector<SDL_Vertex> edge;
  const auto outer = round_rect_points(SDL_FRect{rc.x - 0.7f, rc.y - 0.7f, rc.w + 1.4f, rc.h + 1.4f},
                                       radius + 0.7f, 8);
  for (size_t i = 0; i < pts.size(); i++) {
    edge.push_back(SDL_Vertex{pts[i], fc, {0, 0}});
    edge.push_back(SDL_Vertex{outer[i], ff, {0, 0}});
  }
  edge.push_back(SDL_Vertex{pts.front(), fc, {0, 0}});
  edge.push_back(SDL_Vertex{outer.front(), ff, {0, 0}});
  std::vector<int> idx;
  for (int i = 0; i + 3 < static_cast<int>(edge.size()); i += 2) {
    idx.push_back(i);
    idx.push_back(i + 1);
    idx.push_back(i + 2);
    idx.push_back(i + 1);
    idx.push_back(i + 3);
    idx.push_back(i + 2);
  }
  if (!idx.empty()) {
    SDL_RenderGeometry(r, nullptr, edge.data(), static_cast<int>(edge.size()), idx.data(),
                       static_cast<int>(idx.size()));
  }
  SDL_SetRenderScale(r, 1.0f, 1.0f);
}

void ui_stroke_round_rect(SDL_Renderer *r, float dpi, const SDL_FRect &rc, float radius, float thickness,
                          UiColor c) {
  SDL_SetRenderScale(r, dpi, dpi);
  SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_BLEND);
  const float t = std::max(1.0f, thickness);
  const auto outer = round_rect_points(rc, radius, 8);
  const SDL_FRect inner_rc{rc.x + t, rc.y + t, std::max(0.0f, rc.w - 2.0f * t), std::max(0.0f, rc.h - 2.0f * t)};
  const auto inner = round_rect_points(inner_rc, std::max(0.0f, radius - t), 8);
  const SDL_FColor fc = to_fcolor(c);
  std::vector<SDL_Vertex> verts;
  const size_t n = std::min(outer.size(), inner.size());
  for (size_t i = 0; i < n; i++) {
    verts.push_back(SDL_Vertex{outer[i], fc, {0, 0}});
    verts.push_back(SDL_Vertex{inner[i], fc, {0, 0}});
  }
  if (!outer.empty() && !inner.empty()) {
    verts.push_back(SDL_Vertex{outer.front(), fc, {0, 0}});
    verts.push_back(SDL_Vertex{inner.front(), fc, {0, 0}});
  }
  std::vector<int> idx;
  for (int i = 0; i + 3 < static_cast<int>(verts.size()); i += 2) {
    idx.push_back(i);
    idx.push_back(i + 1);
    idx.push_back(i + 2);
    idx.push_back(i + 1);
    idx.push_back(i + 3);
    idx.push_back(i + 2);
  }
  if (!idx.empty()) {
    SDL_RenderGeometry(r, nullptr, verts.data(), static_cast<int>(verts.size()), idx.data(),
                       static_cast<int>(idx.size()));
  }
  SDL_SetRenderScale(r, 1.0f, 1.0f);
}

void ui_fill_circle(SDL_Renderer *r, float dpi, float cx, float cy, float radius, UiColor c) {
  ui_fill_round_rect(r, dpi, SDL_FRect{cx - radius, cy - radius, radius * 2.0f, radius * 2.0f}, radius, c);
}

void ui_fill_pill(SDL_Renderer *r, float dpi, const SDL_FRect &rc, UiColor c) {
  ui_fill_round_rect(r, dpi, rc, rc.h * 0.5f, c);
}

void ui_draw_toggle(SDL_Renderer *r, float dpi, const SDL_FRect &rc, bool on, bool hovered) {
  UiColor track = on ? kUiAccent : kUiButton;
  if (hovered) {
    track.r = static_cast<Uint8>(std::min(255, track.r + 12));
    track.g = static_cast<Uint8>(std::min(255, track.g + 12));
    track.b = static_cast<Uint8>(std::min(255, track.b + 12));
  }
  ui_fill_pill(r, dpi, rc, track);
  ui_stroke_round_rect(r, dpi, rc, rc.h * 0.5f, 1.0f, on ? kUiAccent : kUiBorder);
  const float knob = rc.h - 6.0f;
  const float kx = on ? (rc.x + rc.w - knob - 3.0f) : (rc.x + 3.0f);
  ui_fill_circle(r, dpi, kx + knob * 0.5f, rc.y + rc.h * 0.5f, knob * 0.5f, kUiText);
}

void ui_fill_overlay(SDL_Renderer *r, float dpi, int win_w, int win_h, UiColor c) {
  ui_fill_rect(r, dpi, SDL_FRect{0, 0, static_cast<float>(win_w), static_cast<float>(win_h)}, c);
}

void ui_draw_label(SDL_Renderer *r, float dpi, float x, float y, float scale, UiColor c, const std::string &text) {
  ui_draw_text(r, dpi, x, y, scale, c.r, c.g, c.b, text);
}

void ui_draw_label_centered(SDL_Renderer *r, float dpi, const SDL_FRect &rc, float scale, UiColor c,
                            const std::string &text) {
  const float tw = ui_text_width(text, scale);
  const float th = ui_text_height(scale);
  ui_draw_label(r, dpi, rc.x + (rc.w - tw) * 0.5f, rc.y + (rc.h - th) * 0.5f, scale, c, text);
}

}  // namespace fpv
