#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace quad {

enum class AutoRecordMode : uint8_t {
    DvrOnly = 0,
    DiagOnly = 1,
    Both = 2,
};

enum class AutoRecordKindFilter : uint8_t {
    All = 0,
    HdZeroOnly = 1,
    AnalogOnly = 2,
};

enum class AutoRecordState : uint8_t {
    Idle = 0,
    LockWait,
    Recording,
    UnlockGrace,
    Cooldown,
};

// 位掩码：R=0, F=1, E=2, B=3, A=4, L=5
constexpr uint8_t kBandMaskAll = 0x3F;

struct AutoRecordConfig {
    bool enabled = false;
    AutoRecordMode mode = AutoRecordMode::DvrOnly;
    AutoRecordKindFilter kind_filter = AutoRecordKindFilter::All;
    uint8_t band_mask = kBandMaskAll;
    std::vector<std::string> channel_allowlist;  // 为空表示不限具体频点，只看 band_mask
    uint8_t slot_mask = 0xFF;                    // bit 0..7 对应槽位 1..8

    uint32_t lock_hold_ms = 800;                 // 连续锁定防抖
    uint32_t unlock_grace_ms = 3000;             // 失锁延迟停止
    uint32_t max_segment_sec = 0;                // 0=直到失锁，>0=自动切片续录
    uint32_t cooldown_sec = 5;                   // 停录后冷却
    bool snapshot_on_lock = false;               // 锁定触发时顺便保存一张 PNG 截图
    uint64_t disk_min_free_mb = 1024;            // 剩余空间保护阈值
};

struct AutoRecordInput {
    uint64_t now_ms = 0;         // 单调毫秒时钟（如 SDL_GetTicks()）
    int slot_index = 0;          // 0..7
    std::string_view ch_code;    // 如 "R1"、"F4" 或自定义频点 ""
    bool is_hdzero = true;
    bool locked = false;
    bool tdm_frozen = false;     // TDM 非当前槽位的冻结画面不触发自动录制
    bool dvr_active = false;     // 当前槽位是否正在录 DVR（用于同步手动停止）
    bool diag_active = false;    // 当前槽位是否正在诊断抓包
    uint64_t disk_free_mb = 0;   // 传 UINT64_MAX 表示跳过磁盘检查
};

struct AutoRecordAction {
    bool start_dvr = false;
    bool stop_dvr = false;
    bool start_diag = false;
    bool stop_diag = false;
    bool take_snapshot = false;
    bool split_segment = false;  // true 时通常先 stop_dvr 再立即 start_dvr
    bool disk_low_alert = false; // 仅在状态跃迁时触发一次，避免刷屏
    std::string reason_cn;
};

class AutoRecordController {
public:
    void set_config(const AutoRecordConfig& cfg);
    const AutoRecordConfig& config() const { return cfg_; }

    void reset();
    AutoRecordState state() const { return state_; }
    uint64_t rec_start_ms() const { return rec_start_ms_; }
    bool is_recording_session() const {
        return state_ == AutoRecordState::Recording || state_ == AutoRecordState::UnlockGrace;
    }

    AutoRecordAction update(const AutoRecordInput& in);

    // 通用工具，供 quad_config.cpp 读写 INI 复用
    static int band_bit_for_channel(std::string_view ch_code);
    static std::vector<std::string> parse_csv_list(std::string_view csv);
    static std::string join_csv_list(const std::vector<std::string>& items);

private:
    bool matches_filter(const AutoRecordInput& in) const;
    void emit_stop(const AutoRecordInput& in, AutoRecordAction& act);

    AutoRecordConfig cfg_;
    AutoRecordState state_ = AutoRecordState::Idle;
    uint64_t state_enter_ms_ = 0;
    uint64_t rec_start_ms_ = 0;
    uint64_t seg_start_ms_ = 0;
    uint64_t unlock_start_ms_ = 0;
    std::string active_ch_;
    bool active_is_hdz_ = true;
    bool started_dvr_ = false;
    bool started_diag_ = false;
    bool low_disk_latched_ = false;
};

}  // namespace quad
