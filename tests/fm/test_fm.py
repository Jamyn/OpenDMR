"""The FM broadcast receiver (src/services/fm_broadcast.c) over a model of the RDA5807M's registers: its power up,
tuning, seeking, the pause for the channel (#135), and RDS (the programme service name and radio text, IEC 62106).
The C test is tests/fm/fm_broadcast_test.c."""
import pytest

from testlib.cc import CProgram

INCLUDES = ('tests/dmr', 'src/services', 'src/drivers', 'src/hal', 'src/config', 'src/freertos/include',
            'src/freertos/portable/CK803')
FLAGS = ('-Wno-asm-operand-widths',)  # clang: the CK803 port's inline asm, never run here

FM_BROADCAST = CProgram('fm_broadcast', sources=('tests/fm/fm_broadcast_test.c', 'src/services/fm_broadcast.c'),
                        includes=INCLUDES, flags=FLAGS)

SCENARIOS = ('power_up', 'tuning', 'seeking', 'pause_stop', 'rds_name', 'rds_read_twice', 'rds_text')


@pytest.mark.parametrize('scenario', SCENARIOS)
def test_fm_broadcast(check_c, scenario):
    check_c(FM_BROADCAST, args=(scenario,))
