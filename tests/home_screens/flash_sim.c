// The codeplug flash as an array (tests/codeplug/flash_stub.c, larger: the contacts and RX group lists too), and the
// power off savers recorded so a test can run them as power_off_save_all() does. Addresses past the array read as
// erased flash; a write past it stops the test.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "flash.h"
#include "power.h"
#include "home_fakes.h"

static uint8_t flash[0x100000]; // 1 MB: the contacts end at 0xAE000
static void (*savers[8])(void);
static int saver_count;
int flash_writes;

static void in_array(const char *what, uint32_t address, uint32_t length)
{
    if ((address > sizeof(flash)) || (length > sizeof(flash) - address)) {
        printf("FAIL %s of %u octets at 0x%X: past the test's flash\n", what, (unsigned)length, (unsigned)address);
        exit(1);
    }
}

void flash_sim_erase(void)
{
    memset(flash, 0xFF, sizeof(flash));
}

void flash_sim_put(uint32_t address, const void *data, uint32_t length)
{
    in_array("test data", address, length);
    memcpy(&flash[address], data, length);
}

void flash_sim_get(uint32_t address, void *data, uint32_t length)
{
    in_array("test read", address, length);
    memcpy(data, &flash[address], length);
}

bool flash_read(uint32_t address, uint8_t *data, uint32_t length)
{
    for (uint32_t i = 0; i < length; i++) {
        data[i] = (address + i < sizeof(flash)) ? flash[address + i] : 0xFF;
    }
    return true;
}

bool flash_write(uint32_t address, const uint8_t *data, uint32_t length)
{
    in_array("flash_write()", address, length);
    memcpy(&flash[address], data, length);
    flash_writes++;
    return true;
}

void flash_batch_start(void) {}
bool flash_batch_end(void) { return true; }

void power_off_save_register(void (*save)(void))
{
    for (int i = 0; i < saver_count; i++) {
        if (savers[i] == save) {
            return;
        }
    }
    if (saver_count < (int)(sizeof(savers) / sizeof(savers[0]))) {
        savers[saver_count++] = save;
    }
}

void power_off_save_all(void)
{
    for (int i = 0; i < saver_count; i++) {
        savers[i]();
    }
}
