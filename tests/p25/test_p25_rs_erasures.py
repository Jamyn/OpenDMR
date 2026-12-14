"""The p25 submodule's receiver with words marked erased (tests/p25/p25_rs_erasures_test.c): its Reed-Solomon keeps
two checks back when symbols are missing, so at most n - k - 2 erasures (LDU1 and TDULC 10, LDU2 6, HDU 14),
fewer with unknown errors besides. Erasures that held a codeword already give a zero syndrome, and must not get past that limit:
with all of an LDU1's parity erased, a word the receiver took as right can be another source."""
import pytest

from testlib import ROOT, need_path
from testlib.cc import CProgram
from testlib.known_fault import fault, plain, run as run_known

PROG = CProgram('p25_rs_erasures', sources=('tests/p25/p25_rs_erasures_test.c', 'p25/c/p25/p25_frame.c',
                                            'p25/c/p25/p25_fec.c', 'p25/c/p25/p25_tsbk.c', 'p25/c/imbe/imbe_frame.c'),
                includes=('p25/c/p25', 'p25/c/imbe'))

# each check named with the result it gives today (1 taken as good, -1 taken as good with a wrong value), so another
# result is a failure of its own
BUGS = (
    fault('zero_syndrome', "va3bpf/p25-core p25_frame.c rs_decode(): a zero syndrome returns 0 corrections whatever "
          "the erasures, so 2 (r - ne) + ne is below the limit and the unit is taken as good (an LDU1 with all 12 "
          "parity words erased: source 1 received as 0, lc.ok set)",
          'LDU1 11 erasures that hold the codeword: refused: is 1, expected 0',
          'LDU1 12 parity erased as zeros, source word zeroed: refused: is -1, expected 0',
          'LDU2 7 erasures that hold the codeword: refused: is 1, expected 0',
          'LDU2 8 parity erased as zeros, key ID word zeroed: refused: is -1, expected 0',
          'TDULC 6 words erased that hold the codeword: refused: is 1, expected 0',
          'TDULC 6 parity words erased as zeros, source word zeroed: refused: is -1, expected 0',
          'HDU 15 erasures that hold the codeword: refused: is 1, expected 0',
          'HDU 16 parity erased as zeros, talk group word zeroed: refused: is -1, expected 0'),
)


@pytest.fixture(autouse=True)
def _p25():
    need_path(ROOT / 'p25' / 'c' / 'p25' / 'p25_frame.c', 'p25', 'the p25 submodule is not checked out')


@pytest.mark.parametrize('scenario,checks', plain(('limits',)) + list(BUGS))
def test_p25_rs_erasures(check_c, scenario, checks):
    run_known(check_c, PROG, scenario, checks)
