"""The p25 submodule's IMBE encoder and its sync bit (tests/p25/imbe_sync_test.c): u7's least significant bit, u[87],
alternates between zero and one in the transmitter (TIA-102.BAAA-A section 4). The frame coder carries it unchanged."""
import pytest

from testlib import ROOT, need_path
from testlib.cc import CProgram
from testlib.known_fault import fault, plain, run as run_known

IMBE = ('imbe_ana.c', 'imbe_ana_tables.c', 'imbe_dec.c', 'imbe_enc.c', 'imbe_frame.c', 'imbe_parms.c',
        'imbe_tables.c')
PROG = CProgram('imbe_sync', sources=('tests/p25/imbe_sync_test.c',) + tuple('p25/c/imbe/' + f for f in IMBE),
                includes=('p25/c/imbe',), flags=('-std=c11', '-Wno-unused-function', '-fno-sanitize=shift-base'))

# va3bpf/p25-core: the fix is Jamyn/p25-core fix/imbe-sync-bit; move to fixed() when it merges
BUGS = (
    fault('sync_bit', "va3bpf/p25-core imbe_ana.c imbe_enc_frame(): u[87], the sync bit, is left 0 in every frame",
          'u7 sync bit alternates'),
)


@pytest.fixture(autouse=True)
def _p25():
    need_path(ROOT / 'p25' / 'c' / 'imbe' / 'imbe_ana.c', 'p25', 'the p25 submodule is not checked out')


@pytest.mark.parametrize('scenario,checks', plain(('frame18',)) + list(BUGS))
def test_imbe_sync(check_c, scenario, checks):
    run_known(check_c, PROG, scenario, checks)
