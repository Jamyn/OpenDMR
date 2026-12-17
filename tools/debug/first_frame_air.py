#!/usr/bin/env python3
"""The first voice frame of a transmission, off the air: the radio keyed over the cable, an RTL-SDR listening.

  python3 tools/debug/first_frame_air.py PORT ELF OUTDIR --transmit [--mode M ...] [--trials N]
  python3 tools/debug/first_frame_air.py decode FILE.npz ...

IT TRANSMITS: 438.000 MHz, 50 mW, about 1.5 s twice a trial. Use a dummy load, the RTL-SDR's whip near it. Modes:
DMR (in software), DMR-ENGINE (the HR_C7000's transmitter), NXDN, YSF, all simplex. A trial: a transmission with the
firmware's test tone frame in place of the speech (vocoder_tx_test), then a normal one; what is on the air first in the
second one? ELF: that of the image on the radio. Nothing is written to its flash; the VFO is put back.
"""
import argparse
import os
import signal as sig
import subprocess
import sys
import tempfile
import time

import numpy as np
from scipy import signal

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.join(HERE, '..', '..')
sys.path[:0] = [HERE] + [os.path.join(ROOT, *p) for p in (('dmr_soft', 'py'), ('nxdn', 'py'), ('ysf', 'py'),
                                                          ('vocoder', 'py'))]
TX = 438000000
RATE, OFFSET, FS = 1024000, 100000, 32000  # the dongle tuned OFFSET below, its DC spike away from the signal
TONE = 'CEA8FE83ACC458200A'
NAMES = {TONE: 'TONE (the transmission before)', 'B9E881526173002A6B': 'silence (the fix)',
         '99CAA0700550352A6B': "silence (the encoder's)"}
MODES = {'DMR': 'mode=DMR cc=1 ts=1', 'DMR-ENGINE': 'mode=DMR cc=1 ts=1', 'NXDN': 'mode=NXDN rate=48',
         'YSF': 'mode=YSF'}


# ---- the decoding

def tidy(bits72):
    """a received frame with its bit errors corrected, as hex; the errors"""
    from ambe_frame import decode_frame, encode_frame
    d49, e0, e1 = decode_frame(list(bits72))
    return bytes(np.packbits(np.array(encode_frame(d49), np.uint8))).hex().upper(), e0 + e1


def carrier_on(iq):
    """(start, end) samples of every transmission: 10 ms powers over the midpoint (dB) of noise and signal"""
    n = FS // 100
    p = 10 * np.log10(np.mean(np.abs(iq[:len(iq) // n * n].reshape(-1, n)) ** 2, axis=1) + 1e-9)
    lo, hi = np.percentile(p, 5), np.percentile(p, 99)
    on = np.flatnonzero(p > (lo + hi) / 2)
    runs = np.split(on, np.flatnonzero(np.diff(on) > 25) + 1)  # DMR: every other 30 ms is off
    return [(int(r[0] * n), int((r[-1] + 1) * n)) for r in runs if len(r) > 20], hi - lo


def disc(iq, cutoff):
    h = signal.firwin(129, cutoff, fs=FS)
    y = signal.fftconvolve(iq, h, 'same')
    return np.angle(y[1:] * np.conj(y[:-1])) * FS / (2 * np.pi)


def dmr(iq):
    import dmr_frames
    import dmr_lab as L
    x = signal.resample_poly(disc(iq, 6000), 1, FS // 8000)
    syncs = L.find_syncs(x, 0.3)
    voice = [s for s in syncs if s[1] == 'MS voice']
    if not voice:
        return 'no voice sync', []
    t, _, _, g, dc, _ = voice[0]
    before = [s for s in syncs if s[1] == 'MS data' and abs(t - s[0] - 480) < 8]  # the header, a burst (60 ms) before
    level = {3: 1, 1: 0, -1: 2, -3: 3}
    out = []
    for k in range(12):
        at = t + 480 * k
        if at + 133 * L.SPS > len(x) - 4:
            break
        _, sym, _ = dmr_frames.burst_dd(x, at, g, dc, 1.0, 1)
        out += [tidy(f) for f in dmr_frames.burst_frames([level[int(s)] for s in sym])]
    return 'voice burst A %s' % ('right after the voice LC header' if before else 'WITHOUT A HEADER BEFORE IT'), out


def nxdn(iq):
    import demod
    import frames as F
    f = disc(iq, 3600)
    f = demod.lowpass(f, FS, 2400 * 0.6)
    sps = FS / 2400
    best = (0, None)
    for phase in np.arange(0, sps, sps / 10):
        idx = (phase + np.arange(int((len(f) - phase - 1) / sps)) * sps).astype(int)
        c = demod.norm_corr(f[idx], demod.FSW_SYMBOLS)
        hits = np.flatnonzero(c > 0.93)
        # the train of frames 192 symbols apart with the most hits
        for h in hits:
            same = [k for k in hits if (k - h) % 192 == 0]
            if len(same) > best[0]:
                best = (len(same), (phase, np.array(same)))
    if best[1] is None:
        return 'no sync', []
    phase, hits = best[1]
    hits = np.arange(hits[0], hits[-1] + 1, 192)
    fr = F.frames(demod.frames(f, sps, phase, 1, hits), 0)
    out, note = [], ''
    for i, r in enumerate(fr):
        is_voice = ((r['lich'] >> 1) & 3) == 3  # LICH option 11: no half stolen
        if is_voice and not note:
            note = 'voice frame %s' % ('right after %d signalling frame(s)' % i if i else 'WITHOUT SIGNALLING BEFORE IT')
        if is_voice:
            out += [tidy(v) for v in r['vch']]
    return note or 'no voice frame', out


def ysf(iq):
    import demod_ysf as D
    import ysf as Y
    x = signal.resample_poly(disc(iq, 6000), 1, FS // 8000)
    out, note, head = [], '', 0
    for _, t, g, dc in D.find_syncs(x - np.mean(x), 1):
        bits = [b for s in D.decide(D.symbols(x - np.mean(x), t, g, dc, 1)) for b in (s >> 1, s & 1)]
        p = Y.parse_frame(bits)
        if p['fich'] and p['fich']['fi'] == Y.FI_HC:
            head += 1
        if 'voice' in p:
            note = note or 'V/D frame FN %d %s' % (p['fich']['fn'], 'right after the header frame' if head
                                                   else 'WITHOUT A HEADER BEFORE IT')
            out += [(Y.to_bytes(Y.d49_to_ambe72(d)).hex().upper(), e) for d, e in p['voice']]
    return note or 'no voice frame', out


def load_ysf_demod():
    """ysf/py/demod.py and nxdn/py/demod.py share a name"""
    import importlib.util
    spec = importlib.util.spec_from_file_location('demod_ysf', os.path.join(ROOT, 'ysf', 'py', 'demod.py'))
    m = importlib.util.module_from_spec(spec)
    sys.modules['demod_ysf'] = m
    spec.loader.exec_module(m)


def decode(path):
    d = np.load(path, allow_pickle=False)
    iq, mode = d['iq'], str(d['mode'])
    load_ysf_demod()
    runs, snr = carrier_on(iq)
    print('%s  %s  %s  carrier %.0f dB over the noise, ADC peak %d of 127, %d transmissions'
          % (os.path.basename(path), mode, str(d['git']), snr, int(d['peak']), len(runs)))
    res = []
    for a, b in runs[-2:]:
        part = iq[max(0, a - FS // 10):b + FS // 10]
        note, fr = {'DMR': dmr, 'DMR-ENGINE': dmr, 'NXDN': nxdn, 'YSF': ysf}[mode](part)
        show = ['%s e%d %s' % (f, e, NAMES.get(f, '')) for f, e in fr[:4]]
        print('   %.2f s long, %s, %d voice frames, %d the tone; first 4:' % ((b - a) / FS, note, len(fr),
                                                                          sum(f == TONE for f, _ in fr)))
        for s in show:
            print('      ' + s)
        res.append(fr)
    if len(res) == 2 and res[1]:
        print('   => second transmission starts with: %s' % NAMES.get(res[1][0][0], 'other ' + res[1][0][0]))


# ---- the trials

def record(path):
    cmd = ['rtl_sdr', '-f', str(TX - OFFSET), '-s', str(RATE), '-g', '19.7', path]
    return subprocess.Popen(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def to_baseband(path):
    b = np.fromfile(path, np.uint8)
    b = b[:len(b) // 2 * 2]
    x = ((b[0::2].astype(np.float32) - 127.4) + 1j * (b[1::2].astype(np.float32) - 127.4)).astype(np.complex64)
    peak = float(np.max(np.abs(x)))
    x *= np.exp(-2j * np.pi * OFFSET / RATE * np.arange(len(x))).astype(np.complex64)
    return signal.resample_poly(x, 1, RATE // FS, window=('kaiser', 10.0)).astype(np.complex64), peak


class Bench:
    def __init__(self, port, elf_path):
        import dm32dbg
        import elf
        from radio import Radio
        self.r = Radio(port)
        self.m = dm32dbg.Radio.__new__(dm32dbg.Radio)
        self.m.p = self.r.port
        self.s = elf.symbols(elf_path)
        self.git = self.r.request('version').split('git=')[1].split()[0]

    def poke(self, name, v):
        self.m.value_write(self.s[name], 4, v)
        assert self.m.value_read(self.s[name], 4) == v, name

    def state(self):
        try:
            s = self.r.state('radio')
            return s['radio'], s['transmitting']
        except (RuntimeError, KeyError):
            return 'err', ''

    def receiving(self, limit=10):
        t = time.time()
        while self.state() != ('rx', '0'):
            if time.time() - t > limit:
                self.r.request('ptt off')
                raise RuntimeError('NOT BACK TO RECEIVING')
            time.sleep(0.1)

    def over(self, seconds):
        try:
            self.r.request('ptt press')
            time.sleep(seconds)
        finally:
            self.r.request('ptt release')
        self.receiving()


def main():
    if sys.argv[1:2] == ['decode']:
        for p in sys.argv[2:]:
            decode(p)
        return
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('port')
    ap.add_argument('elf')
    ap.add_argument('outdir')
    ap.add_argument('--transmit', action='store_true', required=True, help='a dummy load is on the radio')
    ap.add_argument('--mode', action='append', choices=list(MODES), help='default: all')
    ap.add_argument('--trials', type=int, default=3)
    a = ap.parse_args()
    os.makedirs(a.outdir, exist_ok=True)
    b = Bench(a.port, a.elf)
    was = b.r.state('channel')
    print('git=%s rf_chip %s; before: %s %s %s' % (b.git, b.r.state('radio')['rf_chip'], was['on_rx'], was['on_tx'],
                                                   was['on_mode']))
    b.receiving()
    try:
        for mode in a.mode or list(MODES):
            reply = b.r.request('set %s power=1 rx=%d tx=%d' % (MODES[mode], TX // 10, TX // 10)).strip()
            assert reply == 'ok', reply
            time.sleep(2)
            ch = b.r.state('channel')
            assert ch['on_tx'] == str(TX // 10) and 'power=1 ' in ch['use'] + ' ', ch
            for v in ('dmr_soft_tx_low_power', 'nxdn_tx_low_power', 'ysf_tx_low_power'):
                b.poke(v, 1)
            b.poke('dmr_soft_tx', 0 if mode == 'DMR-ENGINE' else 1)
            b.receiving()
            for t in range(a.trials):
                fd, raw = tempfile.mkstemp(suffix='.u8', dir=a.outdir)
                os.close(fd)
                p = record(raw)
                try:
                    time.sleep(1.5)
                    tries = 0
                    while True:
                        b.poke('vocoder_tx_test', 1)
                        b.over(1.5 + 0.06 * tries)
                        tries += 1
                        if mode != 'DMR':
                            break
                        # DMR in software fills its last superframe with silence: again until the release fell in its
                        # last burst, the case that leaves a voice frame behind (txm.ambe[0], dmr_soft.c)
                        left = b.m.mem_read(b.s['txm'] + 70, 9).hex().upper()
                        if left == TONE or tries == 15:
                            print('   DMR: %d transmissions until one left its voice frame (%s)' % (tries, left))
                            break
                    b.poke('vocoder_tx_test', 0)
                    time.sleep(0.5)
                    b.over(1.5)
                    time.sleep(0.5)
                finally:
                    b.poke('vocoder_tx_test', 0)
                    p.send_signal(sig.SIGINT)
                    p.wait(10)
                iq, peak = to_baseband(raw)
                os.remove(raw)
                out = os.path.join(a.outdir, '%s-%s-%d.npz' % (b.git, mode, t))
                np.savez_compressed(out, iq=iq, mode=mode, git=b.git, peak=peak)
                decode(out)
                sys.stdout.flush()
    finally:
        for v in ('vocoder_tx_test', 'dmr_soft_tx_low_power', 'nxdn_tx_low_power', 'ysf_tx_low_power'):
            b.poke(v, 0)
        b.poke('dmr_soft_tx', 1)
        b.receiving()
        mode = was['on_mode'].split()[0]
        print('VFO put back:', b.r.request('set mode=%s rx=%s tx=%s' % (mode, was['on_rx'], was['on_tx'])).strip())


if __name__ == '__main__':
    main()
