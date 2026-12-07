// The GPIO writes (src/hal/gpio.c) over a model of the three ports' registers. Each write reads its whole 32-pin port
// register and stores it back; an interrupt taken between the load and the store (one that wakes the rf task, priority
// 7, or an HR_C7000 interrupt writing an LED) changes another pin of that port, and the lower writer's store must not
// put the old value back (audit C-10: the PA select 0x23 and LNA 0x22 / 0x24 share port B with the LEDs 32 / 33, the
// key backlight 0x28 and the GPS power 0x2C). The model takes a pending interrupt at the first register access that
// runs with interrupts on, between that access's load and its store, or else when irq_restore() turns them back on.
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "hw.h" // src/hal/hw.h; its REG() replaced below by the model's registers
// src/hal/hal.h with the CPU's interrupt instructions renamed out of the way (never called): the model's own below
#define irq_save    cpu_irq_save
#define irq_restore cpu_irq_restore
#include "hal.h"
#undef irq_save
#undef irq_restore
#include "scenario.h"

uint32_t irq_save(void); // not static: the unprotected gpio.c calls neither
void irq_restore(uint32_t psr);
static volatile uint32_t *reg_cell(uintptr_t a);
#undef REG
#define REG(a) (*reg_cell((uintptr_t)(a)))
#undef RAM_CODE
#define RAM_CODE
#include "gpio.c"

/* ---- the model ---- */
static uint32_t port[3][0x60 / 4]; // A, B, C: DR 0x00, DDR 0x04, INTEN 0x30, EXT 0x50
static uint32_t other;             // any register outside the ports (pins_init(), not run here)
static bool irq_on = true;
static void (*pending)(void);     // the interrupt to take, once
static uint32_t pending_reg;      // at an access to this register with interrupts on
static int taken;                 // interrupts taken
static uint32_t shadow, loaded;   // the interrupted access's load and what its store wrote there
static uint32_t *interrupted;     // its register, stored at the next access or settle()

static uint32_t *reg(uintptr_t a)
{
    static const uintptr_t base[3] = {0x14020000, 0x14100000, 0x14110000};
    for (int p = 0; p < 3; p++) {
        if ((a >= base[p]) && (a < base[p] + sizeof(port[p]))) {
            return &port[p][(a - base[p]) / 4];
        }
    }
    return &other;
}

static void take(void)
{
    void (*isr)(void) = pending;
    pending = NULL;
    irq_on = false; // an interrupt (and the task switch it asks for) runs with interrupts off
    isr();
    irq_on = true;
    taken++;
}

// the interrupted access's store lands now: it writes back its own load, changed by the write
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
    uint32_t *r = reg(a);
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

#define PB_DR    (0x14100000 + 0x00)
#define PB_DDR   (0x14100000 + 0x04)
#define PIN_LED  32   // a lower task's or an interrupt's LED
#define PIN_PA   0x23 // PA_SEL_UHF: the rf task
#define PIN_LNA  0x24 // R5_U_SW: the radio task
#define BIT(pin) GPIO_BIT(pin)

static void setup(void)
{
    memset(port, 0, sizeof(port));
    irq_on = true;
    pending = NULL;
    interrupted = NULL;
    taken = 0;
}

/* ---- what preempts ---- */
static void rf_pa_on(void) { gpio_output(PIN_PA, true); }
static void rf_pa_off(void) { gpio_output(PIN_PA, false); }
static void isr_led_off(void) { gpio_reset(PIN_LED); }
static void lna_input(void) { gpio_input(PIN_LNA); } // a direction changed: gpio_input()'s own read-modify-write

static void arm(void (*isr)(void), uint32_t at)
{
    pending = isr;
    pending_reg = at;
}

/* ---- scenarios ---- */

// each write without an interrupt: its pin's bit alone, interrupts on again after it
static void writes(void)
{
    port[1][0x30 / 4] = BIT(PIN_LED) | BIT(PIN_PA); // their interrupts enabled
    gpio_output(PIN_LED, true);
    check_int("gpio_output(): the LED's bit set, the port's other bits kept", (long)port[1][0], (long)BIT(PIN_LED));
    check_int("gpio_output(): an output", (long)port[1][1], (long)BIT(PIN_LED));
    check_int("gpio_output(): its interrupt off", (long)port[1][0x30 / 4], (long)BIT(PIN_PA));
    gpio_set(PIN_PA);
    check_int("gpio_set(): the PA's bit set", (long)port[1][0], (long)(BIT(PIN_LED) | BIT(PIN_PA)));
    gpio_reset(PIN_LED);
    check_int("gpio_reset(): the LED's bit cleared", (long)port[1][0], (long)BIT(PIN_PA));
    gpio_output(PIN_PA, false);
    check_int("gpio_output(): the PA's bit cleared", (long)port[1][0], 0);
    gpio_input(PIN_LED);
    check_int("gpio_input(): an input, the PA still an output", (long)port[1][1], (long)BIT(PIN_PA));
    check_int("gpio_input(): port A and C untouched", (long)(port[0][0] | port[0][1] | port[2][0] | port[2][1]), 0);
    check("interrupts on again after the writes", irq_on);
}

// a lower task's port-B write interrupted by the rf task's or an interrupt's write to another pin of port B
static void preempted(void)
{
    // the voice task lights the LED (voice_play.c leds_green()); the rf task switches the PA on meanwhile
    arm(rf_pa_on, PB_DR);
    gpio_output(PIN_LED, true);
    settle();
    check("the interrupt taken during gpio_output()", taken == 1);
    check("the PA switched on during gpio_output() kept", port[1][0] & BIT(PIN_PA));
    check("gpio_output(): the LED on", port[1][0] & BIT(PIN_LED));

    // the key backlight on (backlight.c) while the rf task switches the PA off after the burst
    port[1][0] = BIT(PIN_PA);
    arm(rf_pa_off, PB_DR);
    gpio_set(PIN_KEY_BKLIGHT);
    settle();
    check("the interrupt taken during gpio_set()", taken == 2);
    check("the PA switched off during gpio_set() kept", !(port[1][0] & BIT(PIN_PA)));
    check("gpio_set(): the backlight on", port[1][0] & BIT(PIN_KEY_BKLIGHT));

    // the backlight off while an HR_C7000 interrupt turns the LED off (LedWrite)
    port[1][0] = BIT(PIN_LED) | BIT(PIN_KEY_BKLIGHT);
    arm(isr_led_off, PB_DR);
    gpio_reset(PIN_KEY_BKLIGHT);
    settle();
    check("the interrupt taken during gpio_reset()", taken == 3);
    check("the LED turned off during gpio_reset() kept", !(port[1][0] & BIT(PIN_LED)));
    check("gpio_reset(): the backlight off", !(port[1][0] & BIT(PIN_KEY_BKLIGHT)));

    // a pin made an input while the LNA's pin is made one too
    port[1][1] = BIT(PIN_LED) | BIT(PIN_LNA) | BIT(PIN_PA);
    arm(lna_input, PB_DDR);
    gpio_input(PIN_PA);
    settle();
    check("the interrupt taken during gpio_input()", taken == 4);
    check("the direction changed during gpio_input() kept", !(port[1][1] & BIT(PIN_LNA)));
    check("gpio_input(): its pin an input", !(port[1][1] & BIT(PIN_PA)));
    check("interrupts on again after the writes", irq_on);
}

static const scenario_t scenarios[] = {
    {"writes", writes},
    {"preempted", preempted},
    {NULL, NULL},
};

int main(int argc, char **argv) { return check_main(argc, argv, scenarios, setup); }
