"""The backlight and the theme (src/services/display.c): each backlight mode's brightness after keys, signals,
transmissions and the timeout; day or night by the sun at the GPS or own position (published sunrise and sunset
times), else by the time zone's 7 to 19 local hours, for the night brightness and the auto theme; the theme choice.
The C test is tests/display/backlight_test.c, one scenario a run."""
import pytest

from testlib.cc import CProgram
from testlib.known_fault import plain, run as run_known

BACKLIGHT = CProgram('backlight', sources=('tests/display/backlight_test.c', 'tests/lib/c/scenario.c',
                                           'src/services/display.c'),
                     includes=('tests/lib/c', 'src/services', 'src/drivers', 'src/graphics', 'src/hal', 'src/config',
                               'src/ui', 'src/ui/text', 'src/freertos/include', 'src/freertos/portable/CK803'),
                     # clang on arm64: the CPU's register asm in src/freertos/portable/CK803/portmacro.h, never called
                     flags=('-Wno-asm-operand-widths',))

BACKLIGHTS = ('b_auto', 'b_squelch', 'b_buttons', 'b_manual', 'b_limits', 'b_night_brightness', 'b_sun',
              'b_no_position', 'b_theme')
BACKLIGHT_BUGS = ()


@pytest.mark.parametrize('scenario,checks', plain(BACKLIGHTS) + list(BACKLIGHT_BUGS))
def test_backlight(check_c, scenario, checks):
    run_known(check_c, BACKLIGHT, scenario, checks)
