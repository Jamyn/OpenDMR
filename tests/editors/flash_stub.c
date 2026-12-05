// The codeplug flash as an array, after tests/codeplug/flash_stub.c, but 1 MB: the contacts and the RX group lists
// are in the flash part (128 KB + 0x87620 ..). The power off savers are kept, so a test can switch the radio off.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "flash.h"
#include "harness.h"

static uint8_t flash[FLASH_STUB_SIZE];
bool flash_stub_fails;
int flash_stub_fail_after = -1; // >= 0: that many more writes succeed, then they fail
int flash_stub_refused;         // the writes flash_stub_fail_after refused
int flash_stub_writes;

static void (*savers[8])(void);
static int saver_count;

static void in_array(const char *what, uint32_t address, uint32_t length)
{
    if ((address > sizeof(flash)) || (length > sizeof(flash) - address)) {
        printf("FAIL %s of %u octets at 0x%X: past the test's flash (tests/editors/flash_stub.c)\n", what,
               (unsigned)length, (unsigned)address);
        exit(1);
    }
}

void flash_stub_erase(void)
{
    memset(flash, 0xFF, sizeof(flash));
    flash_stub_fails = false;
    flash_stub_fail_after = -1;
    flash_stub_refused = 0;
    flash_stub_writes = 0;
}

void flash_stub_put(uint32_t address, const void *data, uint32_t length)
{
    in_array("test data", address, length);
    memcpy(&flash[address], data, length);
}

const uint8_t *flash_stub_image(void)
{
    return flash;
}

void flash_stub_power_off(void)
{
    for (int i = 0; i < saver_count; i++) {
        savers[i]();
    }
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
    if (flash_stub_fail_after == 0) {
        flash_stub_refused++;
        return false;
    }
    if (flash_stub_fail_after > 0) {
        flash_stub_fail_after--;
    }
    in_array("flash_write()", address, length);
    memcpy(&flash[address], data, length);
    flash_stub_writes++;
    return true;
}

void flash_batch_start(void) {}
bool flash_batch_end(void) { return !flash_stub_fails; }

// Each saver once (codeplug_init() registers its own again at every call)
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

// The font files' area (font_cjk.c): none there, erased
bool flash_read_raw(uint32_t address, uint8_t *data, uint32_t length)
{
    (void)address;
    memset(data, 0xFF, length);
    return true;
}
