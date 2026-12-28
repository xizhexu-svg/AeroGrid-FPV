// SPDX-License-Identifier: GPL-2.0-only
// Unit tests for channel parsing and Radio::status_json() parser (no hardware required).
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

#include "bank_assembler.h"
#include "blocks.h"
#include "channels.h"
#include "config.h"
#include "picture_hooks.h"
#include "receiver.h"
#include "recorder.h"
#include "resample.h"
#include "rules.h"
#include "status_parse.h"
#include "symbol_kind.h"
#include "usb_devices.h"

static void test_channels() {
  double mhz = 0;
  fpv::ChannelRef ref;

  assert(fpv::parse_channel_or_mhz("R4", mhz, &ref));
  assert(std::fabs(mhz - 5769.0) < 1e-6);
  assert(ref.name() == "R4");

  assert(fpv::parse_channel_or_mhz("f3", mhz, &ref));
  assert(std::fabs(mhz - 5780.0) < 1e-6);
  assert(ref.name() == "F3");

  assert(fpv::parse_channel_or_mhz("L1", mhz, &ref));
  assert(std::fabs(mhz - 5362.0) < 1e-6);
  assert(ref.name() == "L1");

  assert(fpv::parse_channel_or_mhz("5820", mhz, &ref));
  assert(std::fabs(mhz - 5820.0) < 1e-6);
  assert(ref.name() == "F5");

  assert(!fpv::parse_channel_or_mhz("", mhz));
  assert(!fpv::parse_channel_or_mhz("Z9", mhz));
  assert(!fpv::parse_channel_or_mhz("2400", mhz));
  assert(!fpv::parse_channel_or_mhz("abc", mhz));
}

static void test_status_parse_analog() {
  const std::string json =
      R"({"open":true,"usb3":true,"chip":"RTL8822B","rx_state":"streaming","rx_error":"","last_fault":"",)"
      R"("mode":"watch","freq_hz":5780000000,"watch_hz":5780000000,"watch_kind":"analog","fs":20000000,)"
      R"("banks":1234,"dropped":0,"decode_dropped":0,"restarts":0,"reopens":0,"usb_unstable":false,)"
      R"("dsp_load":0.15,"antennas":2,"gain_db":15,"gain_auto":true,"watch_msps":20,"fallback":false,)"
      R"("watch":{"kind":"analog","mhz":5780,"name":"F3","locked":true,"fps":59.9,"bars":4,"antennas":2,)"
      R"("latency_ms":9.4,"load":0.22,"dropped":2,"usb":"ok"},)"
      R"("decode_load":0.22,"ant_snr_db":[14.2,11.8],"snr_db":28.5,)"
      R"("video":{"locked":true,"holding":false,"filter_mhz":0,"lock":0.97,"std":"NTSC","fps":59.9,)"
      R"("acquisitions":1,"losses":0,"rephases":0,"colour":true},"test":null,"pilots":[]})";

  const fpv::RadioStatus st = fpv::parse_radio_status(json);
  assert(st.open);
  assert(st.usb3);
  assert(st.chip == "RTL8822B");
  assert(st.mode == "watch");
  assert(st.watch_kind == "analog");
  assert(st.watch_name == "F3");
  assert(st.watch_locked);
  assert(st.watch_bars == 4);
  assert(std::fabs(st.watch_fps - 59.9) < 0.01);
  assert(std::fabs(st.watch_latency_ms - 9.4) < 0.01);
  assert(st.watch_dropped == 2);
  assert(st.gain_auto);
  assert(std::fabs(st.gain_db - 15.0) < 0.01);
  assert(st.have_ant_snr);
  assert(std::fabs(st.ant_snr_a - 14.2) < 0.01);
  assert(std::fabs(st.ant_snr_b - 11.8) < 0.01);
  assert(st.std_name == "NTSC");
  assert(st.colour);
  assert(!st.holding);
}

static void test_status_parse_hdz_and_scan() {
  const std::string json =
      R"({"open":true,"usb3":true,"chip":"RTL8822B","mode":"scan","scan_step":5,"scan_steps":20,)"
      R"("bank_drops":123,"watch_kind":"hdzero","hdz_format":"720p60","hdz_decoded":true,"aspect":"16:9","ant_active":1})";
  const fpv::RadioStatus st = fpv::parse_radio_status(json);
  assert(st.mode == "scan");
  assert(st.scan_step == 5);
  assert(st.scan_steps == 20);
  assert(st.bank_drops == 123);
  assert(st.watch_kind == "hdzero");
  assert(st.hdz_format == "720p60");
  assert(st.aspect == "16:9");
  assert(st.ant_active == 1);
  assert(st.antennas == 1);  // missing antennas defaults to 1
}

static void test_status_parse_hdz_link() {
  const std::string json =
      R"({"open":true,"mode":"watch","watch_kind":"hdzero","link":{"packets":655,"bad":2,"fc":"BTFL","format_code":1,"cols":50,"rows":18,"vtx_temp":140}})";
  const fpv::RadioStatus st = fpv::parse_radio_status(json);
  assert(st.link_fc == "BTFL");
  assert(st.link_cols == 50);
  assert(st.link_rows == 18);
  assert(st.link_packets == 655);
  assert(st.link_bad == 2);
  assert(st.link_vtx_temp == 140);
}

static void test_status_parse_antennas() {
  const std::string one =
      R"({"open":true,"mode":"watch","watch_kind":"hdzero","antennas":1,"gain_db":12,)"
      R"("watch":{"kind":"hdzero","name":"R2","locked":false,"fps":0,"bars":0,"antennas":1}})";
  const fpv::RadioStatus st1 = fpv::parse_radio_status(one);
  assert(st1.antennas == 1);
  assert(st1.gain_db == 12.0);

  const std::string two =
      R"({"open":true,"mode":"watch","watch_kind":"hdzero","antennas":2,"gain_db":0,)"
      R"("level_a":28.9,"watch":{"kind":"hdzero","name":"R2","locked":true,"fps":16,"bars":2,"antennas":2}})";
  const fpv::RadioStatus st2 = fpv::parse_radio_status(two);
  assert(st2.antennas == 2);
  assert(st2.watch_locked);
  assert(st2.level_a == 28.9);

  // 004123 jittered because runtime _ants resets to 1 on watch restart.
  // Reported watch antennas must stay at the configured path count.
  assert(fpv::reported_watch_antennas(true, 2, false, 1) == 2);
  assert(fpv::reported_watch_antennas(true, 2, false, 2) == 2);
}

static void test_png_and_dvr() {
  namespace fs = std::filesystem;
  const fs::path tmp_dir = fs::temp_directory_path() / "fpv_display_unit_tests";
  std::error_code ec;
  fs::create_directories(tmp_dir, ec);

  // 1. PNG screenshot roundtrip header check
  const int w = 64, h = 48;
  std::vector<uint8_t> rgba(static_cast<size_t>(w) * h * 4, 0xff);
  for (int y = 0; y < h; y++) {
    for (int x = 0; x < w; x++) {
      const size_t i = (static_cast<size_t>(y) * w + x) * 4;
      rgba[i + 0] = static_cast<uint8_t>(x * 4);
      rgba[i + 1] = static_cast<uint8_t>(y * 5);
      rgba[i + 2] = 128;
      rgba[i + 3] = 255;
    }
  }
  const fs::path png_path = tmp_dir / "test_shot.png";
  std::string err;
  assert(fpv::save_png_rgba(png_path.string(), rgba.data(), w, h, &err));
  assert(fs::exists(png_path));
  assert(fs::file_size(png_path) > 64);
  {
    std::ifstream in(png_path, std::ios::binary);
    uint8_t sig[8] = {};
    in.read(reinterpret_cast<char *>(sig), 8);
    assert(sig[0] == 137 && sig[1] == 'P' && sig[2] == 'N' && sig[3] == 'G');
  }

  // 2. DVR MP4 recording (if ffmpeg is installed on this machine)
  if (!fpv::find_ffmpeg().empty()) {
    const fs::path mp4_path = tmp_dir / "test_dvr.mp4";
    fpv::DvrRecorder rec;
    assert(rec.start(mp4_path.string(), w, h, 30, "4:3", &err));
    for (int f = 0; f < 10; f++) {
      rgba[0] = static_cast<uint8_t>(f * 20);
      rec.push_frame(rgba.data(), w, h);
    }
    rec.stop();
    assert(rec.last_error().empty());
    assert(fs::exists(mp4_path));
    assert(fs::file_size(mp4_path) > 256);
  }

  fs::remove_all(tmp_dir, ec);
}

static void test_user_config() {
  namespace fs = std::filesystem;
  const fs::path cfg_path = fs::temp_directory_path() / "fpv_display_unit_tests_cfg" / "config.ini";
  std::error_code ec;
  fs::remove_all(cfg_path.parent_path(), ec);

  fpv::UserConfig w;
  w.has_last_channel = true;
  w.last_mhz = 5780.0;
  w.last_kind = "hdzero";
  w.diversity = "best";
  w.comb = false;
  w.smooth_lines = true;
  w.undc = false;
  w.strips = true;
  w.rate_msps = 20;
  w.gain_auto = false;
  w.gain_db = 12.0;
  w.hud_visible = false;
  assert(fpv::save_user_config(cfg_path.string(), w));

  fpv::UserConfig r;
  assert(fpv::load_user_config(cfg_path.string(), r));
  assert(r.has_last_channel);
  assert(std::fabs(r.last_mhz - 5780.0) < 1e-6);
  assert(r.last_kind == "hdzero");
  assert(r.diversity == "best");
  assert(r.comb == false);
  assert(r.smooth_lines == true);
  assert(r.undc == false);
  assert(r.strips == true);
  assert(r.rate_msps == 20);
  assert(r.gain_auto == false);
  assert(std::fabs(r.gain_db - 12.0) < 1e-6);
  assert(r.hud_visible == false);

  fs::remove_all(cfg_path.parent_path(), ec);
}

static void test_usb_adapter_formatting() {
  assert(fpv::known_adapter_model(0x2357, 0x0138, 0xb812) == "TP-Link Archer T3U Plus");
  assert(fpv::known_adapter_model(0x2357, 0x0115, 0xb812) == "TP-Link Archer T4U v3");
  assert(fpv::known_adapter_model(0x0bda, 0xb812, 0xb812) == "Realtek RTL8812BU Generic");
  fpv::UsbAdapterInfo info;
  info.index = 0;
  info.vid = 0x2357;
  info.pid = 0x0138;
  info.rtl_pid = 0xb812;
  info.bus = 2;
  info.port = "2.2";
  info.superspeed = true;
  info.chip_name = "RTL8822BU (8812BU)";
  info.model_name = "TP-Link Archer T3U Plus";
  info.continuous_video_capable = true;
  const std::string line = fpv::format_usb_adapter(info);
  assert(line.find("TP-Link Archer T3U Plus") != std::string::npos);
  assert(line.find("2357:0138") != std::string::npos);
  assert(line.find("USB 3 SuperSpeed") != std::string::npos);
}

static std::vector<uint8_t> make_data_pkt(uint8_t seed_byte) {
  std::vector<uint8_t> pkt(24 + wsdr::Stream8822b::kChunk);
  wsdr::BankAssembler::make_desc(pkt.data(), wsdr::Stream8822b::kChunk);
  for (size_t i = 0; i < wsdr::Stream8822b::kChunk; i++) {
    pkt[24 + i] = static_cast<uint8_t>(seed_byte + (i & 0x7f));
  }
  return pkt;
}

static std::vector<uint8_t> make_trailer_pkt(uint32_t seq, uint32_t target5, uint32_t start5,
                                             const uint32_t taken5[4], uint32_t end5, uint32_t pulses = 0,
                                             uint32_t skipped = 0, uint8_t prefix_fill = 0x42) {
  std::vector<uint8_t> pkt(24 + wsdr::Stream8822b::kTrailerPayload, 0);
  wsdr::BankAssembler::make_desc(pkt.data(), wsdr::Stream8822b::kTrailerPayload);
  std::memset(pkt.data() + 24, prefix_fill, wsdr::Stream8822b::kPrefix);
  wsdr::TrailerStamps ts{};
  ts.seq = seq;
  ts.target5 = target5;
  ts.start5 = start5;
  ts.end5 = end5;
  ts.reserved[0] = pulses;
  for (int k = 0; k < 4; k++) ts.reserved[1 + k] = taken5[k];
  ts.skipped = skipped;
  std::memcpy(pkt.data() + 24 + wsdr::Stream8822b::kPrefix, &ts, sizeof ts);
  return pkt;
}

static void test_bank_assembler_unwedge_and_recovery() {
  // 1. Auto-arming unwedge hook behavior.
  fpv_set_usb_unwedge_us(-1);
  assert(fpv_effective_unwedge_us(false) == 0);
#ifdef _WIN32
  assert(fpv_effective_unwedge_us(true) == 100u);
#endif
  fpv_set_usb_unwedge_us(100);
  assert(fpv_effective_unwedge_us(true) == 100);
  assert(fpv_effective_unwedge_us(false) == 0);
  fpv_set_usb_unwedge_us(0);
  assert(fpv_effective_unwedge_us(true) == 0);
  fpv_set_usb_unwedge_us(-1);

  // 2. Normal 40 MS/s bank + freed wedged packet at K=8192 and K=6144 with per-part deadline check.
  wsdr::StreamCfg cfg;
  cfg.la.rate_sel = 1;  // 40 MS/s: period5 = 1024 (204.8 us)
  cfg.guard_us = 4;     // guard5 = 20
  cfg.drop_late = true;
  uint32_t drop_cb_count = 0;
  cfg.on_drop = [&](uint32_t, const std::string &) { drop_cb_count++; };

  wsdr::StreamStats st;
  wsdr::BankAssembler as(cfg, st);
  const uint32_t period5 = 1024;

  // Helper to feed a clean bank at seq.
  auto feed_clean_bank = [&](uint32_t seq, uint32_t pulses = 0, uint32_t skipped = 0) {
    const uint32_t due = 100000 + seq * period5;
    for (int k = 0; k < 4; k++) {
      auto p = make_data_pkt(static_cast<uint8_t>(seq * 7 + k));
      assert(!as.feed(p.data(), static_cast<int>(p.size())));
    }
    const uint32_t taken[4] = {due + 215, due + 430, due + 645, due + 860};
    auto trl = make_trailer_pkt(seq, due, due + 5, taken, due + 870, pulses, skipped);
    assert(as.feed(trl.data(), static_cast<int>(trl.size())));
    assert(as.info().seq == seq);
  };

  // Warm up past grace window (banks 0..4).
  for (uint32_t s = 0; s < 5; s++) feed_clean_bank(s);
  assert(st.banks == 5);
  assert(st.drops == 0);

  // Bank 5: simulate an on-chip C2H unwedge pulse on part 0 (K = 8192):
  // transfer 1 = 16384 bytes (first 8192 bytes of packet 0, then packet 0 starts again at offset 8192)
  // transfer 2 = 8184 bytes (remainder of packet 0)
  // Bank finishes at 280 us after due (1400 fifths), which is > 200.8 us whole-bank budget
  // but EVERY part started ahead of adc_back5 - 20 us, so it MUST pass whole with 0 drops!
  {
    const uint32_t seq = 5;
    const uint32_t due = 100000 + seq * period5;
    auto p0 = make_data_pkt(0x50);
    std::vector<uint8_t> t1(16384);
    std::memcpy(t1.data(), p0.data(), 8192);
    std::memcpy(t1.data() + 8192, p0.data(), 8192);
    std::vector<uint8_t> t2(8192 - 8);
    std::memcpy(t2.data(), p0.data() + 8192, 8192 - 8);

    assert(!as.feed(t1.data(), static_cast<int>(t1.size())));
    assert(as.holding());
    assert(!as.feed(t2.data(), static_cast<int>(t2.size())));
    assert(!as.holding());
    assert(as.mended() == 1);

    for (int k = 1; k < 4; k++) {
      auto pk = make_data_pkt(static_cast<uint8_t>(0x50 + k));
      assert(!as.feed(pk.data(), static_cast<int>(pk.size())));
    }
    // Part 0 took ~155 us (775 fifths) due to 100 us unwedge pulse + 10 us pulse + 45 us resend.
    // Parts 1, 2, 3 start at 155, 198, 241 us; end at 284 us (1420 fifths).
    const uint32_t taken[4] = {due + 775, due + 990, due + 1205, due + 1420};
    auto trl = make_trailer_pkt(seq, due, due + 5, taken, due + 1425, /*pulses=*/1, /*skipped=*/0);
    assert(as.feed(trl.data(), static_cast<int>(trl.size())));
    assert(as.info().seq == 5);
    assert(as.rx_pulses() == 1);
    assert(st.drops == 0);
    // Verify reassembled payload matches p0 byte-for-byte.
    assert(std::memcmp(as.bank() + wsdr::BankAssembler::chunk_off(0), p0.data() + 24,
                       wsdr::Stream8822b::kChunk) == 0);
  }

  // Bank 6 skipped by on-chip skip5, bank 7 arrives whole with skipped=1 -> 1 drop, bank 7 delivered whole!
  feed_clean_bank(7, /*pulses=*/1, /*skipped=*/1);
  assert(st.skipped == 1);
  assert(st.drops == 1);
  assert(drop_cb_count == 1);

  // Bank 8: duplicate data packet after part 1 -> skipped as stray, bank still whole!
  {
    const uint32_t seq = 8;
    const uint32_t due = 100000 + seq * period5;
    auto p0 = make_data_pkt(0x80);
    auto p1 = make_data_pkt(0x81);
    auto p2 = make_data_pkt(0x82);
    auto p3 = make_data_pkt(0x83);
    assert(!as.feed(p0.data(), static_cast<int>(p0.size())));
    assert(!as.feed(p1.data(), static_cast<int>(p1.size())));
    assert(!as.feed(p1.data(), static_cast<int>(p1.size())));  // duplicate of part 1!
    assert(as.duplicates() == 1);
    assert(!as.feed(p2.data(), static_cast<int>(p2.size())));
    assert(!as.feed(p3.data(), static_cast<int>(p3.size())));
    const uint32_t taken[4] = {due + 215, due + 430, due + 645, due + 860};
    auto trl = make_trailer_pkt(seq, due, due + 5, taken, due + 870, 1, 1);
    assert(as.feed(trl.data(), static_cast<int>(trl.size())));
    assert(as.info().seq == 8);
  }

  // Bank 9: cut-short packet (K = 15360 with non-matching start) -> bank 9 dropped cleanly, bank 10 whole!
  {
    const uint32_t seq = 9;
    const uint32_t due = 100000 + seq * period5;
    auto p0 = make_data_pkt(0x90);
    auto p1 = make_data_pkt(0x91);
    std::vector<uint8_t> t1(16384);
    std::memcpy(t1.data(), p0.data(), 15360);
    std::memcpy(t1.data() + 15360, p1.data(), 1024);
    std::vector<uint8_t> t2(15360 - 8);
    std::memcpy(t2.data(), p1.data() + 1024, 15360 - 8);
    assert(!as.feed(t1.data(), static_cast<int>(t1.size())));
    assert(!as.feed(t2.data(), static_cast<int>(t2.size())));
    assert(as.cut() == 1);
    auto p2 = make_data_pkt(0x92);
    auto p3 = make_data_pkt(0x93);
    assert(!as.feed(p2.data(), static_cast<int>(p2.size())));
    assert(!as.feed(p3.data(), static_cast<int>(p3.size())));
    const uint32_t taken[4] = {due + 215, due + 430, due + 645, due + 860};
    auto trl = make_trailer_pkt(seq, due, due + 5, taken, due + 870, 1, 1);
    assert(!as.feed(trl.data(), static_cast<int>(trl.size())));  // bank 9 dropped, no exception!
  }
  feed_clean_bank(10, 1, 1);
  assert(as.info().seq == 10);

  // Bank 11: bogus trailer stamp (way off due time) -> dropped cleanly, bank 12 whole!
  {
    const uint32_t seq = 11;
    const uint32_t due = 100000 + seq * period5;
    for (int k = 0; k < 4; k++) {
      auto pk = make_data_pkt(static_cast<uint8_t>(0xb0 + k));
      assert(!as.feed(pk.data(), static_cast<int>(pk.size())));
    }
    const uint32_t taken[4] = {due + 215, due + 0x70000000u, due + 645, due + 860};
    auto trl = make_trailer_pkt(seq, due, due + 5, taken, due + 870, 1, 1);
    assert(!as.feed(trl.data(), static_cast<int>(trl.size())));
    assert(as.bogus_stamps() == 1);
  }
  feed_clean_bank(12, 1, 1);
  assert(as.info().seq == 12);

  // Bank 13: trailer appended after 2048 bytes (tail) -> bank 13 dropped, seq stays in step for bank 14!
  {
    const uint32_t seq = 13;
    const uint32_t due = 100000 + seq * period5;
    for (int k = 0; k < 3; k++) {
      auto pk = make_data_pkt(static_cast<uint8_t>(0xd0 + k));
      assert(!as.feed(pk.data(), static_cast<int>(pk.size())));
    }
    const uint32_t taken[4] = {due + 215, due + 430, due + 645, due + 860};
    auto trl = make_trailer_pkt(seq, due, due + 5, taken, due + 870, 1, 1);
    std::vector<uint8_t> combined(2048 + trl.size(), 0x11);
    std::memcpy(combined.data() + 2048, trl.data(), trl.size());
    assert(!as.feed(combined.data(), static_cast<int>(combined.size())));
  }
  feed_clean_bank(14, 1, 1);
  assert(as.info().seq == 14);

  // Bank 15: truly late part 1 (started past adc_back5 - 20 us) -> dropped cleanly, bank 16 whole!
  {
    const uint32_t seq = 15;
    const uint32_t due = 100000 + seq * period5;
    for (int k = 0; k < 4; k++) {
      auto pk = make_data_pkt(static_cast<uint8_t>(0xf0 + k));
      assert(!as.feed(pk.data(), static_cast<int>(pk.size())));
    }
    // adc_back5(chunk_off(1) - 24) - 100 = 1024 - 20 + 257 - 100 = 1161 fifths (~232 us).
    // Starting part 1 at 1300 fifths (260 us) is genuinely overrun and must be dropped.
    const uint32_t taken[4] = {due + 1300, due + 1500, due + 1700, due + 1900};
    auto trl = make_trailer_pkt(seq, due, due + 5, taken, due + 1905, 1, 1);
    assert(!as.feed(trl.data(), static_cast<int>(trl.size())));
  }
  feed_clean_bank(16, 1, 1);
  assert(as.info().seq == 16);
}

static void test_hdz_invalid_luma_concealment() {
  // k720p60 unit: 62 cells (2 luma x 22, 2 chroma x 9).
  // Encode a cell stream whose first 6 bits (in block_bits: sign bits of cells 0..2: c0.i, c0.q, c1.i, c1.q, c2.i, c2.q)
  // select a reserved invalid LUMA_TAB code (51 = 0b110011 -> {-1, -1}) for unit 1's first luma block,
  // while unit 0's second luma block is valid and bright (non-mid-grey Y).
  const hdz::Mode &m = hdz::k720p60;
  std::vector<uint8_t> cells(m.row_cells(), 0);
  auto set_luma_bits = [](uint8_t *block, const uint8_t bits[88]) {
    for (int c = 0; c < 22; c++) {
      uint8_t v = (bits[2 * c] & 1) | ((bits[2 * c + 1] & 1) << 1) |
                  ((bits[44 + 2 * c] & 1) << 2) | ((bits[45 + 2 * c] & 1) << 3);
      block[c] = v;
    }
  };
  // Unit 0, luma 1 (offset 22): code 6 (L=6, w=6), sign bit at[21]=0 (+), DC magnitude at[25..30]=63 -> Y ~ 170.
  uint8_t valid_bits[88]{};
  valid_bits[3] = 1;
  valid_bits[4] = 1;
  valid_bits[5] = 0;  // code 6: {6, 6}
  for (int i = 25; i < 31; i++) valid_bits[i] = 1;  // DC magnitude = 63 (+42 luma above 128)
  set_luma_bits(cells.data() + 22, valid_bits);

  // Unit 1, luma 0 (offset 62): code 51 = 0b110011 (invalid {-1, -1} in LUMA_TAB).
  uint8_t invalid_bits[88]{};
  invalid_bits[0] = 1;
  invalid_bits[1] = 1;
  invalid_bits[2] = 0;
  invalid_bits[3] = 0;
  invalid_bits[4] = 1;
  invalid_bits[5] = 1;
  set_luma_bits(cells.data() + 62, invalid_bits);

  std::vector<uint8_t> rgbx(static_cast<size_t>(m.w) * 8 * 4, 0);
  hdz::decode_rows(m, cells.data(), cells.size(), rgbx.data(), 0, 1);

  // Check pixel at x=15 (right edge of unit 0 luma 1) vs x=16..23 (unit 1 luma 0).
  // Without concealment, x=16..23 would be flat mid-grey Y=128.
  const uint8_t *left_px = rgbx.data() + 15 * 4;
  const uint8_t *bad_px = rgbx.data() + 16 * 4;
  assert(left_px[0] > 140);
  assert(std::abs(int(bad_px[0]) - int(left_px[0])) <= 1);
  assert(std::abs(int(bad_px[1]) - int(left_px[1])) <= 1);
  assert(std::abs(int(bad_px[2]) - int(left_px[2])) <= 1);
}

static void test_hdz_resampler_hpf_inverse() {
  constexpr double kFs = 40e6;
  constexpr double kPi = 3.14159265358979323846;

  // 1) offset_hz = 0: HPF inverse stays inactive (no distortion on flat low-freq tone at +40 kHz).
  {
    hdz::Resampler rs(0.0, hdz::Band::Wide);
    const size_t n = 4096 * 40;
    std::vector<int16_t> iq(2 * n);
    for (size_t i = 0; i < n; i++) {
      const double ph = 2.0 * kPi * 40e3 * double(i) / kFs;
      iq[2 * i] = static_cast<int16_t>(std::lrint(4000.0 * std::cos(ph)));
      iq[2 * i + 1] = static_cast<int16_t>(std::lrint(4000.0 * std::sin(ph)));
    }
    std::vector<std::complex<float>> out(rs.capacity(n));
    const size_t got = rs.process(iq.data(), n, out.data());
    assert(got > 10000);
    // Measure steady-state amplitude near the end: should match 4000/32768 closely (~0.122).
    double p_sum = 0.0;
    const size_t s0 = got - 8000;
    for (size_t i = s0; i < got; i++) p_sum += std::norm(out[i]);
    const double rms = std::sqrt(p_sum / 8000.0);
    assert(std::fabs(rms - 4000.0 / 32768.0) < 0.01);
  }

  // 2) Synthetic flat white noise with offset_hz = +2 MHz: auto-calibrator detects R ~ 1.0 and stays off.
  {
    hdz::Resampler rs(2e6, hdz::Band::Wide);
    std::mt19937 rng(123);
    std::normal_distribution<double> gauss(0.0, 2000.0);
    const size_t n = 4096 * 50;
    std::vector<int16_t> iq(2 * n);
    for (size_t i = 0; i < n; i++) {
      iq[2 * i] = static_cast<int16_t>(std::clamp(std::lrint(gauss(rng)), -30000L, 30000L));
      iq[2 * i + 1] = static_cast<int16_t>(std::clamp(std::lrint(gauss(rng)), -30000L, 30000L));
    }
    std::vector<std::complex<float>> out(rs.capacity(n));
    const size_t got = rs.process(iq.data(), n, out.data());
    assert(got > 100000);
    // Output RMS should stay close to input RMS (2000 * sqrt(2) / 32768 * sqrt(25.8/40)).
    double p_sum = 0.0;
    const size_t s0 = got - 16384;
    for (size_t i = s0; i < got; i++) p_sum += std::norm(out[i]);
    const double rms = std::sqrt(p_sum / 16384.0);
    assert(rms > 0.05 && rms < 0.12);
  }

  // 3) Synthetic wideband noise + +25 kHz probe tone passed through a 30 kHz 1-pole HPF with offset_hz = +2 MHz:
  //    auto-calibrator engages and substantially recovers the attenuated +25 kHz component,
  //    and a zero bank does not inject a DC transient spike.
  {
    constexpr double kFcTrue = 30e3;
    const double r_hp = std::exp(-2.0 * kPi * kFcTrue / kFs);
    std::mt19937 rng(7);
    std::normal_distribution<double> gauss(0.0, 2500.0);

    const size_t n_cal = 4096 * 45;
    const size_t n_probe = 4096 * 10;
    const size_t n_zero = 8192;
    const size_t n_tot = n_cal + n_probe + n_zero;
    std::vector<int16_t> iq_hpf(2 * n_tot);
    double prev_xr = 0.0, prev_xi = 0.0, yr = 0.0, yi = 0.0;
    for (size_t i = 0; i < n_tot; i++) {
      if (i >= n_cal + n_probe) {
        iq_hpf[2 * i] = 0;
        iq_hpf[2 * i + 1] = 0;
        continue;
      }
      double xr = gauss(rng) + 150.0;  // include DC offset
      double xi = gauss(rng) - 100.0;
      if (i >= n_cal) {
        const double ph = 2.0 * kPi * 25e3 * double(i - n_cal) / kFs;
        xr = 4000.0 * std::cos(ph) + 150.0;
        xi = 4000.0 * std::sin(ph) - 100.0;
      }
      yr = xr - prev_xr + r_hp * yr;
      yi = xi - prev_xi + r_hp * yi;
      prev_xr = xr;
      prev_xi = xi;
      iq_hpf[2 * i] = static_cast<int16_t>(std::clamp(std::lrint(yr), -30000L, 30000L));
      iq_hpf[2 * i + 1] = static_cast<int16_t>(std::clamp(std::lrint(yi), -30000L, 30000L));
    }

    // Measure probe RMS with auto HPF inverse (using fresh resamplers: one normal, one disabled via plain ref).
    hdz::Resampler rs(2e6, hdz::Band::Wide);
    std::vector<std::complex<float>> out(rs.capacity(n_tot));
    const size_t got = rs.process(iq_hpf.data(), n_tot, out.data());
    assert(got > 0);
    const size_t p_end = static_cast<size_t>((n_cal + n_probe) * 27 / 40) - 200;
    const size_t p_start = p_end - 8000;
    double p_sum = 0.0;
    for (size_t i = p_start; i < p_end; i++) p_sum += std::norm(out[i]);
    const double rms_comp = std::sqrt(p_sum / 8000.0);
    const double rms_raw = (4000.0 / 32768.0) * (25e3 / std::hypot(25e3, kFcTrue));
    const double rms_ideal = 4000.0 / 32768.0;
    // Uncompensated HPF drops 25 kHz tone to ~0.078 vs ideal 0.122 (-3.9 dB); compensated should recover well above raw.
    assert(rms_comp > rms_raw * 1.25);
    assert(std::fabs(rms_comp - rms_ideal) < 0.03);

    // Zero bank at the end must settle to ~0 without injecting a DC transient spike.
    double max_zero_abs = 0.0;
    for (size_t i = got - 2000; i < got; i++) {
      max_zero_abs = std::max(max_zero_abs, double(std::abs(out[i])));
    }
    assert(max_zero_abs < 0.01);
  }

  // 4) Live startup noise-then-signal recovery: low thermal noise for ~6 ms (past the old 3.5 ms one-shot window)
  //    followed by a 30 kHz HPF-filtered wideband signal + 25 kHz probe tone (~61 ms, > 50 ms retry interval).
  {
    constexpr double kFcTrue = 30e3;
    const double r_hp = std::exp(-2.0 * kPi * kFcTrue / kFs);
    std::mt19937 rng(42);
    std::normal_distribution<double> low_noise(0.0, 60.0);
    std::normal_distribution<double> sig_noise(0.0, 2500.0);

    const size_t n_quiet = 4096 * 60;  // ~6.1 ms of thermal noise
    const size_t n_cal = 4096 * 560;   // ~57.3 ms of real HPF-filtered signal
    const size_t n_probe = 4096 * 10;
    const size_t n_tot = n_quiet + n_cal + n_probe;
    std::vector<int16_t> iq(2 * n_tot);
    double prev_xr = 0.0, prev_xi = 0.0, yr = 0.0, yi = 0.0;
    for (size_t i = 0; i < n_tot; i++) {
      if (i < n_quiet) {
        iq[2 * i] = static_cast<int16_t>(std::clamp(std::lrint(low_noise(rng)), -30000L, 30000L));
        iq[2 * i + 1] = static_cast<int16_t>(std::clamp(std::lrint(low_noise(rng)), -30000L, 30000L));
        continue;
      }
      double xr = sig_noise(rng) + 120.0;
      double xi = sig_noise(rng) - 80.0;
      if (i >= n_quiet + n_cal) {
        const double ph = 2.0 * kPi * 25e3 * double(i - n_quiet - n_cal) / kFs;
        xr = 4000.0 * std::cos(ph) + 120.0;
        xi = 4000.0 * std::sin(ph) - 80.0;
      }
      yr = xr - prev_xr + r_hp * yr;
      yi = xi - prev_xi + r_hp * yi;
      prev_xr = xr;
      prev_xi = xi;
      iq[2 * i] = static_cast<int16_t>(std::clamp(std::lrint(yr), -30000L, 30000L));
      iq[2 * i + 1] = static_cast<int16_t>(std::clamp(std::lrint(yi), -30000L, 30000L));
    }

    hdz::Resampler rs(2e6, hdz::Band::Wide);
    std::vector<std::complex<float>> out(rs.capacity(n_tot));
    const size_t got = rs.process(iq.data(), n_tot, out.data());
    assert(got > 10000);
    const size_t p_end = got - 200;
    const size_t p_start = p_end - 8000;
    double p_sum = 0.0;
    for (size_t i = p_start; i < p_end; i++) p_sum += std::norm(out[i]);
    const double rms_comp = std::sqrt(p_sum / 8000.0);
    const double rms_raw = (4000.0 / 32768.0) * (25e3 / std::hypot(25e3, kFcTrue));
    assert(rms_comp > rms_raw * 1.25);
  }
}

static void test_rtl8822b_negative_gain_range() {
  // RTL8822B (cu=false) supports attenuation above IGI 0x50 up to 0x6E.
  assert(wsdr::Receiver::gain_min(false) == -28.0);
  assert(wsdr::Receiver::gain_min(true) == 0.0);
  assert(wsdr::Receiver::igi_for(0.0, false) == 0x50);
  assert(wsdr::Receiver::igi_for(-28.0, false) == 0x6D || wsdr::Receiver::igi_for(-28.0, false) == 0x6E);
  assert(wsdr::Receiver::igi_for(-40.0, false) == 0x6E);
  assert(wsdr::Receiver::igi_for(-28.0, true) == 0x50);

  kp::GainControl gc(0.0, 49.0, -28.0);
  const double g1 = gc.update(900.0);
  assert(g1 < 0.0);
  assert(g1 >= -18.0);
  assert(gc.update(900.0) == g1);  // skip_ stretch after gain step
  const double g2 = gc.update(900.0);
  assert(g2 <= g1);
}

static void test_symbol_kinds_loud_header_like() {
  hdz::SymbolKinds sk(15);
  // Surrounding 16QAM symbols ~100, disturbed QPSK padding symbol ~115 (ratio 1.15 >= 1.10) -> true
  for (uint64_t k = 0; k < 10; k++) sk.came(k, 100.0f);
  sk.came(5, 115.0f);
  assert(sk.loud_header_like(5));
  // Real picture symbol with slight fluctuation ~107 (ratio 1.07 < 1.10) -> false
  sk.came(5, 107.0f);
  assert(!sk.loud_header_like(5));
  // Zero-bank/fade edge (neighbor drops below 0.5 * ref) -> false
  sk.came(5, 120.0f);
  sk.came(6, 20.0f);
  assert(!sk.loud_header_like(5));
  // Missing neighbors -> false
  sk.reset();
  sk.came(5, 150.0f);
  assert(!sk.loud_header_like(5));
}

int main() {
  test_channels();
  test_status_parse_analog();
  test_status_parse_hdz_and_scan();
  test_status_parse_hdz_link();
  test_status_parse_antennas();
  test_png_and_dvr();
  test_user_config();
  test_usb_adapter_formatting();
  test_bank_assembler_unwedge_and_recovery();
  test_hdz_invalid_luma_concealment();
  test_hdz_resampler_hpf_inverse();
  test_rtl8822b_negative_gain_range();
  test_symbol_kinds_loud_header_like();
  std::printf("fpv_unit_tests: all checks passed\n");
  return 0;
}
