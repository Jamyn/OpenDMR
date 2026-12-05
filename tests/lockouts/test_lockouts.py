"""Scan lockouts: the quick menu's off / temp / permanent and the main menu's list, through the production scan lists
and the custom data store on the simulated flash. The C test is tests/lockouts/lockouts_test.c."""
import pytest

from testlib.cc import CProgram

LOCKOUTS = CProgram(
    'lockouts', sources=('tests/lockouts/lockouts_test.c', 'src/app/lockouts.c', 'src/app/scan.c',
                         'src/services/p25_lockouts.c', 'src/services/custom_data.c', 'src/drivers/flash.c',
                         'tests/lib/c/flashsim.c'),
    includes=('tests/lib/c', 'src/app', 'src/ui', 'src/ui/text', 'src/ui/widgets', 'src/services', 'src/graphics', 'src/dmr',
              'src/drivers', 'src/hal', 'src/config', 'src/freertos/include', 'src/freertos/portable/CK803'),
    flags=('-Wno-asm-operand-widths',),
)


@pytest.mark.parametrize('scenario', ('vfo', 'channel', 'rows', 'many', 'picks', 'p25_lists', 'p25_write_fails',
                                      'p25_followed', 'p25_rows', 'p25_load'))
def test_lockouts(check_c, scenario):
    check_c(LOCKOUTS, args=(scenario,))


def test_lockouts_survive_restart(check_c, tmp_path):
    image = str(tmp_path / 'custom data.bin')
    for stage in ('create', 'restarted', 'cleared'):
        # each stage a new process: the RAM lists empty, only the flash bytes kept
        check_c(LOCKOUTS, args=(stage, image))
