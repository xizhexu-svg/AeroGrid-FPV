// SPDX-License-Identifier: GPL-2.0-only
#include "tdm_scheduler.h"

#include <algorithm>

namespace fpv {

void TdmScheduler::reset_visit_state() {
  for (int i = 0; i < 8; i++) {
    _empty_streak[i] = 0;
    _probe_wait[i] = 0;
  }
}

void TdmScheduler::apply_profile(int slot_count) {
  if (slot_count == 2) {
    analog_dwell_ms = 220;
    hdzero_dwell_ms = 280;
    empty_analog_ms = 120;
    empty_hdz_ms = 160;
  } else {
    analog_dwell_ms = 500;
    hdzero_dwell_ms = 700;
    empty_analog_ms = 250;
    empty_hdz_ms = 450;
  }
}

void TdmScheduler::set_enabled(bool enabled, int slot_count, uint64_t now_ms) {
  _enabled = enabled;
  _paused = false;
  _current = std::clamp(_current, 0, std::max(0, slot_count - 1));
  _last_switch_ms = now_ms;
  reset_visit_state();
}

bool TdmScheduler::tick(uint64_t now_ms, int slot_count, const std::vector<bool> &slot_is_hdz, bool current_locked) {
  if (!_enabled || _paused || slot_count <= 1) return false;
  _current = std::clamp(_current, 0, slot_count - 1);
  const bool is_hdz = (_current < static_cast<int>(slot_is_hdz.size())) ? slot_is_hdz[static_cast<size_t>(_current)] : false;
  const uint64_t dwell = dwell_for_slot(is_hdz, current_locked);
  if (now_ms < _last_switch_ms || now_ms - _last_switch_ms < dwell) return false;
  _current = (_current + 1) % slot_count;
  _last_switch_ms = now_ms;
  return true;
}

void TdmScheduler::note_visit_locked(int slot, bool locked) {
  if (slot < 0 || slot >= 8) return;
  if (locked) {
    _empty_streak[slot] = 0;
    _probe_wait[slot] = 0;
    return;
  }
  _empty_streak[slot]++;
  if (_empty_streak[slot] >= kEmptyBackoffAfter) _probe_wait[slot] = kEmptyProbeEvery - 1;
}

int TdmScheduler::pick_next_slot(int slot_count) {
  if (slot_count <= 1) return _current;
  const int start = (_current + 1) % slot_count;
  for (int n = 0; n < slot_count; n++) {
    const int cand = (start + n) % slot_count;
    if (cand >= 8) return cand;
    if (_empty_streak[cand] >= kEmptyBackoffAfter && _probe_wait[cand] > 0) {
      _probe_wait[cand]--;
      continue;
    }
    if (_empty_streak[cand] >= kEmptyBackoffAfter) _probe_wait[cand] = kEmptyProbeEvery - 1;
    return cand;
  }
  return start;
}

bool TdmScheduler::tick_live(uint64_t now_ms, int slot_count, const std::vector<bool> &slot_is_hdz, bool current_locked,
                             int finished_frames) {
  if (slot_count != 2) return tick(now_ms, slot_count, slot_is_hdz, current_locked);
  if (!_enabled || _paused) return false;
  _current = std::clamp(_current, 0, slot_count - 1);
  const bool is_hdz = (_current < static_cast<int>(slot_is_hdz.size())) ? slot_is_hdz[static_cast<size_t>(_current)] : false;
  const uint64_t elapsed = (now_ms >= _last_switch_ms) ? (now_ms - _last_switch_ms) : 0;
  const uint64_t dwell = dwell_for_slot(is_hdz, current_locked);
  const bool early = current_locked && finished_frames >= kEarlySwitchFrames && elapsed >= min_dwell_ms;
  const bool cold = !current_locked && elapsed >= std::max(kColdLockMs, min_dwell_ms);
  const uint64_t max_dwell = std::max(dwell, min_dwell_ms);
  const bool maxed = elapsed >= max_dwell && (current_locked || elapsed >= std::max(kColdLockMs, min_dwell_ms));
  if (!early && !cold && !maxed) return false;

  note_visit_locked(_current, current_locked);
  const int next = pick_next_slot(slot_count);
  _last_switch_ms = now_ms;
  if (next == _current) return false;
  _current = next;
  return true;
}

void TdmScheduler::jump_to(int slot_idx, int slot_count, uint64_t now_ms) {
  if (slot_count <= 0) return;
  _current = std::clamp(slot_idx, 0, slot_count - 1);
  _last_switch_ms = now_ms;
}

}  // namespace fpv
