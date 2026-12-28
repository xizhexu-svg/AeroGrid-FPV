// SPDX-License-Identifier: GPL-2.0-only
#include "dual_path_ui.h"

#include <cmath>
#include <cstdio>

namespace fpv {

std::string dual_path_status_cn(bool tdm_enabled, int slot_count, int current_slot, bool diag_paused,
                                bool simultaneous_live, const std::string &sim_badge) {
  if (!tdm_enabled) return "单卡双路：关";
  const int ch = current_slot + 1;
  if (diag_paused) {
    return "诊断抓包中已锁定当前频点（通道" + std::to_string(ch) + "）";
  }
  if (slot_count == 2 && simultaneous_live) {
    return "单卡双路同时直收 40M · " + (sim_badge.empty() ? std::string("CH1+CH2") : sim_badge);
  }
  char buf[96];
  if (slot_count == 2) {
    std::snprintf(buf, sizeof(buf), "单卡双路：开 · 轮询通道%d · 非同时直收", ch);
    return buf;
  }
  if (slot_count <= 1) return "单卡双路：关 · 请先开双屏或点单卡双路";
  std::snprintf(buf, sizeof(buf), "单卡轮询：开 · 通道%d · 非同时直收", ch);
  return buf;
}

std::string rx_topology_status_cn(RxTopology topo, Sim40mSubstate sim_state, int slot_count,
                                  int tdm_current_slot, bool diag_paused,
                                  const std::string &sim_badge, double sim_lo_mhz) {
  (void)slot_count;
  switch (topo) {
    case RxTopology::MultiDongle:
      return "多网卡并行";
    case RxTopology::SingleDualSim40M:
      if (sim_state == Sim40mSubstate::PausedForDiag || diag_paused) {
        return "诊断抓包中已锁定通道1";
      }
      if (sim_state == Sim40mSubstate::Running) {
        return "单卡双路真同时 40M · " +
               (sim_badge.empty() ? std::string("CH1+CH2") : sim_badge) + " (LO " +
               std::to_string(std::lround(sim_lo_mhz)) + "M)";
      }
      if (sim_state == Sim40mSubstate::WaitingValidPair) {
        return "单卡双路待配对 · 请选绿框邻频或点一键配对";
      }
      return "单卡双路 · 等待 USB3 网卡上线";
    case RxTopology::SingleTdm:
      if (diag_paused) {
        return "诊断抓包中已锁定通道" + std::to_string(tdm_current_slot + 1);
      }
      return "单卡轮询：通道" + std::to_string(tdm_current_slot + 1) + " · 非同时直收";
    default: {
      const RxTopology unhandled = topo;
      (void)unhandled;
      break;
    }
  }
  return "多网卡并行";
}

std::string sim40m_waiting_reason_cn(const std::string &waiting_reason, double occupied_mhz,
                                     double limit_mhz) {
  if (!waiting_reason.empty()) return waiting_reason;
  const double cap = (limit_mhz > 0.0) ? limit_mhz : kSim40mLiveSpanCapMhz;
  if (occupied_mhz > 0.0) {
    char buf[128];
    std::snprintf(buf, sizeof(buf), "总跨度 %.1f MHz 超出 40 MS/s 实收上限（%.1f MHz）", occupied_mhz, cap);
    return buf;
  }
  char buf[96];
  std::snprintf(buf, sizeof(buf), "当前频点无法同时直收（40 MS/s 实收上限 %.1f MHz）", cap);
  return buf;
}

const char *sim40m_waiting_guidance_cn() {
  return "同时直收请用 Narrow 17MHz + F1/F2 类 20MHz 邻频，Wide 540p90 请切轮询(TDM)";
}

const char *sim40m_waiting_pair_hint_cn() {
  return "单卡双路待配对：请按 C 选绿框邻频或点「一键配对邻频」";
}

const char *sim40m_waiting_tdm_button_cn() { return "切到轮询(TDM)"; }

}  // namespace fpv
