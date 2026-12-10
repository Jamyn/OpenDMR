"""The SSB transmit measurements for the write-up (tools/ssb/notes_html.py): small arrays taken out of the HackRF
captures of 2026-12-05 (2 MS/s around 433.4 MHz, COM22 on 433.5) and their command logs.

  python tools/ssb/extract_measurements.py CAPTURE_DIR

CAPTURE_DIR holds the captures (NAME.iq, int8 I/Q) and logs (NAME_log.json) the test scripts wrote; the result goes to
tools/ssb/data/ssb_measurements.npz (a few tens of KB). The captures themselves (hundreds of MB) are not kept.
"""
import json
import os
import sys

import numpy as np
from scipy import signal

FS = 2_000_000
D = sys.argv[1]
OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'data', 'ssb_measurements.npz')


def load(tag):
    x = np.fromfile(os.path.join(D, tag + '.iq'), dtype=np.int8).astype(np.float32)
    iq = (x[0::2] + 1j * x[1::2]) / 128
    path = os.path.join(D, tag + '_log.json')
    return iq - iq.mean(), (json.load(open(path)) if os.path.exists(path) else None)


def start_of(iq):
    blk = 2000
    p = np.abs(iq[: len(iq) // blk * blk].reshape(-1, blk)).mean(axis=1)
    return np.argmax(p > 0.02) * blk / FS


def baseband(iq, fc, cut, dec):
    bb = iq * np.exp(-2j * np.pi * fc * np.arange(len(iq)) / FS)
    return signal.sosfiltfilt(signal.butter(6, cut, fs=FS, output='sos'), bb)[::dec]


def windows(log, start, prefix, a_off=0.1, b_off=0.25):
    base = log[0][0]
    for i, (t, cmd) in enumerate(log):
        if cmd.startswith(prefix):
            yield cmd, t - base + start + a_off, log[i + 1][0] - base + start - b_off


out = {}

# ---- the PA: AM-AM and AM-PM against drive 1600 (fw21: a 50 Hz square between X and 1600) ----
iq, log = load('fw21')
st = start_of(iq)
y = baseband(iq, 106.1e3, 10e3, 20); fs = 100_000
rows = []
for cmd, a, b in windows(log, st, 'ssb env'):
    X = int(cmd.split()[2])
    seg = y[int(a * fs):int(b * fs)]
    P = 2000; n = len(seg) // P
    S = seg[:n * P].reshape(n, P)
    A = np.abs(S).mean(axis=0)
    d = np.abs(np.diff(np.convolve(A, np.ones(50) / 50, mode='same')))
    e = np.argmax(d[100:-100]) + 100
    Sr = np.roll(S, -e, axis=1)
    w1, w2 = Sr[:, 600:950], Sr[:, 1600:1950]
    ratio = np.mean(w1.mean(axis=1) / w2.mean(axis=1))
    a1, a2 = np.abs(w1).mean(), np.abs(w2).mean()
    hi, lo, ph = (a1, a2, np.angle(ratio)) if a1 > a2 else (a2, a1, -np.angle(ratio))
    ampX, ampR, phX = (hi, lo, ph) if X > 1600 else (lo, hi, -ph)
    rows.append((X, ampX / ampR, np.degrees(phX)))
rows.append((1600, 1.0, 0.0))
out['pa_curve'] = np.array(sorted(rows))

# ---- the PA's bias line: small and large steps (fw6, square waves of 50 Hz) ----
iq, log = load('fw6')
st = start_of(iq)
y = baseband(iq, 106.1e3, 25e3, 10); fs = 200_000
amp = np.abs(y)
for cmd, a, b in windows(log, st, 'ssb env'):
    lo_, hi_ = cmd.split()[2:4]
    if (lo_, hi_) not in (('1400', '1600'), ('1000', '1600')):
        continue
    seg = amp[int(a * fs):int(b * fs)]
    P = 4000; n = len(seg) // P - 1
    fold = seg[:n * P].reshape(n, P).mean(axis=0)
    mid = (fold.max() + fold.min()) / 2
    up = np.where((fold[:-1] < mid) & (fold[1:] >= mid))[0][0]
    w = np.roll(fold, -(up - 200))
    hi = np.median(w[1500:1900]); lo = np.median(w[3500:3900])
    out['pa_step_%s' % lo_] = ((w - lo) / (hi - lo))[::10]   # 50 us a point, 20 ms

# ---- the FM path, streamed sines (fw18: gain vs frequency; fw23: gain and harmonics vs amplitude) ----
def fm_fits(tag, harmonics=False):
    iq, log = load(tag)
    st = start_of(iq)
    y = baseband(iq, 106.0e3, 15e3, 50); fs = 40000.0
    inst = np.angle(y[1:] * np.conj(y[:-1])) * fs / (2 * np.pi)
    inst = signal.sosfiltfilt(signal.butter(6, 3600, fs=fs, output='sos'), inst)[::5]; fs = 8000.0
    blk = 2000
    p = np.array([np.abs(y[i:i + blk]).mean() for i in range(0, len(y) - blk, blk)])
    st = np.argmax(p > 0.02) * blk / 40000.0
    res = []
    for cmd, a, b in windows(log, st, 'ssb fm', 0.15, 0.25):
        w = cmd.split(' | ')[0].split(); f0 = float(w[2]); A = float(w[3])
        seg = inst[int(a * fs):int(b * fs)]; tt = np.arange(len(seg)) / fs
        cols = [np.ones_like(tt), tt, tt ** 2]
        fl = [f0, 1000.0, 1250.0] + [h for h in (2 * f0, 3 * f0) if h < 3600]   # harmonics below the low pass only
        for f in fl:
            cols += [np.cos(2 * np.pi * f * tt), np.sin(2 * np.pi * f * tt)]
        M = np.vstack(cols).T
        c, *_ = np.linalg.lstsq(M, seg, rcond=None)
        am = [np.hypot(c[3 + 2 * k], c[4 + 2 * k]) for k in range(len(fl))] + [np.nan, np.nan]
        res.append((f0, A, am[0] / A, am[1] / (A / 4), 20 * np.log10(am[3] / am[0] + 1e-9), 20 * np.log10(am[4] / am[0] + 1e-9)))
    return np.array(res)


out['fm_lf'] = fm_fits('fw18')      # f, A, gain, ref gain, 2nd, 3rd
out['fm_amp'] = fm_fits('fw23')     # 750 Hz at 100 .. 3200 units
# static single sines of 1024 units (step12): the high end
out['fm_hf'] = np.array([[125, 0.552], [250, 0.529], [500, 0.516], [1000, 0.501], [1500, 0.519], [2000, 0.537],
                         [2500, 0.456], [3000, 0.254], [3500, 0.075]])

# ---- the staircase (step15: 400-unit steps every 2 ms, up then down; the instantaneous frequency folded) ----
iq, log = load('step15')
st = start_of(iq)
y = baseband(iq, 106.0e3, 30e3, 20); fs = 100_000
inst = np.angle(y[1:] * np.conj(y[:-1])) * fs / (2 * np.pi)
inst = signal.sosfiltfilt(signal.butter(4, 6000, fs=fs, output='sos'), inst)
k = [i for i, l in enumerate(log) if l[1] == 'stairs'][0]
base = log[0][0]
seg = inst[int((log[k][0] - base + st + 0.1) * fs):int((log[k + 1][0] - base + st - 0.3) * fs)]
best = None
for P in np.arange(6399.0, 6401.5, 0.02):
    n = int(len(seg) // P) - 1
    idx = (np.arange(6400)[None, :] * (P / 6400) + (np.arange(n) * P)[:, None])
    fold = np.interp(idx.ravel(), np.arange(len(seg)), seg).reshape(n, 6400)
    coh = np.var(fold.mean(axis=0)) / np.var(fold)
    if best is None or coh > best[0]:
        best = (coh, fold.mean(axis=0))
fold = best[1]
q = np.load(os.path.join(D, 'stair_units.npy'))
qi = q[(np.arange(6400) / 12.5).astype(int)].astype(float)
L = int(np.argmax([np.dot(np.roll(qi, s) - qi.mean(), fold - fold.mean()) for s in range(6400)]))
out['stairs'] = np.vstack([np.roll(qi, L)[::10], fold[::10]])   # 0.1 ms a point

# ---- spectra (dB, relative to the strongest line; the carrier at 0) ----
def spectrum(tag, prefix, which=0, fc=None, span=6000):
    iq, log = load(tag)
    st = start_of(iq)
    y = baseband(iq, 106.0e3, 20e3, 20); fs = 100_000
    if fc is None:   # the FM part before the first test: its mean instantaneous frequency
        first = [l[0] for l in log if l[1].startswith('ssb ')][0] - log[0][0] + st
        part = y[int((st + 0.1) * fs):int((first - 0.02) * fs)]
        fc = np.mean(np.angle(part[1:] * np.conj(part[:-1]))) * fs / (2 * np.pi)
    segs = [(a, b) for cmd, a, b in windows(log, st, prefix)]
    a, b = segs[which]
    seg = y[int(a * fs):int(b * fs)] * np.exp(-2j * np.pi * fc * np.arange(int(b * fs) - int(a * fs)) / fs)
    seg = signal.resample_poly(seg, 1, 5); fs2 = 20000
    f, P = signal.welch(seg, fs=fs2, nperseg=8192, return_onesided=False, window='blackman')
    f = np.fft.fftshift(f); P = np.fft.fftshift(P)
    m = np.abs(f) <= span
    return np.vstack([f[m], 10 * np.log10(P[m] / P[m].max() + 1e-12)])


out['spec_tone_usb'] = spectrum('fw1', 'ssb tone 1000 0 usb')
out['spec_tt_close'] = spectrum('fw16', 'ssb tone 1000 1200', 0)
out['spec_tt_wide'] = spectrum('fw16', 'ssb tone 700 1900', 0)

# the voice (voice4: the mic on the air, gate 1000): a long-term spectrum of the active part
iq, _ = load('voice4')
bb = iq * np.exp(-2j * np.pi * 106.15e3 * np.arange(len(iq)) / FS)
y = signal.resample_poly(bb, 1, 100); fs = 20000
on = np.where(np.abs(y) > 0.004)[0]
seg = y[on[0]:on[-1]]
f, P = signal.welch(seg, fs=fs, nperseg=4096, return_onesided=False, window='blackman')
f = np.fft.fftshift(f); P = np.fft.fftshift(P); m = np.abs(f) <= 6000
out['spec_voice'] = np.vstack([f[m], 10 * np.log10(P[m] / P[m].max() + 1e-12)])

np.savez_compressed(OUT, **out)
print('wrote', OUT, os.path.getsize(OUT) // 1024, 'KB:', ', '.join('%s %s' % (k, v.shape) for k, v in out.items()))
