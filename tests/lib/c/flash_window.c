// The data flash window as an array (flash_window.h). flash_batch_start() / flash_batch_end() do not defer the
// writes as flash.c does: each write is kept at once.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "flash.h"
#include "flash_window.h"
#include "power.h"

static uint8_t flash[FLASH_WINDOW_SIZE];
bool fw_fails;
int fw_fail_after = -1;
int fw_refused, fw_writes;
static bool batch_dirty; // a write since the outermost flash_batch_start()
unsigned fw_stray_reads, fw_empty_reads;
uint32_t fw_first_stray;
int fw_batch_depth;
bool fw_quiet;
void (*fw_on_write)(uint32_t address, uint32_t length);

static struct { uint32_t from, to; } allowed[8];
static int allowed_count;
static void (*savers[POWER_OFF_SAVERS])(void);

static bool in_window(uint32_t address, uint32_t length)
{
    return (address < sizeof(flash)) && (length <= sizeof(flash) - address);
}

// The test's own accesses, and flash_write(): flash.c refuses a write past the window, which no firmware path asks
// for, so one stops the test rather than pass unseen
static void in_array(const char *what, uint32_t address, uint32_t length)
{
    if (!in_window(address, length)) {
        printf("FAIL %s of %u octets at 0x%X: past the flash window\n", what, (unsigned)length, (unsigned)address);
        exit(1);
    }
}

void fw_erase(void)
{
    memset(flash, 0xFF, sizeof(flash));
    fw_fails = false;
    fw_fail_after = -1;
    fw_refused = fw_writes = 0;
    fw_stray_reads = fw_empty_reads = 0;
    allowed_count = 0;
}

void fw_put(uint32_t address, const void *data, uint32_t length)
{
    in_array("fw_put()", address, length);
    memcpy(&flash[address], data, length);
}

void fw_get(uint32_t address, void *data, uint32_t length)
{
    in_array("fw_get()", address, length);
    memcpy(data, &flash[address], length);
}

uint8_t *fw_at(uint32_t address)
{
    in_array("fw_at()", address, 1);
    return &flash[address];
}

void fw_allow_reset(void)
{
    allowed_count = 0;
}

void fw_allow(uint32_t from, uint32_t to)
{
    if (allowed_count >= (int)(sizeof(allowed) / sizeof(allowed[0]))) {
        printf("FAIL fw_allow(): more than %d ranges\n", allowed_count);
        exit(1);
    }
    allowed[allowed_count].from = from;
    allowed[allowed_count].to = to;
    allowed_count++;
}

static void stray(const char *where, uint32_t address, uint32_t length)
{
    if (!fw_quiet) {
        printf("stray read of %u octets at 0x%X%s\n", (unsigned)length, (unsigned)address, where);
    }
    if (fw_stray_reads++ == 0) {
        fw_first_stray = address;
    }
}

// flash.c: false outside the window (in_window()) and for 0 octets (flash_read_raw()); a stray read is counted
// whatever its length
bool flash_read(uint32_t address, uint8_t *data, uint32_t length)
{
    if (!in_window(address, length)) {
        stray(": past the window", address, length);
        return false;
    }
    if (allowed_count > 0) {
        bool inside = false;
        for (int i = 0; i < allowed_count; i++) {
            inside = inside || ((address >= allowed[i].from) && ((uint64_t)address + length <= allowed[i].to));
        }
        if (!inside) {
            stray("", address, length);
        }
    }
    if (length == 0) {
        fw_empty_reads++;
        return false;
    }
    if (fw_fails) {
        return false;
    }
    memcpy(data, &flash[address], length);
    return true;
}

// flash.c: true for 0 octets inside the window, the chip not touched (no failure); seen and counted all the same
bool flash_write(uint32_t address, const uint8_t *data, uint32_t length)
{
    in_array("flash_write()", address, length);
    if (fw_on_write) {
        fw_on_write(address, length);
    }
    if (length == 0) {
        fw_writes++;
        return true;
    }
    if (fw_fails) {
        return false;
    }
    if (fw_fail_after == 0) {
        fw_refused++;
        return false;
    }
    if (fw_fail_after > 0) {
        fw_fail_after--;
    }
    memcpy(&flash[address], data, length);
    batch_dirty = batch_dirty || (fw_batch_depth > 0); // a refused write leaves nothing to program
    fw_writes++;
    return true;
}

void flash_batch_start(void)
{
    fw_batch_depth++;
}

// flash.c programs the batch's last sector here, if a write left one to program: an injected failure shows here too.
// Writes are seen at once (flash.c keeps them in its sector buffer until then); an erase that fails is not modelled
bool flash_batch_end(void)
{
    bool dirty = batch_dirty;
    if (--fw_batch_depth == 0) {
        batch_dirty = false;
    }
    return !dirty || (!fw_fails && (fw_fail_after != 0));
}

// power.c's: each saver once (codeplug_init() registers its own again at every call)
void power_off_save_register(void (*save)(void))
{
    for (int i = 0; i < POWER_OFF_SAVERS; i++) {
        if ((savers[i] == save) || (savers[i] == NULL)) {
            savers[i] = save;
            return;
        }
    }
}

int fw_power_off(void)
{
    int i;

    for (i = 0; (i < POWER_OFF_SAVERS) && savers[i]; i++) {
        savers[i]();
    }
    return i;
}
