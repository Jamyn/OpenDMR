#!/usr/bin/env python3
"""M17, YSF and D-STAR with no callsign set: does the PTT key up?

    python3 repro_c17_no_callsign.py PORT [ELF] [--freq 43350000]

*** TRANSMITS: about 1 s each in M17, YSF, D-STAR and FM, at power level 1, on --freq (default 433.500 MHz).
*** Use a dummy load and a frequency you may transmit on.

Run from the root of an OpenDMR checkout, on the channel or VFO screen. ELF (optional): src/build/opendmr.elf of the
build on the radio; with it the M17 source address is read from RAM during the PTT (develop: ff ff ff ff ff ff, ALL).
Without it the script works on any build that has the cable commands (the release too).

1. The callsign (the radio name, General in the CPS, 8 bytes of the data flash at 0xE0) is read and kept, then
   erased (`flash write 0xE0 ffffffffffffffff`).
2. PTT 1 s on the channel shown in M17, YSF, D-STAR, and FM as a control:
     develop: M17 / YSF / D-STAR transmit           -> "as on develop (bug)"
     branch:  they don't ("Can't transmit / NO CALLSIGN") -> "fixed"; FM transmits on both
3. A callsign written (yours, or N0CALL if none was set) and M17 / YSF / D-STAR keyed again: transmits on both.
Restored at the end: the callsign as it was, and the channel's frequencies, mode and power (`set`).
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

NAME = 0xE0  # the radio name in the data flash window (codeplug.c ADDR_USER_CALLSIGN), 8 bytes, 0xFF filled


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


def connect(port, elf_path=None):
    r = Radio(port)
    d = dm32dbg.Radio.__new__(dm32dbg.Radio)  # dm32dbg's memory commands on the same port
    d.p = r.port
    version = dict(l.split('=', 1) for l in r.request('version').splitlines() if '=' in l)
    git = version.get('git', '')
    print('radio: git %s, build %s' % (git or '?', version.get('build', '?')))
    elf = None
    if elf_path:
        elf = Elf(elf_path)
        if not git or git.encode() not in elf.data:
            raise SystemExit('the radio runs %r, not the build of %s: flash that build, or leave the ELF out'
                             % (git, elf_path))
    return r, d, elf


def flash_read(r, d, address, length):
    """Data flash bytes by the CPS's read ('R' 1). It opens the CPS screen, which takes the keys until the CPS's
    close ('C' 5) and 2 s after it: closed here, and waited for"""
    data = d.request(b'R\x01' + struct.pack('>IH', address, length), b'R' + struct.pack('>H', length), 3 + length)[3:]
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
    print('%-28s %-44s -> %s' % (check, seen, result))


def has_callsign(name):
    return any(chr(c).isalnum() for c in name if c < 0x80)


def ptt(r, d, mode, freq, lsf=None):
    """The PTT for about 1 s on the channel shown, set to mode: (keyed, screens seen, M17 source)"""
    r.command('set mode=%s rx=%d tx=%d power=1' % (mode, freq, freq))
    time.sleep(1.5)
    keyed, screens, source = False, [], None
    r.ptt(True)
    try:
        end = time.time() + 1.2
        while time.time() < end:
            keyed = keyed or r.state('radio').get('transmitting') == '1'
            screen = r.state('ui').get('screen')
            if screen not in screens:
                screens.append(screen)
            time.sleep(0.05)
        if lsf is not None and keyed:
            source = d.mem_read(lsf + 6, 6).hex(' ')
    finally:
        r.ptt(False)
    time.sleep(1.5)
    r.home()
    return keyed, screens, source


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('port')
    ap.add_argument('elf', nargs='?')
    ap.add_argument('--freq', type=int, default=43350000, help='10 Hz units, simplex (default 433.500 MHz)')
    args = ap.parse_args()

    r, d, elf = connect(args.port, args.elf)
    lsf = elf.find('tx_lsf', 'm17_radio.c') if elf else None
    r.home()
    ch = r.state('channel')
    power = dict(kv.split('=', 1) for kv in ch.get('use', '').split() if '=' in kv).get('power')
    restore = 'set rx=%s tx=%s mode=%s' % (ch['rx'], ch['tx'], ch['mode']) + (' power=%s' % power if power else '')
    name = flash_read(r, d, NAME, 8)
    print('callsign now: %s (%r); TRANSMITTING on %.5f MHz, power 1' % (name.hex(' '), name.rstrip(b'\xff'),
                                                                        args.freq / 1e5))
    try:
        r.command('flash write 0x%x %s' % (NAME, 'ff' * 8))
        for mode in ('M17', 'YSF', 'D-STAR', 'FM'):
            keyed, screens, source = ptt(r, d, mode, args.freq, lsf if mode == 'M17' else None)
            seen = '%s, screens %s%s' % ('transmitted' if keyed else 'not transmitted', ','.join(screens),
                                         ', M17 source %s' % source if source else '')
            if mode == 'FM':
                verdict('FM, no callsign (control):', seen, 'expected on both' if keyed else 'unexpected')
            else:
                verdict('%s, no callsign:' % mode, seen, 'as on develop (bug)' if keyed else 'fixed')

        good = name if has_callsign(name) else b'N0CALL'.ljust(8, b'\xff')
        r.command('flash write 0x%x %s' % (NAME, good.hex()))
        for mode in ('M17', 'YSF', 'D-STAR'):
            keyed, screens, _ = ptt(r, d, mode, args.freq)
            verdict('%s, callsign %s:' % (mode, good.rstrip(b'\xff').decode('ascii', 'replace')),
                    'transmitted' if keyed else 'not transmitted, screens %s' % ','.join(screens),
                    'expected on both' if keyed else 'unexpected')
    finally:
        try:
            r.request('ptt off')
            r.home()
            r.command('flash write 0x%x %s' % (NAME, name.hex()))
            r.command(restore)
            back = flash_read(r, d, NAME, 8)
            print('restored: callsign %s (%s), channel: %s' % (back.hex(' '), 'as before' if back == name else
                                                              'DIFFERS: write it back with the CPS', restore))
        except Exception as e:  # noqa: BLE001
            print('RESTORE FAILED (%s): callsign was %s; channel: %s' % (e, name.hex(), restore))


if __name__ == '__main__':
    main()
