#!/usr/bin/env python3
"""Last Heard: OK can pick a different caller than the one highlighted when a new call reorders the list.

    python3 repro_c28_last_heard.py PORT src/build/opendmr.elf

Run from the root of an OpenDMR checkout, the radio running the build of that ELF (develop or the branch: the callers
are added with the list's own function, last_heard_add(), as a received call does, so it needs that image's symbols).
No transmission, no second radio, no hands. On the official release only real calls can show it (see the PR).

Steps: DMR (the VFO or channel shown, in RAM). Six callers 3100000-3100005 on TG 100-105 (3100005 newest, on top).
Main menu > Last heard, DOWN twice: the caller on TG 103. A seventh caller (3109999, TG 999) arrives. The left key
(OK: the TX target set to the highlighted caller's TG, nothing sent); the target read from `state channel`.
Then the selected caller calls again: Last heard reopened, DOWN twice (3100004, TG 104), 3100004 calls on TG 777, OK.
At the end the Last heard list, the mode and the TX target are put back as they were (on the VFO the saved target,
settings.override_tg; on a channel by moving one channel and back).
"""
import struct
import sys
import time

sys.path.insert(0, 'tools/debug')
import dm32dbg  # noqa: E402
from radio import Radio  # noqa: E402

OVERRIDE_TG_AT = 16  # offsetof(settings_t, override_tg), settings.h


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
    if len(sys.argv) != 3:
        raise SystemExit(__doc__)
    r = Radio(sys.argv[1])
    sym, data = elf_symbols(sys.argv[2])
    check_elf(r, data)
    get = lambda a: int(r.request('mem get 0x%x 4' % a).split('=')[1], 16)  # noqa: E731
    add = sym['last_heard_add'][0]
    lists = [sym['last_heard.c:' + n] for n in ('entries', 'order', 'count')]  # (address, size)

    d = dm32dbg.Radio.__new__(dm32dbg.Radio)
    d.p = r.port  # one serial port for both helpers: dm32dbg's mem_read() keeps the bytes as they are
    read, write = d.mem_read, d.mem_write_bytes

    def heard(caller, tg):
        r.request('call 0x%x 0x%x 0x%x 0 0' % (add, caller, tg))
        time.sleep(0.3)

    def target():
        time.sleep(0.5)
        return dict(w.split('=', 1) for w in r.state('channel').get('use', '').split() if '=' in w).get('tg')

    def open_list():
        r.main_menu('Last heard')
        r.wait(lambda s: s.get('screen') == 'last_heard', 3)
        r.key('down', settle=0.2)
        r.key('down', settle=0.3)

    sector = flash_read(r, SETTINGS_SECTOR, 4096)
    r.home()
    home = r.state('ui')['home']
    ch = r.state('channel')
    u = dict(w.split('=', 1) for w in ch.get('use', '').split() if '=' in w)
    saved = dict(rx=ch['rx'], tx=ch['tx'], mode=u['mode'], power=u['power'])
    tg0 = u['tg']
    override = get(sym['settings'][0] + OVERRIDE_TG_AT)
    print('reading the Last heard list (%d octets, to put it back afterwards) ...' % sum(n for _, n in lists))
    before = [read(a, n) for a, n in lists]
    try:
        r.command('set mode=DMR')
        time.sleep(0.5)
        for i in range(6):
            heard(3100000 + i, 100 + i)
        open_list()  # 3100005, 3100004, 3100003: TG 103 highlighted
        heard(3109999, 999)
        r.key('green')
        tg = target()
        print('A new caller while on the TG 103 caller, then OK: TX target %s  %s'
              % (tg, {'103': 'fixed', '104': 'as on develop (bug: the next caller)'}.get(tg, 'unexpected')))
        r.home()
        open_list()  # 3109999, 3100005, 3100004: TG 104 highlighted
        heard(3100004, 777)  # it calls again: to the top, on TG 777
        r.key('green')
        tg = target()
        print('The highlighted caller calls again on TG 777, then OK: TX target %s  %s'
              % (tg, {'777': 'fixed (the highlight follows it)', '105': 'as on develop (bug: another caller)'}.get(
                  tg, 'unexpected')))
    finally:
        r.home()
        write(lists[0][0], before[0])
        write(lists[1][0], before[1])
        write(lists[2][0], before[2])
        same = [read(a, n) for a, n in lists] == before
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
        u = dict(w.split('=', 1) for w in r.state('channel').get('use', '').split() if '=' in w)
        print('put back: Last heard list %s; mode %s, TX target %s (were %s, %s)%s' % (
            'as before' if same else 'NOT as before (it clears at power off)', u['mode'], u['tg'], saved['mode'],
            tg0, '' if (u['mode'], u['tg']) == (saved['mode'], tg0) else '  CHECK'))


if __name__ == '__main__':
    main()
