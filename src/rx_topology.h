// SPDX-License-Identifier: GPL-2.0-only
// Explicit session topology and single-dongle simultaneous 40 MS/s state machine.
#pragma once

#include <cstdint>
#include <string>

namespace fpv {

enum class RxTopology : uint8_t {
  MultiDongle = 0,
  SingleDualSim40M = 1,
  SingleTdm = 2,
};

enum class Sim40mSubstate : uint8_t {
  Inactive = 0,
  WaitingDongle = 1,
  WaitingValidPair = 2,
  Running = 3,
  PausedForDiag = 4,
};

struct RxSlotSpec {
  double mhz = 5658.0;
  bool is_hdz = true;
  bool comb = true;
  bool smooth_lines = true;
};

struct RxTransitionAction {
  bool stop_sim = false;
  bool start_sim = false;
  bool reconfigure_sim = false;
  bool retune_sim_lo = false;
  bool restore_slot0_watch = false;
  bool clear_tdm_worker = false;
  bool reset_tdm_scheduler = false;
  bool unbind_extra_slots = false;
  bool refresh_usb_bind = false;
  bool open_picker_for_slot1 = false;
  double sim_center_lo_mhz = 0.0;
  bool hdz0_narrow = false;
  bool hdz1_narrow = false;
  double cutoff0_mhz = 9.5;
  double cutoff1_mhz = 9.5;
  std::string sim_badge_cn;
  std::string toast_cn;
};

class RxSessionStateMachine {
 public:
  void init(RxTopology topo, int slot_count);

  RxTransitionAction set_topology(RxTopology next, int slot_count, bool dongle0_open,
                                  bool diag_active, const RxSlotSpec &s0, const RxSlotSpec &s1);
  RxTransitionAction on_slot_count_changed(int new_slot_count, bool dongle0_open, bool diag_active,
                                           const RxSlotSpec &s0, const RxSlotSpec &s1);
  RxTransitionAction on_slot_config_changed(bool dongle0_open, bool diag_active,
                                            const RxSlotSpec &s0, const RxSlotSpec &s1);
  RxTransitionAction on_dongle0_state_changed(bool dongle0_open, bool diag_active,
                                              const RxSlotSpec &s0, const RxSlotSpec &s1);
  RxTransitionAction on_diag_state_changed(bool diag_active, bool dongle0_open,
                                           const RxSlotSpec &s0, const RxSlotSpec &s1);
  // RawDual capture must not pause sim or restore slot-0 watch. Call this instead of
  // on_diag_state_changed while sim40m is Running. Watch-diag still uses on_diag_state_changed.
  RxTransitionAction on_raw_dual_diag_state_changed(bool capturing, bool dongle0_open,
                                                    const RxSlotSpec &s0, const RxSlotSpec &s1);
  void set_raw_dual_diag(bool on) { _raw_dual_diag = on; }
  bool raw_dual_diag() const { return _raw_dual_diag; }

  RxTopology topology() const { return _topology; }
  Sim40mSubstate sim_state() const { return _sim_state; }
  bool sim_running() const { return _sim_state == Sim40mSubstate::Running; }
  bool tdm_active() const { return _topology == RxTopology::SingleTdm; }
  bool is_single_dongle() const { return _topology != RxTopology::MultiDongle; }
  double active_lo_mhz() const { return _active_lo_mhz; }
  const std::string &active_badge() const { return _active_badge; }
  const std::string &waiting_reason() const { return _waiting_reason; }

 private:
  RxTransitionAction evaluate_sim40m(bool dongle0_open, bool diag_active, const RxSlotSpec &s0,
                                     const RxSlotSpec &s1, bool user_initiated);

  RxTopology _topology = RxTopology::MultiDongle;
  Sim40mSubstate _sim_state = Sim40mSubstate::Inactive;
  int _slot_count = 1;
  bool _dongle0_open = false;
  bool _diag_active = false;
  bool _raw_dual_diag = false;
  double _active_lo_mhz = 0.0;
  std::string _active_sig;
  std::string _active_badge;
  std::string _waiting_reason;
};

}  // namespace fpv
