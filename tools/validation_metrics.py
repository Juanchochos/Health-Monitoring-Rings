#!/usr/bin/env python3
"""Validation metrics for ECG/PPG recordings made with tools/serial_logger.py.

Usage:  python tools/validation_metrics.py recordings/phase3_fix.csv [more.csv ...] [--skip 8]

Each CSV row is "timestamp_us,ecg,red,ir" (one row per ECG sample, latest PPG
sample held). Prints the metrics used in the validation table:
sample rates, ECG morphology / noise / baseline, R-R statistics and BPM, PPG
AC/DC and pulse rate, ECG-vs-PPG BPM agreement and R-to-PPG-peak delay.

Needs numpy only. The ECG LSB is 1 V / (2^17 * gain) = 0.381 uV at gain 20.
"""
import argparse
import re

import numpy as np
from numpy.lib.stride_tricks import sliding_window_view

ECG_FS = 256.0
PPG_FS = 100.0
ECG_UV_PER_COUNT = 1e6 / (2 ** 17 * 20)  # ECG_GAIN_VV = 20
ROW = re.compile(r"^-?\d+,-?\d+,-?\d+,-?\d+$")


def load(path):
    rows = [tuple(map(int, l.split(","))) for l in open(path, errors="replace") if ROW.match(l.strip())]
    a = np.array(rows, dtype=np.int64)
    dt = np.diff(a[:, 0])
    keep = np.r_[True, (dt > 0) & (dt < 100000)]  # drop boot garbage / repeated rows
    return a[keep]


def bandpass(x, fs, lo, hi):
    x = x - x.mean()
    spec = np.fft.rfft(x)
    f = np.fft.rfftfreq(len(x), 1 / fs)
    spec[(f < lo) | (f > hi)] = 0
    return np.fft.irfft(spec, len(x))


def moving_median(x, n):
    pad = np.pad(x, (n // 2, n - 1 - n // 2), mode="edge")
    return np.median(sliding_window_view(pad, n), axis=1)


def find_peaks(x, thr, min_gap):
    peaks = []
    for i in range(1, len(x) - 1):
        if x[i] > thr and x[i] >= x[i - 1] and x[i] > x[i + 1] and (not peaks or i - peaks[-1] > min_gap):
            peaks.append(i)
    return np.array(peaks, dtype=int)


def analyse(path, skip_s):
    a = load(path)
    a = a[int(skip_s * ECG_FS):]
    t = (a[:, 0] - a[0, 0]) / 1e6
    ecg = a[:, 1].astype(float)
    dur = t[-1]
    print(f"\n=== {path}  ({dur:.1f} s analysed after skipping {skip_s:.0f} s) ===")

    # --- sample rates from device timestamps ---
    dts = np.diff(a[:, 0]) / 1e6
    print(f"ECG rate from timestamps: {1 / dts.mean():.2f} Hz (spacing sd {dts.std() * 1e6:.1f} us)")
    red, ir = a[:, 2].astype(float), a[:, 3].astype(float)
    changes = np.r_[True, (np.diff(red) != 0) | (np.diff(ir) != 0)]
    print(f"PPG distinct samples: {changes.sum() / dur:.2f} per s")

    # --- ECG ---
    e = bandpass(ecg, ECG_FS, 0.5, 40)
    spec = np.abs(np.fft.rfft((ecg - ecg.mean()) * np.hanning(len(ecg)))) ** 2
    f = np.fft.rfftfreq(len(ecg), 1 / ECG_FS)
    hum = 100 * spec[(f > 58) & (f < 62)].sum() / spec[f > 0.5].sum()
    en_spec = np.fft.rfft(e)
    en_spec[(f > 58) & (f < 62)] = 0
    en = np.fft.irfft(en_spec, len(e))
    pk = find_peaks(en, 0.5 * np.percentile(en, 99.5), int(0.35 * ECG_FS))
    have_ecg = len(pk) >= 5
    if not have_ecg:
        print("ECG: too few beats for statistics (electrodes not held?); PPG metrics follow")
    else:
        rr = np.diff(t[pk])
        good = (rr > 0.4) & (rr < 1.5)
        amp = en[pk] * ECG_UV_PER_COUNT
        base = moving_median(ecg, int(0.6 * ECG_FS))
        resid = ecg - base
        mask = np.ones(len(ecg), bool)
        for p in pk:
            mask[max(0, p - int(0.1 * ECG_FS)):p + int(0.1 * ECG_FS)] = False
        noise = resid[mask].std() * ECG_UV_PER_COUNT
        wander = (base.max() - base.min()) * ECG_UV_PER_COUNT
        print(f"ECG beats {len(pk)}  BPM {60 / np.median(rr[good]):.1f}  RR {rr[good].min():.2f}-{rr[good].max():.2f} s  "
              f"SDNN {rr[good].std() * 1000:.0f} ms  RMSSD {np.sqrt(np.mean(np.diff(rr[good]) ** 2)) * 1000:.0f} ms  "
              f"beats outside 0.4-1.5 s: {(~good).sum()}")
        print(f"ECG R amplitude {np.median(amp):.0f} uV (cv {amp.std() / amp.mean():.2f}), noise {noise:.1f} uV rms, "
              f"R/noise {np.median(amp) / noise:.1f}, baseline excursion {wander:.0f} uV, 60 Hz share {hum:.1f} %")

    # --- PPG ---
    ti, redi, iri = t[changes], red[changes], ir[changes]
    tu = np.arange(ti[0], ti[-1], 1 / PPG_FS)
    ru, iu = np.interp(tu, ti, redi), np.interp(tu, ti, iri)
    out = {}
    for name, u, raw in (("IR", iu, iri), ("Red", ru, redi)):
        b = bandpass(u, PPG_FS, 0.6, 3.5)
        sp = np.abs(np.fft.rfft(b * np.hanning(len(b)))) ** 2
        ff = np.fft.rfftfreq(len(b), 1 / PPG_FS)
        m = (ff > 0.6) & (ff < 3.5)
        k = ff[m][np.argmax(sp[m])]
        purity = 100 * sp[m & (abs(ff - k) < 0.15)].sum() / sp[m].sum()
        dc = raw.mean()
        win = int(PPG_FS * 1.2)
        pp = [np.ptp(b[i:i + win]) for i in range(0, len(b) - win, win)]
        out[name] = (b, dc)
        hf = bandpass(u, PPG_FS, 8, 40)
        sat = 100 * np.mean(raw >= 262000)
        print(f"PPG {name}: DC {dc:.0f} counts, AC/DC {100 * np.median(pp) / dc:.2f} % (median 1.2 s p-p), "
              f"pulse rate {k * 60:.1f} bpm, spectral purity {purity:.0f} %, "
              f"AC rms {b.std():.0f}, HF noise (8-40 Hz) rms {hf.std():.1f} counts, SNR {b.std() / hf.std():.1f}, "
              f"near-saturation {sat:.1f} %")
    r_ratio = (out["Red"][0].std() / out["Red"][1]) / (out["IR"][0].std() / out["IR"][1])
    print(f"Red/IR ratio of ratios R = {r_ratio:.3f}")

    # --- agreement and alignment ---
    if not have_ecg:
        return
    b = out["IR"][0]
    sp = np.abs(np.fft.rfft(b * np.hanning(len(b)))) ** 2
    ff = np.fft.rfftfreq(len(b), 1 / PPG_FS)
    m = (ff > 0.6) & (ff < 3.5)
    ppg_bpm = ff[m][np.argmax(sp[m])] * 60
    print(f"ECG BPM {60 / np.median(rr[good]):.1f} vs PPG BPM {ppg_bpm:.1f}: difference {abs(60 / np.median(rr[good]) - ppg_bpm):.1f}")
    delays = []
    for r in t[pk]:
        w = (tu > r + 0.1) & (tu < r + 0.6)
        if w.sum() > 5:
            delays.append(tu[w][np.argmin(b[w])] - r)  # raw IR minimum = systolic peak
    d = np.array(delays) * 1000
    print(f"R -> PPG systolic peak delay {np.median(d):.0f} ms (IQR {np.percentile(d, 25):.0f}-{np.percentile(d, 75):.0f}, "
          f"sd {d.std():.0f}, n {len(d)})")


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("files", nargs="+")
    ap.add_argument("--skip", type=float, default=8.0, help="seconds to skip at the start")
    args = ap.parse_args()
    for p in args.files:
        analyse(p, args.skip)
