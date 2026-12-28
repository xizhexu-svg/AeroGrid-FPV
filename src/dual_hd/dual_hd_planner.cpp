#include "dual_hd/dual_hd_planner.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>

namespace quad::dual_hd {

namespace {
constexpr double kMinFreqMhz = 5080.0;
constexpr double kMaxFreqMhz = 6165.0;

// 考虑 RTL8822BU 模拟 IF 滤波器边缘滚降，保留保护带
constexpr double kCleanSpan40Mhz = 35.0;
constexpr double kMaxSpan40Mhz   = 38.0;
constexpr double kCleanSpan80Mhz = 68.0;
constexpr double kMaxSpan80Mhz   = 74.0;

double bw_mhz(HdzBandwidth bw) {
    return static_cast<double>(static_cast<uint8_t>(bw));
}

std::string fmt_msg(const char* fmt, double a, double b) {
    char buf[160];
    std::snprintf(buf, sizeof(buf), fmt, a, b);
    return buf;
}
}  // namespace

const std::vector<ChannelEntry>& standard_channels() {
    static const std::vector<ChannelEntry> kTable = [] {
        struct BandDef {
            char code;
            std::array<int, 8> mhz;
        };
        // 与 FPV-QuadRX 48 频点表一致
        const std::array<BandDef, 6> kBands = {{
            {'R', {5658, 5695, 5732, 5769, 5806, 5843, 5880, 5917}},
            {'F', {5740, 5760, 5780, 5800, 5820, 5840, 5860, 5880}},
            {'E', {5705, 5685, 5665, 5645, 5885, 5905, 5925, 5945}},
            {'B', {5733, 5752, 5771, 5790, 5809, 5828, 5847, 5866}},
            {'A', {5865, 5845, 5825, 5805, 5785, 5765, 5745, 5725}},
            {'L', {5362, 5399, 5436, 5473, 5510, 5547, 5584, 5621}},
        }};
        std::vector<ChannelEntry> out;
        out.reserve(48);
        for (const auto& b : kBands) {
            for (int i = 0; i < 8; ++i) {
                ChannelEntry e;
                e.band = b.code;
                e.num = i + 1;
                e.mhz = b.mhz[i];
                e.code = std::string(1, b.code) + std::to_string(i + 1);
                out.push_back(std::move(e));
            }
        }
        return out;
    }();
    return kTable;
}

DualHdPlan plan_dual_hd(const DualChannelRequest& req) {
    DualHdPlan plan;

    if (req.freq1_mhz < kMinFreqMhz || req.freq1_mhz > kMaxFreqMhz ||
        req.freq2_mhz < kMinFreqMhz || req.freq2_mhz > kMaxFreqMhz) {
        plan.mode = DualCaptureMode::FallbackFastTdm;
        plan.reason_cn = "频点超出 5080-6165 MHz 接收范围";
        return plan;
    }

    const double w1 = bw_mhz(req.bw1);
    const double w2 = bw_mhz(req.bw2);
    const double sep = std::abs(req.freq2_mhz - req.freq1_mhz);
    const double min_non_overlap = 0.5 * (w1 + w2);

    // 取两路信号包络最左与最右边缘中点作为 LO，非对称带宽下可省余量
    const double lo_edge = std::min(req.freq1_mhz - 0.5 * w1, req.freq2_mhz - 0.5 * w2);
    const double hi_edge = std::max(req.freq1_mhz + 0.5 * w1, req.freq2_mhz + 0.5 * w2);
    const double occupied = hi_edge - lo_edge;
    const double fc = 0.5 * (lo_edge + hi_edge);

    plan.center_lo_mhz = fc;
    plan.df1_mhz = req.freq1_mhz - fc;
    plan.df2_mhz = req.freq2_mhz - fc;
    plan.separation_mhz = sep;
    plan.occupied_bw_mhz = occupied;

    if (sep + 1e-6 < min_non_overlap) {
        plan.mode = DualCaptureMode::OverlapRejected;
        plan.simultaneous = false;
        plan.reason_cn = fmt_msg("空口频谱重叠（间隔 %.1f MHz < 需 %.1f MHz）", sep, min_non_overlap);
        return plan;
    }

    if (req.allow_40m_narrow && occupied <= kMaxSpan40Mhz) {
        plan.mode = DualCaptureMode::Simultaneous40;
        plan.simultaneous = true;
        plan.experimental = (occupied > kCleanSpan40Mhz);
        plan.capture_msps = 40;
        plan.branch_out_msps = 20;
        plan.margin_mhz = kMaxSpan40Mhz - occupied;
        plan.reason_cn = plan.experimental
            ? fmt_msg("单卡 40 MS/s 窄带实验模式（跨度 %.1f MHz，余量 %.1f MHz）", occupied, plan.margin_mhz)
            : fmt_msg("单卡 40 MS/s 双路窄带直收（跨度 %.1f MHz，余量 %.1f MHz）", occupied, plan.margin_mhz);
        return plan;
    }

    if (occupied <= kMaxSpan80Mhz) {
        plan.mode = DualCaptureMode::Simultaneous80;
        plan.simultaneous = true;
        plan.experimental = (occupied > kCleanSpan80Mhz);
        plan.capture_msps = 80;
        plan.branch_out_msps = 40;
        plan.margin_mhz = kMaxSpan80Mhz - occupied;
        plan.reason_cn = plan.experimental
            ? fmt_msg("单卡 80 MS/s 临界直收（跨度 %.1f MHz，余量 %.1f MHz）", occupied, plan.margin_mhz)
            : fmt_msg("单卡 80 MS/s 单天线双路直收（跨度 %.1f MHz，余量 %.1f MHz）", occupied, plan.margin_mhz);
        return plan;
    }

    plan.mode = DualCaptureMode::FallbackFastTdm;
    plan.simultaneous = false;
    plan.margin_mhz = kMaxSpan80Mhz - occupied;
    plan.reason_cn = fmt_msg("总跨度 %.1f MHz 超出单卡 80 MS/s 上限（%.1f MHz），需快速分时", occupied, kMaxSpan80Mhz);
    return plan;
}

std::vector<ChannelEntry> compatible_neighbors(double freq1_mhz,
                                               HdzBandwidth bw1,
                                               HdzBandwidth bw2,
                                               bool allow_40m_narrow) {
    std::vector<ChannelEntry> result;
    for (const auto& entry : standard_channels()) {
        DualChannelRequest req{freq1_mhz, bw1, static_cast<double>(entry.mhz), bw2, allow_40m_narrow};
        DualHdPlan p = plan_dual_hd(req);
        if (p.simultaneous) {
            result.push_back(entry);
        }
    }
    return result;
}

namespace {
constexpr double kAnalogBwMhz = 9.0;
constexpr double kAnalogCutoffMhz = 6.5;
constexpr double kHdzNarrowBwMhz = 17.0;
constexpr double kHdzNarrowCutoffMhz = 9.5;
constexpr double kHdzWideBwMhz = 27.0;
constexpr double kHdzWideCutoffMhz = 14.5;
constexpr double kLiveMaxEdgeOffsetMhz = 19.5;

LiveDual40mPlan eval_candidate(double f1, bool is_hdz1, double bw1, double cut1, bool narrow1,
                               double f2, bool is_hdz2, double bw2, double cut2, bool narrow2,
                               const char* badge_cn) {
    (void)is_hdz1;
    (void)is_hdz2;
    LiveDual40mPlan p;
    const double sep = std::abs(f2 - f1);
    const double min_sep = std::max(10.0, 0.5 * (bw1 + bw2));
    const double lo_edge = std::min(f1 - 0.5 * bw1, f2 - 0.5 * bw2);
    const double hi_edge = std::max(f1 + 0.5 * bw1, f2 + 0.5 * bw2);
    const double occupied = hi_edge - lo_edge;
    const double fc = 0.5 * (lo_edge + hi_edge);
    const double hw_lo = 5000.0 + 5.0 * std::round((fc - 5000.0) / 5.0);
    const double max_edge = std::max(hw_lo - lo_edge, hi_edge - hw_lo);

    p.center_lo_mhz = hw_lo;
    p.df1_mhz = f1 - hw_lo;
    p.df2_mhz = f2 - hw_lo;
    p.cutoff1_mhz = cut1;
    p.cutoff2_mhz = cut2;
    p.hdz1_narrow = narrow1;
    p.hdz2_narrow = narrow2;
    p.occupied_bw_mhz = occupied;
    p.max_edge_offset_mhz = max_edge;
    p.overlap_rejected = (sep + 1e-6 < min_sep);
    p.simultaneous = !p.overlap_rejected &&
                     occupied <= kMaxSpan40Mhz + 1e-6 &&
                     max_edge <= kLiveMaxEdgeOffsetMhz + 1e-6;
    p.mode_badge_cn = badge_cn;

    if (p.overlap_rejected) {
        p.reason_cn = fmt_msg("空口频谱重叠（间隔 %.1f MHz < 需 %.1f MHz）", sep, min_sep);
    } else if (occupied > kMaxSpan40Mhz + 1e-6) {
        p.reason_cn = fmt_msg("总跨度 %.1f MHz 超出 40 MS/s 实收上限（%.1f MHz）", occupied, kMaxSpan40Mhz);
    } else if (max_edge > kLiveMaxEdgeOffsetMhz + 1e-6) {
        p.reason_cn = fmt_msg("LO 对齐后边缘偏移 %.1f MHz 超出上限（%.1f MHz）", max_edge, kLiveMaxEdgeOffsetMhz);
    } else {
        p.reason_cn = fmt_msg("40 MS/s 同收就绪（LO %.0f MHz，跨度 %.1f MHz）", hw_lo, occupied);
    }
    return p;
}
}  // namespace

LiveDual40mPlan plan_live_simultaneous_40m(const LiveDualRequest& req) {
    if (req.freq1_mhz < kMinFreqMhz || req.freq1_mhz > kMaxFreqMhz ||
        req.freq2_mhz < kMinFreqMhz || req.freq2_mhz > kMaxFreqMhz) {
        LiveDual40mPlan p;
        p.reason_cn = "频点超出 5080-6165 MHz 接收范围";
        return p;
    }

    if (req.is_hdz1 && req.is_hdz2) {
        return eval_candidate(req.freq1_mhz, true, kHdzNarrowBwMhz, kHdzNarrowCutoffMhz, true,
                              req.freq2_mhz, true, kHdzNarrowBwMhz, kHdzNarrowCutoffMhz, true,
                              "HDZ窄带×2");
    }

    if (!req.is_hdz1 && !req.is_hdz2) {
        return eval_candidate(req.freq1_mhz, false, kAnalogBwMhz, kAnalogCutoffMhz, true,
                              req.freq2_mhz, false, kAnalogBwMhz, kAnalogCutoffMhz, true,
                              "双模拟满帧");
    }

    const double bw1_wide = req.is_hdz1 ? kHdzWideBwMhz : kAnalogBwMhz;
    const double cut1_wide = req.is_hdz1 ? kHdzWideCutoffMhz : kAnalogCutoffMhz;
    const bool narrow1_wide = !req.is_hdz1;
    const double bw2_wide = req.is_hdz2 ? kHdzWideBwMhz : kAnalogBwMhz;
    const double cut2_wide = req.is_hdz2 ? kHdzWideCutoffMhz : kAnalogCutoffMhz;
    const bool narrow2_wide = !req.is_hdz2;

    LiveDual40mPlan wide_plan = eval_candidate(
        req.freq1_mhz, req.is_hdz1, bw1_wide, cut1_wide, narrow1_wide,
        req.freq2_mhz, req.is_hdz2, bw2_wide, cut2_wide, narrow2_wide,
        "HDZ宽带+模拟");
    if (wide_plan.simultaneous) {
        return wide_plan;
    }

    const double bw1_narrow = req.is_hdz1 ? kHdzNarrowBwMhz : kAnalogBwMhz;
    const double cut1_narrow = req.is_hdz1 ? kHdzNarrowCutoffMhz : kAnalogCutoffMhz;
    const double bw2_narrow = req.is_hdz2 ? kHdzNarrowBwMhz : kAnalogBwMhz;
    const double cut2_narrow = req.is_hdz2 ? kHdzNarrowCutoffMhz : kAnalogCutoffMhz;

    LiveDual40mPlan narrow_plan = eval_candidate(
        req.freq1_mhz, req.is_hdz1, bw1_narrow, cut1_narrow, true,
        req.freq2_mhz, req.is_hdz2, bw2_narrow, cut2_narrow, true,
        "HDZ窄带+模拟");
    return narrow_plan;
}

std::vector<ChannelEntry> compatible_live_40m_neighbors(double other_freq_mhz,
                                                        bool other_is_hdz,
                                                        bool self_is_hdz) {
    std::vector<ChannelEntry> result;
    for (const auto& entry : standard_channels()) {
        LiveDualRequest req{other_freq_mhz, other_is_hdz, static_cast<double>(entry.mhz), self_is_hdz};
        if (plan_live_simultaneous_40m(req).simultaneous) {
            result.push_back(entry);
        }
    }
    return result;
}

}  // namespace quad::dual_hd
