// SPDX-License-Identifier: GPL-2.0-only
#include "rx_topology.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "dual_hd/dual_hd_planner.h"

namespace fpv {

void RxSessionStateMachine::init(RxTopology topo, int slot_count) {
  _slot_count = std::clamp(slot_count, 1, 8);
  if (topo == RxTopology::SingleDualSim40M && _slot_count != 2) {
    _topology = RxTopology::MultiDongle;
  } else {
    _topology = topo;
  }
  _sim_state = (_topology == RxTopology::SingleDualSim40M) ? Sim40mSubstate::WaitingDongle
                                                           : Sim40mSubstate::Inactive;
  _dongle0_open = false;
  _diag_active = false;
  _raw_dual_diag = false;
  _active_lo_mhz = 0.0;
  _active_sig.clear();
  _active_badge.clear();
  _waiting_reason.clear();
}

RxTransitionAction RxSessionStateMachine::evaluate_sim40m(bool dongle0_open, bool diag_active,
                                                          const RxSlotSpec &s0,
                                                          const RxSlotSpec &s1,
                                                          bool user_initiated) {
  _dongle0_open = dongle0_open;
  _diag_active = diag_active;
  const Sim40mSubstate prev_state = _sim_state;
  const bool was_running = (prev_state == Sim40mSubstate::Running);

  RxTransitionAction act;
  // Watch-diag still pauses sim and restores slot-0 watch. RawDual capture keeps Running.
  if (diag_active && !_raw_dual_diag) {
    if (was_running) {
      act.stop_sim = true;
      act.restore_slot0_watch = true;
    }
    _sim_state = Sim40mSubstate::PausedForDiag;
    _active_sig.clear();
    _active_lo_mhz = 0.0;
    return act;
  }

  if (!dongle0_open) {
    if (was_running) {
      act.stop_sim = true;
    }
    _sim_state = Sim40mSubstate::WaitingDongle;
    _active_sig.clear();
    _active_lo_mhz = 0.0;
    return act;
  }

  const quad::dual_hd::LiveDual40mPlan plan =
      quad::dual_hd::plan_live_simultaneous_40m({s0.mhz, s0.is_hdz, s1.mhz, s1.is_hdz});

  if (!plan.simultaneous) {
    if (was_running) {
      act.stop_sim = true;
      act.restore_slot0_watch = true;
    }
    _sim_state = Sim40mSubstate::WaitingValidPair;
    _waiting_reason = plan.reason_cn;
    _active_sig.clear();
    _active_lo_mhz = 0.0;
    _active_badge.clear();
    act.open_picker_for_slot1 = user_initiated;
    if (user_initiated || was_running || prev_state != Sim40mSubstate::WaitingValidPair) {
      act.toast_cn = "频点跨度超出 40M（" + plan.reason_cn +
                     "），请在绿框中选邻频或点「一键配对邻频」（不会自动切回轮询）";
    }
    return act;
  }

  char sig_buf[256];
  std::snprintf(sig_buf, sizeof(sig_buf), "%.2f|%d|%d|%d|%.2f|%d|%d|%d|%.2f|%d|%d",
                s0.mhz, s0.is_hdz ? 1 : 0, s0.comb ? 1 : 0, s0.smooth_lines ? 1 : 0,
                s1.mhz, s1.is_hdz ? 1 : 0, s1.comb ? 1 : 0, s1.smooth_lines ? 1 : 0,
                plan.center_lo_mhz, plan.hdz1_narrow ? 1 : 0, plan.hdz2_narrow ? 1 : 0);
  const std::string sig(sig_buf);

  if (was_running && sig == _active_sig) {
    return RxTransitionAction{};
  }

  if (was_running && sig != _active_sig) {
    act.reconfigure_sim = true;
    act.retune_sim_lo = (std::fabs(plan.center_lo_mhz - _active_lo_mhz) > 0.01);
  } else {
    act.start_sim = true;
    act.retune_sim_lo = true;
    act.clear_tdm_worker = true;
  }

  _sim_state = Sim40mSubstate::Running;
  _active_lo_mhz = plan.center_lo_mhz;
  _active_sig = sig;
  _active_badge = plan.mode_badge_cn;
  _waiting_reason.clear();

  act.sim_center_lo_mhz = plan.center_lo_mhz;
  act.hdz0_narrow = plan.hdz1_narrow;
  act.hdz1_narrow = plan.hdz2_narrow;
  act.cutoff0_mhz = plan.cutoff1_mhz;
  act.cutoff1_mhz = plan.cutoff2_mhz;
  act.sim_badge_cn = plan.mode_badge_cn;

  if (user_initiated || !was_running || act.reconfigure_sim) {
    if (act.reconfigure_sim && !act.retune_sim_lo) {
      act.toast_cn = "已无缝更新双路参数：" + plan.mode_badge_cn;
    } else {
      act.toast_cn = "单卡双路真同时直收 40M：" + plan.reason_cn;
    }
  }
  return act;
}

RxTransitionAction RxSessionStateMachine::set_topology(RxTopology next, int slot_count,
                                                       bool dongle0_open, bool diag_active,
                                                       const RxSlotSpec &s0,
                                                       const RxSlotSpec &s1) {
  _slot_count = std::clamp(slot_count, 1, 8);
  _dongle0_open = dongle0_open;
  _diag_active = diag_active;

  if (next == RxTopology::SingleDualSim40M) {
    if (_slot_count != 2) {
      RxTransitionAction act;
      act.toast_cn = "单卡双路同时直收需要双屏（2路）";
      return act;
    }
    const bool entering = (_topology != RxTopology::SingleDualSim40M);
    _topology = RxTopology::SingleDualSim40M;
    RxTransitionAction act = evaluate_sim40m(dongle0_open, diag_active, s0, s1,
                                             /*user_initiated=*/true);
    if (entering) {
      act.unbind_extra_slots = true;
      act.clear_tdm_worker = true;
      act.reset_tdm_scheduler = true;
    }
    return act;
  }

  if (next == RxTopology::SingleTdm) {
    const bool was_sim = (_topology == RxTopology::SingleDualSim40M);
    const bool entering = (_topology != RxTopology::SingleTdm);
    _topology = RxTopology::SingleTdm;
    _sim_state = Sim40mSubstate::Inactive;
    _raw_dual_diag = false;
    _active_sig.clear();
    _active_lo_mhz = 0.0;
    _active_badge.clear();
    _waiting_reason.clear();

    RxTransitionAction act;
    if (was_sim) act.stop_sim = true;
    if (entering) {
      act.unbind_extra_slots = true;
      act.clear_tdm_worker = true;
      act.reset_tdm_scheduler = true;
      act.toast_cn = "单卡轮询已开启：仅适合逐路检查，同时接收请用「单卡双路」或多网卡";
    }
    return act;
  }

  // RxTopology::MultiDongle
  const bool was_sim = (_topology == RxTopology::SingleDualSim40M);
  const bool was_running = (_sim_state == Sim40mSubstate::Running);
  const bool was_tdm = (_topology == RxTopology::SingleTdm);
  const bool entering = (_topology != RxTopology::MultiDongle);
  _topology = RxTopology::MultiDongle;
  _sim_state = Sim40mSubstate::Inactive;
  _raw_dual_diag = false;
  _active_sig.clear();
  _active_lo_mhz = 0.0;
  _active_badge.clear();
  _waiting_reason.clear();

  RxTransitionAction act;
  if (was_sim) {
    act.stop_sim = true;
    if (was_running) act.restore_slot0_watch = true;
  }
  if (was_tdm) {
    act.clear_tdm_worker = true;
    act.restore_slot0_watch = true;
    act.reset_tdm_scheduler = true;
  }
  if (entering) {
    act.refresh_usb_bind = true;
    act.toast_cn = "已切回多网卡并行模式";
  }
  return act;
}

RxTransitionAction RxSessionStateMachine::on_slot_count_changed(int new_slot_count,
                                                                bool dongle0_open,
                                                                bool diag_active,
                                                                const RxSlotSpec &s0,
                                                                const RxSlotSpec &s1) {
  (void)s0;
  (void)s1;
  _slot_count = std::clamp(new_slot_count, 1, 8);
  _dongle0_open = dongle0_open;
  _diag_active = diag_active;

  RxTransitionAction act;
  if (_topology == RxTopology::SingleDualSim40M && _slot_count != 2) {
    const bool was_running = (_sim_state == Sim40mSubstate::Running);
    _topology = RxTopology::MultiDongle;
    _sim_state = Sim40mSubstate::Inactive;
    _raw_dual_diag = false;
    _active_sig.clear();
    _active_lo_mhz = 0.0;
    _active_badge.clear();
    _waiting_reason.clear();
    if (was_running) act.stop_sim = true;
    act.restore_slot0_watch = true;
    act.reset_tdm_scheduler = true;
    act.refresh_usb_bind = true;
    return act;
  }
  if (_topology == RxTopology::SingleTdm) {
    act.reset_tdm_scheduler = true;
  }
  return act;
}

RxTransitionAction RxSessionStateMachine::on_slot_config_changed(bool dongle0_open,
                                                                 bool diag_active,
                                                                 const RxSlotSpec &s0,
                                                                 const RxSlotSpec &s1) {
  _dongle0_open = dongle0_open;
  _diag_active = diag_active;
  if (_topology != RxTopology::SingleDualSim40M) return RxTransitionAction{};
  return evaluate_sim40m(dongle0_open, diag_active, s0, s1, /*user_initiated=*/false);
}

RxTransitionAction RxSessionStateMachine::on_dongle0_state_changed(bool dongle0_open,
                                                                   bool diag_active,
                                                                   const RxSlotSpec &s0,
                                                                   const RxSlotSpec &s1) {
  if (_dongle0_open == dongle0_open && _diag_active == diag_active) {
    return RxTransitionAction{};
  }
  _dongle0_open = dongle0_open;
  _diag_active = diag_active;
  if (_topology != RxTopology::SingleDualSim40M) return RxTransitionAction{};
  return evaluate_sim40m(dongle0_open, diag_active, s0, s1, /*user_initiated=*/false);
}

RxTransitionAction RxSessionStateMachine::on_diag_state_changed(bool diag_active,
                                                                bool dongle0_open,
                                                                const RxSlotSpec &s0,
                                                                const RxSlotSpec &s1) {
  if (_raw_dual_diag) {
    // RawDual capture is in progress: ignore watch-diag pause requests so sim stays Running.
    _dongle0_open = dongle0_open;
    if (_topology != RxTopology::SingleDualSim40M) return RxTransitionAction{};
    return evaluate_sim40m(dongle0_open, /*diag_active=*/false, s0, s1, /*user_initiated=*/false);
  }
  if (_diag_active == diag_active && _dongle0_open == dongle0_open) {
    return RxTransitionAction{};
  }
  _diag_active = diag_active;
  _dongle0_open = dongle0_open;
  if (_topology != RxTopology::SingleDualSim40M) return RxTransitionAction{};
  return evaluate_sim40m(dongle0_open, diag_active, s0, s1, /*user_initiated=*/false);
}

RxTransitionAction RxSessionStateMachine::on_raw_dual_diag_state_changed(bool capturing,
                                                                         bool dongle0_open,
                                                                         const RxSlotSpec &s0,
                                                                         const RxSlotSpec &s1) {
  _raw_dual_diag = capturing;
  _dongle0_open = dongle0_open;
  if (!capturing) _diag_active = false;
  if (_topology != RxTopology::SingleDualSim40M) return RxTransitionAction{};
  // Keep Running: never stop sim or restore watch for raw_dual capture.
  return evaluate_sim40m(dongle0_open, /*diag_active=*/false, s0, s1, /*user_initiated=*/false);
}

}  // namespace fpv
