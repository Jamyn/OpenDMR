# SDR of 'ssb wave' segments: the carrier from the preceding 'ssb tone 1000 0' segment, a USB demod, power on the two
# vowels' harmonic lines vs the rest of 200-3000 Hz; the opposite side (-3000..-200) vs the wanted band
import json, sys
import numpy as np
from scipy import signal
D = r'C:\Users\shijq\AppData\Local\Temp\claude\28c51b291a184075\8f0e0406-6090-4f1c-a571-3c8ba499b3e9\scratchpad\ssb'
tag = sys.argv[1]
FS = 2_000_000
x = np.fromfile(rf'{D}\{tag}.iq', dtype=np.int8).astype(np.float32); iq = (x[0::2] + 1j * x[1::2]) / 128; iq -= iq.mean()
FC0 = 106.0e3
bb = iq * np.exp(-2j * np.pi * FC0 * np.arange(len(iq)) / FS)
y = signal.resample_poly(bb, 1, 250); fs = 8000.0
blk = 400; p = np.array([np.abs(y[i:i+blk]).mean() for i in range(0, len(y) - blk, blk)])
start = np.argmax(p > 0.02) * blk / fs
log = json.load(open(rf'{D}\{tag}_log.json')); base = log[0][0]
lines = []
for k in range(1, 40):
    lines += [k * 125.0, k * 8000.0 / 46]
lines = np.array(sorted(l for l in lines if 150 < l < 3200))
carrier = None
setting = ''
print(f"{'setting':34s} {'SDR':>6s} {'opp':>6s} {'level':>6s} {'offset':>6s} {'drift':>6s}")
for i, (t, cmd) in enumerate(log):
    if cmd.startswith('mem set'):
        setting = cmd
    if ' | ' in cmd:
        setting = cmd.split(' | ')[1]
    if not cmd.startswith('ssb '):
        continue
    a = t - base + start + 0.15; b = log[i + 1][0] - base + start - 0.25
    seg = y[int(a * fs):int(b * fs)]
    if cmd.startswith('ssb tone 1000 0'):
        n = 1 << int(np.log2(len(seg))); S = np.abs(np.fft.fft(seg[:n] * np.blackman(n), 8 * n)); f = np.fft.fftfreq(8 * n, 1 / fs)
        m = (f > 500) & (f < 1500); carrier = f[m][np.argmax(S[m])] - 1000.0
        continue
    if not cmd.startswith('ssb wave') or carrier is None:
        continue
    # the drift (the radio warming up while it sends): track the strongest vowel line, take its wander out
    n = 1 << int(np.log2(len(seg)))
    Zc = np.abs(np.fft.fft(seg[:n] * np.blackman(n))) ** 2; fc_ = np.fft.fftfreq(n, 1 / fs)
    m = (fc_ - carrier > 300) & (fc_ - carrier < 1200)
    L = fc_[m][np.argmax(Zc[m])]
    tt = np.arange(len(seg)) / fs
    bp = signal.firwin(801, 15, fs=fs) * np.exp(2j * np.pi * L * (np.arange(801) - 400) / fs)
    line = np.convolve(seg, bp, mode='same')
    fi = np.angle(line[1:] * np.conj(line[:-1])) * fs / (2 * np.pi)
    fi = np.convolve(fi, np.ones(800) / 800, mode='same')
    drift = np.concatenate([[0], fi - L]); drift[:800] = drift[800]; drift[-800:] = drift[-801]
    drift -= np.median(drift)
    seg = seg * np.exp(-2j * np.pi * np.cumsum(drift) / fs)
    DRIFT_PP = drift.max() - drift.min()
    Z0 = np.abs(np.fft.fft(seg[:n] * np.blackman(n))) ** 2; f0 = np.fft.fftfreq(n, 1 / fs)
    best = None
    for off in np.arange(-12, 12, 0.1):  # the carrier: where the vowels' lines get the most power
        f = f0 - carrier - off
        near = np.zeros_like(f, dtype=bool)
        for l in lines:
            near |= np.abs(f - l) < 2.0
        band = (f > 200) & (f < 3000)
        w = Z0[band & near].sum()
        if best is None or w > best[0]:
            best = (w, off, near, band, f)
    want, off, near, band, f = best
    Z = Z0
    opp = (f < -200) & (f > -3000)
    rest = Z[band & ~near].sum()
    print(f"{(cmd.split(' | ')[0] + ' ' + setting[-12:]):34s} {10*np.log10(want/rest):6.1f} {10*np.log10(Z[opp].sum()/Z[band].sum()):6.1f} {np.abs(seg).mean():6.3f} {off:6.1f} {DRIFT_PP:6.1f}")
print(f'carrier {FC0 + carrier:.1f} Hz in the capture' if carrier is not None else 'no carrier reference')
