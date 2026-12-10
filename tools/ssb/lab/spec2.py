# Each 'ssb tone' segment of a capture: the strongest spectral lines relative to the carrier (the mean instantaneous
# frequency of the FM part before: its CTCSS averages out), dB below the strongest line; and the named products.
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
sos = signal.butter(6, 20e3, fs=FS, output='sos')
y = signal.sosfiltfilt(sos, bb)[::20]
fs = FS / 20
inst = np.angle(y[1:] * np.conj(y[:-1])) * fs / (2 * np.pi)
fm = inst[int((start + 0.1) * fs):int((t_first - 0.02) * fs)]
fc = FC0 + fm.mean()
print(f'carrier {fc:.0f} Hz in the capture (FM part mean)')
y = y * np.exp(-2j * np.pi * (fc - FC0) * np.arange(len(y)) / fs)  # carrier at 0

for i, (t, cmd) in enumerate(log):
    if not cmd.startswith('ssb tone'):
        continue
    a = t - base + start + 0.1
    b = log[i + 1][0] - base + start - 0.25
    seg = y[int(a * fs):int(b * fs)]
    n = len(seg)
    S = np.abs(np.fft.fftshift(np.fft.fft(seg * np.blackman(n)))) ** 2
    f = np.fft.fftshift(np.fft.fftfreq(n, 1 / fs))
    SdB = 10 * np.log10(S + 1e-20)
    pk, _ = signal.find_peaks(SdB, distance=int(60 / (fs / n)))
    pk = pk[np.argsort(SdB[pk])[::-1][:10]]
    ref = SdB[pk[0]]
    print(f'\n{cmd} ({b - a:.2f} s): strongest lines')
    for k in sorted(pk, key=lambda k: f[k]):
        print(f'  {f[k]:+8.0f} Hz  {SdB[k] - ref:6.1f} dB')
    inst_s = np.angle(seg[1:] * np.conj(seg[:-1])) * fs / (2 * np.pi)
    print(f'  mean inst freq {inst_s.mean():.0f} Hz, |env| rel sd {np.abs(seg).std() / np.abs(seg).mean():.3f}')
