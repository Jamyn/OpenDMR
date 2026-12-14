#!/usr/bin/env python3
"""DMR repeater mode: a burst's time after 9.32 h of receive (afrx_sample_us()), and a transmission planned far ahead
(p25_phy_tx_begin_at()). Run from the root of an OpenDMR checkout, the radio on the VFO or channel screen:

    python3 repro_c01_burst_time.py PORT ELF [--tx] [--freq MHZ] [--nm PATH]

ELF: src/build/opendmr.elf of the build on the radio (the checks call firmware functions by their addresses).

1. The VFO / channel shown set to DMR (the software DMR receiver runs on any DMR channel). The receiver's sample
   counter (clk_samples) is set over the cable to 0 h, 9.32 h and 18.64 h of receive; each time afrx_sample_us() is
   asked for the time of a sample 2 ms old and compared with the CPU's clock. A few ms old is right; +805 s (13.4
   minutes ahead) is the bug. The counter is put back to 0 h at the end.
2. Only with --tx. **It transmits** on develop: FM, 446.000 MHz (--freq), low power, about 1 s; use a dummy load.
   p25_phy_tx_begin_at() is asked for a start 1 s ahead: develop keys and waits for it, the fix refuses before keying.

The shown VFO or channel's frequencies and mode are put back at the end (the cable's set: not saved).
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

WRAP = 2 ** 28  # samples: 2^32 in Q4, 9.32 h at 8 kHz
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


def signed(v):
    return v - 2 ** 32 if v & 0x80000000 else v


def channel_words(r):
    """the set words that put back the shown VFO / channel's frequencies, mode and the mode's value"""
    s = r.state('channel')
    mode, _, rest = s['on_mode'].partition(' ')
    words = ['rx=' + s['on_rx'], 'tx=' + s['on_tx'], 'mode=' + mode]
    if mode == 'P25':
        words.append('nac=' + rest.split()[-1])  # "NAC 293"
    else:
        words += rest.split()  # cc=1, ran=1, can=0, dgid=0, rx_tone=.. tx_tone=..
    return 'set ' + ' '.join(words)


def verdict(name, seen, bug, fixed):
    print('%s: %s -> %s' % (name, seen, 'as on develop (bug)' if bug else 'fixed' if fixed else 'unexpected'))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('port')
    ap.add_argument('elf')
    ap.add_argument('--tx', action='store_true', help='also run check 2 (transmits on develop: dummy load)')
    ap.add_argument('--freq', type=float, default=446.0, help='check 2: FM frequency in MHz (default 446.000)')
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
    restore = channel_words(r)
    scratch = s['dmr_soft_rmo_stats']  # a debug counter, its value put back: afrx_sample_us()'s result
    scratch_was = d.value_read(scratch, 4)
    try:
        r.command('set mode=DMR cc=1')
        time.sleep(3)
        for hours, preset in ((9.32, WRAP + 0x1000), (18.64, 2 * WRAP + 0x1000), (0.0, 0x1000)):
            d.value_write(s['clk_samples'], 4, preset)
            time.sleep(4)  # the receiver's clock of the recording halves settles on the new count
            samples = d.value_read(s['clk_samples'], 4)
            at = ((samples - 16) << 4) & 0xFFFFFFFF  # 16 samples (2 ms) before the newest, Q4
            now = d.call(s['systime_get_us'], [])
            ok = d.call(s['afrx_sample_us'], [at, scratch])
            if not ok:
                print('counter at %.2f h: afrx_sample_us() not ready (the DMR receiver not running?)' % hours)
                continue
            ahead = signed((d.value_read(scratch, 4) - now) & 0xFFFFFFFF) / 1e6
            name = 'counter at %5.2f h: a sample 2 ms old' % hours
            seen = 'reads %+.3f s from now' % ahead
            if hours == 0:  # before the wrap: the same on develop and the fix
                print('%s: %s -> %s' % (name, seen, 'control, right on both builds' if -0.1 < ahead < 0.01
                                          else 'unexpected'))
            else:
                verdict(name, seen, bug=ahead > 100, fixed=-0.1 < ahead < 0.01)
    finally:
        d.value_write(scratch, 4, scratch_was)
        r.command(restore)

    if not a.tx:
        print('p25_phy_tx_begin_at() 1 s ahead: not run (add --tx; it transmits on develop)')
        return
    try:
        units = int(round(a.freq * 100000))
        r.command('set mode=FM rx=%d tx=%d' % (units, units))
        time.sleep(2)
        now = d.call(s['systime_get_us'], [])
        t0 = time.time()
        begun = signed(d.call(s['p25_phy_tx_begin_at'], [1, (now + 1000000) & 0xFFFFFFFF]))
        took = time.time() - t0
        if begun == 0:
            d.call(s['p25_phy_tx_end'], [])
        verdict('FM %.3f MHz, low power: p25_phy_tx_begin_at() 1 s ahead' % a.freq,
                'returned %d after %.2f s, %s' % (begun, took, 'keyed, then ended' if begun == 0 else 'not keyed'),
                bug=begun == 0 and took > 0.8, fixed=begun == -1 and took < 0.3)
    finally:
        r.command(restore)


if __name__ == '__main__':
    main()
