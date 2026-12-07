#!/usr/bin/env python3
"""The flash batch (Power To All's) and another task's write, on the radio. Run from the root of an OpenDMR checkout,
the radio on the VFO or channel screen with the dual watch off. No transmission.

    python3 repro_c03_flash_batch.py PORT ELF [--power-to-all LEVEL] [--nm PATH]

ELF: src/build/opendmr.elf of the build on the radio (the checks call flash_batch_start() / flash_batch_end()).

1. The cable task opens a batch (flash_batch_start(), as Power To All does in the UI task), then the dual watch is
   turned on over the cable: the UI task saves the settings (sector 0x6000) while the batch is open. Read from the
   flash chip at once: develop holds the UI task's write in the batch's RAM copy (not in the flash), the fix writes it.
2. A second flash_batch_start() (the input task's power-off save starts one), then flash_batch_end(): develop drops
   the held sector, so the UI task's save never reaches the flash; the fix keeps it.
3. Only with --power-to-all LEVEL (0-10, a power level): Power To All run in the cable task with no other task
   writing, the data flash read before and after (about a minute each way): every changed byte must be a power byte
   set to LEVEL. The same on both builds (the batch alone still works).
Afterwards the dual watch is off again, the settings in RAM and every changed sector are put back as they were.
"""
import argparse
import os
import shutil
import struct
import subprocess
import sys
import time

sys.path.insert(0, 'tools/debug')
import dm32dbg  # noqa: E402
from radio import Radio  # noqa: E402

SECTOR = 4096
WINDOW = 0xB0000  # the codeplug, settings, PIN, options, custom data, DMR IDs (all Power To All can touch)
SETTINGS_AT = 0x6000 + 0x4B  # settings.h SETTINGS_ADDRESS
SETTINGS_SIZE = 108
BITFIELD_AT = 36  # offsetof(settings_t, bitfield_options)
BIT_DUAL_WATCH = 1 << 10
SETTINGS_MAGIC = 0x477B


def load_symbols(elf, nm=None):
    """name -> address from the ELF (nm: dm32dbg.py's, else csky-*-nm on the PATH); a name defined twice is left out"""
    tool = nm or (dm32dbg.NM if os.path.exists(dm32dbg.NM) else None) or shutil.which('csky-elfabiv2-nm') or \
        shutil.which('csky-unknown-elf-nm')
    if not tool:
        sys.exit('no csky nm found: give --nm PATH (the firmware toolchain\'s nm)')
    out = subprocess.run([tool, elf], capture_output=True, text=True, check=True).stdout
    table, twice = {}, set()
    for parts in (line.split() for line in out.splitlines()):
        if len(parts) == 3:
            if parts[2] in table:
                twice.add(parts[2])
            table[parts[2]] = int(parts[0], 16)
    for name in twice:
        del table[name]
    return table


# ---- the data flash read from the chip with the cable's 'D' 'Z' (packed) request, any OpenDMR build
def _ask(port, address, length, timeout=2.0):
    port.reset_input_buffer()
    port.write(b'DZ' + struct.pack('>IH', address, length))
    got, end = b'', time.time() + timeout
    while time.time() < end:
        got += port.read(max(1, port.in_waiting))
        i = got.find(b'DZ')
        if i >= 0 and len(got) - i >= 5:
            body = got[i:]
            if body[2] != 1:
                return None  # did not fit the reply packed: ask for less
            want = 5 + ((body[3] << 8) | body[4])
            if len(body) >= want:
                return body[5:want]
    return None


def _unpack(packed):
    out, i = bytearray(), 0
    while i < len(packed):
        c = packed[i]
        if c < 0x80:
            out += packed[i + 1:i + 2 + c]
            i += c + 2
        else:
            out += packed[i + 1:i + 2] * (c - 0x80 + 3)
            i += 2
    return bytes(out)


def flash_read(port, address, length):
    out = bytearray()
    while len(out) < length:
        at, left = address + len(out), length - len(out)
        for _ in range(5):
            for size in (min(left, 512), min(left, 128)):
                packed = _ask(port, at, size)
                if packed is not None and len(_unpack(packed)) == size:
                    out += _unpack(packed)
                    break
            else:
                time.sleep(0.2)
                continue
            break
        else:
            raise RuntimeError('no answer to D Z at 0x%06X' % at)
    return bytes(out)


def flash_put_back(d, address, before):
    """the bytes from address put back where they differ (the command line's flash write, 256 bytes at a time)"""
    now = flash_read(d.p, address, len(before))
    fixed = 0
    for at in range(0, len(before), 256):
        if now[at:at + 256] != before[at:at + 256]:
            d.cli('flash write 0x%x %s' % (address + at, before[at:at + 256].hex()))
            fixed += 1
    return flash_read(d.p, address, len(before)) == before, fixed


def dual_bit(d):
    options = struct.unpack_from('<I', flash_read(d.p, SETTINGS_AT, SETTINGS_SIZE), BITFIELD_AT)[0]
    return bool(options & BIT_DUAL_WATCH)


def verdict(name, seen, bug, fixed):
    print('%s: %s -> %s' % (name, seen, 'as on develop (bug)' if bug else 'fixed' if fixed else 'unexpected'))


def batch_checks(r, d, s):
    sector = flash_read(d.p, 0x6000, SECTOR)
    ram = d.mem_read(s['settings'], SETTINGS_SIZE)
    if dual_bit(d):
        sys.exit('the dual watch is on in the stored settings, off on the radio: turn it on and off in the quick menu, '
                 'then run again; nothing done')
    opened = False
    try:
        d.call(s['flash_batch_start'], [])
        opened = True
        r.command('dual on')  # the UI task: dual_watch_set(), the settings saved
        time.sleep(0.5)
        in_flash = dual_bit(d)
        verdict('batch open (cable task), the UI task saves the settings: in the flash when its write returned',
                'yes' if in_flash else 'no, held in the batch\'s RAM copy', bug=not in_flash, fixed=in_flash)
        d.call(s['flash_batch_start'], [])  # a second start, as the input task's power-off save makes
        d.call(s['flash_batch_end'], [])
        opened = False
        in_flash = dual_bit(d)
        verdict('then a second batch start and the batch end: the UI task\'s save in the flash',
                'yes' if in_flash else 'no, dropped', bug=not in_flash, fixed=in_flash)
    finally:
        if opened:
            d.call(s['flash_batch_end'], [])
        r.command('dual off')
        time.sleep(0.3)
        d.mem_write_bytes(s['settings'], ram)  # the dual watch paths it chose, back as they were
        same, n = flash_put_back(d, 0x6000, sector)
        print('sector 0x6000 and the settings in RAM put back: %s (%d chunks written)' %
              ('identical' if same else 'NOT identical, put it back with the CPS', n))


def power_to_all(d, s, level):
    print('Power To All: reading the data flash before (about a minute)...')
    before = flash_read(d.p, 0, WINDOW)
    backup = os.path.abspath('repro_c03_before.bin')
    with open(backup, 'wb') as f:
        f.write(before)
    print('  saved to %s (the data flash 0-0x%X, to put back by hand if this stops half-way)' % (backup, WINDOW))
    try:
        t0 = time.time()
        # a long codeplug takes seconds: sent once (it must not run twice), its reply waited for up to 60 s
        reply = d.cli('call 0x%x 0x%x' % (s['codeplug_set_all_power'], level), timeout=60, retries=1)
        took = time.time() - t0
        count = int(dict(l.split('=', 1) for l in reply.decode().splitlines() if '=' in l)['r0'], 16)
        count = count - 2 ** 32 if count & 0x80000000 else count
        after = flash_read(d.p, 0, WINDOW)
        changed = [a for a in range(WINDOW) if before[a] != after[a]]
        others = [a for a in changed if after[a] != level]
        print('Power To All (%d): %d channels in %.2f s (cable round trip included); %d bytes changed, %d of them '
              'not %d %s -> %s' % (level, count, took, len(changed), len(others), level,
                                   ['0x%X' % a for a in others[:6]], 'the same on both builds (regression check)'
                                   if count > 0 and not others else 'unexpected'))
    finally:
        after = flash_read(d.p, 0, WINDOW)
        for sector in sorted({a & ~(SECTOR - 1) for a in range(WINDOW) if before[a] != after[a]}):
            same, _ = flash_put_back(d, sector, before[sector:sector + SECTOR])
            print('  sector 0x%06X put back: %s' % (sector, 'identical' if same else 'NOT identical'))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('port')
    ap.add_argument('elf')
    ap.add_argument('--power-to-all', type=int, metavar='LEVEL', help='also run Power To All (check 3)')
    ap.add_argument('--nm', help='the firmware toolchain\'s nm, if dm32dbg.py\'s is not there')
    a = ap.parse_args()
    s = load_symbols(a.elf, a.nm)

    r = Radio(a.port)
    d = dm32dbg.Radio.__new__(dm32dbg.Radio)
    d.p = r.port
    print('radio: %s' % r.request('version').replace('\n', ' '))
    if d.value_read(s['settings'], 4) != SETTINGS_MAGIC:
        sys.exit('the ELF is not the build on the radio (settings not found at its address): nothing done')
    if r.state('dual').get('dual') == 'on':
        sys.exit('the dual watch is on: turn it off (quick menu) and run again; nothing done')
    r.home()
    batch_checks(r, d, s)
    if a.power_to_all is not None:
        power_to_all(d, s, a.power_to_all)


if __name__ == '__main__':
    main()
