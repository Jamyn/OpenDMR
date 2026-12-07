// src/services/power.c on the PC: the power switch read by the 1 ms interrupt (power_check_1ms()) and the input
// task's power_off(), with the GPIO pins faked and recorded. A power cut must not land in a flash write: the forced
// cut waits while the input task saves (power_off_begin()), and power_off() takes the flash before it cuts (audit
// C-02: a cut after an erase of sector 0x6000 loses the settings, the PIN block, the options and the last channels).
#include <setjmp.h>
#include <stdio.h>

#include "hw.h"
#undef GPIO_EXT
#define GPIO_EXT(pin) (switch_off ? GPIO_BIT(PIN_PWR_SWCHECK) : 0u) // PWR_SWCHECK reads 1 with the switch off
#undef RAM_CODE
#define RAM_CODE
static bool switch_off;

#include "power.c"
#include "scenario.h"

// in the fix only (develop has neither): weak, so the test builds and fails on develop
void power_off_begin(void) __attribute__((weak));

static int seq, cut_at = -1, flash_at = -1, ms;
static jmp_buf cut;
static bool in_power_off;

void gpio_output(uint32_t pin, bool level)
{
    if ((pin == PIN_PWR_SW) && !level && (cut_at < 0)) {
        cut_at = seq++;
        if (in_power_off) {
            longjmp(cut, 1); // power_off() never returns
        }
    }
}
void watchdog_stop(void) {}
void flash_hold(void) { flash_at = seq++; } // flash.c: the flash lock taken for good

static void reset(void)
{
    seq = 0;
    cut_at = flash_at = -1;
    ms = 0;
    switch_off = false;
    power_check_1ms();
}

static void tick(int n)
{
    for (int i = 0; i < n; i++) {
        ms++; // this call's ms since the switch went off
        power_check_1ms();
        if (cut_at >= 0) {
            return;
        }
    }
}

// The switch turned off: asked for at 50 ms; the input task's saves begin; the interrupt's forced cut at 2050 ms
// must wait for them, but not without end (a backstop below the watchdog's stall)
static void cut_while_saving(void)
{
    reset();
    switch_off = true;
    tick(50);
    check("asked for after the debounce", power_off_pending());
    void (*volatile begin)(void) = power_off_begin; // NULL on develop
    if (begin) {
        begin();
    }
    tick(2000);
    check("not cut at 2050 ms while saving", cut_at < 0);
    tick(5000);
    check("cut in the end while saving", cut_at >= 0);
    check("the backstop below 5 s", ms <= 5000);
}

// No save begun (the tasks stalled): the forced cut at 2050 ms as before
static void cut_when_stalled(void)
{
    reset();
    switch_off = true;
    tick(3000);
    check_int("cut at 2050 ms", ms, 2050);
}

// power_off(): a write another task has begun ends first (the flash taken), then the power is cut
static void power_off_takes_flash(void)
{
    reset();
    in_power_off = true;
    if (setjmp(cut) == 0) {
        power_off();
    }
    in_power_off = false;
    check("cut", cut_at >= 0);
    check("the flash taken before the cut", (flash_at >= 0) && (flash_at < cut_at));
}

static const scenario_t scenarios[] = {
    {"cut_while_saving", cut_while_saving},
    {"cut_when_stalled", cut_when_stalled},
    {"power_off_takes_flash", power_off_takes_flash},
    {NULL, NULL},
};

int main(int argc, char **argv)
{
    return check_main(argc, argv, scenarios, NULL);
}
