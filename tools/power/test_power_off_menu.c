/*
 * Switched off in a settings menu with a change not confirmed, on the PC: the input task's power off
 * (src/services/input.c, included) with src/services/settings.c, src/drivers/flash.c over a played 25Q128
 * (tools/custom_data/flashsim.c) and the menus' Cancel copy (src/app/config_snapshot.c, its power-off saver). The
 * change goes, as Cancel does, and sector 0x6000 (the settings, the PIN block, our options, the last channels) is
 * left as it was without an erase. A change kept at once is saved, with one erase.
 */

#include <setjmp.h>
#include <stdio.h>
#include <string.h>

#include "input.c"
#include "flashsim.h"
#include "config_snapshot.h"
#include "extra_options.h"
#include "gps.h"
#include "language.h"
#include "list_screen.h"
#include "security.h"
#include "sound.h"
#include "ssb_tx.h"

#define SETTINGS_SECTOR  0x6000U
#define SETTINGS_ADDRESS (SETTINGS_SECTOR + 0x4B) // settings.c's

static int failures;

static void check(const char *what, bool ok)
{
    if (!ok) {
        printf("FAIL %s\n", what);
        failures++;
    }
}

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
void radio_transmit(bool on) { (void)on; } // input.c ends a transmission before the power off
void power_off(void)
{
    cuts++;
    longjmp(cut, 1);
}

/* ---- what config_snapshot.c puts back besides the settings: unchanged here ---- */
sound_tx_tones_t sound_tx_tones;
void sound_tx_tones_changed(void) {}
void sound_tx_tones_save(void) {}
void extra_options_get_block(extra_options_block_t *copy) { memset(copy, 0, sizeof(*copy)); }
void extra_options_set_block(const extra_options_block_t *copy) { (void)copy; }
uint8_t language_get(void) { return 0; }
void language_set(uint8_t index) { (void)index; }
uint8_t display_theme_choice(void) { return 0; }
void display_theme_choose(uint8_t choice) { (void)choice; }
void display_apply_brightness(void) {}
bool security_boot_pin_on(void) { return false; }
bool security_lock_pin_on(void) { return false; }
void security_set_boot_pin(bool on) { (void)on; }
void security_set_lock_pin(bool on) { (void)on; }
bool ui_list_places_kept(void) { return false; }
void ui_list_places_keep(bool keep) { (void)keep; }
void gps_set_enabled(bool on) { (void)on; }
volatile uint8_t ssb_tx_enabled; // ssb_tx.c's, off at every start
void (*ui_list_settings_take)(void);
void (*ui_list_settings_restore)(void);
void (*ui_list_settings_drop)(void);

/* ---- what input.c calls besides, never reached before the power off ---- */
uint32_t keys_read_keypad(void) { return 0; }
uint32_t keys_read_buttons(void) { return 0; }
bool ui_post(const ui_event_t *ev) { (void)ev; return true; }
void idle_activity(void) {}
void radio_eco_activity(void) {}
void radio_vox_key(bool ptt_held) { (void)ptt_held; }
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

static uint8_t before[FLASH_SECTOR_SIZE];

static void start(void)
{
    flashsim_reset();
    flash_init();
    settings_load();
    memcpy(before, &flashsim_memory[FLASH_WINDOW_BASE + SETTINGS_SECTOR], sizeof(before));
}

// the switch turned off: the erases the input task's power off made
static unsigned switch_off(void)
{
    unsigned erases = flashsim_erases;

    if (setjmp(cut) == 0) {
        input_task(NULL);
    }
    return flashsim_erases - erases;
}

int main(void)
{
    settings_t stored;
    uint8_t was;
    unsigned erases;

    config_snapshot_init();

    // a settings list, an item changed (list.c: the copy taken, the settings changed), switched off without OK
    start();
    was = settings.beep_volume_divider;
    ui_list_settings_take();
    settings.beep_volume_divider = (uint8_t)(was + 1);
    settings_changed();
    erases = switch_off();
    check("menu: the change gone", settings.beep_volume_divider == was);
    check("menu: sector 0x6000 as before",
          memcmp(before, &flashsim_memory[FLASH_WINDOW_BASE + SETTINGS_SECTOR], sizeof(before)) == 0);
    check("menu: no erase at the power off", erases == 0);

    // a change kept at once: saved at the power off, once
    start();
    settings.beep_volume_divider = (uint8_t)(settings.beep_volume_divider + 1);
    settings_changed();
    erases = switch_off();
    check("kept: read back", flash_read(SETTINGS_ADDRESS, (uint8_t *)&stored, sizeof(stored)));
    check("kept: the change saved", stored.beep_volume_divider == settings.beep_volume_divider);
    check("kept: one erase", erases == 1);

    check("cut at each power off", cuts == 2);
    printf("%s\n", failures ? "FAILED" : "all passed");
    return failures ? 1 : 0;
}
