import json, sys
import numpy as np
from scipy import signal
tag = sys.argv[1]
FS = 2_000_000
x = np.fromfile(f'{tag}.iq', dtype=np.int8).astype(np.float32); iq = (x[0::2] + 1j * x[1::2]) / 128; iq -= iq.mean()
bb = iq * np.exp(-2j * np.pi * 106.0e3 * np.arange(len(iq)) / FS)
y = signal.sosfiltfilt(signal.butter(6, 15e3, fs=FS, output='sos'), bb)[::50]; fs = 40000.0
inst = np.angle(y[1:] * np.conj(y[:-1])) * fs / (2 * np.pi)
inst = signal.sosfiltfilt(signal.butter(6, 3000, fs=fs, output='sos'), inst)[::10]; fs = 4000.0
blk = 200; p = np.array([np.abs(y[i:i+blk*10]).mean() for i in range(0, len(y) - blk*10, blk*10)])
start = np.argmax(p > 0.02) * blk * 10 / 40000.0
log = json.load(open(f'{tag}_log.json')); base = log[0][0]
res = []
for i, (t, cmd) in enumerate(log):
    if not cmd.startswith('ssb fm'):
        continue
    f0 = float(cmd.split()[2]); amp = float(cmd.split()[3])
    a = t - base + start + 0.15; b = log[i + 1][0] - base + start - 0.25
    seg = inst[int(a * fs):int(b * fs)]; tt = np.arange(len(seg)) / fs
    cols = [np.ones_like(tt), tt, tt ** 2]
    for f in (f0, 1000.0, 1250.0):
        cols += [np.cos(2 * np.pi * f * tt), np.sin(2 * np.pi * f * tt)]
    M = np.vstack(cols).T
    c, *_ = np.linalg.lstsq(M, seg, rcond=None)
    A = [np.hypot(c[3 + 2 * k], c[4 + 2 * k]) for k in range(3)]
    resid = seg - M @ c
    res.append((f0, A[0] / amp, A[1] / (amp / 4), A[2] / (amp / 4), resid.std(), b - a))
print(f"{'Hz':>6s} {'gain':>7s} {'ref1000':>8s} {'ref1250':>8s} {'resid Hz':>9s} {'s':>5s}")
for r in res:
    print(f'{r[0]:6.0f} {r[1]:7.3f} {r[2]:8.3f} {r[3]:8.3f} {r[4]:9.1f} {r[5]:5.1f}')
np.save(f'{tag}_lf.npy', np.array(res))
