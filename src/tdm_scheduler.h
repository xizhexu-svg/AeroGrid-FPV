// SPDX-License-Identifier: GPL-2.0-only
// Pure, unit-testable single-dongle Time-Division Multiplexed (TDM) slot cycler.
// Used only when --tdm-quad / hotkey [T] is enabled with fewer dongles than slots.
#pragma once

#include <cstdint>
#include <vector>

namespace fpv {

class TdmScheduler {
 public:
  uint64_t analog_dwell_ms = 500;
  uint64_t hdzero_dwell_ms = 700;
  uint64_t empty_analog_ms = 250;
  uint64_t empty_hdz_ms = 450;
  uint64_t min_dwell_ms = 250;

  static constexpr uint64_t kColdLockMs = 380;
  static constexpr int kEarlySwitchFrames = 3;
  static constexpr int kEmptyBackoffAfter = 2;
  static constexpr int kEmptyProbeEvery = 5;

  void apply_profile(int slot_count);
  void set_enabled(bool enabled, int slot_count, uint64_t now_ms);
  bool enabled() const { return _enabled; }
  void set_paused(bool paused) { _paused = paused; }
  bool paused() const { return _paused; }

  int current_slot() const { return _current; }
  uint64_t dwell_for_slot(bool is_hdz, bool locked = true) const {
    if (is_hdz) return locked ? hdzero_dwell_ms : empty_hdz_ms;
    return locked ? analog_dwell_ms : empty_analog_ms;
  }

  // Advances to next slot when dwell time has elapsed (fast-skips empty/unlocked slots).
  // Returns true if current_slot() changed and caller should retune.
  bool tick(uint64_t now_ms, int slot_count, const std::vector<bool> &slot_is_hdz, bool current_locked = true);

  // Dual-slot live path: dwell is the fallback max. After a hop, kEarlySwitchFrames finished frames switch early once
  // min_dwell_ms has elapsed. Unlocked visits wait up to kColdLockMs. Does not change tick() semantics.
  bool tick_live(uint64_t now_ms, int slot_count, const std::vector<bool> &slot_is_hdz, bool current_locked,
                 int finished_frames);

  // Record whether the visit that just ended produced a picture. Two unlocked visits arm empty backoff.
  void note_visit_locked(int slot, bool locked);

  // Immediately jump to a slot (resets dwell timer).
  void jump_to(int slot_idx, int slot_count, uint64_t now_ms);

 private:
  int pick_next_slot(int slot_count);
  void reset_visit_state();

  bool _enabled = false;
  bool _paused = false;
  int _current = 0;
  uint64_t _last_switch_ms = 0;
  int _empty_streak[8] = {};
  int _probe_wait[8] = {};
};

}  // namespace fpv
