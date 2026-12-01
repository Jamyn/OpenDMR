"""check_messaging(test): build tests/messaging/<test>_test.c with the service it tests and the flash window stub"""
import pytest

from testlib.cc import CProgram

INCLUDES = ('tests/messaging', 'src/services', 'src/drivers', 'src/config', 'src/hal', 'src/ui', 'src/dmr', 'src/ui/text',
            'src/freertos/include', 'src/freertos/portable/CK803')
# clang on arm64: the CPU's register asm in src/freertos/portable/CK803/portmacro.h, never called on the PC
# sms.c cuts texts with strncpy() on purpose (a record keeps SMS_TEXT_MAX octets)
FLAGS = ('-Wno-asm-operand-widths', '-Wno-stringop-truncation')


@pytest.fixture
def check_messaging(check_c):
    def check(test, sources=(), args=()):
        check_c(CProgram(test, sources=('tests/messaging/%s_test.c' % test, 'tests/messaging/flash_window.c', *sources),
                         includes=INCLUDES, flags=FLAGS), args=args)
    return check
