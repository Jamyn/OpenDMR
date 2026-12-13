// What the editor screens call besides the UI, the widgets and the codeplug: the home screens, the settings, the
// radio side. Each records what the tests check (harness.h fake_x).
#include <stdio.h>
#include <string.h>

#include "harness.h"
#include "FreeRTOS.h"
#include "task.h"
#include "channel_screen.h"
#include "custom_data.h"
#include "dual_watch.h"
#include "lockouts.h"
#include "settings.h"
#include "sound.h"
#include "vfo_screen.h"
#include "aprs.h"
#include "aprs_heard.h"
#include "battery.h"
#include "datetime.h"
#include "dmr.h"
#include "extra_options.h"
#include "gps.h"
#include "language.h"
#include "menus.h"
#include "nxdn_id.h"
#include "panel.h"
#include "quick_keys.h"
#include "radio.h"
#include "sms.h"
#include "systime.h"
#include "tx_screen.h"
#include "tx_target.h"
#include "ysf_radio.h"

/* ---- the home screens (channel_screen.c, vfo_screen.c) ---- */

static bool home_draw_called;
static void home_draw(void)
{
    home_draw_called = true;
}
const ui_screen_t fake_home = {.draw = home_draw};

volatile int channel_screen_channel;
static bool vfo_home;
static codeplug_channel_t channel_edit; // the channel screen's channel, changed in place by the details
codeplug_channel_t fake_vfos[2];
int fake_vfo_saves;
int fake_vfo_shown;
int fake_vfo_left;
int fake_tone_scan;
int fake_zone_changed;
int fake_zone_list_channel;

// vfo_screen.c's steps (not linked here): the step index means another step in USB and LSB (#471)
static const uint16_t fake_steps[VFO_SCREEN_STEPS] = {250, 500, 625, 1000, 1250, 2500, 3000, 5000};
static const uint16_t fake_ssb_steps[VFO_SCREEN_STEPS] = {10, 50, 100, 250, 500, 625, 900, 1000};

unsigned vfo_screen_step_of(const codeplug_channel_t *v)
{
    unsigned index = (v->vfo_flag5 >> 4) % VFO_SCREEN_STEPS;

    return codeplug_mode_is_ssb(v->mode) ? fake_ssb_steps[index] : fake_steps[index];
}

void vfo_screen_step_mode_changed(codeplug_channel_t *v, uint8_t old_mode)
{
    if (codeplug_mode_is_ssb(v->mode) != codeplug_mode_is_ssb(old_mode)) {
        v->vfo_flag5 &= (uint8_t)~0xF0;
    }
}

void home_channel(int number)
{
    channel_screen_channel = number;
    vfo_home = false;
}

void home_vfo(int vfo)
{
    vfo_home = true;
    settings.current_vfo_number = (uint8_t)vfo;
}

codeplug_channel_t *home_channel_edit(void)
{
    return &channel_edit;
}

// As channel_screen.c: the channel from the codeplug again (the screen's own key changes forgotten)
codeplug_channel_t *channel_screen_edit(void)
{
    if ((channel_screen_channel <= 0) || !codeplug_get_channel(channel_screen_channel, &channel_edit)) {
        return NULL;
    }
    return &channel_edit;
}
void channel_screen_zone_changed(void) { fake_zone_changed++; }
bool vfo_screen_is_home(void) { return vfo_home; }
int vfo_screen_current(void) { return (settings.current_vfo_number == 1) ? 1 : 0; } // as vfo_screen.c
codeplug_channel_t *vfo_screen_vfo(int vfo) { return &fake_vfos[vfo & 1]; }
void vfo_screen_save(int vfo)
{
    fake_vfo_saves++;
    codeplug_write_vfo(vfo, &fake_vfos[vfo & 1]);
}
// As vfo_screen.c: home first (from the channel grid), then the other home screen
void vfo_screen_show(void)
{
    ui_home();
    fake_vfo_shown++;
    vfo_home = true;
}
void vfo_screen_leave(void)
{
    ui_home();
    fake_vfo_left++;
    vfo_home = false;
}
void vfo_screen_tone_scan(int type) { fake_tone_scan = type; }
#if !defined(SCREENS_ONLY) // its program has the real one (zone_list.c)
void zone_list_add_to(int channel) { fake_zone_list_channel = channel; }
#endif

/* ---- the dual watch, the lockouts ---- */

// As dual_watch.c: on is settings.bitfield_options bit 10 (BIT_DUAL_WATCH), set and cleared with it
#define FAKE_BIT_DUAL_WATCH (1UL << 10)
bool fake_dual_watch;
int fake_dual_watch_sets;
bool dual_watch_is_on(void) { return fake_dual_watch; }
void dual_watch_set(bool on)
{
    fake_dual_watch = on;
    fake_dual_watch_sets++;
    settings_set_option(FAKE_BIT_DUAL_WATCH, on);
}

lockout_t fake_lockout;
bool fake_lockout_fails;
bool fake_lockout_stores;
lockout_t lockouts_current(void) { return fake_lockout; }
bool lockouts_set_current(lockout_t state)
{
    if (fake_lockout_fails) {
        return false;
    }
    fake_lockout = state;
    // lockouts.c writes a memory channel's skip flag itself (outside a zone: All Skip)
    codeplug_channel_t c;
    if (fake_lockout_stores && !vfo_home && codeplug_get_channel(channel_screen_channel, &c)) {
        c.flag4 = (uint8_t)((c.flag4 & ~FAKE_ALL_SKIP) | ((state == LOCKOUT_PERMANENT) ? FAKE_ALL_SKIP : 0));
        return codeplug_write_channel(channel_screen_channel, &c);
    }
    return true;
}

/* ---- the settings (settings.c): in RAM, a save counted ---- */

settings_t settings;
int fake_settings_saves;
bool fake_settings_dirty;
void settings_set_option(uint32_t bit, bool on)
{
    settings.bitfield_options = on ? (settings.bitfield_options | bit) : (settings.bitfield_options & ~bit);
    fake_settings_dirty = true;
}
void settings_changed(void) { fake_settings_dirty = true; }
bool settings_save_if_changed(void)
{
    if (!fake_settings_dirty) {
        return false;
    }
    fake_settings_dirty = false;
    fake_settings_saves++;
    return true;
}
bool settings_valid(void) { return true; }

/* ---- transmitting: the target, DTMF, the own IDs ---- */

uint32_t fake_tx_id;
bool fake_tx_private;
int fake_tx_sets;
int fake_tx_timeslot;
int fake_own_id;
bool fake_dtmf_ok;
uint8_t fake_dtmf[CODEPLUG_DTMF_CODE_LENGTH];
int fake_dtmf_sends;
uint16_t fake_nxdn_id;
int fake_nxdn_sets;
uint32_t fake_gateway;
int fake_gateway_sets;
bool fake_ysf_ok;
int fake_ysf_sends;
uint8_t fake_ysf_code[CODEPLUG_DTMF_CODE_LENGTH];
int fake_quick_key_contact;

void tx_target_set(uint32_t id, bool private_call)
{
    fake_tx_id = id;
    fake_tx_private = private_call;
    fake_tx_sets++;
}
void tx_target_set_timeslot(int timeslot) { fake_tx_timeslot = timeslot; }
// #516: a VFO's details giving way to a changed contact or TG list, and a changed timeslot (VFO A 0, B 1)
int fake_vfo_forgets[2];
int fake_vfo_timeslot[2];
void tx_target_vfo_forget(int vfo) { fake_vfo_forgets[vfo & 1]++; }
void tx_target_vfo_set_timeslot(int vfo, int timeslot) { fake_vfo_timeslot[vfo & 1] = timeslot; }
#if !defined(TX_SCREEN_ONLY) // the transmit screen's program has the real one
bool tx_screen_send_dtmf(const uint8_t *code)
{
    memcpy(fake_dtmf, code, sizeof(fake_dtmf));
    fake_dtmf_sends++;
    return fake_dtmf_ok;
}
#endif
void dmr_set_own_id(uint32_t id) { fake_own_id = (int)id; }
uint16_t nxdn_id_stored(void) { return fake_nxdn_id; }
uint16_t nxdn_id_get(void) { return fake_nxdn_id ? fake_nxdn_id : 1; }
void nxdn_id_set(uint16_t id)
{
    fake_nxdn_id = id;
    fake_nxdn_sets++;
}
uint32_t extra_options_aprs_dmr_gateway(void) { return fake_gateway; }
void extra_options_set_aprs_dmr_gateway(uint32_t id)
{
    fake_gateway = id;
    fake_gateway_sets++;
}
bool ysf_radio_send_dtmf(const uint8_t *code)
{
    memcpy(fake_ysf_code, code, sizeof(fake_ysf_code));
    fake_ysf_sends++;
    return fake_ysf_ok;
}
char fake_dstar_repeater[16] = "VA3BPF B"; // the D-STAR settings' repeater, as dstar_radio.c gives it
void dstar_radio_repeater(char *out, int size) { snprintf(out, (size_t)size, "%s", fake_dstar_repeater); }
bool quick_keys_store_contact(const ui_event_t *ev, int index)
{
    if (ev->type == UI_EVENT_KEY_RELEASE) {
        fake_quick_key_contact = index;
    }
    return false;
}

/* ---- the rest under the widgets: sounds, the clock, the status bar's services, the panel, the stores ---- */

const int16_t SOUND_KEY[] = {1, 0};
const int16_t SOUND_KEY_LONG[] = {2, 0};
const int16_t SOUND_KEY_FIRST_ITEM[] = {3, 0};
const int16_t SOUND_ACK[] = {4, 0};
const int16_t SOUND_ERROR[] = {5, 0};
const int16_t SOUND_NACK[] = {6, 0};
const int16_t *fake_sound;
void sound_play(const int16_t *melody) { fake_sound = melody; }
int fake_radio_sets;
codeplug_channel_t fake_radio_set;
radio_tx_check_t fake_tx_check = RADIO_TX_OK;
radio_tx_check_t radio_tx_check(void) { return fake_tx_check; }
void radio_set_channel(const codeplug_channel_t *channel)
{
    fake_radio_sets++;
    if (channel) {
        fake_radio_set = *channel;
    } else {
        memset(&fake_radio_set, 0, sizeof(fake_radio_set));
    }
}
static uint32_t now_ms;
bool fake_clock_held; // ui_unit_draw(): a frame is drawn at one instant (ui_frame_ms()), its reads move no clock
uint32_t systime_get_ms(void) { return fake_clock_held ? now_ms : (now_ms += 10); }
uint32_t systime_get_us(void) { return now_ms * 1000; } // ui.c's frame time: read only, the clock left alone
void vTaskDelay(TickType_t ticks) { (void)ticks; }      // ui.c's screenshot hold: never asked for here
void fake_advance_ms(uint32_t ms) { now_ms += ms; }
uint32_t fake_now_ms(void) { return now_ms; }
int fake_battery_percent = 80; // the status bar's percentage
int battery_percent(void) { return fake_battery_percent; }
bool fake_battery_low; // battery_is_low()
bool battery_is_low(void) { return fake_battery_low; }
bool datetime_format_local_time(char *buffer, size_t size)
{
    snprintf(buffer, size, "12:00");
    return true;
}
bool gps_has_fix(void) { return false; }
bool aprs_is_active(void) { return false; }
// The APRS stations heard (aprs_heard.c, #381): the status bar's count of new ones, cleared by the last heard list
int fake_aprs_unread;
int fake_aprs_seen;
int aprs_heard_unread(void) { return fake_aprs_unread; }
void aprs_heard_seen(void)
{
    fake_aprs_seen++;
    fake_aprs_unread = 0;
}
const char *language_string(uint16_t id)
{
    (void)id;
    return NULL; // English
}
int fake_windows_sent;                            // fb_flush(): a window of what changed sent to the LCD
void panel_bus_take(void) { fake_windows_sent++; } // the LCD: tests/lib/c/lcd_fake.c
void panel_bus_give(void) {}
// Our own data blocks in RAM (custom_data.c on the flash): a key map saved reads back after a "restart"
static struct {
    uint32_t type, length;
    uint8_t data[512];
} custom[4];
int fake_custom_writes;
uint32_t fake_keps_address;
uint32_t fake_boot_image_address;
uint32_t fake_boot_image_length;
uint32_t custom_data_find(uint32_t type, uint32_t *length)
{
    if ((type == CUSTOM_DATA_TYPE_BOOT_IMAGE) && fake_boot_image_address) { // the boot image in the stub flash
        if (length) {
            *length = fake_boot_image_length;
        }
        return fake_boot_image_address;
    }
    if ((type == CUSTOM_DATA_TYPE_SATELLITE_TLE) && fake_keps_address) { // the satellites' keps in the stub flash
        if (length) {
            *length = 2500;
        }
        return fake_keps_address;
    }
    for (int i = 0; i < 4; i++) {
        if (custom[i].length && (custom[i].type == type)) {
            if (length) {
                *length = custom[i].length;
            }
            return 0x1000u + (uint32_t)i;
        }
    }
    return 0; // *length untouched, as custom_data.c
}
bool custom_data_read(uint32_t type, uint8_t *data, uint32_t length)
{
    for (int i = 0; i < 4; i++) {
        if (custom[i].length && (custom[i].type == type) && (custom[i].length == length)) { // as custom_data.c: the size
            memcpy(data, custom[i].data, length);
            return true;
        }
    }
    return false;
}
bool custom_data_write(uint32_t type, const uint8_t *data, uint32_t length)
{
    int slot = -1;

    for (int i = 0; (i < 4) && (slot < 0); i++) {
        if (!custom[i].length || (custom[i].type == type)) {
            slot = i;
        }
    }
    if ((slot >= 0) && custom[slot].length && (custom[slot].length != length)) {
        return false; // a block keeps its size
    }
    if ((slot < 0) || (length == 0) || (length > sizeof(custom[0].data)) || fw_fails) {
        return false;
    }
    custom[slot].type = type;
    custom[slot].length = length;
    memcpy(custom[slot].data, data, length);
    fake_custom_writes++;
    return true;
}

void fakes_reset(void)
{
    memset(custom, 0, sizeof(custom));
    fake_custom_writes = 0;
    channel_screen_channel = 0;
    vfo_home = false;
    settings.current_vfo_number = 0;
    memset(&channel_edit, 0, sizeof(channel_edit));
    memset(fake_vfos, 0, sizeof(fake_vfos));
    fake_vfo_saves = fake_vfo_shown = fake_vfo_left = 0;
    fake_tone_scan = -1;
    fake_zone_changed = 0;
    fake_zone_list_channel = 0;
    fake_dual_watch = false;
    fake_dual_watch_sets = 0;
    fake_lockout = LOCKOUT_OFF;
    fake_lockout_fails = false;
    fake_lockout_stores = false;
    memset(&settings, 0, sizeof(settings));
    fake_settings_saves = 0;
    fake_settings_dirty = false;
    fake_tx_id = 0;
    fake_tx_private = false;
    fake_tx_sets = 0;
    fake_tx_timeslot = 0;
    fake_tx_check = RADIO_TX_OK;
    fake_own_id = -1;
    fake_dtmf_ok = true;
    memset(fake_dtmf, 0, sizeof(fake_dtmf));
    fake_keps_address = 0;
    fake_boot_image_address = 0;
    fake_boot_image_length = 0;
    fake_dtmf_sends = 0;
    fake_nxdn_id = 0;
    fake_nxdn_sets = 0;
    fake_gateway = 222999;
    fake_gateway_sets = 0;
    fake_ysf_ok = true;
    fake_ysf_sends = 0;
    memset(fake_ysf_code, 0, sizeof(fake_ysf_code));
    fake_quick_key_contact = 0;
    fake_sound = NULL;
    fake_radio_sets = 0;
    memset(&fake_radio_set, 0, sizeof(fake_radio_set));
    home_draw_called = false;
}

// The font files' area (font_cjk.c): none there, erased; flash.c's limits
bool flash_read_raw(uint32_t address, uint8_t *data, uint32_t length)
{
    if ((length == 0) || (address >= FLASH_SIZE) || (length > (FLASH_SIZE - address))) {
        return false;
    }
    memset(data, 0xFF, length);
    return true;
}
