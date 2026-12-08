"""src/services/input.c's power off in a settings menu with src/services/settings.c, src/drivers/flash.c on a simulated
flash and src/app/config_snapshot.c: a change not confirmed goes without an erase. The C test is
tests/power/power_off_menu_erase_test.c"""
from testlib.cc import CProgram

SRC = ('config', 'hal', 'drivers', 'services', 'app', 'ui', 'ui/text', 'graphics', 'freertos/include',
       'freertos/portable/CK803')
POWER_OFF_MENU = CProgram('power_off_menu_erase',
                          sources=('tests/power/power_off_menu_erase_test.c', 'tests/lib/c/flashsim.c',
                                   'src/services/settings.c', 'src/services/codeplug.c', 'src/drivers/flash.c',
                                   'src/app/config_snapshot.c'),
                          includes=('tests/lib/c', *('src/' + d for d in SRC)),
                          flags=('-Wno-type-limits',  # settings.c range checks on unsigned fields
                                 # clang on arm64: the CPU's register asm in src/hal/hal.h and
                                 # src/freertos/portable/CK803/portmacro.h, never called on the PC
                                 '-Wno-asm-operand-widths'))


def test_power_off_menu(check_c):
    check_c(POWER_OFF_MENU)
