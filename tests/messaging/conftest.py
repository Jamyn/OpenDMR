"""check_messaging(test): build tests/messaging/<test>_test.c with the service it tests and the flash window fake"""
import pytest

from testlib.cc import CProgram
from testlib.known_fault import run

INCLUDES = ('tests/messaging', 'tests/lib/c', 'src/services', 'src/drivers', 'src/config', 'src/hal', 'src/ui', 'src/dmr', 'src/ui/text',
            'src/freertos/include', 'src/freertos/portable/CK803')
# clang on arm64: the CPU's register asm in src/freertos/portable/CK803/portmacro.h, never called on the PC
# sms.c cuts texts with strncpy() on purpose (a record keeps SMS_TEXT_MAX octets); gcc's warning, which clang does not
# know: -Wno-unknown-warning-option lets clang pass it by (gcc ignores an unknown -Wno- option)
FLAGS = ('-Wno-asm-operand-widths', '-Wno-stringop-truncation', '-Wno-unknown-warning-option')


@pytest.fixture
def check_messaging(check_c):
    def check(test, sources=(), args=(), checks=()):
        """checks: a known fault's named checks (testlib/known_fault.py), args[0] its scenario"""
        prog = CProgram(test, sources=('tests/messaging/%s_test.c' % test, 'tests/lib/c/flash_window.c', *sources),
                        includes=INCLUDES, flags=FLAGS)
        if checks:
            run(check_c, prog, args[0], checks, args=args[1:])
        else:
            check_c(prog, args=args)
    return check
