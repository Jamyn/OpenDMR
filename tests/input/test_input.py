"""The input task's keys (src/services/input.c scan()): press, long press, repeats and release, and what happens to
them when the UI's queue is full. The C test is tests/input/input_test.c."""
import pytest

from testlib.cc import CProgram
from testlib.known_fault import fault, plain, run

INPUT = CProgram(
    'input',
    sources=('tests/input/input_test.c', 'tests/lib/c/scenario.c'),
    includes=('tests/lib/c', 'src/services', 'src/drivers', 'src/hal', 'src/config', 'src/ui', 'src/ui/text',
              'src/graphics', 'src/freertos/include', 'src/freertos/portable/CK803'),
    # clang on arm64: the CPU's register asm in src/freertos/portable/CK803/portmacro.h, never called on the PC
    flags=('-Wno-asm-operand-widths',),
)

BUGS = (
    fault('ptt_release_refused', "input.c post_key(): a release the full UI queue refuses (ui_post() does not wait) is "
          "never posted again; the transmit screen ends the transmission only on the PTT's release, so the radio "
          "keeps transmitting until its time-out, or for good with none (audit C-25)",
          'the PTT release posted once the queue has room'),
    fault('release_before_next_press', "input.c post_key(): a refused release is lost, so the key's next press "
          "follows a press (audit C-25)",
          'a release before the next press'),
)


@pytest.mark.parametrize('scenario,checks', plain(('keys',)) + list(BUGS))
def test_input(check_c, scenario, checks):
    run(check_c, INPUT, scenario, checks)
