// The codeplug flash as an array, and the RTOS calls src/services/codeplug.c makes, for its PC tests. Addresses past
// the array read as erased flash; flash_write() keeps what it writes, so a value saved can be read back.
#include <string.h>

#include "flash.h"
#include "flash_stub.h"

static uint8_t flash[0x10000]; // the codeplug's first 64 KB: its settings, the first channels and the VFOs
bool flash_stub_fails;

void flash_stub_erase(void)
{
    memset(flash, 0xFF, sizeof(flash));
}

void flash_stub_put(uint32_t address, const void *data, uint32_t length)
{
    memcpy(&flash[address], data, length);
}

bool flash_read(uint32_t address, uint8_t *data, uint32_t length)
{
    for (uint32_t i = 0; i < length; i++) {
        data[i] = (address + i < sizeof(flash)) ? flash[address + i] : 0xFF;
    }
    return !flash_stub_fails;
}

bool flash_write(uint32_t address, const uint8_t *data, uint32_t length)
{
    for (uint32_t i = 0; (i < length) && (address + i < sizeof(flash)); i++) {
        flash[address + i] = data[i];
    }
    return !flash_stub_fails;
}

void flash_batch_start(void) {}
bool flash_batch_end(void) { return !flash_stub_fails; }
void power_off_save_register(void (*save)(void)) { (void)save; }
void vPortEnterCritical(void) {}
void vPortExitCritical(void) {}
