"""Transmit eligibility decisions without RF hardware."""
import pytest

from testlib.cc import CProgram
from testlib.known_fault import fault, fixed, plain, run

TX_ELIGIBILITY = CProgram(
    'tx_eligibility',
    sources=('tests/radio/tx_eligibility_test.c', 'src/services/radio_tx_check.c', 'src/services/codeplug.c',
             'tests/lib/c/flash_window.c', 'tests/lib/c/critical_none.c'),
    includes=('tests/lib/c', 'src/services', 'src/drivers', 'src/dmr', 'src/hal', 'src/config',
              'src/freertos/include', 'src/freertos/portable/CK803'),
    flags=('-Wno-asm-operand-widths',),
)


SSB_TX_OFF = ("Parked (va3bpf #512/#513 closed: by design while SSB TX is experimental). codeplug.h:81-86 codeplug_mode_can_transmit() (#481) is true for USB / LSB whatever the menu's SSB "
              "TX, and radio_tx_check() takes it: with SSB TX off (every start) a USB / LSB channel passes the check, "
              "so the transmit screen shows no refusal and the VOX keys, though radio_tx.c then sends nothing; fix on the fork's "
              "fix/ssb-tx-off branch")


@pytest.mark.parametrize('scenario, checks', plain(('refusals', 'bands', 'ssb_tx_on')) + [
    fault('ssb_tx_off', SSB_TX_OFF, 'SSB TX off: USB is receive only', 'SSB TX off: LSB is receive only'),
])
def test_tx_eligibility(check_c, scenario, checks):
    run(check_c, TX_ELIGIBILITY, scenario, checks)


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
    fixed('callsign_modes'),
])
def test_tx_identity(check_c, scenario, checks):
    run(check_c, TX_IDENTITY, scenario, checks)
