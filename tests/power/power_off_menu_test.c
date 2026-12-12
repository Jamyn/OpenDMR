// The input task's power off (src/services/input.c input_task(), included) with the firmware's settings.c, flash.c
// on the flash simulator. A menu's change is kept at once (list.c, no OK / Cancel since #521): switched off in the
// menu it is saved with one erase of sector 0x6000 (the settings with the PIN block, our options and the last
// channels), never two in the cut's 2 s window (audit C-18).
#include <setjmp.h>
#include <stdio.h>
#include <string.h>

#include "input.c"
#include "flashsim.h"
#include "scenario.h"

#define SETTINGS_SECTOR 0x6000U
#define SETTINGS_ADDRESS (SETTINGS_SECTOR + 0x4B) // settings.c's

/* ---- power.c: its savers, as it keeps and runs them; power_off() never returns ---- */
static void (*savers[POWER_OFF_SAVERS])(void);
static jmp_buf cut;
static int cuts;

void power_off_save_register(void (*save)(void))
{
    for (int i = 0; i < POWER_OFF_SAVERS; i++) {
        if ((savers[i] == save) || (savers[i] == NULL)) {
            savers[i] = save;
            return;
        }
    }
}
void power_off_save_all(void)
{
    for (int i = 0; (i < POWER_OFF_SAVERS) && savers[i]; i++) {
        savers[i]();
    }
}
bool power_off_pending(void) { return true; } // the switch turned off
void power_off_begin(void) {} // called by input.c once the power-off waits for the flash (a later change)
void power_off(void)
{
    cuts++;
    longjmp(cut, 1);
}

/* ---- what input.c calls besides, never reached before the power off ---- */
uint32_t keys_read_keypad(void) { return 0; }
uint32_t keys_read_buttons(void) { return 0; }
bool ui_post(const ui_event_t *ev) { (void)ev; return true; }
void idle_activity(void) {}
void radio_eco_activity(void) {}
void radio_vox_key(bool ptt_held) { (void)ptt_held; }
void radio_transmit(bool on) { (void)on; }
void display_light_key(bool sk1_alone) { (void)sk1_alone; }
int32_t rotary_get_count(void) { return 0; }
int battery_percent(void) { return 0; }
uint32_t datetime_now(void) { return 0; }
uint32_t systime_get_ms(void) { return 0; }
volatile uint32_t systime_app_passes;
bool idle_check_1s(void) { return false; }
void display_light_tick(uint32_t elapsed_ms) { (void)elapsed_ms; }
void aprs_tick(void) {}
void aprs_heard_tick(void) {}
void sms_tick(void) {}
TickType_t xTaskGetTickCount(void) { return 0; }
BaseType_t xTaskDelayUntil(TickType_t *const prev, const TickType_t inc) { (void)prev; (void)inc; return pdTRUE; }
TaskHandle_t xTaskCreateStatic(TaskFunction_t f, const char *const name, const configSTACK_DEPTH_TYPE depth, void *const arg,
                               UBaseType_t prio, StackType_t *const stack, StaticTask_t *const tcb)
{
    (void)f; (void)name; (void)depth; (void)arg; (void)prio; (void)stack; (void)tcb;
    return NULL;
}

/* ---- scenarios ---- */

static uint8_t before[FLASH_SECTOR_SIZE];

// A radio whose settings are in the flash
static void setup(void)
{
    flashsim_reset();
    flash_init();
    settings_load();
    memcpy(before, &flashsim_memory[FLASH_WINDOW_BASE + SETTINGS_SECTOR], sizeof(before));
}

static void switch_off(void)
{
    flashsim_reset_counters();
    if (setjmp(cut) == 0) {
        input_task(NULL);
    }
    check_int("cut once", cuts, 1);
}

static bool sector_as_before(void)
{
    return memcmp(before, &flashsim_memory[FLASH_WINDOW_BASE + SETTINGS_SECTOR], sizeof(before)) == 0;
}

// A settings list, an item changed twice before the power off (list.c sets the settings at each step): the last
// value saved, with one erase
static void menu_change_kept(void)
{
    settings_t stored;
    uint8_t was = settings.beep_volume_divider;

    settings.beep_volume_divider = (uint8_t)(was + 1);
    settings_changed();
    settings.beep_volume_divider = (uint8_t)(was + 2);
    settings_changed();
    switch_off();
    check("read back", flash_read(SETTINGS_ADDRESS, (uint8_t *)&stored, sizeof(stored)));
    check("the last value saved", stored.beep_volume_divider == (uint8_t)(was + 2));
    check_int("one erase of sector 0x6000 at the power off", (long)flashsim_erases, 1);
}

// A change kept at once is saved at the power off, once
static void change_kept(void)
{
    settings_t stored;
    uint8_t now = (uint8_t)(settings.beep_volume_divider + 1);

    settings.beep_volume_divider = now;
    settings_changed();
    switch_off();
    check("read back", flash_read(SETTINGS_ADDRESS, (uint8_t *)&stored, sizeof(stored)));
    check("the change saved", stored.beep_volume_divider == now);
    check_int("one erase", (long)flashsim_erases, 1);
}

// Nothing changed: nothing written
static void nothing_changed(void)
{
    switch_off();
    check("sector 0x6000 as before", sector_as_before());
    check_int("no erase", (long)flashsim_erases, 0);
}

static const scenario_t scenarios[] = {
    {"menu_change_kept", menu_change_kept},
    {"change_kept", change_kept},
    {"nothing_changed", nothing_changed},
    {NULL, NULL},
};

int main(int argc, char **argv)
{
    return check_main(argc, argv, scenarios, setup);
}
