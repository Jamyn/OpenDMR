// The flash window as an array: reads past it and writes past it stop the test; reads outside the ranges the test
// allows are counted, so a lookup that strays out of its database shows.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "flash.h"
#include "flash_window.h"

static uint8_t flash[FLASH_WINDOW_SIZE];
bool fw_fails;
unsigned fw_stray_reads, fw_writes;
bool fw_quiet;
static struct { uint32_t from, to; } allowed[8];
static int allowed_count;

static void in_array(const char *what, uint32_t address, uint32_t length)
{
    if ((address > sizeof(flash)) || (length > sizeof(flash) - address)) {
        printf("FAIL %s of %u octets at 0x%X: past the flash window\n", what, (unsigned)length, (unsigned)address);
        exit(1);
    }
}

void fw_erase(void)
{
    memset(flash, 0xFF, sizeof(flash));
    fw_fails = false;
    fw_stray_reads = fw_writes = 0;
    allowed_count = 0;
}

void fw_put(uint32_t address, const void *data, uint32_t length)
{
    in_array("test data", address, length);
    memcpy(&flash[address], data, length);
}

uint8_t *fw_at(uint32_t address)
{
    in_array("fw_at()", address, 1);
    return &flash[address];
}

void fw_allow(uint32_t from, uint32_t to)
{
    if (allowed_count < 8) {
        allowed[allowed_count].from = from;
        allowed[allowed_count].to = to;
        allowed_count++;
    }
}

bool flash_read(uint32_t address, uint8_t *data, uint32_t length)
{
    if (fw_fails) {
        return false;
    }
    if ((address > sizeof(flash)) || (length > sizeof(flash) - address)) { // as the flash driver: no data
        if (!fw_quiet) {
            printf("stray read of %u octets at 0x%X: past the window\n", (unsigned)length, (unsigned)address);
        }
        fw_stray_reads++;
        return false;
    }
    if (allowed_count > 0) {
        bool inside = false;
        for (int i = 0; i < allowed_count; i++) {
            inside = inside || ((address >= allowed[i].from) && ((uint64_t)address + length <= allowed[i].to));
        }
        if (!inside) {
            if (!fw_quiet) {
                printf("stray read of %u octets at 0x%X\n", (unsigned)length, (unsigned)address);
            }
            fw_stray_reads++;
        }
    }
    memcpy(data, &flash[address], length);
    return true;
}

bool flash_write(uint32_t address, const uint8_t *data, uint32_t length)
{
    if (fw_fails) {
        return false;
    }
    in_array("flash_write()", address, length);
    memcpy(&flash[address], data, length); // a program ANDs into erased flash; the tests only write where it is erased
    fw_writes++;
    return true;
}
