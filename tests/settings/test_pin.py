"""The power-on and lock PINs (src/services/security.c): the block in the data flash, what a failed write leaves,
a block from another radio or a damaged one, the keypad lock, a CPS sector write. The C test is
tests/settings/pin_test.c; the flash and the clock are fakes there."""
import pytest

from testlib.cc import CProgram

PIN = CProgram('settings_pin', sources=('tests/settings/pin_test.c', 'src/services/security.c'),
               includes=('src/services', 'src/drivers'))


@pytest.mark.parametrize('scenario', ('stored', 'blank', 'set', 'refused', 'write_fails', 'other_radio', 'bad_block',
                                      'secured', 'cps_sector'))
def test_pin(check_c, scenario):
    check_c(PIN, args=(scenario,))
