"""The codeplug (src/services/codeplug.c) over the whole flash window: zones in the 16 and 80 channel formats, channels
in every bank, new channels, the VFOs, the power of all channels, contacts, DTMF contacts, RX group lists, the last
used table. Each write may change only its own record; blank and corrupt records are read within bounds. The flash
is tests/lib/c/flash_window.c."""
import pytest

from testlib.cc import CProgram

CODEPLUG = CProgram(
    'codeplug_more',
    sources=('tests/tx_core/codeplug_more_test.c', 'tests/lib/c/flash_window.c', 'tests/lib/c/critical_none.c',
             'src/services/codeplug.c'),
    includes=('tests/lib/c', 'src/services', 'src/drivers', 'src/config', 'src/hal', 'src/freertos/include',
              'src/freertos/portable/CK803'),
    flags=('-Wno-asm-operand-widths', '-fno-inline'),  # clang: the CK803 port's inline asm, never run here
)

SCENARIOS = ('blank', 'zones16', 'zones80', 'channels', 'new_channel', 'vfo', 'power_all', 'contacts', 'lists',
             'last_used', 'misc')


@pytest.mark.parametrize('scenario', SCENARIOS)
def test_codeplug_more(check_c, scenario):
    check_c(CODEPLUG, args=(scenario,))
