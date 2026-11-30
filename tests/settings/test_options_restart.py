"""The radio's options kept over a power cycle: the dual watch was lost, and every other option with it (#176). The C
test is tests/settings/options_restart_test.c"""
from testlib.cc import CProgram

OPTIONS_RESTART = CProgram(
    'options_restart',
    sources=('tests/settings/options_restart_test.c', 'tests/codeplug/flash_stub.c', 'src/services/settings.c',
             'src/services/codeplug.c'),
    includes=('tests/codeplug', 'src/services', 'src/drivers', 'src/config', 'src/hal', 'src/freertos/include',
              'src/freertos/portable/CK803'),
    flags=('-Wno-type-limits',  # src/services/settings.c:113 IN(value, 0, high) on unsigned fields, always true at 0
           '-Wno-asm-operand-widths'))  # clang on arm64: portmacro.h's register asm, never called on the PC


def test_options_restart(check_c):
    check_c(OPTIONS_RESTART)
