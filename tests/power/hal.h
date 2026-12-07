/*
 * tests/power: src/hal/hal.h on the PC, the include guard the same so the real one (C-SKY psr asm) is never read
 * (tests/power comes first in the includes). power.c uses gpio_output() and watchdog_stop() only.
 */
#ifndef DM32_HAL_H
#define DM32_HAL_H

#include <stdbool.h>
#include <stdint.h>

void gpio_output(uint32_t pin, bool level);
void watchdog_stop(void);

#endif
