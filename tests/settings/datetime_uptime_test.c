/*
 * The clock without a time source, on the PC (src/services/datetime.c): counted from the 1 ms timer after the RTC is
 * read at the start, it keeps counting through the timer's 2^32 wrap (49.7 days) when read each second, as the input
 * task does.
 *
 *   python -m pytest tests/firmware/test_datetime_uptime.py
 */

#include <stdint.h>
#include <stdio.h>

// src/hal/hal.h's irq_save() and irq_restore() are C-SKY instructions: its include guard taken, nothing to mask here
#define DM32_HAL_H
static inline uint32_t irq_save(void) { return 0; }
static inline void irq_restore(uint32_t psr) { (void)psr; }

#include "datetime.c"

static uint32_t now;

/* ---- what datetime.c calls ---- */
settings_t settings;
bool settings_valid(void) { return true; }
uint32_t systime_get_ms(void) { return now; }
void rtc_init(void) {}
bool rtc_read(uint32_t *seconds) { *seconds = 1735689600u; return true; } // 2025-01-01 00:00:00 UTC
bool rtc_write(uint32_t seconds) { (void)seconds; return true; }
void timezone_db_init(const uint8_t *data, uint32_t size) { (void)data, (void)size; }
bool timezone_db_offset(uint32_t utc, int32_t latitude_e5, int32_t longitude_e5, int32_t *seconds)
{
    (void)utc, (void)latitude_e5, (void)longitude_e5, (void)seconds;
    return false;
}
bool extra_option(uint32_t bit) { (void)bit; return false; }
bool gps_position(int32_t *latitude, int32_t *longitude) { (void)latitude, (void)longitude; return false; }
bool position_own(int32_t *latitude_e5, int32_t *longitude_e5) { (void)latitude_e5, (void)longitude_e5; return false; }
const uint8_t timezone_data_start[1];
const uint8_t timezone_data_end[1];

int main(void)
{
    int failures = 0;

    now = 1000;
    datetime_init();

    uint32_t last = datetime_now();

    // 50 days, a read each second
    for (uint32_t s = 1; s <= 50u * 86400u; s++) {
        now += 1000;
        uint32_t t = datetime_now();

        if (t != last + 1) {
            printf("  FAIL: after %u s of uptime the clock went from %u to %u\n", (unsigned)s, (unsigned)last,
                   (unsigned)t);
            failures++;
            break;
        }
        last = t;
    }
    // the sub-second part kept through the base moving up; a time set still counts from then
    now += 999;
    if (datetime_now() != last) {
        printf("  FAIL: the second turned over early\n");
        failures++;
    }
    datetime_set(1800000000u);
    now += 3000000000u; // read again only after 34.7 days
    if (datetime_now() != 1800000000u + 3000000u) {
        printf("  FAIL: %u s after a time set the clock reads %u\n", 3000000u, (unsigned)(datetime_now() - 1800000000u));
        failures++;
    }
    printf("%s\n", failures ? "FAILED" : "ok");
    return failures != 0;
}
