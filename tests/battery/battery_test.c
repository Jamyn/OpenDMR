// src/services/battery.c on the PC: the percentage against a faked ADC. #588: the average of a draining battery stopped
// up to 0.1 V above the reading, so a restart (which takes the reading as it is) dropped the percentage by 5 to 6.
#include <stdio.h>
#include <stdlib.h>

#include "hw.h"
#undef RAM_CODE
#define RAM_CODE

#include "battery.c"
#include "scenario.h"

settings_t settings;
static uint32_t ms;
static int adc;
static bool transmitting;

uint32_t systime_get_ms(void) { return ms; }
bool radio_is_transmitting(void) { return transmitting; }
uint16_t adc_read_battery(void) { return (uint16_t)adc; }

static void seconds(int n)
{
    for (int i = 0; i < n; i++) {
        battery_sample_1s();
    }
}

static int restart(int counts)
{
    adc = counts;
    ms = 0;
    low_state = false;
    tx_hold_s = 0;
    battery_sample_1s();
    ms = 2000;
    return battery_percent();
}

static void setup(void)
{
    settings.battery_calibration = 0x75; // no correction
    transmitting = false;
    srand(1);
}

// 8.2 V to 6.4 V (8.2 counts a 0.1 V) and back: 5 minutes at each count, then as after a restart there
static int worst_gap(int from, int to)
{
    int worst = 0;
    int step = (to > from) ? 1 : -1;

    for (int a = from; a != to; a += step) {
        restart(a - (20 * step));
        adc = a;
        seconds(300);
        int running = battery_percent();
        int gap = abs(running - restart(a));

        worst = (gap > worst) ? gap : worst;
    }
    return worst;
}

static void draining(void) { check("running and restarted within 1 % while draining", worst_gap(672, 525) <= 1); }
static void charging(void) { check("running and restarted within 1 % while charging", worst_gap(525, 672) <= 1); }

// A steady battery, the reading 1 count either way: the percentage must not go up and down
static void steady(void)
{
    int most = 0;

    for (int a = 530; a <= 670; a++) {
        int changes = 0;

        restart(a);
        adc = a;
        seconds(300);
        for (int i = 0, last = battery_percent(); i < 3600; i++) {
            adc = a + (rand() % 3) - 1;
            battery_sample_1s();
            changes += (battery_percent() != last) ? 1 : 0;
            last = battery_percent();
        }
        most = (changes > most) ? changes : most;
    }
    check("at most one change an hour", most <= 1);
}

// The warning at 6.7 V as the manual says: on by 6.70 V, not yet at 6.80 V
static void low_warning(void)
{
    restart(600);
    adc = 558;
    seconds(300);
    check("no warning at 6.80 V", !battery_is_low());
    adc = 550;
    seconds(300);
    check("warning at 6.70 V", battery_is_low());
    adc = 574;
    seconds(300);
    check("cleared at 7.00 V", !battery_is_low());
}

// The sag under the PA changes nothing, nor the 3 s after it
static void transmit(void)
{
    int before = restart(630);

    transmitting = true;
    adc = 600;
    seconds(120);
    transmitting = false;
    seconds(3);
    check_int("percentage", battery_percent(), before);
}

int main(int argc, char **argv)
{
    static const scenario_t scenarios[] = {{"draining", draining}, {"charging", charging}, {"steady", steady},
                                           {"low_warning", low_warning}, {"transmit", transmit}, {NULL, NULL}};

    return check_main(argc, argv, scenarios, setup);
}
