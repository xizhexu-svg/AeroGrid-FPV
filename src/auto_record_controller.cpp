#include "auto_record_controller.h"

#include <algorithm>
#include <cctype>

namespace quad {

namespace {
std::string to_upper_trim(std::string_view sv) {
    size_t b = 0;
    size_t e = sv.size();
    while (b < e && std::isspace(static_cast<unsigned char>(sv[b]))) ++b;
    while (e > b && std::isspace(static_cast<unsigned char>(sv[e - 1]))) --e;
    std::string out;
    out.reserve(e - b);
    for (size_t i = b; i < e; ++i) {
        out.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(sv[i]))));
    }
    return out;
}
}  // namespace

int AutoRecordController::band_bit_for_channel(std::string_view ch_code) {
    if (ch_code.empty()) return -1;
    const char c = static_cast<char>(std::toupper(static_cast<unsigned char>(ch_code[0])));
    switch (c) {
        case 'R': return 0;
        case 'F': return 1;
        case 'E': return 2;
        case 'B': return 3;
        case 'A': return 4;
        case 'L': return 5;
        default:  return -1;
    }
}

std::vector<std::string> AutoRecordController::parse_csv_list(std::string_view csv) {
    std::vector<std::string> items;
    size_t start = 0;
    while (start < csv.size()) {
        const size_t comma = csv.find(',', start);
        const size_t len = (comma == std::string_view::npos) ? (csv.size() - start) : (comma - start);
        std::string tok = to_upper_trim(csv.substr(start, len));
        if (!tok.empty()) items.push_back(std::move(tok));
        if (comma == std::string_view::npos) break;
        start = comma + 1;
    }
    return items;
}

std::string AutoRecordController::join_csv_list(const std::vector<std::string>& items) {
    std::string out;
    for (size_t i = 0; i < items.size(); ++i) {
        if (i > 0) out.push_back(',');
        out += items[i];
    }
    return out;
}

void AutoRecordController::set_config(const AutoRecordConfig& cfg) {
    cfg_ = cfg;
    for (auto& ch : cfg_.channel_allowlist) {
        ch = to_upper_trim(ch);
    }
}

void AutoRecordController::reset() {
    state_ = AutoRecordState::Idle;
    state_enter_ms_ = 0;
    rec_start_ms_ = 0;
    seg_start_ms_ = 0;
    unlock_start_ms_ = 0;
    active_ch_.clear();
    active_is_hdz_ = true;
    started_dvr_ = false;
    started_diag_ = false;
    low_disk_latched_ = false;
}

bool AutoRecordController::matches_filter(const AutoRecordInput& in) const {
    if (in.slot_index < 0 || in.slot_index >= 8) return false;
    if ((cfg_.slot_mask & (1u << in.slot_index)) == 0) return false;

    if (cfg_.kind_filter == AutoRecordKindFilter::HdZeroOnly && !in.is_hdzero) return false;
    if (cfg_.kind_filter == AutoRecordKindFilter::AnalogOnly && in.is_hdzero) return false;

    const std::string ch_norm = to_upper_trim(in.ch_code);
    if (!cfg_.channel_allowlist.empty()) {
        const auto it = std::find(cfg_.channel_allowlist.begin(), cfg_.channel_allowlist.end(), ch_norm);
        return it != cfg_.channel_allowlist.end();
    }

    const int bit = band_bit_for_channel(ch_norm);
    if (bit >= 0) {
        return (cfg_.band_mask & (1u << bit)) != 0;
    }
    // 非标准自定义 MHz 频点：仅当全波段开启时放行
    return cfg_.band_mask == kBandMaskAll;
}

void AutoRecordController::emit_stop(const AutoRecordInput& in, AutoRecordAction& act) {
    if (started_dvr_ && in.dvr_active) act.stop_dvr = true;
    if (started_diag_ && in.diag_active) act.stop_diag = true;
    started_dvr_ = false;
    started_diag_ = false;
}

AutoRecordAction AutoRecordController::update(const AutoRecordInput& in) {
    AutoRecordAction act;

    // 总开关关闭时立即收尾
    if (!cfg_.enabled) {
        if (is_recording_session()) {
            emit_stop(in, act);
            act.reason_cn = "自动录制已关闭";
        }
        state_ = AutoRecordState::Idle;
        low_disk_latched_ = false;
        return act;
    }

    // 磁盘保护阈值判断
    const bool disk_low = (cfg_.disk_min_free_mb > 0 && in.disk_free_mb < cfg_.disk_min_free_mb);
    if (disk_low) {
        if (is_recording_session()) {
            emit_stop(in, act);
            state_ = AutoRecordState::Idle;
            state_enter_ms_ = in.now_ms;
        } else if (state_ == AutoRecordState::LockWait) {
            state_ = AutoRecordState::Idle;
            state_enter_ms_ = in.now_ms;
        }
        if (!low_disk_latched_) {
            low_disk_latched_ = true;
            act.disk_low_alert = true;
            act.reason_cn = "磁盘剩余空间低于保护阈值，已暂停自动录制";
        }
        return act;
    }
    low_disk_latched_ = false;

    const bool eligible = (!in.tdm_frozen) && in.locked && matches_filter(in);
    const std::string cur_ch = to_upper_trim(in.ch_code);

    switch (state_) {
        case AutoRecordState::Idle: {
            if (eligible) {
                state_ = AutoRecordState::LockWait;
                state_enter_ms_ = in.now_ms;
                active_ch_ = cur_ch;
                active_is_hdz_ = in.is_hdzero;
            }
            break;
        }

        case AutoRecordState::LockWait: {
            if (!eligible || cur_ch != active_ch_ || in.is_hdzero != active_is_hdz_) {
                state_ = AutoRecordState::Idle;
                state_enter_ms_ = in.now_ms;
                break;
            }
            if (in.now_ms >= state_enter_ms_ + cfg_.lock_hold_ms) {
                const bool want_dvr = (cfg_.mode == AutoRecordMode::DvrOnly || cfg_.mode == AutoRecordMode::Both);
                const bool want_diag = (cfg_.mode == AutoRecordMode::DiagOnly || cfg_.mode == AutoRecordMode::Both);

                if (want_dvr && !in.dvr_active) {
                    act.start_dvr = true;
                    started_dvr_ = true;
                }
                if (want_diag && !in.diag_active) {
                    act.start_diag = true;
                    started_diag_ = true;
                }
                if (cfg_.snapshot_on_lock) act.take_snapshot = true;

                state_ = AutoRecordState::Recording;
                state_enter_ms_ = in.now_ms;
                rec_start_ms_ = in.now_ms;
                seg_start_ms_ = in.now_ms;
                act.reason_cn = "频段稳定锁定，开始自动录制";
            }
            break;
        }

        case AutoRecordState::Recording: {
            // 用户主动切频或切换制式：立即结束旧文件避免内容串频
            if (cur_ch != active_ch_ || in.is_hdzero != active_is_hdz_) {
                emit_stop(in, act);
                state_ = AutoRecordState::Cooldown;
                state_enter_ms_ = in.now_ms;
                act.reason_cn = "频道或制式已切换，结束当前自动录制";
                break;
            }

            // 外部已手动停掉全部录制任务时同步回落冷却
            if ((started_dvr_ && !in.dvr_active && !act.start_dvr) &&
                (!started_diag_ || !in.diag_active)) {
                started_dvr_ = false;
                started_diag_ = false;
                state_ = AutoRecordState::Cooldown;
                state_enter_ms_ = in.now_ms;
                break;
            }

            if (in.tdm_frozen) {
                // TDM 冻结期暂停计时不误触发，等待切回或退出录制
                break;
            }

            if (!in.locked || !matches_filter(in)) {
                if (cfg_.unlock_grace_ms == 0) {
                    emit_stop(in, act);
                    state_ = AutoRecordState::Cooldown;
                    state_enter_ms_ = in.now_ms;
                    act.reason_cn = "信号失锁，停止自动录制";
                } else {
                    state_ = AutoRecordState::UnlockGrace;
                    unlock_start_ms_ = in.now_ms;
                }
                break;
            }

            // 按 max_segment_sec 自动切片续录（仅切分 DVR）
            if (cfg_.max_segment_sec > 0 && started_dvr_ && in.dvr_active) {
                const uint64_t seg_ms = static_cast<uint64_t>(cfg_.max_segment_sec) * 1000ull;
                if (in.now_ms >= seg_start_ms_ + seg_ms) {
                    act.stop_dvr = true;
                    act.start_dvr = true;
                    act.split_segment = true;
                    seg_start_ms_ = in.now_ms;
                    act.reason_cn = "达到单段最大时长，自动切片续录";
                }
            }
            break;
        }

        case AutoRecordState::UnlockGrace: {
            if (cur_ch != active_ch_ || in.is_hdzero != active_is_hdz_) {
                emit_stop(in, act);
                state_ = AutoRecordState::Cooldown;
                state_enter_ms_ = in.now_ms;
                act.reason_cn = "频道已切换，结束当前自动录制";
                break;
            }
            if (eligible) {
                state_ = AutoRecordState::Recording;
                break;
            }
            if (in.now_ms >= unlock_start_ms_ + cfg_.unlock_grace_ms) {
                emit_stop(in, act);
                state_ = AutoRecordState::Cooldown;
                state_enter_ms_ = in.now_ms;
                act.reason_cn = "失锁超过延迟时间，停止自动录制";
            }
            break;
        }

        case AutoRecordState::Cooldown: {
            const uint64_t cd_ms = static_cast<uint64_t>(cfg_.cooldown_sec) * 1000ull;
            if (in.now_ms >= state_enter_ms_ + cd_ms) {
                state_ = AutoRecordState::Idle;
                state_enter_ms_ = in.now_ms;
            }
            break;
        }
    }

    return act;
}

}  // namespace quad
