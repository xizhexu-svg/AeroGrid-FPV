// SPDX-License-Identifier: GPL-2.0-only
// Status text for the live single-dongle dual-pane path.
#pragma once

#include <string>

#include "rx_topology.h"

namespace fpv {

// Live dual-pane on one dongle supports simultaneous 40 MS/s dual-DDC RX when frequency span fits,
// and falls back to fast TDM preview otherwise.
inline bool dual_path_enabled(bool tdm_enabled, int slot_count) {
  return tdm_enabled && slot_count == 2;
}

std::string dual_path_status_cn(bool tdm_enabled, int slot_count, int current_slot, bool diag_paused = false,
                                bool simultaneous_live = false, const std::string &sim_badge = "");

std::string rx_topology_status_cn(RxTopology topo, Sim40mSubstate sim_state, int slot_count,
                                  int tdm_current_slot, bool diag_paused,
                                  const std::string &sim_badge, double sim_lo_mhz);

// Live sim40m capture cap used by the planner (occupied span must stay <= this).
inline constexpr double kSim40mLiveSpanCapMhz = 38.0;

// Slot-2 waiting-card copy. Prefer planner waiting_reason; if empty and
// occupied_mhz > 0, format measured span vs the 38 MHz cap.
std::string sim40m_waiting_reason_cn(const std::string &waiting_reason, double occupied_mhz = 0.0,
                                     double limit_mhz = kSim40mLiveSpanCapMhz);
const char *sim40m_waiting_guidance_cn();
const char *sim40m_waiting_pair_hint_cn();
const char *sim40m_waiting_tdm_button_cn();

}  // namespace fpv
