"""Clock, location, VOX, and UI behavior with simulated input and hardware boundaries."""
import pytest

from testlib.cc import CProgram
from testlib.known_fault import fault, plain, run

BEHAVIOR = CProgram(
    'host_behavior',
    sources=('tests/behavior/host_behavior_test.c', 'src/services/datetime.c', 'src/services/position.c',
             'src/services/vox.c', 'src/app/ysf_hash.c', 'src/app/last_heard_format.c', 'src/ui/codeplug_text.c',
             'src/services/last_heard.c'),
    # tests/dmr/hal.h: hal.h without the C-SKY interrupt instructions, before src/hal
    includes=('src/services', 'src/config', 'src/app', 'src/ui', 'src/ui/text', 'src/graphics', 'src/drivers',
              'tests/dmr', 'src/hal', 'src/freertos/include', 'src/freertos/portable/CK803'),
    flags=('-Wno-asm-operand-widths',),
)


SCENARIOS = ('position', 'clock', 'vox', 'hash', 'text', 'history')
FAULTS = (
    fault('clock_uptime', "datetime.c datetime_now(): the ms since the base (systime_get_ms() - base_ms, 32 bits) wrap "
                          "after 49.7 days without a time source: the clock goes back 49 d 17 h (audit C-08)",
          'the clock counts on through 49.7 days of uptime'),
)


@pytest.mark.parametrize('scenario, checks', plain(SCENARIOS) + list(FAULTS))
def test_host_behavior(check_c, scenario, checks):
    run(check_c, BEHAVIOR, scenario, checks)
