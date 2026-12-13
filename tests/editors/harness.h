// The editor screens' tests (tests/editors): the real screens, UI framework, widgets, fonts and codeplug on the PC.
#ifndef EDITORS_HARNESS_H
#define EDITORS_HARNESS_H

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "codeplug.h"
#include "flash.h"
#include "flash_window.h"
#include "font.h"
#include "lockouts.h"
#include "radio.h"
#include "sound.h"
#include "ui.h"

/* ---- the flash: tests/lib/c/flash_window.h ---- */

/* ---- the text on the screen (font_unit.c) ---- */
typedef struct {
    int32_t x;
    int32_t y;
    font_align_t align;
    uint16_t colour; // native, as font_draw_text() was given it (0: a switch)
    int32_t width;   // its width in its font (0: a switch)
    char text[64];
} shown_t;
#define SHOWN_MAX 512
extern shown_t shown[SHOWN_MAX];
extern int shown_count;
void shown_add(int32_t x, int32_t y, const char *text, font_align_t align); // a text or a switch drawn

/* ---- the UI framework (ui_unit.c) ---- */
void ui_unit_reset(const ui_screen_t *home);
const int16_t *ui_unit_event(const ui_event_t *ev);
bool ui_unit_timer_running(void);
uint32_t ui_unit_timer_due(void); // systime_get_ms() when the running timer is due
void ui_unit_draw(void);
bool ui_unit_notice(text_id_t *line1, const char **line2);
text_id_t ui_unit_notice_says(void); // the notice's second line, a text id (TEXT_COUNT: no notice, or its own text)
int ui_unit_depth(void);
bool ui_unit_redraw_asked(void); // a screen asked to be drawn again since the last call (then cleared)
int ui_unit_draw_passes(void);   // the last ui_unit_draw(): the screen drawn to hash it, then once per window sent
bool ui_unit_data_posted(uint16_t *what); // the data event ui_post() queued (taken, as the UI task does); false: none

/* ---- checks (harness.c) ---- */
#include "scenario.h"
void check_str(const char *what, const char *got, const char *want);

/* ---- keys: each event through the UI step; beep: the key beep the last one played (NULL: none) ---- */
extern const int16_t *beep;
void press(uint8_t key);
void release(uint8_t key);
void tap(uint8_t key);      // press and release
void sk2_tap(uint8_t key);  // with SK2 held
void hold(uint8_t key);     // press, long press, release
void repeat(uint8_t key);   // an auto repeat (held)
void rotary(int steps);
void timer(void);           // the screen's timer is due
void type(const char *keys); // digits, '*' and '#' tapped
uint8_t digit_key(int digit);

/* ---- the screen as drawn ---- */
void screen(void); // draws the screen on top, the text list from it
bool screen_if_asked(void); // draws it only when a screen asked to be drawn again since (as the UI task); true: drawn
bool screen_has(const char *text);
const char *screen_value(const char *label); // the value of the list row named label; NULL: no such row
const char *screen_row_name(int row);        // the name on list row row (0: the top one); NULL: none
const char *screen_row_number(const char *label); // the number before the list row named label; NULL: none
const char *screen_title(void);
const char *soft_left(void); // the hint bar's: what the menu key does on its left, "" when none
const char *soft_right(void); // what the key on its right does (the knob or the back key)
bool hint_has(const char *text); // a text anywhere in the hint bar (a key's name or what it does)
void screen_dump(void);      // on failure: what was drawn
const char *described_field(const char *described, const char *key); // "" when it is not there

/* ---- the codeplug ---- */
#define CHANNEL_RECORD(n) (0x3790u + ((uint32_t)(n) - 1u) * 56u) // channels 1 - 128: the EEPROM part's bank
#define VFO_RECORD(v)     (0x7590u + (uint32_t)(v) * 56u)
void flash_snapshot(void);
// The octets changed since flash_snapshot() all within [start, start + length); count: how many changed
bool flash_changed_only(uint32_t start, uint32_t length, int *count);
bool flash_byte_changed(uint32_t address);
uint8_t flash_byte(uint32_t address);
void codeplug_fixture(void); // channels 1 - 3, the VFOs, contacts, DTMF contacts, an RX group list, an APRS config
codeplug_channel_t fm_test_channel(const char *name, uint32_t rx, uint32_t tx);
codeplug_channel_t dmr_test_channel(const char *name, uint32_t rx, uint32_t tx);
void put_contact(int index, const char *name, uint32_t id, uint8_t call_type, uint8_t ts_override);
void put_dtmf_contact(int index, const char *name, const char *code);

/* ---- the fakes (fakes.c) ---- */
extern const ui_screen_t fake_home;
void home_channel(int number); // the channel screen at home on channel number
void home_vfo(int vfo);        // the VFO screen at home on VFO vfo
codeplug_channel_t *home_channel_edit(void);
extern codeplug_channel_t fake_vfos[2];
extern int fake_vfo_saves;
extern int fake_vfo_shown;
extern int fake_vfo_left;
extern int fake_tone_scan;
extern int fake_zone_changed;
extern int fake_zone_list_channel;
extern bool fake_dual_watch;
extern int fake_dual_watch_sets;
extern lockout_t fake_lockout;
extern bool fake_lockout_fails;
extern bool fake_lockout_stores; // the skip flag written to the channel
#define FAKE_ALL_SKIP 0x10      // codeplug flag4, channel_details.c FLAG4_ALL_SKIP
extern int fake_settings_saves;
extern bool fake_settings_dirty;
extern uint32_t fake_tx_id;
extern bool fake_tx_private;
extern int fake_tx_sets;
extern int fake_tx_timeslot;
extern int fake_vfo_forgets[2];  // tx_target_vfo_forget() per VFO (#516)
extern int fake_vfo_timeslot[2]; // tx_target_vfo_set_timeslot()'s last timeslot per VFO, 0: none
extern radio_tx_check_t fake_tx_check; // what radio_tx_check() answers
extern int fake_own_id;
extern bool fake_dtmf_ok;
extern uint8_t fake_dtmf[CODEPLUG_DTMF_CODE_LENGTH];
extern int fake_dtmf_sends;
extern uint16_t fake_nxdn_id;
extern int fake_nxdn_sets;
extern uint32_t fake_gateway;
extern int fake_gateway_sets;
extern bool fake_ysf_ok;
extern int fake_ysf_sends;
extern uint8_t fake_ysf_code[CODEPLUG_DTMF_CODE_LENGTH];
extern char fake_dstar_repeater[16];
extern int fake_quick_key_contact;
extern const int16_t *fake_sound; // sound_play() outside the key beeps
extern int fake_radio_sets;         // radio_set_channel() calls (ui_tune(): the channel of the screens)
extern codeplug_channel_t fake_radio_set; // the last channel given (zeroed for NULL)
extern int fake_custom_writes;      // custom_data_write() (kept in RAM, read back by custom_data_read())
void fake_advance_ms(uint32_t ms);  // the clock (systime_get_ms() also moves 10 ms a call, not while drawing)
extern int fake_battery_percent;    // battery_percent(): 80 unless a scenario sets it
extern bool fake_battery_low;       // battery_is_low(): false unless a scenario sets it
extern int fake_aprs_unread;        // aprs_heard_unread(): new APRS stations for the status bar
extern int fake_aprs_seen;          // aprs_heard_seen() calls (the last heard list shown)
extern bool fake_clock_held;        // set while ui_unit_draw() draws: systime_get_ms() moves no clock
extern int fake_windows_sent;       // fb_flush() calls: the windows sent to the LCD
uint32_t fake_now_ms(void);         // the clock, not moved
extern uint32_t fake_keps_address;  // custom_data_find() of the satellites' keps: there in the flash; 0: none
extern uint32_t fake_boot_image_address; // custom_data_find() of the boot image: there in the flash; 0: none
extern uint32_t fake_boot_image_length;
void fakes_reset(void);

/* ---- the scenarios of each file ---- */
extern const scenario_t channel_details_scenarios[];
extern const scenario_t channel_grid_scenarios[];
extern const scenario_t number_entry_scenarios[];
extern const scenario_t contacts_scenarios[];
extern const scenario_t options_scenarios[];
extern const scenario_t pin_lock_scenarios[];
extern const scenario_t keys_heard_scenarios[];
extern const scenario_t sms_scenarios[];
extern const scenario_t qso_panel_scenarios[];
extern const scenario_t tx_screen_scenarios[];
extern const scenario_t satellite_screen_scenarios[];
extern const scenario_t fm_radio_scenarios[];
extern const scenario_t gps_screen_scenarios[];
extern const scenario_t radio_info_scenarios[];
extern const scenario_t cps_screen_scenarios[];
extern const scenario_t hotspot_screen_scenarios[];
extern const scenario_t rssi_screen_scenarios[];
extern const scenario_t boot_screen_scenarios[];
extern const scenario_t zone_list_scenarios[];

#endif
