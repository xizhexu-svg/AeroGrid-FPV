// SPDX-License-Identifier: GPL-2.0-only
#include "auto_card_manager.h"

#include <algorithm>
#include <map>

namespace fpv {

int auto_pane_count_for_cards(int card_count) {
  if (card_count <= 0) return 0;
  if (card_count == 1) return 1;
  if (card_count == 2) return 2;
  if (card_count <= 4) return 4;
  if (card_count <= 6) return 6;
  return 8;
}

int pane_count_for_layout(LayoutMode mode, int card_count) {
  switch (mode) {
    case LayoutMode::One: return 1;
    case LayoutMode::Two: return 2;
    case LayoutMode::Four: return 4;
    case LayoutMode::Auto: return auto_pane_count_for_cards(card_count);
  }
  return auto_pane_count_for_cards(card_count);
}

int placeholder_slot_for(LayoutMode mode, int card_count, int pane_count) {
  if (pane_count <= 0) return -1;
  if (mode == LayoutMode::Auto && card_count > 0 && card_count < pane_count) return pane_count - 1;
  return -1;
}

CardTickResult AutoCardManager::tick(uint64_t now_ms, const std::vector<UsbAdapterInfo> &online,
                                     const std::vector<CardSlotView> &slots) {
  CardTickResult out;
  out.online_count = static_cast<int>(online.size());
  out.topology_warnings = analyze_usb_topology(online);
  std::map<int, int> bus_counts;
  for (const auto &d : online) {
    if (!d.superspeed) out.usb2_count++;
    bus_counts[d.bus]++;
  }
  for (const auto &kv : bus_counts) {
    if (kv.second > 2) out.bus_crowded = true;
  }

  std::map<std::string, UsbAdapterInfo> online_by_key;
  for (const auto &d : online) online_by_key[adapter_key(d)] = d;

  auto missing_it = [&](const std::string &key) {
    return std::find_if(_missing_since.begin(), _missing_since.end(),
                        [&](const auto &p) { return p.first == key; });
  };

  std::vector<std::string> claimed;
  int held_missing = 0;
  for (const auto &slot : slots) {
    if (slot.bound_key.empty()) continue;
    const bool present = online_by_key.count(slot.bound_key) != 0;
    if (present) {
      auto it = missing_it(slot.bound_key);
      if (it != _missing_since.end()) _missing_since.erase(it);
      claimed.push_back(slot.bound_key);
      continue;
    }
    auto it = missing_it(slot.bound_key);
    if (it == _missing_since.end()) {
      _missing_since.emplace_back(slot.bound_key, now_ms);
      claimed.push_back(slot.bound_key);
      held_missing++;
      continue;
    }
    if (now_ms >= it->second && (now_ms - it->second) < kUnplugDebounceMs) {
      claimed.push_back(slot.bound_key);
      held_missing++;
      continue;
    }
    out.unbind_slots.push_back(slot.index);
    _missing_since.erase(it);
  }

  const int layout_cards = out.online_count + held_missing;
  out.pane_count = pane_count_for_layout(_mode, layout_cards);
  out.empty_guide = (layout_cards <= 0);
  out.placeholder_slot = placeholder_slot_for(_mode, layout_cards, out.pane_count);
  out.grid = compute_grid_dims(std::max(1, out.pane_count));

  if (_mode != LayoutMode::Auto) {
    for (const auto &slot : slots) {
      if (slot.bound_key.empty() || slot.index < out.pane_count) continue;
      if (std::find(out.unbind_slots.begin(), out.unbind_slots.end(), slot.index) == out.unbind_slots.end()) {
        out.unbind_slots.push_back(slot.index);
      }
    }
  }

  auto slot_taken = [&](int idx) {
    for (const auto &slot : slots) {
      if (slot.index != idx) continue;
      if (slot.bound_key.empty()) return false;
      if (std::find(out.unbind_slots.begin(), out.unbind_slots.end(), idx) != out.unbind_slots.end()) {
        return false;
      }
      return true;
    }
    return false;
  };

  auto key_claimed = [&](const std::string &key) {
    return std::find(claimed.begin(), claimed.end(), key) != claimed.end();
  };

  const int bind_limit = std::max(out.pane_count, 0);
  // Sticky restore: a remembered bus:port returns to its original slot.
  for (const auto &slot : slots) {
    if (slot.index < 0 || slot.index >= bind_limit) continue;
    if (slot_taken(slot.index)) continue;
    if (slot.preferred_key.empty()) continue;
    if (!online_by_key.count(slot.preferred_key) || key_claimed(slot.preferred_key)) continue;
    out.bind.push_back(CardBindOp{slot.index, slot.preferred_key});
    claimed.push_back(slot.preferred_key);
  }

  std::vector<UsbAdapterInfo> leftover;
  for (const auto &d : online) {
    if (!key_claimed(adapter_key(d))) leftover.push_back(d);
  }
  std::sort(leftover.begin(), leftover.end(), [](const UsbAdapterInfo &a, const UsbAdapterInfo &b) {
    if (a.continuous_video_capable != b.continuous_video_capable) return a.continuous_video_capable;
    if (a.superspeed != b.superspeed) return a.superspeed;
    return adapter_key(a) < adapter_key(b);
  });

  size_t next = 0;
  for (int i = 0; i < bind_limit && next < leftover.size(); i++) {
    bool already_binding = false;
    for (const auto &op : out.bind) {
      if (op.slot == i) already_binding = true;
    }
    if (slot_taken(i) || already_binding) continue;
    out.bind.push_back(CardBindOp{i, adapter_key(leftover[next++])});
  }
  return out;
}

}  // namespace fpv
