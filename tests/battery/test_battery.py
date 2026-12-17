"""The battery percentage (src/services/battery.c): while running the same as after a restart, steady on a steady
battery, the low battery warning at 6.7 V, unmoved by a transmission. The C test is tests/battery/battery_test.c."""
import pytest

from testlib.cc import CProgram
from testlib.known_fault import fault, plain, run

BATTERY = CProgram(
    'battery',
    sources=('tests/battery/battery_test.c', 'tests/lib/c/scenario.c'),
    includes=('tests/battery', 'tests/lib/c', 'src/services', 'src/drivers', 'src/hal', 'src/config', 'src/freertos/include',
              'src/freertos/portable/CK803'),
    flags=('-Wno-asm-operand-widths',),  # C-SKY register asm, never called on the PC
)

WHY = 'battery.c compares the average with the reading in whole 0.1 V steps (#588)'


@pytest.mark.parametrize('scenario,checks', plain(('charging', 'transmit')) + [
    fault('draining', WHY, 'running and restarted within 1 % while draining'),
    fault('steady', WHY, 'at most one change an hour'),
    fault('low_warning', WHY, 'warning at 6.70 V'),
])
def test_battery(check_c, scenario, checks):
    run(check_c, BATTERY, scenario, checks)
