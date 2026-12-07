"""Save and reload settings through the production flash driver and its SPI simulator."""
import pytest

from testlib.cc import CProgram
from testlib.known_fault import fault, plain, run as run_known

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
    fault('other_task_write', "flash.c write_in_sector(): another task's flash_write() while a batch is open joins it "
          "and returns true unprogrammed: settings saved by the power off during Power To All are lost (audit C-03)",
          'input: the settings in the flash when the write returns'),
    fault('other_task_same_sector', "flash.c write_in_sector(): another task's write to the batch's sector is kept in "
          "its buffer, returned true unprogrammed (audit C-03)",
          'input: its byte in the flash when the write returns'),
    fault('second_start', "flash.c flash_batch_start(): a second task's start clears the open batch's buffered "
          "sector unprogrammed, and the first task's flash_batch_end() still returns true (audit C-03)",
          "UI: the channel's power in the flash after its batch"),
)


@pytest.mark.parametrize('scenario,checks', plain(('owner_goes_on', 'own_batch')) + list(BATCH_FAULTS))
def test_flash_batch(check_c, scenario, checks):
    run_known(check_c, FLASH_BATCH, scenario, checks)
