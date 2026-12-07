#!/usr/bin/env python3
"""C-10: GPIO port B (PA selects, LNA supplies, LEDs) switches the same way before and after the fix.

The bug itself (a pin write undone by an interrupt landing between its load and its store) is a few-instruction race
that can't be triggered on demand: the PC test reproduces it (tests/firmware/test_gpio.py on the branch). On the radio
this script checks the fix changes nothing visible: the UHF PA select and LNA supply switch as before.

Run from the root of an OpenDMR checkout, the radio on its home screen, cable at 115200. No ELF needed (port B's data
register is at the fixed address 0x14100000). Works on v0.12.1, develop and the branch.
    python3 repro_c10_gpio_pa.py COM22                 receive only: nothing transmitted, nothing changed
    python3 repro_c10_gpio_pa.py COM22 --tx            FM keyed over the cable for 1 s (TRANSMITS)
    python3 repro_c10_gpio_pa.py COM22 --hand 40       DMR: you key it by hand with the PTT (TRANSMITS)

--tx and --hand TRANSMIT at the lowest power (power=1, 50 mW) on --freq (default 438.00000 MHz, a UHF frequency: the
bits checked are the UHF PA's): use a dummy load. They set the VFO or channel shown to FM (--tx) or DMR cc=1 (--hand) on
that frequency, and set its frequency, mode and power back at the end.
--hand: the cable doesn't answer while the radio transmits DMR from the physical PTT, so the script polls port B and
reads it again after each release. Press and hold the PTT for 2-3 s, release, twice, within the given seconds.

Each check prints a verdict line; "as expected" means the same on develop and the branch.
"""
import argparse
import sys
import time

sys.path.insert(0, 'tools/debug')
import dm32dbg  # noqa: E402

PORT_B = 0x14100000
PA_UHF, PA_VHF, LNA_VHF, LNA_UHF = 1 << 3, 1 << 23, 1 << 2, 1 << 4  # pins 0x23, 0x37, 0x22, 0x24


def bits(v):
    return 'PA_UHF=%d PA_VHF=%d LNA_UHF=%d LNA_VHF=%d (0x%08x)' % (
        bool(v & PA_UHF), bool(v & PA_VHF), bool(v & LNA_UHF), bool(v & LNA_VHF), v)


def receiving_ok(v):
    return not (v & (PA_UHF | PA_VHF)) and bool(v & (LNA_UHF | LNA_VHF))


def rx_read(r):
    """Port B while receiving: with Eco Level on, the receiver is off (both LNAs off) between its on phases, so the
    reads go on for up to 3 s until one lands in an on phase"""
    end = time.time() + 3
    while True:
        v = r.value_read(PORT_B, 4)
        if receiving_ok(v) or time.time() > end:
            return v
        time.sleep(0.05)


def check(name, ok, what):
    print('%s: %s: %s' % (name, what, 'as expected (same on develop)' if ok else 'unexpected'))


def channel_snapshot(r):
    s = r.values('state channel')
    use = dict(kv.split('=', 1) for kv in s.get('use', '').split() if '=' in kv)
    words = s.get('on_mode', '').split()
    keep = {'rx': s['on_rx'], 'tx': s['on_tx'], 'mode': words[0], 'power': use.get('power', '0')}
    rest = words[1:]
    if words[0] == 'P25' and len(rest) == 2:  # "P25 NAC 293"
        keep['nac'] = rest[1]
    else:
        keep.update(kv.split('=', 1) for kv in rest if '=' in kv)
    return keep


def restore(r, keep):
    r.cli('set ' + ' '.join('%s=%s' % kv for kv in keep.items()))
    print('restored: %s' % ' '.join('%s=%s' % kv for kv in keep.items()))


def tx_cable(r, freq):
    r.cli('set mode=FM rx=%d tx=%d power=1' % (freq, freq))
    time.sleep(2)
    r.cli('ptt on')
    time.sleep(1)
    during = [r.value_read(PORT_B, 4) for _ in range(5)]
    r.cli('ptt off')
    time.sleep(1.5)
    after = rx_read(r)
    print('  FM keyed:    %s' % bits(during[0]))
    print('  FM released: %s' % bits(after))
    check('CHECK 2 FM keyed', all((d & PA_UHF) and not (d & LNA_UHF) for d in during), 'UHF PA on, LNA off')
    check('CHECK 3 FM released', receiving_ok(after), 'PA off, LNA on')


def tx_hand(r, freq, seconds):
    r.cli('set mode=DMR cc=1 rx=%d tx=%d power=1' % (freq, freq))
    time.sleep(2)
    print('  ready: %s. Key the PTT by hand now (2-3 s, twice); watching for %d s' % (bits(r.value_read(PORT_B, 4)),
                                                                                         seconds), flush=True)
    last, t0, silent, after_release = None, time.time(), False, []
    while time.time() - t0 < seconds:
        try:
            v = r.value_read(PORT_B, 4)
            tx = r.values('state radio').get('transmitting')
        except (RuntimeError, KeyError, ValueError):  # no answer, or a garbled one, while it transmits DMR
            if not silent:
                print('  %5.1f s: no cable answer (transmitting)' % (time.time() - t0), flush=True)
            silent = True
            continue
        if silent and tx == '0':
            after_release.append(v)
        silent = False
        if (v, tx) != last:
            print('  %5.1f s: %s transmitting=%s' % (time.time() - t0, bits(v), tx), flush=True)
            last = (v, tx)
    if not after_release:
        print('CHECK 4 DMR released: no keying seen (no gap in the cable answers): unexpected, try again')
    else:
        check('CHECK 4 DMR released (%d times)' % len(after_release), all(receiving_ok(v) for v in after_release),
              'PA off, LNA on after each release')


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('port')
    ap.add_argument('--tx', action='store_true', help='FM keyed over the cable (transmits)')
    ap.add_argument('--hand', type=float, metavar='SECONDS', help='DMR keyed by hand (transmits)')
    ap.add_argument('--freq', type=float, default=438.0, help='MHz, a UHF frequency (default 438.0)')
    args = ap.parse_args()
    freq = int(round(args.freq * 100000))
    r = dm32dbg.Radio(args.port)
    try:
        print('firmware: %s' % ' '.join(l for l in r.cli('version').decode().split('\n') if l))
        if r.values('state ui').get('screen') not in ('vfo', 'channel'):
            sys.exit('go to the home screen (channel or VFO) first')
        v = rx_read(r)
        print('  receive: %s' % bits(v))
        check('CHECK 1 receive', receiving_ok(v), 'PA selects off, an LNA on')
        if args.tx or args.hand:
            keep = channel_snapshot(r)
            try:
                if args.tx:
                    tx_cable(r, freq)
                if args.hand:
                    tx_hand(r, freq, args.hand)
            finally:
                r.cli('ptt off')
                time.sleep(0.5)
                restore(r, keep)
    finally:
        r.p.close()


if __name__ == '__main__':
    main()
