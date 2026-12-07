"""Scan timing, signal handling and keypad lockouts through the production scan engine."""
import pytest

from testlib.cc import CProgram
from testlib.known_fault import fault, run

SCAN = CProgram(
    'scan_state', sources=('tests/scan/state_test.c', 'src/app/scan.c', 'src/services/custom_data.c',
                           'src/drivers/flash.c', 'tests/lib/c/flashsim.c'),
    includes=('tests/lib/c', 'src/app', 'src/ui', 'src/ui/text', 'src/ui/widgets', 'src/services', 'src/graphics',
              'src/dmr', 'src/drivers', 'src/hal', 'src/config', 'src/freertos/include', 'src/freertos/portable/CK803'),
    # scan.c scan_card_fill(): (pause_ms > 0) ? <uint32_t> : -1, unsigned against signed (#382)
    flags=('-Wno-asm-operand-widths', '-Wno-error=sign-compare'),
)


@pytest.mark.parametrize('scenario', ('analog', 'digital', 'temporary', 'saved'))
def test_scan_state(check_c, scenario):
    check_c(SCAN, args=(scenario,))


@pytest.mark.parametrize('scenario, checks', (
    fault('star_hold', "audit C-23: scan.c scan_tick() sets due_ms, the * hold's deadline, to the scan delay when the "
          "audio is heard: with a delay shorter than the hold the scan moves on while * is held, and the release "
          "(star_held kept over the move) locks out the channel it moved to",
          '* held, the audio heard: still on the channel heard', '* released: the channel heard locked out',
          'delay 1 s: * held, the call over for longer: still on the channel heard',
          'moved on past the hold, then the release: nothing locked out'),
))
def test_scan_star_hold(check_c, scenario, checks):
    run(check_c, SCAN, scenario, checks)


@pytest.mark.parametrize('scenario', ('boot_on', 'boot_off', 'boot_invalid', 'boot_covered', 'boot_later', 'boot_fm',
                                      'boot_key', 'boot_knob', 'boot_release'))
def test_scan_on_boot(check_c, scenario):
    check_c(SCAN, args=(scenario,))


def test_saved_vfo_lockouts_survive_restart(check_c, tmp_path):
    image = str(tmp_path / 'custom data.bin')
    for stage in ('create', 'remove', 'clear', 'verify'):
        # A fresh process starts with an empty scan cache and receives only the persisted flash bytes.
        check_c(SCAN, args=(stage, image))
