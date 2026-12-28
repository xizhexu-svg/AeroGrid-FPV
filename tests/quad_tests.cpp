// SPDX-License-Identifier: GPL-2.0-only
// Unit tests for FPV-QuadRX multi-channel components (no USB hardware required).
#include <algorithm>
#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "auto_card_manager.h"
#include "auto_record_controller.h"
#include "diag_capture.h"
#include "hdz_osd.h"
#include "picture_hooks.h"
#include "quad_config.h"
#include "quad_layout.h"
#include "recorder.h"
#include "status_parse.h"
#include "stream_test_gate.h"
#include "usb_devices.h"

namespace {

fpv::UsbAdapterInfo make_card(int bus, const char *port, bool superspeed = true) {
  fpv::UsbAdapterInfo d;
  d.bus = bus;
  d.port = port;
  d.superspeed = superspeed;
  d.continuous_video_capable = true;
  d.model_name = "RTL8822BU";
  d.chip_name = "RTL8822B";
  return d;
}

void test_layout() {
  assert(fpv::compute_grid_dims(1).cols == 1 && fpv::compute_grid_dims(1).rows == 1);
  assert(fpv::compute_grid_dims(2).cols == 2 && fpv::compute_grid_dims(2).rows == 1);
  assert(fpv::compute_grid_dims(4).cols == 2 && fpv::compute_grid_dims(4).rows == 2);
  assert(fpv::compute_grid_dims(6).cols == 3 && fpv::compute_grid_dims(6).rows == 2);
  assert(fpv::compute_grid_dims(8).cols == 4 && fpv::compute_grid_dims(8).rows == 2);

  const auto panes = fpv::compute_pane_layout(1280, 780, 44, 0, 4, -1);
  assert(panes.size() == 4);
  assert(panes[0].rect.x >= 10.0f && panes[0].rect.y >= 54.0f);
  assert(fpv::slot_at_point(20, 70, 1280, 780, 44, 0, 4, -1) == 0);
  assert(fpv::slot_at_point(700, 70, 1280, 780, 44, 0, 4, -1) == 1);
  assert(fpv::slot_at_point(20, 430, 1280, 780, 44, 0, 4, -1) == 2);
  assert(fpv::slot_at_point(700, 430, 1280, 780, 44, 0, 4, -1) == 3);
  assert(fpv::slot_at_point(10, 10, 1280, 780, 44, 0, 4, -1) == -1);

  const auto zoomed = fpv::compute_pane_layout(1280, 780, 44, 0, 4, 2);
  assert(zoomed.size() == 1);
  assert(zoomed[0].slot_index == 2);
  assert(fpv::slot_at_point(640, 400, 1280, 780, 44, 0, 4, 2) == 2);
}

void test_config() {
  fpv::QuadConfig def = fpv::default_quad_config(4);
  assert(def.slot_count == 4);
  assert(def.slots.size() == 4);
  assert(def.slots[0].ch_name == "R1" && def.slots[0].kind == "hdzero");
  assert(def.slots[1].ch_name == "R3" && def.slots[1].kind == "hdzero");
  assert(def.slots[2].ch_name == "R6" && def.slots[2].kind == "analog");
  assert(def.slots[3].ch_name == "R8" && def.slots[3].kind == "analog");
  assert(fpv::default_quad_config().slot_count == 1);
  assert(fpv::default_quad_config().config_version == 4);
  assert(fpv::default_quad_config().layout_mode == fpv::LayoutMode::Auto);
  assert(def.effective_usb_depth() == 768);
  assert(def.effective_usb_depth(1) == 768);
  assert(def.effective_usb_depth(2) == 512);
  fpv::QuadConfig dual_pane = fpv::default_quad_config(2);
  assert(dual_pane.usb_depth == 0);
  assert(dual_pane.effective_usb_depth(1) == 768);
  assert(dual_pane.effective_usb_depth(2) == 512);
  fpv::QuadConfig forced = dual_pane;
  forced.usb_depth = 640;
  assert(forced.effective_usb_depth() == 640);
  assert(forced.effective_usb_depth(1) == 640);
  assert(def.unwedge_us == -1);
  assert(def.config_version == 4);
  assert(def.auto_record.lock_hold_ms == 800);
  assert(def.auto_record.unlock_grace_ms == 3000);
  assert(def.auto_record.disk_min_free_mb == 1024);

  int idx = -1;
  double mhz = 0;
  fpv::ChannelRef ref{};
  kp::Kind kind = kp::Kind::Analog;
  assert(fpv::parse_slot_spec("2:F4:hdz", idx, mhz, ref, kind));
  assert(idx == 1 && mhz == 5800.0 && ref.name() == "F4" && kind == kp::Kind::Hdz);
  assert(fpv::parse_slot_spec("4:5769:analog", idx, mhz, ref, kind));
  assert(idx == 3 && mhz == 5769.0 && ref.name() == "R4" && kind == kp::Kind::Analog);
  assert(!fpv::parse_slot_spec("9:R1:hdz", idx, mhz, ref, kind));
  assert(!fpv::parse_slot_spec("1:R1:dji", idx, mhz, ref, kind));

  const auto tmp = std::filesystem::temp_directory_path() / "fpv_quadrx_test.ini";
  def.slots[0].mhz = 5800.0;
  def.slots[0].ch_name = "F4";
  def.slots[0].preferred_usb_key = "1:2.3";
  def.vsync = true;
  def.layout_mode = fpv::LayoutMode::Two;
  def.auto_record.enabled = true;
  def.auto_record.mode = quad::AutoRecordMode::Both;
  def.diag_seconds = 12.0;
  def.ffmpeg_path = "C:/ffmpeg/ffmpeg.exe";
  def.ffmpeg_codec = "libx264";
  def.ui_font_scale_pct = 120;
  def.stream_enabled = true;
  def.stream_proto = "rtsp";
  def.stream_url = "rtsp://127.0.0.1:8554/test";
  def.stream_bitrate_kbps = 8000;
  def.stream_fps = 90;
  def.stream_slot = 1;
  def.config_version = 2;  // save must still write v4
  assert(fpv::save_quad_config(tmp.string(), def));
  {
    FILE *f = std::fopen(tmp.string().c_str(), "r");
    assert(f);
    std::string body;
    char buf[256];
    while (std::fgets(buf, sizeof(buf), f)) body += buf;
    std::fclose(f);
    assert(body.find("config_version=4") != std::string::npos);
    assert(body.find("layout_mode=2") != std::string::npos);
    assert(body.find("rx_mode=") == std::string::npos);
    assert(body.find("tdm_quad=") == std::string::npos);
    assert(body.find("auto_record.enabled=1") != std::string::npos);
    assert(body.find("auto_record.mode=both") != std::string::npos);
    assert(body.find("ffmpeg_path=C:/ffmpeg/ffmpeg.exe") != std::string::npos);
    assert(body.find("ffmpeg_codec=libx264") != std::string::npos);
    assert(body.find("diag_seconds=") != std::string::npos);
    assert(body.find("iq_seconds=") != std::string::npos);
  }

  fpv::QuadConfig loaded;
  assert(fpv::load_quad_config(tmp.string(), loaded));
  std::filesystem::remove(tmp);
  assert(loaded.slot_count == 4);
  assert(loaded.vsync == true);
  assert(loaded.layout_mode == fpv::LayoutMode::Two);
  assert(loaded.slots[0].ch_name == "F4");
  assert(loaded.slots[0].preferred_usb_key == "1:2.3");
  assert(loaded.config_version == 4);
  assert(loaded.loaded_from_version == 4);
  assert(loaded.unwedge_us == -1);
  assert(loaded.auto_record.enabled);
  assert(loaded.auto_record.mode == quad::AutoRecordMode::Both);
  assert(loaded.diag_seconds == 12.0);
  assert(loaded.ffmpeg_path == "C:/ffmpeg/ffmpeg.exe");
  assert(loaded.ffmpeg_codec == "libx264");
  assert(loaded.ui_font_scale_pct == 120);
  assert(loaded.stream_enabled);
  assert(loaded.stream_proto == "rtsp");
  assert(loaded.stream_url == "rtsp://127.0.0.1:8554/test");
  assert(loaded.stream_bitrate_kbps == 8000);
  assert(loaded.stream_fps == 90);
  assert(loaded.stream_slot == 1);

  const auto tmp_v1 = std::filesystem::temp_directory_path() / "fpv_quadrx_test_v1.ini";
  {
    FILE *f = std::fopen(tmp_v1.string().c_str(), "w");
    assert(f);
    std::fprintf(f, "slot_count=4\nunwedge_us=100\n");
    std::fclose(f);
  }
  fpv::QuadConfig migrated;
  assert(fpv::load_quad_config(tmp_v1.string(), migrated));
  std::filesystem::remove(tmp_v1);
  assert(migrated.config_version == 4);
  assert(migrated.loaded_from_version == 1);
  assert(migrated.unwedge_us == -1);
  assert(migrated.slot_count == 4);
  assert(migrated.layout_mode == fpv::LayoutMode::Auto);
  assert(migrated.vsync == false);

  const auto tmp_v2 = std::filesystem::temp_directory_path() / "fpv_quadrx_test_v2.ini";
  {
    FILE *f = std::fopen(tmp_v2.string().c_str(), "w");
    assert(f);
    std::fprintf(f, "config_version=2\nslot_count=4\nunwedge_us=100\n");
    std::fclose(f);
  }
  fpv::QuadConfig kept;
  assert(fpv::load_quad_config(tmp_v2.string(), kept));
  std::filesystem::remove(tmp_v2);
  assert(kept.config_version == 4);
  assert(kept.loaded_from_version == 2);
  assert(kept.unwedge_us == 100);
  assert(kept.slot_count == 4);

  const auto tmp_v3 = std::filesystem::temp_directory_path() / "fpv_quadrx_test_v3.ini";
  {
    FILE *f = std::fopen(tmp_v3.string().c_str(), "w");
    assert(f);
    std::fprintf(f,
                 "config_version=3\nslot_count=2\nrx_mode=tdm\ntdm_quad=1\nvsync=1\n"
                 "slot1.ch=R2\nslot1.usb_key=2:19\nslot2.ch=R1\n"
                 "auto_record.enabled=1\nauto_record.lock_hold_ms=800\n");
    std::fclose(f);
  }
  fpv::QuadConfig v3;
  v3.slot_count = 1;
  assert(fpv::load_quad_config(tmp_v3.string(), v3));
  std::filesystem::remove(tmp_v3);
  assert(v3.slot_count == 2);
  assert(v3.loaded_from_version == 3);
  assert(v3.config_version == 4);
  assert(v3.layout_mode == fpv::LayoutMode::Auto);
  assert(v3.vsync == false);
  assert(v3.slots[0].ch_name == "R2");
  assert(v3.slots[0].preferred_usb_key == "2:19");
  assert(v3.slots[1].ch_name == "R1");
  assert(v3.auto_record.enabled);
  assert(v3.auto_record.lock_hold_ms == 800);
  std::printf("[ok] test_config v3->v4 migration\n");
}

void test_stream_test_gate() {
  fpv::StreamTestGateInput ok{};
  ok.done = true;
  ok.banks = 38637;
  ok.expected = 39062;
  ok.bank_drops = 5;
  ok.restarts = 0;
  auto r = fpv::evaluate_stream_test(ok);
  assert(r.pass);
  assert(r.coverage > 0.95);

  fpv::StreamTestGateInput gapped = ok;
  gapped.banks = 21649;
  gapped.expected = 78125;
  gapped.bank_drops = 1;
  r = fpv::evaluate_stream_test(gapped);
  assert(!r.pass);
  assert(std::strcmp(r.reason, "coverage") == 0);
  assert(r.coverage < 0.30);

  fpv::StreamTestGateInput not_done = ok;
  not_done.done = false;
  r = fpv::evaluate_stream_test(not_done);
  assert(!r.pass);
  assert(std::strcmp(r.reason, "not_done") == 0);

  fpv::StreamTestGateInput restart = ok;
  restart.restarts = 1;
  r = fpv::evaluate_stream_test(restart);
  assert(!r.pass);
  assert(std::strcmp(r.reason, "restarts") == 0);

  fpv::StreamTestGateInput drops = ok;
  drops.bank_drops = 4000;
  r = fpv::evaluate_stream_test(drops);
  assert(!r.pass);
  assert(std::strcmp(r.reason, "drop_ratio") == 0);
  std::printf("[ok] test_stream_test_gate\n");
}

void test_multi_radio_usb_targets() {
  int r1 = 1, r2 = 2, r3 = 3, r4 = 4;
  std::thread t1([&] { fpv_set_radio_usb_target(&r1, 0xb812, 1, "1.1"); });
  std::thread t2([&] { fpv_set_radio_usb_target(&r2, 0xb812, 1, "1.2"); });
  std::thread t3([&] { fpv_set_radio_usb_target(&r3, 0xb812, 2, "2.1"); });
  std::thread t4([&] { fpv_set_radio_usb_target(&r4, 0xb812, 2, "2.2"); });
  t1.join();
  t2.join();
  t3.join();
  t4.join();

  assert(fpv_radio_usb_bus(&r1) == 1 && fpv_radio_usb_port(&r1) == "1.1");
  assert(fpv_radio_usb_bus(&r2) == 1 && fpv_radio_usb_port(&r2) == "1.2");
  assert(fpv_radio_usb_bus(&r3) == 2 && fpv_radio_usb_port(&r3) == "2.1");
  assert(fpv_radio_usb_bus(&r4) == 2 && fpv_radio_usb_port(&r4) == "2.2");

  fpv_clear_radio_usb_target(&r1);
  fpv_clear_radio_usb_target(&r2);
  fpv_clear_radio_usb_target(&r3);
  fpv_clear_radio_usb_target(&r4);
}

void test_usb_helpers() {
  std::vector<std::pair<int, std::string>> claimed = {{1, "2.1"}, {2, "3.4"}};
  assert(fpv::is_bus_port_claimed(1, "2.1", claimed));
  assert(!fpv::is_bus_port_claimed(1, "2.2", claimed));

  fpv::UsbAdapterInfo a1;
  a1.bus = 1;
  a1.port = "1";
  a1.superspeed = false;
  a1.model_name = "RTL8812BU";
  fpv::UsbAdapterInfo a2 = a1;
  a2.port = "2";
  fpv::UsbAdapterInfo a3 = a1;
  a3.port = "3";
  const auto warns = fpv::analyze_usb_topology({a1, a2, a3});
  assert(warns.size() == 4);  // 3 USB2 warnings + 1 shared-bus warning
}

void test_auto_card_manager() {
  assert(fpv::auto_pane_count_for_cards(0) == 0);
  assert(fpv::auto_pane_count_for_cards(1) == 1);
  assert(fpv::auto_pane_count_for_cards(2) == 2);
  assert(fpv::auto_pane_count_for_cards(3) == 4);
  assert(fpv::auto_pane_count_for_cards(4) == 4);

  fpv::AutoCardManager mgr;
  std::vector<fpv::CardSlotView> slots(4);
  for (int i = 0; i < 4; i++) slots[static_cast<size_t>(i)].index = i;

  auto t0 = mgr.tick(0, {}, slots);
  assert(t0.empty_guide && t0.pane_count == 0 && t0.bind.empty());

  auto t1 = mgr.tick(10, {make_card(2, "19")}, slots);
  assert(!t1.empty_guide && t1.pane_count == 1 && t1.bind.size() == 1 && t1.bind[0].slot == 0);
  slots[0].bound_key = "2:19";
  slots[0].preferred_key = "2:19";

  auto t2 = mgr.tick(20, {make_card(2, "19"), make_card(2, "20")}, slots);
  assert(t2.pane_count == 2 && t2.bind.size() == 1 && t2.bind[0].slot == 1);
  slots[1].bound_key = "2:20";
  slots[1].preferred_key = "2:20";

  auto t3 = mgr.tick(30, {make_card(2, "19"), make_card(2, "20"), make_card(3, "1")}, slots);
  assert(t3.pane_count == 4 && t3.placeholder_slot == 3);
  slots[2].bound_key = "3:1";
  slots[2].preferred_key = "3:1";

  auto t4 = mgr.tick(40, {make_card(2, "19"), make_card(2, "20"), make_card(3, "1"), make_card(3, "2")}, slots);
  assert(t4.pane_count == 4 && t4.placeholder_slot == -1);

  // Sticky restore: known bus:port returns to original slot and keeps frequency ownership.
  auto miss = mgr.tick(100, {make_card(2, "20"), make_card(3, "1"), make_card(3, "2")}, slots);
  assert(miss.unbind_slots.empty());  // debounce window
  auto gone = mgr.tick(100 + fpv::AutoCardManager::kUnplugDebounceMs,
                       {make_card(2, "20"), make_card(3, "1"), make_card(3, "2")}, slots);
  assert(std::find(gone.unbind_slots.begin(), gone.unbind_slots.end(), 0) != gone.unbind_slots.end());
  slots[0].bound_key.clear();
  auto back = mgr.tick(2000, {make_card(2, "19"), make_card(2, "20"), make_card(3, "1"), make_card(3, "2")}, slots);
  bool restored = false;
  for (const auto &op : back.bind) {
    if (op.slot == 0 && op.key == "2:19") restored = true;
  }
  assert(restored);

  // Surviving slots stay bound while another card is missing.
  slots[0].bound_key = "2:19";
  fpv::AutoCardManager live;
  std::vector<fpv::CardSlotView> two(2);
  two[0] = {0, "2:19", "2:19"};
  two[1] = {1, "2:20", "2:20"};
  auto keep = live.tick(0, {make_card(2, "19")}, two);
  assert(keep.unbind_slots.empty());
  auto still = live.tick(1000, {make_card(2, "19")}, two);
  assert(still.unbind_slots.empty());
  auto drop = live.tick(1500, {make_card(2, "19")}, two);
  assert(drop.unbind_slots.size() == 1 && drop.unbind_slots[0] == 1);
  assert(std::find(drop.unbind_slots.begin(), drop.unbind_slots.end(), 0) == drop.unbind_slots.end());

  auto usb2 = mgr.tick(3000, {make_card(1, "1", false), make_card(1, "2", false), make_card(1, "3", false)}, slots);
  assert(usb2.usb2_count == 3);
  assert(usb2.bus_crowded);
  assert(!usb2.topology_warnings.empty());
  std::printf("[ok] test_auto_card_manager\n");
}

void test_auto_record_controller() {
  using namespace quad;
  assert(AutoRecordController::band_bit_for_channel("r7") == 0);
  assert(AutoRecordController::band_bit_for_channel("F1") == 1);
  assert(AutoRecordController::band_bit_for_channel("L8") == 5);
  assert(AutoRecordController::band_bit_for_channel("") == -1);
  const auto lst = AutoRecordController::parse_csv_list(" r1, F4 , ,l2 ");
  assert(lst.size() == 3 && AutoRecordController::join_csv_list(lst) == "R1,F4,L2");

  AutoRecordConfig cfg;
  cfg.enabled = true;
  cfg.mode = AutoRecordMode::DvrOnly;
  cfg.kind_filter = AutoRecordKindFilter::HdZeroOnly;
  cfg.lock_hold_ms = 800;
  cfg.unlock_grace_ms = 3000;
  cfg.max_segment_sec = 60;
  cfg.cooldown_sec = 5;
  cfg.snapshot_on_lock = true;
  cfg.disk_min_free_mb = 1024;

  AutoRecordController ctl;
  ctl.set_config(cfg);

  AutoRecordInput in;
  in.slot_index = 0;
  in.ch_code = "R7";
  in.is_hdzero = true;
  in.locked = true;
  in.disk_free_mb = 5000;

  in.tdm_frozen = true;
  in.now_ms = 100;
  assert(!ctl.update(in).start_dvr);
  assert(ctl.state() == AutoRecordState::Idle);
  in.tdm_frozen = false;

  in.now_ms = 1000;
  assert(!ctl.update(in).start_dvr);
  assert(ctl.state() == AutoRecordState::LockWait);
  in.now_ms = 1700;
  assert(!ctl.update(in).start_dvr);
  in.now_ms = 1800;
  auto a = ctl.update(in);
  assert(a.start_dvr && a.take_snapshot && ctl.state() == AutoRecordState::Recording);
  in.dvr_active = true;

  in.locked = false;
  in.now_ms = 5000;
  assert(!ctl.update(in).stop_dvr);
  assert(ctl.state() == AutoRecordState::UnlockGrace);
  in.locked = true;
  in.now_ms = 7000;
  assert(!ctl.update(in).stop_dvr);
  assert(ctl.state() == AutoRecordState::Recording);

  in.now_ms = 61800;
  a = ctl.update(in);
  assert(a.split_segment && a.stop_dvr && a.start_dvr);

  in.tdm_frozen = true;
  in.locked = false;
  in.now_ms = 65000;
  assert(!ctl.update(in).stop_dvr);
  assert(ctl.state() == AutoRecordState::Recording);
  in.tdm_frozen = false;

  in.now_ms = 66000;
  assert(!ctl.update(in).stop_dvr);
  in.now_ms = 69000;
  a = ctl.update(in);
  assert(a.stop_dvr && ctl.state() == AutoRecordState::Cooldown);
  in.dvr_active = false;

  in.locked = true;
  in.now_ms = 73000;
  assert(ctl.update(in).start_dvr == false && ctl.state() == AutoRecordState::Cooldown);
  in.now_ms = 74000;
  ctl.update(in);
  assert(ctl.state() == AutoRecordState::Idle);

  in.now_ms = 75000;
  ctl.update(in);
  in.now_ms = 75800;
  assert(ctl.update(in).start_dvr);
  in.dvr_active = true;
  in.disk_free_mb = 512;
  in.now_ms = 76000;
  a = ctl.update(in);
  assert(a.stop_dvr && a.disk_low_alert && ctl.state() == AutoRecordState::Idle);
  in.dvr_active = false;
  in.now_ms = 77000;
  assert(!ctl.update(in).disk_low_alert);

  in.disk_free_mb = 5000;
  in.now_ms = 78000;
  ctl.update(in);
  in.now_ms = 78800;
  assert(ctl.update(in).start_dvr);
  in.dvr_active = true;
  in.ch_code = "R1";
  in.now_ms = 79000;
  a = ctl.update(in);
  assert(a.stop_dvr && ctl.state() == AutoRecordState::Cooldown);
  std::printf("[ok] test_auto_record_controller\n");
}

void test_raw_dual_diag_capture() {
  const auto tmp = std::filesystem::temp_directory_path() / "fpv_quadrx_raw_dual_diag";
  std::error_code ec;
  std::filesystem::remove_all(tmp, ec);
  std::filesystem::create_directories(tmp, ec);

  fpv::DiagCapture diag;
  fpv::DiagCaptureConfig dc;
  dc.base_dir = tmp.string();
  dc.duration_s = 1.0;
  dc.iq_seconds = 0.0;
  dc.mode = "raw_dual";
  dc.lo_mhz = 5675.0;
  dc.ch_name = "F1";
  dc.mhz = 5740.0;
  dc.kind = "hdzero";
  dc.ch_name1 = "F2";
  dc.mhz1 = 5760.0;
  dc.kind1 = "hdzero";
  std::string err;
  assert(diag.start(dc, nullptr, &err));

  std::vector<uint8_t> rgba0(64 * 48 * 4, 40);
  std::vector<uint8_t> rgba1(64 * 48 * 4, 80);
  diag.on_frame_slot(0, rgba0.data(), 64, 48, true);
  diag.on_frame_slot(1, rgba1.data(), 64, 48, true);
  fpv::DiagDualBranchStatus b0, b1;
  b0.ch_name = "F1";
  b0.mhz = 5740.0;
  b0.kind = "hdzero";
  b0.locked = true;
  b0.fps = 59.9;
  b0.evm_db = -22.5;
  b0.frames = 12;
  b1.ch_name = "F2";
  b1.mhz = 5760.0;
  b1.kind = "hdzero";
  b1.locked = false;
  b1.fps = 0.0;
  b1.evm_db = 0.0;
  b1.frames = 3;
  diag.on_dual_status(5675.0, 17, b0, b1);
  std::this_thread::sleep_for(std::chrono::milliseconds(120));
  diag.stop();

  const std::string summary = diag.summary_line();
  assert(summary.find("mode=raw_dual") != std::string::npos);
  assert(summary.find("lo_mhz=") != std::string::npos);
  assert(summary.find("bank_drops=17") != std::string::npos);
  std::filesystem::remove_all(tmp, ec);
  std::printf("[ok] test_raw_dual_diag_capture\n");
}

void test_reported_watch_antennas() {
  assert(fpv::reported_watch_antennas(true, 2, false, 1) == 2);
  assert(fpv::reported_watch_antennas(true, 2, false, 2) == 2);
  assert(fpv::reported_watch_antennas(true, 2, true, 1) == 1);
  assert(fpv::reported_watch_antennas(true, 1, false, 2) == 1);
  assert(fpv::reported_watch_antennas(false, 2, false, 1) == 1);
  std::printf("[ok] test_reported_watch_antennas\n");
}

void test_spectrum_hooks() {
  const int id_a = 1001;
  fpv_spectrum_clear(&id_a);
  fpv_spectrum_set_active(true);

  constexpr double fs_hz = 40e6;
  constexpr double centre_hz = 5880e6;
  constexpr double tone_hz = 5e6;  // +5 MHz -> bin 128 + 32 = 160
  constexpr size_t n_pairs = 1024;
  constexpr double kPi = 3.14159265358979323846;
  std::vector<int16_t> iq(n_pairs * 2);
  for (size_t i = 0; i < n_pairs; ++i) {
    const double ph = 2.0 * kPi * tone_hz * static_cast<double>(i) / fs_hz;
    iq[2 * i] = static_cast<int16_t>(std::lround(12000.0 * std::cos(ph)));
    iq[2 * i + 1] = static_cast<int16_t>(std::lround(12000.0 * std::sin(ph)));
  }

  fpv_spectrum_push_iq16(&id_a, centre_hz, fs_hz, iq.data(), n_pairs);

  FpvSpectrumSnapshot snap;
  assert(fpv_spectrum_get(&id_a, snap));
  assert(snap.local_db.size() == FpvSpectrumSnapshot::kLocalBins);
  int max_bin = 0;
  for (int i = 1; i < FpvSpectrumSnapshot::kLocalBins; ++i) {
    if (snap.local_db[i] > snap.local_db[max_bin]) max_bin = i;
  }
  assert(std::abs(max_bin - 160) <= 2);
  assert(snap.peak_db > snap.noise_floor_db + 15.0f);
  assert(snap.band_valid[5885 - FpvSpectrumSnapshot::kBandMinMhz] == 2);

  // Verify scan PSD populates full-band bins (even when live spectrum gate is off).
  fpv_spectrum_set_active(false);
  std::vector<float> psd(256, 20.0f);
  psd[128] = 55.0f;
  fpv_spectrum_push_psd(&id_a, 5700e6, 40e6, psd.data(), psd.size());
  assert(fpv_spectrum_get(&id_a, snap));
  const int idx_5700 = 5700 - FpvSpectrumSnapshot::kBandMinMhz;
  assert(snap.band_valid[idx_5700] == 1);
  assert(snap.band_db[idx_5700] > snap.band_db[idx_5700 - 10] + 15.0f);

  fpv_spectrum_clear(&id_a);
  std::printf("[ok] test_spectrum_hooks\n");
}

void test_local_stream_cmd() {
  const std::string udp = fpv::build_local_stream_cmd("ffmpeg", "udp", "udp://127.0.0.1:1234?pkt_size=1316",
                                                      720, 536, 60, 6000);
  assert(udp.find("-f mpegts") != std::string::npos);
  assert(udp.find("-tune zerolatency") != std::string::npos);
  assert(udp.find("-b:v 6000k") != std::string::npos);
  assert(udp.find("udp://127.0.0.1:1234?pkt_size=1316") != std::string::npos);

  const std::string rtsp = fpv::build_local_stream_cmd("ffmpeg", "rtsp", "rtsp://127.0.0.1:8554/fpv",
                                                       960, 720, 60, 8000);
  assert(rtsp.find("-f rtsp -rtsp_transport tcp") != std::string::npos);
  assert(rtsp.find("-b:v 8000k") != std::string::npos);

  const std::string rtmp = fpv::build_local_stream_cmd("ffmpeg", "rtmp", "rtmp://127.0.0.1:1935/live/fpv",
                                                       720, 536, 30, 4000);
  assert(rtmp.find("-f flv") != std::string::npos);
  assert(rtmp.find("-g 30") != std::string::npos);
  std::printf("[ok] test_local_stream_cmd\n");
}

void test_hdz_osd_decode() {
  hdz::Osd raw{};
  raw.have_status = true;
  raw.status[0] = 1;
  raw.status[1] = 'B';
  raw.status[2] = 'T';
  raw.status[3] = 'F';
  raw.status[4] = 'L';
  raw.status[6] = 0x80 + 12;
  raw.status[10] = 1;
  raw.status[11] = 0x55;
  raw.status[12] = 1;
  raw.status[13] = 7;
  raw.status[14] = 0;
  raw.cols = 50;
  raw.rows = 18;
  raw.serial = 3;
  raw.packets = 655;
  raw.bad = 2;
  raw.cell[1][10] = 'K';
  raw.cell[1][11] = 'E';
  raw.cell[1][12] = 'P';
  raw.cell[2][0] = 256 + 1;

  const fpv::HdzOsdSnapshot snap = fpv::snapshot_from_hdz(raw, 9);
  assert(snap.gen == 9);
  assert(snap.fc == "BTFL");
  assert(snap.firmware == "1.7.0");
  assert(snap.vtx_temp_level == 12);
  assert(snap.fc_lock);
  assert(snap.ratio_169);
  assert(snap.has_screen());
  assert(fpv::osd_cell_ascii(0) == ' ');
  assert(fpv::osd_cell_ascii('A') == 'A');
  assert(fpv::osd_cell_ascii(256 + 1) == '#');
  assert(fpv::osd_row_text(snap, 1) == "KEP");
  assert(fpv::osd_preview_text(snap, 2).find("KEP") != std::string::npos);
  const std::string hud = fpv::osd_hud_line(snap);
  assert(hud.find("OSD 50x18") != std::string::npos);
  assert(hud.find("BTFL") != std::string::npos);
  assert(hud.find("655/2") != std::string::npos);

  const fpv::HdzOsdLayout lay = fpv::layout_hdz_osd(0, 0, 1280, 720, 50, 18);
  assert(std::fabs(lay.cell_w - 24.0f) < 0.01f);
  assert(std::fabs(lay.cell_h - 36.0f) < 0.01f);
  assert(std::fabs(lay.x0 - 20.0f) < 0.01f);
  assert(std::fabs(lay.y0 - 40.0f) < 0.01f);

  const fpv::HdzOsdLayout half = fpv::layout_hdz_osd(10, 20, 640, 360, 50, 18);
  assert(std::fabs(half.x0 - (10.0f + 10.0f)) < 0.05f);
  assert(std::fabs(half.y0 - (20.0f + 20.0f)) < 0.05f);
  std::printf("[ok] test_hdz_osd_decode\n");
}

}  // namespace

int main() {
  test_layout();
  test_config();
  test_stream_test_gate();
  test_multi_radio_usb_targets();
  test_usb_helpers();
  test_auto_card_manager();
  test_auto_record_controller();
  test_raw_dual_diag_capture();
  test_reported_watch_antennas();
  test_spectrum_hooks();
  test_local_stream_cmd();
  test_hdz_osd_decode();
  std::printf("ALL fpv_quad_tests PASSED\n");
  return 0;
}
