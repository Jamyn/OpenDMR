"""Analysis of a D-Star discriminator recording (the radio's 8 kHz .raw, int16): the eye (--plot), the header and
the frames. Not the firmware's method: that is gmsk8k.py (= src/services/dstar_demod.c, bit for bit).

8 kHz -> 48 kHz (10 samples a bit), low pass, anchored on the first data sync (correlation: timing, polarity), then
one decision a bit at that phase; re-centred on each data sync. --ref compares the frames with a frame file.

  python dstar/py/demod.py dstar/data/cap/hs1.raw [--ref dstar/data/dstar_short.txt] [--plot out.png]
"""
import argparse
import os
import sys

import numpy as np
from scipy import signal

sys.path.insert(0, os.path.dirname(__file__))
import dstar  # noqa: E402

FS_IN, UP = 8000, 6
FS = FS_IN * UP
SPB = FS // 4800  # samples a bit: 10


def load(path):
    x = np.fromfile(path, dtype="<i2").astype(float)
    y = signal.resample_poly(x, UP, 1)
    lp = signal.firwin(101, 3000, fs=FS)
    return signal.filtfilt(lp, 1, y)


def nrz_wave(bits):
    """The ideal received shape of bits (+1/-1 a bit, smoothed like GMSK BT 0.5)."""
    w = np.repeat(np.array(bits) * 2.0 - 1.0, SPB)
    t = np.arange(-2 * SPB, 2 * SPB + 1) / SPB
    bt = 0.5
    g = np.exp(-2 * (np.pi * bt * t) ** 2 / np.log(2))
    return np.convolve(w, g / g.sum(), mode="same")


def find_sync(y, bits):
    """(start sample of bits[0], polarity, correlation) of the best match of the pattern."""
    ref = nrz_wave(bits)
    ref -= ref.mean()
    c = np.correlate(y - np.convolve(y, np.ones(len(ref)) / len(ref), mode="same"), ref, mode="valid")
    k = int(np.argmax(np.abs(c)))
    return k, (1 if c[k] > 0 else -1), c[k] / (np.linalg.norm(ref) ** 2)


def slice_bits(y, start, n, pol, dc):
    """n decisions from start (sample of the first bit's beginning), at each bit's centre."""
    idx = start + SPB // 2 + SPB * np.arange(n)
    idx = idx[idx < len(y)]
    return [int(v) for v in ((y[idx] - dc) * pol > 0)], idx


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("raw")
    ap.add_argument("--ref")
    ap.add_argument("--plot")
    a = ap.parse_args()
    y = load(a.raw)
    print("%s: %.2f s, rms %.0f" % (a.raw, len(y) / FS, np.sqrt(np.mean(y ** 2))))

    # The 1010 bit sync matches itself shifted by 2 bits: anchor on the first data sync (24 bits, every 21 frames)
    # instead; frame 0 starts 72 bits before it, the header 660 bits before that
    dc = y.mean()
    ref_w = nrz_wave(dstar.DATA_SYNC)
    ref_w -= ref_w.mean()
    c = np.correlate(y - dc, ref_w, mode="valid") / np.dot(ref_w, ref_w)
    pol = 1 if c.max() > -c.min() else -1
    c *= pol
    k = int(np.argmax(c > 0.8 * c.max()))
    k += int(np.argmax(c[k:k + SPB]))
    print("first data sync at %.1f ms, polarity %+d, gain %.0f, dc %.0f" % (k / FS * 1000, pol, c[k], dc))
    pos = k - 72 * SPB  # a voice frame with the sync in its slow data
    hpos = pos - dstar.HEADER_CODED * SPB
    if hpos >= 15 * SPB:
        fs, _ = slice_bits(y, hpos - 15 * SPB, 15, pol, dc)
        hb, _ = slice_bits(y, hpos, dstar.HEADER_CODED, pol, dc)
        h, errs, ok = dstar.header_decode(hb)
        print("frame sync %s; header: %d bit errors corrected, P_FCS %s, %s" % (
            "ok" if fs == dstar.FRAME_SYNC else "".join(map(str, fs)), errs, "ok" if ok else "BAD",
            dstar.header_fields(h)))

    ref = []
    if a.ref:
        ref = [bytes.fromhex(l.split()[2]) for l in open(a.ref) if l.startswith("DSTARD")]
        # the recording may start anywhere: the reference frame closest to the first frame received
        fb, _ = slice_bits(y, pos, 72, pol, dc)
        first = dstar.bits_to_bytes(fb)
        off = min(range(len(ref)), key=lambda i: sum(bin(x ^ z).count("1") for x, z in zip(first, ref[i])))
        print("first frame received = frame %d of the reference" % off)
        ref = ref[off:]
    n = 0
    total_err = 0
    while pos + dstar.FRAME_BITS * SPB < len(y):
        # every frame: the timing re-found within +-3 samples on the frame's own bits is not possible without
        # knowing them; on sync frames (slow data = DATA_SYNC) re-centre on the sync pattern instead
        fb, _ = slice_bits(y, pos, dstar.FRAME_BITS, pol, dc)
        if n % 21 == 0 and n:
            seg = y[pos + 72 * SPB - 3 * SPB:pos + 96 * SPB + 3 * SPB]
            kk, _, _ = find_sync(seg, dstar.DATA_SYNC)
            shift = kk - 3 * SPB
            if abs(shift) <= 3 * SPB // 2:
                pos += shift
                fb, _ = slice_bits(y, pos, dstar.FRAME_BITS, pol, dc)
        if fb[:48] == dstar.END_PATTERN[:48] or fb[:32] == [1, 0] * 16:
            print("end of transmission at frame %d" % n)
            break
        ambe = dstar.bits_to_bytes(fb[:72])
        slow = dstar.bits_to_bytes(fb[72:])
        line = "%3d %s %s" % (n, ambe.hex(), slow.hex())
        if n < len(ref):
            e = sum(bin(x ^ z).count("1") for x, z in zip(ambe + slow, ref[n]))
            total_err += e
            line += "  errors %d" % e
        if n < 6 or n % 21 == 0:
            print(line)
        n += 1
        pos += dstar.FRAME_BITS * SPB
    if ref:
        print("%d frames, %d bit errors against the reference (%.2f %%)" % (n, total_err, 100.0 * total_err / max(1, n * 96)))
    if a.plot:
        import matplotlib
        matplotlib.use("Agg")
        import matplotlib.pyplot as plt
        fig, ax = plt.subplots(2, 1, figsize=(12, 6))
        ax[0].plot(np.arange(len(y)) / FS * 1000, y, lw=0.5)
        ax[0].axvline(k / FS * 1000, color="r")
        seg = (y[k:k + 2000 * SPB] - dc) * pol
        for i in range(0, len(seg) - 2 * SPB, 2 * SPB):
            ax[1].plot(seg[i:i + 2 * SPB], color="b", alpha=0.05)
        ax[1].set_title("eye (2 bits)")
        fig.savefig(a.plot, dpi=90)


if __name__ == "__main__":
    main()
