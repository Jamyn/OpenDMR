"""Factory calibration selection, backup writes and defaults at startup."""
import pytest

from testlib.cc import CProgram
from testlib.known_fault import fault, plain, run

FACTORY_CAL = CProgram(
    'factory_cal',
    sources=('tests/calibration/factory_test.c', 'tests/lib/c/flashsim.c', 'src/services/factory_cal.c',
             'src/drivers/flash.c'),
    includes=('tests/lib/c', 'src/services', 'src/drivers', 'src/config', 'src/hal',
              'src/freertos/include', 'src/freertos/portable/CK803'),
    flags=('-Wno-asm-operand-widths',),
)


FAULTS = (
    fault('deviation_erased', "factory_cal.c factory_cal_fm_deviation(): only point 0's byte is checked for 'never "
                              "written' (0xFF, 0); with points 2 and 4's erased the 0xFF is read as a deviation of 255 "
                              "and added to the FD6818's register 0x40 (trx_fm_tx_cal()): FM transmitted over-deviated "
                              "(the stock firmware's reading, which it follows, does the same)",
          'UHF points 2 and 4 erased, at point 2', 'UHF points 2 and 4 erased, half way to point 2'),
)


@pytest.mark.parametrize('scenario, checks', plain(('factory', 'defaults', 'timeout', 'deviation')) + list(FAULTS))
def test_factory_cal(check_c, scenario, checks):
    run(check_c, FACTORY_CAL, scenario, checks)
