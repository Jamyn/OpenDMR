"""Clock, location, VOX, and UI behavior with simulated input and hardware boundaries."""
import pytest

from testlib.cc import CProgram

BEHAVIOR = CProgram(
    'host_behavior',
    sources=('tests/behavior/host_behavior_test.c', 'src/services/datetime.c', 'src/services/position.c',
             'src/services/vox.c', 'src/app/ysf_hash.c', 'src/app/last_heard_format.c', 'src/ui/codeplug_text.c',
             'src/services/last_heard.c'),
    includes=('src/services', 'src/config', 'src/app', 'src/ui', 'src/ui/text', 'src/graphics', 'src/drivers',
              'src/hal', 'src/freertos/include', 'src/freertos/portable/CK803'),
    flags=('-Wno-asm-operand-widths',),
)


@pytest.mark.parametrize('scenario', ('position', 'clock', 'vox', 'hash', 'text', 'history'))
def test_host_behavior(check_c, scenario):
    check_c(BEHAVIOR, args=(scenario,))
