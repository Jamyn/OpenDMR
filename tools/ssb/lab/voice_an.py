import sys
import numpy as np
from scipy import signal
from scipy.io import wavfile
tag = sys.argv[1]
FS = 2_000_000
x = np.fromfile(f'{tag}.iq', dtype=np.int8).astype(np.float32); iq = (x[0::2] + 1j * x[1::2]) / 128; iq -= iq.mean()
bb = iq * np.exp(-2j * np.pi * 106.15e3 * np.arange(len(iq)) / FS)
y = signal.resample_poly(bb, 1, 100); fs = 20000
# speech seconds only: those with real USB energy
rows = []
for t in np.arange(0, len(y) / fs - 1, 1.0):
    s = y[int(t * fs):int((t + 1) * fs)]
    if np.abs(s).mean() < 0.003:
        continue
    S = np.abs(np.fft.fftshift(np.fft.fft(s * np.hanning(len(s))))) ** 2; f = np.fft.fftshift(np.fft.fftfreq(len(s), 1 / fs))
    usb = S[(f > 300) & (f < 2700)].sum(); lsb = S[(f < -300) & (f > -2700)].sum()
    oob = S[(np.abs(f) > 3000) & (np.abs(f) < 6000)].sum()
    rows.append((t, 10 * np.log10(lsb / usb), 10 * np.log10(oob / usb), np.abs(s).mean()))
r = np.array(rows)
w = r[:, 3] / r[:, 3].sum()
print(f'{tag}: {len(r)} active seconds; opposite sideband (300-2700) median {np.median(r[:,1]):.1f} dB, power-weighted {10*np.log10(np.sum(w*10**(r[:,1]/10))):.1f} dB; '
      f'out of band 3-6 kHz median {np.median(r[:,2]):.1f} dB')
on = np.where(np.abs(y) > 0.004)[0]
seg = y[on[0]:on[-1]]
au = np.real(seg); au = signal.sosfiltfilt(signal.butter(4, [200, 3000], btype='band', fs=fs, output='sos'), au)
au = signal.resample_poly(au, 2, 5); au = au / np.abs(au).max() * 0.9
wavfile.write(f'{tag}_usb_demod.wav', 8000, (au * 32767).astype(np.int16))
