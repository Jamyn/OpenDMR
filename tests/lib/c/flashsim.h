// The 25Q128 on SPI0 played on the PC, so src/drivers/flash.c runs unchanged.
#ifndef FLASHSIM_H
#define FLASHSIM_H

#include <stdbool.h>
#include <stdint.h>
#include "flash.h"

extern uint8_t flashsim_memory[FLASH_SIZE];
extern unsigned flashsim_erases, flashsim_pages;
extern uint32_t flashsim_erased_from, flashsim_erased_to; // the erased sectors' span [from, to); none: from > to
extern int flashsim_ops_left; // erases and page programs until the power goes; -1: no cut

extern bool flashsim_busy; // status remains busy, so the driver reports a timeout
// The chip busy for this many more status reads (an erase still running at a reset), every other command ignored
// meanwhile and a read giving 0xFF; an erase sets it to flashsim_erase_busy_reads (0: done at once)
extern int flashsim_busy_reads, flashsim_erase_busy_reads;
extern void *flashsim_task; // xTaskGetCurrentTaskHandle(): the running task, as the test sets it (NULL at first)

void flashsim_reset(void); // all 0xFF, counters zeroed, no cut
void flashsim_reset_counters(void); // the counters and the erased span only, the memory kept

#endif
