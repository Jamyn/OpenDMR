#!/usr/bin/env python3
"""The FM squelch after 24.8 days on one channel, on the radio without the wait. Run from the root of an OpenDMR
checkout, the radio on the VFO or channel screen, Eco Level off (General options), dual watch off. No transmission
and no second radio: the squelch is opened on the noise. Turn the volume down: the speaker hisses for a moment.

    python3 repro_c08_squelch.py PORT ELF [--nm PATH]

ELF: src/build/opendmr.elf of the build on the radio (RAM addresses: settings, radio_rx.c's settled_at, xTickCount).

The shown VFO / channel set to FM with the band's default squelch (sql=0), the default changed in RAM: 21 (shut on
noise) or 1 (open over any noise), so the squelch level changes without a retune.
1. Control: the default 1, the speaker opens on the noise (state radio receiving=1) on both builds; then 21, shut.
2. The settle deadline (settled_at) set in RAM to read 2^31 ticks old, as after 24.8 days on the channel, then the
   default 1 again: develop's signed compare reads the deadline as still ahead and the squelch stays shut; the fix
   compares it only while settling, and the squelch opens.
Put back at the end: the band defaults in RAM, then the VFO / channel (a retune: also develop's stuck deadline).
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
SQUELCH_DEFAULTS_AT = 98  # offsetof(settings_t, squelch_defaults[3]): VHF, 220 MHz, UHF
ECO_LEVEL_AT = 101  # offsetof(settings_t, eco_level)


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


def channel_words(r):
    """the set words that put back the shown VFO / channel's frequencies, mode, the mode's value and squelch"""
    s = r.state('channel')
    mode, _, rest = s['on_mode'].partition(' ')
    words = ['rx=' + s['on_rx'], 'tx=' + s['on_tx'], 'mode=' + mode]
    words += ['nac=' + rest.split()[-1]] if mode == 'P25' else rest.split()
    words += [w for w in s.get('use', '').split() if w.startswith('sql=')]
    return 'set ' + ' '.join(words)


def receiving(r, wait=1.0):
    time.sleep(wait)
    return r.state('radio').get('receiving') == '1'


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
    eco = d.value_read(s['settings'] + ECO_LEVEL_AT, 1)
    if eco != 0:
        sys.exit('Eco Level is %d: set it to off (General options) and run again; its wake resets the deadline and '
                 'hides the bug; nothing done' % eco)
    if r.state('dual').get('dual') == 'on':
        sys.exit('the dual watch is on: turn it off (quick menu) and run again; nothing done')
    r.home()
    restore = channel_words(r)
    defaults = d.mem_read(s['settings'] + SQUELCH_DEFAULTS_AT, 3)

    def band_default(level):
        d.mem_write_bytes(s['settings'] + SQUELCH_DEFAULTS_AT, bytes([level] * 3))

    try:
        band_default(21)
        r.command('set mode=FM rx_tone=none sql=0')  # a retune: settled 20 ms later
        time.sleep(0.5)
        band_default(1)
        opened = receiving(r)
        band_default(21)
        shut = not receiving(r)
        print('control, the squelch level fully open then 21 (no retune): opened %s, shut again %s -> %s' %
              ('yes' if opened else 'no', 'yes' if shut else 'no',
               'right on both builds' if opened and shut else 'unexpected, not going on'))
        if opened and shut:
            tick = d.value_read(s['xTickCount'], 4)
            d.value_write(s['settled_at'], 4, (tick + 0x7FFF0000) % 2 ** 32)  # as 2^31 + 64 k ticks old
            band_default(1)
            opened = receiving(r)
            print('the settle deadline 2^31 ticks old (24.8 days on the channel), the level fully open: the squelch %s'
                  ' -> %s' % ('opened' if opened else 'stayed shut',
                              'fixed' if opened else 'as on develop (bug)'))
    finally:
        d.mem_write_bytes(s['settings'] + SQUELCH_DEFAULTS_AT, defaults)
        r.command('set sql=21' if 'sql=21' not in restore else 'set sql=20')  # a change: a retune whatever it was
        r.command(restore)
    print('put back: the band squelch defaults (RAM) and the VFO / channel; receiving=%s' %
          r.state('radio').get('receiving'))


if __name__ == '__main__':
    main()
