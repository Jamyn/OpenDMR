"""The receiver's symbol errors on a recording, against what was sent as far as it is known: the SACCH and FACCH1s
whose CRC holds, encoded again (l2.py), compared symbol by symbol with the receiver's soft symbols before decoding.
The symbols come from the PC build of nxdn_core.c with NXDN_DEBUG (nxdn/c/test_core.c, NXDN_SYM_OUT).

  NXDN_DEBUG=1 [NXDN96=1] [NXDN_OPT=n] python nxdn/c/run.py rpt/<name>       (builds test_core with the hook)
  NXDN_SYM_OUT=x.sym [NXDN96=1] nxdn/data/radio/test_core nxdn/data/radio/rpt/<name>.raw
  python nxdn/py/sym_errors.py x.sym [...]
"""
import os
import struct
import sys

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import l2  # noqa: E402

RECORD = 182 * 2 + 4 + 4 + 20
LICH, SACCH, VCH = 8, 30, 36
LEVELS = (-3, -1, 1, 3)


def decide(v):
    """Q8 soft symbols (+3: 768) -> levels, the receiver's thresholds (0, +-512)"""
    return np.where(v >= 512, 3, np.where(v >= 0, 1, np.where(v >= -512, -1, -3)))


def records(path):
    data = open(path, 'rb').read()
    for i in range(0, len(data) - RECORD + 1, RECORD):
        r = data[i:i + RECORD]
        p = np.frombuffer(r[:364], '<i2').astype(int)
        lich, sacch_ok, sr, facch_ok = r[364], r[365], r[366], r[367]
        data18 = struct.unpack('<I', r[368:372])[0]
        facch = [r[372:382], r[382:392]]
        yield p, lich, sacch_ok, sr, facch_ok, data18, facch


def main():
    got, sent = [], []
    seen = set()
    for path in sys.argv[1:]:
        for p, lich, sacch_ok, sr, facch_ok, data18, facch in records(path):
            key = p.tobytes()
            if key in seen:   # a frame tried twice (the hunt's candidates)
                continue
            seen.add(key)
            if sacch_ok:
                bits = [(data18 >> (17 - i)) & 1 for i in range(18)]
                got.append(p[LICH:LICH + SACCH])
                sent.append(np.array(l2.sacch_encode(sr, bits)))
            for h in range(2):
                if facch_ok & (1 << h):
                    start = LICH + SACCH + h * 2 * VCH
                    got.append(p[start:start + 2 * VCH])
                    sent.append(np.array(l2.facch1_encode(facch[h])))
    if not got:
        print('no SACCH or FACCH1 with a good CRC')
        return
    g = np.concatenate(got)
    s = np.concatenate(sent)
    d = decide(g)
    wrong = d != s
    print('%d symbols known: %d wrong (%.2f %%): sign %d, magnitude %d' % (
        len(s), wrong.sum(), 100 * wrong.mean(), (np.sign(d) != np.sign(s)).sum(),
        ((np.sign(d) == np.sign(s)) & wrong).sum()))
    print('sent  -> taken as  -3    -1    +1    +3     mean    std  (Q8: +3 is 768)')
    for lv in LEVELS:
        m = s == lv
        row = [np.sum(d[m] == x) for x in LEVELS]
        print('  %+d     %5d %5d %5d %5d   %+6.0f %6.0f' % ((lv,) + tuple(row) + (g[m].mean(), g[m].std())))


if __name__ == '__main__':
    main()
