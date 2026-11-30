"""The DTMF timing from the codeplug (src/services/codeplug.c codeplug_get_dtmf_durations()): an erased or foreign
codeplug must not make the radio wait 25 s before the first tone (#177). The C test is tests/codeplug/dtmf_timing_test.c"""
from testlib.cc import CProgram

DTMF_TIMING = CProgram('dtmf_timing', sources=('tests/codeplug/dtmf_timing_test.c', 'src/services/codeplug.c'),
                       includes=('src/services', 'src/drivers', 'src/config', 'src/hal', 'src/freertos/include',
                                 'src/freertos/portable/CK803'),
                       # clang on arm64: the CPU's register asm in src/freertos/portable/CK803/portmacro.h, never
                       # called on the PC (as tests/codeplug/test_custom_data.py)
                       flags=('-Wno-asm-operand-widths',))


def test_dtmf_timing(check_c):
    check_c(DTMF_TIMING)
