#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace quad::dual_hd {

enum class HdzBandwidth : uint8_t {
    Wide27 = 27,    // 常规 720p60 / 540p90 / 1080p30
    Narrow17 = 17,  // Nano 90 540p60 窄带
};

enum class DualCaptureMode : uint8_t {
    Simultaneous80,   // 单卡 80 MS/s 单天线 + 双 DDC 抽取至 40 MS/s
    Simultaneous40,   // 单卡 40 MS/s + 双 DDC 抽取至 20 MS/s（窄带试验）
    FallbackFastTdm,  // 超出单卡带宽，退回双路快速 TDM
    OverlapRejected,  // 两路空口频谱重叠，物理不可分
};

struct DualChannelRequest {
    double freq1_mhz = 5658.0;
    HdzBandwidth bw1 = HdzBandwidth::Wide27;
    double freq2_mhz = 5695.0;
    HdzBandwidth bw2 = HdzBandwidth::Wide27;
    bool allow_40m_narrow = true;  // 是否允许窄带走 40 MS/s 实验模式
};

struct DualHdPlan {
    DualCaptureMode mode = DualCaptureMode::FallbackFastTdm;
    bool simultaneous = false;
    bool experimental = false;     // 边缘逼近模拟中频滤波器滚降区

    double center_lo_mhz = 0.0;    // 网卡 LO 居中频点
    double df1_mhz = 0.0;          // 槽位 1 相对 LO 频偏 (freq1 - center_lo)
    double df2_mhz = 0.0;          // 槽位 2 相对 LO 频偏 (freq2 - center_lo)
    double occupied_bw_mhz = 0.0;  // 两路最外边缘总跨度
    double separation_mhz = 0.0;   // |freq2 - freq1|
    double margin_mhz = 0.0;       // 相对目标模式可用带宽的余量

    int capture_msps = 0;          // 网卡采集采样率 (80 / 40)
    int branch_out_msps = 0;       // 单路 DDC 输出采样率 (40 / 20)
    std::string reason_cn;         // UI 顶部状态提示文案
};

struct ChannelEntry {
    char band = 'R';
    int num = 1;
    int mhz = 5658;
    std::string code;  // 如 "R1"
};

// 返回 48 频点表（R/F/E/B/A/L，5080-6165 MHz）
const std::vector<ChannelEntry>& standard_channels();

// 规划单卡双路接收策略
DualHdPlan plan_dual_hd(const DualChannelRequest& req);

// 给定槽位 1 频点，返回所有可与它同卡同时直收（不重叠、不退回 TDM）的标准邻频
std::vector<ChannelEntry> compatible_neighbors(double freq1_mhz,
                                               HdzBandwidth bw1,
                                               HdzBandwidth bw2,
                                               bool allow_40m_narrow = true);

struct LiveDualRequest {
    double freq1_mhz = 5740.0;
    bool is_hdz1 = true;
    double freq2_mhz = 5760.0;
    bool is_hdz2 = true;
};

struct LiveDual40mPlan {
    bool simultaneous = false;
    bool overlap_rejected = false;
    double center_lo_mhz = 0.0;   // snapped 5 MHz Wi-Fi LO centre (5000 + 5*ch)
    double df1_mhz = 0.0;         // freq1_mhz - center_lo_mhz
    double df2_mhz = 0.0;         // freq2_mhz - center_lo_mhz
    double cutoff1_mhz = 9.5;     // DdcKeep40 LPF cutoff for branch 0
    double cutoff2_mhz = 9.5;     // DdcKeep40 LPF cutoff for branch 1
    bool hdz1_narrow = true;      // true -> hdz::Band::Narrow (17M), false -> hdz::Band::Wide (27M)
    bool hdz2_narrow = true;
    double occupied_bw_mhz = 0.0;
    double max_edge_offset_mhz = 0.0;
    std::string mode_badge_cn;    // e.g. "HDZ窄带×2" / "双模拟满帧" / "HDZ宽带+模拟" / "HDZ窄带+模拟"
    std::string reason_cn;
};

LiveDual40mPlan plan_live_simultaneous_40m(const LiveDualRequest& req);
std::vector<ChannelEntry> compatible_live_40m_neighbors(double other_freq_mhz,
                                                        bool other_is_hdz,
                                                        bool self_is_hdz);

}  // namespace quad::dual_hd
