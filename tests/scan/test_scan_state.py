"""Scan timing, signal handling and keypad lockouts through the production scan engine."""
import pytest

from testlib.cc import CProgram

SCAN = CProgram(
    'scan_state', sources=('tests/scan/state_test.c', 'src/app/scan.c', 'src/services/custom_data.c',
                           'src/drivers/flash.c', 'tests/lib/c/flashsim.c'),
    includes=('tests/lib/c', 'src/app', 'src/ui', 'src/ui/text', 'src/services', 'src/graphics', 'src/dmr', 'src/drivers',
              'src/hal', 'src/config', 'src/freertos/include', 'src/freertos/portable/CK803'),
    flags=('-Wno-asm-operand-widths',),
)


@pytest.mark.parametrize('scenario', ('analog', 'digital', 'temporary', 'saved'))
def test_scan_state(check_c, scenario):
    check_c(SCAN, args=(scenario,))


@pytest.mark.parametrize('scenario', ('boot_on', 'boot_off', 'boot_invalid', 'boot_covered', 'boot_later', 'boot_fm',
                                      'boot_key', 'boot_knob', 'boot_release'))
def test_scan_on_boot(check_c, scenario):
    check_c(SCAN, args=(scenario,))


def test_saved_vfo_lockouts_survive_restart(check_c, tmp_path):
    image = str(tmp_path / 'custom data.bin')
    for stage in ('create', 'remove', 'clear', 'verify'):
        # A fresh process starts with an empty scan cache and receives only the persisted flash bytes.
        check_c(SCAN, args=(stage, image))
