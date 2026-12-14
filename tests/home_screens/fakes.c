// The PC side of everything the channel and VFO screens reach besides the UI stack, the codeplug, the settings, the
// key map, the TX target and the scan (those are the firmware's own): the RTOS queue, the clock, the LCD panel, the
// radio task (what it is tuned to), the sounds, the other screens (only that they were opened), the calls heard.
#include <stdio.h>
#include <string.h>
#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"
#include "home_fakes.h"
#include "cli.h"
#include "panel.h"
#include "framebuffer.h"
#include "radio.h"
#include "sound.h"
#include "systime.h"
#include "custom_data.h"
#include "font_cjk.h"
#include "extra_options.h"
#include "language.h"
#include "battery.h"
#include "datetime.h"
#include "dmr_ids.h"
#include "gps.h"
#include "sms.h"
#include "aprs.h"
#include "aprs_heard.h"
#include "list_screen.h"
#include "menus.h"
#include "number_entry.h"
#include "fm_radio.h"
#include "channel_details.h"
#include "lock_screen.h"
#include "channel_grid.h"
#include "channel_actions.h"
#include "quick_keys.h"
#include "contacts.h"
#include "dual_watch.h"
#include "qso_panel.h"
#include "lockouts.h"
#include "tx_screen.h"
#include "nxdn_id.h"

/* The RTOS: the UI task's queue as a ring; the task itself is never started (ui_unit.c runs its loop) */

static ui_event_t queue_items[64];
static int queue_head;
static int queue_count;
volatile uint32_t xPortSwitchRequired;

QueueHandle_t xQueueGenericCreateStatic(const UBaseType_t length, const UBaseType_t size, uint8_t *storage,
                                        StaticQueue_t *buffer, const uint8_t type)
{
    (void)length;
    (void)size;
    (void)storage;
    (void)type;
    return (QueueHandle_t)buffer;
}

BaseType_t xQueueGenericSend(QueueHandle_t q, const void *const item, TickType_t wait, const BaseType_t position)
{
    (void)q;
    (void)wait;
    (void)position;
    if (queue_count >= (int)(sizeof(queue_items) / sizeof(queue_items[0]))) {
        return pdFALSE;
    }
    memcpy(&queue_items[(queue_head + queue_count) % 64], item, sizeof(ui_event_t));
    queue_count++;
    return pdTRUE;
}

BaseType_t xQueueGenericSendFromISR(QueueHandle_t q, const void *const item, BaseType_t *const woken,
                                    const BaseType_t position)
{
    *woken = pdFALSE;
    return xQueueGenericSend(q, item, 0, position);
}

BaseType_t xQueueReceive(QueueHandle_t q, void *const buffer, TickType_t wait)
{
    (void)q;
    (void)wait;
    if (queue_count == 0) {
        return pdFALSE;
    }
    memcpy(buffer, &queue_items[queue_head], sizeof(ui_event_t));
    queue_head = (queue_head + 1) % 64;
    queue_count--;
    return pdTRUE;
}

TaskHandle_t xTaskCreateStatic(TaskFunction_t code, const char *const name, const uint32_t depth, void *const arg,
                               UBaseType_t priority, StackType_t *const stack, StaticTask_t *const tcb)
{
    (void)code;
    (void)name;
    (void)depth;
    (void)arg;
    (void)priority;
    (void)stack;
    return (TaskHandle_t)tcb;
}

void vPortEnterCritical(void) {}
void vPortExitCritical(void) {}

/* The clock */

uint32_t now_ms = 1000;

uint32_t systime_get_ms(void)
{
    return now_ms;
}

uint32_t systime_get_us(void) { return now_ms * 1000; } // ui.c's frame time
void vTaskDelay(TickType_t ticks) { (void)ticks; }      // ui.c's screenshot hold: never asked for here

/* The LCD (tests/lib/c/lcd_fake.c): each window's flush */

void panel_bus_take(void) {}
void panel_bus_give(void) {}

/* Custom data (the key map, the scan's skip list): blocks in RAM */

static struct {
    uint32_t type;
    uint32_t length;
    uint8_t data[512];
} blocks[4];

uint32_t custom_data_find(uint32_t type, uint32_t *length)
{
    for (int i = 0; i < 4; i++) {
        if (blocks[i].length && (blocks[i].type == type)) {
            *length = blocks[i].length;
            return 0x1000 + (uint32_t)i;
        }
    }
    return 0;
}

bool custom_data_read(uint32_t type, uint8_t *data, uint32_t length)
{
    for (int i = 0; i < 4; i++) {
        if (blocks[i].length && (blocks[i].type == type) && (blocks[i].length == length)) {
            memcpy(data, blocks[i].data, length);
            return true;
        }
    }
    return false;
}

bool custom_data_write(uint32_t type, const uint8_t *data, uint32_t length)
{
    for (int i = 0; (i < 4) && (length <= sizeof(blocks[i].data)); i++) {
        if ((blocks[i].length == 0) || (blocks[i].type == type)) {
            blocks[i].type = type;
            blocks[i].length = length;
            memcpy(blocks[i].data, data, length);
            return true;
        }
    }
    return false;
}

/* The radio task: the channel the UI gives it, and what it hears */

codeplug_channel_t radio_channel;
int radio_tunes;
bool radio_audio;
bool radio_carrier;
bool radio_scanning;

void radio_set_channel(const codeplug_channel_t *channel)
{
    if (channel) {
        radio_channel = *channel;
        radio_tunes++;
    } else {
        memset(&radio_channel, 0, sizeof(radio_channel));
    }
}

int radio_band_of(uint32_t frequency) // the settings' squelch defaults: 0 VHF, 1 220 MHz, 2 UHF
{
    return (frequency >= 40000000) ? 2 : (frequency >= 20000000) ? 1 : 0;
}

int radio_signal_dbm(void) { return -130; }
bool radio_is_receiving(void) { return false; }
bool cli_apply_set(codeplug_channel_t *c) // no cable "set" command waiting
{
    (void)c;
    return false;
}
bool radio_audio_heard(void) { return radio_audio; }
bool radio_has_carrier(void) { return radio_carrier; }
void radio_set_scanning(bool on) { radio_scanning = on; }

// The monitor (#313), as radio.c keeps it: on for an analog channel only, for its frequency and mode
bool monitor_on;
int monitor_calls;
static uint32_t monitor_freq;
static uint8_t monitor_mode;

void radio_monitor(const codeplug_channel_t *channel)
{
    monitor_calls++;
    monitor_on = (channel != NULL) && codeplug_mode_is_analog(channel->mode);
    if (monitor_on) {
        monitor_freq = channel->rx_freq;
        monitor_mode = channel->mode;
    }
}
bool radio_monitoring(void) { return monitor_on; }
bool radio_monitoring_channel(const codeplug_channel_t *channel)
{
    return monitor_on && (channel != NULL) && (channel->rx_freq == monitor_freq) && (channel->mode == monitor_mode);
}

// The P25 talk group followed (lockouts.c): true when one is followed, which the key then locks out
bool followed_group;
int followed_group_calls;
bool followed_group_saved;

bool lockouts_followed_group(bool saved)
{
    followed_group_calls++;
    followed_group_saved = saved;
    return followed_group;
}

uint8_t radio_scan_peak(uint16_t *samples)
{
    *samples = 4;
    return 0;
}

/* Calls heard */

bool dmr_call_on;
dmr_call_t dmr_call_now;
bool p25_call_on;
p25_call_t p25_call_now;
bool nxdn_call_on;
nxdn_call_t nxdn_call_now;
bool m17_call_on;
m17_call_t m17_call_now;
bool ysf_call_on;
bool dstar_call_on;
bool p25_control;

bool dmr_call(dmr_call_t *call)
{
    if (dmr_call_on) {
        *call = dmr_call_now;
    }
    return dmr_call_on;
}

bool p25_radio_call(p25_call_t *out)
{
    if (p25_call_on) {
        *out = p25_call_now;
    }
    return p25_call_on;
}

bool nxdn_radio_call(nxdn_call_t *out)
{
    if (nxdn_call_on) {
        *out = nxdn_call_now;
    }
    return nxdn_call_on;
}

bool m17_radio_call(m17_call_t *out)
{
    if (m17_call_on) {
        *out = m17_call_now;
    }
    return m17_call_on;
}

bool ysf_radio_call(ysf_call_t *out)
{
    if (ysf_call_on) {
        *out = (ysf_call_t){0};
    }
    return ysf_call_on;
}

bool dstar_radio_call(dstar_call_t *out)
{
    if (dstar_call_on) {
        *out = (dstar_call_t){0};
    }
    return dstar_call_on;
}

bool p25_radio_control_heard(void) { return p25_control; }
// The talk group hold (#402): the talk group held (the chip's HOLD), and the key action's calls to the lockouts
uint16_t p25_held_tg;
int hold_key_calls;
uint16_t p25_radio_held_group(void) { return p25_held_tg; }
void lockouts_home_channel(const codeplug_channel_t *channel) { (void)channel; } // lockouts.c: tests/lockouts
bool lockouts_hold_followed_group(void)
{
    hold_key_calls++;
    return true;
}
bool dmr_has_sync(void) { return false; }
bool p25_radio_heard_within(uint32_t ms) { (void)ms; return false; }
uint16_t p25_nac_heard; // p25_radio.c p25_radio_shown_nac() on a channel set to any NAC; 0: the channel's own
uint16_t p25_radio_shown_nac(uint16_t channel_nac) { return p25_nac_heard ? p25_nac_heard : channel_nac; }
// The scan of NXDN, M17, YSF and D-STAR: a frame heard by the receiver of frame_heard_mode
uint8_t frame_heard_mode;
bool dstar_radio_heard_within(uint32_t ms); // not in dstar_radio.h before audit C-05's fix
bool nxdn_radio_heard_within(uint32_t ms) { (void)ms; return frame_heard_mode == CODEPLUG_MODE_NXDN; }
bool m17_radio_heard_within(uint32_t ms) { (void)ms; return frame_heard_mode == CODEPLUG_MODE_M17; }
bool ysf_radio_heard_within(uint32_t ms) { (void)ms; return frame_heard_mode == CODEPLUG_MODE_YSF; }
bool dstar_radio_heard_within(uint32_t ms) { (void)ms; return frame_heard_mode == CODEPLUG_MODE_DSTAR; }

// What tx_target_apply() gives the digital modes
uint32_t dmr_tx_id;
uint8_t ysf_dgid_set;
uint8_t m17_can_set;

void dmr_set_tx_id(uint32_t id) { dmr_tx_id = id; }
uint16_t p25_tg_set; // p25_radio_set_target()'s talk group
void p25_radio_set_target(uint16_t nac, uint16_t tgid)
{
    (void)nac;
    p25_tg_set = tgid;
}
void nxdn_radio_set_target(uint8_t ran, uint16_t src, uint16_t dst, bool individual)
{
    (void)ran;
    (void)src;
    (void)dst;
    (void)individual;
}
void m17_radio_set_can(uint8_t can) { m17_can_set = can; }
void ysf_radio_set_dgid(uint8_t dgid) { ysf_dgid_set = dgid; }
int dstar_via_repeater = -1; // dstar_radio_set_channel(): -1 not called
void dstar_radio_set_channel(bool via_repeater) { dstar_via_repeater = via_repeater; }
uint16_t nxdn_id_get(void) { return 1234; }

// The caller panel: who it shows, in how many frames (drawn once per pass of a frame: ui.c)
char qso_name[48];
int qso_draws;

static void qso(const char *name)
{
    static uint32_t frame;

    snprintf(qso_name, sizeof(qso_name), "%s", name);
    if (frame != ui_frame()) {
        qso_draws++;
    }
    frame = ui_frame();
}

void qso_panel_draw(const dmr_call_t *call, const char *name, uint8_t cc, const char *power)
{
    (void)call;
    (void)cc;
    (void)power;
    qso(name);
}
void qso_panel_draw_p25(const p25_call_t *call, const char *name, const char *power) { (void)call; (void)power; qso(name); }
void qso_panel_draw_nxdn(const nxdn_call_t *call, const char *name, const char *power) { (void)call; (void)power; qso(name); }
void qso_panel_draw_m17(const m17_call_t *call, const char *name, const char *power) { (void)call; (void)power; qso(name); }
void qso_panel_draw_ysf(const ysf_call_t *call, const char *name, const char *power) { (void)call; (void)power; qso(name); }
void qso_panel_draw_dstar(const dstar_call_t *call, const char *name, const char *power) { (void)call; (void)power; qso(name); }

/* Sounds: one array each, so the beep heard can be told */

const int16_t SOUND_KEY[] = {1, 0};
const int16_t SOUND_KEY_LONG[] = {2, 0};
const int16_t SOUND_KEY_FIRST_ITEM[] = {3, 0};
const int16_t SOUND_ACK[] = {4, 0};
const int16_t SOUND_ERROR[] = {5, 0};
const int16_t *last_sound;
int sounds;
const int16_t *sound_history[16]; // the last ones, by sounds % 16

void sound_play(const int16_t *melody)
{
    last_sound = melody;
    sound_history[sounds % 16] = melody;
    sounds++;
}

/* The other screens: only that they were opened, and with what */

const ui_screen_t *entered_screen;
void *entered_arg;

static void fake_enter_ne(void *arg);
static void fake_enter_fm(void *arg);
static void fake_enter_cd(void *arg);
static void fake_enter_grid(void *arg);

static bool fake_handle(const ui_event_t *ev)
{
    if ((ev->type == UI_EVENT_KEY_RELEASE) && (ev->key == UI_KEY_RED)) {
        ui_pop();
    }
    return false;
}

const ui_screen_t number_entry_screen = {.enter = fake_enter_ne, .handle = fake_handle};
const ui_screen_t fm_radio_screen = {.enter = fake_enter_fm, .handle = fake_handle};
const ui_screen_t channel_details_screen = {.enter = fake_enter_cd, .handle = fake_handle};
const ui_screen_t channel_grid_screen = {.enter = fake_enter_grid, .handle = fake_handle};

static void fake_enter(const ui_screen_t *screen, void *arg)
{
    if (arg || (entered_screen != screen)) { // back on top (NULL): not opened again
        entered_screen = screen;
        entered_arg = arg;
    }
}

static void fake_enter_ne(void *arg) { fake_enter(&number_entry_screen, arg); }
static void fake_enter_fm(void *arg) { fake_enter(&fm_radio_screen, arg); }
static void fake_enter_cd(void *arg) { fake_enter(&channel_details_screen, arg); }
static void fake_enter_grid(void *arg) { fake_enter(&channel_grid_screen, arg); }

// The main menu: two pages that are not there yet (list.c shows them as such)
static const ui_item_t menu_items[] = {
    {TEXT_ZONE, ICONS_COUNT, UI_ITEM_SCREEN, NULL, (void *)(uintptr_t)TEXT_ZONE},
    {TEXT_RSSI, ICONS_COUNT, UI_ITEM_SCREEN, NULL, (void *)(uintptr_t)TEXT_RSSI},
};
const ui_list_t main_menu = {TEXT_MENU, menu_items, 2, NULL, NULL};

int dgid_opens;
void (*dgid_set)(uint8_t dgid);

void number_entry_open_dgid(uint8_t current, void (*set)(uint8_t dgid))
{
    (void)current;
    dgid_opens++;
    dgid_set = set;
}

char tx_label[48];
char tx_title[48];
codeplug_channel_t tx_channel;
int tx_opens;

void tx_screen_open(const char *label, const char *title, const codeplug_channel_t *channel)
{
    snprintf(tx_label, sizeof(tx_label), "%s", label);
    snprintf(tx_title, sizeof(tx_title), "%s", title);
    tx_channel = *channel;
    tx_opens++;
}

bool talkaround; // the grid's Direct tile (channel_actions.c)
bool channel_actions_talkaround(void) { return talkaround; }

int contact_list_opens;
bool contact_list_dtmf;

void contacts_open_quick_list(bool dtmf)
{
    contact_list_opens++;
    contact_list_dtmf = dtmf;
}

int aprs_toggles;
int aprs_sends;

void aprs_toggle(void) { aprs_toggles++; }
void aprs_send(void) { aprs_sends++; }
bool aprs_is_active(void) { return false; }
int fake_aprs_unread; // aprs_heard_unread(): the status bar's new APRS stations (#381)
int aprs_heard_unread(void) { return fake_aprs_unread; }

int lock_calls;
bool keypad_locked;

void lock_screen_lock(bool keypad, bool ptt)
{
    (void)ptt;
    lock_calls++;
    keypad_locked = keypad;
}
int auto_lock_calls; // the home screens' auto lock: the PTT as General options have it (lock_screen.c, #442)
void lock_screen_auto_lock(void)
{
    auto_lock_calls++;
    lock_screen_lock(true, true);
}
bool lock_screen_is_keypad_locked(void) { return keypad_locked; }
bool lock_screen_is_ptt_locked(void) { return false; }
bool lock_screen_filter(const ui_event_t *ev) { (void)ev; return false; }

bool quick_keys_home(const ui_event_t *ev) { (void)ev; return false; }

bool dual_watch_on;
int dual_watch_shows;

bool dual_watch_show(void)
{
    dual_watch_shows++;
    return dual_watch_on;
}
void dual_watch_scan_ended(void) {}

/* The status bar's and the text's sources */

uint32_t extra_options;

bool extra_option(uint32_t bit) { return (extra_options & bit) != 0; }
// dmr_ids.c's choice of which modes' callers are looked up, as the firmware has it (the P25 one is an extra option)
bool dmr_ids_lookup_for(uint8_t mode)
{
    return (mode == CODEPLUG_MODE_DMR) || ((mode == CODEPLUG_MODE_P25) && !extra_option(EXTRA_OPTION_NO_P25_ID_LOOKUP));
}
const char *language_string(uint16_t id) { (void)id; return NULL; }
int battery_level = 80;
int battery_percent(void) { return battery_level; }
bool battery_is_low(void) { return false; }
bool gps_has_fix(void) { return false; }
int sms_unread(void) { return 0; }

// The radio options' SSB TX (ssb_tx.c, RAM only, off at every start): USB / LSB transmit only while it is on
volatile uint8_t ssb_tx_enabled;
bool clock_set = true; // the clock set (GPS, the radio info): its time in the top bar
bool datetime_format_local_time(char *buffer, size_t size)
{
    snprintf(buffer, size, "12:34");
    return clock_set;
}

bool font_cjk_get_glyph(uint32_t code, uint8_t ascent, font_cjk_glyph_t *glyph)
{
    (void)code;
    (void)ascent;
    (void)glyph;
    return false;
}
void font_cjk_draw_glyph(int32_t x, int32_t baseline, const font_cjk_glyph_t *glyph, uint16_t colour)
{
    (void)x;
    (void)baseline;
    (void)glyph;
    (void)colour;
}
uint16_t font_cjk_gb2312_to_unicode(uint8_t high, uint8_t low) { (void)high; (void)low; return 0; }
