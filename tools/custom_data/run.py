"""Builds tools/custom_data/test_keymap_persist.c with src/app/keymap.c, src/services/custom_data.c and
src/drivers/flash.c (gcc on the PC, the flash played by flashsim.c) and runs it: a key setting kept through a restart,
whatever the custom data area holds.

  python tools/custom_data/run.py        GCC=... to use another gcc
"""
import os
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = os.path.join(HERE, '..', '..', 'src')
GCC = os.environ.get('GCC') or ('C:/msys64/ucrt64/bin/gcc.exe' if os.name == 'nt' else 'gcc')
INCLUDES = ['config', 'hal', 'drivers', 'services', 'app', 'ui', 'ui/text', 'freertos/include',
            'freertos/portable/CK803']
SOURCES = ['app/keymap.c', 'services/custom_data.c', 'services/nxdn_id.c', 'drivers/flash.c']


def main():
    out = tempfile.mkdtemp(prefix='custom_data-')  # its own folder: two runs at once do not share an executable
    exe = os.path.join(out, 'test_keymap_persist.exe')
    env = dict(os.environ)
    if os.path.dirname(GCC):  # its DLLs (MSYS2) beside it; a bare name is found on the PATH as it is
        env['PATH'] = os.path.dirname(GCC) + os.pathsep + env['PATH']
    # keymap.c compares an int with the enum it counts through (-Wsign-compare on the PC only); clang on arm64: the
    # CPU's register asm in src/hal/hal.h, never called on the PC
    flags = ['-O2', '-Wall', '-Wextra', '-Werror', '-Wno-sign-compare', '-Wno-asm-operand-widths', '-I', HERE]
    try:
        subprocess.run([GCC, *flags, *(a for d in INCLUDES for a in ('-I', os.path.join(SRC, d))), '-o', exe,
                        os.path.join(HERE, 'test_keymap_persist.c'), os.path.join(HERE, 'flashsim.c'),
                        *(os.path.join(SRC, s) for s in SOURCES)], check=True, env=env)
        code = subprocess.run([exe], env=env).returncode
    finally:
        shutil.rmtree(out, ignore_errors=True)  # Windows: a scanner may still hold the .exe
    sys.exit(code)

if __name__ == '__main__':
    main()
