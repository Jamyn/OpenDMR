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


# A chip still busy: after an erase that outlasted the driver's wait, at a reset (tests/settings/flash_busy_test.c)
FLASH_BUSY = CProgram(
    'flash_busy',
    sources=('tests/settings/flash_busy_test.c', 'tests/lib/c/flashsim.c', 'tests/lib/c/scenario.c',
             'src/drivers/flash.c'),
    includes=('tests/lib/c', 'src/drivers', 'src/config', 'src/hal', 'src/freertos/include',
              'src/freertos/portable/CK803'),
    flags=('-Wno-asm-operand-widths',))  # C-SKY register asm, never called on the PC
BUSY_FAULTS = (
    fault('after_erase_timeout', "flash.c: no command waits for the chip to be idle: after an erase timeout the next "
          "write reads 0xFF, its erase is ignored and it programs onto the old data, returning true (audit C-19)",
          "the next write's bytes in the flash"),
    fault('boot_while_erasing', "flash.c flash_init(): the JEDEC ID read while an erase from before a reset still "
          "runs: the chip ignores it, the part not identified (audit C-19)",
          'flash_init() true', 'part id 0x4018'),
)


@pytest.mark.parametrize('scenario,checks', list(BUSY_FAULTS))
def test_flash_busy(check_c, scenario, checks):
    run_known(check_c, FLASH_BUSY, scenario, checks)
