"""src/services/nxdn_core.c's NXDN48 transmit against nxdn/py/tx.py and TS 1-A: nxdn/c/test_tx.c is built here like
every other C test (warnings, sanitizers, coverage), then nxdn/c/check_tx.py --exe runs it and does the checking"""
import subprocess
import sys

import pytest

from testlib import ROOT, need_module
from testlib.cc import BuildError, CProgram, build_c

TEST_TX = CProgram('nxdn_test_tx', sources=('nxdn/c/test_tx.c', 'src/services/nxdn_core.c', 'src/services/fsk4.c'),
                   includes=('src/services',),
                   # src/services/nxdn_core.c:192 shifts a negative correlation left: defined by GCC, which builds the
                   # firmware (see tests/nxdn/test_loopback.py)
                   flags=('-fno-sanitize=shift-base',))


def test_nxdn_tx(compiler, tmp_path):
    need_module('numpy')
    try:
        exe = build_c(compiler, TEST_TX, tmp_path)
    except BuildError as e:
        pytest.fail('nxdn/c/test_tx.c did not build:\n%s' % e.output, pytrace=False)
    try:
        r = subprocess.run([sys.executable, '-B', str(ROOT / 'nxdn' / 'c' / 'check_tx.py'), '--exe', str(exe)],
                           cwd=str(ROOT), env=compiler.env, capture_output=True, text=True, errors='replace',
                           timeout=300)
    except subprocess.TimeoutExpired:
        pytest.fail('nxdn/c/check_tx.py did not finish in 300 s', pytrace=False)
    if r.returncode:
        pytest.fail('nxdn/c/check_tx.py exit %d\n%s' % (r.returncode, (r.stdout + r.stderr).strip()), pytrace=False)
