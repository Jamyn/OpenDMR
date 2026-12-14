#!/usr/bin/env python3
"""Dual watch: the target an NXDN, M17 or YSF path would transmit to, read while the watch alternates.

    python3 repro_c16_dual_watch_target.py PORT ELF [--freq-a 43910000] [--freq-b 43920000]

Run from the root of an OpenDMR checkout, with the radio on the VFO screen and the dual watch's two paths set to
VFO A and VFO B. ELF: src/build/opendmr.elf of the build on the radio (develop or the branch): the transmit targets
are statics of nxdn_radio.c, m17_radio.c and ysf_radio.c, read with `mem read`.

Nothing is transmitted. For each of YSF (DG-ID 10 / 42), M17 (CAN 3 / 9) and NXDN (RAN 2 / 17), VFO A and VFO B are
set to that mode with different targets (`set vfo=A|B`, low power), the dual watch is turned on and the target is
read 30 times while it alternates between the paths (135 ms each).
  develop: always the selected path's value          -> "as on develop (bug)"
  branch:  the selected path's and the other path's  -> "fixed"
D-STAR's route can't be set over the cable: the PC test covers it.

Restored at the end: both VFOs as they were (their RAM copy written back, then `set vfo=A|B rx=` to reload them) and
the dual watch on or off as it was. The paths themselves are the user's: turning the watch on makes the home
screen's VFO the selected path, as the quick menu does.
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
        return hits[0][2]


def connect(port, elf_path):
    r = Radio(port)
    d = dm32dbg.Radio.__new__(dm32dbg.Radio)  # dm32dbg's memory commands on the same port
    d.p = r.port
    version = dict(l.split('=', 1) for l in r.request('version').splitlines() if '=' in l)
    elf = Elf(elf_path)
    git = version.get('git', '')
    if not git or git.encode() not in elf.data:
        raise SystemExit('the radio runs %r, not the build of %s: flash that build, or give its ELF' % (git, elf_path))
    print('radio: git %s, build %s' % (git, version.get('build', '?')))
    return r, d, elf


def verdict(check, seen, result):
    print('%s %s\n    -> %s' % (check, seen, result))


CASES = (  # mode, set key, A's value, B's value, the static the radio transmits with, its file
    ('YSF', 'dgid', 10, 42, 'tx_dgid', 'ysf_radio.c'),
    ('M17', 'can', 3, 9, 'tx_can', 'm17_radio.c'),
    ('NXDN', 'ran', 2, 17, 'tx_ran', 'nxdn_radio.c'),
)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('port')
    ap.add_argument('elf')
    ap.add_argument('--freq-a', type=int, default=43910000, help='VFO A, 10 Hz units (a quiet frequency)')
    ap.add_argument('--freq-b', type=int, default=43920000, help='VFO B, 10 Hz units (a quiet frequency)')
    ap.add_argument('--reads', type=int, default=30)
    args = ap.parse_args()

    r, d, elf = connect(args.port, args.elf)
    vfos = elf.find('vfos', 'vfo_screen.c')
    addr = {c[4]: elf.find(c[4], c[5]) for c in CASES}
    tx_dst = elf.find('tx_dst', 'nxdn_radio.c')

    ui = r.state('ui')
    if ui.get('home') != 'vfo' or ui.get('screen') not in ('vfo', 'dual_watch'):
        raise SystemExit('not on the VFO screen (%s, home %s): go to the VFO screen by hand first'
                         % (ui.get('screen'), ui.get('home')))
    was_on = r.state('dual').get('dual') == 'on'
    saved = d.mem_read(vfos, 128)  # both VFOs (2 x 64 bytes), as the radio has them now
    rx = [struct.unpack_from('<I', saved, 64 * i + 16)[0] for i in (0, 1)]
    print('VFO A rx %d, VFO B rx %d, dual watch %s: restored at the end' % (rx[0], rx[1], 'on' if was_on else 'off'))
    try:
        if was_on:
            r.command('dual off')
        for mode, key, a, b, sym, _ in CASES:
            r.command('set vfo=A mode=%s %s=%d rx=%d tx=%d power=1' % (mode, key, a, args.freq_a, args.freq_a))
            r.command('set vfo=B mode=%s %s=%d rx=%d tx=%d power=1' % (mode, key, b, args.freq_b, args.freq_b))
            time.sleep(0.5)
            r.command('dual on')
            time.sleep(1.0)
            s = r.state('dual')
            paths = (s.get('dual_path1'), s.get('dual_path2'))
            if sorted(paths) != ['A', 'B']:
                raise SystemExit('the dual watch paths are %s / %s, not VFO A / VFO B: set them in the dual watch by '
                                 'hand, then run this again' % paths)
            selected = paths[int(s['dual_selected']) - 1]
            mine, other = (a, b) if selected == 'A' else (b, a)
            seen, dst = [], set()
            for _ in range(args.reads):
                seen.append(d.mem_read(addr[sym], 4)[0])  # 4-byte reads: a 1-byte read came back wrong once
                if mode == 'NXDN':
                    dst.add(struct.unpack('<H', d.mem_read(tx_dst, 2))[0])
                time.sleep(0.07)
            r.command('dual off')
            time.sleep(0.5)
            text = '%s=%s' % (sym, ' '.join(map(str, seen)))
            if mode == 'NXDN':
                text += ' (tx_dst seen: %s)' % ' '.join(map(str, sorted(dst)))
            check = '%s, selected VFO %s=%d, other %d:' % (mode, selected, mine, other)
            if set(seen) <= {mine, other} and other in seen and mine in seen:
                verdict(check, text, 'fixed')
            elif set(seen) <= {mine}:
                verdict(check, text, 'as on develop (bug): the other path is never given its own target')
            else:
                verdict(check, text, 'unexpected')
    finally:
        try:
            r.request('dual off')
            d.mem_write_bytes(vfos, saved)
            r.command('set vfo=A rx=%d' % rx[0])  # reloaded and tuned as they were
            r.command('set vfo=B rx=%d' % rx[1])
            if was_on:
                r.command('dual on')
            print('restored: both VFOs, dual watch %s' % ('on' if was_on else 'off'))
        except Exception as e:  # noqa: BLE001
            print('RESTORE FAILED (%s): set VFO A and B back by hand' % e)


if __name__ == '__main__':
    main()
