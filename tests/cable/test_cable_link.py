"""Cable link request framing (src/services/cable_link.c): a request cut short by a pause or a lost octet is refused,
never run on what an earlier request left in the buffer (#323). The C test is tests/cable/link_test.c."""
import pytest

from testlib.cc import CProgram
from testlib.known_fault import fault, plain, run as run_known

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
    fault('monitor_reentry', 'cable_link.c cable_link_handle_pending(): the length is read before handling is set, so '
                             'the stall monitor interrupting there runs the same request again (D t answered twice)',
          'D t run once, whichever call the interrupt came at', 'mem line run once, whichever call the interrupt came at'),
    # audit C-04: the stall monitor runs every request inside the 1 ms interrupt, flash lock, screens and settings
    fault('monitor_mem_only', 'cable_link.c cable_link_handle_pending(true) from the stall monitor (systime.c, the 1 ms '
                              'interrupt) runs every request: flash reads under the flash mutex, the CPS screen, the '
                              'settings save, any command line; and takes requests the running link task would take',
          'R from the monitor: refused, the flash not read', 'X 1 from the monitor: refused, the sector not read',
          'D Z from the monitor: refused, the flash not read',
          'C 5 from the monitor: refused, the CPS screen not closed',
          'C 6 2 from the monitor: refused, the settings not saved',
          'D t call from the monitor: refused, the command line not run',
          'D t memx from the monitor: refused (mem is a whole word)',
          'C 5 the link task can still take: left to it by the monitor'),
    fault('cli_oversized', "cable_link.c expected_length(): a 'D' 't' stating more than the buffer is taken after its "
                           "4 header octets and handed to the command line, not refused as an 'X' 2 of that length is "
                           "(#125); cli.c cli_command() then cuts the length to the buffer's",
          "D t stating 65535 octets: refused, the buffer not run as a line"),
    # audit C-12 (U3-1): the same with an earlier line in the buffer (a one word line runs again); upstream's
    # cable_link.c also runs a D t cut short after 200 ms (its 'D' exemption), refused by this branch's needed_length()
    fault('cli_stale', "cable_link.c expected_length(): a 'D' 't' whose garbled length is over the buffer is run at "
                       "once on the line an earlier request left in the buffer",
          'D t with a garbled length: refused, the earlier line not run again'),
)


@pytest.mark.parametrize('scenario,checks', plain(FIXED + SHORT + AREAS) + list(FAULTS))
def test_cable_link(check_c, scenario, checks):
    run_known(check_c, LINK, scenario, checks)
