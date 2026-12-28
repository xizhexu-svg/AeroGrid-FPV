#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace quad::dual_hd {

// 单路复混频 + 31 阶 Kaiser 窗半带 FIR 低通 + 2:1 抽取器
// 80 MS/s -> 40 MS/s（用于 HDZero Wide 27 MHz 相邻频点）
// 非线程安全；双路并行时每条分支各自持有一个实例，无锁零争用
class DdcDecim2 {
public:
    static constexpr int kHalfOrder = 15;          // 抽头范围 -15..+15，共 31 阶
    static constexpr int kOddTapPairs = 8;         // 非零奇数正半边抽头：1,3,5,7,9,11,13,15
    static constexpr int kHistoryPairs = 16;       // 跨块重叠历史（even/odd 各 16 个复样本）

    DdcDecim2() = default;

    // freq_offset_mhz: 目标信道相对于当前 LO 的偏移 (freq_target - freq_lo)
    //   例如 R1 位于 -18.5 MHz 时传入 -18.5，内部乘 exp(+j*2*pi*18.5/fs*n) 移回 DC
    // fs_in_mhz: 输入采样率（如 80.0 或 40.0）
    // out_gain: 输出数字增益（1.0 为单位增益）
    void configure(double freq_offset_mhz, double fs_in_mhz, float out_gain = 1.0f);

    // 清空滤波历史与相位累加器
    void reset();

    // 处理 in_complex_count 个交错 int16 (I,Q) 复样本（须为偶数；末尾单样本自动忽略）
    // out_iq 至少需能容纳 (in_complex_count / 2) 个复样本（即 in_complex_count 个 int16_t）
    // 返回实际输出的复样本数，同时累加内部饱和削顶计数
    size_t process_cs16(const int16_t* in_iq, size_t in_complex_count, int16_t* out_iq);

    uint64_t clip_count() const { return clip_count_; }
    void reset_clip_count() { clip_count_ = 0; }

    // 导出实际使用的归一化奇数抽头，供离线回放或 Python 对齐核验
    const float* odd_taps() const { return odd_taps_; }

private:
    void init_halfband_taps();
    void ensure_capacity(size_t out_pairs);

    bool taps_ready_ = false;
    float odd_taps_[kOddTapPairs]{};

    double omega_ = 0.0;        // 每输入样本弧度增量: -2*pi*(df / fs_in)
    double phase_ = 0.0;        // 块间连续相位（防长时间浮点旋转漂移）
    float out_gain_ = 1.0f;
    uint64_t clip_count_ = 0;

    // SoA 奇偶分离缓冲：[0 .. kHistoryPairs-1] 为上一块尾部历史
    std::vector<float> even_re_;
    std::vector<float> even_im_;
    std::vector<float> odd_re_;
    std::vector<float> odd_im_;
};

// 40 MS/s 原生速率复带通：NCO 混频 + 窗函数 sinc 低通，保持 40 MS/s 输出
// Narrow HDZero 为 17 MS/s OFDM，截止约 9.5 MHz（单边）/ ~19 MHz（双边）
// 块级数字 AGC 将复 RMS 归一到约 180；无抽取、无上采样
class DdcKeep40 {
public:
    static constexpr int kTaps = 63;               // 奇数长度窗函数 sinc
    static constexpr int kHistory = kTaps - 1;     // 跨块 FIR 历史
    static constexpr double kCutoffMhz = 9.5;      // 设计截止（按 fs=40 MS/s）
    static constexpr float kAgcTargetRms = 180.0f;

    DdcKeep40() = default;

    // freq_offset_mhz / fs_in_mhz / out_gain 约定与 DdcDecim2 相同
    void configure(double freq_offset_mhz, double fs_in_mhz, float out_gain = 1.0f,
                   double cutoff_mhz = kCutoffMhz);
    void reset();

    // 输出复样本数与输入相同；out_iq 至少容纳 in_complex_count 个复样本（2*in_complex_count 个 int16）
    size_t process_cs16(const int16_t* in_iq, size_t in_complex_count, int16_t* out_iq);

    uint64_t clip_count() const { return clip_count_; }
    void reset_clip_count() { clip_count_ = 0; }
    const float* taps() const { return taps_; }
    int tap_count() const { return kTaps; }
    double cutoff_mhz() const { return cutoff_mhz_; }

private:
    void init_lowpass_taps(double fs_in_mhz, double target_cutoff_mhz = kCutoffMhz);
    void ensure_capacity(size_t n_in);

    bool taps_ready_ = false;
    float taps_[kTaps]{};
    double cutoff_mhz_ = kCutoffMhz;
    double fs_in_mhz_ = 40.0;

    double omega_ = 0.0;
    double phase_ = 0.0;
    float out_gain_ = 1.0f;
    float agc_gain_ = 1.0f;
    bool agc_initialized_ = false;
    uint64_t clip_count_ = 0;

    std::vector<float> hist_re_;
    std::vector<float> hist_im_;
    std::vector<float> work_re_;
    std::vector<float> work_im_;
    std::vector<float> conv_re_;
    std::vector<float> conv_im_;
};

// 便捷封装：把同一块单链原始 IQ 分别下变频到两路独立基带
class DualDdc {
public:
    // keep_fs=false: 两路 DdcDecim2，输出采样率减半（80->40）
    // keep_fs=true:  两路 DdcKeep40，输出采样率与输入相同（40->40）
    void configure(double df0_mhz, double df1_mhz, double fs_in_mhz,
                   float gain0 = 1.0f, float gain1 = 1.0f, bool keep_fs = false);
    void configure_keep40(double df0_mhz, double df1_mhz, double fs_in_mhz = 40.0,
                          float gain0 = 1.0f, float gain1 = 1.0f);
    void reset();

    size_t process_cs16(const int16_t* in_iq, size_t in_complex_count,
                        int16_t* out0_iq, int16_t* out1_iq);

    bool keep_fs() const { return keep_fs_; }

    DdcDecim2& branch0() { return ch0_; }
    DdcDecim2& branch1() { return ch1_; }
    DdcKeep40& keep0() { return k0_; }
    DdcKeep40& keep1() { return k1_; }

    uint64_t clip_count0() const { return keep_fs_ ? k0_.clip_count() : ch0_.clip_count(); }
    uint64_t clip_count1() const { return keep_fs_ ? k1_.clip_count() : ch1_.clip_count(); }

private:
    bool keep_fs_ = false;
    DdcDecim2 ch0_;
    DdcDecim2 ch1_;
    DdcKeep40 k0_;
    DdcKeep40 k1_;
};

}  // namespace quad::dual_hd
