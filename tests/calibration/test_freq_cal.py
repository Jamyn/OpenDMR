"""The frequency correction (src/services/freq_cal.c): its block in the window (loaded, set, kept over a CPS sector
write) and the other station's carrier found in a recording of the USB receiver. The C test is
tests/calibration/freq_cal_test.c."""
import pytest

from testlib.cc import CProgram
from testlib.known_fault import plain, run

FREQ_CAL = CProgram(
    'freq_cal',
    sources=('tests/calibration/freq_cal_test.c', 'tests/lib/c/flash_window.c', 'tests/lib/c/scenario.c',
             'src/services/freq_cal.c'),
    includes=('tests/lib/c', 'src/services', 'src/drivers'),
)


@pytest.mark.parametrize('scenario, checks', plain(('load', 'set', 'keep', 'estimate', 'estimate_edge',
                                                    'estimate_none')))
def test_freq_cal(check_c, scenario, checks):
    run(check_c, FREQ_CAL, scenario, checks)
