"""src/services/radio_aprs.c, the APRS beacon on the radio task's side: the C test is tests/radio/aprs_radio_test.c"""
import pytest

from testlib.cc import CProgram
from testlib.known_fault import fault, plain, run as run_known

APRS_RADIO = CProgram(
    'aprs_radio',
    sources=('tests/radio/aprs_radio_test.c', 'src/services/radio_aprs.c', 'src/services/radio_tx_check.c',
             'src/services/codeplug.c', 'tests/lib/c/flash_window.c', 'tests/lib/c/critical_none.c'),
    includes=('tests/lib/c', 'src/services', 'src/drivers', 'src/dmr', 'src/hal', 'src/config',
              'src/freertos/include', 'src/freertos/portable/CK803'),
    flags=('-Wno-asm-operand-widths',),
)


APRS_RADIOS = ('refusals', 'requests', 'channel_changed', 'can_start', 'retune', 'frame')
APRS_RADIO_BUGS = (
    fault('frame_blocks', 'C-14: the AFSK frame busy waits each bit at the radio task\'s priority: at 300 baud the '
          'input task and the UI get no CPU for the whole frame (2 s and more: the stall monitor)',
          '300 baud, 2048 bits: busy less than an input pass (10 ms) at a time'),
)


@pytest.mark.parametrize('scenario,checks', plain(APRS_RADIOS) + list(APRS_RADIO_BUGS))
def test_aprs_radio(check_c, scenario, checks):
    run_known(check_c, APRS_RADIO, scenario, checks)
