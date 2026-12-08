"""The input task's keys (src/services/input.c scan()): press, long press, repeats and release, and what happens to
them when the UI's queue is full. The C test is tests/input/input_test.c."""
import pytest

from testlib.cc import CProgram
from testlib.known_fault import fixed, plain, run

INPUT = CProgram(
    'input',
    sources=('tests/input/input_test.c', 'tests/lib/c/scenario.c'),
    includes=('tests/lib/c', 'src/services', 'src/drivers', 'src/hal', 'src/config', 'src/ui', 'src/ui/text',
              'src/graphics', 'src/freertos/include', 'src/freertos/portable/CK803'),
    # clang on arm64: the CPU's register asm in src/freertos/portable/CK803/portmacro.h, never called on the PC
    flags=('-Wno-asm-operand-widths',),
)

BUGS = (
    fixed('ptt_release_refused'),
    fixed('release_before_next_press'),
)


@pytest.mark.parametrize('scenario,checks', plain(('keys',)) + list(BUGS))
def test_input(check_c, scenario, checks):
    run(check_c, INPUT, scenario, checks)
