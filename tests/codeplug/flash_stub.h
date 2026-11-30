// The codeplug flash as an array, and the RTOS calls src/services/codeplug.c makes, for its PC tests
#ifndef FLASH_STUB_H
#define FLASH_STUB_H

#include <stdbool.h>
#include <stdint.h>

void flash_stub_erase(void);                                       // every octet 0xFF, as a new flash
void flash_stub_put(uint32_t address, const void *data, uint32_t length); // what the CPS would have written
extern bool flash_stub_fails;                                      // flash_read() and flash_write() return false

#endif
