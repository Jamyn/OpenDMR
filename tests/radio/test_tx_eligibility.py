"""Transmit eligibility decisions without RF hardware."""
import pytest

from testlib.cc import CProgram
from testlib.known_fault import fault, plain, run

TX_ELIGIBILITY = CProgram(
    'tx_eligibility',
    sources=('tests/radio/tx_eligibility_test.c', 'src/services/radio_tx_check.c', 'src/services/codeplug.c',
             'tests/lib/c/flash_window.c', 'tests/lib/c/critical_none.c'),
    includes=('tests/lib/c', 'src/services', 'src/drivers', 'src/dmr', 'src/hal', 'src/config',
              'src/freertos/include', 'src/freertos/portable/CK803'),
    flags=('-Wno-asm-operand-widths',),
)


@pytest.mark.parametrize('scenario', ('refusals', 'bands'))
def test_tx_eligibility(check_c, scenario):
    check_c(TX_ELIGIBILITY, args=(scenario,))


# The radio name as the station's identity (M17, YSF, D-STAR send it as the sender)
TX_IDENTITY = CProgram(
    'tx_identity',
    sources=('tests/radio/tx_identity_test.c', 'tests/lib/c/scenario.c', 'src/services/radio_tx_check.c',
             'src/services/codeplug.c', 'tests/lib/c/flash_window.c', 'tests/lib/c/critical_none.c'),
    includes=TX_ELIGIBILITY.includes,
    flags=TX_ELIGIBILITY.flags,
)

_NO_CALLSIGN = [f'{mode}, {name}: refused' for mode in ('M17', 'YSF', 'D-STAR')
                for name in ('the name erased', 'the name empty', 'the name all spaces', 'the name punctuation only')]


@pytest.mark.parametrize('scenario, checks', plain(('id_modes',)) + [
    fault('callsign_modes', "audit C-17: radio_tx_check.c tx_check() does not look at the radio name, so M17, YSF and "
          "D-STAR transmit with an erased or blank name as the sender (M17: the broadcast address ALL)",
          *_NO_CALLSIGN),
])
def test_tx_identity(check_c, scenario, checks):
    run(check_c, TX_IDENTITY, scenario, checks)
