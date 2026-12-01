"""Transmit eligibility decisions without RF hardware."""
import pytest

from testlib.cc import CProgram

TX_ELIGIBILITY = CProgram(
    'tx_eligibility',
    sources=('tests/radio/tx_eligibility_test.c', 'src/services/radio_tx_check.c', 'src/services/codeplug.c',
             'tests/codeplug/flash_stub.c'),
    includes=('tests/codeplug', 'src/services', 'src/drivers', 'src/dmr', 'src/hal', 'src/config',
              'src/freertos/include', 'src/freertos/portable/CK803'),
    flags=('-Wno-asm-operand-widths',),
)


@pytest.mark.parametrize('scenario', ('refusals', 'bands'))
def test_tx_eligibility(check_c, scenario):
    check_c(TX_ELIGIBILITY, args=(scenario,))
