"""src/app/scan.c's found(): each digital mode's step paused by what its own receiver reports, not by the FM carrier.
The C test is tools/scan/test_found.c"""
from testlib.cc import CProgram

SRC = ('app', 'ui', 'ui/widgets', 'ui/text', 'services', 'graphics', 'graphics/fonts', 'graphics/themes', 'dmr',
       'drivers', 'hal', 'config', 'freertos/include', 'freertos/portable/CK803')
SCAN_FOUND = CProgram('scan_found', sources=('tools/scan/test_found.c',),
                      includes=tuple('src/' + d for d in SRC),
                      # clang on arm64: the CPU's register asm in src/freertos/portable/CK803/portmacro.h, never called
                      # on the PC; src/app/scan.c:381 scan_card_fill() mixes int and uint32_t in a ?:
                      flags=('-Wno-asm-operand-widths', '-Wno-sign-compare'))


def test_scan_found(check_c):
    check_c(SCAN_FOUND)
