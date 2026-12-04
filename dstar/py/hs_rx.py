"""Our D-STAR receiver on frames sent by the hotspot (pistar-signal-gen with D-Star): the receiver's counters
(dstar_radio_stats) before and after; the radio not polled meanwhile. The receiver in D-STAR on the hotspot's TX.

  python dstar/py/hs_rx.py dstar_short.txt [--rx COM22] [--plays 3] [--gap 2] [--level 128]

PISTAR_HOST / PISTAR_PASS from the environment (nxdn/py/pi.py).
"""
import argparse
import os
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, '..', '..', 'tools', 'debug'))
sys.path.insert(0, os.path.join(HERE, '..', '..', 'nxdn', 'py'))
import pi  # noqa: E402
from dm32dbg import ELF, Radio, Symbols  # noqa: E402

FIELDS = ('halves missed_halves busy_us_max headers headers_bad frames syncs_missed lost ends resent calls '
          'voice_frames voice_errs pcm_drops underruns dec_us_max demod_syncs demod_lost').split()


def stats(port):
    s = Symbols(ELF)
    r = Radio(port)
    a = s.resolve('dstar_radio_stats')
    raw = r.mem_read(a, 4 * len(FIELDS))
    r.p.close()
    return {f: int.from_bytes(raw[4 * i:4 * i + 4], 'little') for i, f in enumerate(FIELDS)}


def hotspot(c, cmd):
    return pi.run(c, "echo '%s' | sudo -S %s 2>&1 | grep -v password" % (os.environ['PISTAR_PASS'], cmd))


def frame_log(port, n_before):
    """The voice frames logged since n_before (the last 64 at most), oldest first."""
    s = Symbols(ELF)
    r = Radio(port)
    n = int.from_bytes(r.mem_read(s.resolve('dstar_frame_log_n'), 4), 'little')
    base = s.resolve('dstar_frame_log')
    raw = b''
    while len(raw) < 64 * 12:
        raw += r.mem_read(base + len(raw), min(240, 64 * 12 - len(raw)))
    r.p.close()
    out = []
    for i in range(max(n_before, n - 64), n):
        out.append(raw[(i % 64) * 12:(i % 64) * 12 + 12])
    return n, out


def compare(frames, ref_path):
    """Bit errors of the frames logged against the frame file (each matched to its closest frame there)."""
    ref = [bytes.fromhex(l.split()[2]) for l in open(ref_path) if l.startswith('DSTARD')]
    errs = []
    for f in frames:
        best = min(range(len(ref)), key=lambda j: sum(bin(p ^ q).count('1') for p, q in zip(f, ref[j])))
        errs.append((best, sum(bin(p ^ q).count('1') for p, q in zip(f, ref[best]))))
    return errs


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('file')
    ap.add_argument('--rx', default='COM22')
    ap.add_argument('--plays', type=int, default=3)
    ap.add_argument('--gap', type=float, default=2.0)
    ap.add_argument('--seconds', type=float, default=3.0, help='one play')
    ap.add_argument('--level', type=int, default=128)
    ap.add_argument('--freq', type=int, default=439000000)
    ap.add_argument('--power', type=int, default=255, help="the hotspot's RF power 0 - 255")
    ap.add_argument('--ref', help='the frame file here: the last 64 frames logged compared with it')
    a = ap.parse_args()
    before = stats(a.rx)
    log_n, _ = frame_log(a.rx, 0)
    c = pi.connect()
    total = a.plays * (a.seconds + a.gap)
    # one play: no loop (the file's end, then the end pattern); more: the max time cuts the loop, the last one short
    loop = '--loop --gap %g --max %g' % (a.gap, a.plays * a.seconds - 0.3) if a.plays > 1 else '--max %g' % (a.seconds + 5)
    env = 'P25TX_ARGS=/usr/local/p25tx/files/%s --rx 434000000 --tx %d %s --level %d --power %d' % (
        a.file, a.freq, loop, a.level, a.power)
    hotspot(c, "sh -c 'mkdir -p /run/p25tx && echo \"%s\" > /run/p25tx/env && systemctl start p25tx'" % env)
    time.sleep(total + 3)
    hotspot(c, '/usr/local/p25tx/p25tx-ctl stop')
    after = stats(a.rx)
    print(pi.run(c, 'journalctl -u p25tx -n 30 --no-pager -o cat | grep -E "play|NAK|overflow|TX"'))
    for f in FIELDS:
        d = after[f] - before[f]
        if f in ('busy_us_max', 'dec_us_max'):
            print('%-14s %d' % (f, after[f]))
        elif d:
            print('%-14s +%d' % (f, d))
    if a.ref:
        _, frames = frame_log(a.rx, log_n)
        errs = compare(frames, a.ref)
        print('last %d frames logged: sent frames %d - %d, bit errors %d %s' % (
            len(errs), errs[0][0] if errs else -1, errs[-1][0] if errs else -1, sum(e for _, e in errs),
            [e for e in errs if e[1]][:12]))


if __name__ == '__main__':
    main()
