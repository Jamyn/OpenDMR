/*
 * tests/hotspot: src/hal/hal.h on the PC, the include guard the same so the real one (C-SKY psr asm) is never read
 * (tests/hotspot comes first in the includes). hotspot.c uses none of it.
 */
#ifndef DM32_HAL_H
#define DM32_HAL_H

#include <stdint.h>
#include <stdbool.h>

void delay_us(uint32_t us);
void delay_ms(uint32_t ms);

#endif
