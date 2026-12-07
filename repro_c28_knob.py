#!/usr/bin/env python3
"""Number entry: the knob rewrites an All Call or a DTMF code as a plain number.

    python3 repro_c28_knob.py PORT [src/build/opendmr.elf]

Run from the root of an OpenDMR checkout. No transmission (the DTMF entry is closed with the right key, never sent),
no second radio, no hands.
- Without the ELF (any build, v0.12.1 included): only the All Call row, read from the TX target it sets, and only with
  the home screen in channel mode (the target then lasts until the channel changes; the script moves one channel and
  back). The DTMF row then asks you to look at the screen.
- With the ELF of the build on the radio (develop or the branch): both rows read from the entry itself, on the VFO or
  a channel (on the VFO the saved TX target, settings.override_tg, is put back as it was).

All Call: DMR, # three times (TG, PC, All Call: 16777215), the knob one step down, the left key (OK: the TX target
set, nothing sent), the target read from `state channel`. DTMF: FM, #, 1 2 * 3, the knob one step up, the entry read,
the right key (closes the entry; inside it, not on the home screen).
The mode, frequency and TX target are put back at the end.
"""
import struct
import sys
import time

sys.path.insert(0, 'tools/debug')
from radio import Radio  # noqa: E402

ENTRY_ALL = 2           # number_entry.c's entry types
OVERRIDE_TG_AT = 16     # offsetof(settings_t, override_tg), settings.h
DIGITS_AT = 8           # number_entry.c entry.digits: after int type and four bools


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
    """The ELF must be the image on the radio: a call into another build's addresses hangs it"""
    v = dict(l.split('=', 1) for l in r.request('version').splitlines() if '=' in l)
    date, _, clock = v.get('build', '').strip().rpartition(' ')
    if not date or (date.encode() + b'\0') not in data or (clock.encode() + b'\0') not in data:
        raise SystemExit('the ELF is not the build on the radio (radio: git=%s build=%s); nothing was changed'
                         % (v.get('git'), v.get('build')))
    print('radio: git=%s build=%s, the ELF matches' % (v.get('git'), v.get('build')))




SETTINGS_SECTOR = 0x6000  # the settings in the data flash: OK on the TX target saves them there


def flash_read(r, address, length):
    """Data flash bytes by the CPS's read ('R' 1), then its close ('C' 5); waits for the CPS screen to go"""
    data = b''
    while len(data) < length:
        n = min(1024, length - len(data))
        head = b'R' + struct.pack('>H', n)
        for _ in range(3):
            r.port.reset_input_buffer()
            r.port.write(b'R\x01' + struct.pack('>IH', address + len(data), n))
            buf, end = b'', time.time() + 1.5
            while time.time() < end:
                buf += r.port.read(max(1, r.port.in_waiting))
                i = buf.find(head)
                if i >= 0 and len(buf) - i >= 3 + n:
                    break
            if i >= 0 and len(buf) - i >= 3 + n:
                data += buf[i + 3:i + 3 + n]
                break
        else:
            raise RuntimeError('no answer to a flash read at 0x%x' % (address + len(data)))
    r.port.reset_input_buffer()
    r.port.write(b'C\x05')
    r.port.read(1)
    start, shown = time.time(), False
    while True:  # the CPS screen comes a moment after the read and goes 2 s after the close
        if r.state('ui').get('screen') == 'cps':
            shown = True
        elif shown or time.time() > start + 1.0:
            return data
        if time.time() > start + 8:
            raise RuntimeError('the CPS screen stays open')
        time.sleep(0.2)


def main():
    if len(sys.argv) not in (2, 3):
        raise SystemExit(__doc__)
    r = Radio(sys.argv[1])
    sym = None
    if len(sys.argv) == 3:
        sym, data = elf_symbols(sys.argv[2])
        check_elf(r, data)
    get = lambda a: int(r.request('mem get 0x%x 4' % a).split('=')[1], 16)  # noqa: E731

    def entry():
        """(type, digits) of the number entry, from the ELF's number_entry.c:entry; None without the ELF"""
        if not sym:
            return None
        at = sym['number_entry.c:entry'][0]
        raw = b''.join(struct.pack('<I', get(at + i)) for i in range(0, DIGITS_AT + 20, 4))  # mem get: no binary
        return struct.unpack_from('<i', raw)[0], raw[DIGITS_AT:].split(b'\0')[0].decode('latin-1')

    def use():
        return dict(w.split('=', 1) for w in r.state('channel').get('use', '').split() if '=' in w)

    sector = flash_read(r, SETTINGS_SECTOR, 4096)
    r.home()
    home = r.state('ui')['home']
    ch = r.state('channel')
    u = use()
    saved = dict(rx=ch['rx'], tx=ch['tx'], mode=u['mode'], power=u['power'])
    tg0 = u['tg']
    if home == 'vfo' and not sym:
        raise SystemExit('on the VFO the All Call OK changes the saved TX target: give the ELF, or switch the home '
                         'screen to channel mode by hand')
    override = get(sym['settings'][0] + OVERRIDE_TG_AT) if home == 'vfo' else None
    print('home: %s %s, TX target %s' % (home, ch.get('channel') or ch.get('vfo'), u['tg']))
    try:
        r.command('set mode=DMR')
        time.sleep(0.5)
        r.keys('hash', 'hash', 'hash')
        time.sleep(0.3)
        e0 = entry()
        if e0 and e0[0] != ENTRY_ALL:
            raise SystemExit('# three times did not reach the All Call (entry type %d, %r)' % e0)
        r.knob(-1)
        time.sleep(0.3)
        e1 = entry()
        r.key('green', settle=0.5)  # OK: the TX target, nothing sent
        tg = use().get('tg')
        print('All Call, the knob -1, OK: TX target %s%s  %s' % (
            tg, ' (entry: %r)' % e1[1] if e1 else '',
            {'16777215': 'fixed', '16777214': 'as on develop (bug)'}.get(tg, 'unexpected')))
        r.home()
        r.command('set mode=FM')
        time.sleep(0.5)
        r.key('hash')
        time.sleep(0.4)
        if r.state('ui').get('screen') != 'number_entry':
            raise SystemExit('# on FM did not open the DTMF entry')
        r.keys('1', '2', 'star', '3', settle=0.2)
        r.knob(1)
        time.sleep(0.3)
        e = entry()
        if e:
            print('DTMF 12*3, the knob +1: the entry holds %r  %s' % (
                e[1], {'12*3': 'fixed', '13': 'as on develop (bug)'}.get(e[1], 'unexpected')))
        else:
            print('DTMF 12*3, the knob +1: look at the screen now (develop: 13, the branch: 12*3)  not read (no ELF)')
            time.sleep(5)
        r.key('red', settle=0.5)  # closes the entry (never green: it would send the code)
    finally:
        r.home()
        if home == 'vfo':
            r.set(**saved)
            r.request('mem set 0x%x 4 0x%x' % (sym['settings'][0] + OVERRIDE_TG_AT, override))
        else:
            n = r.state('channel').get('channel')
            r.knob(1, settle=0.5)
            moved = r.state('channel').get('channel') != n
            r.knob(-1, settle=0.5)
            if not moved:
                print('the zone has one channel: pick another channel and come back by hand to undo the changes')
        time.sleep(0.5)
        now = flash_read(r, SETTINGS_SECTOR, 4096)
        for at in range(0, 4096, 256):
            if now[at:at + 256] != sector[at:at + 256]:
                r.command('flash write 0x%x %s' % (SETTINGS_SECTOR + at, sector[at:at + 256].hex()))
                print('the settings sector put back at 0x%x (OK saved the TX target)' % (SETTINGS_SECTOR + at))
        u = use()
        print('put back: mode %s, TX target %s (were %s, %s)%s' % (
            u['mode'], u['tg'], saved['mode'], tg0, '' if (u['mode'], u['tg']) == (saved['mode'], tg0) else '  CHECK'))


if __name__ == '__main__':
    main()
