// The codeplug flash as an array, and the RTOS calls src/services/codeplug.c makes, for its PC tests. Addresses past
// the array read as erased flash; flash_write() keeps what it writes, so a value saved can be read back. A write past
// the array stops the test: it would be lost without a trace. A failure (flash_stub_fails) transfers nothing.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "flash.h"
#include "flash_stub.h"

static uint8_t flash[0x10000]; // the codeplug's first 64 KB: its settings, the first channels and the VFOs
bool flash_stub_fails;

static void in_array(const char *what, uint32_t address, uint32_t length)
{
    if ((address > sizeof(flash)) || (length > sizeof(flash) - address)) {
        printf("FAIL %s of %u octets at 0x%X: past the test's %u KB of flash (tests/codeplug/flash_stub.c)\n", what,
               (unsigned)length, (unsigned)address, (unsigned)(sizeof(flash) / 1024));
        exit(1);
    }
}

void flash_stub_erase(void)
{
    memset(flash, 0xFF, sizeof(flash));
    flash_stub_fails = false;
}

void flash_stub_put(uint32_t address, const void *data, uint32_t length)
{
    in_array("test data", address, length);
    memcpy(&flash[address], data, length);
}

bool flash_read(uint32_t address, uint8_t *data, uint32_t length)
{
    if (flash_stub_fails) {
        return false;
    }
    for (uint32_t i = 0; i < length; i++) {
        data[i] = (address + i < sizeof(flash)) ? flash[address + i] : 0xFF;
    }
    return true;
}

bool flash_write(uint32_t address, const uint8_t *data, uint32_t length)
{
    if (flash_stub_fails) {
        return false;
    }
    in_array("flash_write()", address, length);
    memcpy(&flash[address], data, length);
    return true;
}

void flash_batch_start(void) {}
bool flash_batch_end(void) { return !flash_stub_fails; }
void power_off_save_register(void (*save)(void)) { (void)save; }
void vPortEnterCritical(void) {}
void vPortExitCritical(void) {}
