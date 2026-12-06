// The data flash window of src/drivers/flash.h as an array, for the PC tests: flash_read() and flash_write() keep
// flash.c's contract (no data for 0 octets or outside the window), writes are kept as written (flash.c erases and
// reprograms the sector itself), and the power off savers are recorded as power.c does.
#ifndef FLASH_WINDOW_H
#define FLASH_WINDOW_H

#include <stdbool.h>
#include <stdint.h>

void fw_erase(void); // every octet 0xFF, as a new flash: no failure, no allowed range, counters (not batch) at 0
void fw_put(uint32_t address, const void *data, uint32_t length); // what the CPS would have written
void fw_get(uint32_t address, void *data, uint32_t length);       // what is there, read by the test itself
uint8_t *fw_at(uint32_t address);                                 // the octets, to look at or damage in place
void fw_allow_reset(void); // no allowed range (any read allowed) until fw_allow() again
void fw_allow(uint32_t from, uint32_t to); // reads outside the allowed ranges are counted (no range: any read)
int fw_power_off(void);                    // the savers registered, as power_off_save_all(); how many ran

extern bool fw_fails;          // flash_read(), flash_write() and flash_batch_end() fail, transfer nothing
extern int fw_fail_after;      // >= 0: that many more flash_write() calls succeed, then they fail
extern int fw_refused;         // the flash_write() calls fw_fail_after refused
extern int fw_writes;          // the flash_write() calls that succeeded
extern unsigned fw_stray_reads; // reads past the window, or outside the allowed ranges
extern uint32_t fw_first_stray; // the address of the first of them
extern unsigned fw_empty_reads; // reads of 0 octets: flash.c refuses them
extern int fw_batch_depth;     // flash_batch_start() calls not yet ended
extern bool fw_quiet;          // stray reads counted, not printed (--no-dump)
// Called for each flash_write() inside the window, before any failure, so a test can check what is written where
extern void (*fw_on_write)(uint32_t address, uint32_t length);

#endif
