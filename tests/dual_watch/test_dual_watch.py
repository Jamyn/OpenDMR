"""The dual watch screen: the two paths watched in turn, the hold on a signal, the PTT's path, on / off, the keys and
the panels. The C test is tests/dual_watch/dual_watch_test.c (it includes src/app/dual_watch.c)."""
import pytest

from testlib.cc import CProgram
from testlib.known_fault import fault, fixed, plain, run

DUAL_WATCH = CProgram('dual_watch_screen', sources=('tests/dual_watch/dual_watch_test.c',),
                      includes=('src/app', 'src/ui', 'src/ui/widgets', 'src/ui/text', 'src/services', 'src/graphics',
                                'src/graphics/fonts', 'src/graphics/themes', 'src/dmr', 'src/drivers', 'src/hal',
                                'src/config', 'src/freertos/include', 'src/freertos/portable/CK803'),
                      # clang on arm64: the CPU's register asm in portmacro.h, never called on the PC
                      flags=('-Wno-asm-operand-widths',))


SCENARIOS = ('alternate', 'checking', 'hold', 'ptt_path', 'tx_id', 'on_off', 'keys', 'vfo_and_squelch', 'panels',
             'p25_paths', 'name_redraw', 'path_zones')
FAULTS = (
    fault('frame_paths', "audit C-05: dual_watch.c signal_seen() knows FM, DMR and P25 only: an NXDN, M17, YSF or "
          "D-STAR path is read by the FM carrier, never set there, so a call on it is not checked (the dual watch "
          "moves on after the 135 ms dwell)", 'NXDN path: a frame heard is checked', 'M17 path: a frame heard is checked',
          'YSF path: a frame heard is checked', 'D-STAR path: a frame heard is checked'),
    fixed('mode_targets'),
    fault('vfo_channel_squelch', "audit C-23: dual_watch.c select_path() gives a channel path its squelch back (#175) "
          "only when ui_under() is true; from the VFO, vfo_screen_leave() replaces the home screen, whose enter() shows "
          "the dual watch again and reloads kept[] from the codeplug, so the squelch changed there is lost",
          'UP to A from the VFO: the home screen given its squelch back', 'UP to A from the VFO: listened to with it'),
    fixed('autolock'),  # #461
)


@pytest.mark.parametrize('scenario, checks', plain(SCENARIOS) + list(FAULTS))
def test_dual_watch(check_c, scenario, checks):
    run(check_c, DUAL_WATCH, scenario, checks)
