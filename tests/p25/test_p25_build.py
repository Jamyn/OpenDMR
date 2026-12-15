"""The p25 submodule's call builder, a PC tool (tests/p25/p25_build_test.c): the voice frames it pads the last LDU pair
with keep the IMBE sync bit alternating (TIA-102.BAAA-B section 3). The firmware pads with encoded silence instead."""
import pytest

from testlib import ROOT, need_path
from testlib.cc import CProgram
from testlib.known_fault import fault, plain, run as run_known

PROG = CProgram('p25_build', sources=('tests/p25/p25_build_test.c', 'p25/c/p25/p25_frame.c', 'p25/c/p25/p25_fec.c',
                                      'p25/c/p25/p25_tsbk.c', 'p25/c/imbe/imbe_frame.c'),
                includes=('p25/c/test', 'p25/c/p25', 'p25/c/imbe'))

# va3bpf/p25-core: the fix is Jamyn/p25-core fix/build-padding-sync; move to fixed() when it merges
BUGS = (
    fault('sync', "va3bpf/p25-core c/test/p25_build.c: the padding repeats the last frame with its sync bit, so the "
          "bit stops alternating in every padded call",
          'calls whose sync bit stops alternating, of 73: is 69, expected 0'),
)


@pytest.fixture(autouse=True)
def _p25():
    need_path(ROOT / 'p25' / 'c' / 'test' / 'p25_build.c', 'p25', 'the p25 submodule is not checked out')


@pytest.mark.parametrize('scenario,checks', plain(('rest',)) + list(BUGS))
def test_p25_build(check_c, scenario, checks):
    run_known(check_c, PROG, scenario, checks)
