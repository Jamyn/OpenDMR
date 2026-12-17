/*
 * tests/battery: src/hal/hal.h on the PC, the include guard the same so the real one (C-SKY psr asm) is never read
 * (tests/battery comes first in the includes). battery.c uses irq_save() and irq_restore() only.
 */
#ifndef DM32_HAL_H
#define DM32_HAL_H

#include <stdint.h>

static inline uint32_t irq_save(void) { return 0; }
static inline void irq_restore(uint32_t psr) { (void)psr; }

#endif
