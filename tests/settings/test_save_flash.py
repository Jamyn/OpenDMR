"""Save and reload settings through the production flash driver and its SPI simulator."""
import pytest

from testlib.cc import CProgram

SAVE_FLASH = CProgram(
    'settings_save_flash',
    sources=('tests/settings/save_flash_test.c', 'tests/lib/c/flashsim.c', 'src/services/settings.c',
             'src/services/codeplug.c', 'src/drivers/flash.c'),
    includes=('tests/lib/c', 'src/services', 'src/drivers', 'src/config', 'src/hal',
              'src/freertos/include', 'src/freertos/portable/CK803'),
    flags=('-Wno-type-limits',  # settings.c range checks on unsigned fields
           '-Wno-asm-operand-widths'))  # C-SKY register asm, never called on the PC


@pytest.mark.parametrize('scenario', ('retry', 'unchanged'))
def test_settings_save_flash(check_c, scenario):
    check_c(SAVE_FLASH, args=(scenario,))
