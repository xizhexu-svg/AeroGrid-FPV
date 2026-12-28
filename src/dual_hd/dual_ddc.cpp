#include "dual_hd/dual_ddc.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>

#if defined(__AVX2__)
#include <immintrin.h>
#endif

namespace quad::dual_hd {

namespace {
constexpr double kPi = 3.14159265358979323846;
constexpr double kTwoPi = 2.0 * kPi;
constexpr double kKaiserBeta = 5.6;

// 零阶修正贝塞尔函数 I0(x)，级数展开避开不同平台 std::cyl_bessel_i 差异
double bessel_i0(double x) {
    const double ax = std::abs(x);
    double sum = 1.0;
    double term = 1.0;
    const double half_x_sq = 0.25 * ax * ax;
    for (int k = 1; k < 40; ++k) {
        term *= half_x_sq / (static_cast<double>(k) * static_cast<double>(k));
        sum += term;
        if (term < sum * 1e-14) break;
    }
    return sum;
}

inline int16_t clamp_i16(float v, uint64_t& clips) {
    const long r = std::lrintf(v);
    if (r > 32767) {
        ++clips;
        return 32767;
    }
    if (r < -32768) {
        ++clips;
        return -32768;
    }
    return static_cast<int16_t>(r);
}
}  // namespace

void DdcDecim2::init_halfband_taps() {
    if (taps_ready_) return;
    const double denom = bessel_i0(kKaiserBeta);
    double raw[kOddTapPairs]{};
    double odd_sum = 0.0;

    for (int j = 0; j < kOddTapPairs; ++j) {
        const int d = 2 * j + 1;
        const double ratio = static_cast<double>(d) / static_cast<double>(kHalfOrder);
        const double arg = std::max(0.0, 1.0 - ratio * ratio);
        const double win = bessel_i0(kKaiserBeta * std::sqrt(arg)) / denom;
        const double sign = (j % 2 == 0) ? 1.0 : -1.0;
        const double h_ideal = sign / (kPi * static_cast<double>(d));
        raw[j] = h_ideal * win;
        odd_sum += raw[j];
    }

    // 固定中心抽头为 0.5，归一化奇数抽头使总直流增益严格等于 1.0
    const double scale = 0.25 / odd_sum;
    for (int j = 0; j < kOddTapPairs; ++j) {
        odd_taps_[j] = static_cast<float>(raw[j] * scale);
    }
    taps_ready_ = true;
}

void DdcDecim2::ensure_capacity(size_t out_pairs) {
    const size_t needed = static_cast<size_t>(kHistoryPairs) + out_pairs;
    if (even_re_.size() < needed) {
        even_re_.resize(needed, 0.0f);
        even_im_.resize(needed, 0.0f);
        odd_re_.resize(needed, 0.0f);
        odd_im_.resize(needed, 0.0f);
    }
}

void DdcDecim2::configure(double freq_offset_mhz, double fs_in_mhz, float out_gain) {
    init_halfband_taps();
    omega_ = (fs_in_mhz > 0.0) ? (-kTwoPi * (freq_offset_mhz / fs_in_mhz)) : 0.0;
    out_gain_ = out_gain;
    reset();
}

void DdcDecim2::reset() {
    phase_ = 0.0;
    clip_count_ = 0;
    ensure_capacity(4096);
    std::fill(even_re_.begin(), even_re_.end(), 0.0f);
    std::fill(even_im_.begin(), even_im_.end(), 0.0f);
    std::fill(odd_re_.begin(), odd_re_.end(), 0.0f);
    std::fill(odd_im_.begin(), odd_im_.end(), 0.0f);
}

size_t DdcDecim2::process_cs16(const int16_t* in_iq, size_t in_complex_count, int16_t* out_iq) {
    if (!taps_ready_) init_halfband_taps();
    const size_t m_count = in_complex_count / 2;
    if (m_count == 0 || in_iq == nullptr || out_iq == nullptr) return 0;

    ensure_capacity(m_count);

    // 1. 复数混频 + 奇偶分离至 SoA 缓冲
    //    每段 256 复样本重算一次 sincos，兼顾速度与浮点相位精度
    constexpr size_t kRenormStep = 256;
    const float w_cos = static_cast<float>(std::cos(omega_));
    const float w_sin = static_cast<float>(std::sin(omega_));
    const float w2_cos = static_cast<float>(std::cos(2.0 * omega_));
    const float w2_sin = static_cast<float>(std::sin(2.0 * omega_));

    for (size_t base = 0; base < m_count; base += kRenormStep) {
        const size_t end = std::min(base + kRenormStep, m_count);
        const double p0 = phase_ + omega_ * static_cast<double>(base * 2);
        float c_even = static_cast<float>(std::cos(p0));
        float s_even = static_cast<float>(std::sin(p0));
        float c_odd = c_even * w_cos - s_even * w_sin;
        float s_odd = s_even * w_cos + c_even * w_sin;

        for (size_t k = base; k < end; ++k) {
            const size_t in_idx = k * 4;
            const float re0 = static_cast<float>(in_iq[in_idx]);
            const float im0 = static_cast<float>(in_iq[in_idx + 1]);
            const float re1 = static_cast<float>(in_iq[in_idx + 2]);
            const float im1 = static_cast<float>(in_iq[in_idx + 3]);

            const size_t dst = static_cast<size_t>(kHistoryPairs) + k;
            even_re_[dst] = re0 * c_even - im0 * s_even;
            even_im_[dst] = re0 * s_even + im0 * c_even;
            odd_re_[dst]  = re1 * c_odd  - im1 * s_odd;
            odd_im_[dst]  = re1 * s_odd  + im1 * c_odd;

            const float ne_c = c_even * w2_cos - s_even * w2_sin;
            const float ne_s = s_even * w2_cos + c_even * w2_sin;
            c_even = ne_c;
            s_even = ne_s;

            const float no_c = c_odd * w2_cos - s_odd * w2_sin;
            const float no_s = s_odd * w2_cos + c_odd * w2_sin;
            c_odd = no_c;
            s_odd = no_s;
        }
    }

    phase_ = std::fmod(phase_ + omega_ * static_cast<double>(m_count * 2), kTwoPi);
    if (phase_ < 0.0) phase_ += kTwoPi;

    // 2. 单位步长对称半带 FIR + 2:1 抽取
    //    输出 m 中心位于 odd[m + 7]，左右奇数抽头 d=2j+1 对齐到 even[m + 7 - j] 与 even[m + 8 + j]
    const float* er = even_re_.data();
    const float* ei = even_im_.data();
    const float* or_p = odd_re_.data();
    const float* oi_p = odd_im_.data();
    const float gain = out_gain_;
    uint64_t clips = clip_count_;

    size_t m = 0;

#if defined(__AVX2__)
    const __m256 v_half = _mm256_set1_ps(0.5f);
    const __m256 v_gain = _mm256_set1_ps(gain);
    alignas(32) float tmp_re[8];
    alignas(32) float tmp_im[8];

    for (; m + 8 <= m_count; m += 8) {
        __m256 acc_re = _mm256_mul_ps(v_half, _mm256_loadu_ps(or_p + m + 7));
        __m256 acc_im = _mm256_mul_ps(v_half, _mm256_loadu_ps(oi_p + m + 7));

        for (int j = 0; j < kOddTapPairs; ++j) {
            const __m256 vt = _mm256_set1_ps(odd_taps_[j]);
            const __m256 sr = _mm256_add_ps(_mm256_loadu_ps(er + m + 7 - j),
                                            _mm256_loadu_ps(er + m + 8 + j));
            const __m256 si = _mm256_add_ps(_mm256_loadu_ps(ei + m + 7 - j),
                                            _mm256_loadu_ps(ei + m + 8 + j));
            acc_re = _mm256_add_ps(acc_re, _mm256_mul_ps(vt, sr));
            acc_im = _mm256_add_ps(acc_im, _mm256_mul_ps(vt, si));
        }

        _mm256_store_ps(tmp_re, _mm256_mul_ps(acc_re, v_gain));
        _mm256_store_ps(tmp_im, _mm256_mul_ps(acc_im, v_gain));

        for (int i = 0; i < 8; ++i) {
            out_iq[(m + i) * 2]     = clamp_i16(tmp_re[i], clips);
            out_iq[(m + i) * 2 + 1] = clamp_i16(tmp_im[i], clips);
        }
    }
#endif

    for (; m < m_count; ++m) {
        float acc_re = 0.5f * or_p[m + 7];
        float acc_im = 0.5f * oi_p[m + 7];
        for (int j = 0; j < kOddTapPairs; ++j) {
            const float tap = odd_taps_[j];
            acc_re += tap * (er[m + 7 - j] + er[m + 8 + j]);
            acc_im += tap * (ei[m + 7 - j] + ei[m + 8 + j]);
        }
        out_iq[m * 2]     = clamp_i16(acc_re * gain, clips);
        out_iq[m * 2 + 1] = clamp_i16(acc_im * gain, clips);
    }

    clip_count_ = clips;

    // 3. 保存本块尾部 kHistoryPairs 个复样本作为下一块重叠历史
    std::memmove(even_re_.data(), even_re_.data() + m_count, kHistoryPairs * sizeof(float));
    std::memmove(even_im_.data(), even_im_.data() + m_count, kHistoryPairs * sizeof(float));
    std::memmove(odd_re_.data(),  odd_re_.data() + m_count,  kHistoryPairs * sizeof(float));
    std::memmove(odd_im_.data(),  odd_im_.data() + m_count,  kHistoryPairs * sizeof(float));

    return m_count;
}

void DdcKeep40::init_lowpass_taps(double fs_in_mhz, double target_cutoff_mhz) {
    const double fs = (fs_in_mhz > 0.0) ? fs_in_mhz : 40.0;
    const double prev_cutoff = cutoff_mhz_;
    // 默认截止按 9.5 MHz @ 40 MS/s 的归一化频率缩放；显式指定其它截止时钳制到 [1.0, 0.45*fs]
    const double cut = (target_cutoff_mhz <= 0.0)
        ? (kCutoffMhz * (fs / 40.0))
        : (std::fabs(target_cutoff_mhz - kCutoffMhz) < 1e-9
               ? (kCutoffMhz * (fs / 40.0))
               : target_cutoff_mhz);
    cutoff_mhz_ = std::clamp(cut, 1.0, 0.45 * fs);
    if (taps_ready_ && std::fabs(fs - fs_in_mhz_) <= 1e-9 &&
        std::fabs(cutoff_mhz_ - prev_cutoff) <= 1e-9) {
        return;
    }
    const double fc = cutoff_mhz_ / fs;  // cycles/sample, one-sided
    const int mid = kTaps / 2;
    constexpr double kKaiserBetaKeep = 5.6;
    const double denom = bessel_i0(kKaiserBetaKeep);
    double raw[kTaps]{};
    double sum = 0.0;

    for (int n = 0; n < kTaps; ++n) {
        const int t = n - mid;
        double sinc;
        if (t == 0) {
            sinc = 2.0 * fc;
        } else {
            sinc = std::sin(kTwoPi * fc * static_cast<double>(t)) /
                   (kPi * static_cast<double>(t));
        }
        const double ratio = static_cast<double>(t) / static_cast<double>(mid);
        const double arg = std::max(0.0, 1.0 - ratio * ratio);
        const double win = bessel_i0(kKaiserBetaKeep * std::sqrt(arg)) / denom;
        raw[n] = sinc * win;
        sum += raw[n];
    }

    const double scale = (std::abs(sum) > 1e-18) ? (1.0 / sum) : 1.0;
    for (int n = 0; n < kTaps; ++n) {
        taps_[n] = static_cast<float>(raw[n] * scale);
    }
    taps_ready_ = true;
    fs_in_mhz_ = fs;
}

void DdcKeep40::ensure_capacity(size_t n_in) {
    if (hist_re_.size() != static_cast<size_t>(kHistory)) {
        hist_re_.assign(static_cast<size_t>(kHistory), 0.0f);
        hist_im_.assign(static_cast<size_t>(kHistory), 0.0f);
    }
    if (work_re_.size() < n_in) {
        work_re_.resize(n_in, 0.0f);
        work_im_.resize(n_in, 0.0f);
    }
    const size_t conv_n = static_cast<size_t>(kHistory) + n_in;
    if (conv_re_.size() < conv_n) {
        conv_re_.resize(conv_n, 0.0f);
        conv_im_.resize(conv_n, 0.0f);
    }
}

void DdcKeep40::configure(double freq_offset_mhz, double fs_in_mhz, float out_gain,
                          double cutoff_mhz) {
    init_lowpass_taps(fs_in_mhz, cutoff_mhz);
    omega_ = (fs_in_mhz > 0.0) ? (-kTwoPi * (freq_offset_mhz / fs_in_mhz)) : 0.0;
    out_gain_ = out_gain;
    reset();
}

void DdcKeep40::reset() {
    phase_ = 0.0;
    clip_count_ = 0;
    agc_gain_ = 1.0f;
    agc_initialized_ = false;
    hist_re_.assign(static_cast<size_t>(kHistory), 0.0f);
    hist_im_.assign(static_cast<size_t>(kHistory), 0.0f);
}

size_t DdcKeep40::process_cs16(const int16_t* in_iq, size_t in_complex_count, int16_t* out_iq) {
    if (!taps_ready_) init_lowpass_taps(fs_in_mhz_, cutoff_mhz_);
    if (in_complex_count == 0 || in_iq == nullptr || out_iq == nullptr) return 0;

    ensure_capacity(in_complex_count);

    constexpr size_t kRenormStep = 256;
    const float w_cos = static_cast<float>(std::cos(omega_));
    const float w_sin = static_cast<float>(std::sin(omega_));

    for (size_t base = 0; base < in_complex_count; base += kRenormStep) {
        const size_t end = std::min(base + kRenormStep, in_complex_count);
        const double p0 = phase_ + omega_ * static_cast<double>(base);
        float c = static_cast<float>(std::cos(p0));
        float s = static_cast<float>(std::sin(p0));
        for (size_t n = base; n < end; ++n) {
            const float re = static_cast<float>(in_iq[n * 2]);
            const float im = static_cast<float>(in_iq[n * 2 + 1]);
            work_re_[n] = re * c - im * s;
            work_im_[n] = re * s + im * c;
            const float nc = c * w_cos - s * w_sin;
            const float ns = s * w_cos + c * w_sin;
            c = nc;
            s = ns;
        }
    }

    phase_ = std::fmod(phase_ + omega_ * static_cast<double>(in_complex_count), kTwoPi);
    if (phase_ < 0.0) phase_ += kTwoPi;

    // 因果 FIR：输出 n 使用 hist+work 上长度为 kTaps 的窗口，群延迟 (kTaps-1)/2
    std::copy(hist_re_.begin(), hist_re_.end(), conv_re_.begin());
    std::copy(hist_im_.begin(), hist_im_.end(), conv_im_.begin());
    std::copy(work_re_.begin(), work_re_.begin() + static_cast<std::ptrdiff_t>(in_complex_count),
              conv_re_.begin() + kHistory);
    std::copy(work_im_.begin(), work_im_.begin() + static_cast<std::ptrdiff_t>(in_complex_count),
              conv_im_.begin() + kHistory);

    const float* cr = conv_re_.data();
    const float* ci = conv_im_.data();
    size_t n = 0;

#if defined(__AVX2__)
    for (; n + 8 <= in_complex_count; n += 8) {
        __m256 acc_re = _mm256_setzero_ps();
        __m256 acc_im = _mm256_setzero_ps();
        for (int k = 0; k < kTaps; ++k) {
            const __m256 vt = _mm256_set1_ps(taps_[k]);
            acc_re = _mm256_fmadd_ps(vt, _mm256_loadu_ps(cr + n + static_cast<size_t>(k)), acc_re);
            acc_im = _mm256_fmadd_ps(vt, _mm256_loadu_ps(ci + n + static_cast<size_t>(k)), acc_im);
        }
        _mm256_storeu_ps(work_re_.data() + n, acc_re);
        _mm256_storeu_ps(work_im_.data() + n, acc_im);
    }
#endif

    for (; n < in_complex_count; ++n) {
        float acc_re = 0.0f;
        float acc_im = 0.0f;
        for (int k = 0; k < kTaps; ++k) {
            const float tap = taps_[k];
            acc_re += tap * cr[n + static_cast<size_t>(k)];
            acc_im += tap * ci[n + static_cast<size_t>(k)];
        }
        work_re_[n] = acc_re;
        work_im_[n] = acc_im;
    }

    double energy = 0.0;
    for (size_t i = 0; i < in_complex_count; ++i) {
        const double re = static_cast<double>(work_re_[i]);
        const double im = static_cast<double>(work_im_[i]);
        energy += re * re + im * im;
    }

    std::copy(conv_re_.begin() + static_cast<std::ptrdiff_t>(in_complex_count),
              conv_re_.begin() + static_cast<std::ptrdiff_t>(in_complex_count + kHistory),
              hist_re_.begin());
    std::copy(conv_im_.begin() + static_cast<std::ptrdiff_t>(in_complex_count),
              conv_im_.begin() + static_cast<std::ptrdiff_t>(in_complex_count + kHistory),
              hist_im_.begin());

    const double rms = std::sqrt(energy / static_cast<double>(in_complex_count));
    constexpr double kRmsFloor = 1.0;
    if (rms > kRmsFloor) {
        const float target_g = std::clamp(
            static_cast<float>(static_cast<double>(kAgcTargetRms) / rms), 1e-3f, 64.0f);
        if (!agc_initialized_ || (rms * static_cast<double>(agc_gain_) > 12000.0)) {
            agc_gain_ = target_g;
            agc_initialized_ = true;
        } else {
            agc_gain_ += (target_g - agc_gain_) * 0.15f;
        }
    }
    const float gain = agc_gain_ * out_gain_;
    uint64_t clips = clip_count_;
    for (size_t n = 0; n < in_complex_count; ++n) {
        out_iq[n * 2]     = clamp_i16(work_re_[n] * gain, clips);
        out_iq[n * 2 + 1] = clamp_i16(work_im_[n] * gain, clips);
    }
    clip_count_ = clips;
    return in_complex_count;
}

void DualDdc::configure(double df0_mhz, double df1_mhz, double fs_in_mhz,
                        float gain0, float gain1, bool keep_fs) {
    keep_fs_ = keep_fs;
    if (keep_fs_) {
        k0_.configure(df0_mhz, fs_in_mhz, gain0);
        k1_.configure(df1_mhz, fs_in_mhz, gain1);
    } else {
        ch0_.configure(df0_mhz, fs_in_mhz, gain0);
        ch1_.configure(df1_mhz, fs_in_mhz, gain1);
    }
}

void DualDdc::configure_keep40(double df0_mhz, double df1_mhz, double fs_in_mhz,
                               float gain0, float gain1) {
    configure(df0_mhz, df1_mhz, fs_in_mhz, gain0, gain1, true);
}

void DualDdc::reset() {
    if (keep_fs_) {
        k0_.reset();
        k1_.reset();
    } else {
        ch0_.reset();
        ch1_.reset();
    }
}

size_t DualDdc::process_cs16(const int16_t* in_iq, size_t in_complex_count,
                             int16_t* out0_iq, int16_t* out1_iq) {
    if (keep_fs_) {
        const size_t n0 = k0_.process_cs16(in_iq, in_complex_count, out0_iq);
        const size_t n1 = k1_.process_cs16(in_iq, in_complex_count, out1_iq);
        return std::min(n0, n1);
    }
    const size_t n0 = ch0_.process_cs16(in_iq, in_complex_count, out0_iq);
    const size_t n1 = ch1_.process_cs16(in_iq, in_complex_count, out1_iq);
    return std::min(n0, n1);
}

}  // namespace quad::dual_hd
