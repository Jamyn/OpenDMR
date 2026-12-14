"""Scan lockouts: the editing screen's Lockout tile (off / temp / permanent) and the main menu's list, through the production scan lists
and the custom data store on the simulated flash. The C test is tests/lockouts/lockouts_test.c."""
import pytest

from testlib import ROOT, known_fault
from testlib.cc import CProgram

# audit F10: without lockouts_home_channel() the hold_channel scenario leaves the hold, a known fault
_HOME_CHANNEL = 'lockouts_home_channel' in (ROOT / 'src/app/lockouts.h').read_text(encoding='utf-8')

LOCKOUTS = CProgram(
    'lockouts', sources=('tests/lockouts/lockouts_test.c', 'src/app/lockouts.c', 'src/app/scan.c',
                         'src/services/p25_lockouts.c', 'src/services/custom_data.c', 'src/drivers/flash.c',
                         'tests/lib/c/flashsim.c'),
    includes=('tests/lib/c', 'src/app', 'src/ui', 'src/ui/text', 'src/ui/widgets', 'src/services', 'src/graphics', 'src/dmr',
              'src/drivers', 'src/hal', 'src/config', 'src/freertos/include', 'src/freertos/portable/CK803'),
    # scan.c scan_card_fill(): (pause_ms > 0) ? <uint32_t> : -1, unsigned against signed (#382)
    flags=('-Wno-asm-operand-widths', '-Wno-error=sign-compare', *(('-DHOME_CHANNEL',) if _HOME_CHANNEL else ())),
)


SCENARIOS = known_fault.plain(('vfo', 'channel', 'rows', 'many', 'picks', 'p25_lists', 'p25_write_fails',
                               'p25_followed', 'p25_hold', 'p25_rows', 'p25_load')) + [
    known_fault.fault('vfo_add_fails', 'a VFO lockout whose write failed is kept in RAM and shown as Permanent',
                      'no room: still off', 'no room: a second try not done either', 'no room: nothing in the list',
                      'no room: still temp'),
    known_fault.fault('vfo_remove_fails', 'a VFO lockout whose removal was not written is reported removed',
                      'busy: off not done', 'busy: still saved after off', 'busy: temp not done',
                      'busy: still saved after temp', "busy: the list's row kept, the error beep",
                      'busy: unlock all kept, the error beep'),
    known_fault.fault('p25_hold_channel', 'the P25 talk group hold is dropped only when the P25 receiver starts on another '
                      'control channel: a channel of another mode leaves it on (audit F10)',
                      'another mode: the hold ended', 'no channel: the hold ended'),
    known_fault.fault('vfo_list_full', 'a temporary VFO lockout is dropped when the saved list is full',
                      'full: still temp'),
]


@pytest.mark.parametrize('scenario,checks', SCENARIOS)
def test_lockouts(check_c, scenario, checks):
    known_fault.run(check_c, LOCKOUTS, scenario, checks)


def test_lockouts_survive_restart(check_c, tmp_path):
    image = str(tmp_path / 'custom data.bin')
    for stage in ('create', 'restarted', 'cleared'):
        # each stage a new process: the RAM lists empty, only the flash bytes kept
        check_c(LOCKOUTS, args=(stage, image))
