"""The dual watch screen: the two paths watched in turn, the hold on a signal, the PTT's path, on / off, the keys and
the panels. The C test is tests/dual_watch/dual_watch_test.c (it includes src/app/dual_watch.c)."""
import pytest

from testlib.cc import CProgram

DUAL_WATCH = CProgram('dual_watch_screen', sources=('tests/dual_watch/dual_watch_test.c',),
                      includes=('src/app', 'src/ui', 'src/ui/widgets', 'src/ui/text', 'src/services', 'src/graphics',
                                'src/graphics/fonts', 'src/graphics/themes', 'src/dmr', 'src/drivers', 'src/hal',
                                'src/config', 'src/freertos/include', 'src/freertos/portable/CK803'),
                      # clang on arm64: the CPU's register asm in portmacro.h, never called on the PC
                      flags=('-Wno-asm-operand-widths',))


@pytest.mark.parametrize('scenario', ('alternate', 'checking', 'hold', 'ptt_path', 'tx_id', 'on_off', 'keys',
                                      'vfo_and_squelch', 'panels', 'p25_paths'))
def test_dual_watch(check_c, scenario):
    check_c(DUAL_WATCH, args=(scenario,))
