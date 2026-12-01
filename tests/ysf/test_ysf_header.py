"""YSF header framing, FICH error correction, loss and reacquisition."""
import pytest

from testlib import ROOT, need_path
from testlib.cc import CProgram

HEADER = CProgram(
    'ysf_header',
    sources=('tests/ysf/header_test.c', 'src/services/ysf_core.c', 'src/services/crc.c',
             'vocoder/c/ambe/ambe_frame.c', 'vocoder/c/ambe/ambe_tables.c',
             'p25/c/p25/p25_fec.c', 'p25/c/imbe/imbe_frame.c'),
    includes=('src/services', 'vocoder/c/ambe', 'p25/c/p25', 'p25/c/imbe'),
)


@pytest.fixture(autouse=True, scope='module')
def submodules_checked_out():
    need_path(ROOT / 'p25/c/p25/p25_fec.c', 'p25', 'the p25 submodule is not checked out')
    need_path(ROOT / 'vocoder/c/ambe/ambe_frame.c', 'vocoder', 'the vocoder submodule is not checked out')


@pytest.mark.parametrize('scenario', ('vector', 'single-bit', 'recovery'))
def test_ysf_header(check_c, scenario):
    check_c(HEADER, args=(scenario,))
