#!/usr/bin/env python3
"""DMR, TS filter off: two overlapping calls on TS1 and TS2; once the played one ends, is the other one played?

    python3 repro_c22_dmr_slot_watch.py PORT ELF [--seconds 120]

Radio A (this cable) only receives, on a DMR repeater channel (or a duplex hotspot's) with the TS filter off. The
calls come from elsewhere: two other radios on the repeater, B on TS1 and C on TS2, or network traffic on both
slots. B keys up and talks; C keys up on the other slot while B talks and goes on for 5 s or more after B stops.
ELF: src/build/opendmr.elf of A's build: the software DMR receiver's statics (dmr_soft.c `playing`, the timeslot
played or -1, and each slot's `active`, a call followed) are read about 15 times a second. Run from the root of an
OpenDMR checkout, A on its home screen.

The script prints each change (which slot is played, which are followed) and, for each time the played call ends
while the other slot's call goes on:
    develop: nothing played while the other slot's call goes on (silence, no caller) -> "as on develop (bug)"
    branch:  the other slot played (its caller shown within about 0.4 s)             -> "fixed"
Nothing is changed on the radio.
"""
import argparse
import os
import struct
import sys
import time

sys.path.insert(0, os.path.join(os.getcwd(), 'tools', 'debug'))
try:
    import dm32dbg  # noqa: E402
    from radio import Radio  # noqa: E402
except ImportError:
    raise SystemExit('run this from the root of an OpenDMR checkout (it uses tools/debug/radio.py and dm32dbg.py)')

SLOT_SIZE = 40  # dmr_soft.c slot_t: bool active first


class Elf:
    """Symbols of the firmware's ELF32 without nm; a static is looked up by its file too (several have one name)"""

    def __init__(self, path):
        data = open(path, 'rb').read()
        if data[:4] != b'\x7fELF' or data[4] != 1 or data[5] != 1:
            raise SystemExit('%s: not a little-endian ELF32' % path)
        self.data = data
        shoff, = struct.unpack_from('<I', data, 0x20)
        shentsize, shnum = struct.unpack_from('<HH', data, 0x2E)
        sections = [struct.unpack_from('<10I', data, shoff + i * shentsize) for i in range(shnum)]
        self.symbols = []  # (file of a static or None, name, address, size)
        for sh in sections:
            if sh[1] != 2:  # SHT_SYMTAB
                continue
            strings, source = sections[sh[6]][4], None
            for at in range(sh[4], sh[4] + sh[5], 16):
                name, value, size, info, _, _ = struct.unpack_from('<IIIBBH', data, at)
                text = data[strings + name:data.index(b'\0', strings + name)].decode('ascii', 'replace')
                if info & 15 == 4:  # STT_FILE: the statics after it are that file's
                    source = text
                elif text and info & 15 in (0, 1, 2):
                    self.symbols.append((source if info >> 4 == 0 else None, text, value, size))

    def find(self, name, source=None):
        hits = [s for s in self.symbols if s[1] == name and (source is None or s[0] == source)]
        if len(hits) != 1:
            raise SystemExit('symbol %s%s: %d matches in the ELF' % (source + ':' if source else '', name, len(hits)))
        return hits[0][2], hits[0][3]


def connect(port, elf_path):
    r = Radio(port)
    d = dm32dbg.Radio.__new__(dm32dbg.Radio)  # dm32dbg's memory commands on the same port
    d.p = r.port
    version = dict(l.split('=', 1) for l in r.request('version').splitlines() if '=' in l)
    git = version.get('git', '')
    elf = Elf(elf_path)
    if not git or git.encode() not in elf.data:
        raise SystemExit('the radio runs %r, not the build of %s: flash that build, or give its ELF' % (git, elf_path))
    print('radio A: git %s, build %s' % (git, version.get('build', '?')))
    return r, d, elf


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('port')
    ap.add_argument('elf')
    ap.add_argument('--seconds', type=int, default=120, help='how long to watch')
    args = ap.parse_args()

    r, d, elf = connect(args.port, args.elf)
    playing_at, size = elf.find('playing', 'dmr_soft.c')
    slots_at, slots_size = elf.find('slots', 'dmr_soft.c')
    enabled_at, _ = elf.find('dmr_soft_enabled')
    if size != 4 or slots_size != 2 * SLOT_SIZE:
        raise SystemExit('dmr_soft.c has changed (playing %d bytes, slots %d): check SLOT_SIZE' % (size, slots_size))
    r.home()
    use = dict(kv.split('=', 1) for kv in r.state('channel').get('use', '').split() if '=' in kv)
    if use.get('mode') != 'DMR':
        raise SystemExit('A is not on a DMR channel (%s)' % use.get('mode'))
    if struct.unpack('<I', d.mem_read(enabled_at, 4))[0] == 0:
        raise SystemExit('the software DMR receiver is off (hotspot mode?): this defect is in it')
    print('A: DMR, TS%s. Set the TS filter off on this channel (channel menu). Watching %d s: start the two calls.'
          % (use.get('ts', '?'), args.seconds))

    def read():
        p = struct.unpack('<i', d.mem_read(playing_at, 4))[0]
        s = d.mem_read(slots_at, SLOT_SIZE + 1)
        return p, bool(s[0]), bool(s[SLOT_SIZE])

    start = time.time()
    last, ended = None, None  # ended: (time, the slot whose played call ended, the other slot)
    while time.time() < start + args.seconds:
        try:
            now = read()
        except RuntimeError:
            continue
        t = time.time() - start
        if now != last:
            p, a1, a2 = now
            print('  %6.2f s  played %-5s followed: TS1 %s, TS2 %s' % (t, 'TS%d' % (p + 1) if p >= 0 else 'none',
                                                                      'yes' if a1 else 'no', 'yes' if a2 else 'no'))
            if last and last[0] >= 0 and p != last[0]:
                ended = (t, last[0], 1 - last[0])
            last = now
        if ended:
            t0, was, other = ended
            p, active = now[0], now[1 + other]
            if p == other:
                print('  -> TS%d ended, TS%d played %.2f s later: fixed' % (was + 1, other + 1, t - t0))
                ended = None
            elif p < 0 and not active:
                print('  -> TS%d ended, no call on TS%d going on: nothing to show' % (was + 1, other + 1))
                ended = None
            elif p < 0 and active and t - t0 > 1.0:
                print('  -> TS%d ended, TS%d\'s call goes on and is not played after %.1f s: as on develop (bug)'
                      % (was + 1, other + 1, t - t0))
                ended = None
        time.sleep(0.03)


if __name__ == '__main__':
    main()
