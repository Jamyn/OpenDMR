"""src/hal/gpio.c: a GPIO write interrupted between its load and its store of the port register does not undo what the
interrupt wrote to another pin of the port (the PA and LNA switches, the LEDs).
The C test is tests/tx_core/gpio_irq_test.c"""
from testlib.cc import CProgram

GPIO = CProgram('gpio_irq', sources=('tests/tx_core/gpio_irq_test.c',), includes=('src/hal',),
                # clang on arm64: the CPU's register asm in src/hal/hal.h:66, never called on the PC
                flags=('-Wno-asm-operand-widths',))


def test_gpio(check_c):
    check_c(GPIO)
