#!/usr/bin/env python3
"""M17 text messages: the same text from a second station within 2 minutes is dropped as a repeat.

    python3 repro_c22_m17_sms.py PORT src/build/opendmr.elf

Run from the root of an OpenDMR checkout, with the radio running the build of that ELF (develop or the branch: the
script calls into the firmware, so it needs the symbols of the image on the radio, not of a release).
No transmission, no second radio, any channel or VFO.

Three M17 text messages go through the M17 receiver's own entry, sms_m17_text(), as received messages: "c22 73 ..."
from C22ONE, the same text from C22TWO 2 s later, then C22TWO's again. The store's counters (sms_stats[0] stored,
[2] repeats) say what happened to each.
The messages land in the inbox: the inbox's flash (0x30000-0x35000) is read first and written back at the end (only
the 256-octet pieces that changed), then the radio restarts so the mail icon and the inbox list match it again.
"""
import struct
import sys
import time

sys.path.insert(0, 'tools/debug')
from radio import Radio  # noqa: E402

SMS_FLASH = (0x30000, 0x5000)  # sms.h: the magic and presets sector, then the inbox (32 records of 512 octets)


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


def flash_read(port, address, length):
    """The data flash window with the CPS's packed read ('D' 'Z', src/services/cable_link.c), any OpenDMR build"""
    def ask(at, size):
        port.reset_input_buffer()
        port.write(b'DZ' + struct.pack('>IH', at, size))
        got, end = b'', time.time() + 2.0
        while time.time() < end:
            got += port.read(max(1, port.in_waiting))
            i = got.find(b'DZ')
            if i >= 0 and len(got) - i >= 5:
                if got[i + 2] != 1:
                    return None  # did not fit the reply packed: ask for less
                want = 5 + ((got[i + 3] << 8) | got[i + 4])
                if len(got) - i >= want:
                    packed, out, k = got[i + 5:i + want], bytearray(), 0
                    while k < len(packed):  # c < 0x80: c + 1 octets as they are; else one octet c - 0x80 + 3 times
                        c = packed[k]
                        if c < 0x80:
                            out += packed[k + 1:k + 2 + c]
                            k += c + 2
                        else:
                            out += packed[k + 1:k + 2] * (c - 0x80 + 3)
                            k += 2
                    return bytes(out)
        raise RuntimeError('no reply to D Z at 0x%06X' % at)

    out = bytearray()
    while len(out) < length:
        at, left = address + len(out), length - len(out)
        for _ in range(3):
            got = None
            try:
                for size in (min(left, 512), min(left, 128)):
                    got = ask(at, size)
                    if got is not None:
                        break
            except RuntimeError:
                pass
            if got is not None and len(got) == size:
                out += got
                break
            time.sleep(0.2)
        else:
            raise RuntimeError('flash read at 0x%06X failed' % at)
    return bytes(out)


def flash_put_back(r, address, before):
    """Only the 256-octet pieces that changed written back (each write is a sector erase), then checked"""
    after = flash_read(r.port, address, len(before))
    pieces = [at for at in range(0, len(before), 256) if after[at:at + 256] != before[at:at + 256]]
    for at in pieces:
        r.command('flash write 0x%x %s' % (address + at, before[at:at + 256].hex()))
    same = flash_read(r.port, address, len(before)) == before
    print('flash 0x%05X-0x%05X: %d pieces written back, now as before: %s'
          % (address, address + len(before), len(pieces), 'yes' if same else 'NO'))
    return same


def main():
    if len(sys.argv) != 3:
        raise SystemExit(__doc__)
    port, elf = sys.argv[1:3]
    sym, data = elf_symbols(elf)
    r = Radio(port)
    check_elf(r, data)
    stats, m17_text, scratch = sym['sms_stats'][0], sym['sms_m17_text'][0], sym['sms_last_received'][0]

    def counters():
        """(stored, repeats): sms_stats[0], sms_stats[2]"""
        get = lambda i: int(r.request('mem get 0x%x 4' % (stats + 4 * i)).split('=')[1], 16)  # noqa: E731
        return get(0), get(2)

    def m17_in(src, text):
        """A received M17 message: the strings in sms_last_received (sms_m17_text() copies them at once)"""
        strings = src.encode().ljust(16, b'\0') + b'ALL'.ljust(8, b'\0') + text.encode() + b'\0'
        r.command('mem write 0x%x %s' % (scratch, strings.hex()))
        r.request('call 0x%x 0x%x 0x%x 0x%x' % (m17_text, scratch, scratch + 16, scratch + 24))
        time.sleep(2.0)  # the input task's sms_tick() stores it

    print('reading the inbox flash (to put it back afterwards) ...')
    before = flash_read(r.port, *SMS_FLASH)
    text = 'c22 73 %04d' % (int(time.time()) % 10000)  # not a repeat of an earlier run's
    steps = []
    try:
        c = counters()
        for src in ('C22ONE', 'C22TWO', 'C22TWO'):
            m17_in(src, text)
            n = counters()
            steps.append((n[0] - c[0], n[1] - c[1]))
            c = n
    finally:
        time.sleep(1.0)
        ok = flash_put_back(r, SMS_FLASH[0], before)

    names = ('C22ONE "%s"' % text, 'the same text from C22TWO', "C22TWO's again")
    for name, (stored, repeat) in zip(names, steps):
        seen = 'stored' if (stored, repeat) == (1, 0) else ('dropped as a repeat' if (stored, repeat) == (0, 1)
                                                            else 'stored %+d, repeats %+d' % (stored, repeat))
        if name.startswith('C22ONE'):
            verdict = 'ok (same on both builds)' if seen == 'stored' else 'unexpected (inbox full or locked?)'
        elif name.startswith('the same'):
            verdict = {'stored': 'fixed', 'dropped as a repeat': 'as on develop (bug)'}.get(seen, 'unexpected')
        else:
            verdict = 'ok (a real repeat, same on both builds)' if seen == 'dropped as a repeat' else 'unexpected'
        print('%-34s %-22s %s' % (name + ':', seen, verdict))
    if ok:
        print('restarting the radio (the inbox list and mail icon follow the restored flash) ...')
        r.port.write(b'Dt' + struct.pack('>H', 6) + b'reboot')
        r.port.flush()
    else:
        print('the inbox flash is NOT as before: do not restart; run the script again or restore it with the CPS')


if __name__ == '__main__':
    main()
