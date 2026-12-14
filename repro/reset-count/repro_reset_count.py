#!/usr/bin/env python3
"""`state reset` after a firmware update over the cable: develop (base) against the fix. Run from the checkout root.

The update program restarts the radio with the watchdog, so the RAM is kept, and .noinit (the reset count) follows
.bss, so it moves between builds: the new image reads the old image's words. Whether develop then shows a bad count
depends on the image before it and what it left in RAM, so the --plant run makes it deterministic: every .noinit word
of the running image set to ~0, 0, ~0, ... with `mem set`, then `reboot`.

Build develop and this branch (`make` in src/), copy each build/opendmr.bin and build/opendmr.elf, then:

  python3 repro_reset_count.py --port COM22 --base base.bin base.elf --fix fix.bin fix.elf --plant
  python3 repro_reset_count.py --port COM22 --base base.bin base.elf --fix fix.bin fix.elf --release opendmr-0.12.2.bin

Expected with --plant: base reads reset=software watchdog_resets=4294967295 (the count from the planted words;
software from the reboot), the fix reads reset=power_on watchdog_resets=0. The update runs print what each image
read; the fix must read power_on 0 after every update whose layout differs. The radio is left on the fix.
The ELFs' nm is $CROSS + nm (default csky-elfabiv2-, as src/Makefile).
"""
import argparse
import os
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))  # the checkout root (this file is in repro/reset-count/)
TOOLS = os.path.join(HERE, 'tools', 'debug')
NOINIT = ('restart_mark', 'reset_count', 'reset_record')  # src/services/systime.c, the .noinit objects
START_S = 4.0  # after fw_update.py returns (the firmware answers), before reading: the start done
POWER_ON = ('power_on', '0')

sys.path.insert(0, TOOLS)
from radio import Radio  # noqa: E402


def log(text):
    print(text, flush=True)


def flash(port, image):
    cmd = [sys.executable, os.path.join(TOOLS, 'fw_update.py'), '--port', port, image]
    log('$ ' + ' '.join(cmd))
    subprocess.run(cmd, check=True)
    time.sleep(START_S)


def read(port, label, expect=None):
    r = Radio(port)
    try:
        version = r.request('version').strip().replace('\n', ' ')
        state = r.state('reset')
    finally:
        r.close()
    got = (state.get('reset'), state.get('watchdog_resets'))
    verdict = ''
    if expect is not None:
        verdict = '  OK' if got == expect else '  UNEXPECTED (expected reset=%s watchdog_resets=%s)' % expect
    log('%-20s reset=%s watchdog_resets=%s reset_record=%s [%s]%s' % (
        label, got[0], got[1], state.get('reset_record'), version, verdict))
    return got


def noinit_words(elf):
    """(address, size) of each .noinit object, from the image's own ELF"""
    nm = os.environ.get('CROSS', 'csky-elfabiv2-') + 'nm'
    out = subprocess.run([nm, '-S', elf], capture_output=True, text=True, check=True).stdout
    found = {}
    for line in out.splitlines():
        parts = line.split()
        if len(parts) == 4 and parts[3] in NOINIT:
            found[parts[3]] = (int(parts[0], 16), int(parts[1], 16))
    missing = set(NOINIT) - set(found)
    if missing:
        sys.exit('%s: no %s' % (elf, ', '.join(sorted(missing))))
    return [found[n] for n in NOINIT]


def plant(port, elf):
    """Every .noinit word of the running image set to ~0, 0, ~0, ... then a reboot"""
    r = Radio(port)
    try:
        for address, size in noinit_words(elf):
            for i in range(size // 4):
                value = 0xFFFFFFFF if i % 2 == 0 else 0
                reply = r.request('mem set 0x%x 4 0x%x' % (address + 4 * i, value)).strip()
                if reply != 'value=0x%x' % value:
                    sys.exit('mem set 0x%x: %s' % (address + 4 * i, reply))
        r.port.write(b'Dt' + bytes((0, 6)) + b'reboot')  # no reply: the radio restarts
    finally:
        r.close()
    time.sleep(START_S + 4)


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('--port', default='/dev/ttyUSB0')
    ap.add_argument('--base', nargs=2, required=True, metavar=('BIN', 'ELF'), help='develop')
    ap.add_argument('--fix', nargs=2, required=True, metavar=('BIN', 'ELF'), help='this branch')
    ap.add_argument('--release', metavar='BIN', help='an official release: also release -> base, release -> fix')
    ap.add_argument('--plant', action='store_true', help='also the planted .noinit runs (mem set, reboot)')
    args = ap.parse_args()
    for path in args.base + args.fix + ([args.release] if args.release else []):
        if not os.path.exists(path):
            sys.exit('missing: %s' % path)
    for elf in (args.base[1], args.fix[1]):
        noinit_words(elf)  # both ELFs readable before the radio is touched

    base, fix = args.base[0], args.fix[0]
    log('--- updates')
    if args.release:
        flash(args.port, args.release)
        flash(args.port, base)
        read(args.port, 'release -> base')
    else:
        flash(args.port, base)
    flash(args.port, fix)
    read(args.port, 'base -> fix', POWER_ON)
    flash(args.port, base)
    read(args.port, 'fix -> base')
    flash(args.port, base)
    read(args.port, 'base -> base')  # the same image: no sector written, still restarted
    if args.release:
        flash(args.port, args.release)
        flash(args.port, fix)
        read(args.port, 'release -> fix', POWER_ON)

    if args.plant:
        log("--- planted: another image's words in .noinit, then reboot")
        flash(args.port, base)
        plant(args.port, args.base[1])
        read(args.port, 'base, planted', ('software', '4294967295'))
        flash(args.port, fix)
        plant(args.port, args.fix[1])
        read(args.port, 'fix, planted', POWER_ON)
    elif not args.release:
        flash(args.port, fix)
    log('the radio is left on the fix')


if __name__ == '__main__':
    main()
