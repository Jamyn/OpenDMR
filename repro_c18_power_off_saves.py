#!/usr/bin/env python3
"""Power off in a settings list with a change not confirmed: the two power-off saves, timed in each order.

    python3 repro_c18_power_off_saves.py PORT ELF [--rounds 3]
    python3 repro_c18_power_off_saves.py PORT --knob          (by hand: the knob off and on)

Run from the root of an OpenDMR checkout, on the channel or VFO screen. No transmission.

Default (needs ELF, src/build/opendmr.elf of the build on the radio; develop's works, the functions are the same):
at power off the input task runs settings_save_if_changed() then power_off_save_all() (develop), or the other way
round (this branch). The power off ends in the cut, so the script calls the two functions over the cable (`call`)
in each order, with Options > Sound options open and DMR mic changed one step without OK, and times each call. A
call that erases and rewrites the settings sector takes about 55 ms more than an empty call.
    settings first (develop's order): two sector writes  -> "as on develop (bug)"
    savers first (this branch's order): none             -> "fixed"
Each round leaves the list with the right key (Cancel). DMR mic ends as it was.

--knob: Options > Sound options > Timeout beep changed one step without OK; you turn the knob off and on; the
value and the settings sector are read again. The value is the old one and the sector as before, on every build
(the fix only takes the needless writes away).

The settings and VFO sectors (0x6000, 0x7000) are read first and compared at the end; any 256-byte piece that
differs is written back (`flash write`).
"""
import argparse
import os
import statistics
import struct
import sys
import time

sys.path.insert(0, os.path.join(os.getcwd(), 'tools', 'debug'))
try:
    import dm32dbg  # noqa: E402
    from radio import Radio  # noqa: E402
except ImportError:
    raise SystemExit('run this from the root of an OpenDMR checkout (it uses tools/debug/radio.py and dm32dbg.py)')

SECTORS = (0x6000, 0x7000)  # the settings (and last used channels), the VFOs: what the power-off saves write


class Elf:
    """Symbols of the firmware's ELF32 without nm"""

    def __init__(self, path):
        data = open(path, 'rb').read()
        if data[:4] != b'\x7fELF' or data[4] != 1 or data[5] != 1:
            raise SystemExit('%s: not a little-endian ELF32' % path)
        self.data = data
        shoff, = struct.unpack_from('<I', data, 0x20)
        shentsize, shnum = struct.unpack_from('<HH', data, 0x2E)
        sections = [struct.unpack_from('<10I', data, shoff + i * shentsize) for i in range(shnum)]
        self.symbols = {}
        for sh in sections:
            if sh[1] != 2:  # SHT_SYMTAB
                continue
            strings = sections[sh[6]][4]
            for at in range(sh[4], sh[4] + sh[5], 16):
                name, value, _, info, _, _ = struct.unpack_from('<IIIBBH', data, at)
                text = data[strings + name:data.index(b'\0', strings + name)].decode('ascii', 'replace')
                if info & 15 == 2 and info >> 4 != 0:  # global functions
                    self.symbols[text] = value

    def find(self, name):
        if name not in self.symbols:
            raise SystemExit('no function %s in the ELF' % name)
        return self.symbols[name]


def connect(port, elf_path=None):
    r = Radio(port)
    d = dm32dbg.Radio.__new__(dm32dbg.Radio)  # dm32dbg's memory and call commands on the same port
    d.p = r.port
    version = dict(l.split('=', 1) for l in r.request('version').splitlines() if '=' in l)
    git = version.get('git', '')
    print('radio: git %s, build %s' % (git or '?', version.get('build', '?')))
    elf = None
    if elf_path:
        elf = Elf(elf_path)
        if not git or git.encode() not in elf.data:
            raise SystemExit('the radio runs %r, not the build of %s: a call into another build hangs the radio'
                             % (git, elf_path))
    return r, d, elf


def flash_read(r, d, address, length):
    """Data flash bytes by the CPS's read ('R' 1). It opens the CPS screen, which takes the keys until the CPS's
    close ('C' 5) and 2 s after it: closed here, and waited for"""
    data = b''
    while len(data) < length:
        n = min(1024, length - len(data))
        data += d.request(b'R\x01' + struct.pack('>IH', address + len(data), n), b'R' + struct.pack('>H', n),
                          3 + n)[3:]
    r.port.reset_input_buffer()
    r.port.write(b'C\x05')
    r.port.read(1)  # '-'
    start, shown = time.time(), False
    while True:  # the screen comes (or not) a moment after the read, and goes 2 s after the close
        if r.state('ui').get('screen') == 'cps':
            shown = True
        elif shown or time.time() > start + 1.0:
            return data
        if time.time() > start + 8:
            raise RuntimeError('the CPS screen stays open')
        time.sleep(0.2)


def read_sectors(r, d):
    return {s: flash_read(r, d, s, 4096) for s in SECTORS}


def put_back(r, d, before):
    """The sectors compared with before; pieces that differ written back"""
    after = read_sectors(r, d)
    changed = []
    for s in SECTORS:
        for at in range(0, 4096, 256):
            if after[s][at:at + 256] != before[s][at:at + 256]:
                changed.append('0x%x' % (s + at))
                d.cli('flash write 0x%x %s' % (s + at, before[s][at:at + 256].hex()))
    return changed


def verdict(check, seen, result):
    print('%-40s %-42s -> %s' % (check, seen, result))


def leave_list(r):
    """A settings list left: the right key once while a list is on top (Cancel with a change), then home (held)"""
    if r.state('ui').get('screen') == 'list':
        r.key('red')
        time.sleep(0.5)
    r.home()


def open_item(r, row):
    r.main_menu('Options', 'Sound options')
    return r.row(row).get('value')


def timed_calls(r, d, elf, rounds):
    empty = lambda: d.call(elf.find('settings_valid'), [])  # a call that touches no flash: the cable's round trip

    def ms(f):
        t0 = time.perf_counter()  # time.time() ticks at 15.6 ms on Windows
        f()
        return (time.perf_counter() - t0) * 1000

    orders = (("settings first (develop's order)", ('settings_save_if_changed', 'power_off_save_all')),
              ("savers first (this branch's order)", ('power_off_save_all', 'settings_save_if_changed')))
    for label, names in orders:
        rows = []
        for _ in range(rounds):
            r.home()
            v0 = open_item(r, 'DMR mic')
            r.key('right')
            time.sleep(0.5)
            v1 = r.state('ui').get('value')
            base = statistics.median(ms(empty) for _ in range(3))
            try:
                first = ms(lambda: d.call(elf.find(names[0]), []))
                second = ms(lambda: d.call(elf.find(names[1]), []))
            finally:
                leave_list(r)
            rows.append((base, first, second))
            print('  %s: DMR mic %s -> %s (no OK); empty call %.0f ms, %s %.0f ms, %s %.0f ms'
                  % (label, v0, v1, base, names[0], first, names[1], second))
        writes = [sum((t - b) > 30 for t in (f, s)) for b, f, s in rows]
        seen = 'sector writes per power off: %s' % ' '.join(map(str, writes))
        if names[0] == 'settings_save_if_changed':
            verdict(label + ':', seen, 'as on develop (bug)' if all(w == 2 for w in writes) else 'unexpected')
        else:
            verdict(label + ':', seen, 'fixed' if all(w == 0 for w in writes) else 'unexpected')
    v = open_item(r, 'DMR mic')
    r.home()
    print('DMR mic at the end: %s' % v)


def knob(r, d, port):
    v0 = open_item(r, 'Timeout beep')
    r.key('right')
    time.sleep(0.5)
    v1 = r.state('ui').get('value')
    print('Timeout beep %s -> %s, not confirmed. Now turn the knob off, wait 5 s, turn it on (enter the PIN if '
          'asked) and wait for the home screen.' % (v0, v1))
    r.close()
    input('Press Enter when the home screen shows... ')
    for _ in range(30):
        r = None
        try:
            r = Radio(port)
            r.request('version')
            break
        except Exception:  # noqa: BLE001
            if r is not None:
                r.close()  # Windows can't open a COM port this process still holds
            time.sleep(1)
    else:
        raise SystemExit('the radio does not answer on %s' % port)
    d.p = r.port
    v2 = open_item(r, 'Timeout beep')
    r.home()
    return r, v0, v2


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('port')
    ap.add_argument('elf', nargs='?')
    ap.add_argument('--rounds', type=int, default=3)
    ap.add_argument('--knob', action='store_true', help='by hand: the knob off and on in the list')
    args = ap.parse_args()
    if not args.knob and not args.elf:
        raise SystemExit('the timed calls need the ELF of the build on the radio (or use --knob)')

    r, d, elf = connect(args.port, None if args.knob else args.elf)
    r.home()
    before = read_sectors(r, d)
    try:
        if args.knob:
            r, v0, v2 = knob(r, d, args.port)
            after = read_sectors(r, d)
            same = after[0x6000] == before[0x6000]
            verdict('knob off and on, Timeout beep:', 'shown %s (was %s), settings sector %s'
                    % (v2, v0, 'as before' if same else 'changed'),
                    'expected on both' if (v2 == v0 and same) else 'unexpected')
        else:
            timed_calls(r, d, elf, args.rounds)
    finally:
        try:
            leave_list(r)
            changed = put_back(r, d, before)
            print('flash: %s' % ('sectors 0x6000 and 0x7000 as before' if not changed else
                                 'written back at %s; switch the radio off and on' % ' '.join(changed)))
        except Exception as e:  # noqa: BLE001
            print('RESTORE CHECK FAILED (%s): compare the settings with the CPS' % e)


if __name__ == '__main__':
    main()
