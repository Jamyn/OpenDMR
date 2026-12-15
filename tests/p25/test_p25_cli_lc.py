"""The p25 submodule's decoder of recordings, a PC tool (tests/p25/p25_cli_lc_test.c): it prints a talkgroup, unit and
source only for a link control that has them (TIA-102.AABF-D section 7). The radio checks this itself (p25_radio.c
lc_is_call())."""
import pytest

from testlib import ROOT, need_path
from testlib.cc import CProgram
from testlib.known_fault import fault, plain, run as run_known

IMBE = ('imbe_frame', 'imbe_parms', 'imbe_tables', 'imbe_dec')
PROG = CProgram('p25_cli_lc', sources=('tests/p25/p25_cli_lc_test.c', 'p25/c/p25/p25_frame.c', 'p25/c/p25/p25_fec.c',
                                       'p25/c/p25/p25_tsbk.c', *('p25/c/imbe/%s.c' % f for f in IMBE)),
                includes=('p25/c/test', 'p25/c/p25', 'p25/c/imbe'),
                flags=('-fno-sanitize=shift-base',))  # the decoder's: test_imbe_shifts.py has them

# va3bpf/p25-core: the fix is Jamyn/p25-core fix/cli-lc-format; move to fixed() when it merges
BUGS = (
    fault('other', "va3bpf/p25-core c/test/p25_cli.c: a link control that isn't a call, is encrypted or isn't decoded "
          "is printed as a call, with a talkgroup and a source it doesn't have",
          "messages printed with a talkgroup, unit or source they don't have, of 11: is 11, expected 0"),
)


@pytest.fixture(autouse=True)
def _p25():
    need_path(ROOT / 'p25' / 'c' / 'test' / 'p25_cli.c', 'p25', 'the p25 submodule is not checked out')


@pytest.mark.parametrize('scenario,checks', plain(('calls',)) + list(BUGS))
def test_p25_cli_lc(check_c, scenario, checks):
    run_known(check_c, PROG, scenario, checks)
