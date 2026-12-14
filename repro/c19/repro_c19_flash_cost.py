#!/usr/bin/env python3
"""Flash: the chip's ID at boot and the time of a sector write, on a healthy chip (a check that nothing got slower).

    python3 repro_c19_flash_cost.py PORT ELF [--rounds 20] [--sector 0xAF000] [--save FILE] [--against FILE]

Run from the root of an OpenDMR checkout. ELF: src/build/opendmr.elf of the build on the radio (the timing calls
systime_get_us() and flash_part_id() over the cable). No transmission.

The defect itself (a command sent to a chip still busy after a flash timeout, or at boot during an erase) can't be
caused on the radio without driving the flash behind its lock: the PC test shows it. This script checks that the fix
costs nothing on a healthy chip:
1. The ID flash_init() read at boot (`flash_part_id()`): 0x4018 or 0x2018 on both builds.
2. A blank sector of the data flash (0xAF000 by default; the script refuses one that isn't blank) written ROUNDS
   times with one byte, alternately 00 and 55 (`flash write`: a read, an erase and 16 page programs each), each
   timed on the radio with systime_get_us() against an empty call. The medians are printed.
   --save FILE keeps them; run the other build with --against FILE to compare: within 5 ms is the same.
3. The sector read back (the byte written, the rest 0xFF), then made blank again (`flash write ADDR ff`) and checked.
"""
import argparse
import json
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


def connect(port, elf_path):
    r = Radio(port)
    d = dm32dbg.Radio.__new__(dm32dbg.Radio)  # dm32dbg's memory and call commands on the same port
    d.p = r.port
    version = dict(l.split('=', 1) for l in r.request('version').splitlines() if '=' in l)
    git = version.get('git', '')
    elf = Elf(elf_path)
    if not git or git.encode() not in elf.data:
        raise SystemExit('the radio runs %r, not the build of %s: a call into another build hangs the radio'
                         % (git, elf_path))
    print('radio: git %s, build %s' % (git, version.get('build', '?')))
    return r, d, elf, git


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


def verdict(check, seen, result):
    print('%-30s %-46s -> %s' % (check, seen, result))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('port')
    ap.add_argument('elf')
    ap.add_argument('--rounds', type=int, default=20)
    ap.add_argument('--sector', type=lambda x: int(x, 0), default=0xAF000, help='a blank data flash sector')
    ap.add_argument('--save', help='keep the medians in this file')
    ap.add_argument('--against', help='a file --save wrote on the other build')
    args = ap.parse_args()

    r, d, elf, git = connect(args.port, args.elf)
    part = d.call(elf.find('flash_part_id'), [])
    verdict('flash ID read at boot:', '0x%x' % part, 'expected on both' if part in (0x4018, 0x2018) else 'unexpected')
    if flash_read(r, d, args.sector, 4096) != b'\xff' * 4096:
        raise SystemExit('sector 0x%X is not blank: give a blank one with --sector' % args.sector)

    now = lambda: d.call(elf.find('systime_get_us'), [])
    empty, write = [], []
    try:
        for i in range(args.rounds):
            t0 = now()
            d.call(elf.find('flash_part_id'), [])
            t1 = now()
            d.cli('flash write 0x%x %s' % (args.sector, '00' if i % 2 == 0 else '55'))
            t2 = now()
            empty.append((t1 - t0) & 0xFFFFFFFF)
            write.append((t2 - t1) & 0xFFFFFFFF)
        data = flash_read(r, d, args.sector, 4096)
        last = 0x00 if (args.rounds - 1) % 2 == 0 else 0x55
        ok = data[0] == last and data[1:] == b'\xff' * 4095
        verdict('the sector read back:', 'byte 0 = 0x%02x, the rest %s' % (data[0], 'blank' if ok else 'NOT blank'),
                'expected on both' if ok else 'unexpected')
    finally:
        d.cli('flash write 0x%x ff' % args.sector)  # only byte 0 was written: the sector blank again
        blank = flash_read(r, d, args.sector, 4096) == b'\xff' * 4096
        print('sector 0x%X made blank again: %s' % (args.sector, 'yes' if blank else 'NO, check it with the CPS'))

    result = {'git': git, 'write_us': statistics.median(write) - statistics.median(empty)}
    print('flash write (a read, an erase, 16 pages): median %d us, an empty call %d us, difference %d us (%d rounds)'
          % (statistics.median(write), statistics.median(empty), result['write_us'], args.rounds))
    if args.save:
        json.dump(result, open(args.save, 'w'))
    if args.against:
        other = json.load(open(args.against))
        diff = (result['write_us'] - other['write_us']) / 1000
        verdict('write time against %s:' % other['git'], '%+.1f ms' % diff,
                'same (expected: no new flash traffic)' if abs(diff) <= 5 else 'unexpected')


if __name__ == '__main__':
    main()
