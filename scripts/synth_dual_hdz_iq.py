#!/usr/bin/env python3
"""
synth_dual_hdz_iq.py
把两份 40 MS/s 实测 HDZero raw_iq.cs16 流式升采样到 80 MS/s，
分别搬移至 df0 / df1（默认 -18.5 / +18.5 MHz，模拟 R1+R2）后叠加导出，
用于离线验证 dual_ddc + 双 hdz::FrontEnd 的抗邻频干扰与远近效应容限。
"""

import argparse
import json
import math
import os
import sys
from pathlib import Path
import numpy as np


def bessel_i0(x: float) -> float:
    ax = abs(x)
    s = 1.0
    term = 1.0
    h2 = 0.25 * ax * ax
    for k in range(1, 40):
        term *= h2 / (k * k)
        s += term
        if term < s * 1e-14:
            break
    return s


def make_halfband_odd_taps(half_order: int = 15, beta: float = 5.6) -> np.ndarray:
    """与 src/dual_hd/dual_ddc.cpp 完全一致的 31 阶 Kaiser 窗半带偶数零抽头滤波器。"""
    n_pairs = (half_order + 1) // 2  # 8
    denom = bessel_i0(beta)
    raw = np.zeros(n_pairs, dtype=np.float64)
    for j in range(n_pairs):
        d = 2 * j + 1
        ratio = d / float(half_order)
        arg = max(0.0, 1.0 - ratio * ratio)
        win = bessel_i0(beta * math.sqrt(arg)) / denom
        sign = 1.0 if (j % 2 == 0) else -1.0
        raw[j] = (sign / (math.pi * d)) * win
    # 2x 插值时奇数相位增益须为 1.0（即 2 * sum(taps) == 0.5）
    raw *= 0.5 / np.sum(raw)
    return raw.astype(np.float32)


class HalfbandInterp2x:
    """流式 2x 半带插值：偶数输出直通，奇数输出经对称 16 抽头卷积。"""

    def __init__(self, interp_odd_taps: np.ndarray):
        self.taps = interp_odd_taps  # 长度 8（已乘 2，总和 0.5 -> 双边和 1.0）
        self.hist = np.zeros(16, dtype=np.complex64)  # 前一块末尾 16 个输入样本

    def process(self, x: np.ndarray) -> np.ndarray:
        n = x.shape[0]
        if n == 0:
            return np.empty(0, dtype=np.complex64)
        buf = np.concatenate((self.hist, x))  # 长度 16 + n
        out = np.empty(2 * n, dtype=np.complex64)
        out[0::2] = buf[7 : 7 + n]
        mid = np.zeros(n, dtype=np.complex64)
        for j, tap in enumerate(self.taps):
            mid += tap * (buf[7 - j : 7 - j + n] + buf[8 + j : 8 + j + n])
        out[1::2] = mid
        self.hist = buf[n : n + 16].copy()
        return out


def read_cs16_chunk(fp, max_complex_samples: int) -> np.ndarray:
    raw = np.fromfile(fp, dtype=np.int16, count=max_complex_samples * 2)
    n = raw.size // 2
    if n == 0:
        return np.empty(0, dtype=np.complex64)
    pairs = raw[: n * 2].reshape(n, 2)
    return pairs[:, 0].astype(np.float32) + 1j * pairs[:, 1].astype(np.float32)


def main():
    ap = argparse.ArgumentParser(description="Synthesize dual-channel 80 MS/s HDZero test IQ")
    ap.add_argument("--in0", required=True, help="Input 0 raw_iq.cs16 (40 MS/s)")
    ap.add_argument("--in1", required=True, help="Input 1 raw_iq.cs16 (40 MS/s)")
    ap.add_argument("--out", required=True, help="Output dual_80m_synth.cs16")
    ap.add_argument("--fs-in", type=float, default=40.0, help="Input sample rate MS/s (default: 40)")
    ap.add_argument("--out-fs", type=float, default=0.0, help="Output sample rate MS/s (default: 2x fs-in; 40 keeps native rate)")
    ap.add_argument("--df0-mhz", type=float, default=-18.5, help="Channel 0 offset MHz (default: -18.5)")
    ap.add_argument("--df1-mhz", type=float, default=+18.5, help="Channel 1 offset MHz (default: +18.5)")
    ap.add_argument("--gain0-db", type=float, default=0.0, help="Channel 0 gain dB")
    ap.add_argument("--gain1-db", type=float, default=0.0, help="Channel 1 gain dB (e.g. -12 for near-far)")
    ap.add_argument("--headroom-db", type=float, default=-6.0, help="Global sum scaling dB (default: -6.0)")
    ap.add_argument("--dc-offset", type=float, default=0.0, help="Injected LO DC leakage LSB (I=Q=val)")
    ap.add_argument("--noise-rms", type=float, default=0.0, help="Complex AWGN RMS per I/Q axis in LSB")
    ap.add_argument("--seconds", type=float, default=0.0, help="Max duration seconds (0 = full min length)")
    ap.add_argument("--chunk", type=int, default=65536, help="Input chunk size in complex samples")
    ap.add_argument("--seed", type=int, default=2026, help="RNG seed for AWGN")
    args = ap.parse_args()

    fs_out = args.out_fs if args.out_fs > 0.0 else args.fs_in * 2.0
    upsample = abs(fs_out - args.fs_in * 2.0) < 1e-6
    if not upsample and abs(fs_out - args.fs_in) > 1e-6:
        print("Error: --out-fs must be fs-in or 2*fs-in", file=sys.stderr)
        sys.exit(1)
    g0 = 10.0 ** ((args.gain0_db + args.headroom_db) / 20.0)
    g1 = 10.0 ** ((args.gain1_db + args.headroom_db) / 20.0)
    w0 = 2.0 * math.pi * (args.df0_mhz / fs_out)
    w1 = 2.0 * math.pi * (args.df1_mhz / fs_out)

    max_in = int(args.seconds * args.fs_in * 1e6) if args.seconds > 0 else 0
    taps = make_halfband_odd_taps()
    up0 = HalfbandInterp2x(taps)
    up1 = HalfbandInterp2x(taps)
    rng = np.random.default_rng(args.seed)

    os.makedirs(Path(args.out).parent, exist_ok=True)
    total_in = 0
    total_out = 0
    clip_count = 0
    peak_abs = 0.0
    idx_base = 0

    with open(args.in0, "rb") as f0, open(args.in1, "rb") as f1, open(args.out, "wb") as fout:
        while True:
            take = args.chunk
            if max_in > 0:
                rem = max_in - total_in
                if rem <= 0:
                    break
                take = min(take, rem)

            c0 = read_cs16_chunk(f0, take)
            c1 = read_cs16_chunk(f1, take)
            n = min(c0.shape[0], c1.shape[0])
            if n == 0:
                break
            c0 = c0[:n]
            c1 = c1[:n]

            y0 = up0.process(c0) if upsample else c0
            y1 = up1.process(c1) if upsample else c1
            m = y0.shape[0]
            k = np.arange(idx_base, idx_base + m, dtype=np.float64)
            osc0 = np.exp(1j * (w0 * k)).astype(np.complex64)
            osc1 = np.exp(1j * (w1 * k)).astype(np.complex64)

            mix = (g0 * y0 * osc0) + (g1 * y1 * osc1)
            if args.dc_offset != 0.0:
                mix += complex(args.dc_offset, args.dc_offset)
            if args.noise_rms > 0.0:
                noise = (rng.standard_normal(m) + 1j * rng.standard_normal(m)).astype(np.complex64)
                mix += np.float32(args.noise_rms) * noise

            inter = np.empty(m * 2, dtype=np.float32)
            inter[0::2] = mix.real
            inter[1::2] = mix.imag

            blk_peak = float(np.max(np.abs(inter)))
            if blk_peak > peak_abs:
                peak_abs = blk_peak
            clip_count += int(np.sum((inter > 32767.0) | (inter < -32768.0)))

            out_i16 = np.clip(np.rint(inter), -32768.0, 32767.0).astype(np.int16)
            out_i16.tofile(fout)

            total_in += n
            total_out += m
            idx_base += m

    if total_out == 0:
        print("Error: no samples written (check input paths).", file=sys.stderr)
        sys.exit(1)

    meta = {
        "in0": args.in0,
        "in1": args.in1,
        "out": args.out,
        "fs_in_msps": args.fs_in,
        "fs_out_msps": fs_out,
        "df0_mhz": args.df0_mhz,
        "df1_mhz": args.df1_mhz,
        "gain0_db": args.gain0_db,
        "gain1_db": args.gain1_db,
        "headroom_db": args.headroom_db,
        "dc_offset_lsb": args.dc_offset,
        "noise_rms_lsb": args.noise_rms,
        "samples_out": total_out,
        "duration_sec": round(total_out / (fs_out * 1e6), 6),
        "peak_abs": round(peak_abs, 2),
        "clip_count": clip_count,
        "clip_pct": round(100.0 * clip_count / (total_out * 2), 6),
    }
    meta_path = os.path.splitext(args.out)[0] + ".json"
    with open(meta_path, "w", encoding="utf-8") as mf:
        json.dump(meta, mf, ensure_ascii=False, indent=2)

    print(json.dumps(meta, ensure_ascii=False, indent=2))


if __name__ == "__main__":
    main()
