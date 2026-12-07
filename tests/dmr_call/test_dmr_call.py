"""DMR call handling above the HR_C7000 engine (src/dmr/dmr.c) and the engine's view of the radio (src/dmr/dmr_compat.c):
the channel's colour code, timeslot, direct / repeater mode and DMR ID, the RX group list and destination filters, a
call's LC to the last heard list, the talker alias and GPS position, the receive beeps, the interrupt routing, the
transmit and data requests. The engine (hr_c7000.c) is faked. The C test is tests/dmr_call/dmr_call_test.c;
tests/dmr_call/hal.h stands in for src/hal/hal.h (so tests/dmr_call comes first)."""
import pytest

from testlib.cc import CProgram
from testlib.known_fault import fault, plain, run

DMR_CALL = CProgram('dmr_call', sources=('tests/dmr_call/dmr_call_test.c', 'tests/dmr_call/dmr_unit.c',
                                       'tests/dmr_call/dmr_compat_unit.c'),
                    includes=('tests/dmr_call', 'src/dmr', 'src/hal', 'src/config', 'src/services', 'src/drivers',
                              'src/ui', 'src/ui/text', 'src/freertos/include', 'src/freertos/portable/CK803'),
                    # clang on arm64: the CPU's register asm in src/freertos/portable/CK803/portmacro.h:73, never
                    # called on the PC (tests/dmr/test_channel_id.py has it too)
                    # -fno-inline: a one-line wrapper whose call is inlined (dmr_critical_enter(): irq_save()) leaves its
                    # own line without code, never counted by --coverage
                    flags=('-Wno-asm-operand-widths', '-fno-inline'))

SCENARIOS = ('channel', 'rx_group', 'filter', 'enter_leave', 'transmit', 'data', 'call', 'after_tick', 'talker_alias',
             'gps', 'location', 'beeps', 'isr', 'compat')
FAULTS = (
    fault('beeps_short_over', 'dmr.c rx_beeps(): a software receiver over that ends while the carrier begin beep plays '
                              'loses its talker end beep (the talker begin branch clears it)',
          'sounds "begin,talker-begin,end", expected "begin,talker-begin,talker-end,end"'),
)


@pytest.mark.parametrize('scenario, checks', plain(SCENARIOS) + list(FAULTS))
def test_dmr_call(check_c, scenario, checks):
    run(check_c, DMR_CALL, scenario, checks)
