"""Cable link request framing (src/services/cable_link.c): a request cut short by a pause or a lost octet is refused,
never run on what an earlier request left in the buffer (#323). The C test is tests/cable/link_test.c."""
import pytest

from testlib.cc import CProgram
from testlib.known_fault import fixed, plain, run as run_known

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
         'update', 'speed', 'busy', 'monitor_mem')


FAULTS = (
    # Codex review of the #323 fix (2026-12-04): cable_link_handle_pending() reads request_length before it sets
    # handling, so the stall monitor's call from the 1 ms interrupt in between runs the same request a second time
    fixed('monitor_reentry'),
    # audit C-04: the stall monitor runs every request inside the 1 ms interrupt, flash lock, screens and settings
    fixed('monitor_mem_only'),
    fixed('cli_oversized'),
    # audit C-12 (U3-1): the same with an earlier line in the buffer (a one word line runs again); upstream's
    # cable_link.c also runs a D t cut short after 200 ms (its 'D' exemption), refused by this branch's needed_length()
    fixed('cli_stale'),
)


@pytest.mark.parametrize('scenario,checks', plain(FIXED + SHORT + AREAS) + list(FAULTS))
def test_cable_link(check_c, scenario, checks):
    run_known(check_c, LINK, scenario, checks)
