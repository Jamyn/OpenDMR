"""Weak signal sweep: for each hotspot power, the level our receiver sees (a short play, its dBm read a few times a
second: the 80th percentile), then a measured play (the receiver not polled): frames received of those sent, the
Golay corrections per bit (C0 + C1: 47 bits a frame, a BER estimate) and the last 64 frames against the file.

  python dstar/py/weak.py --powers 255 64 16 4 1 0 [--rx COM22] [--file dstar_15s.txt] [--seconds 15]

PISTAR_HOST / PISTAR_PASS from the environment.
"""
import argparse
import os
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(HERE, '..', '..', 'tools', 'debug'))
import hs_rx  # noqa: E402
import pi  # noqa: E402
from radio import Radio as UiRadio  # noqa: E402


def start(c, f, power, seconds):
    env = 'P25TX_ARGS=/usr/local/p25tx/files/%s --rx 434000000 --tx 439000000 --max %g --power %d' % (
        f, seconds + 5, power)
    hs_rx.hotspot(c, "sh -c 'mkdir -p /run/p25tx && echo \"%s\" > /run/p25tx/env && systemctl start p25tx'" % env)


def wait_done(c, limit):
    end = time.time() + limit
    while time.time() < end and pi.run(c, 'systemctl is-active p25tx').strip() == 'active':
        time.sleep(1)
    hs_rx.hotspot(c, '/usr/local/p25tx/p25tx-ctl stop')


def level(c, port, power):
    start(c, 'dstar_short.txt', power, 3)
    ui = UiRadio(port)
    vals = []
    end = time.time() + 14
    while time.time() < end and pi.run(c, 'systemctl is-active p25tx').strip() == 'active':
        st = ui.state()
        if st.get('transmitting') == '0':
            vals.append(int(st.get('dbm', '-200')))
        time.sleep(0.25)
    ui.close()
    wait_done(c, 5)
    vals.sort()
    return vals[int(0.8 * (len(vals) - 1))] if vals else None


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--powers', type=int, nargs='+', required=True)
    ap.add_argument('--rx', default='COM22')
    ap.add_argument('--file', default='dstar_15s.txt')
    ap.add_argument('--seconds', type=float, default=15)
    a = ap.parse_args()
    ref = os.path.join(HERE, '..', 'data', a.file)
    sent = sum(1 for l in open(ref) if l.startswith('DSTARD'))
    c = pi.connect()
    print('power  dBm   calls ends  played/sent  golay/bit  last64 errors/bits')
    for p in a.powers:
        dbm = level(c, a.rx, p)
        before = hs_rx.stats(a.rx)
        log_n, _ = hs_rx.frame_log(a.rx, 0)
        start(c, a.file, p, a.seconds)
        time.sleep(a.seconds + 6)
        wait_done(c, 20)
        after = hs_rx.stats(a.rx)
        _, frames = hs_rx.frame_log(a.rx, log_n)
        errs = hs_rx.compare(frames, ref) if frames else []
        d = {k: after[k] - before[k] for k in after}
        played = d['voice_frames']
        print('%5d %5s %5d %5d  %5d/%-5d  %9.4f  %d/%d' % (
            p, dbm, d['calls'], d['ends'], played, sent,
            d['voice_errs'] / (48.0 * played) if played else float('nan'),
            sum(e for _, e in errs), 96 * len(errs)), flush=True)


if __name__ == '__main__':
    main()
