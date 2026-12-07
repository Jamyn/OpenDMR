"""src/services/power.c: the power switch and the cut, never in a flash write (audit C-02). The C test is
tests/power/power_off_test.c; tests/power/hal.h stands in for src/hal/hal.h."""
import pytest

from testlib.cc import CProgram
from testlib.known_fault import fault, plain, run

POWER = CProgram(
    'power',
    sources=('tests/power/power_off_test.c', 'tests/lib/c/scenario.c'),
    includes=('tests/power', 'tests/lib/c', 'src/services', 'src/drivers', 'src/hal', 'src/config'),
)

FAULTS = (
    fault('cut_while_saving', "power.c power_check_1ms(): the forced cut at 2050 ms comes whatever the input task is "
          "saving: a cut after an erase of sector 0x6000 loses the settings, the PIN block, the options and the last "
          "channels (audit C-02)", 'not cut at 2050 ms while saving'),
    fault('power_off_takes_flash', "power.c power_off(): the power cut without the flash lock: another task's write "
          "(a settings save from the UI) cut between its erase and its programs (audit C-02)",
          'the flash taken before the cut'),
)


@pytest.mark.parametrize('scenario,checks', plain(('cut_when_stalled',)) + list(FAULTS))
def test_power(check_c, scenario, checks):
    run(check_c, POWER, scenario, checks)
