"""Save and reload settings through the production flash driver and its SPI simulator."""
import pytest

from testlib.cc import CProgram
from testlib.known_fault import fixed, plain, run as run_known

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


# The batch (flash_batch_start() .. flash_batch_end()) with the other tasks' writes (tests/settings/flash_batch_test.c)
FLASH_BATCH = CProgram(
    'flash_batch',
    sources=('tests/settings/flash_batch_test.c', 'tests/lib/c/flashsim.c', 'tests/lib/c/scenario.c',
             'src/drivers/flash.c'),
    includes=('tests/lib/c', 'src/drivers', 'src/config', 'src/hal', 'src/freertos/include',
              'src/freertos/portable/CK803'),
    flags=('-Wno-asm-operand-widths',))  # C-SKY register asm, never called on the PC
BATCH_FAULTS = (
    fixed('other_task_write'),
    fixed('other_task_same_sector'),
    fixed('second_start'),
)


@pytest.mark.parametrize('scenario,checks', plain(('owner_goes_on', 'own_batch')) + list(BATCH_FAULTS))
def test_flash_batch(check_c, scenario, checks):
    run_known(check_c, FLASH_BATCH, scenario, checks)


# A chip still busy: after an erase that outlasted the driver's wait, at a reset (tests/settings/flash_busy_test.c)
FLASH_BUSY = CProgram(
    'flash_busy',
    sources=('tests/settings/flash_busy_test.c', 'tests/lib/c/flashsim.c', 'tests/lib/c/scenario.c',
             'src/drivers/flash.c'),
    includes=('tests/lib/c', 'src/drivers', 'src/config', 'src/hal', 'src/freertos/include',
              'src/freertos/portable/CK803'),
    flags=('-Wno-asm-operand-widths',))  # C-SKY register asm, never called on the PC
BUSY_FAULTS = (
    fixed('after_erase_timeout'),
    fixed('boot_while_erasing'),
)


@pytest.mark.parametrize('scenario,checks', list(BUSY_FAULTS))
def test_flash_busy(check_c, scenario, checks):
    run_known(check_c, FLASH_BUSY, scenario, checks)
