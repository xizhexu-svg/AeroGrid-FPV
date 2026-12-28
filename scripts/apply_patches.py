#!/usr/bin/env python3
"""Apply FPV-QuadRX patches to third-party sources into a build output directory.

Never modifies files inside third_party/ or deps/.
Shared by both scripts/gen_ninja.py (Windows Ninja) and CMakeLists.txt (macOS/Linux/Windows CMake).
"""
from __future__ import annotations

import argparse
import pathlib
import sys


def patch_receiver_cpp(root: pathlib.Path, out_dir: pathlib.Path) -> None:
    rh_src = (root / "third_party/kepyur/third_party/wifi-sdr/src/receiver.h").read_text(encoding="utf-8")
    rh_norm_anchor = "    s.gain_db = std::clamp(s.gain_db, 0.0, _caps.gain_max);"
    rh_gmax_anchor = "  static double gain_max(bool cu) { return gain_of(0x1C, cu); }"
    assert rh_norm_anchor in rh_src, "receiver.h normalized anchor missing"
    assert rh_gmax_anchor in rh_src, "receiver.h gain_max anchor missing"
    rh_out = (
        rh_src.replace(
            rh_norm_anchor,
            "    s.gain_db = std::clamp(s.gain_db, gain_min(_caps.cu), _caps.gain_max);",
            1,
        )
        .replace(
            rh_gmax_anchor,
            "  static double gain_min(bool cu) { return cu ? 0.0 : -28.0; }\n" + rh_gmax_anchor,
            1,
        )
    )
    (out_dir / "receiver.h").write_text(rh_out, encoding="utf-8")

    rx_src = (root / "third_party/kepyur/third_party/wifi-sdr/src/receiver.cpp").read_text(encoding="utf-8")
    assert "c.drop_late = true;" in rx_src, "receiver.cpp patch anchor missing"
    rx_min_rate_anchor = "_caps.min_rate_sel = s->superspeed() && !cu ? 1 : 4;"
    assert rx_min_rate_anchor in rx_src, "receiver.cpp min_rate_sel anchor missing"
    assert "#include <algorithm>" in rx_src, "receiver.cpp algorithm include missing"
    rx_skip_anchor = "c.skip_late_us = std::max(5.0, Stream8822b::kBankSamples / fs * 1e6 - c.guard_us - ship);"
    assert rx_skip_anchor in rx_src, "receiver.cpp skip_late_us anchor missing"
    rx_igi_anchor = "  return std::clamp(0x50 - static_cast<int>(std::lround(db / gain_step(cu))), 0x1C, 0x50);"
    assert rx_igi_anchor in rx_src, "receiver.cpp igi_for anchor missing"
    rx_out = rx_src.replace(
        "#include <algorithm>",
        "#include <algorithm>\n#include <cstdlib>",
        1,
    ).replace(
        rx_min_rate_anchor,
        "_caps.min_rate_sel = s->superspeed() && !cu ? (std::getenv(\"FPV_FORCE_CONTINUOUS_80\") ? 0 : 1) : 4;",
        1,
    ).replace(
        rx_igi_anchor,
        "  return std::clamp(0x50 - static_cast<int>(std::lround(db / gain_step(cu))), 0x1C, cu ? 0x50 : 0x6E);",
        1,
    ).replace(
        "c.drop_late = true;",
        "c.drop_late = true; c.pkt_timeout_ms = fpv_usb_pkt_timeout_ms();",
    )
    rx_set_anchor = (
        "    const bool same_hw = hw(n) == hw(_set);\n"
        "    _set = n;\n"
        "    _live_igi = igi_for(n.gain_db, _caps.cu);\n"
        "    if (same_hw)\n"
        "      return; // nothing for the chip to do: keep streaming\n"
        "    _last_change = clk::now();\n"
        "    _cfg++;"
    )
    assert rx_set_anchor in rx_out, "receiver.cpp set() anchor missing"
    rx_settle_anchor = "      if (!_active || clk::now() - last >= std::chrono::milliseconds(30))\n        break;"
    assert rx_settle_anchor in rx_out, "receiver.cpp 30ms settle anchor missing"
    rx_tune_anchor = (
        "        if (step >= 0 && !_caps.cu) // a sweep step on the 8822B: FastRetune where it applies\n"
        "          _s->hop(p.channel, width, p.offset);\n"
        "        else\n"
        "          _s->tune(p.channel, width, p.offset);"
    )
    assert rx_tune_anchor in rx_out, "receiver.cpp hop/tune anchor missing"
    rx_hw_anchor = "    const int width = width_of(cur, _caps.cu);\n    const int ch = channel_for(cur.freq, width);"
    assert rx_hw_anchor in rx_out, "receiver.cpp width/ch anchor missing"
    rx_drain_anchor = (
        "    if (step >= 0 && warm) // a sweep step's restart after a clean one (8822B; StreamCfg::drain_ms)\n"
        "      c.drain_ms = 2;\n"
        "    else if (after_fault && cfg == fault_cfg)\n"
        "      c.drain_ms = kFaultDrainMs;"
    )
    assert rx_drain_anchor in rx_out, "receiver.cpp drain_ms anchor missing"
    rx_out = (
        rx_out.replace(
            rx_set_anchor,
            "    const RxSettings prev = _set;\n"
            "    const bool same_hw = hw(n) == hw(_set);\n"
            "    const bool freq_only = !same_hw && width_of(prev, _caps.cu) == width_of(n, _caps.cu) &&\n"
            "                           prev.rate_sel == n.rate_sel && prev.agc == n.agc && prev.depth == n.depth;\n"
            "    _set = n;\n"
            "    _live_igi = igi_for(n.gain_db, _caps.cu);\n"
            "    if (same_hw)\n"
            "      return; // nothing for the chip to do: keep streaming\n"
            "    // Freq-only TDM hops skip the 30 ms setter coalesce so the worker can retune at once.\n"
            "    _last_change = freq_only ? clk::now() - std::chrono::milliseconds(30) : clk::now();\n"
            "    _cfg++;",
            1,
        )
        .replace(
            rx_settle_anchor,
            "      if (!_active || clk::now() - last >= std::chrono::milliseconds(30))\n"
            "        break;",
            1,
        )
        .replace(
            rx_hw_anchor,
            "    const int width = width_of(cur, _caps.cu);\n"
            "    const int ch = channel_for(cur.freq, width);\n"
            "    const int prev_hw_channel = _hw_channel;",
            1,
        )
        .replace(
            rx_tune_anchor,
            "        if (!_caps.cu && (step >= 0 || (width == _hw_width && _hw_channel != 0)))\n"
            "          _s->hop(p.channel, width, p.offset); // FastRetune; USB stays open, worker stays alive\n"
            "        else\n"
            "          _s->tune(p.channel, width, p.offset);",
            1,
        )
        .replace(
            rx_drain_anchor,
            "    if (step >= 0 && warm) // a sweep step's restart after a clean one (8822B; StreamCfg::drain_ms)\n"
            "      c.drain_ms = 2;\n"
            "    else if (after_fault && cfg == fault_cfg)\n"
            "      c.drain_ms = kFaultDrainMs;\n"
            "    else if (!_caps.cu && step < 0 && prev_hw_channel != 0)\n"
            "      c.drain_ms = 2; // same-width hop: short drain, USB device stays open",
            1,
        )
    )
    rx_out = rx_out.replace(
        rx_skip_anchor,
        rx_skip_anchor + "\n"
        "#ifdef _WIN32\n"
        "    if (_caps.superspeed && fs >= 30e6) c.skip_late_us = 160.0;\n"
        "#endif\n"
        "    if (const double ov = fpv_usb_skip_late_us(); ov >= 0.0) c.skip_late_us = ov;",
        1,
    )
    (out_dir / "receiver.cpp").write_text(rx_out, encoding="utf-8")


def patch_watch_analog_cpp(root: pathlib.Path, out_dir: pathlib.Path) -> None:
    wa_src = (root / "third_party/kepyur/native/radio/watch_analog.cpp").read_text(encoding="utf-8")
    assert '#include "radio.h"' in wa_src, "watch_analog.cpp radio.h include anchor missing"
    assert ".comb = _watch_comb.load(), .strips = _strips.load()" in wa_src, "watch_analog.cpp comb anchor missing"
    assert "if (_fe_fs != 40e6 || !_faults.unstable(t)) return false;" in wa_src, "watch_analog.cpp fallback anchor missing"
    assert "  measure_snr(_iq, b.fs);" in wa_src, "watch_analog.cpp measure_snr anchor missing"
    assert "    _humps = find_humps(psd.db(), kFs, kEdge);" in wa_src, "watch_analog.cpp find_humps anchor missing"
    wa_out = wa_src
    if '#include "picture_hooks.h"' not in wa_out:
        wa_out = wa_out.replace(
            '#include "radio.h"',
            '#include "picture_hooks.h"\n#include "radio.h"',
            1,
        )
    wa_out = (
        wa_out.replace(
            ".comb = _watch_comb.load(), .strips = _strips.load()",
            ".comb = _watch_comb.load(), .smooth_lines = fpv_smooth_lines_enabled(), .strips = _strips.load()",
        )
        .replace(
            "if (_fe_fs != 40e6 || !_faults.unstable(t)) return false;",
            "if (!fpv_allow_rate_fallback() || _fe_fs != 40e6 || !_faults.unstable(t)) return false;",
        )
        .replace(
            "  measure_snr(_iq, b.fs);",
            "  if (fpv_spectrum_active() && !_iq.empty())\n"
            "    fpv_spectrum_push_cf(this, b.centre_hz, b.fs, reinterpret_cast<const float *>(_iq.data()), _iq.size());\n"
            "  measure_snr(_iq, b.fs);",
            1,
        )
        .replace(
            "    _humps = find_humps(psd.db(), kFs, kEdge);",
            "    const auto psd_db = psd.db();\n"
            "    fpv_spectrum_push_psd(this, _cap_centre, kFs, psd_db.data(), psd_db.size());\n"
            "    _humps = find_humps(psd_db, kFs, kEdge);",
            1,
        )
    )
    (out_dir / "watch_analog.cpp").write_text(wa_out, encoding="utf-8")


def patch_watch_hdz_cpp(root: pathlib.Path, out_dir: pathlib.Path) -> None:
    wh_src = (root / "third_party/kepyur/native/radio/watch_hdz.cpp").read_text(encoding="utf-8")
    assert '#include "radio.h"' in wh_src, "watch_hdz.cpp radio.h include anchor missing"
    assert "  else unpack16(b.data, _hiq);" in wh_src, "watch_hdz.cpp unpack16 anchor missing"
    wh_out = wh_src
    if '#include "picture_hooks.h"' not in wh_out:
        wh_out = wh_out.replace(
            '#include "radio.h"',
            '#include "picture_hooks.h"\n#include "radio.h"',
            1,
        )
    wh_out = wh_out.replace(
        "  else unpack16(b.data, _hiq);",
        "  else unpack16(b.data, _hiq);\n"
        "  if (fpv_spectrum_active() && !_hiq.empty())\n"
        "    fpv_spectrum_push_iq16(this, b.centre_hz, b.fs, _hiq.data(), _hiq.size() / 2);",
        1,
    )
    (out_dir / "watch_hdz.cpp").write_text(wh_out, encoding="utf-8")


def patch_radio_cpp(root: pathlib.Path, out_dir: pathlib.Path, win32: bool) -> None:
    rd_src = (root / "third_party/kepyur/native/radio/radio.cpp").read_text(encoding="utf-8")
    assert "rx->open(wsdr::kPid8812bu, s, -1, {}, fd);" in rd_src, "radio.cpp open anchor missing"
    assert "_rx->open(wsdr::kPid8812bu, _rx->settings(), -1, {}, _fd);" in rd_src, "radio.cpp reopen anchor missing"
    assert "s.depth = 768;" in rd_src, "radio.cpp depth anchor missing"
    assert "s.rate_sel = rate_sel;" in rd_src, "radio.cpp tune rate_sel anchor missing"
    rd_agc_anchor = "      _agc = GainControl(kGainStart, _gain_max);"
    assert rd_agc_anchor in rd_src, "radio.cpp GainControl anchor missing"
    rd_out = (
        rd_src.replace(
            "s.rate_sel = rate_sel;",
            "s.rate_sel = rate_sel;\n  s.allow_gapped = (rate_sel == 0);  // 80 MS/s requires allow_gapped; USB3 continuous min is 40",
            1,
        )
        .replace(
            rd_agc_anchor,
            "      _agc = GainControl(kGainStart, _gain_max, _chip == \"RTL8822B\" ? -28.0 : 0.0);",
            1,
        )
        .replace(
            "rx->open(wsdr::kPid8812bu, s, -1, {}, fd);",
            "rx->open(fpv_radio_usb_pid(this), s, fpv_radio_usb_bus(this), fpv_radio_usb_port(this), fd);",
        )
        .replace(
            "_rx->open(wsdr::kPid8812bu, _rx->settings(), -1, {}, _fd);",
            "_rx->open(fpv_radio_usb_pid(this), _rx->settings(), fpv_radio_usb_bus(this), fpv_radio_usb_port(this), _fd);",
        )
        .replace("s.depth = 768;", "s.depth = fpv_usb_depth();")
        .replace(
            "  std::lock_guard<std::mutex> l(_m);\n"
            "  static const char *modes[] = {\"idle\", \"scan\", \"watch\", \"test\"};",
            "  std::lock_guard<std::mutex> l(_m);\n"
            "  static const char *modes[] = {\"idle\", \"scan\", \"watch\", \"test\"};\n"
            "  // _ants drops to 1 on every watch reset, then returns to 2 after the first HDZero bank.\n"
            "  // Status must report the configured path count so a 2-antenna watch does not jitter 1/2.\n"
            "  const int ants_out = fpv::reported_watch_antennas(\n"
            "      _mode == Mode::Watch, _paths, _div_req == Diversity::One, _ants.load());",
        )
        .replace(
            '<< ",\\"dsp_load\\":" << _load << ",\\"antennas\\":" << _ants.load() << ",\\"gain_db\\":" << _gain_now',
            '<< ",\\"dsp_load\\":" << _load << ",\\"antennas\\":" << ants_out << ",\\"gain_db\\":" << _gain_now',
        )
        .replace(
            '<< ",\\"fps\\":" << w.fps << ",\\"bars\\":" << w.bars << ",\\"antennas\\":" << _ants.load()',
            '<< ",\\"fps\\":" << w.fps << ",\\"bars\\":" << w.bars << ",\\"antennas\\":" << ants_out',
        )
        .replace(
            '<< ",\\"restarts\\":" << rs.restarts',
            '<< ",\\"restarts\\":" << rs.restarts << ",\\"bank_drops\\":" << rs.drops << ",\\"ship_max_us\\":" << rs.ship_max_us\n'
            '#if KP_HDZ\n'
            '    << ",\\"level_a\\":" << _level_a\n'
            '#else\n'
            '    << ",\\"level_a\\":0.0"\n'
            '#endif',
        )
        .replace(
            "constexpr uint32_t kGapFill = 250;",
            "const uint32_t kGapFill = (m.fs >= 30e6) ? 19u : 250u;",
        )
    )
    if win32:
        rd_out = rd_out.replace("#include <sys/resource.h>", "// removed on WIN32 (win32_compat.h)")
        rd_out = rd_out.replace("#include <unistd.h>", "// removed on WIN32 (win32_compat.h)")
    (out_dir / "radio.cpp").write_text(rd_out, encoding="utf-8")


def patch_hdz_datalink(root: pathlib.Path, out_dir: pathlib.Path) -> None:
    # Fix upstream kepyur DataLink::block() permanently sticking on a misaligned `place_`:
    # when `place_` is off by 1..7, only 2 blocks per 8-block cycle fail SYNC (`bad_sync_` resets on
    # the 6 matching blocks and never reaches 4), starving OSD/mode packets until a 0.5 s NO_FRAME unlock.
    dh_src = (root / "third_party/kepyur/native/dsp/hdz/datalink.h").read_text(encoding="utf-8")
    dh_anchor = "  int fill_ = 0, place_ = 0, pol_ = 0, bad_sync_ = 0;"
    assert dh_anchor in dh_src, "datalink.h bad_sync_ anchor missing"
    (out_dir / "datalink.h").write_text(
        dh_src.replace(
            dh_anchor,
            "  int fill_ = 0, place_ = 0, pol_ = 0, bad_sync_ = 0, bad_p0_ = 0;",
            1,
        ),
        encoding="utf-8",
    )

    dc_src = (root / "third_party/kepyur/native/dsp/hdz/datalink.cpp").read_text(encoding="utf-8")
    dc_reset_anchor = "  n_ = 0, synced_ = false, nb_ = 0, fill_ = 0, bad_sync_ = 0, nbuf_ = 0;"
    dc_sync_anchor = "  synced_ = true, fill_ = 0, bad_sync_ = 0, nb_ = 0;"
    dc_block_anchor = (
        "  for (int i = 0; i < 6; i++)\n"
        "    if (blk_[2 + i] != (SYNC[i] ^ uint8_t(place == 0))) {\n"
        "      if (++bad_sync_ == 4) synced_ = false;\n"
        "      return;\n"
        "    }\n"
        "  bad_sync_ = 0;"
    )
    for name, anc in [("reset", dc_reset_anchor), ("sync", dc_sync_anchor), ("block", dc_block_anchor)]:
        assert anc in dc_src, f"datalink.cpp {name} anchor missing"
    dc_out = (
        dc_src.replace(
            dc_reset_anchor,
            "  n_ = 0, synced_ = false, nb_ = 0, fill_ = 0, bad_sync_ = 0, bad_p0_ = 0, nbuf_ = 0;",
            1,
        )
        .replace(
            dc_sync_anchor,
            "  synced_ = true, fill_ = 0, bad_sync_ = 0, bad_p0_ = 0, nb_ = 0;",
            1,
        )
        .replace(
            dc_block_anchor,
            "  for (int i = 0; i < 6; i++)\n"
            "    if (blk_[2 + i] != (SYNC[i] ^ uint8_t(place == 0))) {\n"
            "      if (place == 0 && ++bad_p0_ >= 2) synced_ = false, bad_p0_ = 0;\n"
            "      if (++bad_sync_ == 4) synced_ = false;\n"
            "      return;\n"
            "    }\n"
            "  if (place == 0) bad_p0_ = 0;\n"
            "  bad_sync_ = 0;",
            1,
        )
    )
    (out_dir / "datalink.cpp").write_text(dc_out, encoding="utf-8")


def patch_hdz_symbol_kind(root: pathlib.Path, out_dir: pathlib.Path) -> None:
    sk_src = (root / "third_party/kepyur/native/dsp/hdz/symbol_kind.h").read_text(encoding="utf-8")
    sk_anchor = "  // Whether a symbol is noise alone:"
    assert sk_anchor in sk_src, "symbol_kind.h noise_alone anchor missing"
    sk_helper = (
        "  // Whether symbol s is noticeably louder than surrounding symbols (guards against a disturbed\n"
        "  // QPSK padding symbol being scattered into the inner ring and misclassified as a picture symbol).\n"
        "  bool loud_header_like(uint64_t s) const {\n"
        "    if (s < 2) return false;\n"
        "    float around[4];\n"
        "    int n = 0;\n"
        "    for (const uint64_t k : {s - 2, s - 1, s + 1, s + 2}) around[n++] = power(k);\n"
        "    std::sort(around, around + 4);\n"
        "    const float me = power(s);\n"
        "    if (me < 0 || around[0] < 0) return false;\n"
        "    const float ref = 0.5f * (around[1] + around[2]);\n"
        "    if (around[0] < 0.5f * ref) return false;  // skip zero-bank/fade edges\n"
        "    return me >= 1.10f * ref;\n"
        "  }\n"
    )
    (out_dir / "symbol_kind.h").write_text(
        sk_src.replace(sk_anchor, sk_helper + sk_anchor, 1),
        encoding="utf-8",
    )


def patch_hdz_frontend(root: pathlib.Path, out_dir: pathlib.Path) -> None:
    # kepyur hdz frontend.h & frontend.cpp (Anti-Mosaic Guard on USB zero-bank dropouts / burst errors)
    fh_src = (root / "third_party/kepyur/native/dsp/hdz/frontend.h").read_text(encoding="utf-8")
    fh_seen_anchor = "  struct Seen {\n    const EqIn *in;  // null: none (since a lock, an unlock or a gap)\n    uint64_t sym;\n  };"
    fh_win_ph_anchor = "  std::vector<uint8_t> win_ph_;  // pilot phase per symbol"
    fh_strip_anchor = "  int strip_syms_ = 0, strip_noise_ = 0;  // its picture symbols since, and those of them that are noise alone"
    assert fh_seen_anchor in fh_src, "frontend.h Seen anchor missing"
    assert fh_win_ph_anchor in fh_src, "frontend.h win_ph anchor missing"
    assert fh_strip_anchor in fh_src, "frontend.h strip_syms anchor missing"
    fh_out = (
        fh_src.replace(
            fh_seen_anchor,
            "  struct Seen {\n    const EqIn *in;  // null: none (since a lock, an unlock or a gap)\n    uint64_t sym;\n    float power = 0.0f;\n  };",
            1,
        )
        .replace(
            fh_win_ph_anchor,
            fh_win_ph_anchor + "\n  std::vector<uint8_t> win_valid_;  // 1 if symbol entered h2_sum_/h2_cnt_",
            1,
        )
        .replace(
            fh_strip_anchor,
            fh_strip_anchor + "\n"
            "  bool frame_corrupt_ = false;\n"
            "  int strip_bad_ = 0;\n"
            "  int strip_zero_ = 0;\n"
            "  int frame_pic_syms_ = 0;\n"
            "  int frame_pic_bad_ = 0;\n"
            "  int frame_zero_ = 0;\n"
            "  int consec_corrupt_ = 0;\n"
            "  float sym_band_pow_ = 0.0f;\n"
            "  double avg_band_pow_ = 0.0;",
            1,
        )
    )
    (out_dir / "frontend.h").write_text(fh_out, encoding="utf-8")

    fc_src = (root / "third_party/kepyur/native/dsp/hdz/frontend.cpp").read_text(encoding="utf-8")
    fc_ctor_anchor = "      win_ph_(avg_),"
    fc_acq_anchor = "  std::fill(h2_cnt_.begin(), h2_cnt_.end(), 0);"
    fc_evict_anchor = (
        "    if (sym_in_ >= uint64_t(avg_)) {  // the symbol leaving the window takes its pilots with it\n"
        "      const int ph = win_ph_[sym_in_ % avg_];\n"
        "      for (int x = 0; x < ants_; x++)\n"
        "        for (int n = ph; n < 112; n += 4) h2_sum_[x][n] -= std::complex<double>(sq[x][n / 4]);\n"
        "      for (int n = ph; n < 112; n += 4) h2_cnt_[n]--;\n"
        "    }"
    )
    fc_noise_anchor = (
        "    // what each antenna's noise is, from the carriers that carry nothing: for the status, and with two antennas the\n"
        "    // equalizer's weights\n"
        "    for (int x = 0; x < ants_; x++) {\n"
        "      float pw = 0;\n"
        "      for (int i = 0; i < LAY.n_hole; i++) pw += std::norm(ex[x][bin(LAY.hole[i]) - B0]);\n"
        "      pw /= float(LAY.n_hole);\n"
        "      noise_[x] = noise_[x] < 0 ? pw : noise_[x] + (pw - noise_[x]) * (1.0f / 64);\n"
        "    }"
    )
    fc_h2_anchor = (
        "    win_ph_[sym_in_ % avg_] = uint8_t(ph);\n"
        "    for (int x = 0; x < ants_; x++)\n"
        "      for (int n = ph; n < 112; n += 4) h2_sum_[x][n] += std::complex<double>(sq[x][n / 4] = ex[x][LAY.comb[n] - B0] * ex[x][LAY.comb[n] - B0]);\n"
        "    for (int n = ph; n < 112; n += 4) h2_cnt_[n]++;"
    )
    fc_pow_anchor = (
        "  pw /= LAY.n_scale;\n"
        "  pow_avg_ = s == 0 ? pw : pow_avg_ + (pw - pow_avg_) / 64;"
    )
    fc_sc_anchor = "    sc[half] = float((vote < 0 ? -1 : 1) / std::sqrt(pow_avg_));"
    fc_evm_anchor = (
        "  if (picture) {  // ofdm.py's constellation error: symbols with inner-ring points\n"
        "    const double err = double(e.err) / na, a = evm_acc_;\n"
        "    evm_acc_ = a >= 0 ? a + (err - a) / 256 : err;\n"
        "  }"
    )
    fc_eq_apply_anchor = "  for (Seen &s : seen_) s.in = nullptr;"
    fc_eq_in_anchor = (
        "  seen_[in.sym % seen_.size()] = {&in, in.sym};\n"
        "  kinds_.came(in.sym, band_power(in));\n"
        "  if (in.sym < uint64_t(look_)) return;\n"
        "  const uint64_t s = in.sym - look_;\n"
        "  const Seen &then = seen_[s % seen_.size()];\n"
        "  if (!then.in || then.sym != s) return;  // its band was lost on the way (equalize_gap)"
    )
    fc_start_anchor = "  row_out_ = strip_syms_ = strip_noise_ = 0;"
    fc_cut_anchor = "  if (in_frame_) dropped_++;"
    fc_mode_drop_anchor = "  if (in_frame_ && !frame_sched_ && !vtx_mode_.symbol(int(s - frame_start_), picture)) in_frame_ = false, dropped_++;"
    fc_sym_anchor = (
        "  const bool noise = SymbolKinds::noise_alone(e.inner);\n"
        "  frame_syms_++, frame_bad_ += e.err > BAD_SYM * na, frame_noise_ += noise;\n"
        "  strip_syms_++, strip_noise_ += noise;\n"
        "  picture_.symbol(int(s - frame_start_), picture, !frame_sched_);  // whether its picture has begun, and where"
    )
    fc_take_anchor = (
        "  if ((picture || (inside && kinds_.faded_picture(s, e.inner))) && s >= frame_start_ + picture_.from())\n"
        "    take_cells(ph, e.scale);"
    )
    fc_strip_anchor = (
        "    const bool passed_over = 2 * strip_noise_ > strip_syms_;\n"
        "    strip_syms_ = strip_noise_ = 0;"
    )
    fc_end_anchor = (
        "  if ((frame_sched_ && 2 * frame_bad_ > frame_syms_) || 2 * frame_noise_ > frame_syms_) {\n"
        "    dropped_++;\n"
        "    return {};\n"
        "  }\n"
        "  frames_++;\n"
        "  return {row_out_, m.rows};"
    )
    for name, anc in [
        ("ctor", fc_ctor_anchor),
        ("acquire", fc_acq_anchor),
        ("evict", fc_evict_anchor),
        ("noise", fc_noise_anchor),
        ("h2", fc_h2_anchor),
        ("pow", fc_pow_anchor),
        ("sc", fc_sc_anchor),
        ("evm", fc_evm_anchor),
        ("eq_apply", fc_eq_apply_anchor),
        ("eq_in", fc_eq_in_anchor),
        ("start_frame", fc_start_anchor),
        ("cut", fc_cut_anchor),
        ("mode_drop", fc_mode_drop_anchor),
        ("frame_sym", fc_sym_anchor),
        ("take_cells", fc_take_anchor),
        ("strip", fc_strip_anchor),
        ("end", fc_end_anchor),
    ]:
        assert anc in fc_src, f"frontend.cpp {name} anchor missing"
    fc_out = (
        fc_src.replace(
            fc_ctor_anchor,
            fc_ctor_anchor + "\n      win_valid_(avg_, 0),",
            1,
        )
        .replace(
            fc_acq_anchor,
            fc_acq_anchor + "\n  std::fill(win_valid_.begin(), win_valid_.end(), 0);",
            1,
        )
        .replace(
            fc_evict_anchor,
            "    if (sym_in_ >= uint64_t(avg_) && win_valid_[sym_in_ % avg_]) {  // only evict symbols that entered h2_sum_\n"
            "      const int ph = win_ph_[sym_in_ % avg_];\n"
            "      for (int x = 0; x < ants_; x++)\n"
            "        for (int n = ph; n < 112; n += 4) h2_sum_[x][n] -= std::complex<double>(sq[x][n / 4]);\n"
            "      for (int n = ph; n < 112; n += 4) h2_cnt_[n]--;\n"
            "    }",
            1,
        )
        .replace(
            fc_noise_anchor,
            "    const bool sym_dead = (!good && mag < 2.0f);\n"
            "    // what each antenna's noise is, from the carriers that carry nothing: skip dead (zero-bank) symbols\n"
            "    if (!sym_dead)\n"
            "      for (int x = 0; x < ants_; x++) {\n"
            "        float pw = 0;\n"
            "        for (int i = 0; i < LAY.n_hole; i++) pw += std::norm(ex[x][bin(LAY.hole[i]) - B0]);\n"
            "        pw /= float(LAY.n_hole);\n"
            "        noise_[x] = noise_[x] < 0 ? pw : noise_[x] + (pw - noise_[x]) * (1.0f / 64);\n"
            "      }",
            1,
        )
        .replace(
            fc_h2_anchor,
            "    win_ph_[sym_in_ % avg_] = uint8_t(ph);\n"
            "    win_valid_[sym_in_ % avg_] = uint8_t(!sym_dead);\n"
            "    if (!sym_dead) {\n"
            "      for (int x = 0; x < ants_; x++)\n"
            "        for (int n = ph; n < 112; n += 4) h2_sum_[x][n] += std::complex<double>(sq[x][n / 4] = ex[x][LAY.comb[n] - B0] * ex[x][LAY.comb[n] - B0]);\n"
            "      for (int n = ph; n < 112; n += 4) h2_cnt_[n]++;\n"
            "    }",
            1,
        )
        .replace(
            fc_pow_anchor,
            "  pw /= LAY.n_scale;\n"
            "  if (s == 0 || pow_avg_ <= 0.0) {\n"
            "    if (pw > 0.0f) pow_avg_ = pw;\n"
            "  } else if (double(pw) > pow_avg_ * 1e-3) {\n"
            "    pow_avg_ += (pw - pow_avg_) / 64;\n"
            "  }",
            1,
        )
        .replace(
            fc_sc_anchor,
            "    sc[half] = float((vote < 0 ? -1 : 1) / std::sqrt(std::max(pow_avg_, 1e-30)));",
            1,
        )
        .replace(
            fc_evm_anchor,
            "  const bool sym_zero_evm = (avg_band_pow_ > 1.0 && double(sym_band_pow_) < avg_band_pow_ * 1e-2);\n"
            "  if (picture && !sym_zero_evm) {  // ofdm.py's constellation error: skip zero-bank symbols\n"
            "    const double err = double(e.err) / na, a = evm_acc_;\n"
            "    evm_acc_ = a >= 0 ? a + (err - a) / 256 : err;\n"
            "  }",
            1,
        )
        .replace(
            fc_eq_apply_anchor,
            fc_eq_apply_anchor + "\n"
            "  if (fpv_diag_active())\n"
            "    fpv_diag_log_event(k == EqIn::Lock ? \"lock\" : \"unlock\", vtx_mode_.mode().name, 0, 0, n_cells_, vtx_mode_.mode().stream(),\n"
            "                       frame_syms_, frame_pic_bad_, frame_noise_, frame_zero_, strip_syms_, strip_bad_, strip_noise_,\n"
            "                       evm_acc_ >= 0 ? 10 * std::log10(evm_acc_) : 0.0, sym_band_pow_, avg_band_pow_,\n"
            "                       frame_sched_, frame_corrupt_, consec_corrupt_, frames_, dropped_);\n"
            "  frame_corrupt_ = false, strip_bad_ = 0, strip_zero_ = 0, frame_pic_syms_ = 0, frame_pic_bad_ = 0, frame_zero_ = 0, consec_corrupt_ = 0;\n"
            "  sym_band_pow_ = 0.0f, avg_band_pow_ = 0.0;",
            1,
        )
        .replace(
            fc_eq_in_anchor,
            "  const float bp = band_power(in);\n"
            "  seen_[in.sym % seen_.size()] = {&in, in.sym, bp};\n"
            "  kinds_.came(in.sym, bp);\n"
            "  if (in.sym < uint64_t(look_)) return;\n"
            "  const uint64_t s = in.sym - look_;\n"
            "  const Seen &then = seen_[s % seen_.size()];\n"
            "  if (!then.in || then.sym != s) return;  // its band was lost on the way (equalize_gap)\n"
            "  sym_band_pow_ = then.power;\n"
            "  if (then.power > 1e-6f)\n"
            "    avg_band_pow_ = avg_band_pow_ <= 0.0 ? double(then.power) : avg_band_pow_ + (double(then.power) - avg_band_pow_) * (1.0 / 64.0);",
            1,
        )
        .replace(
            fc_cut_anchor,
            "  if (in_frame_) {\n"
            "    if (fpv_diag_active())\n"
            "      fpv_diag_log_event(\"frame_drop_cut\", m.name, row_out_, m.rows, n_cells_, m.stream(),\n"
            "                         frame_syms_, frame_pic_bad_, frame_noise_, frame_zero_, strip_syms_, strip_bad_, strip_noise_,\n"
            "                         evm_acc_ >= 0 ? 10 * std::log10(evm_acc_) : 0.0, sym_band_pow_, avg_band_pow_,\n"
            "                         frame_sched_, frame_corrupt_, consec_corrupt_, frames_, dropped_ + 1);\n"
            "    dropped_++;\n"
            "  }",
            1,
        )
        .replace(
            fc_start_anchor,
            "  row_out_ = strip_syms_ = strip_noise_ = strip_bad_ = strip_zero_ = frame_pic_syms_ = frame_pic_bad_ = frame_zero_ = 0;\n"
            "  frame_corrupt_ = false;",
            1,
        )
        .replace(
            fc_mode_drop_anchor,
            "  if (in_frame_ && !frame_sched_ && !vtx_mode_.symbol(int(s - frame_start_), picture)) {\n"
            "    if (fpv_diag_active()) {\n"
            "      const Mode &dm = vtx_mode_.mode();\n"
            "      fpv_diag_log_event(\"frame_drop_mode\", dm.name, row_out_, dm.rows, n_cells_, dm.stream(),\n"
            "                         frame_syms_, frame_pic_bad_, frame_noise_, frame_zero_, strip_syms_, strip_bad_, strip_noise_,\n"
            "                         evm_acc_ >= 0 ? 10 * std::log10(evm_acc_) : 0.0, sym_band_pow_, avg_band_pow_,\n"
            "                         frame_sched_, frame_corrupt_, consec_corrupt_, frames_, dropped_ + 1);\n"
            "    }\n"
            "    in_frame_ = false, dropped_++;\n"
            "  }",
            1,
        )
        .replace(
            fc_sym_anchor,
            "  const bool noise = SymbolKinds::noise_alone(e.inner);\n"
            "  const bool bad_sym = e.err > BAD_SYM * na;\n"
            "  const bool zero_sym = (avg_band_pow_ > 1.0 && double(sym_band_pow_) < avg_band_pow_ * 1e-2);\n"
            "  frame_syms_++, frame_bad_ += bad_sym, frame_noise_ += noise, frame_zero_ += zero_sym;\n"
            "  picture_.symbol(int(s - frame_start_), picture, !frame_sched_);  // whether its picture has begun, and where\n"
            "  if (picture_.begun()) {\n"
            "    if (zero_sym) frame_corrupt_ = true;\n"
            "    strip_syms_++, strip_noise_ += noise, strip_bad_ += (picture && bad_sym), strip_zero_ += zero_sym;\n"
            "    frame_pic_syms_++, frame_pic_bad_ += (picture && bad_sym);\n"
            "  }",
            1,
        )
        .replace(
            fc_strip_anchor,
            "    const bool passed_over = frame_corrupt_ || (2 * strip_noise_ > strip_syms_) || (strip_zero_ > 0);\n"
            "    if (passed_over) frame_corrupt_ = true;\n"
            "    if (fpv_diag_active())\n"
            "      fpv_diag_log_event(passed_over ? \"strip_skip\" : \"strip_emit\", m.name, row_out_, rows, n_cells_, size_t(rows) * m.row_cells(),\n"
            "                         frame_syms_, frame_pic_bad_, frame_noise_, frame_zero_, strip_syms_, strip_bad_, strip_noise_,\n"
            "                         evm_acc_ >= 0 ? 10 * std::log10(evm_acc_) : 0.0, sym_band_pow_, avg_band_pow_,\n"
            "                         frame_sched_, frame_corrupt_, consec_corrupt_, frames_, dropped_);\n"
            "    strip_syms_ = strip_noise_ = strip_bad_ = strip_zero_ = 0;",
            1,
        )
        .replace(
            fc_take_anchor,
            "  const int pic_from = ModeReader::tells(m)\n"
            "                           ? picture_.from()\n"
            "                           : std::max(m.picture_from, picture_.from() - 1);\n"
            "  const bool disguised_header = picture && inside && (e.err > 0.10f * na) && kinds_.loud_header_like(s);\n"
            "  if (!disguised_header && (picture || (inside && kinds_.faded_picture(s, e.inner))) && s >= frame_start_ + pic_from)\n"
            "    take_cells(ph, e.scale);",
            1,
        )
        .replace(
            fc_end_anchor,
            "  if ((frame_sched_ && 2 * frame_bad_ > frame_syms_) || 2 * frame_noise_ > frame_syms_) {\n"
            "    if (fpv_diag_active())\n"
            "      fpv_diag_log_event(\"frame_drop_noise\", m.name, row_out_, m.rows, n_cells_, m.stream(),\n"
            "                         frame_syms_, frame_pic_bad_, frame_noise_, frame_zero_, strip_syms_, strip_bad_, strip_noise_,\n"
            "                         evm_acc_ >= 0 ? 10 * std::log10(evm_acc_) : 0.0, sym_band_pow_, avg_band_pow_,\n"
            "                         frame_sched_, frame_corrupt_, consec_corrupt_, frames_, dropped_ + 1);\n"
            "    dropped_++;\n"
            "    return {};\n"
            "  }\n"
            "  const bool final_strip_bad = (strip_zero_ > 0) || (strip_syms_ > 0 && 2 * strip_noise_ > strip_syms_);\n"
            "  const bool cells_incomplete = (n_cells_ + size_t(m.unit.cells()) < m.stream());\n"
            "  const bool finished_early = (n_cells_ >= m.stream() && s < frame_start_ + m.frame);\n"
            "  if (frame_corrupt_ || final_strip_bad || cells_incomplete || finished_early) {\n"
            "    consec_corrupt_++;\n"
            "    if (fpv_diag_active())\n"
            "      fpv_diag_log_event(\"frame_drop_corrupt\", m.name, row_out_, m.rows, n_cells_, m.stream(),\n"
            "                         frame_syms_, frame_pic_bad_, frame_noise_, frame_zero_, strip_syms_, strip_bad_, strip_noise_,\n"
            "                         evm_acc_ >= 0 ? 10 * std::log10(evm_acc_) : 0.0, sym_band_pow_, avg_band_pow_,\n"
            "                         frame_sched_, frame_corrupt_, consec_corrupt_, frames_, dropped_ + 1);\n"
            "    dropped_++;\n"
            "    return {};\n"
            "  }\n"
            "  consec_corrupt_ = 0;\n"
            "  frames_++;\n"
            "  if (fpv_diag_active())\n"
            "    fpv_diag_log_event(\"frame_emit\", m.name, row_out_, m.rows, n_cells_, m.stream(),\n"
            "                       frame_syms_, frame_pic_bad_, frame_noise_, frame_zero_, strip_syms_, strip_bad_, strip_noise_,\n"
            "                       evm_acc_ >= 0 ? 10 * std::log10(evm_acc_) : 0.0, sym_band_pow_, avg_band_pow_,\n"
            "                       frame_sched_, frame_corrupt_, consec_corrupt_, frames_, dropped_);\n"
            "  return {row_out_, m.rows};",
            1,
        )
    )
    (out_dir / "frontend.cpp").write_text(fc_out, encoding="utf-8")


def patch_hdz_resample(root: pathlib.Path, out_dir: pathlib.Path) -> None:
    # Adaptive time-domain DC-notch 1-pole HPF inverse in hdz::Resampler.
    # RTL8822B applies a ~30 kHz DC-blocking HPF at f_40 = 0 Hz; when tuning off-center
    # (|offset_hz| >= 300 kHz, e.g. R8 shift_hz = +2 MHz), that notch lands on data carriers
    # and corrupts ~13 OFDM subcarriers per symbol.
    rh_src = (root / "third_party/kepyur/native/dsp/hdz/resample.h").read_text(encoding="utf-8")
    rh_dc_anchor = "  int dc_blocks_ = 0;"
    assert rh_dc_anchor in rh_src, "resample.h dc_blocks_ anchor missing"
    rh_out = rh_src.replace(
        rh_dc_anchor,
        "  int dc_blocks_ = 0;\n"
        "  int sum_n_ = 0;\n"
        "  bool hp_want_ = false;\n"
        "  bool hp_active_ = false;\n"
        "  bool hp_fixed_ = false;\n"
        "  int hp_cal_wait_ = 0;\n"
        "  int hp_off_streak_ = 0;\n"
        "  int hp_cal_warmup_ = 0;\n"
        "  int hp_cal_samples_ = 0;\n"
        "  double hp_fc_ = 0.0, hp_freg_ = 2000.0;\n"
        "  double hp_p_ = 0.0, hp_k_ = 0.0;\n"
        "  double hp_r_ = 0.0, hp_i_ = 0.0;\n"
        "  double lp1_r_ = 0.0, lp1_i_ = 0.0, lp2_r_ = 0.0, lp2_i_ = 0.0;\n"
        "  double cal_p1_ = 0.0, cal_p2_ = 0.0;",
        1,
    )
    (out_dir / "resample.h").write_text(rh_out, encoding="utf-8")

    rc_src = (root / "third_party/kepyur/native/dsp/hdz/resample.cpp").read_text(encoding="utf-8")
    rc_inc_anchor = "#include <complex>"
    rc_mix_anchor = (
        "// the same with (di, dq) taken off the input first\n"
        "void mix_dc(const int16_t *__restrict iq, const float *__restrict cr, const float *__restrict ci, float *__restrict xr, float *__restrict xi, int n, float di, float dq) {\n"
        "  for (int i = 0; i < n; i++) {\n"
        "    const float a = float(iq[2 * i]) - di, b = float(iq[2 * i + 1]) - dq;\n"
        "    xr[i] = a * cr[i] - b * ci[i], xi[i] = a * ci[i] + b * cr[i];\n"
        "  }\n"
        "}"
    )
    rc_ctor_anchor = (
        "  for (int ph = 0; ph < up_; ph++)\n"
        "    for (int k = 0; k < TAPS; k++) h_[size_t(ph) * TAPS + (TAPS - 1 - k)] = float(p[ph + up_ * k] * up_ / sum / 32768);\n"
        "}"
    )
    rc_dc_loop_anchor = (
        "    if (dc_) {\n"
        "      if (at == 0 && n_) {  // a whole BLOCK has been summed\n"
        "        const int k = std::min(++dc_blocks_, 64);\n"
        "        mean_i_ += (double(sum_i_) / BLOCK - mean_i_) / k, mean_q_ += (double(sum_q_) / BLOCK - mean_q_) / k;\n"
        "        sum_i_ = sum_q_ = 0, dc_blocks_ = k;\n"
        "      }\n"
        "      int32_t a = 0, b = 0;  // I + Q and I - Q over the flat I, Q, I, Q (as a loop over pairs it does not vectorise)\n"
        "      for (int k = 0; k < 2 * int(m); k++) a += iq[k], b += k & 1 ? -iq[k] : iq[k];\n"
        "      sum_i_ += (a + b) / 2, sum_q_ += (a - b) / 2;\n"
        "      mix_dc(iq, &osc_r_[at], &osc_i_[at], &re_[fill_], &im_[fill_], int(m), float(mean_i_), float(mean_q_));\n"
        "    } else {\n"
        "      mix(iq, &osc_r_[at], &osc_i_[at], &re_[fill_], &im_[fill_], int(m));\n"
        "    }"
    )
    for name, anc in [
        ("inc", rc_inc_anchor),
        ("mix_dc", rc_mix_anchor),
        ("ctor", rc_ctor_anchor),
        ("dc_loop", rc_dc_loop_anchor),
    ]:
        assert anc in rc_src, f"resample.cpp {name} anchor missing"

    rc_out = (
        rc_src.replace(
            rc_inc_anchor,
            "#include <complex>\n#include <cstdio>\n#include <cstdlib>",
            1,
        )
        .replace(
            rc_mix_anchor,
            rc_mix_anchor + "\n\n"
            "// DC removal + 1-pole IIR HPF inverse H_inv(z) = (1 - r z^-1) / (1 - p z^-1) = 1 + (p - r) z^-1 / (1 - p z^-1)\n"
            "void mix_dc_hpf(const int16_t *__restrict iq, const float *__restrict cr, const float *__restrict ci,\n"
            "                float *__restrict xr, float *__restrict xi, int n, double di, double dq,\n"
            "                double hp_p, double hp_k, double &hp_r, double &hp_i) {\n"
            "  for (int i = 0; i < n; i++) {\n"
            "    const double a = double(iq[2 * i]) - di;\n"
            "    const double b = double(iq[2 * i + 1]) - dq;\n"
            "    const float ac = float(a + hp_k * hp_r);\n"
            "    const float bc = float(b + hp_k * hp_i);\n"
            "    hp_r = hp_p * hp_r + a;\n"
            "    hp_i = hp_p * hp_i + b;\n"
            "    xr[i] = ac * cr[i] - bc * ci[i];\n"
            "    xi[i] = ac * ci[i] + bc * cr[i];\n"
            "  }\n"
            "}",
            1,
        )
        .replace(
            rc_ctor_anchor,
            "  for (int ph = 0; ph < up_; ph++)\n"
            "    for (int k = 0; k < TAPS; k++) h_[size_t(ph) * TAPS + (TAPS - 1 - k)] = float(p[ph + up_ * k] * up_ / sum / 32768);\n"
            "  if (std::fabs(offset_hz) >= 300e3) {\n"
            "    hp_want_ = true;\n"
            "    dc_ = true;\n"
            "    if (const char *freg_env = std::getenv(\"FPV_HDZ_HPF_FREG\")) {\n"
            "      const double fr = std::atof(freg_env);\n"
            "      if (fr > 0.0) hp_freg_ = std::clamp(fr, 100.0, 8000.0);\n"
            "    }\n"
            "    if (const char *env = std::getenv(\"FPV_HDZ_HPF_FC\")) {\n"
            "      const double fc_ov = std::atof(env);\n"
            "      hp_fixed_ = true;\n"
            "      if (fc_ov <= 0.0) {\n"
            "        hp_want_ = false;\n"
            "      } else {\n"
            "        const double fc = std::clamp(fc_ov, 1e3, 80e3);\n"
            "        const double r = std::exp(-2.0 * M_PI * fc / 40e6);\n"
            "        const double pp = std::exp(-2.0 * M_PI * hp_freg_ / 40e6);\n"
            "        hp_fc_ = fc;\n"
            "        hp_p_ = pp;\n"
            "        hp_k_ = pp - r;\n"
            "        hp_active_ = true;\n"
            "      }\n"
            "    }\n"
            "  }\n"
            "}",
            1,
        )
        .replace(
            rc_dc_loop_anchor,
            "    bool all_zero = false;\n"
            "    if ((dc_ || hp_want_) && m > 0 && iq[0] == 0 && iq[1] == 0 && iq[2 * m - 2] == 0 && iq[2 * m - 1] == 0) {\n"
            "      all_zero = true;\n"
            "      for (int k = 0; k < 2 * int(m); k++) {\n"
            "        if (iq[k] != 0) {\n"
            "          all_zero = false;\n"
            "          break;\n"
            "        }\n"
            "      }\n"
            "    }\n"
            "    if (all_zero) {\n"
            "      hp_r_ = hp_i_ = 0.0;\n"
            "      std::fill_n(&re_[fill_], m, 0.0f);\n"
            "      std::fill_n(&im_[fill_], m, 0.0f);\n"
            "    } else if (dc_) {\n"
            "      if (sum_n_ >= BLOCK) {\n"
            "        const int k = std::min(++dc_blocks_, 64);\n"
            "        mean_i_ += (double(sum_i_) / double(sum_n_) - mean_i_) / k;\n"
            "        mean_q_ += (double(sum_q_) / double(sum_n_) - mean_q_) / k;\n"
            "        sum_i_ = sum_q_ = sum_n_ = 0;\n"
            "        dc_blocks_ = k;\n"
            "      }\n"
            "      int32_t a = 0, b = 0;  // I + Q and I - Q over the flat I, Q, I, Q (as a loop over pairs it does not vectorise)\n"
            "      for (int k = 0; k < 2 * int(m); k++) a += iq[k], b += k & 1 ? -iq[k] : iq[k];\n"
            "      sum_i_ += (a + b) / 2, sum_q_ += (a - b) / 2;\n"
            "      sum_n_ += int(m);\n"
            "      if (hp_want_ && !hp_fixed_ && dc_blocks_ >= 2) {\n"
            "        if (hp_cal_wait_ > 0) {\n"
            "          hp_cal_wait_ = std::max(0, hp_cal_wait_ - int(m));\n"
            "        } else {\n"
            "          double en = 0.0;\n"
            "          for (int k = 0; k < 2 * int(m); k++) {\n"
            "            const double v = iq[k];\n"
            "            en += v * v;\n"
            "          }\n"
            "          // Require signal well above thermal noise floor (LA RMS >= ~20 at int16=LA*16).\n"
            "          if (en < 200000.0 * double(m)) {\n"
            "            hp_cal_warmup_ = hp_cal_samples_ = 0;\n"
            "            lp1_r_ = lp1_i_ = lp2_r_ = lp2_i_ = cal_p1_ = cal_p2_ = 0.0;\n"
            "            hp_cal_wait_ = 400000;  // retry in 10 ms\n"
            "          } else {\n"
            "            constexpr double kF1 = 30e3, kF2 = 300e3;\n"
            "            const double a1 = std::exp(-2.0 * M_PI * kF1 / 40e6), b1 = 1.0 - a1;\n"
            "            const double a2 = std::exp(-2.0 * M_PI * kF2 / 40e6), b2 = 1.0 - a2;\n"
            "            for (int k = 0; k < int(m); k++) {\n"
            "              const double xr = double(iq[2 * k]) - mean_i_;\n"
            "              const double xi = double(iq[2 * k + 1]) - mean_q_;\n"
            "              lp1_r_ = a1 * lp1_r_ + b1 * xr;\n"
            "              lp1_i_ = a1 * lp1_i_ + b1 * xi;\n"
            "              lp2_r_ = a2 * lp2_r_ + b2 * xr;\n"
            "              lp2_i_ = a2 * lp2_i_ + b2 * xi;\n"
            "              if (hp_cal_warmup_ < 4096) {\n"
            "                hp_cal_warmup_++;\n"
            "              } else {\n"
            "                cal_p1_ += lp1_r_ * lp1_r_ + lp1_i_ * lp1_i_;\n"
            "                cal_p2_ += lp2_r_ * lp2_r_ + lp2_i_ * lp2_i_;\n"
            "                hp_cal_samples_++;\n"
            "              }\n"
            "            }\n"
            "            if (hp_cal_samples_ >= 32 * 4096) {\n"
            "              const double g1 = (1.0 - a1) / (1.0 + a1);\n"
            "              const double g2 = (1.0 - a2) / (1.0 + a2);\n"
            "              const double R = (cal_p1_ / g1) / std::max(cal_p2_ / g2, 1e-30);\n"
            "              if (R < 0.88) {\n"
            "                const double fc_raw = kF1 * kF2 * (1.0 - R) / std::max(R * kF2 - kF1, 1.0);\n"
            "                const double fc_comp = std::clamp(fc_raw * 1.18, 5e3, 60e3);\n"
            "                hp_off_streak_ = 0;\n"
            "                if (!hp_active_) {\n"
            "                  hp_fc_ = fc_comp;\n"
            "                  const double r = std::exp(-2.0 * M_PI * hp_fc_ / 40e6);\n"
            "                  const double pp = std::exp(-2.0 * M_PI * hp_freg_ / 40e6);\n"
            "                  hp_p_ = pp;\n"
            "                  hp_k_ = pp - r;\n"
            "                  hp_r_ = hp_i_ = 0.0;\n"
            "                  hp_active_ = true;\n"
            "                  std::fprintf(stderr, \"hdz::Resampler: HPF inverse ON (R=%.3f fc=%.0f Hz f_reg=%.0f Hz)\\n\",\n"
            "                               R, hp_fc_, hp_freg_);\n"
            "                } else {\n"
            "                  const double prev = hp_fc_;\n"
            "                  hp_fc_ += 0.5 * (fc_comp - hp_fc_);\n"
            "                  hp_k_ = hp_p_ - std::exp(-2.0 * M_PI * hp_fc_ / 40e6);\n"
            "                  if (std::fabs(hp_fc_ - prev) >= 3000.0)\n"
            "                    std::fprintf(stderr, \"hdz::Resampler: HPF inverse track (R=%.3f fc=%.0f -> %.0f Hz)\\n\",\n"
            "                                 R, prev, hp_fc_);\n"
            "                }\n"
            "                hp_cal_wait_ = 10000000;  // 250 ms cooldown (~1.3% duty)\n"
            "              } else {\n"
            "                if (R >= 0.94 && hp_active_ && ++hp_off_streak_ >= 3) {\n"
            "                  hp_active_ = false;\n"
            "                  hp_r_ = hp_i_ = 0.0;\n"
            "                  hp_off_streak_ = 0;\n"
            "                  std::fprintf(stderr, \"hdz::Resampler: HPF inverse OFF (R=%.3f)\\n\", R);\n"
            "                }\n"
            "                hp_cal_wait_ = hp_active_ ? 10000000 : 2000000;  // 250 ms if on, 50 ms retry if off\n"
            "              }\n"
            "              hp_cal_warmup_ = hp_cal_samples_ = 0;\n"
            "              lp1_r_ = lp1_i_ = lp2_r_ = lp2_i_ = cal_p1_ = cal_p2_ = 0.0;\n"
            "            }\n"
            "          }\n"
            "        }\n"
            "      }\n"
            "      if (hp_active_ && dc_blocks_ >= 1) {\n"
            "        mix_dc_hpf(iq, &osc_r_[at], &osc_i_[at], &re_[fill_], &im_[fill_], int(m),\n"
            "                   mean_i_, mean_q_, hp_p_, hp_k_, hp_r_, hp_i_);\n"
            "      } else {\n"
            "        mix_dc(iq, &osc_r_[at], &osc_i_[at], &re_[fill_], &im_[fill_], int(m), float(mean_i_), float(mean_q_));\n"
            "      }\n"
            "    } else {\n"
            "      mix(iq, &osc_r_[at], &osc_i_[at], &re_[fill_], &im_[fill_], int(m));\n"
            "    }",
            1,
        )
    )
    (out_dir / "resample.cpp").write_text(rc_out, encoding="utf-8")


def patch_rules_and_blocks(root: pathlib.Path, out_dir: pathlib.Path) -> None:
    # kepyur rules.h (widen HDZero GainControl hysteresis to stop RTL8822B 8<->13 dB LNA step hunting
    # and allow negative attenuation gain on RTL8822B IGI 0x50..0x6E)
    # and blocks.cpp (conceal invalid reserved LUMA_TAB codes instead of emitting flat grey Y=128 8x8 blocks).
    # Copy companion headers/sources that use quoted #include "frontend.h" / "rules.h" / "radio.h" / "hdz.h"
    # into out_dir so EVERY translation unit sees the exact same patched structs and ABI.
    rh_src = (root / "third_party/kepyur/native/radio/rules.h").read_text(encoding="utf-8")
    rh_agc_anchor = "static constexpr double kTarget = 150, kLow = 85, kHigh = 260;  // rms"
    rh_ctor_anchor = "  explicit GainControl(double gain_db = 12, double max_db = 0) : gain_(gain_db), max_(max_db) {}"
    rh_mem_anchor = "  double gain_, max_;"
    assert rh_agc_anchor in rh_src, "rules.h GainControl anchor missing"
    assert rh_ctor_anchor in rh_src, "rules.h GainControl ctor anchor missing"
    assert rh_mem_anchor in rh_src, "rules.h GainControl member anchor missing"
    (out_dir / "rules.h").write_text(
        rh_src.replace(
            rh_agc_anchor,
            "static constexpr double kTarget = 150, kLow = 60, kHigh = 300;  // rms (14 dB hysteresis for 8822B LNA step)",
            1,
        )
        .replace(
            rh_ctor_anchor,
            "  explicit GainControl(double gain_db = 12, double max_db = 0, double min_db = 0)\n"
            "      : gain_(gain_db), max_(max_db), min_(min_db) {}",
            1,
        )
        .replace(
            rh_mem_anchor,
            "  double gain_, max_, min_ = 0.0;",
            1,
        ),
        encoding="utf-8",
    )

    rc_rules_src = (root / "third_party/kepyur/native/radio/rules.cpp").read_text(encoding="utf-8")
    rc_rules_anchor = "  const double g = std::clamp(gain_ + std::round(std::clamp(want, -kDown, kUp)), 0.0, max_);"
    assert rc_rules_anchor in rc_rules_src, "rules.cpp GainControl::update anchor missing"
    (out_dir / "rules.cpp").write_text(
        rc_rules_src.replace(
            rc_rules_anchor,
            "  const double g = std::clamp(gain_ + std::round(std::clamp(want, -kDown, kUp)), min_, max_);",
            1,
        ),
        encoding="utf-8",
    )

    bc_src = (root / "third_party/kepyur/native/dsp/hdz/blocks.cpp").read_text(encoding="utf-8")
    bc_sig_anchor = "template <int NB>\nvoid luma(const Bits &x, int32_t out[32]) {"
    bc_ret_anchor = (
        "  nxt = group(x, nxt, out, 16, 8, x.num(16, 3), HIGH_STEP);\n"
        "  group(x, nxt, out, 24, 8, x.num(19, 2), HIGH_STEP);\n"
        "}"
    )
    bc_call_anchor = (
        "      for (int j = 0; j < 2; j++) {\n"
        "        luma<LB>(block_bits<LC, LB>(unit + LC * j), coef);\n"
        "        idct<8, 32, 7, 6>(coef, 128.0f / 24576, &Y[0][u * 16 + 8 * j], W);\n"
        "        chroma<CB>(block_bits<CC, CB>(unit + 2 * LC + CC * j), coef);\n"
        "        idct<16, 16, 5, 4>(coef, 127.0f / 1920, j ? &Cr[0][u * 16] : &Cb[0][u * 16], W);\n"
        "      }"
    )
    for name, anc in [("luma_sig", bc_sig_anchor), ("luma_ret", bc_ret_anchor), ("rows_call", bc_call_anchor)]:
        assert anc in bc_src, f"blocks.cpp {name} anchor missing"
    bc_out = (
        bc_src.replace(
            bc_sig_anchor,
            "template <int NB>\nbool luma(const Bits &x, int32_t out[32]) {",
            1,
        )
        .replace(
            bc_ret_anchor,
            "  nxt = group(x, nxt, out, 16, 8, x.num(16, 3), HIGH_STEP);\n"
            "  group(x, nxt, out, 24, 8, x.num(19, 2), HIGH_STEP);\n"
            "  return lw.L >= 0;\n"
            "}",
            1,
        )
        .replace(
            bc_call_anchor,
            "      for (int j = 0; j < 2; j++) {\n"
            "        const int bx = u * 16 + 8 * j;\n"
            "        if (luma<LB>(block_bits<LC, LB>(unit + LC * j), coef)) {\n"
            "          idct<8, 32, 7, 6>(coef, 128.0f / 24576, &Y[0][bx], W);\n"
            "        } else if (bx >= 8) {\n"
            "          for (int i = 0; i < 8; i++) {\n"
            "            const float v = Y[i][bx - 1];\n"
            "            for (int k = 0; k < 8; k++) Y[i][bx + k] = v;\n"
            "          }\n"
            "        } else if (r > row0) {\n"
            "          const uint8_t *prev = rgbx + (size_t(r) * 8 - 1) * w * 4;\n"
            "          for (int k = 0; k < 8; k++) {\n"
            "            const uint8_t *px = prev + size_t(bx + k) * 4;\n"
            "            const float v = 0.299f * px[0] + 0.587f * px[1] + 0.114f * px[2] - 128.0f;\n"
            "            for (int i = 0; i < 8; i++) Y[i][bx + k] = v;\n"
            "          }\n"
            "        } else {\n"
            "          for (int i = 0; i < 8; i++)\n"
            "            for (int k = 0; k < 8; k++) Y[i][bx + k] = 0.0f;\n"
            "        }\n"
            "        chroma<CB>(block_bits<CC, CB>(unit + 2 * LC + CC * j), coef);\n"
            "        idct<16, 16, 5, 4>(coef, 127.0f / 1920, j ? &Cr[0][u * 16] : &Cb[0][u * 16], W);\n"
            "      }",
            1,
        )
    )
    (out_dir / "blocks.cpp").write_text(bc_out, encoding="utf-8")

    for rel in [
        "third_party/kepyur/native/radio/radio.h",
        "third_party/kepyur/native/dsp/hdz/hdz.h",
        "third_party/kepyur/native/dsp/hdz/hdz.cpp",
        "third_party/kepyur/native/dsp/hdz/blocks.h",
        "third_party/kepyur/native/dsp/hdz/mode.h",
        "third_party/kepyur/native/dsp/hdz/vec.h",
        "third_party/kepyur/native/dsp/hdz/select.h",
    ]:
        src_p = root / rel
        (out_dir / src_p.name).write_bytes(src_p.read_bytes())


def patch_session_cpp(root: pathlib.Path, out_dir: pathlib.Path) -> None:
    # wifi-sdr session.cpp (enable Jaguar2 fw_table_offload=3 on Windows for faster bring-up;
    # skip IQK and post-IQK trx reassert on macOS to avoid Darwin libusb EP0 crash on 0x0c08)
    sess_src = (root / "third_party/kepyur/third_party/wifi-sdr/src/session.cpp").read_text(encoding="utf-8")
    assert "#include <cstdio>" in sess_src, "session.cpp include anchor missing"
    assert "cfg.tuning.j3_runtime_thread = false;" in sess_src, "session.cpp j3_runtime_thread anchor missing"
    sess_out = sess_src.replace(
        "#include <cstdio>",
        "#include <cstdio>\n#include <cstdlib>",
        1,
    ).replace(
        "cfg.tuning.j3_runtime_thread = false;",
        "cfg.tuning.j3_runtime_thread = false;\n"
        "#ifdef _WIN32\n"
        "  cfg.tuning.fw_table_offload = 3;\n"
        "#endif\n"
        "#ifdef __APPLE__\n"
        "  /* MacBook Air + RTL8812BU: IQK reports done, then the next EP0 read of BB\n"
        "   * 0x0c08 fails with LIBUSB_ERROR_OTHER. A later retry of that transfer can\n"
        "   * crash in Darwin libusb after the device pointer is cleared. RX can open\n"
        "   * without IQK or the post-IQK TX/RX path re-assert. */\n"
        "  cfg.tuning.skip_iqk = true;\n"
        "  cfg.tuning.skip_trx_reassert = true;\n"
        "  std::fprintf(stderr, \"session: macOS skip Jaguar2 IQK and post-IQK trx reassert\\n\");\n"
        "#endif\n"
        "  if (const char *e = std::getenv(\"WSDR_FW_TABLE_OFLD\")) cfg.tuning.fw_table_offload = std::atoi(e);",
        1,
    ).replace(
        "_reg = std::make_unique<Reg>(h, _ss);",
        "_reg = std::make_unique<Reg>(h, _ss);\n"
        "  if (_ss && _chip == \"RTL8822B\") {\n"
        "    const uint8_t ff08_before = _reg->r8(0xFF08);\n"
        "    _reg->m8(0xFF08, 0x18, 0);\n"
        "    const uint8_t ff08_after = _reg->r8(0xFF08);\n"
        "    std::fprintf(stderr, \"session: RTL8822B USB3 link sleep disabled (0xFF08: 0x%02x -> 0x%02x)\\n\",\n"
        "                 ff08_before, ff08_after);\n"
        "  }",
        1,
    )
    (out_dir / "session.cpp").write_text(sess_out, encoding="utf-8")


def patch_win32_only(root: pathlib.Path, out_dir: pathlib.Path) -> None:
    # libusb 1.0.29 windows_winusb.c (WinUSB RAW_IO on LIBUSB_WINUSB_RAW_IO endpoints)
    ww_src = (root / "deps/libusb-src/libusb-1.0.29/libusb/os/windows_winusb.c").read_text(encoding="utf-8")
    ww_anchor = (
        "\t\tif (sub_api == SUB_API_LIBUSBK) {\n"
        "\t\t\tif (!WinUSBX[sub_api].SetPipePolicy(winusb_handle, endpoint_address,\n"
        "\t\t\t\tISO_ALWAYS_START_ASAP, sizeof(UCHAR), &policy))\n"
        "\t\t\t\tusbi_dbg(HANDLE_CTX(dev_handle), \"failed to enable ISO_ALWAYS_START_ASAP for endpoint %02X\", endpoint_address);\n"
        "\t\t}\n"
    )
    assert ww_anchor in ww_src, "windows_winusb.c ISO_ALWAYS_START_ASAP anchor missing"
    ww_patch = (
        "\n"
        "\t\t/* FPV-QuadRX (from scerstt/PlayRX): WinUSB RAW_IO on endpoints listed in LIBUSB_WINUSB_RAW_IO. */\n"
        "\t\tif ((endpoint_address & LIBUSB_ENDPOINT_IN) && sub_api == SUB_API_WINUSB) {\n"
        "\t\t\tconst char *list = getenv(\"LIBUSB_WINUSB_RAW_IO\");\n"
        "\t\t\tfor (const char *p = list; p && *p;) {\n"
        "\t\t\t\tchar *end;\n"
        "\t\t\t\tconst unsigned long ep = strtoul(p, &end, 0);\n"
        "\t\t\t\tif (end == p)\n"
        "\t\t\t\t\tbreak;\n"
        "\t\t\t\tif (ep == endpoint_address) {\n"
        "\t\t\t\t\tUCHAR raw_io = 1;\n"
        "\t\t\t\t\tif (WinUSBX[sub_api].SetPipePolicy(winusb_handle, endpoint_address, RAW_IO, sizeof(UCHAR), &raw_io)) {\n"
        "\t\t\t\t\t\tusbi_info(HANDLE_CTX(dev_handle), \"RAW_IO enabled on endpoint %02X\", endpoint_address);\n"
        "\t\t\t\t\t\tfprintf(stderr, \"libusb: WinUSB RAW_IO enabled on EP 0x%02X\\n\", endpoint_address);\n"
        "\t\t\t\t\t} else {\n"
        "\t\t\t\t\t\tconst unsigned long err = (unsigned long)GetLastError();\n"
        "\t\t\t\t\t\tusbi_warn(HANDLE_CTX(dev_handle), \"failed to enable RAW_IO on endpoint %02X (error %lu)\", endpoint_address, err);\n"
        "\t\t\t\t\t\tfprintf(stderr, \"libusb: WARNING failed to enable WinUSB RAW_IO on EP 0x%02X (error %lu)\\n\", endpoint_address, err);\n"
        "\t\t\t\t\t}\n"
        "\t\t\t\t}\n"
        "\t\t\t\tp = (*end == ',') ? end + 1 : end;\n"
        "\t\t\t}\n"
        "\t\t}\n"
    )
    (out_dir / "windows_winusb.c").write_text(ww_src.replace(ww_anchor, ww_anchor + ww_patch, 1), encoding="utf-8")

    # devourer RtlJaguar2Device.cpp (wait 100 ms after IQK trigger for settle on Windows)
    j2_src = (
        root / "third_party/kepyur/third_party/wifi-sdr/external/devourer/src/jaguar2/RtlJaguar2Device.cpp"
    ).read_text(encoding="utf-8")
    j2_anchor = "    _cal->iqk_trigger(channel.Channel <= 14);\n"
    assert j2_anchor in j2_src, "RtlJaguar2Device.cpp iqk_trigger anchor missing"
    j2_out = j2_src.replace(
        j2_anchor,
        j2_anchor + "    std::this_thread::sleep_for(std::chrono::milliseconds(100));\n",
        1,
    )
    (out_dir / "RtlJaguar2Device.cpp").write_text(j2_out, encoding="utf-8")

    # libusb 1.0.29 windows_common.c (boost IOCP thread priority + MMCSS "Pro Audio" + batched GetQueuedCompletionStatusEx)
    wc_src = (root / "deps/libusb-src/libusb-1.0.29/libusb/os/windows_common.c").read_text(encoding="utf-8")
    wc_start_anchor = "\tusbi_dbg(ctx, \"I/O completion thread started\");\n"
    wc_exit_anchor = "\tusbi_dbg(ctx, \"I/O completion thread exiting\");\n"
    wc_fn_anchor = "\tbool found;\n"
    wc_loop_start = "\twhile (true) {\n\t\toverlapped = NULL;\n\t\tif (!GetQueuedCompletionStatus(iocp, &num_bytes, &completion_key, &overlapped, INFINITE) && (overlapped == NULL)) {"
    wc_loop_end = "\t\tusbi_signal_transfer_completion(itransfer);\n\t}\n"
    assert wc_start_anchor in wc_src, "windows_common.c start anchor missing"
    assert wc_exit_anchor in wc_src, "windows_common.c exit anchor missing"
    assert wc_fn_anchor in wc_src, "windows_common.c bool found anchor missing"
    assert wc_loop_start in wc_src, "windows_common.c loop start anchor missing"
    assert wc_loop_end in wc_src, "windows_common.c loop end anchor missing"
    i_start = wc_src.index(wc_loop_start)
    i_end = wc_src.index(wc_loop_end, i_start) + len(wc_loop_end)
    wc_batched_loop = (
        "\twhile (true) {\n"
        "\t\tOVERLAPPED_ENTRY entries[64];\n"
        "\t\tULONG removed = 0;\n"
        "\t\tstruct usbi_transfer *completed[64];\n"
        "\t\tULONG n_completed = 0;\n"
        "\t\tbool quit = false;\n"
        "\t\tstruct libusb_device_handle *locked_handle = NULL;\n"
        "\t\tstruct windows_device_handle_priv *locked_priv = NULL;\n"
        "\n"
        "\t\tif (!GetQueuedCompletionStatusEx(iocp, entries, 64, &removed, INFINITE, FALSE)) {\n"
        "\t\t\tusbi_err(ctx, \"GetQueuedCompletionStatusEx failed: %s\", windows_error_str(0));\n"
        "\t\t\tbreak;\n"
        "\t\t}\n"
        "\n"
        "\t\tusbi_mutex_lock(&ctx->open_devs_lock);\n"
        "\t\tfor (ULONG i = 0; i < removed; i++) {\n"
        "\t\t\toverlapped = entries[i].lpOverlapped;\n"
        "\t\t\tcompletion_key = entries[i].lpCompletionKey;\n"
        "\t\t\tnum_bytes = entries[i].dwNumberOfBytesTransferred;\n"
        "\t\t\tif (overlapped == NULL) {\n"
        "\t\t\t\tif (completion_key != (ULONG_PTR)ctx)\n"
        "\t\t\t\t\tusbi_err(ctx, \"program assertion failed - overlapped is NULL\");\n"
        "\t\t\t\tquit = true;\n"
        "\t\t\t\tcontinue;\n"
        "\t\t\t}\n"
        "\t\t\tdev_handle = (struct libusb_device_handle *)completion_key;\n"
        "\t\t\tif (dev_handle != locked_handle) {\n"
        "\t\t\t\tif (locked_handle) {\n"
        "\t\t\t\t\tusbi_mutex_unlock(&locked_handle->lock);\n"
        "\t\t\t\t\tlocked_handle = NULL;\n"
        "\t\t\t\t\tlocked_priv = NULL;\n"
        "\t\t\t\t}\n"
        "\t\t\t\tfor_each_open_device(ctx, opened_device_handle) {\n"
        "\t\t\t\t\tif (dev_handle == opened_device_handle) {\n"
        "\t\t\t\t\t\tlocked_handle = dev_handle;\n"
        "\t\t\t\t\t\tlocked_priv = usbi_get_device_handle_priv(dev_handle);\n"
        "\t\t\t\t\t\tusbi_mutex_lock(&locked_handle->lock);\n"
        "\t\t\t\t\t\tbreak;\n"
        "\t\t\t\t\t}\n"
        "\t\t\t\t}\n"
        "\t\t\t}\n"
        "\t\t\tif (!locked_handle) {\n"
        "\t\t\t\tusbi_dbg(ctx, \"ignoring overlapped %p for closed handle %p\", overlapped, dev_handle);\n"
        "\t\t\t\tcontinue;\n"
        "\t\t\t}\n"
        "\t\t\tfound = false;\n"
        "\t\t\ttransfer_priv = NULL;\n"
        "\t\t\tlist_for_each_entry(transfer_priv, &locked_priv->active_transfers, list, struct windows_transfer_priv) {\n"
        "\t\t\t\tif (overlapped == &transfer_priv->overlapped) {\n"
        "\t\t\t\t\tlist_del(&transfer_priv->list);\n"
        "\t\t\t\t\tfound = true;\n"
        "\t\t\t\t\tbreak;\n"
        "\t\t\t\t}\n"
        "\t\t\t}\n"
        "\t\t\tif (!found) {\n"
        "\t\t\t\tusbi_dbg(ctx, \"ignoring overlapped %p for handle %p\", overlapped, dev_handle);\n"
        "\t\t\t\tcontinue;\n"
        "\t\t\t}\n"
        "\t\t\titransfer = TRANSFER_PRIV_TO_USBI_TRANSFER(transfer_priv);\n"
        "\t\t\tusbi_dbg(ctx, \"transfer %p completed, length %lu\",\n"
        "\t\t\t\t USBI_TRANSFER_TO_LIBUSB_TRANSFER(itransfer), ULONG_CAST(num_bytes));\n"
        "\t\t\tcompleted[n_completed++] = itransfer;\n"
        "\t\t}\n"
        "\t\tif (locked_handle)\n"
        "\t\t\tusbi_mutex_unlock(&locked_handle->lock);\n"
        "\t\tusbi_mutex_unlock(&ctx->open_devs_lock);\n"
        "\n"
        "\t\tfor (ULONG k = 0; k < n_completed; k++)\n"
        "\t\t\tusbi_signal_transfer_completion(completed[k]);\n"
        "\t\tif (quit)\n"
        "\t\t\tbreak;\n"
        "\t}\n"
    )
    wc_out = wc_src[:i_start] + wc_batched_loop + wc_src[i_end:]
    wc_out = wc_out.replace(
        wc_fn_anchor,
        "\tbool found;\n"
        "\tHMODULE avrt = NULL;\n"
        "\tHANDLE mmcss_handle = NULL;\n"
        "\tBOOL (WINAPI *av_rev)(HANDLE) = NULL;\n",
        1,
    ).replace(
        wc_start_anchor,
        wc_start_anchor +
        "\tSetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);\n"
        "\tavrt = LoadLibraryW(L\"avrt.dll\");\n"
        "\tif (avrt) {\n"
        "\t\tHANDLE (WINAPI *av_set)(LPCWSTR, LPDWORD) = (HANDLE (WINAPI *)(LPCWSTR, LPDWORD))GetProcAddress(avrt, \"AvSetMmThreadCharacteristicsW\");\n"
        "\t\tav_rev = (BOOL (WINAPI *)(HANDLE))GetProcAddress(avrt, \"AvRevertMmThreadCharacteristics\");\n"
        "\t\tif (av_set) {\n"
        "\t\t\tDWORD mmcss_idx = 0;\n"
        "\t\t\tmmcss_handle = av_set(L\"Pro Audio\", &mmcss_idx);\n"
        "\t\t}\n"
        "\t}\n",
        1,
    ).replace(
        wc_exit_anchor,
        "\tif (mmcss_handle && av_rev)\n"
        "\t\tav_rev(mmcss_handle);\n" + wc_exit_anchor,
        1,
    )
    (out_dir / "windows_common.c").write_text(wc_out, encoding="utf-8")

    # devourer UsbTransport.cpp (keep EP0 writes synchronous on Windows unless DEVOURER_USB_PIPELINE=1)
    ut_src = (root / "third_party/kepyur/third_party/wifi-sdr/external/devourer/src/UsbTransport.cpp").read_text(encoding="utf-8")
    ut_anchor = "  if (_aw_abandoned)\n    return;\n"
    assert ut_anchor in ut_src, "UsbTransport.cpp _aw_abandoned anchor missing"
    ut_patch = (
        "#ifdef _WIN32\n"
        "  {\n"
        "    const char *p = std::getenv(\"DEVOURER_USB_PIPELINE\");\n"
        "    if (!p || std::strcmp(p, \"1\") != 0)\n"
        "      return;\n"
        "  }\n"
        "#endif\n"
    )
    (out_dir / "UsbTransport.cpp").write_text(ut_src.replace(ut_anchor, ut_anchor + ut_patch, 1), encoding="utf-8")


def apply_all(root: pathlib.Path, out_dir: pathlib.Path, win32: bool = False) -> None:
    out_dir.mkdir(parents=True, exist_ok=True)
    patch_receiver_cpp(root, out_dir)
    patch_watch_analog_cpp(root, out_dir)
    patch_watch_hdz_cpp(root, out_dir)
    patch_radio_cpp(root, out_dir, win32=win32)
    patch_hdz_resample(root, out_dir)
    patch_hdz_datalink(root, out_dir)
    patch_hdz_symbol_kind(root, out_dir)
    patch_hdz_frontend(root, out_dir)
    patch_rules_and_blocks(root, out_dir)
    patch_session_cpp(root, out_dir)
    if win32:
        patch_win32_only(root, out_dir)


def main() -> int:
    parser = argparse.ArgumentParser(description="Apply FPV-QuadRX third-party source patches")
    parser.add_argument("--root", type=pathlib.Path, default=pathlib.Path(__file__).resolve().parent.parent,
                        help="Project root directory (default: parent of scripts/)")
    parser.add_argument("--out", type=pathlib.Path, required=True,
                        help="Output directory for patched files (e.g. build/patched)")
    parser.add_argument("--win32", action="store_true",
                        help="Also apply Windows-only patches (libusb RAW_IO/IOCP, devourer sync EP0, session.cpp)")
    args = parser.parse_args()
    apply_all(args.root.resolve(), args.out.resolve(), win32=args.win32)
    return 0


if __name__ == "__main__":
    sys.exit(main())
