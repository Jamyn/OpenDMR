/*
 * tests/dmr_call: src/hal/hal.h on the PC, the include guard the same so the real one is never read (tests/dmr_call
 * comes first in the includes). irq_save() / irq_restore() are the C-SKY's psr instructions there: here they count the
 * nesting, so a test sees what runs with interrupts off. The rest is as in src/hal/hal.h.
 */
#ifndef DM32_HAL_H
#define DM32_HAL_H

#include <stdint.h>
#include <stdbool.h>

extern uint32_t clock_sys_hz;
extern uint32_t clock_apb_hz;

void delay_us(uint32_t us);
void delay_ms(uint32_t ms);
void gpio_output(uint32_t pin, bool level);
void gpio_input(uint32_t pin);
void gpio_set(uint32_t pin);
void gpio_reset(uint32_t pin);

void clock_init(void);
void watchdog_start(uint32_t timeout_ms);
void watchdog_feed(void);
void watchdog_stop(void);
void watchdog_reset(void) __attribute__((noreturn));
void pins_init(void);

typedef void (*irq_handler_t)(void);
void irq_init(void);
void irq_register(int irq, irq_handler_t handler);

extern int test_irq_depth; // dmr_call_test.c: > 0 while interrupts are off

static inline uint32_t irq_save(void)
{
    return (uint32_t)test_irq_depth++;
}

static inline void irq_restore(uint32_t psr)
{
    test_irq_depth = (int)psr;
}
void systick_init(uint32_t hz);

void irq_exception(uint32_t number, uint32_t epc, uint32_t epsr, uint32_t lr);

#endif
