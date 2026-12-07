"""src/app/scan.c: * held on a paused channel keeps the scan there whatever the scan delay, and its release locks out
that channel, not one the scan moved to. The C test is tools/scan/test_star_hold.c"""
from testlib.cc import CProgram

SRC = ('app', 'ui', 'ui/widgets', 'ui/text', 'services', 'graphics', 'graphics/fonts', 'graphics/themes', 'dmr',
       'drivers', 'hal', 'config', 'freertos/include', 'freertos/portable/CK803')
SCAN_STAR_HOLD = CProgram('scan_star_hold', sources=('tools/scan/test_star_hold.c',),
                          includes=tuple('src/' + d for d in SRC),
                          # clang on arm64: the CPU's register asm in src/freertos/portable/CK803/portmacro.h, never
                          # called on the PC; src/app/scan.c scan_card_fill() mixes int and uint32_t in a ?:
                          flags=('-Wno-asm-operand-widths', '-Wno-sign-compare'))


def test_scan_star_hold(check_c):
    check_c(SCAN_STAR_HOLD)
