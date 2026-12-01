"""Builds tools/custom_data/test_keymap_persist.c with src/app/keymap.c, src/services/custom_data.c and
src/drivers/flash.c (gcc on the PC, the flash played by flashsim.c) and runs it: a key setting kept through a restart,
whatever the custom data area holds.

  python tools/custom_data/run.py        GCC=... to use another gcc
"""
import os
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = os.path.join(HERE, '..', '..', 'src')
GCC = os.environ.get('GCC', 'C:/msys64/ucrt64/bin/gcc.exe' if os.name == 'nt' else 'gcc')
INCLUDES = ['config', 'hal', 'drivers', 'services', 'app', 'ui', 'ui/text', 'freertos/include',
            'freertos/portable/CK803']
SOURCES = ['app/keymap.c', 'services/custom_data.c', 'services/nxdn_id.c', 'drivers/flash.c']


def main():
    exe = os.path.join(tempfile.gettempdir(), 'test_keymap_persist.exe')
    env = dict(os.environ, PATH=os.path.dirname(GCC) + os.pathsep + os.environ['PATH'])
    # keymap.c compares an int with the enum it counts through (-Wsign-compare on the PC only)
    flags = ['-O2', '-Wall', '-Wextra', '-Werror', '-Wno-sign-compare', '-I', HERE]
    subprocess.run([GCC, *flags, *(a for d in INCLUDES for a in ('-I', os.path.join(SRC, d))), '-o', exe,
                    os.path.join(HERE, 'test_keymap_persist.c'), os.path.join(HERE, 'flashsim.c'),
                    *(os.path.join(SRC, s) for s in SOURCES)], check=True, env=env)
    sys.exit(subprocess.run([exe], env=env).returncode)


if __name__ == '__main__':
    main()
