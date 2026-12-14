#!/usr/bin/env python3
"""PTT lock: DTMF from the number entry still transmits.

    python3 repro_c26_ptt_lock_dtmf.py PORT [MHZ]

TRANSMITS: short DTMF bursts (the digits 1 2 3, about a second each time) on MHZ (default 446.000; pick a free simplex
frequency in your band plan), FM, power 1: once with the PTT locked on develop, once unlocked on both builds.
Use a dummy load.

Run from the root of an OpenDMR checkout. Any build with the cable command line (v0.12.1, develop, the branch); no ELF.
No hands, no second radio. The radio's own `transmitting` state is read every 50 ms.

Steps: the VFO or channel shown set to FM MHZ, power 1 (in RAM, set back at the end). The PTT locked (main menu, #;
the lock is in RAM only). The PTT on the home screen (the control: refused on every build). # (the DTMF entry),
1 2 3, the left key (send). Unlocked (main menu, # again), the same DTMF (the control: sent on every build).
"""
import sys
import time

sys.path.insert(0, 'tools/debug')
from radio import Radio  # noqa: E402


def main():
    if len(sys.argv) not in (2, 3):
        raise SystemExit(__doc__)
    r = Radio(sys.argv[1])
    freq = int(round(float(sys.argv[2] if len(sys.argv) == 3 else '446.000') * 100000))

    def watch(seconds):
        """transmitting seen within seconds; the screens shown"""
        tx, screens, end = False, [], time.time() + seconds
        while time.time() < end:
            tx = tx or r.state('radio').get('transmitting') == '1'
            s = r.state('ui').get('screen')
            if s not in screens:
                screens.append(s)
            time.sleep(0.05)
        return tx, screens

    def lock_toggle():
        r.home()
        r.key('green', long=True)  # the main menu
        time.sleep(0.6)
        r.key('hash')  # the PTT lock on / off, back home with the notice
        time.sleep(2.2)  # the notice takes the next key

    def dtmf():
        r.home()
        r.key('hash')
        time.sleep(0.6)
        screen = r.state('ui').get('screen')
        if screen != 'number_entry':
            raise RuntimeError('# opened %s, not the DTMF entry' % screen)
        r.keys('1', '2', '3')
        r.key('green', settle=0)  # send

    r.home()
    ch = r.state('channel')
    use = dict(w.split('=', 1) for w in ch.get('use', '').split() if '=' in w)
    saved = dict(rx=ch['rx'], tx=ch['tx'], mode=use['mode'], power=use['power'])
    r.command('set mode=FM rx=%d tx=%d power=1' % (freq, freq))
    time.sleep(1)
    toggles = 0  # an odd number at the end: toggled once more, so the lock is as it was
    try:
        lock_toggle()
        toggles += 1
        r.ptt(True)
        tx, _ = watch(1.5)
        r.ptt(False)
        time.sleep(0.5)
        if tx:  # the lock was on before: this toggle unlocked it
            raise SystemExit('the PTT transmitted after locking: it was locked before the script (locked again '
                             'at the end). Unlock it (main menu, #) and run again')
        print('Locked: PTT on the home screen      not transmitted  ok (control, same on all builds)')
        time.sleep(1.7)
        dtmf()
        tx, screens = watch(2.5)
        print('Locked: DTMF 123 from the entry     %-15s  %s  (screens %s)'
              % ('transmitted' if tx else 'not transmitted', 'as on develop (bug)' if tx else 'fixed',
                 ','.join(screens)))
        time.sleep(2.2)
        lock_toggle()
        toggles += 1
        dtmf()
        tx, _ = watch(3.0)
        print('Unlocked: DTMF 123 from the entry   %-15s  %s'
              % ('transmitted' if tx else 'not transmitted',
                 'ok (control, same on all builds)' if tx else 'unexpected (the unlocked DTMF should go out)'))
    finally:
        time.sleep(1)
        r.home()
        if toggles % 2:
            lock_toggle()
        r.set(**saved)
        print('put back: the PTT lock as it was, %s; transmitting=%s'
              % (' '.join('%s=%s' % kv for kv in saved.items()), r.state('radio').get('transmitting')))


if __name__ == '__main__':
    main()
