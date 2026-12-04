"""Radio to radio: one radio holds the PTT for some seconds (50 mW), the other's receiver counters before and after
(not polled meanwhile), the sender's transmit counters. Both radios on the same D-STAR simplex VFO (dstar/py/rig: see
ysf/py/rig.py with the mode 'D-STAR'), off the hotspot's frequencies (433.5).

  python dstar/py/tx_check.py --tx COM23 --rx COM22 [--seconds 5] [--full-power]
"""
import argparse
import os
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(HERE, '..', '..', 'tools', 'debug'))
import hs_rx  # noqa: E402
from dm32dbg import ELF, Radio, Symbols  # noqa: E402
from radio import Radio as UiRadio  # noqa: E402


def tx_stats(port):
    s = Symbols(ELF)
    r = Radio(port)
    raw = r.mem_read(s.resolve('dstar_tx_stats'), 16)
    r.p.close()
    return [int.from_bytes(raw[4 * i:4 * i + 4], 'little') for i in range(4)]


def set_low_power(port, on):
    s = Symbols(ELF)
    r = Radio(port)
    r.value_write(s.resolve('dstar_tx_low_power'), 4, 1 if on else 0)
    r.p.close()


def set_route(port, your, rpt1, rpt2, my2=''):
    """dstar_tx_route (dstar_radio.h): your[9], rpt1[9], rpt2[9], my2[5], in RAM (until a restart)"""
    s = Symbols(ELF)
    r = Radio(port)
    f = lambda t, n: t.encode('ascii')[:n - 1].ljust(n, b'\0')
    r.mem_write_bytes(s.resolve('dstar_tx_route'), f(your, 9) + f(rpt1, 9) + f(rpt2, 9) + f(my2, 5))
    r.p.close()


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--tx', default='COM23')
    ap.add_argument('--rx', default='COM22', help="the receiving radio ('none': the hotspot receives)")
    ap.add_argument('--seconds', type=float, default=5)
    ap.add_argument('--full-power', action='store_true')
    ap.add_argument('--route', nargs=3, metavar=('YOUR', 'RPT1', 'RPT2'),
                    help='e.g. CQCQCQ "VA3BPF B" "VA3BPF G" for the hotspot')
    a = ap.parse_args()
    set_low_power(a.tx, not a.full_power)
    if a.route:
        set_route(a.tx, *a.route)
    if a.rx == 'none':
        ui = UiRadio(a.tx)
        ui.ptt(True)
        time.sleep(a.seconds)
        ui.ptt(False)
        ui.close()
        time.sleep(1.5)
        print('sender %s: %d voice frames sent, encoding at most %.1f ms, %d FIFO underruns' % (
            (a.tx,) + tuple(tx_stats(a.tx)[1:2]) + (tx_stats(a.tx)[2] / 1000.0, tx_stats(a.tx)[3])))
        return
    before = hs_rx.stats(a.rx)
    ui = UiRadio(a.tx)
    ui.ptt(True)
    time.sleep(a.seconds)
    ui.ptt(False)
    ui.close()
    time.sleep(1.5)
    after = hs_rx.stats(a.rx)
    calls, frames, enc_us, underruns = tx_stats(a.tx)
    print('sender %s: %d voice frames sent, encoding at most %.1f ms, %d FIFO underruns' % (
        a.tx, frames, enc_us / 1000.0, underruns))
    d = {k: after[k] - before[k] for k in after}
    played = d['voice_frames']
    print('receiver %s: headers +%d (bad %d), calls +%d, ends +%d, frames +%d, played %d, syncs missed %d, '
          'Golay corrections %d (%.3f %% of the 48 protected bits)' % (
              a.rx, d['headers'], d['headers_bad'], d['calls'], d['ends'], d['frames'], played, d['syncs_missed'],
              d['voice_errs'], 100.0 * d['voice_errs'] / (48 * played) if played else 0))


if __name__ == '__main__':
    main()
