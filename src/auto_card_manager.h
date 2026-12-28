// SPDX-License-Identifier: GPL-2.0-only
// Pure multi-dongle layout, bus:port stickiness, and unplug debounce.
#pragma once

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "quad_config.h"
#include "quad_layout.h"
#include "usb_devices.h"

namespace fpv {

struct CardSlotView {
  int index = 0;
  std::string bound_key;
  std::string preferred_key;
};

struct CardBindOp {
  int slot = 0;
  std::string key;
};

struct CardTickResult {
  int online_count = 0;
  int pane_count = 0;
  bool empty_guide = true;
  int placeholder_slot = -1;
  GridDims grid{1, 1};
  std::vector<CardBindOp> bind;
  std::vector<int> unbind_slots;
  std::vector<std::string> topology_warnings;
  int usb2_count = 0;
  bool bus_crowded = false;
};

int auto_pane_count_for_cards(int card_count);
int pane_count_for_layout(LayoutMode mode, int card_count);
int placeholder_slot_for(LayoutMode mode, int card_count, int pane_count);

class AutoCardManager {
 public:
  static constexpr uint64_t kUnplugDebounceMs = 1500;

  void set_layout_mode(LayoutMode mode) { _mode = mode; }
  LayoutMode layout_mode() const { return _mode; }

  CardTickResult tick(uint64_t now_ms, const std::vector<UsbAdapterInfo> &online,
                      const std::vector<CardSlotView> &slots);

 private:
  LayoutMode _mode = LayoutMode::Auto;
  std::vector<std::pair<std::string, uint64_t>> _missing_since;
};

}  // namespace fpv
