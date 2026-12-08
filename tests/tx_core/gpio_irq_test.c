/*
 * The GPIO writes (src/hal/gpio.c) on the PC, over a model of the ports' registers. Each write reads its whole 32-pin
 * port register and stores it back. An interrupt taken between the load and the store (one that wakes the rf task, or
 * an HR_C7000 interrupt writing an LED) changes another pin of the same port: the store must not put the old value
 * back. The PA select 0x23 and the LNA 0x24 share port B with the LEDs 32 / 33 and the key backlight 0x28.
 * The model takes a pending interrupt at the first register access made with interrupts on, between that access's load
 * and its store, or else when irq_restore() turns them back on.
 *
 *   python -m pytest tests/firmware/test_gpio.py
 */

#include <stdint.h>
#include <stdio.h>

#include "hw.h" // its REG() replaced below by the model's registers
// hal.h with the CPU's interrupt instructions renamed out of the way (never called): the model's own below
#define irq_save    cpu_irq_save
#define irq_restore cpu_irq_restore
#include "hal.h"
#undef irq_save
#undef irq_restore

uint32_t irq_save(void);
void irq_restore(uint32_t psr);
static volatile uint32_t *reg_cell(uintptr_t a);
#undef REG
#define REG(a) (*reg_cell((uintptr_t)(a)))
#undef RAM_CODE
#define RAM_CODE
#include "gpio.c"

static int failures, checks;
#define CHECK(cond, ...)                                                                                               \
    do {                                                                                                               \
        checks++;                                                                                                      \
        if (!(cond)) {                                                                                                 \
            failures++;                                                                                                \
            printf("  FAIL: ");                                                                                        \
            printf(__VA_ARGS__);                                                                                       \
            printf("\n");                                                                                              \
        }                                                                                                              \
    } while (0)

static uint32_t port_b[0x60 / 4]; // DR 0x00, DDR 0x04, INTEN 0x30
static uint32_t other;            // any other register
static bool irq_on = true;
static void (*pending)(void); // the interrupt to take, once
static uint32_t pending_reg;  // at an access to this register with interrupts on
static int taken;
static uint32_t shadow, loaded; // the interrupted access's load, and its store
static uint32_t *interrupted;   // its register: the store lands at the next access or settle()

static void take(void)
{
    void (*isr)(void) = pending;
    pending = NULL;
    irq_on = false;
    isr();
    irq_on = true;
    taken++;
}

static void settle(void)
{
    if (interrupted && (shadow != loaded)) {
        *interrupted = shadow;
    }
    interrupted = NULL;
}

static volatile uint32_t *reg_cell(uintptr_t a)
{
    settle();
    uint32_t *r = ((a >= 0x14100000) && (a < 0x14100000 + sizeof(port_b))) ? &port_b[(a - 0x14100000) / 4] : &other;
    if (irq_on && pending && (a == pending_reg)) {
        shadow = loaded = *r; // the load, then the interrupt before the store
        take();
        interrupted = r;
        return &shadow;
    }
    return r;
}

uint32_t irq_save(void)
{
    uint32_t was = irq_on;
    irq_on = false;
    return was;
}

void irq_restore(uint32_t psr)
{
    irq_on = psr;
    if (irq_on && pending) {
        take(); // held while interrupts were off
    }
}

#define PB_DR   0x14100000
#define PB_DDR  0x14100004
#define PIN_LED 32
#define PIN_PA  0x23
#define PIN_LNA 0x24

static void rf_pa_on(void)
{
    gpio_output(PIN_PA, true);
}
static void rf_pa_off(void)
{
    gpio_output(PIN_PA, false);
}
static void isr_led_off(void)
{
    gpio_reset(PIN_LED);
}
static void lna_input(void)
{
    gpio_input(PIN_LNA);
}

static void interrupted_by(void (*isr)(void), uint32_t at)
{
    pending = isr;
    pending_reg = at;
}

int main(void)
{
    // the LED lit (a lower task) while the rf task switches the PA on
    interrupted_by(rf_pa_on, PB_DR);
    gpio_output(PIN_LED, true);
    settle();
    CHECK(taken == 1, "gpio_output(): the interrupt taken");
    CHECK(port_b[0] == (GPIO_BIT(PIN_LED) | GPIO_BIT(PIN_PA)), "gpio_output(): port B 0x%08x, the PA's change lost",
          (unsigned)port_b[0]);

    // the key backlight on while the rf task switches the PA off
    port_b[0] = GPIO_BIT(PIN_PA);
    interrupted_by(rf_pa_off, PB_DR);
    gpio_set(PIN_KEY_BKLIGHT);
    settle();
    CHECK(taken == 2, "gpio_set(): the interrupt taken");
    CHECK(port_b[0] == GPIO_BIT(PIN_KEY_BKLIGHT), "gpio_set(): port B 0x%08x, the PA's change lost",
          (unsigned)port_b[0]);

    // the key backlight off while an interrupt turns the LED off
    port_b[0] = GPIO_BIT(PIN_LED) | GPIO_BIT(PIN_KEY_BKLIGHT);
    interrupted_by(isr_led_off, PB_DR);
    gpio_reset(PIN_KEY_BKLIGHT);
    settle();
    CHECK(taken == 3, "gpio_reset(): the interrupt taken");
    CHECK(port_b[0] == 0, "gpio_reset(): port B 0x%08x, the LED's change lost", (unsigned)port_b[0]);

    // a pin made an input while the LNA's pin is made one too
    port_b[1] = GPIO_BIT(PIN_LNA) | GPIO_BIT(PIN_PA);
    interrupted_by(lna_input, PB_DDR);
    gpio_input(PIN_PA);
    settle();
    CHECK(taken == 4, "gpio_input(): the interrupt taken");
    CHECK(port_b[1] == 0, "gpio_input(): port B directions 0x%08x, the LNA's change lost", (unsigned)port_b[1]);
    CHECK(irq_on, "interrupts on again after the writes");

    printf("gpio: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
