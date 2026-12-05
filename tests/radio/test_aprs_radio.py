"""src/services/radio_aprs.c, the APRS beacon on the radio task's side: the C test is tests/radio/aprs_radio_test.c"""
import pytest

from testlib.cc import CProgram

APRS_RADIO = CProgram(
    'aprs_radio',
    sources=('tests/radio/aprs_radio_test.c', 'src/services/radio_aprs.c', 'src/services/radio_tx_check.c',
             'src/services/codeplug.c', 'tests/lib/c/flash_window.c', 'tests/lib/c/critical_none.c'),
    includes=('tests/lib/c', 'src/services', 'src/drivers', 'src/dmr', 'src/hal', 'src/config',
              'src/freertos/include', 'src/freertos/portable/CK803'),
    flags=('-Wno-asm-operand-widths',),
)


@pytest.mark.parametrize('scenario', ('refusals', 'requests', 'channel_changed', 'can_start', 'retune', 'frame'))
def test_aprs_radio(check_c, scenario):
    check_c(APRS_RADIO, args=(scenario,))
