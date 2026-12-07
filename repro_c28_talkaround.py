#!/usr/bin/env python3
"""Talkaround stays on for every channel after it is turned on for one.

    python3 repro_c28_talkaround.py PORT

Run from the root of an OpenDMR checkout. Any build with the cable command line (v0.12.1, develop, the branch); no ELF.
No transmission (the transmit frequency is read from `state channel` `on_tx`), no second radio.

Set up by hand first: the home screen in channel mode (the script never sends the right key on the home screen), on a
repeater channel A (stored tx different from rx) whose next channel in the zone, B (the knob one step clockwise), is a
repeater channel too. Talkaround off.

Steps: quick menu, Talkaround On, OK (on A); the knob to B; B's quick menu read (Talkaround row) and left; the knob
back to A. At the end talkaround is off again (quick menu) if it is still on, and A is shown.
"""
import sys

sys.path.insert(0, 'tools/debug')
from radio import Radio  # noqa: E402


def main():
    if len(sys.argv) != 2:
        raise SystemExit(__doc__)
    r = Radio(sys.argv[1])

    def channel():
        s = r.state('channel')
        return s.get('channel'), s.get('rx'), s.get('tx'), s.get('on_tx')

    def talkaround(on=None):
        """The quick menu's Talkaround row read, and set (OK) if on is given; back home"""
        value = r.quick_menu('Talkaround').get('value')
        if on is not None and value != on:
            r.key('right')
            value = r.state('ui').get('value')
            r.key('green', settle=0.5)  # OK
        else:
            r.home()
        r.home()
        return value

    ui = r.state('ui')
    if ui.get('home') != 'channel' or ui.get('screen') != 'channel':
        raise SystemExit('the home screen must be in channel mode and shown (screen=%s home=%s): switch it by hand'
                         % (ui.get('screen'), ui.get('home')))
    a = channel()
    r.knob(1, settle=0.5)
    b = channel()
    r.knob(-1, settle=0.5)
    if channel()[0] != a[0] or b[0] == a[0] or a[1] == a[2] or b[1] == b[2]:
        raise SystemExit('need two repeater channels (tx != rx) next to each other, starting on the first: here '
                         'channel %s rx=%s tx=%s, next %s rx=%s tx=%s' % (a[0], a[1], a[2], b[0], b[1], b[2]))
    if a[3] != a[2]:
        raise SystemExit('talkaround is already on (channel %s transmits on %s, not its tx %s): turn it off first'
                         % (a[0], a[3], a[2]))
    print('A = channel %s (rx %s, tx %s), B = channel %s (rx %s, tx %s)' % (a[0], a[1], a[2], b[0], b[1], b[2]))
    try:
        talkaround('On')
        on_a = channel()[3]
        print('Talkaround On on A: A transmits on %s  %s' % (
            on_a, 'ok (its rx, same on all builds)' if on_a == a[1] else 'unexpected (talkaround not on?)'))
        r.knob(1, settle=0.5)
        on_b = channel()[3]
        print('The knob to B: B transmits on %s  %s' % (
            on_b, {b[2]: 'fixed (its tx)', b[1]: 'as on develop (bug: its rx, talkaround still on)'}.get(
                on_b, 'unexpected')))
        row = talkaround()
        print("B's quick menu: Talkaround %s  %s" % (row, {'Off': 'fixed', 'On': 'as on develop (bug)'}.get(
            row, 'unexpected')))
        r.knob(-1, settle=0.5)
        on_a = channel()[3]
        print('The knob back to A: A transmits on %s  %s' % (
            on_a, {a[2]: 'fixed (its tx: talkaround stays off)', a[1]: 'as on develop (bug: its rx)'}.get(
                on_a, 'unexpected')))
    finally:
        r.home()
        for _ in range(60):
            if channel()[0] == a[0]:
                break
            r.knob(-1, settle=0.3)
        if channel()[3] != a[2]:
            talkaround('Off')
        r.knob(1, settle=0.5)
        on_b = channel()[3]
        r.knob(-1, settle=0.5)
        now = channel()
        good = now[0] == a[0] and now[3] == a[2] and on_b == b[2]
        print('put back: channel %s, talkaround off (A on %s, B on %s)%s'
              % (now[0], now[3], on_b, '' if good else '  CHECK'))


if __name__ == '__main__':
    main()
