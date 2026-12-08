"""src/services/power.c: the power switch and the cut, never in a flash write (audit C-02). The C test is
tests/power/power_off_test.c; tests/power/hal.h stands in for src/hal/hal.h."""
import pytest

from testlib.cc import CProgram
from testlib.known_fault import fixed, plain, run

POWER = CProgram(
    'power',
    sources=('tests/power/power_off_test.c', 'tests/lib/c/scenario.c'),
    includes=('tests/power', 'tests/lib/c', 'src/services', 'src/drivers', 'src/hal', 'src/config'),
)

FAULTS = (
    fixed('cut_while_saving'),
    fixed('power_off_takes_flash'),
)


@pytest.mark.parametrize('scenario,checks', plain(('cut_when_stalled',)) + list(FAULTS))
def test_power(check_c, scenario, checks):
    run(check_c, POWER, scenario, checks)


# The input task's power off in a settings menu (tests/power/power_off_menu_test.c): input.c, settings.c, flash.c on
# the simulator and config_snapshot.c's saver
POWER_OFF_MENU = CProgram(
    'power_off_menu',
    sources=('tests/power/power_off_menu_test.c', 'tests/lib/c/scenario.c', 'tests/lib/c/flashsim.c',
             'src/services/settings.c', 'src/services/codeplug.c', 'src/drivers/flash.c', 'src/app/config_snapshot.c'),
    includes=('tests/lib/c', 'src/app', 'src/services', 'src/drivers', 'src/hal', 'src/config', 'src/ui', 'src/ui/text',
              'src/graphics', 'src/freertos/include', 'src/freertos/portable/CK803'),
    flags=('-Wno-type-limits',  # settings.c range checks on unsigned fields
           '-Wno-asm-operand-widths'),  # C-SKY register asm, never called on the PC
)
MENU_FAULTS = (
    fixed('menu_change_not_confirmed'),
)


@pytest.mark.parametrize('scenario,checks', plain(('change_kept', 'nothing_changed')) + list(MENU_FAULTS))
def test_power_off_menu(check_c, scenario, checks):
    run(check_c, POWER_OFF_MENU, scenario, checks)
