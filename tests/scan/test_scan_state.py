"""Scan timing, signal handling and keypad lockouts through the production scan engine."""
import pytest

from testlib.cc import CProgram

SCAN = CProgram(
    'scan_state', sources=('tests/scan/state_test.c', 'src/app/scan.c'),
    includes=('src/app', 'src/ui', 'src/ui/text', 'src/services', 'src/graphics', 'src/dmr', 'src/drivers',
              'src/hal', 'src/config', 'src/freertos/include', 'src/freertos/portable/CK803'),
    flags=('-Wno-asm-operand-widths',),
)


@pytest.mark.parametrize('scenario', ('analog', 'digital', 'temporary', 'saved'))
def test_scan_state(check_c, scenario):
    check_c(SCAN, args=(scenario,))
