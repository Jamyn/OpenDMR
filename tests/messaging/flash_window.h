// The whole flash window as an array (src/drivers/flash.h), for the messaging tests
#ifndef FLASH_WINDOW_H
#define FLASH_WINDOW_H

#include <stdbool.h>
#include <stdint.h>

void fw_erase(void);                                  // every octet 0xFF, no failure, no guard
void fw_put(uint32_t address, const void *data, uint32_t length);
uint8_t *fw_at(uint32_t address);                     // the octets, to look at what was written
void fw_allow(uint32_t from, uint32_t to);            // reads outside the allowed ranges are counted (none: any)
extern bool fw_fails;                                 // flash_read() and flash_write() fail
extern unsigned fw_stray_reads;                       // reads outside the allowed ranges
extern bool fw_quiet;                                 // counted, not printed (--no-dump)
extern unsigned fw_writes;                            // flash_write() calls that succeeded

#endif
