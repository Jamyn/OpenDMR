"""The dual watch after a scan started from it: paused, then back on the channel the scan stopped on (#198). The C
test is tests/dual_watch/scan_test.c (it includes src/app/dual_watch.c)"""
from testlib.cc import CProgram

SCAN = CProgram('dual_watch_scan', sources=('tests/dual_watch/scan_test.c',),
                includes=('src/app', 'src/ui', 'src/ui/widgets', 'src/ui/text', 'src/services', 'src/graphics',
                          'src/graphics/fonts', 'src/graphics/themes', 'src/dmr', 'src/drivers', 'src/hal',
                          'src/config', 'src/freertos/include', 'src/freertos/portable/CK803'),
                # clang on arm64: the CPU's register asm in src/freertos/portable/CK803/portmacro.h, never called
                # on the PC (tests/dmr/test_channel_id.py has it too)
                flags=('-Wno-asm-operand-widths',))


def test_dual_watch_scan(check_c):
    check_c(SCAN)
