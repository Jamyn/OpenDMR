"""The p25 submodule's low speed data in an LDU (tests/p25/p25_lsd_test.c): each of its two octets goes out with the
parity of the (16,8,5) shortened cyclic code (TIA-102.BAAA-A section 5.6). OpenDMR's calls send two zeros, whose
parity is zero."""
import pytest

from testlib import ROOT, need_path
from testlib.cc import CProgram
from testlib.known_fault import fault, plain, run as run_known

PROG = CProgram('p25_lsd', sources=('tests/p25/p25_lsd_test.c', 'p25/c/p25/p25_frame.c', 'p25/c/p25/p25_fec.c',
                                    'p25/c/p25/p25_tsbk.c', 'p25/c/imbe/imbe_frame.c'),
                includes=('p25/c/p25', 'p25/c/imbe'))

# va3bpf/p25-core: the fix is Jamyn/p25-core fix/lsd-parity; move to fixed() when it merges
BUGS = (
    fault('parity', "va3bpf/p25-core p25_frame.c p25_tx_ldu(): the low speed data's parity is sent as zero, so only "
          "a zero octet (4 of 1024 words) is a codeword",
          "low speed data words that aren't codewords, of 1024: is 1020, expected 0"),
)


@pytest.fixture(autouse=True)
def _p25():
    need_path(ROOT / 'p25' / 'c' / 'p25' / 'p25_frame.c', 'p25', 'the p25 submodule is not checked out')


@pytest.mark.parametrize('scenario,checks', plain(('code', 'rest')) + list(BUGS))
def test_p25_lsd(check_c, scenario, checks):
    run_known(check_c, PROG, scenario, checks)
