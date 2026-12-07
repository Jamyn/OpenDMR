#!/usr/bin/env python3
"""A stalled radio and the cable: what the stall monitor (the 1 ms timer interrupt) answers. Run from the root of an
OpenDMR checkout, the radio on and idle. No transmission, nothing written to the flash.

    python3 repro_c04_stalled_cable.py PORT ELF [--nm PATH]

ELF: src/build/opendmr.elf of the build on the radio (RAM addresses; cable_link.c's task_handle by objdump -t, the
objdump next to nm).

The stall made over the cable, RAM only: the watchdog held (systime_watchdog_hold), the FreeRTOS tick masked in the
interrupt controller, so the monitor sees no tick for 2 s and starts answering; then the cable task no longer woken
(cable_link.c task_handle = 0), so only the monitor can answer. In each state a CPS read (dm32dbg.py's info, an 'R'
request) and "mem get". develop serves the CPS read from the interrupt (it takes the flash mutex there); the fix
answers only the mem lines from the interrupt. Everything is put back at the end (the mem lines the monitor still
serves on both builds), and checked with a last CPS read.
"""
import argparse
import os
import shutil
import subprocess
import sys
import time

sys.path.insert(0, 'tools/debug')
import dm32dbg  # noqa: E402

PIC_MASK = 0x17000008  # the interrupt controller's mask; bit 1: the CORET tick
TICK_BIT = 0x2


def nm_tool(nm=None):
    tool = nm or (dm32dbg.NM if os.path.exists(dm32dbg.NM) else None) or shutil.which('csky-elfabiv2-nm') or \
        shutil.which('csky-unknown-elf-nm')
    if not tool:
        sys.exit('no csky nm found: give --nm PATH (the firmware toolchain\'s nm)')
    return tool


def load_symbols(elf, tool):
    """name -> address (nm); a name defined twice (a static in two files) is left out"""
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


def static_of(elf, tool, source, name):
    """a static's address in one source file: objdump -t lists the file ('df *ABS*') before its symbols"""
    head, base = os.path.split(tool)
    objdump = os.path.join(head, 'objdump'.join(base.rsplit('nm', 1)))
    out = subprocess.run([objdump, '-t', elf], capture_output=True, text=True, check=True).stdout
    current = None
    for line in out.splitlines():
        if 'df *ABS*' in line:
            current = line.split()[-1]
        elif current == source and line.split()[-1:] == [name]:
            return int(line.split()[0], 16)
    sys.exit('%s not found in %s (objdump -t %s)' % (name, source, elf))


def info(d):
    t0 = time.time()
    try:
        git = d.info().get('git')
        return True, 'answered (%s) in %.2f s' % (git, time.time() - t0)
    except RuntimeError:
        return False, 'no answer after %.1f s' % (time.time() - t0)


def ms(d, s):
    try:
        return d.value_read(s['systime_ms'], 4)
    except RuntimeError:
        return None


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('port')
    ap.add_argument('elf')
    ap.add_argument('--nm', help='the firmware toolchain\'s nm, if dm32dbg.py\'s is not there')
    a = ap.parse_args()
    tool = nm_tool(a.nm)
    s = load_symbols(a.elf, tool)
    task_handle = static_of(a.elf, tool, 'cable_link.c', 'task_handle')

    d = dm32dbg.Radio(a.port)
    ok, seen = info(d)
    if not ok:
        sys.exit('no answer from the radio: nothing done')
    print('radio: %s' % seen)
    saved = d.value_read(task_handle, 4)
    if saved == 0 or d.value_read(s['systime_watchdog_hold'], 4) != 0:
        sys.exit('the ELF is not the build on the radio (cable task handle 0 or watchdog held): nothing done')
    stalls0 = d.value_read(s['systime_monitor_stalls'], 4)
    try:
        d.value_write(s['systime_watchdog_hold'], 4, 1)
        d.bits(PIC_MASK, 4, TICK_BIT, TICK_BIT)  # the tick masked: no tick for 2 s, the monitor answers from now
        time.sleep(3)
        ok, seen = info(d)
        m = ms(d, s)
        print('tick masked, the cable task still woken: CPS read %s, mem get %s -> %s' %
              (seen, 'answered' if m is not None else 'no answer',
               'control, the same on both builds' if ok and m is not None else 'unexpected'))
        d.value_write(task_handle, 4, 0)  # only the monitor answers from now
        time.sleep(3)
        m1, m2 = ms(d, s), ms(d, s)
        print('only the monitor: mem get systime_ms %s then %s -> %s' %
              (m1, m2, 'control, answered on both builds' if m1 is not None and m2 is not None else 'unexpected'))
        ok, seen = info(d)
        print('only the monitor: CPS read (info) %s -> %s' %
              (seen, 'as on develop (bug): served from the interrupt' if ok else 'fixed: refused from the interrupt'))
    finally:
        d.value_write(task_handle, 4, saved)
        d.bits(PIC_MASK, 4, TICK_BIT, 0)
        d.value_write(s['systime_watchdog_hold'], 4, 0)
    time.sleep(1)
    ok, seen = info(d)
    stalls = d.value_read(s['systime_monitor_stalls'], 4) - stalls0
    print('everything put back: CPS read %s; the monitor counted %d stall(s) -> %s' %
          (seen, stalls, 'back to normal' if ok else 'unexpected: power the radio off and on'))


if __name__ == '__main__':
    main()
