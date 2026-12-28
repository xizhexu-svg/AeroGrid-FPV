// SPDX-License-Identifier: GPL-2.0-only
#include "quad_settings_ui.h"

#include <algorithm>
#include <cstdio>

#include "auto_record_controller.h"
#include "recorder.h"
#include "ui_draw.h"
#include "ui_font.h"

namespace fpv {
namespace {

bool point_in(float x, float y, const SDL_FRect &rc) {
  return x >= rc.x && x <= rc.x + rc.w && y >= rc.y && y <= rc.y + rc.h;
}

SDL_FRect panel_rect(int win_w, int win_h) {
  const float pw = std::min(static_cast<float>(win_w) - 40.0f, 900.0f);
  const float ph = std::min(static_cast<float>(win_h) - 40.0f, 640.0f);
  return {(static_cast<float>(win_w) - pw) * 0.5f, (static_cast<float>(win_h) - ph) * 0.5f, pw, ph};
}

void draw_btn(SDL_Renderer *r, float dpi, const SDL_FRect &rc, const std::string &label, bool active, bool hovered) {
  UiColor fill = active ? kUiAccent : kUiButton;
  if (hovered && !active) fill = UiColor{0x24, 0x2C, 0x3E, 255};
  ui_fill_round_rect(r, dpi, rc, 8.0f, fill);
  ui_stroke_round_rect(r, dpi, rc, 8.0f, 1.0f, active ? kUiAccent : kUiBorder);
  ui_draw_label_centered(r, dpi, rc, kUiBodyScale, kUiText, label);
}

}  // namespace

void refresh_ffmpeg_status(SettingsUiState &st, const QuadConfig &cfg) {
  set_ffmpeg_path_override(cfg.ffmpeg_path);
  set_ffmpeg_codec_override(cfg.ffmpeg_codec);
  const std::string ff = find_ffmpeg();
  st.ffmpeg_status = ff.empty() ? "未检测到 ffmpeg，录像/诊断 MP4 不可用" : ("已找到 ffmpeg: " + ff);
}

bool handle_settings_click(SettingsUiState &st, QuadConfig &cfg, float mx, float my, int win_w, int win_h) {
  if (!st.open) return false;
  const SDL_FRect p = panel_rect(win_w, win_h);
  if (!point_in(mx, my, p)) {
    st.open = false;
    st.focus_field = -1;
    return true;
  }

  const SDL_FRect close{p.x + p.w - 78, p.y + 12, 62, 26};
  if (point_in(mx, my, close)) {
    st.open = false;
    st.focus_field = -1;
    return true;
  }
  const SDL_FRect nav0{p.x + 16, p.y + 56, 168, 36};
  const SDL_FRect nav1{p.x + 16, p.y + 100, 168, 36};
  const SDL_FRect nav2{p.x + 16, p.y + 144, 168, 36};
  const SDL_FRect nav3{p.x + 16, p.y + 188, 168, 36};
  if (point_in(mx, my, nav0)) {
    st.tab = SettingsTab::General;
    return true;
  }
  if (point_in(mx, my, nav1)) {
    st.tab = SettingsTab::Adapters;
    return true;
  }
  if (point_in(mx, my, nav2)) {
    st.tab = SettingsTab::Record;
    return true;
  }
  if (point_in(mx, my, nav3)) {
    st.tab = SettingsTab::Stream;
    return true;
  }

  bool changed = false;
  const float content_x = p.x + 204.0f;
  float y = p.y + 56.0f;
  auto hit_toggle = [&](bool &flag) {
    const SDL_FRect rc{p.x + p.w - 78, y, 46, 24};
    if (point_in(mx, my, rc)) {
      flag = !flag;
      changed = true;
    }
    y += 36;
  };
  auto hit_cycle_int = [&](int &v, int lo, int hi, int step) {
    const SDL_FRect minus{p.x + p.w - 168, y, 28, 24};
    const SDL_FRect plus{p.x + p.w - 52, y, 28, 24};
    if (point_in(mx, my, minus)) {
      v = std::max(lo, v - step);
      changed = true;
    } else if (point_in(mx, my, plus)) {
      v = std::min(hi, v + step);
      changed = true;
    }
    y += 36;
  };

  if (st.tab == SettingsTab::General) {
    hit_toggle(cfg.hud_visible);
    hit_toggle(cfg.vsync);
    const SDL_FRect m0{content_x + 160, y, 70, 26};
    const SDL_FRect m1{content_x + 236, y, 70, 26};
    const SDL_FRect m2{content_x + 312, y, 70, 26};
    const SDL_FRect m3{content_x + 388, y, 70, 26};
    if (point_in(mx, my, m0)) {
      cfg.layout_mode = LayoutMode::Auto;
      changed = true;
    } else if (point_in(mx, my, m1)) {
      cfg.layout_mode = LayoutMode::One;
      changed = true;
    } else if (point_in(mx, my, m2)) {
      cfg.layout_mode = LayoutMode::Two;
      changed = true;
    } else if (point_in(mx, my, m3)) {
      cfg.layout_mode = LayoutMode::Four;
      changed = true;
    }
    y += 36;
    hit_cycle_int(cfg.ui_font_scale_pct, 80, 150, 10);
    if (!cfg.slots.empty()) {
      hit_toggle(cfg.slots[0].comb);
      hit_toggle(cfg.slots[0].smooth_lines);
      const SDL_FRect d0{content_x + 160, y, 70, 24};
      const SDL_FRect d1{content_x + 236, y, 70, 24};
      const SDL_FRect d2{content_x + 312, y, 70, 24};
      if (point_in(mx, my, d0)) {
        cfg.slots[0].diversity = "combine";
        changed = true;
      } else if (point_in(mx, my, d1)) {
        cfg.slots[0].diversity = "best";
        changed = true;
      } else if (point_in(mx, my, d2)) {
        cfg.slots[0].diversity = "one";
        changed = true;
      }
    }
  } else if (st.tab == SettingsTab::Adapters) {
    int depth = cfg.usb_depth;
    hit_cycle_int(depth, 0, 1024, 64);
    cfg.usb_depth = depth;
    int timeout = static_cast<int>(cfg.usb_timeout_ms);
    hit_cycle_int(timeout, 20, 1000, 20);
    cfg.usb_timeout_ms = static_cast<unsigned>(timeout);
    const SDL_FRect u0{content_x + 160, y, 70, 24};
    const SDL_FRect u1{content_x + 236, y, 70, 24};
    const SDL_FRect u2{content_x + 312, y, 80, 24};
    if (point_in(mx, my, u0)) {
      cfg.unwedge_us = -1;
      changed = true;
    } else if (point_in(mx, my, u1)) {
      cfg.unwedge_us = 0;
      changed = true;
    } else if (point_in(mx, my, u2)) {
      cfg.unwedge_us = 100;
      changed = true;
    }
    y += 36;
    hit_toggle(cfg.allow_fallback);
    if (!cfg.slots.empty()) {
      const SDL_FRect r20{content_x + 160, y, 70, 24};
      const SDL_FRect r40{content_x + 236, y, 70, 24};
      if (point_in(mx, my, r20)) {
        cfg.slots[0].rate_msps = 20;
        changed = true;
      } else if (point_in(mx, my, r40)) {
        cfg.slots[0].rate_msps = 40;
        changed = true;
      }
    }
  } else if (st.tab == SettingsTab::Stream) {
    y += 28;
    hit_toggle(cfg.stream_enabled);
    for (int i = 0; i < 4; i++) {
      const SDL_FRect rc{content_x + 160 + i * 76.0f, y, 68, 24};
      if (point_in(mx, my, rc)) {
        cfg.stream_slot = i;
        changed = true;
      }
    }
    y += 36;
    const SDL_FRect pr0{content_x + 160, y, 86, 24};
    const SDL_FRect pr1{content_x + 252, y, 74, 24};
    const SDL_FRect pr2{content_x + 332, y, 74, 24};
    if (point_in(mx, my, pr0)) {
      cfg.stream_proto = "udp";
      cfg.stream_url = "udp://127.0.0.1:1234?pkt_size=1316";
      changed = true;
    } else if (point_in(mx, my, pr1)) {
      cfg.stream_proto = "rtsp";
      cfg.stream_url = "rtsp://127.0.0.1:8554/fpv";
      changed = true;
    } else if (point_in(mx, my, pr2)) {
      cfg.stream_proto = "rtmp";
      cfg.stream_url = "rtmp://127.0.0.1:1935/live/fpv";
      changed = true;
    }
    y += 36;
    const SDL_FRect f_url{content_x + 160, y, 440, 24};
    if (point_in(mx, my, f_url)) st.focus_field = 4;
    y += 36;
    hit_cycle_int(cfg.stream_bitrate_kbps, 1000, 25000, 1000);
    const SDL_FRect fp0{content_x + 160, y, 68, 24};
    const SDL_FRect fp1{content_x + 236, y, 68, 24};
    const SDL_FRect fp2{content_x + 312, y, 68, 24};
    if (point_in(mx, my, fp0)) {
      cfg.stream_fps = 30;
      changed = true;
    } else if (point_in(mx, my, fp1)) {
      cfg.stream_fps = 60;
      changed = true;
    } else if (point_in(mx, my, fp2)) {
      cfg.stream_fps = 90;
      changed = true;
    }
  } else {
    y += 28;
    hit_toggle(cfg.auto_record.enabled);
    const SDL_FRect m0{content_x + 160, y, 78, 24};
    const SDL_FRect m1{content_x + 244, y, 78, 24};
    const SDL_FRect m2{content_x + 328, y, 78, 24};
    if (point_in(mx, my, m0)) {
      cfg.auto_record.mode = quad::AutoRecordMode::DvrOnly;
      changed = true;
    } else if (point_in(mx, my, m1)) {
      cfg.auto_record.mode = quad::AutoRecordMode::DiagOnly;
      changed = true;
    } else if (point_in(mx, my, m2)) {
      cfg.auto_record.mode = quad::AutoRecordMode::Both;
      changed = true;
    }
    y += 36;
    const SDL_FRect k0{content_x + 160, y, 70, 24};
    const SDL_FRect k1{content_x + 236, y, 78, 24};
    const SDL_FRect k2{content_x + 320, y, 70, 24};
    if (point_in(mx, my, k0)) {
      cfg.auto_record.kind_filter = quad::AutoRecordKindFilter::All;
      changed = true;
    } else if (point_in(mx, my, k1)) {
      cfg.auto_record.kind_filter = quad::AutoRecordKindFilter::HdZeroOnly;
      changed = true;
    } else if (point_in(mx, my, k2)) {
      cfg.auto_record.kind_filter = quad::AutoRecordKindFilter::AnalogOnly;
      changed = true;
    }
    y += 36;
    for (int i = 0; i < 6; i++) {
      const SDL_FRect rc{content_x + 160 + i * 36.0f, y, 32, 24};
      if (point_in(mx, my, rc)) {
        cfg.auto_record.band_mask ^= static_cast<uint8_t>(1u << i);
        changed = true;
      }
    }
    y += 36;
    for (int i = 0; i < 8; i++) {
      const SDL_FRect rc{content_x + 160 + i * 36.0f, y, 32, 24};
      if (point_in(mx, my, rc)) {
        cfg.auto_record.slot_mask ^= static_cast<uint8_t>(1u << i);
        changed = true;
      }
    }
    y += 36;
    int hold = static_cast<int>(cfg.auto_record.lock_hold_ms);
    hit_cycle_int(hold, 0, 5000, 100);
    cfg.auto_record.lock_hold_ms = static_cast<uint32_t>(hold);
    int grace = static_cast<int>(cfg.auto_record.unlock_grace_ms);
    hit_cycle_int(grace, 0, 15000, 250);
    cfg.auto_record.unlock_grace_ms = static_cast<uint32_t>(grace);
    int seg = static_cast<int>(cfg.auto_record.max_segment_sec);
    hit_cycle_int(seg, 0, 3600, 30);
    cfg.auto_record.max_segment_sec = static_cast<uint32_t>(seg);
    int cd = static_cast<int>(cfg.auto_record.cooldown_sec);
    hit_cycle_int(cd, 0, 120, 1);
    cfg.auto_record.cooldown_sec = static_cast<uint32_t>(cd);
    hit_toggle(cfg.auto_record.snapshot_on_lock);
    int disk = static_cast<int>(cfg.auto_record.disk_min_free_mb);
    hit_cycle_int(disk, 0, 102400, 256);
    cfg.auto_record.disk_min_free_mb = static_cast<uint64_t>(disk);
    int diag = static_cast<int>(cfg.diag_seconds);
    hit_cycle_int(diag, 1, 120, 1);
    cfg.diag_seconds = diag;
    int iq = static_cast<int>(cfg.iq_seconds);
    hit_cycle_int(iq, 0, 10, 1);
    cfg.iq_seconds = iq;
    const SDL_FRect f_out{content_x + 160, y, 400, 24};
    if (point_in(mx, my, f_out)) st.focus_field = 0;
    y += 36;
    const SDL_FRect f_ff{content_x + 160, y, 400, 24};
    if (point_in(mx, my, f_ff)) st.focus_field = 1;
    y += 36;
    const SDL_FRect f_codec{content_x + 160, y, 400, 24};
    if (point_in(mx, my, f_codec)) st.focus_field = 2;
    y += 36;
    const SDL_FRect f_ch{content_x + 160, y, 400, 24};
    if (point_in(mx, my, f_ch)) st.focus_field = 3;
  }
  return changed;
}

bool handle_settings_key(SettingsUiState &st, QuadConfig &cfg, SDL_Keycode key, const char *text_input) {
  if (!st.open) return false;
  if (key == SDLK_ESCAPE || key == SDLK_O) {
    st.open = false;
    st.focus_field = -1;
    return true;
  }
  if (st.focus_field < 0) return true;

  std::string *field = nullptr;
  if (st.focus_field == 0) field = &cfg.output_dir;
  else if (st.focus_field == 1) field = &cfg.ffmpeg_path;
  else if (st.focus_field == 2) field = &cfg.ffmpeg_codec;
  else if (st.focus_field == 3) {
    static std::string csv;
    csv = quad::AutoRecordController::join_csv_list(cfg.auto_record.channel_allowlist);
    field = &csv;
  } else if (st.focus_field == 4) {
    field = &cfg.stream_url;
  }
  if (!field) return true;
  if (key == SDLK_BACKSPACE) {
    if (!field->empty()) field->pop_back();
  } else if (key == SDLK_RETURN) {
    st.focus_field = -1;
  } else if (text_input && text_input[0]) {
    *field += text_input;
  }
  if (st.focus_field == 3) {
    cfg.auto_record.channel_allowlist = quad::AutoRecordController::parse_csv_list(*field);
  }
  return true;
}

void render_settings_panel(SDL_Renderer *r, int win_w, int win_h, float dpi, const QuadConfig &cfg,
                           const SettingsUiState &st, float mouse_x, float mouse_y,
                           std::vector<QuadHitBox> *hits) {
  if (!st.open) return;
  ui_fill_overlay(r, dpi, win_w, win_h, UiColor{0x0B, 0x0E, 0x14, 180});
  if (hits) {
    hits->push_back(QuadHitBox{{0, 0, static_cast<float>(win_w), static_cast<float>(win_h)}, QuadHudAction::None, 0, 0});
  }
  const SDL_FRect p = panel_rect(win_w, win_h);
  ui_fill_round_rect(r, dpi, p, 12.0f, kUiCard);
  ui_stroke_round_rect(r, dpi, p, 12.0f, 1.0f, kUiBorder);
  if (hits) hits->push_back(QuadHitBox{p, QuadHudAction::None, 0, 0});

  ui_draw_label(r, dpi, p.x + 18, p.y + 14, kUiTitleScale, kUiText, "设置");
  draw_btn(r, dpi, {p.x + p.w - 78, p.y + 12, 62, 26}, "关闭", false,
           point_in(mouse_x, mouse_y, {p.x + p.w - 78, p.y + 12, 62, 26}));

  auto nav = [&](const SDL_FRect &rc, const char *label, bool on) {
    ui_fill_round_rect(r, dpi, rc, 8.0f, on ? kUiAccent : kUiButton);
    ui_draw_label_centered(r, dpi, rc, kUiBodyScale, kUiText, label);
  };
  nav({p.x + 16, p.y + 56, 168, 36}, "通用与布局", st.tab == SettingsTab::General);
  nav({p.x + 16, p.y + 100, 168, 36}, "网卡与拓扑", st.tab == SettingsTab::Adapters);
  nav({p.x + 16, p.y + 144, 168, 36}, "录制与诊断", st.tab == SettingsTab::Record);
  nav({p.x + 16, p.y + 188, 168, 36}, "本地推流", st.tab == SettingsTab::Stream);

  const float content_x = p.x + 204.0f;
  float y = p.y + 56.0f;
  auto row_toggle = [&](const char *label, bool on) {
    ui_draw_label(r, dpi, content_x, y + 3, kUiBodyScale, kUiText, label);
    ui_draw_toggle(r, dpi, {p.x + p.w - 78, y, 46, 24}, on, point_in(mouse_x, mouse_y, {p.x + p.w - 78, y, 46, 24}));
    y += 36;
  };
  auto row_int = [&](const char *label, int v) {
    ui_draw_label(r, dpi, content_x, y + 3, kUiBodyScale, kUiText, label);
    draw_btn(r, dpi, {p.x + p.w - 168, y, 28, 24}, "-", false,
             point_in(mouse_x, mouse_y, {p.x + p.w - 168, y, 28, 24}));
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%d", v);
    ui_draw_label(r, dpi, p.x + p.w - 128, y + 3, kUiBodyScale, kUiText, buf);
    draw_btn(r, dpi, {p.x + p.w - 52, y, 28, 24}, "+", false,
             point_in(mouse_x, mouse_y, {p.x + p.w - 52, y, 28, 24}));
    y += 36;
  };
  auto row_field = [&](const char *label, const std::string &val, int field_id) {
    ui_draw_label(r, dpi, content_x, y + 3, kUiBodyScale, kUiText, label);
    const SDL_FRect rc{content_x + 160, y, 400, 24};
    ui_fill_round_rect(r, dpi, rc, 6.0f, kUiCanvas);
    ui_stroke_round_rect(r, dpi, rc, 6.0f, 1.0f, st.focus_field == field_id ? kUiAccent : kUiBorder);
    ui_draw_label(r, dpi, rc.x + 8, rc.y + 4, kUiTeleScale, kUiText, val.empty() ? "（点击后输入）" : val);
    y += 36;
  };

  if (st.tab == SettingsTab::General) {
    row_toggle("显示叠加界面", cfg.hud_visible);
    row_toggle("垂直同步（降低撕裂，增加延迟）", cfg.vsync);
    ui_draw_label(r, dpi, content_x, y + 3, kUiBodyScale, kUiText, "布局模式");
    draw_btn(r, dpi, {content_x + 160, y, 70, 26}, "自动", cfg.layout_mode == LayoutMode::Auto, false);
    draw_btn(r, dpi, {content_x + 236, y, 70, 26}, "单屏", cfg.layout_mode == LayoutMode::One, false);
    draw_btn(r, dpi, {content_x + 312, y, 70, 26}, "双屏", cfg.layout_mode == LayoutMode::Two, false);
    draw_btn(r, dpi, {content_x + 388, y, 70, 26}, "四屏", cfg.layout_mode == LayoutMode::Four, false);
    y += 36;
    row_int("文字大小（%）", cfg.ui_font_scale_pct);
    if (!cfg.slots.empty()) {
      row_toggle("模拟梳状滤波", cfg.slots[0].comb);
      row_toggle("模拟平滑行", cfg.slots[0].smooth_lines);
      ui_draw_label(r, dpi, content_x, y + 3, kUiBodyScale, kUiText, "天线分集");
      draw_btn(r, dpi, {content_x + 160, y, 70, 24}, "合并", cfg.slots[0].diversity == "combine", false);
      draw_btn(r, dpi, {content_x + 236, y, 70, 24}, "择优", cfg.slots[0].diversity == "best", false);
      draw_btn(r, dpi, {content_x + 312, y, 70, 24}, "单天线", cfg.slots[0].diversity == "one", false);
    }
  } else if (st.tab == SettingsTab::Adapters) {
    row_int("USB 队列深度（0=自动）", cfg.usb_depth);
    row_int("USB 超时（毫秒）", static_cast<int>(cfg.usb_timeout_ms));
    ui_draw_label(r, dpi, content_x, y + 3, kUiBodyScale, kUiText, "接收卡死复位");
    draw_btn(r, dpi, {content_x + 160, y, 70, 24}, "自动", cfg.unwedge_us < 0, false);
    draw_btn(r, dpi, {content_x + 236, y, 70, 24}, "关闭", cfg.unwedge_us == 0, false);
    draw_btn(r, dpi, {content_x + 312, y, 80, 24}, "100微秒", cfg.unwedge_us == 100, false);
    y += 36;
    row_toggle("允许采样率从 40 降到 20", cfg.allow_fallback);
    if (!cfg.slots.empty()) {
      ui_draw_label(r, dpi, content_x, y + 3, kUiBodyScale, kUiText, "采样率");
      draw_btn(r, dpi, {content_x + 160, y, 70, 24}, "20", cfg.slots[0].rate_msps == 20, false);
      draw_btn(r, dpi, {content_x + 236, y, 70, 24}, "40", cfg.slots[0].rate_msps == 40, false);
      y += 36;
    }
    for (const auto &w : st.topology_warnings) {
      ui_draw_label(r, dpi, content_x, y, kUiTeleScale, kUiAmber, w);
      y += 20;
    }
    for (size_t i = 0; i < st.adapters.size(); i++) {
      const auto &d = st.adapters[i];
      const SDL_FRect card{content_x, y, p.w - 224.0f, 72.0f};
      ui_fill_round_rect(r, dpi, card, 10.0f, kUiFrost);
      ui_stroke_round_rect(r, dpi, card, 10.0f, 1.0f, kUiBorder);
      ui_draw_label(r, dpi, card.x + 12, card.y + 8, kUiBodyScale, kUiText,
                    d.model_name.empty() ? d.chip_name : d.model_name);
      char line[160];
      std::snprintf(line, sizeof(line), "端口 %s   %s", adapter_key(d).c_str(), d.superspeed ? "USB3" : "USB2");
      ui_draw_label(r, dpi, card.x + 12, card.y + 30, kUiTeleScale, d.superspeed ? kUiGreen : kUiAmber, line);
      std::string bind = "未绑定槽位";
      for (size_t s = 0; s < st.slot_keys.size(); s++) {
        if (st.slot_keys[s] == adapter_key(d)) {
          bind = "槽位 CH" + std::to_string(s + 1);
          break;
        }
      }
      ui_draw_label(r, dpi, card.x + 12, card.y + 48, kUiTeleScale, kUiMuted,
                    bind + (d.superspeed ? "" : "   请改插 USB 3.0"));
      y += 80;
    }
    if (st.adapters.empty()) {
      ui_draw_label(r, dpi, content_x, y, kUiBodyScale, kUiMuted, "当前没有在线网卡");
    }
  } else if (st.tab == SettingsTab::Stream) {
    const std::string status_line = st.stream_status.empty() ? "推流未开启" : st.stream_status;
    const bool ff_ok = st.ffmpeg_status.find("已找到") != std::string::npos;
    ui_draw_label(r, dpi, content_x, y + 3, kUiTeleScale, ff_ok ? kUiGreen : kUiAmber,
                  ff_ok ? status_line : (status_line + "  ·  " + st.ffmpeg_status));
    y += 28;
    row_toggle("启用本地推流", cfg.stream_enabled);
    ui_draw_label(r, dpi, content_x, y + 3, kUiBodyScale, kUiText, "推流通道");
    for (int i = 0; i < 4; i++) {
      char lab[16];
      std::snprintf(lab, sizeof(lab), "CH%d", i + 1);
      const SDL_FRect rc{content_x + 160 + i * 76.0f, y, 68, 24};
      draw_btn(r, dpi, rc, lab, cfg.stream_slot == i, point_in(mouse_x, mouse_y, rc));
    }
    y += 36;
    ui_draw_label(r, dpi, content_x, y + 3, kUiBodyScale, kUiText, "推流协议");
    const SDL_FRect pr0{content_x + 160, y, 86, 24};
    const SDL_FRect pr1{content_x + 252, y, 74, 24};
    const SDL_FRect pr2{content_x + 332, y, 74, 24};
    draw_btn(r, dpi, pr0, "UDP-TS", cfg.stream_proto == "udp", point_in(mouse_x, mouse_y, pr0));
    draw_btn(r, dpi, pr1, "RTSP", cfg.stream_proto == "rtsp", point_in(mouse_x, mouse_y, pr1));
    draw_btn(r, dpi, pr2, "RTMP", cfg.stream_proto == "rtmp", point_in(mouse_x, mouse_y, pr2));
    y += 36;
    ui_draw_label(r, dpi, content_x, y + 3, kUiBodyScale, kUiText, "推流地址");
    const SDL_FRect f_url{content_x + 160, y, 440, 24};
    ui_fill_round_rect(r, dpi, f_url, 6.0f, kUiCanvas);
    ui_stroke_round_rect(r, dpi, f_url, 6.0f, 1.0f, st.focus_field == 4 ? kUiAccent : kUiBorder);
    ui_draw_label(r, dpi, f_url.x + 8, f_url.y + 4, kUiTeleScale, kUiText,
                  cfg.stream_url.empty() ? "（点击后输入）" : cfg.stream_url);
    y += 36;
    row_int("目标码率（kbps）", cfg.stream_bitrate_kbps);
    ui_draw_label(r, dpi, content_x, y + 3, kUiBodyScale, kUiText, "推流帧率");
    const SDL_FRect fp0{content_x + 160, y, 68, 24};
    const SDL_FRect fp1{content_x + 236, y, 68, 24};
    const SDL_FRect fp2{content_x + 312, y, 68, 24};
    draw_btn(r, dpi, fp0, "30", cfg.stream_fps == 30, point_in(mouse_x, mouse_y, fp0));
    draw_btn(r, dpi, fp1, "60", cfg.stream_fps == 60, point_in(mouse_x, mouse_y, fp1));
    draw_btn(r, dpi, fp2, "90", cfg.stream_fps == 90, point_in(mouse_x, mouse_y, fp2));
    y += 48;
    ui_draw_label(r, dpi, content_x, y, kUiTeleScale, kUiMuted,
                  "OBS / VLC 拉流：添加「媒体源」，直接填写 udp://127.0.0.1:1234（低延迟推荐 UDP-TS）");
    y += 22;
    ui_draw_label(r, dpi, content_x, y, kUiTeleScale, kUiMuted,
                  "RTSP / RTMP 需先在本地启动转发服务（如 MediaMTX / SRS）再开启推流");
    y += 22;
    ui_draw_label(r, dpi, content_x, y, kUiTeleScale, kUiMuted,
                  "默认使用 libx264 ultrafast zerolatency；可在「录制与诊断」中自定义 ffmpeg 路径与编码参数");
  } else {
    ui_draw_label(r, dpi, content_x, y + 3, kUiTeleScale, kUiMuted, st.ffmpeg_status);
    y += 28;
    row_toggle("锁定后自动录制", cfg.auto_record.enabled);
    ui_draw_label(r, dpi, content_x, y + 3, kUiBodyScale, kUiText, "录制模式");
    draw_btn(r, dpi, {content_x + 160, y, 78, 24}, "仅录像", cfg.auto_record.mode == quad::AutoRecordMode::DvrOnly, false);
    draw_btn(r, dpi, {content_x + 244, y, 78, 24}, "仅诊断", cfg.auto_record.mode == quad::AutoRecordMode::DiagOnly, false);
    draw_btn(r, dpi, {content_x + 328, y, 78, 24}, "同时", cfg.auto_record.mode == quad::AutoRecordMode::Both, false);
    y += 36;
    ui_draw_label(r, dpi, content_x, y + 3, kUiBodyScale, kUiText, "制式过滤");
    draw_btn(r, dpi, {content_x + 160, y, 70, 24}, "全部", cfg.auto_record.kind_filter == quad::AutoRecordKindFilter::All,
             false);
    draw_btn(r, dpi, {content_x + 236, y, 78, 24}, "HDZero",
             cfg.auto_record.kind_filter == quad::AutoRecordKindFilter::HdZeroOnly, false);
    draw_btn(r, dpi, {content_x + 320, y, 70, 24}, "模拟",
             cfg.auto_record.kind_filter == quad::AutoRecordKindFilter::AnalogOnly, false);
    y += 36;
    ui_draw_label(r, dpi, content_x, y + 3, kUiBodyScale, kUiText, "波段白名单");
    const char *bands = "RFEBAL";
    for (int i = 0; i < 6; i++) {
      char lab[2] = {bands[i], 0};
      draw_btn(r, dpi, {content_x + 160 + i * 36.0f, y, 32, 24}, lab, (cfg.auto_record.band_mask & (1u << i)) != 0,
               false);
    }
    y += 36;
    ui_draw_label(r, dpi, content_x, y + 3, kUiBodyScale, kUiText, "槽位白名单");
    for (int i = 0; i < 8; i++) {
      char lab[4];
      std::snprintf(lab, sizeof(lab), "%d", i + 1);
      draw_btn(r, dpi, {content_x + 160 + i * 36.0f, y, 32, 24}, lab, (cfg.auto_record.slot_mask & (1u << i)) != 0,
               false);
    }
    y += 36;
    row_int("锁定防抖（毫秒）", static_cast<int>(cfg.auto_record.lock_hold_ms));
    row_int("失锁延迟停止（毫秒）", static_cast<int>(cfg.auto_record.unlock_grace_ms));
    row_int("最大分段时长（秒，0=不限）", static_cast<int>(cfg.auto_record.max_segment_sec));
    row_int("冷却时间（秒）", static_cast<int>(cfg.auto_record.cooldown_sec));
    row_toggle("锁定时截图", cfg.auto_record.snapshot_on_lock);
    row_int("剩余磁盘保护（兆字节）", static_cast<int>(cfg.auto_record.disk_min_free_mb));
    row_int("诊断时长（秒）", static_cast<int>(cfg.diag_seconds));
    row_int("诊断原始采样时长（秒）", static_cast<int>(cfg.iq_seconds));
    row_field("输出目录", cfg.output_dir, 0);
    row_field("ffmpeg 路径", cfg.ffmpeg_path, 1);
    row_field("ffmpeg 编码参数", cfg.ffmpeg_codec, 2);
    row_field("频点白名单（逗号分隔）", quad::AutoRecordController::join_csv_list(cfg.auto_record.channel_allowlist), 3);
  }
}

}  // namespace fpv
