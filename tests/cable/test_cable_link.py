"""Cable link request framing (src/services/cable_link.c): a request cut short by a pause or a lost octet is refused,
never run on what an earlier request left in the buffer (#323). The C test is tests/cable/link_test.c."""
import pytest

from testlib.cc import CProgram
from testlib.known_fault import fault, run as run_known

LINK = CProgram(
    'cable_link', sources=('tests/cable/link_test.c', 'tests/lib/c/flash_window.c', 'src/services/cable_link.c',
                           'src/services/crc.c'),
    includes=('tests/lib/c', 'src/services', 'src/drivers', 'src/dmr', 'src/hal', 'src/config', 'src/ui',
              'src/graphics', 'src/ui/text', 'src/app', 'src/freertos/include', 'src/freertos/portable/CK803'),
    # clang: the CK803 port's inline asm, never run here; handle_read()'s 'R' area 5 casts an address to a pointer
    flags=('-Wno-asm-operand-widths', '-Wno-int-to-pointer-cast', '-Wno-unused-parameter'),
)

FIXED = ('whole', 'x2_pause', 'x2_data_short')
SHORT = ('x2_short', 'x1_short', 'lone_byte', 'debug_short', 'cps_short')
# what each request may reach, and what the link task does after one: the speed, the restart, the update
AREAS = ('secured', 'reads', 'raw_write', 'window_write', 'x2_oversized', 'commands', 'restart0', 'restart1',
         'update', 'speed', 'busy')


@pytest.mark.parametrize('scenario', FIXED + SHORT + AREAS)
def test_cable_link(check_c, scenario):
    check_c(LINK, args=(scenario,))


# Codex review of the #323 fix (2026-12-04): cable_link_handle_pending() reads request_length before it sets
# handling, so the stall monitor's call from the 1 ms interrupt in between runs the same request a second time
@pytest.mark.parametrize('scenario,checks', [fault(
    'monitor_reentry', 'cable_link.c cable_link_handle_pending(): the length is read before handling is set, so the '
                       'stall monitor interrupting there runs the same request again (D t answered twice)',
    'D t run once, whichever call the interrupt came at')])
def test_cable_link_monitor_reentry(check_c, scenario, checks):
    run_known(check_c, LINK, scenario, checks)


@pytest.mark.parametrize('scenario,checks', [fault(
    'cli_oversized', "cable_link.c expected_length(): a 'D' 't' stating more than the buffer is taken after its 4 "
                     "header octets and handed to the command line, not refused as an 'X' 2 of that length is (#125); "
                     "cli.c cli_command() then cuts the length to the buffer's",
    "D t stating 65535 octets: refused, the buffer not run as a line")])
def test_cable_link_oversized_line(check_c, scenario, checks):
    run_known(check_c, LINK, scenario, checks)
