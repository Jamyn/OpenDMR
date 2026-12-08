"""src/services/afrx.c's afrx_sample_us(): a received burst's time to the CPU's clock however long the receiver has
run. The C test is tests/radio_glue/afrx_sample_us_test.c"""
from testlib.cc import CProgram

SRC = ('config', 'hal', 'drivers', 'services', 'dmr', 'freertos/include', 'freertos/portable/CK803')
AFRX_CLOCK = CProgram('afrx_sample_us', sources=('tests/radio_glue/afrx_sample_us_test.c',),
                      includes=tuple('src/' + d for d in SRC),
                      # clang on arm64: the CPU's register asm in src/hal/hal.h:66 and
                      # src/freertos/portable/CK803/portmacro.h:73, never called on the PC
                      flags=('-Wno-asm-operand-widths',))


def test_afrx_clock(check_c):
    check_c(AFRX_CLOCK)
