// SPDX-License-Identifier: GPL-2.0-only
#include "quad_hud.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "channels.h"
#include "hdz_osd.h"
#include "ui_draw.h"
#include "ui_font.h"

namespace fpv {
namespace {

bool point_in(float x, float y, const SDL_FRect &rc) {
  return x >= rc.x && x <= rc.x + rc.w && y >= rc.y && y <= rc.y + rc.h;
}

void draw_round_button(SDL_Renderer *r, float dpi, const SDL_FRect &rc, const std::string &label, bool active,
                       bool hovered, std::vector<QuadHitBox> *hits, QuadHudAction action, int arg0 = 0,
                       int arg1 = 0) {
  UiColor fill = active ? kUiAccent : kUiButton;
  if (hovered && !active) fill = UiColor{0x24, 0x2C, 0x3E, 255};
  ui_fill_round_rect(r, dpi, rc, 8.0f, fill);
  ui_stroke_round_rect(r, dpi, rc, 8.0f, 1.0f, active ? kUiAccent : kUiBorder);
  if (!label.empty()) ui_draw_label_centered(r, dpi, rc, kUiBodyScale, kUiText, label);
  if (hits && action != QuadHudAction::None) hits->push_back(QuadHitBox{rc, action, arg0, arg1});
}

int occupied_slot_for_mhz(const QuadHudContext &ctx, int mhz, int self_slot) {
  for (const auto &oc : ctx.occupied_channels) {
    if (oc.slot != self_slot && std::abs(oc.mhz - mhz) < 2) return oc.slot;
  }
  return -1;
}

struct UsbHealthRate {
  uint64_t prev_ms = 0;
  uint64_t prev_drops = 0;
  double usb_pct = 100.0;
  bool valid = false;
};

double update_usb_health_pct(int slot_idx, uint64_t now_ms, uint64_t bank_drops) {
  static UsbHealthRate s_rates[4]{};
  if (slot_idx < 0 || slot_idx >= 4) return 100.0;
  UsbHealthRate &rt = s_rates[slot_idx];
  if (!rt.valid || now_ms < rt.prev_ms || bank_drops < rt.prev_drops) {
    rt.prev_ms = now_ms;
    rt.prev_drops = bank_drops;
    rt.usb_pct = 100.0;
    rt.valid = true;
    return rt.usb_pct;
  }
  const uint64_t dt_ms = now_ms - rt.prev_ms;
  if (dt_ms >= 1000) {
    const double dt_s = static_cast<double>(dt_ms) / 1000.0;
    const double d_drops = static_cast<double>(bank_drops - rt.prev_drops);
    rt.usb_pct = std::clamp(100.0 * (1.0 - d_drops / (4882.8 * dt_s)), 0.0, 100.0);
    rt.prev_ms = now_ms;
    rt.prev_drops = bank_drops;
  }
  return rt.usb_pct;
}

}  // namespace

void render_quad_top_bar(SDL_Renderer *r, int win_w, float dpi, const QuadHudContext &ctx,
                         std::vector<QuadHitBox> *hits) {
  if (!ctx.hud_visible) return;
  ui_fill_rect(r, dpi, SDL_FRect{0, 0, static_cast<float>(win_w), 44.0f}, kUiCard);
  ui_fill_rect(r, dpi, SDL_FRect{0, 43.0f, static_cast<float>(win_w), 1.0f}, kUiBorder);

  ui_draw_label(r, dpi, 16.0f, 12.0f, kUiTitleScale, kUiText, "FPV-QuadRX");

  const bool warn = ctx.usb2_warning_count > 0 || ctx.bus_crowded;
  char cap[64];
  if (ctx.online_count <= 0) {
    std::snprintf(cap, sizeof(cap), "未检测到网卡");
  } else if (warn) {
    std::snprintf(cap, sizeof(cap), "在线 %d  ·  %s", ctx.online_count,
                  ctx.usb2_warning_count > 0 ? "USB2 降速" : "总线拥挤");
  } else {
    std::snprintf(cap, sizeof(cap), "在线 %d  ·  USB3", ctx.online_count);
  }
  const float cap_w = ui_text_width(cap, kUiTeleScale) + 22.0f;
  const SDL_FRect pill{16.0f + ui_text_width("FPV-QuadRX", kUiTitleScale) + 12.0f, 11.0f, cap_w, 22.0f};
  ui_fill_pill(r, dpi, pill, warn ? UiColor{0x3A, 0x2C, 0x10, 230} : UiColor{0x12, 0x2A, 0x1A, 230});
  ui_fill_circle(r, dpi, pill.x + 10.0f, pill.y + 11.0f, 4.0f, warn ? kUiAmber : kUiGreen);
  ui_draw_label(r, dpi, pill.x + 18.0f, pill.y + 4.0f, kUiTeleScale, warn ? kUiAmber : kUiGreen, cap);

  const float seg_w = 248.0f;
  const float seg_x = (static_cast<float>(win_w) - seg_w) * 0.5f;
  const SDL_FRect seg{seg_x, 8.0f, seg_w, 28.0f};
  ui_fill_pill(r, dpi, seg, kUiButton);
  ui_stroke_round_rect(r, dpi, seg, 14.0f, 1.0f, kUiBorder);
  const char *labels[4] = {"自动", "单屏", "双屏", "四屏"};
  const int values[4] = {0, 1, 2, 4};
  const bool active[4] = {ctx.layout_mode == LayoutMode::Auto, ctx.layout_mode == LayoutMode::One,
                          ctx.layout_mode == LayoutMode::Two, ctx.layout_mode == LayoutMode::Four};
  for (int i = 0; i < 4; i++) {
    const SDL_FRect cell{seg.x + 4.0f + static_cast<float>(i) * 60.0f, seg.y + 3.0f, 56.0f, 22.0f};
    if (active[i]) ui_fill_pill(r, dpi, cell, kUiAccent);
    ui_draw_label_centered(r, dpi, cell, kUiBodyScale, kUiText, labels[i]);
    if (hits) hits->push_back(QuadHitBox{cell, QuadHudAction::SetLayoutMode, values[i], 0});
  }

  float rx = static_cast<float>(win_w) - 16.0f;
  auto place = [&](float w, const char *lbl, bool on, QuadHudAction act) {
    rx -= w;
    const SDL_FRect rc{rx, 8.0f, w, 28.0f};
    draw_round_button(r, dpi, rc, lbl, on, point_in(ctx.mouse_x, ctx.mouse_y, rc), hits, act);
    rx -= 8.0f;
  };
  place(64.0f, "设置", ctx.settings_open, QuadHudAction::ToggleSettings);
  place(88.0f, "刷新网卡", false, QuadHudAction::RefreshUsb);
  place(64.0f, "频点", ctx.picker_open, QuadHudAction::TogglePicker);
}

void render_quad_toast(SDL_Renderer *r, int win_w, float dpi, const QuadHudContext &ctx, uint64_t now_ms) {
  if (ctx.global_toast.empty() || now_ms >= ctx.global_toast_until_ms) return;
  const float tw = std::min(static_cast<float>(win_w) - 40.0f,
                            std::max(240.0f, ui_text_width(ctx.global_toast, kUiBodyScale) + 28.0f));
  const SDL_FRect rc{(static_cast<float>(win_w) - tw) * 0.5f, 54.0f, tw, 30.0f};
  ui_fill_pill(r, dpi, rc, UiColor{0x14, 0x19, 0x23, 230});
  ui_stroke_round_rect(r, dpi, rc, 15.0f, 1.0f, kUiAccent);
  ui_draw_label_centered(r, dpi, rc, kUiBodyScale, kUiText, ctx.global_toast);
}

void render_empty_guide(SDL_Renderer *r, int win_w, int win_h, float dpi, const QuadHudContext &ctx) {
  const float top = ctx.hud_visible ? 44.0f : 0.0f;
  const float card_y = top + std::max(40.0f, (static_cast<float>(win_h) - top - 220.0f) * 0.35f);
  const SDL_FRect card{static_cast<float>(win_w) * 0.5f - 280.0f, card_y, 560.0f, 220.0f};
  ui_fill_round_rect(r, dpi, card, 10.0f, kUiFrost);
  ui_stroke_round_rect(r, dpi, card, 10.0f, 1.0f, kUiBorder);
  ui_draw_label_centered(r, dpi, SDL_FRect{card.x, card.y + 36.0f, card.w, 28.0f}, kUiTitleScale, kUiText,
                         "尚未检测到 WinUSB 网卡");
  ui_draw_label_centered(r, dpi, SDL_FRect{card.x + 24.0f, card.y + 84.0f, card.w - 48.0f, 24.0f}, kUiBodyScale,
                         kUiMuted, "请插入 RTL8812BU / RTL8822BU，并用 Zadig 切换到 WinUSB");
  ui_draw_label_centered(r, dpi, SDL_FRect{card.x + 24.0f, card.y + 112.0f, card.w - 48.0f, 24.0f}, kUiBodyScale,
                         kUiMuted, "插入后将按网卡数量自动切换单屏 / 双屏 / 四屏");
  ui_draw_label_centered(r, dpi, SDL_FRect{card.x + 24.0f, card.y + 148.0f, card.w - 48.0f, 24.0f}, kUiTeleScale,
                         kUiMuted, "可运行 scripts/check_usb_windows.ps1 检查端口速率");
}

void render_placeholder_card(SDL_Renderer *r, const PaneRect &pane, float dpi, bool selected,
                             const QuadHudContext &ctx) {
  const SDL_FRect &rc = pane.rect;
  ui_fill_round_rect(r, dpi, rc, 10.0f, kUiFrost);
  if (selected) {
    ui_stroke_round_rect(r, dpi, SDL_FRect{rc.x - 2.0f, rc.y - 2.0f, rc.w + 4.0f, rc.h + 4.0f}, 12.0f, 2.0f,
                         kUiAccent);
  } else {
    ui_stroke_round_rect(r, dpi, rc, 10.0f, 1.0f, kUiBorder);
  }
  ui_draw_label_centered(r, dpi, rc, kUiTitleScale, kUiMuted, "待扩展");
  ui_draw_label_centered(r, dpi, SDL_FRect{rc.x, rc.y + 28.0f, rc.w, 22.0f}, kUiBodyScale, kUiMuted,
                         "插入下一张网卡后自动占用此格");
  (void)ctx;
}

void render_slot_overlay(SDL_Renderer *r, const PaneRect &pane, float dpi, const ReceiverSlot &slot,
                         bool selected, bool hud_visible, int total_usb_found, uint64_t now_ms,
                         std::vector<QuadHitBox> *hits, const QuadHudContext *ctx) {
  const SDL_FRect &rc = pane.rect;
  const auto &cfg = slot.config();
  const auto &st = slot.status();
  const bool is_hdz = cfg.kind_enum() == kp::Kind::Hdz;
  const float mouse_x = ctx ? ctx->mouse_x : -1.0f;
  const float mouse_y = ctx ? ctx->mouse_y : -1.0f;
  const bool hovered = point_in(mouse_x, mouse_y, rc);
  const bool locked = slot.is_open() && st.watch_locked && slot.has_fresh_frame();

  if (!locked) {
    ui_fill_round_rect(r, dpi, rc, 10.0f, kUiFrost);
    std::string title;
    std::string hint;
    if (!slot.is_bound()) {
      title = "等待网卡";
      hint = total_usb_found == 0 ? "请插入 WinUSB RTL88x2 网卡" : "正在分配空闲网卡";
      const std::string err = slot.open_error();
      if (!err.empty()) hint = err;
    } else if (slot.is_opening()) {
      title = "正在打开网卡";
      hint = "通道 " + std::to_string(slot.index() + 1);
    } else {
      title = "未锁定";
      hint = cfg.ch_name + "  " + std::to_string(static_cast<int>(cfg.mhz + 0.5)) + " MHz";
    }
    ui_draw_label_centered(r, dpi, SDL_FRect{rc.x, rc.y + rc.h * 0.5f - 22.0f, rc.w, 24.0f}, kUiTitleScale, kUiText,
                           title);
    ui_draw_label_centered(r, dpi, SDL_FRect{rc.x + 16.0f, rc.y + rc.h * 0.5f + 6.0f, rc.w - 32.0f, 20.0f},
                           kUiBodyScale, kUiMuted, hint);
  }

  if (selected) {
    ui_stroke_round_rect(r, dpi, SDL_FRect{rc.x - 2.0f, rc.y - 2.0f, rc.w + 4.0f, rc.h + 4.0f}, 12.0f, 2.0f,
                         kUiAccent);
  } else {
    ui_stroke_round_rect(r, dpi, rc, 10.0f, 1.0f, kUiBorder);
  }

  if (!hud_visible) return;

  char left[80];
  std::snprintf(left, sizeof(left), "CH%d  %s  %.0f  %s", slot.index() + 1, cfg.ch_name.c_str(), cfg.mhz,
                is_hdz ? "HDZero" : "模拟");
  const float lw = ui_text_width(left, kUiTeleScale) + 20.0f;
  const SDL_FRect left_pill{rc.x + 10.0f, rc.y + 10.0f, lw, 24.0f};
  ui_fill_pill(r, dpi, left_pill, UiColor{0x0B, 0x0E, 0x14, 190});
  ui_draw_label_centered(r, dpi, left_pill, kUiTeleScale, kUiText, left);
  if (hits) hits->push_back(QuadHitBox{left_pill, QuadHudAction::OpenSlotPicker, slot.index(), 0});

  if (locked) {
    char right[64];
    if (is_hdz) {
      std::snprintf(right, sizeof(right), "%.0f FPS  EVM %.1f", st.watch_fps, st.evm_db);
    } else {
      std::snprintf(right, sizeof(right), "%.0f FPS", st.watch_fps);
    }
    const float rw = ui_text_width(right, kUiTeleScale) + 28.0f;
    const SDL_FRect right_pill{rc.x + rc.w - rw - 10.0f, rc.y + 10.0f, rw, 24.0f};
    ui_fill_pill(r, dpi, right_pill, UiColor{0x0B, 0x0E, 0x14, 190});
    ui_fill_circle(r, dpi, right_pill.x + 10.0f, right_pill.y + 12.0f, 4.0f, kUiGreen);
    ui_draw_label(r, dpi, right_pill.x + 18.0f, right_pill.y + 5.0f, kUiTeleScale, kUiText, right);

    float bx = rc.x + rc.w - 10.0f;
    if (!st.usb3 || !slot.bound_superspeed()) {
      const SDL_FRect usb2{bx - 52.0f, rc.y + 40.0f, 52.0f, 20.0f};
      ui_fill_pill(r, dpi, usb2, UiColor{0x3A, 0x2C, 0x10, 220});
      ui_draw_label_centered(r, dpi, usb2, kUiTeleScale, kUiAmber, "USB2");
      bx = usb2.x - 6.0f;
    }
    const double usb_pct = update_usb_health_pct(slot.index(), now_ms, st.bank_drops);
    if (usb_pct < 99.5) {
      char ubuf[32];
      std::snprintf(ubuf, sizeof(ubuf), "USB %.1f%%", usb_pct);
      const float uw = ui_text_width(ubuf, kUiTeleScale) + 16.0f;
      const SDL_FRect ub{bx - uw, rc.y + 40.0f, uw, 20.0f};
      const bool critical = usb_pct < 97.0;
      ui_fill_pill(r, dpi, ub, critical ? UiColor{0x3A, 0x16, 0x16, 220} : UiColor{0x3A, 0x2C, 0x10, 220});
      ui_draw_label_centered(r, dpi, ub, kUiTeleScale, critical ? kUiRed : kUiAmber, ubuf);
      bx = ub.x - 6.0f;
    }
    if (st.watch_dropped > 0) {
      char drop[32];
      std::snprintf(drop, sizeof(drop), "掉帧 %llu", static_cast<unsigned long long>(st.watch_dropped));
      const float dw = ui_text_width(drop, kUiTeleScale) + 16.0f;
      const SDL_FRect db{bx - dw, rc.y + 40.0f, dw, 20.0f};
      ui_fill_pill(r, dpi, db, UiColor{0x3A, 0x16, 0x16, 220});
      ui_draw_label_centered(r, dpi, db, kUiTeleScale, kUiRed, drop);
    }
  }

  if (is_hdz && locked) {
    std::string osd_line = osd_hud_line(slot.osd());
    if (osd_line.empty() && (st.link_packets > 0 || !st.link_fc.empty() || st.link_cols > 0)) {
      char fallback[96];
      std::snprintf(fallback, sizeof(fallback), "OSD %dx%d  %s  %llu/%llu", st.link_cols, st.link_rows,
                    st.link_fc.empty() ? "--" : st.link_fc.c_str(),
                    static_cast<unsigned long long>(st.link_packets),
                    static_cast<unsigned long long>(st.link_bad));
      osd_line = fallback;
    }
    if (!osd_line.empty()) {
      const float ow = std::min(rc.w - 20.0f, ui_text_width(osd_line, kUiTeleScale) + 20.0f);
      const SDL_FRect ob{rc.x + 10.0f, rc.y + rc.h - 70.0f, ow, 20.0f};
      ui_fill_pill(r, dpi, ob, UiColor{0x0B, 0x0E, 0x14, 190});
      ui_draw_label_centered(r, dpi, ob, kUiTeleScale, kUiText, osd_line);
    }
  }

  float left_badge_x = rc.x + 10.0f;
  if (slot.dvr_recording()) {
    const int sec = static_cast<int>(slot.dvr_elapsed_s());
    char rbuf[32];
    std::snprintf(rbuf, sizeof(rbuf), "REC %02d:%02d", sec / 60, sec % 60);
    const SDL_FRect rec{left_badge_x, rc.y + 40.0f, 78.0f, 20.0f};
    ui_fill_pill(r, dpi, rec, UiColor{0x3A, 0x16, 0x16, 220});
    const bool blink = ((now_ms / 500) % 2) == 0;
    ui_fill_circle(r, dpi, rec.x + 10.0f, rec.y + 10.0f, 3.5f, blink ? kUiRed : UiColor{0x80, 0x28, 0x28, 255});
    ui_draw_label(r, dpi, rec.x + 18.0f, rec.y + 3.0f, kUiTeleScale, kUiText, rbuf);
    left_badge_x = rec.x + rec.w + 6.0f;
  }
  if (slot.local_stream_active()) {
    const SDL_FRect live{left_badge_x, rc.y + 40.0f, 54.0f, 20.0f};
    ui_fill_pill(r, dpi, live, UiColor{0x12, 0x36, 0x1F, 220});
    ui_fill_circle(r, dpi, live.x + 10.0f, live.y + 10.0f, 3.5f, kUiGreen);
    ui_draw_label(r, dpi, live.x + 18.0f, live.y + 3.0f, kUiTeleScale, kUiText, "LIVE");
  }

  const std::string toast = slot.last_toast();
  if (!toast.empty() && now_ms < slot.last_toast_ms()) {
    const float tw = std::min(rc.w - 24.0f, ui_text_width(toast, kUiTeleScale) + 20.0f);
    const SDL_FRect tb{rc.x + (rc.w - tw) * 0.5f, rc.y + 40.0f, tw, 22.0f};
    ui_fill_pill(r, dpi, tb, UiColor{0x14, 0x19, 0x23, 220});
    ui_draw_label_centered(r, dpi, tb, kUiTeleScale, kUiText, toast);
  }

  if (hovered && slot.is_bound()) {
    const float bar_w = std::min(rc.w - 20.0f, 340.0f);
    const SDL_FRect bar{rc.x + (rc.w - bar_w) * 0.5f, rc.y + rc.h - 42.0f, bar_w, 32.0f};
    ui_fill_round_rect(r, dpi, bar, 10.0f, UiColor{0x0B, 0x0E, 0x14, 210});
    const char *acts[5] = {"放大", "录像", "截图", "诊断", "扫频"};
    const QuadHudAction ha[5] = {QuadHudAction::SlotZoom, QuadHudAction::SlotRecord, QuadHudAction::SlotSnapshot,
                                 QuadHudAction::SlotDiag, QuadHudAction::SlotScan};
    const float bw = (bar_w - 16.0f) / 5.0f;
    for (int i = 0; i < 5; i++) {
      const SDL_FRect b{bar.x + 8.0f + static_cast<float>(i) * bw, bar.y + 4.0f, bw - 4.0f, 24.0f};
      const bool hov = point_in(mouse_x, mouse_y, b);
      if (hov) ui_fill_round_rect(r, dpi, b, 8.0f, kUiButton);
      ui_draw_label_centered(r, dpi, b, kUiTeleScale, kUiText, acts[i]);
      if (hits) hits->push_back(QuadHitBox{b, ha[i], slot.index(), 0});
    }
  }
}

void render_quad_channel_picker(SDL_Renderer *r, int win_w, int win_h, float dpi, const ReceiverSlot &slot,
                                const QuadHudContext &ctx, std::vector<QuadHitBox> *hits) {
  const float pw = std::min(static_cast<float>(win_w) - 32.0f, 820.0f);
  const float ph = std::min(static_cast<float>(win_h) - 44.0f, 570.0f);
  const float px = (static_cast<float>(win_w) - pw) * 0.5f;
  const float py = (static_cast<float>(win_h) - ph) * 0.5f;

  ui_fill_overlay(r, dpi, win_w, win_h, UiColor{0x0B, 0x0E, 0x14, 180});
  if (hits) {
    hits->push_back(QuadHitBox{{0.0f, 0.0f, static_cast<float>(win_w), static_cast<float>(win_h)},
                               QuadHudAction::ClosePicker, 0, 0});
  }
  const SDL_FRect panel{px, py, pw, ph};
  ui_fill_round_rect(r, dpi, panel, 12.0f, kUiCard);
  ui_stroke_round_rect(r, dpi, panel, 12.0f, 1.0f, kUiBorder);
  if (hits) hits->push_back(QuadHitBox{panel, QuadHudAction::None, 0, 0});

  char title[64];
  std::snprintf(title, sizeof(title), "通道 %d  ·  5.8 GHz 频点", slot.index() + 1);
  ui_draw_label(r, dpi, px + 18.0f, py + 15.0f, kUiTitleScale, kUiText, title);

  const bool is_hdz = slot.config().kind_enum() == kp::Kind::Hdz;
  const SDL_FRect btn_cls{px + pw - 86.0f, py + 12.0f, 68.0f, 28.0f};
  const SDL_FRect btn_scan{btn_cls.x - 92.0f, py + 12.0f, 84.0f, 28.0f};
  const SDL_FRect btn_hdz{btn_scan.x - 86.0f, py + 12.0f, 78.0f, 28.0f};
  const SDL_FRect btn_ana{btn_hdz.x - 76.0f, py + 12.0f, 68.0f, 28.0f};
  draw_round_button(r, dpi, btn_ana, "模拟", !is_hdz, point_in(ctx.mouse_x, ctx.mouse_y, btn_ana), hits,
                    QuadHudAction::SetKindAnalog);
  draw_round_button(r, dpi, btn_hdz, "HDZero", is_hdz, point_in(ctx.mouse_x, ctx.mouse_y, btn_hdz), hits,
                    QuadHudAction::SetKindHdz);
  draw_round_button(r, dpi, btn_scan, "全频扫频", false, point_in(ctx.mouse_x, ctx.mouse_y, btn_scan), hits,
                    QuadHudAction::SlotScan, slot.index(), 0);
  draw_round_button(r, dpi, btn_cls, "关闭", false, point_in(ctx.mouse_x, ctx.mouse_y, btn_cls), hits,
                    QuadHudAction::ClosePicker);

  // Precompute grid geometry so we know if a channel button is hovered (to preview it on the spectrum).
  const SDL_FRect spec_rc{px + 16.0f, py + 50.0f, pw - 32.0f, 144.0f};
  const float grid_x = px + 96.0f;
  const float grid_y = spec_rc.y + spec_rc.h + 12.0f;
  const float grid_w = pw - 114.0f;
  const float grid_h = (py + ph - 14.0f) - grid_y;
  const float cell_w = (grid_w - 7.0f * 8.0f) / 8.0f;
  const float cell_h = (grid_h - 5.0f * 8.0f) / 6.0f;
  const double active_mhz = slot.config().mhz;

  int hover_cell_mhz = -1;
  for (int b = 0; b < static_cast<int>(kBands.size()); b++) {
    const float ry = grid_y + static_cast<float>(b) * (cell_h + 8.0f);
    for (int c = 0; c < 8; c++) {
      const float cx = grid_x + static_cast<float>(c) * (cell_w + 8.0f);
      const SDL_FRect cell{cx, ry, cell_w, cell_h};
      if (point_in(ctx.mouse_x, ctx.mouse_y, cell)) {
        hover_cell_mhz = kBands[b].mhz[c];
        break;
      }
    }
    if (hover_cell_mhz >= 0) break;
  }

  // Spectrum snapshot & display mode.
  FpvSpectrumSnapshot snap;
  const bool has_spec = slot.spectrum_snapshot(snap);
  const bool local_zoom = ctx.spectrum_local_zoom && has_spec && !snap.local_db.empty() && snap.fs_mhz > 1.0;

  ui_fill_round_rect(r, dpi, spec_rc, 10.0f, kUiCanvas);
  ui_stroke_round_rect(r, dpi, spec_rc, 10.0f, 1.0f, kUiBorder);

  // Spectrum header telemetry + zoom toggle.
  const SDL_FRect btn_zoom{spec_rc.x + spec_rc.w - 102.0f, spec_rc.y + 6.0f, 92.0f, 22.0f};
  draw_round_button(r, dpi, btn_zoom, ctx.spectrum_local_zoom ? "±20M 实时" : "全频段",
                    ctx.spectrum_local_zoom, point_in(ctx.mouse_x, ctx.mouse_y, btn_zoom), hits,
                    QuadHudAction::ToggleSpectrumZoom);

  char tele[128];
  if (has_spec) {
    const float snr = snap.peak_db - snap.noise_floor_db;
    std::snprintf(tele, sizeof(tele), "中心 %.0f MHz  ·  峰值 %.0f dB  ·  底噪 %.0f dB  ·  SNR %+.0f dB",
                  snap.center_mhz, snap.peak_db, snap.noise_floor_db, snr);
  } else {
    std::snprintf(tele, sizeof(tele), "等待接收数据... 点击「全频扫频」扫描 5.8G 全频段");
  }
  ui_draw_label(r, dpi, spec_rc.x + 12.0f, spec_rc.y + 9.0f, kUiTeleScale, has_spec ? kUiText : kUiMuted, tele);

  const SDL_FRect plot_rc{spec_rc.x + 42.0f, spec_rc.y + 32.0f, spec_rc.w - 54.0f, spec_rc.h - 52.0f};
  const float x_lo_mhz = local_zoom ? static_cast<float>(snap.center_mhz - snap.fs_mhz * 0.5)
                                    : static_cast<float>(FpvSpectrumSnapshot::kBandMinMhz);
  const float x_hi_mhz = local_zoom ? static_cast<float>(snap.center_mhz + snap.fs_mhz * 0.5)
                                    : static_cast<float>(FpvSpectrumSnapshot::kBandMaxMhz);
  const float x_span = std::max(1.0f, x_hi_mhz - x_lo_mhz);

  float db_min = -70.0f;
  float db_max = -15.0f;
  if (has_spec) {
    db_min = std::clamp(std::floor((snap.noise_floor_db - 6.0f) / 10.0f) * 10.0f, -90.0f, -50.0f);
    db_max = std::clamp(std::ceil((snap.peak_db + 6.0f) / 10.0f) * 10.0f, -25.0f, 5.0f);
    if (db_max - db_min < 30.0f) db_max = db_min + 30.0f;
  }
  const auto mhz_to_x = [&](double mhz) {
    return plot_rc.x + static_cast<float>((mhz - x_lo_mhz) / x_span) * plot_rc.w;
  };
  const auto db_to_y = [&](float db) {
    const float t = std::clamp((db - db_min) / (db_max - db_min), 0.0f, 1.0f);
    return plot_rc.y + plot_rc.h * (1.0f - t);
  };

  // Horizontal dB grid lines.
  SDL_SetRenderDrawColor(r, 0x25, 0x2E, 0x42, 160);
  for (int i = 0; i <= 3; ++i) {
    const float frac = static_cast<float>(i) / 3.0f;
    const float dbv = db_max - frac * (db_max - db_min);
    const float gy = plot_rc.y + frac * plot_rc.h;
    SDL_RenderLine(r, plot_rc.x * dpi, gy * dpi, (plot_rc.x + plot_rc.w) * dpi, gy * dpi);
    char dlbl[16];
    std::snprintf(dlbl, sizeof(dlbl), "%.0f", dbv);
    ui_draw_label(r, dpi, spec_rc.x + 8.0f, gy - 7.0f, 0.68f, kUiMuted, dlbl);
  }
  ui_stroke_round_rect(r, dpi, plot_rc, 4.0f, 1.0f, UiColor{0x25, 0x2E, 0x42, 180});

  // Translucent bandwidth overlays behind curve.
  const float half_bw = is_hdz ? 13.5f : 5.0f;
  auto draw_bw_band = [&](double center, float half_w, UiColor fill_c, UiColor line_c, const char *tag) {
    const double lo = std::max<double>(x_lo_mhz, center - half_w);
    const double hi = std::min<double>(x_hi_mhz, center + half_w);
    if (hi > lo) {
      const float bx0 = mhz_to_x(lo);
      const float bx1 = mhz_to_x(hi);
      ui_fill_rect(r, dpi, SDL_FRect{bx0, plot_rc.y, std::max(1.0f, bx1 - bx0), plot_rc.h}, fill_c);
    }
    if (center >= x_lo_mhz && center <= x_hi_mhz) {
      const float lx = mhz_to_x(center);
      SDL_SetRenderDrawColor(r, line_c.r, line_c.g, line_c.b, line_c.a);
      SDL_RenderLine(r, lx * dpi, plot_rc.y * dpi, lx * dpi, (plot_rc.y + plot_rc.h) * dpi);
      if (tag && tag[0]) {
        const float tw = ui_text_width(tag, 0.62f) + 6.0f;
        const float tx = std::clamp(lx - tw * 0.5f, plot_rc.x + 2.0f, plot_rc.x + plot_rc.w - tw - 2.0f);
        ui_fill_rect(r, dpi, SDL_FRect{tx, plot_rc.y + 2.0f, tw, 13.0f}, UiColor{line_c.r, line_c.g, line_c.b, 200});
        ui_draw_label(r, dpi, tx + 3.0f, plot_rc.y + 2.0f, 0.60f, kUiCanvas, tag);
      }
    }
  };

  // Other occupied slots (amber ticks).
  for (const auto &oc : ctx.occupied_channels) {
    if (oc.slot == slot.index()) continue;
    char obuf[8];
    std::snprintf(obuf, sizeof(obuf), "CH%d", oc.slot + 1);
    draw_bw_band(static_cast<double>(oc.mhz), 2.5f, UiColor{0xD2, 0x99, 0x22, 24},
                 UiColor{0xD2, 0x99, 0x22, 210}, obuf);
  }

  // Hovered channel button preview (amber band).
  if (hover_cell_mhz >= 0 && std::fabs(static_cast<double>(hover_cell_mhz) - active_mhz) > 1.0) {
    const ChannelRef href = nearest_channel_ref(static_cast<double>(hover_cell_mhz));
    draw_bw_band(static_cast<double>(hover_cell_mhz), half_bw, UiColor{0xD2, 0x99, 0x22, 34},
                 UiColor{0xD2, 0x99, 0x22, 220}, href.name().c_str());
  }

  // Active channel band.
  {
    const ChannelRef aref = nearest_channel_ref(active_mhz);
    draw_bw_band(active_mhz, half_bw, UiColor{0x2F, 0x81, 0xF7, 42},
                 UiColor{0x2F, 0x81, 0xF7, 235}, aref.name().c_str());
  }

  // Spectrum bars + crisp top polyline.
  if (has_spec) {
    const float base_y = plot_rc.y + plot_rc.h;
    if (local_zoom) {
      const size_t n = snap.local_db.size();
      const float step_w = plot_rc.w / static_cast<float>(n);
      float prev_x = 0.0f, prev_y = 0.0f;
      for (size_t i = 0; i < n; ++i) {
        const float bx = plot_rc.x + static_cast<float>(i) * step_w;
        const float by = db_to_y(snap.local_db[i]);
        if (base_y > by) {
          ui_fill_rect(r, dpi, SDL_FRect{bx, by, std::max(1.0f, step_w), base_y - by},
                       UiColor{0x38, 0xB6, 0xFF, 110});
        }
        const float cxp = bx + step_w * 0.5f;
        if (i > 0) {
          SDL_SetRenderDrawColor(r, 0x56, 0xD4, 0xFF, 255);
          SDL_RenderLine(r, prev_x * dpi, prev_y * dpi, cxp * dpi, by * dpi);
        }
        prev_x = cxp;
        prev_y = by;
      }
    } else {
      const float step_w = plot_rc.w / static_cast<float>(FpvSpectrumSnapshot::kBandBins);
      bool have_prev = false;
      float prev_x = 0.0f, prev_y = 0.0f;
      uint8_t prev_tag = 0;
      for (int i = 0; i < FpvSpectrumSnapshot::kBandBins; ++i) {
        const uint8_t tag = snap.band_valid[i];
        if (tag == 0) {
          have_prev = false;
          continue;
        }
        const float bx = plot_rc.x + static_cast<float>(i) * step_w;
        const float by = db_to_y(snap.band_db[i]);
        if (base_y > by) {
          const UiColor fc = (tag == 2) ? UiColor{0x38, 0xB6, 0xFF, 125} : UiColor{0x44, 0x62, 0x86, 120};
          ui_fill_rect(r, dpi, SDL_FRect{bx, by, std::max(1.0f, step_w + 0.35f), base_y - by}, fc);
        }
        const float cxp = bx + step_w * 0.5f;
        if (have_prev && prev_tag == tag) {
          if (tag == 2) SDL_SetRenderDrawColor(r, 0x56, 0xD4, 0xFF, 255);
          else SDL_SetRenderDrawColor(r, 0x7A, 0x9E, 0xC4, 220);
          SDL_RenderLine(r, prev_x * dpi, prev_y * dpi, cxp * dpi, by * dpi);
        }
        prev_x = cxp;
        prev_y = by;
        prev_tag = tag;
        have_prev = true;
      }
    }
  }

  // Discovered pilots (green dots & labels).
  for (const auto &p : slot.pilots()) {
    const double pmhz = p.hz / 1e6;
    if (pmhz < x_lo_mhz || pmhz > x_hi_mhz) continue;
    const float pxp = mhz_to_x(pmhz);
    float pyp = plot_rc.y + plot_rc.h * 0.35f;
    if (has_spec) {
      const int idx = std::clamp(static_cast<int>(std::llround(pmhz)) - FpvSpectrumSnapshot::kBandMinMhz,
                                 0, FpvSpectrumSnapshot::kBandBins - 1);
      if (snap.band_valid[idx] != 0) pyp = std::max(plot_rc.y + 8.0f, db_to_y(snap.band_db[idx]) - 4.0f);
    }
    ui_fill_circle(r, dpi, pxp, pyp, 3.5f, kUiGreen);
    const std::string plbl = p.name.empty() ? (p.kind == kp::Kind::Hdz ? "HDZ" : "ANA")
                                            : (p.name + (p.kind == kp::Kind::Hdz ? " HDZ" : ""));
    const float tw = ui_text_width(plbl, 0.58f);
    const float tx = std::clamp(pxp - tw * 0.5f, plot_rc.x + 2.0f, plot_rc.x + plot_rc.w - tw - 2.0f);
    ui_draw_label(r, dpi, tx, std::max(plot_rc.y + 15.0f, pyp - 15.0f), 0.58f, kUiGreen, plbl);
  }

  // Frequency axis ticks.
  const float tick_y = plot_rc.y + plot_rc.h + 3.0f;
  if (local_zoom) {
    const int offs[5] = {-20, -10, 0, 10, 20};
    for (int i = 0; i < 5; ++i) {
      const double f = snap.center_mhz + static_cast<double>(offs[i]);
      if (f < x_lo_mhz - 0.5 || f > x_hi_mhz + 0.5) continue;
      const float tx = mhz_to_x(f);
      char tbuf[16];
      if (offs[i] == 0) std::snprintf(tbuf, sizeof(tbuf), "%.0f", f);
      else std::snprintf(tbuf, sizeof(tbuf), "%+dM", offs[i]);
      const float tw = ui_text_width(tbuf, 0.65f);
      ui_draw_label(r, dpi, std::clamp(tx - tw * 0.5f, plot_rc.x, plot_rc.x + plot_rc.w - tw), tick_y, 0.65f,
                    kUiMuted, tbuf);
    }
  } else {
    const int freqs[6] = {5400, 5500, 5600, 5700, 5800, 5900};
    for (int f : freqs) {
      const float tx = mhz_to_x(static_cast<double>(f));
      char tbuf[16];
      std::snprintf(tbuf, sizeof(tbuf), "%d", f);
      const float tw = ui_text_width(tbuf, 0.65f);
      ui_draw_label(r, dpi, tx - tw * 0.5f, tick_y, 0.65f, kUiMuted, tbuf);
    }
  }

  // Interactive hover crosshair + click-to-tune hitbox.
  if (point_in(ctx.mouse_x, ctx.mouse_y, plot_rc)) {
    const double frac = std::clamp((ctx.mouse_x - plot_rc.x) / plot_rc.w, 0.0f, 1.0f);
    const double hover_mhz = x_lo_mhz + frac * x_span;
    const ChannelRef near = nearest_channel_ref(hover_mhz);
    const int near_mhz = static_cast<int>(std::lround(near.mhz()));
    SDL_SetRenderDrawColor(r, 0xF0, 0xF6, 0xFC, 150);
    SDL_RenderLine(r, ctx.mouse_x * dpi, plot_rc.y * dpi, ctx.mouse_x * dpi, (plot_rc.y + plot_rc.h) * dpi);
    char hbuf[40];
    std::snprintf(hbuf, sizeof(hbuf), "%.0f MHz (%s)", hover_mhz, near.name().c_str());
    const float hw = ui_text_width(hbuf, 0.65f) + 12.0f;
    const float hx = std::clamp(ctx.mouse_x - hw * 0.5f, plot_rc.x + 2.0f, plot_rc.x + plot_rc.w - hw - 2.0f);
    const SDL_FRect hr{hx, plot_rc.y + plot_rc.h - 20.0f, hw, 17.0f};
    ui_fill_pill(r, dpi, hr, UiColor{0x14, 0x19, 0x23, 230});
    ui_draw_label_centered(r, dpi, hr, 0.65f, kUiText, hbuf);
    if (hits) hits->push_back(QuadHitBox{plot_rc, QuadHudAction::TuneSpectrumMhz, near_mhz, 0});
  }

  // 6x8 Channel Grid.
  for (int b = 0; b < static_cast<int>(kBands.size()); b++) {
    const float ry = grid_y + static_cast<float>(b) * (cell_h + 8.0f);
    char blbl[32];
    const char *cn = kBands[b].label;
    if (kBands[b].code == 'R') cn = "竞速";
    else if (kBands[b].code == 'F') cn = "Fatshark";
    else if (kBands[b].code == 'E') cn = "E波段";
    else if (kBands[b].code == 'B') cn = "B波段";
    else if (kBands[b].code == 'A') cn = "A波段";
    else if (kBands[b].code == 'L') cn = "低频";
    std::snprintf(blbl, sizeof(blbl), "%c %s", kBands[b].code, cn);
    ui_draw_label(r, dpi, px + 14.0f, ry + cell_h * 0.5f - 8.0f, kUiBodyScale, kUiMuted, blbl);

    for (int c = 0; c < 8; c++) {
      const float cx = grid_x + static_cast<float>(c) * (cell_w + 8.0f);
      const SDL_FRect cell{cx, ry, cell_w, cell_h};
      const int mhz = kBands[b].mhz[c];
      const bool selected = std::fabs(active_mhz - mhz) < 1.5;
      const bool hov = point_in(ctx.mouse_x, ctx.mouse_y, cell);
      ui_fill_round_rect(r, dpi, cell, 8.0f, selected ? kUiAccent : (hov ? UiColor{0x24, 0x2C, 0x3E, 255} : kUiButton));
      ui_stroke_round_rect(r, dpi, cell, 8.0f, 1.0f, selected ? kUiAccent : kUiBorder);
      if (hits) hits->push_back(QuadHitBox{cell, QuadHudAction::SelectChannel, b, c});

      char l1[16], l2[16];
      std::snprintf(l1, sizeof(l1), "%c%d", kBands[b].code, c + 1);
      std::snprintf(l2, sizeof(l2), "%d", mhz);
      ui_draw_label_centered(r, dpi, SDL_FRect{cx, ry + 5.0f, cell_w, 18.0f}, kUiBodyScale, kUiText, l1);
      ui_draw_label_centered(r, dpi, SDL_FRect{cx, ry + cell_h - 23.0f, cell_w, 16.0f}, kUiTeleScale, kUiMuted, l2);

      // Tiny bottom signal-strength bar from band spectrum.
      if (has_spec) {
        const int idx = std::clamp(mhz - FpvSpectrumSnapshot::kBandMinMhz, 0, FpvSpectrumSnapshot::kBandBins - 1);
        if (snap.band_valid[idx] != 0) {
          const float snr = snap.band_db[idx] - snap.noise_floor_db;
          if (snr > 5.0f) {
            const float norm = std::clamp((snr - 5.0f) / 30.0f, 0.08f, 1.0f);
            const float bw = (cell_w - 12.0f) * norm;
            const UiColor bc = (snr > 15.0f) ? kUiGreen : kUiAmber;
            ui_fill_rect(r, dpi, SDL_FRect{cx + 6.0f, ry + cell_h - 5.0f, bw, 3.0f}, bc);
          }
        }
      }

      const int occ = occupied_slot_for_mhz(ctx, mhz, slot.index());
      if (occ >= 0) {
        char badge[8];
        std::snprintf(badge, sizeof(badge), "CH%d", occ + 1);
        const SDL_FRect br{cx + cell_w - 30.0f, ry + 4.0f, 26.0f, 14.0f};
        ui_fill_pill(r, dpi, br, kUiAmber);
        ui_draw_label_centered(r, dpi, br, 0.62f, kUiCanvas, badge);
      }
    }
  }
}

}  // namespace fpv
