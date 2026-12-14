#!/usr/bin/env python3
"""The VOX switched on 24.8 days after it was last on, on the radio without the wait. Run from the root of an OpenDMR
checkout, the radio on a channel (or VFO) with VOX on in its codeplug (CPS), dual watch off.

    python3 repro_c08_vox.py PORT ELF [--nm PATH]

**It could transmit on the fix**: once the VOX's 1 s settle is over, any sound keys it. The script switches the VOX
off again about 0.5 s after switching it on, inside the settle, and sets the channel's lowest power first. Stay
quiet near the mic anyway, and use a dummy load if unsure.

ELF: src/build/opendmr.elf of the build on the radio (RAM addresses: settings, radio_vox.c's vox_on and vox_next_ms,
vox.c's vox).

The VOX level (settings.vox_threshold) changed in RAM, a cable set change to make the radio set the channel again
(vox_setup() runs then): the VOX off; its next sample time (vox_next_ms) set to read 2^31 ms old, as 24.8 days after
it was last on; the VOX on (level 5). The settle count (10 samples of 100 ms) read 0.4 s later: develop takes no
sample (the stale time reads as ahead), the count stays 10; the fix samples at once and it counts down.
Put back at the end: the VOX level (RAM), then the channel's squelch and power (a set: the channel set again).
"""
import argparse
import os
import shutil
import subprocess
import sys
import time

sys.path.insert(0, 'tools/debug')
import dm32dbg  # noqa: E402
from radio import Radio  # noqa: E402

SETTINGS_MAGIC = 0x477B
VOX_THRESHOLD_AT = 93  # offsetof(settings_t, vox_threshold): 0 off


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

    r = Radio(a.port)
    d = dm32dbg.Radio.__new__(dm32dbg.Radio)
    d.p = r.port
    print('radio: %s' % r.request('version').replace('\n', ' '))
    if d.value_read(s['settings'], 4) != SETTINGS_MAGIC:
        sys.exit('the ELF is not the build on the radio (settings not found at its address): nothing done')
    if r.state('dual').get('dual') == 'on':
        sys.exit('the dual watch is on: turn it off (quick menu) and run again; nothing done')
    r.home()
    use = dict(w.split('=', 1) for w in r.state('channel').get('use', '').split() if '=' in w)
    sql, power = int(use['sql']), int(use['power'])
    other_sql = 21 if sql != 21 else 20
    level_at = s['settings'] + VOX_THRESHOLD_AT
    level = d.value_read(level_at, 1)

    def vox_level(value, sql_now):
        d.value_write(level_at, 1, value)
        r.command('set sql=%d' % sql_now)  # a change of the channel: set again, vox_setup()

    try:
        r.command('set power=1')
        vox_level(0, other_sql)
        if d.value_read(s['vox_on'], 1):
            sys.exit('the VOX stays on with its level 0: unexpected, stopped')
        d.value_write(s['vox_next_ms'], 4, (d.value_read(s['systime_ms'], 4) + 0x7FFF0000) % 2 ** 32)
        vox_level(5, sql)
        on = d.value_read(s['vox_on'], 1)
        time.sleep(0.4)
        count = d.value_read(s['vox'], 4)  # vox.settle_samples
        vox_level(0, other_sql)  # off again inside the 1 s settle: never keyed
        if not on:
            print('the VOX did not come on: this channel has no VOX in its codeplug (CPS: the channel\'s VOX on) -> '
                  'not run')
        else:
            print('the VOX on with its last sample time 2^31 ms old: the settle count 0.4 s later %d (of 10) -> %s' %
                  (count, 'as on develop (bug): no sample taken' if count == 10 else
                   'fixed: sampling' if count < 10 else 'unexpected'))
    finally:
        d.value_write(s['vox_next_ms'], 4, d.value_read(s['systime_ms'], 4))  # develop: no longer stuck
        d.value_write(level_at, 1, level)
        r.command('set sql=%d power=%d' % (other_sql, power))
        r.command('set sql=%d power=%d' % (sql, power))
    print('put back: the VOX level %d (RAM), the squelch %d and power %d' % (level, sql, power))


if __name__ == '__main__':
    main()
