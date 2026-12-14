#!/usr/bin/env python3
"""The clock after 49.7 days on without a time source, on the radio without the wait. Run from the root of an OpenDMR
checkout, the radio on, GPS off or without a fix (a fix sets the time within a second). No transmission.

    python3 repro_c08_clock.py PORT ELF [--nm PATH]

ELF: src/build/opendmr.elf of the build on the radio (RAM addresses: datetime.c's base_ms and base_seconds).

The clock is base_seconds + (systime_get_ms() - base_ms) / 1000, both 32-bit. The script moves the base in RAM so
the 2^32 ms wrap comes 20 s later with the time shown unchanged, then reads datetime_now() every 5 s for 35 s
(the status bar's date follows). develop drops 4294967 s (49 d 17 h) at the wrap; the fix keeps counting.
The base is put back as it was at the end (the time right again on both builds). RAM only.
"""
import argparse
import os
import shutil
import subprocess
import sys
import time

sys.path.insert(0, 'tools/debug')
import dm32dbg  # noqa: E402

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


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('port')
    ap.add_argument('elf')
    ap.add_argument('--nm', help='the firmware toolchain\'s nm, if dm32dbg.py\'s is not there')
    a = ap.parse_args()
    s = load_symbols(a.elf, a.nm)

    d = dm32dbg.Radio(a.port)
    print('radio: %s' % d.cli('version').decode(errors='replace').replace('\n', ' '))
    if d.value_read(s['settings'], 4) != SETTINGS_MAGIC:
        sys.exit('the ELF is not the build on the radio (settings not found at its address): nothing done')
    now = lambda: d.call(s['datetime_now'], [])  # noqa: E731
    ms, base_ms, base_s = (d.value_read(s[n], 4) for n in ('systime_ms', 'base_ms', 'base_seconds'))
    before = now()
    try:
        # the same time shown, the ms since the base 20 s short of 2^32
        d.value_write(s['base_seconds'], 4, (base_s + (ms - base_ms) // 1000 - 4294947) % 2 ** 32)
        d.value_write(s['base_ms'], 4, (ms + 20000) % 2 ** 32)
        last = now()
        print('datetime_now() %d before the move, %d after (about the same)' % (before, last))
        steps = []
        t0 = time.time()
        while time.time() - t0 < 35:
            time.sleep(5)
            v = now()
            step = (v - last + 2 ** 31) % 2 ** 32 - 2 ** 31  # signed: a drop below 0 wraps the unsigned time
            steps.append(step)
            print('  +%2.0f s: datetime_now() %d (%+d)' % (time.time() - t0, v, step))
            last = v
    finally:
        d.value_write(s['base_ms'], 4, base_ms)
        d.value_write(s['base_seconds'], 4, base_s)
    jump = min(steps)
    if jump < -4000000:
        print('the clock across the 2^32 ms wrap: went back %d s -> as on develop (bug)' % -jump)
    elif all(3 <= x <= 7 for x in steps):
        print('the clock across the 2^32 ms wrap: kept counting -> fixed')
    else:
        print('the clock across the 2^32 ms wrap: steps %s -> unexpected (a GPS fix or a time set in between?)' % steps)
    print('the base put back: datetime_now() %d' % now())


if __name__ == '__main__':
    main()
