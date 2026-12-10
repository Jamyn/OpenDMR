// What the fakes of tests/home_screens record: the radio's channel, the beeps, the screens opened, the text drawn and
// the LCD; and the knobs a scenario turns (calls heard, the clock).
#ifndef HOME_FAKES_H
#define HOME_FAKES_H

#include <stdbool.h>
#include <stdint.h>
#include "codeplug.h"
#include "dmr.h"
#include "p25_radio.h"
#include "nxdn_radio.h"
#include "m17_radio.h"
#include "ysf_radio.h"
#include "dstar_radio.h"
#include "ui.h"

// the flash and the power off savers: tests/lib/c/flash_window.h
#include "flash_window.h"

// ui_unit.c: the UI task's loop, one step at a time
void ui_unit_begin(void);              // the UI task's start: the home screen entered, the radio tuned
void ui_unit_run(void);                // the events posted, each as the UI task takes it, then the drawing
bool ui_unit_timer_due(uint32_t *due); // the screen's timer runs (when)
void ui_unit_fire_timer(void);         // its time came: the timer event

// font_unit.c and the LCD: the texts of the last frame flushed
#define SHOWN_MAX 160
typedef struct {
    int32_t x;
    int32_t y;
    int32_t end;    // the x after it (font_draw_text()): a text drawn on from there, rows shared, is the same line's
    int32_t bottom; // y + the font's line height
    char text[64];
} shown_t;
extern shown_t shown[SHOWN_MAX];
extern int shown_count;
extern int frames;          // frames drawn (ui_unit.c after draw()), windows sent or not
extern int frames_not_whole; // ui_unit.c: frames whose LCD is not the screen drawn whole (a tile left out)
void shown_frame_done(void); // after draw(): the texts drawn since the last one are the frame's
void shown_whole_begin(void); // a frame drawn whole: its texts noted, hashed and drawn in the windows
int shown_whole_end(void);    // the texts hashed but drawn in no window
#include "lcd_fake.h" // lcd_pixel(), lcd_pixels: tests/lib/c
const shown_t *shown_find(const char *text); // drawn exactly so; NULL: not
bool shown_contains(const char *part);       // in one of the texts
void shown_row(int32_t y, char *out, size_t size); // the texts drawn at y, left to right, joined
void shown_run(const shown_t *first, char *out, size_t size); // first and the texts drawn on from its end, joined
bool shown_joined(const char *text); // drawn so, whole or in parts one after the other (a frequency's large and small)

// fakes.c
extern uint32_t now_ms;
extern codeplug_channel_t radio_channel;
extern int radio_tunes;      // radio_set_channel() calls with a channel
extern bool radio_audio;
extern bool radio_carrier;
extern bool radio_scanning;
extern const int16_t *last_sound;
extern int sounds;
extern const int16_t *sound_history[16];
extern bool dmr_call_on;
extern dmr_call_t dmr_call_now;
extern bool p25_call_on;
extern p25_call_t p25_call_now;
extern bool nxdn_call_on;
extern nxdn_call_t nxdn_call_now;
extern bool m17_call_on;
extern m17_call_t m17_call_now;
extern bool ysf_call_on;
extern bool dstar_call_on;
extern bool p25_control;
extern uint16_t p25_held_tg; // p25_radio_held_group()
extern int hold_key_calls;  // lockouts_hold_followed_group() calls (the key action)
extern uint8_t frame_heard_mode; // the mode whose receiver heard a frame: its *_radio_heard_within() true
extern char qso_name[48];
extern int qso_draws;
extern char tx_label[48];
extern char tx_title[48];
extern codeplug_channel_t tx_channel;
extern int tx_opens;
extern int quick_menu_channel_opens;
extern int quick_menu_vfo_opens;
extern bool talkaround;
extern int contact_list_opens;
extern bool contact_list_dtmf;
extern int aprs_toggles;
extern int aprs_sends;
extern int lock_calls;
extern bool keypad_locked;
extern int dgid_opens;
extern void (*dgid_set)(uint8_t dgid);
extern uint32_t extra_options;
extern const ui_screen_t *entered_screen; // the last fake screen entered
extern void *entered_arg;
extern bool dual_watch_on;
extern int dual_watch_shows;
extern uint32_t dmr_tx_id;
extern uint16_t p25_tg_set; // p25_radio_set_target()'s talk group
extern volatile uint8_t ssb_tx_enabled; // ssb_tx.h: the radio options' SSB TX
extern bool clock_set;      // datetime_format_local_time(): the time known
extern int battery_level;   // battery_percent()
extern uint8_t ysf_dgid_set;
extern uint8_t m17_can_set;
extern bool monitor_on;
extern int monitor_calls;
extern bool followed_group;
extern int followed_group_calls;
extern bool followed_group_saved;
extern int dstar_via_repeater;

#endif
