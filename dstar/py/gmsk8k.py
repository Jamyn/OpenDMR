"""The firmware's D-Star demodulator, modelled: 8 kHz discriminator samples -> bits (dstar_demod.c does the same).

- x3 interpolation (polyphase low pass, 3 x 8 taps): 24 kHz, 5 samples a bit.
- The DC: a slow running mean of the input.
- Hunting: 5 bit registers, one per phase (sample n's sign goes into register n % 5); a sync (the frame sync after
  the bit sync, or the data sync) within MAX_ERR bits on some phase: of the phases matching, the middle one.
- Locked: a bit every 5 samples at that phase; each later sync seen within +-1 phase of it moves the phase there.
- Lost: no data sync for LOST_SYNCS superframes (or the end pattern, the receiver's business).

  python dstar/py/gmsk8k.py dstar/data/cap/hs2.raw [--ref dstar/data/dstar_short.txt]
"""
import argparse
import os
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(__file__))
import dstar  # noqa: E402

TAPS = 24
MAX_ERR = 2
LOST_SYNCS = 3

# the patterns as 24-bit words, the newest bit lowest
def word(bits):
    w = 0
    for b in bits:
        w = (w << 1) | b
    return w


FRAME_SYNC_W = word(([1, 0] * 8 + dstar.FRAME_SYNC)[-24:])  # the bit sync's last 9 bits + the frame sync
DATA_SYNC_W = word(dstar.DATA_SYNC)
MASK = (1 << 24) - 1


def interp_filter():
    """x3 interpolation low pass (cut-off 3.4 kHz at 24 kHz), as Q15 integers, 3 phases x 8 taps."""
    n = np.arange(TAPS) - (TAPS - 1) / 2
    h = np.sinc(2 * 3400 / 24000 * n) * np.hamming(TAPS)
    h = h / h.sum() * 3
    return np.round(h * 32768).astype(int)


H = interp_filter()


def upsample(x):
    """8 kHz int16 -> 24 kHz, integers as the C: y[3n + k] = (sum_j H[k + 3j] x[n - j]) >> 15."""
    z = np.zeros(len(x) * 3, dtype=np.int64)
    z[::3] = np.asarray(x, dtype=np.int64)
    return [int(v) >> 15 for v in np.convolve(z, H.astype(np.int64))[:len(z)]]


def popcount(v):
    return bin(v).count("1")


class Demod:
    """Sample n's bit goes into register n % 5. A sync seen first at sample n0 is judged at n0 + 5: of the samples
    n0 .. n0 + 4, the run matching from n0; its middle m is the sync's last bit's centre. Hunting: the 24 sync bits
    out (register m % 5), then a bit at m + 5, m + 10, ...; locked: the next decision moved to m + 5 (the decision for
    the sync's last bit already made within 2 samples of m, or made now from the register)."""

    def __init__(self):
        self.reg = [0] * 5
        self.locked = False
        self.next = 0           # locked: the sample of the next decision
        self.last = -100        # the last decision's sample
        self.dc = 0
        self.n = 0
        self.bits = []          # (bit, sample index)
        self.events = []        # (sample, kind, centre offset)
        self.since_sync = 0
        self.run_n0 = None      # a sync being judged: its first sample, kind, matches (bit i: sample n0 + i)
        self.run_kind = None
        self.run_mask = 0

    def match(self, r):
        if popcount(r ^ DATA_SYNC_W) <= MAX_ERR:
            return "data"
        if popcount(r ^ FRAME_SYNC_W) <= MAX_ERR:
            return "frame"
        return None

    def run(self, y):
        for v in y:
            self.dc += v - (self.dc >> 11)  # the mean, Q11 (2048 samples: 85 ms)
            b = 1 if (v << 11) > self.dc else 0
            n = self.n
            p = n % 5
            self.reg[p] = ((self.reg[p] << 1) | b) & MASK
            kind = self.match(self.reg[p])
            if self.run_n0 is None:
                if kind:
                    self.run_n0, self.run_kind, self.run_mask = n, kind, 1
            elif n - self.run_n0 < 5:
                if kind == self.run_kind:
                    self.run_mask |= 1 << (n - self.run_n0)
            if self.locked and n == self.next:
                self.bits.append((b, n))
                self.last = n
                self.next = n + 5
                self.since_sync += 1
                if self.since_sync > LOST_SYNCS * 21 * 96 + 96:
                    self.locked = False
                    self.events.append((n, "lost", 0))
            if self.run_n0 is not None and n - self.run_n0 == 4:
                self.judge()
            self.n += 1

    def judge(self):
        k = 0
        while self.run_mask >> k & 1:
            k += 1
        m = self.run_n0 + (k - 1) // 2
        r = self.reg[m % 5]  # its newest bit is sample m's (m within the last 5 samples)
        if not self.locked:
            for i in range(23, -1, -1):
                self.bits.append(((r >> i) & 1, m - 5 * i))
            self.locked = True
            self.events.append((m, self.run_kind + "*", k))
        else:
            if abs(self.last - m) > 2:  # the sync's last bit not decided yet (or far off): decided now
                if abs(self.next - m) > 2:
                    self.run_n0 = None
                    return  # not where our bits are: ignored
                self.bits.append((r & 1, m))
                self.since_sync += 1
            self.events.append((m, self.run_kind, k))
        self.last = m
        self.next = m + 5
        self.since_sync = 0
        self.run_n0 = None


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("raw")
    ap.add_argument("--ref")
    a = ap.parse_args()
    x = np.fromfile(a.raw, dtype="<i2").astype(float)
    d = Demod()
    d.run(upsample(x))
    for e in d.events[:10]:
        print("%.1f ms %s phase %d" % (e[0] / 24, e[1], e[2]))
    bits = [b for b, _ in d.bits]
    # frames: find the frame sync and data syncs in the bit stream, as the receiver will
    s = "".join(map(str, bits))
    fs = "".join(map(str, ([1, 0] * 8 + dstar.FRAME_SYNC)[-24:]))
    k = s.find(fs)
    if k >= 0:
        hb = bits[k + 24:k + 24 + 660]
        if len(hb) == 660:
            h, errs, ok = dstar.header_decode(hb)
            print("header: %d errors, P_FCS %s, %s" % (errs, ok, dstar.header_fields(h)))
        start = k + 24 + 660
    else:
        ds = "".join(map(str, dstar.DATA_SYNC))
        start = s.find(ds) + 24  # the frame after the sync's
        print("no header; first data sync at bit %d" % (start + 72))
    frames = [bits[i:i + 96] for i in range(start, len(bits) - 95, 96)]
    if a.ref:
        ref = [bytes.fromhex(l.split()[2]) for l in open(a.ref) if l.startswith("DSTARD")]
        first = dstar.bits_to_bytes(frames[0])
        off = min(range(len(ref)), key=lambda i: sum(bin(p ^ q).count("1") for p, q in zip(first, ref[i])))
        errs = 0
        n = 0
        for i, f in enumerate(frames):
            if off + i >= len(ref) or f[:32] == [1, 0] * 16:
                break
            errs += sum(bin(p ^ q).count("1") for p, q in zip(dstar.bits_to_bytes(f), ref[off + i]))
            n += 1
        print("frames %d (from %d), bit errors %d (%.3f %%)" % (n, off, errs, 100.0 * errs / max(1, 96 * n)))


if __name__ == "__main__":
    main()
