#!/usr/bin/env python3
"""A settings list sent home from under another screen keeps its change not confirmed.

    python3 repro_c27_list_left_by_home.py PORT src/build/opendmr.elf

Run from the root of an OpenDMR checkout, the radio running the build of that ELF (develop or the branch: the script
stores a text message through the firmware and reads list.c's `editing`, so it needs that image's symbols).
No transmission, no second radio, no hands.

Steps: Options > Sound options, DMR mic one step up (not confirmed: OK / Cancel shown). A received M17 text message
(through sms_m17_text(), the M17 receiver's entry), which raises the real new-message notice; Read (the left key)
opens the reader over the list; the right key held in the reader goes home. Then: General options, Key long one step
up and the left key (OK); Sound options again (DMR mic shown), the right key (Cancel or Back).
Before the steps the inbox (0x30000-0x35000) and the settings (0x6000-0x6100) are read from the flash; at the end the
pieces that changed are written back and the radio restarts, so the inbox, DMR mic and Key long are as before.
"""
import struct
import sys
import time

sys.path.insert(0, 'tools/debug')
from radio import Radio  # noqa: E402

SAVED = ((0x30000, 0x5000), (0x6000, 0x100))  # sms.h: the presets sector and the inbox; settings.c SETTINGS_ADDRESS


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
    editing_at = sym['list.c:editing'][0]
    lists = {0: '0', sym['sound_options'][0]: 'sound_options', sym['general_options'][0]: 'general_options'}

    def editing():
        """list.c's `editing`: the list holding a settings snapshot (OK / Cancel), or 0"""
        v = int(r.request('mem get 0x%x 4' % editing_at).split('=')[1], 16)
        return lists.get(v, hex(v))

    def ui():
        s = r.state('ui')
        return '%s/%s' % (s.get('screen'), s.get('title'))

    def new_message():
        """A received M17 message stored in the inbox: the real mail notice"""
        at = sym['sms_last_received'][0]  # scratch: sms_m17_text() copies the strings at once
        strings = b'C27TEST'.ljust(16, b'\0') + b'ALL'.ljust(8, b'\0') + b'c27 test\0'
        r.command('mem write 0x%x %s' % (at, strings.hex()))
        r.request('call 0x%x 0x%x 0x%x 0x%x' % (sym['sms_m17_text'][0], at, at + 16, at + 24))
        time.sleep(1.5)

    def values():
        r.main_menu('Options', 'Sound options')
        mic = r.row('DMR mic')['value']
        r.main_menu('Options', 'General options')
        key_long = r.row('Key long')['value']
        r.home()
        return mic, key_long

    r.home()
    if editing() != '0':
        raise SystemExit('a settings list is already being edited (editing=%s): power the radio off and on first'
                         % editing())
    print('reading the inbox and settings flash (to put them back afterwards) ...')
    before = [flash_read(r.port, a, n) for a, n in SAVED]
    mic0, kl0 = values()
    rows = []
    try:
        r.main_menu('Options', 'Sound options')
        r.row('DMR mic')
        r.key('right')
        mic1 = r.state('ui').get('value')
        print('Sound options: DMR mic %s -> %s, not confirmed (editing=%s)' % (mic0, mic1, editing()))
        new_message()
        r.key('green')  # Read on the notice
        time.sleep(0.5)
        reader = ui()
        r.key('red', long=True)  # in the reader: home
        time.sleep(0.5)
        e = editing()
        rows.append(('Read, then home from the reader (%s): the list still editing' % reader,
                     'yes (%s)' % e if e != '0' else 'no',
                     {'0': 'fixed', 'sound_options': 'as on develop (bug)'}.get(e, 'unexpected')))
        r.main_menu('Options', 'General options')
        r.row('Key long')
        r.key('right')
        kl1 = r.state('ui').get('value')
        e = editing()
        rows.append(('Key long %s -> %s: OK / Cancel asked' % (kl0, kl1),
                     'yes' if e == 'general_options' else 'no (editing=%s)' % e,
                     {'general_options': 'fixed', 'sound_options': 'as on develop (bug)'}.get(e, 'unexpected')))
        r.key('green')  # OK on the branch; develop shows no OK
        time.sleep(0.5)
        after = ui()
        rows.append(('The left key on General options', after,
                     'fixed' if after == 'list/Options' else
                     ('as on develop (bug)' if after == 'list/General options' else 'unexpected')))
        r.home()
        r.main_menu('Options', 'Sound options')
        mic = r.row('DMR mic')['value']
        rows.append(('Sound options again: DMR mic', '%s (was %s, changed to %s)' % (mic, mic0, mic1),
                     'fixed' if mic == mic0 else ('as on develop (bug)' if mic == mic1 else 'unexpected')))
        r.key('red')  # develop: Cancel (the old snapshot back); the branch: Back
        time.sleep(0.5)
    finally:
        r.home()
        time.sleep(1.0)
        ok = all([flash_put_back(r, a, b) for (a, _), b in zip(SAVED, before)])
    for what, seen, verdict in rows:
        print('%-62s %-30s %s' % (what + ':', seen, verdict))
    if not ok:
        raise SystemExit('the flash is NOT as before: do not power off; run the script again or restore with the CPS')
    print('restarting the radio (the settings and inbox in RAM follow the restored flash) ...')
    r.port.write(b'Dt' + struct.pack('>H', 6) + b'reboot')
    r.port.flush()
    time.sleep(10)
    for _ in range(20):
        try:
            r.state('ui')
            break
        except RuntimeError:
            time.sleep(1)
    mic, kl = values()
    print('put back: DMR mic %s (was %s), Key long %s (was %s)%s' % (mic, mic0, kl, kl0,
                                                                   '' if (mic, kl) == (mic0, kl0) else '  CHECK'))


if __name__ == '__main__':
    main()
