"""Which sent frames a recording holds, in order: the recording demodulated as the firmware does (gmsk8k.py), cut
into frames at the data syncs, each frame matched to the closest one of the frame file (bit errors after it).
Shows repeats and gaps in what was sent.

  python dstar/py/frame_map.py dstar/data/cap/x.raw dstar/data/dstar_late_rs.txt
"""
import os
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(__file__))
import dstar  # noqa: E402
import gmsk8k  # noqa: E402


def main():
    x = np.fromfile(sys.argv[1], dtype="<i2")
    ref = [bytes.fromhex(l.split()[2]) for l in open(sys.argv[2]) if l.startswith("DSTARD")]
    d = gmsk8k.Demod()
    d.run(gmsk8k.upsample(x))
    bits = [b for b, _ in d.bits]
    s = "".join(map(str, bits))
    k = s.find("".join(map(str, dstar.DATA_SYNC)))
    if k < 0:
        sys.exit("no data sync")
    start = (k + 24) % 96  # frames end at the syncs' ends
    out = []
    for i in range(start, len(bits) - 95, 96):
        f = dstar.bits_to_bytes(bits[i:i + 96])
        if bits[i:i + 32] == [1, 0] * 16:
            out.append("END")
            break
        j = min(range(len(ref)), key=lambda q: sum(bin(p ^ r).count("1") for p, r in zip(f, ref[q])))
        e = sum(bin(p ^ r).count("1") for p, r in zip(f, ref[j]))
        out.append("%d%s" % (j, "" if e == 0 else "(%d)" % e))
    print(" ".join(out))


if __name__ == "__main__":
    main()
