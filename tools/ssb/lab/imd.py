# Two-tone table per 'ssb tone' segment: named products (dB below the stronger tone), the 'mem set' value in force.
import json, sys
import numpy as np
from scipy import signal

D = r'C:\Users\shijq\AppData\Local\Temp\claude\28c51b291a184075\8f0e0406-6090-4f1c-a571-3c8ba499b3e9\scratchpad\ssb'
tag = sys.argv[1]
FS = 2_000_000
x = np.fromfile(rf'{D}\{tag}.iq', dtype=np.int8).astype(np.float32)
iq = (x[0::2] + 1j * x[1::2]) / 128
iq -= iq.mean()
blk = 2000
p = np.abs(iq[: len(iq) // blk * blk].reshape(-1, blk)).mean(axis=1)
start = np.argmax(p > 0.02) * blk / FS
log = json.load(open(rf'{D}\{tag}_log.json'))
base = log[0][0]
t_first = [l[0] for l in log if l[1].startswith('ssb tone')][0] - base + start
FC0 = 106.0e3
bb = iq * np.exp(-2j * np.pi * FC0 * np.arange(len(iq)) / FS)
y = signal.sosfiltfilt(signal.butter(6, 20e3, fs=FS, output='sos'), bb)[::20]
fs = FS / 20
inst = np.angle(y[1:] * np.conj(y[:-1])) * fs / (2 * np.pi)
fc = FC0 + inst[int((start + 0.1) * fs):int((t_first - 0.02) * fs)].mean()
y = y * np.exp(-2j * np.pi * (fc - FC0) * np.arange(len(y)) / fs)
print(f'carrier {fc:.0f}')
print(f"{'setting':22s} {'tones':10s} {'t2-t1':>6s} {'IMD3':>11s} {'IMD5':>11s} {'opp':>11s} {'carr':>6s} {'envsd':>6s}")
setting = ''
for i, (t, cmd) in enumerate(log):
    if cmd.startswith('mem set'):
        setting = cmd
    if ' | ' in cmd:
        setting = cmd.split(' | ')[1]
    if not cmd.startswith('ssb tone'):
        continue
    w = cmd.split(' | ')[0].split(); f1, f2, sgn = int(w[2]), int(w[3]), (1 if w[4] == 'usb' else -1)
    a = t - base + start + 0.1; b = log[i + 1][0] - base + start - 0.25
    seg = y[int(a * fs):int(b * fs)]
    n = len(seg)
    S = np.abs(np.fft.fft(seg * np.blackman(n))) ** 2
    f = np.fft.fftfreq(n, 1 / fs)
    def lv(o):
        k = np.abs(f - sgn * o) < 30
        return 10 * np.log10(S[k].max() + 1e-20)
    t1, t2 = lv(f1), lv(f2)
    ref = max(t1, t2)
    d = lambda o: lv(o) - ref
    imd3 = (d(2 * f1 - f2), d(2 * f2 - f1)); imd5 = (d(3 * f1 - 2 * f2), d(3 * f2 - 2 * f1))
    opp = (d(-f1), d(-f2))
    envsd = np.abs(seg).std() / np.abs(seg).mean()
    print(f"{setting[-14:]:22s} {f1}+{f2:<5d} {t2 - t1:6.1f} {imd3[0]:5.1f}/{imd3[1]:5.1f} {imd5[0]:5.1f}/{imd5[1]:5.1f} "
          f"{opp[0]:5.1f}/{opp[1]:5.1f} {d(0):6.1f} {envsd:6.3f}")
