"""check_codeplug(test): build tests/codeplug/<test>_test.c with src/services/codeplug.c and the flash window fake,
run it"""
import pytest

from testlib.cc import CProgram

INCLUDES = ('tests/lib/c', 'src/services', 'src/drivers', 'src/config', 'src/hal', 'src/freertos/include',
            'src/freertos/portable/CK803')
# clang on arm64: the CPU's register asm in src/freertos/portable/CK803/portmacro.h, never called on the PC
FLAGS = ('-Wno-asm-operand-widths',)


@pytest.fixture
def check_codeplug(check_c):
    def check(test, sources=()):
        check_c(CProgram(test, sources=('tests/codeplug/%s_test.c' % test, 'tests/lib/c/flash_window.c',
                                        'tests/lib/c/critical_none.c',
                                        'src/services/codeplug.c', *sources), includes=INCLUDES, flags=FLAGS))
    return check
