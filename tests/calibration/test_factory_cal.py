"""Factory calibration selection, backup writes and defaults at startup."""
import pytest

from testlib.cc import CProgram

FACTORY_CAL = CProgram(
    'factory_cal',
    sources=('tests/calibration/factory_test.c', 'tools/custom_data/flashsim.c', 'src/services/factory_cal.c',
             'src/drivers/flash.c'),
    includes=('tools/custom_data', 'src/services', 'src/drivers', 'src/config', 'src/hal',
              'src/freertos/include', 'src/freertos/portable/CK803'),
    flags=('-Wno-asm-operand-widths',),
)


@pytest.mark.parametrize('scenario', ('factory', 'defaults', 'timeout'))
def test_factory_cal(check_c, scenario):
    check_c(FACTORY_CAL, args=(scenario,))
