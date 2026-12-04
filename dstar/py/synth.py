"""A D-Star transmission as our receiver's discriminator would give it (8 kHz int16 .raw), from a frame file:
noise, the bit sync, (the frame sync and the coded header if the file has one), the voice frames, the end pattern,
noise. GMSK: NRZ through a Gaussian filter (BT 0.5); --snr adds white noise.

  python dstar/py/synth.py dstar/data/dstar_late_rs.txt out.raw [--snr 20] [--level 3000] [--pad 0.5]
"""
import argparse
import os
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(__file__))
import dstar  # noqa: E402

FS = 48000  # 10 samples a bit, then down to 8 kHz


def gmsk(bits, level):
    sps = FS // 4800
    x = np.repeat(np.array(bits, dtype=float) * 2 - 1, sps)
    t = np.arange(-2 * sps, 2 * sps + 1) / sps
    g = np.exp(-2 * (np.pi * 0.5 * t) ** 2 / np.log(2))
    return np.convolve(x, g / g.sum(), mode="same") * level


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("frames")
    ap.add_argument("out")
    ap.add_argument("--snr", type=float, default=30.0, help="dB, signal power to noise power at 8 kHz")
    ap.add_argument("--level", type=float, default=3000.0)
    ap.add_argument("--pad", type=float, default=0.5, help="seconds of noise before and after")
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--bits", action="store_true", help="the input is the bits as sent, one a line (dstar_test tx)")
    a = ap.parse_args()
    if a.bits:
        bits = [int(l) for l in open(a.frames) if l.strip()]
    else:
        lines = [l.split() for l in open(a.frames) if l.strip()]
        bits = [1, 0] * 32
        for kind, _, hexdata in lines:
            data = bytes.fromhex(hexdata)
            if kind == "DSTARH":
                bits += dstar.FRAME_SYNC + dstar.header_encode(data)
            else:
                bits += dstar.bytes_to_bits(data)
        bits += dstar.END_PATTERN
    sig = gmsk(bits, a.level)[::FS // 8000]
    rng = np.random.default_rng(a.seed)
    pad = np.zeros(int(a.pad * 8000))
    x = np.concatenate([pad, sig, pad])
    noise = rng.normal(0, a.level / (10 ** (a.snr / 20)), len(x))
    noise[:len(pad)] *= 3  # no carrier: the discriminator's noise is louder
    noise[-len(pad):] *= 3
    np.clip(x + noise, -32768, 32767).astype("<i2").tofile(a.out)
    print("%s: %d bits, %.2f s" % (a.out, len(bits), len(x) / 8000))


if __name__ == "__main__":
    main()
