"""Transmit eligibility decisions without RF hardware."""
import sys

import pytest

from testlib.cc import CProgram

TX_ELIGIBILITY = CProgram(
    'tx_eligibility',
    sources=('tests/radio/tx_eligibility_test.c', 'src/services/radio_tx.c', 'src/services/codeplug.c'),
    includes=('src/services', 'src/drivers', 'src/dmr', 'src/hal', 'src/config',
              'src/freertos/include', 'src/freertos/portable/CK803'),
    # Drop the hardware backends at link time. AddressSanitizer registers their static backend tables and
    # keeps them alive, so disable it for this harness only. UndefinedBehaviorSanitizer still runs when available.
    flags=('-ffunction-sections', '-fdata-sections', '-fno-sanitize=address', '-Wno-asm-operand-widths',
           '-Wl,-dead_strip' if sys.platform == 'darwin' else '-Wl,--gc-sections'),
)


@pytest.mark.parametrize('scenario', ('refusals', 'bands'))
def test_tx_eligibility(check_c, scenario):
    check_c(TX_ELIGIBILITY, args=(scenario,))
