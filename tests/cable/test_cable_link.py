"""Cable link request framing (src/services/cable_link.c): a request cut short by a pause or a lost octet is refused,
never run on what an earlier request left in the buffer (#323). The C test is tests/cable/link_test.c."""
import pytest

from testlib.cc import CProgram

LINK = CProgram(
    'cable_link', sources=('tests/cable/link_test.c', 'src/services/cable_link.c', 'src/services/crc.c'),
    includes=('src/services', 'src/drivers', 'src/dmr', 'src/hal', 'src/config', 'src/ui', 'src/graphics',
              'src/ui/text', 'src/app', 'src/freertos/include', 'src/freertos/portable/CK803'),
    # clang: the CK803 port's inline asm, never run here; handle_read()'s 'R' area 5 casts an address to a pointer
    flags=('-Wno-asm-operand-widths', '-Wno-int-to-pointer-cast', '-Wno-unused-parameter'),
)

FIXED = ('whole', 'x2_pause', 'x2_data_short')
SHORT = ('x2_short', 'x1_short', 'lone_byte', 'debug_short', 'cps_short')


@pytest.mark.parametrize('scenario', FIXED + SHORT)
def test_cable_link(check_c, scenario):
    check_c(LINK, args=(scenario,))
