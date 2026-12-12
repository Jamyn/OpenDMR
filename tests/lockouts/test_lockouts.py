"""Scan lockouts: the editing screen's Lockout tile (off / temp / permanent) and the main menu's list, through the production scan lists
and the custom data store on the simulated flash. The C test is tests/lockouts/lockouts_test.c."""
import pytest

from testlib.cc import CProgram

LOCKOUTS = CProgram(
    'lockouts', sources=('tests/lockouts/lockouts_test.c', 'src/app/lockouts.c', 'src/app/scan.c',
                         'src/services/p25_lockouts.c', 'src/services/custom_data.c', 'src/drivers/flash.c',
                         'tests/lib/c/flashsim.c'),
    includes=('tests/lib/c', 'src/app', 'src/ui', 'src/ui/text', 'src/ui/widgets', 'src/services', 'src/graphics', 'src/dmr',
              'src/drivers', 'src/hal', 'src/config', 'src/freertos/include', 'src/freertos/portable/CK803'),
    # scan.c scan_card_fill(): (pause_ms > 0) ? <uint32_t> : -1, unsigned against signed (#382)
    flags=('-Wno-asm-operand-widths', '-Wno-error=sign-compare'),
)


@pytest.mark.parametrize('scenario', ('vfo', 'channel', 'rows', 'many', 'picks', 'p25_lists', 'p25_write_fails',
                                      'p25_followed', 'p25_hold', 'p25_rows', 'p25_load'))
def test_lockouts(check_c, scenario):
    check_c(LOCKOUTS, args=(scenario,))


def test_lockouts_survive_restart(check_c, tmp_path):
    image = str(tmp_path / 'custom data.bin')
    for stage in ('create', 'restarted', 'cleared'):
        # each stage a new process: the RAM lists empty, only the flash bytes kept
        check_c(LOCKOUTS, args=(stage, image))
