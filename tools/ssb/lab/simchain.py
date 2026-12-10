import numpy as np
from scipy import signal
fs = 8000.
tab = np.load('wave_tables.npy'); A = tab[:64].astype(float); B = tab[64:].astype(float)
h = signal.firwin(63, 1250, window=('kaiser', 6.0), fs=fs); nn = np.arange(63) - 31; hc = h * np.exp(2j * np.pi * 1500 * nn / fs) * 2
N = int(fs * 2.2); t = np.arange(N); SRC = A[t % 64] + B[t % 46]
LINES = sorted(l for k in range(1, 40) for l in (k * 125.0, k * 8000 / 46) if 150 < l < 3200)
fH, Hr, Hi = np.load('step14_H.npy'); Hm = Hr + 1j * Hi
ph = np.unwrap(np.angle(Hm)); m = (fH > 200) & (fH < 2000); delay = -np.polyfit(fH[m], ph[m], 1)[0] / (2 * np.pi)
Hm = Hm * np.exp(2j * np.pi * fH * delay)          # the pure delay out: a plant without latency
PA_AMP = np.array([0, 983, 3932, 10322, 15598, 21266, 25854, 29721, 32767]) / 32767
PA_DAC = np.array([0, 1100, 1204, 1400, 1600, 1800, 2000, 2200, 2400])
def plant_freq(f_units):
    """TX RAM units -> Hz through the measured FM path (periodic extension; DC 0.707)"""
    F = np.fft.rfft(f_units); fr = np.fft.rfftfreq(len(f_units), 1 / fs)
    G = np.interp(fr, fH, Hm.real) + 1j * np.interp(fr, fH, Hm.imag)
    G[fr < fH[0]] = 0.707
    G[fr > fH[-1]] = Hm[-1]
    return np.fft.irfft(F * G, len(f_units))
def sdr(y):
    n = 1 << int(np.log2(len(y))); Z = np.abs(np.fft.fft(y[:n] * np.blackman(n))) ** 2; f = np.fft.fftfreq(n, 1 / fs)
    near = np.zeros_like(f, dtype=bool)
    for l in LINES: near |= np.abs(f - l) < 2
    band = (f > 200) & (f < 3000); opp = (f < -200) & (f > -3000)
    return 10 * np.log10(Z[band & near].sum() / Z[band & ~near].sum()), 10 * np.log10(Z[opp].sum() / Z[band].sum())
def chain(eq=None, src=SRC, env_ideal=False, limit_hz=3500, tau=1e-3, peak=0.5, unit_hz=0.7058):
    z = np.convolve(src, hc, mode='same'); z = z / np.percentile(np.abs(z), 99.9) * 0.9
    env = np.minimum(np.abs(z), 1); ph = np.angle(z)
    sent = 0.0; fc = np.zeros(N); lim = 2 * np.pi * limit_hz / fs
    for i in range(N):
        d = np.angle(np.exp(1j * (ph[i] - sent))); d = max(-lim, min(lim, d)); sent += d; fc[i] = d
    units = fc * fs / (2 * np.pi) / unit_hz
    if eq is not None:
        units = eq(units)
    hz = plant_freq(units)
    phase = np.cumsum(hz * 2 * np.pi / fs)
    if env_ideal:
        e = env
    else:
        d = np.interp(env * peak, PA_AMP, PA_DAC); a = 1 - np.exp(-1 / (fs * tau)); line = d[0]; out = np.zeros(N)
        for i in range(N):
            u = min(max(line + (d[i] - line) / a, 0), 4095); line += a * (u - line); out[i] = line
        e = np.interp(out, PA_DAC[1:], PA_AMP[1:], left=0)
    # align: the EQ's latency is not modelled here (zero phase), so no delay matching needed
    return sdr(e * np.exp(1j * phase))
if __name__ == '__main__':
    print('measured plant, ideal envelope:  SDR %.1f  opp %.1f' % chain(env_ideal=True))
    print('measured plant, PA envelope:     SDR %.1f  opp %.1f' % chain())
    print('(measured on air: SDR -1.7, opp -12.3)')
