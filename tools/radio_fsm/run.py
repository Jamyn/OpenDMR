"""Builds tools/radio_fsm/test_fsm.c with src/services/radio_fsm.c (gcc on the PC) and runs it: every state of the
radio task's state machine against every event, then sequences.

  python tools/radio_fsm/run.py          GCC=... to use another gcc (default: MSYS2's on Windows, gcc elsewhere)
"""
import os
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = os.path.join(HERE, '..', '..', 'src', 'services')
GCC = os.environ.get('GCC') or ('C:/msys64/ucrt64/bin/gcc.exe' if os.name == 'nt' else 'gcc')


def main():
    out = tempfile.mkdtemp(prefix='radio_fsm-')  # its own folder: two runs at once do not share an executable
    exe = os.path.join(out, 'test_fsm.exe')
    env = dict(os.environ)
    if os.path.dirname(GCC):  # its DLLs (MSYS2) beside it; a bare name is found on the PATH as it is
        env['PATH'] = os.path.dirname(GCC) + os.pathsep + env['PATH']
    try:
        subprocess.run([GCC, '-O2', '-Wall', '-Wextra', '-Werror',
                        '-Wno-missing-field-initializers',  # clang: test_fsm.c:108
                        '-Wno-deprecated-declarations',  # macOS's headers mark the sprintf in test_fsm.c:42
                        '-I', SRC, '-o', exe, os.path.join(HERE, 'test_fsm.c'), os.path.join(SRC, 'radio_fsm.c')],
                       check=True, env=env)
        code = subprocess.run([exe], env=env).returncode
    finally:
        shutil.rmtree(out, ignore_errors=True)  # Windows: a scanner may still hold the .exe
    sys.exit(code)

if __name__ == '__main__':
    main()
