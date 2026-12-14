#!/usr/bin/env python3
"""A PTT release the full UI queue refuses is lost, and the radio keeps transmitting.

    python3 repro_c25_ptt_hand.py PORT src/build/opendmr.elf [MHZ]

TRANSMITS: FM carrier on MHZ (default 446.000; pick a free simplex frequency in your band plan) at power 1, from about
10 s to 25 s after you press the PTT, and on develop until you switch the radio off. Use a dummy load.
Also set the time-out timer (TOT) off or to 60 s or more, or develop's transmission ends at the TOT and looks fixed.

Run from the root of an OpenDMR checkout, the radio running the build of that ELF (develop or the branch: the script
parks the UI task through the screenshot tool's variables, so it needs that image's symbols).
Needs you at the radio: the release has to come from the physical PTT (the cable's `ptt off` doesn't go through the
code the fix changes).

What it does: the VFO or channel shown set to FM MHZ, power 1 (in RAM, set back at the end). The UI task parked in the
screenshot hold (fb_capture_strip = 0, then `redraw`; it lets go by itself after 10 s and parks again each frame).
You press the PTT, hold it about 6 s and let go: its press, long press and repeats fill the 16-slot UI queue, so the
release is refused. No cable traffic while you hold it (a busy cable reads as the PTT up). Then the hold is let go
(fb_capture_strip back) and the transmission is watched.
The cable doesn't answer while the radio transmits, so the script retries until it does. On develop it never ends:
switch the radio off with its power knob and on again when the script says so; it then puts the VFO back.
"""
import struct
import sys
import time

sys.path.insert(0, 'tools/debug')
from radio import Radio  # noqa: E402

FIXED_WITHIN_S = 40  # with the fix the cable answers again about 20-25 s after READY (two 10 s UI holds)
GIVE_UP_S = 600


def elf_symbols(path):
    """{name: (address, size)} from the ELF's symbol table; a static also as 'file.c:name'"""
    data = open(path, 'rb').read()
    if data[:4] != b'\x7fELF' or data[4] != 1 or data[5] != 1:
        raise SystemExit('%s: not a 32-bit little-endian ELF' % path)
    shoff = struct.unpack_from('<I', data, 32)[0]
    shentsize, shnum = struct.unpack_from('<HH', data, 46)
    sections = [struct.unpack_from('<10I', data, shoff + i * shentsize) for i in range(shnum)]
    table = {}
    for s in sections:
        if s[1] != 2:  # SHT_SYMTAB
            continue
        strtab = sections[s[6]]
        names = data[strtab[4]:strtab[4] + strtab[5]]
        source = ''
        for at in range(s[4], s[4] + s[5], 16):
            name_at, value, size, info, _, shndx = struct.unpack_from('<IIIBBH', data, at)
            name = names[name_at:names.index(b'\0', name_at)].decode('utf-8', 'replace')
            if (info & 15) == 4:  # STT_FILE: the statics after it are that file's
                source = name
                continue
            if not name or shndx == 0:
                continue
            if (info >> 4) == 0:
                table['%s:%s' % (source, name)] = (value, size)
                table.setdefault(name, (value, size))
            else:
                table[name] = (value, size)
    return table, data


def check_elf(r, data):
    """The ELF must be the image on the radio: another build's addresses are the wrong variables"""
    v = dict(l.split('=', 1) for l in r.request('version').splitlines() if '=' in l)
    date, _, clock = v.get('build', '').strip().rpartition(' ')
    if not date or (date.encode() + b'\0') not in data or (clock.encode() + b'\0') not in data:
        raise SystemExit('the ELF is not the build on the radio (radio: git=%s build=%s); nothing was changed'
                         % (v.get('git'), v.get('build')))
    print('radio: git=%s build=%s, the ELF matches' % (v.get('git'), v.get('build')))


def main():
    if len(sys.argv) not in (3, 4):
        raise SystemExit(__doc__)
    port, elf = sys.argv[1:3]
    freq = int(round(float(sys.argv[3] if len(sys.argv) == 4 else '446.000') * 100000))
    sym, data = elf_symbols(elf)
    r = Radio(port)
    check_elf(r, data)
    strip, held, drops = sym['fb_capture_strip'][0], sym['fb_capture_held'][0], sym['ui_post_drops'][0]
    get = lambda a: int(r.request('mem get 0x%x 4' % a).split('=')[1], 16)  # noqa: E731
    put = lambda a, v: r.request('mem set 0x%x 4 0x%x' % (a, v))  # noqa: E731

    r.home()
    ch = r.state('channel')
    use = dict(w.split('=', 1) for w in ch.get('use', '').split() if '=' in w)
    saved = dict(rx=ch['rx'], tx=ch['tx'], mode=use['mode'], power=use['power'])
    none = get(strip)  # FB_STRIPS: no strip asked for
    r.command('set mode=FM rx=%d tx=%d power=1' % (freq, freq))
    time.sleep(1)
    drops0 = get(drops)
    put(strip, 0)
    r.request('redraw')
    end = time.time() + 3
    while get(held) != 0 and time.time() < end:
        time.sleep(0.02)
    if get(held) != 0:
        put(strip, none)
        r.set(**saved)
        raise SystemExit('the UI task did not park (fb_capture_held); nothing transmitted')
    t0 = time.time()
    print('READY: press the PTT now, hold it about 6 s, then let go. The screen stays frozen; touch nothing else.',
          flush=True)
    time.sleep(9.0)  # no cable traffic while the PTT is held

    told, restarted, t_answer = False, False, None
    while time.time() < t0 + GIVE_UP_S:
        try:
            now = get(strip)  # still 0: our hold; FB_STRIPS: the radio was restarted
            if now == 0:
                put(strip, none)
            else:
                restarted = True
            t_answer = time.time() - t0
            break
        except (RuntimeError, IndexError, ValueError):
            if not told and time.time() > t0 + FIXED_WITHIN_S:
                print('No answer for %d s: the radio is still transmitting (as on develop). End it: switch the radio '
                      'off with its power knob, then on again; the script goes on once it answers.' % FIXED_WITHIN_S,
                      flush=True)
                told = True
            time.sleep(0.5)
    if t_answer is None:
        raise SystemExit('no answer from the radio for %d s: switch it off and on, and set the VFO back by hand '
                         '(was %s)' % (GIVE_UP_S, saved))
    print('the cable answered %.1f s after READY%s' % (t_answer, ' (the radio was restarted)' if restarted else ''))

    def transmitting():
        """'1' / '0', or '?' when the cable doesn't answer (it doesn't while the radio transmits)"""
        try:
            return r.state('radio').get('transmitting', '?')
        except RuntimeError:
            return '?'

    seen = []
    prev = 0
    for t in (0.5, 2.0, 5.0):
        time.sleep(t - prev)
        prev = t
        seen.append(transmitting())
    try:
        queue_full = (get(drops) > drops0) if not restarted else None
    except (RuntimeError, IndexError, ValueError):
        queue_full = None
    print('transmitting 0.5 / 2 / 5 s later: %s (?: no answer); UI queue refused posts: %s'
          % (' / '.join(seen), {True: 'yes', False: 'no', None: 'n/a'}[queue_full]))

    if restarted:
        print('PTT released: the transmission did not end; the radio had to be switched off  as on develop (bug)')
    elif seen != ['0', '0', '0']:
        print('PTT released: still transmitting after the UI ran again  as on develop (bug)')
    elif not queue_full:
        print('the UI queue never filled (PTT held too short, or not pressed?)  run again')
    elif t_answer > FIXED_WITHIN_S:
        print('PTT released: transmitted until %.0f s after READY (the TOT or a new PTT press)  as on develop (bug)'
              % t_answer)
    else:
        print('PTT released: the transmission ended by itself once the UI task ran again  fixed')

    told = False
    while transmitting() != '0':  # develop: end it before putting the VFO back
        if not told:
            print('End the transmission: switch the radio off with its power knob, then on again; waiting ...',
                  flush=True)
            told = True
        time.sleep(1.0)
    put(strip, none)
    r.home()
    r.set(**saved)
    print('put back: %s' % ' '.join('%s=%s' % kv for kv in saved.items()))


if __name__ == '__main__':
    main()
