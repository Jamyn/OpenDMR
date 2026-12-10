"""Factory calibration selection, backup writes and defaults at startup."""
import pytest

from testlib.cc import CProgram
from testlib.known_fault import fixed, plain, run

FACTORY_CAL = CProgram(
    'factory_cal',
    sources=('tests/calibration/factory_test.c', 'tests/lib/c/flashsim.c', 'src/services/factory_cal.c',
             'src/drivers/flash.c'),
    includes=('tests/lib/c', 'src/services', 'src/drivers', 'src/config', 'src/hal',
              'src/freertos/include', 'src/freertos/portable/CK803'),
    flags=('-Wno-asm-operand-widths',),
)


FAULTS = (
    fixed('deviation_erased'),  # #445
)


@pytest.mark.parametrize('scenario, checks', plain(('factory', 'defaults', 'timeout', 'deviation')) + list(FAULTS))
def test_factory_cal(check_c, scenario, checks):
    run(check_c, FACTORY_CAL, scenario, checks)
