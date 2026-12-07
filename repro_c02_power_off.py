#!/usr/bin/env python3
"""Power off against a flash write, on the PC: the checkout's src/services/power.c built with the GPIO pins faked and
run through a power off. Run from the root of an OpenDMR checkout (develop or the fix), no radio needed:

    python3 repro_c02_power_off.py

The C compiler: $GCC, else gcc on the PATH, else MSYS2's C:/msys64/ucrt64/bin/gcc.exe (as tests/lib/testlib/cc.py).

Checks, each with a verdict line:
1. The knob turned off and the input task's saves begun (power_off_begin(), the fix's; develop has none): the
   interrupt's forced cut must not come at 2,050 ms in the middle of them, but still before 5 s (the watchdog).
2. power_off() (the input task's cut after its saves) must take the flash lock (flash_hold(), the fix's) before it
   drops PWR_SW, so a write another task has begun ends first.
3. Control, the same on both: no saves begun (the tasks stalled), the forced cut comes at 2,050 ms.
"""
import os
import re
import shutil
import subprocess
import sys
import tempfile

HAL_STUB = r'''
/* src/hal/hal.h on the PC: its include guard, so the real one (C-SKY asm) is never read; power.c needs these two */
#ifndef DM32_HAL_H
#define DM32_HAL_H
#include <stdbool.h>
#include <stdint.h>
void gpio_output(uint32_t pin, bool level);
void watchdog_stop(void);
#endif
'''

TEST = r'''
#include <setjmp.h>
#include <stdio.h>

#include "hw.h"
#undef GPIO_EXT
#define GPIO_EXT(pin) (switch_off ? GPIO_BIT(PIN_PWR_SWCHECK) : 0u) /* PWR_SWCHECK reads 1 with the switch off */
#undef RAM_CODE
#define RAM_CODE
static bool switch_off;

#include "power.c"

static int seq, cut_at = -1, flash_at = -1, ms;
static jmp_buf cut;
static bool in_power_off;

void gpio_output(uint32_t pin, bool level)
{
    if ((pin == PIN_PWR_SW) && !level && (cut_at < 0)) {
        cut_at = seq++;
        if (in_power_off) {
            longjmp(cut, 1); /* power_off() never returns */
        }
    }
}
void watchdog_stop(void) {}
void flash_hold(void) { flash_at = seq++; } /* the fix's flash.c: the flash lock taken for good */

static void reset(void)
{
    seq = 0;
    cut_at = flash_at = -1;
    ms = 0;
    switch_off = false;
    power_check_1ms();
}

static void tick(int n)
{
    for (int i = 0; (i < n) && (cut_at < 0); i++) {
        ms++;
        power_check_1ms();
    }
}

/* one check a run: power.c's flags (the fix's saving) are never cleared, as on the radio until the cut */
int main(int argc, char **argv)
{
    int which = (argc > 1) ? argv[1][0] - '0' : 0;

    if (which == 1) { /* the switch off, the saves begun at 50 ms (input.c on the fix calls power_off_begin() first) */
        reset();
        switch_off = true;
        tick(50);
#ifdef HAVE_POWER_OFF_BEGIN
        power_off_begin();
#endif
        tick(6000);
        printf("saving=%d\n", cut_at >= 0 ? ms : -1);
    }
    if (which == 2) { /* power_off(): the flash taken before PWR_SW drops */
        reset();
        in_power_off = true;
        if (setjmp(cut) == 0) {
            power_off();
        }
        in_power_off = false;
        printf("flash_first=%d\n", (flash_at >= 0) && (flash_at < cut_at));
    }
    if (which == 3) { /* no saves begun: the forced cut */
        reset();
        switch_off = true;
        tick(6000);
        printf("stalled=%d\n", cut_at >= 0 ? ms : -1);
    }
    return 0;
}
'''


def compiler():
    path = os.environ.get('GCC') or shutil.which('gcc') or shutil.which('cc')
    if not path and os.name == 'nt' and os.path.exists('C:/msys64/ucrt64/bin/gcc.exe'):
        path = 'C:/msys64/ucrt64/bin/gcc.exe'
    if not path:
        sys.exit('no C compiler: gcc is not on the PATH and GCC is not set')
    env = dict(os.environ)
    if os.path.dirname(path):  # MSYS2's gcc needs its own directory on the PATH
        env['PATH'] = os.path.dirname(path) + os.pathsep + env.get('PATH', '')
    return path, env


def verdict(name, seen, bug, fixed):
    print('%s: %s -> %s' % (name, seen, 'as on develop (bug)' if bug else 'fixed' if fixed else 'unexpected'))


def main():
    if not os.path.exists('src/services/power.c'):
        sys.exit('run from the root of an OpenDMR checkout')
    has_begin = 'power_off_begin' in open('src/services/power.h').read()
    gcc, env = compiler()
    tmp = tempfile.mkdtemp(prefix='repro-c02-')
    try:
        with open(os.path.join(tmp, 'hal.h'), 'w') as f:
            f.write(HAL_STUB)
        with open(os.path.join(tmp, 'power_test.c'), 'w') as f:
            f.write(TEST)
        exe = os.path.join(tmp, 'power_test' + ('.exe' if os.name == 'nt' else ''))
        cmd = [gcc, '-O1', '-w', '-I', tmp] + [a for d in ('services', 'drivers', 'hal', 'config')
                                                for a in ('-I', os.path.join('src', d))]
        cmd += ['-DHAVE_POWER_OFF_BEGIN'] if has_begin else []
        cmd += ['-o', exe, os.path.join(tmp, 'power_test.c')]
        b = subprocess.run(cmd, capture_output=True, text=True, env=env)
        if b.returncode:
            sys.exit('the test did not build:\n' + b.stdout + b.stderr)
        out = ''.join(subprocess.run([exe, n], capture_output=True, text=True, env=env, timeout=60).stdout
                      for n in '123')
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    v = {k: int(n) for k, n in re.findall(r'(\w+)=(-?\d+)', out)}

    print('power_off_begin() in power.h: %s' % ('yes (the fix)' if has_begin else 'no (develop)'))
    called = re.search(r'power_off_begin\(\);\s*\n\s*settings_save_if_changed', open('src/services/input.c').read())
    print('input.c calls it before its saves: %s' % ('yes' if called else 'no'))
    s = v['saving']
    verdict('the knob off, the saves begun at 50 ms: the forced cut',
            'at %d ms' % s if s >= 0 else 'never (in 6 s)', bug=s == 2050, fixed=2050 < s <= 5000)
    verdict('power_off(): the flash lock taken before PWR_SW drops', 'yes' if v['flash_first'] else 'no',
            bug=not v['flash_first'], fixed=bool(v['flash_first']))
    st = v['stalled']
    print('control, no saves begun (the tasks stalled): the forced cut at %d ms -> %s' %
          (st, 'right on both builds' if st == 2050 else 'unexpected'))


if __name__ == '__main__':
    main()
