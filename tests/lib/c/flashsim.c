// The 25Q128 on SPI0 played on the PC (flashsim.h): the commands src/drivers/flash.c sends, a page program only
// clearing bits as the chip does. After a power cut (flashsim_ops_left reaching 0) erases and programs do nothing.
#include <assert.h>
#include <string.h>
#include "flashsim.h"
#include "hal.h"
#include "spi0.h"
#include "FreeRTOS.h"
#include "task.h"
#include "semphr.h"

uint8_t flashsim_memory[FLASH_SIZE];
unsigned flashsim_erases, flashsim_pages;
uint32_t flashsim_erased_from = FLASH_SIZE, flashsim_erased_to;
int flashsim_ops_left = -1;
bool flashsim_busy;
int flashsim_busy_reads, flashsim_erase_busy_reads;
void *flashsim_task;
static uint8_t command;
static uint32_t address;
static bool enabled;

void flashsim_reset_counters(void)
{
    flashsim_erases = flashsim_pages = 0;
    flashsim_erased_from = FLASH_SIZE;
    flashsim_erased_to = 0;
}

void flashsim_reset(void)
{
    memset(flashsim_memory, 0xFF, sizeof(flashsim_memory));
    flashsim_reset_counters();
    flashsim_ops_left = -1;
    flashsim_busy = false;
    flashsim_busy_reads = flashsim_erase_busy_reads = 0;
    command = 0;
    address = 0;
    enabled = false;
}

static bool powered(void)
{
    if (flashsim_ops_left == 0) {
        return false;
    }
    if (flashsim_ops_left > 0) {
        flashsim_ops_left--;
    }
    return true;
}

void gpio_reset(uint32_t pin) { (void)pin; command = 0; }
void gpio_set(uint32_t pin) { (void)pin; }
void gpio_output(uint32_t pin, bool level) { (void)pin; (void)level; }
void gpio_input(uint32_t pin) { (void)pin; }
void delay_us(uint32_t us) { (void)us; }
void spi0_init(void) {}

#define IGNORED 0xEE // a command the busy chip did not take

void spi0_write(const uint8_t *data, uint32_t size)
{
    if (command == IGNORED) {
        return;
    }
    if (command == 0x02) { // page program
        // 1 to 256 bytes from any address; past the page's end the chip wraps to its start (25Q128 datasheet)
        assert(enabled && (size > 0) && (size <= FLASH_PAGE_SIZE));
        if (powered()) {
            uint32_t page = address - (address % FLASH_PAGE_SIZE);
            for (unsigned i = 0; i < size; i++) {
                flashsim_memory[page + ((address + i) % FLASH_PAGE_SIZE)] &= data[i];
            }
            flashsim_pages++;
        }
        enabled = false;
        return;
    }
    assert(command == 0);
    command = data[0];
    if ((flashsim_busy_reads > 0) && (command != 0x05)) {
        command = IGNORED;
        return;
    }
    if (size == 4) {
        address = ((uint32_t)data[1] << 16) | ((uint32_t)data[2] << 8) | data[3];
    }
    if (command == 0x06) {
        enabled = true;
    }
    if (command == 0x20) { // sector erase
        assert(enabled && ((address % FLASH_SECTOR_SIZE) == 0));
        if (powered()) {
            memset(flashsim_memory + address, 0xFF, FLASH_SECTOR_SIZE);
            flashsim_erases++;
            flashsim_busy_reads = flashsim_erase_busy_reads;
            flashsim_erased_from = (address < flashsim_erased_from) ? address : flashsim_erased_from;
            flashsim_erased_to = (address + FLASH_SECTOR_SIZE > flashsim_erased_to) ? address + FLASH_SECTOR_SIZE
                                                                                   : flashsim_erased_to;
        }
        enabled = false;
    }
}

void spi0_read(uint8_t *data, uint32_t size)
{
    if (command == 0x05) { // status register
        assert(size == 1);
        data[0] = (flashsim_busy || (flashsim_busy_reads > 0)) ? 1 : 0;
        if (flashsim_busy_reads > 0) {
            flashsim_busy_reads--;
        }
        return;
    }
    if (command == IGNORED) {
        memset(data, 0xFF, size);
        return;
    }
    if (command == 0x9F) { // JEDEC ID: Winbond 25Q128
        data[0] = 0xEF;
        data[1] = 0x40;
        data[2] = 0x18;
        return;
    }
    assert((command == 0x03) && (size <= FLASH_SIZE - address));
    memcpy(data, flashsim_memory + address, size);
}

// Before the scheduler starts, as in the tests: flash.c takes no mutex
BaseType_t xTaskGetSchedulerState(void) { return taskSCHEDULER_NOT_STARTED; }
QueueHandle_t xQueueCreateMutexStatic(const uint8_t type, StaticQueue_t *q) { (void)type; return (QueueHandle_t)q; }
BaseType_t xQueueTakeMutexRecursive(QueueHandle_t m, TickType_t t) { (void)m; (void)t; assert(false); return pdFALSE; }
BaseType_t xQueueGiveMutexRecursive(QueueHandle_t m) { (void)m; assert(false); return pdFALSE; }
TaskHandle_t xTaskGetCurrentTaskHandle(void) { return (TaskHandle_t)flashsim_task; }
void vPortEnterCritical(void) {}
void vPortExitCritical(void) {}

// debug_log.c's: the lines custom_data.c prints where it fails or repairs, not kept here (a program with the real
// debug_log.c defines FLASHSIM_REAL_DEBUG_LOG)
#ifndef FLASHSIM_REAL_DEBUG_LOG
void debug_log_line(const char *file, int line, const char *format, ...)
{
    (void)file;
    (void)line;
    (void)format;
}
#endif
