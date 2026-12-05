// The services and screens below the cable command line (cli_fakes.h): recording fakes. vTaskDelay() is where the
// command line waits for the UI task, so the UI task's part runs there: main.c's event hook, then the home screen.
#include <stdio.h>
#include <string.h>
#include "FreeRTOS.h"
#include "task.h"
#include "cli.h"
#include "settings.h"
#include "scan.h"
#include "tx_target.h"
#include "vfo_screen.h"
#include "channel_screen.h"
#include "extra_options.h"
#include "aprs.h"
#include "aprs_dmr.h"
#include "sms.h"
#include "dmr.h"
#include "trx.h"
#include "trx_spi.h"
#include "rda5807.h"
#include "radio_hooks.h"
#include "systime.h"
#include "language.h"
#include "font_cjk.h"
#include "cli_fakes.h"

fake_t fake;
settings_t settings;
volatile int channel_screen_channel;
scan_skipped_t scan_skipped_channels, scan_skipped_frequencies;

const ui_screen_t channel_screen, vfo_screen, dual_watch_screen, channel_details_screen, fm_radio_screen, gps_screen,
    rssi_screen, satellite_screen, last_heard_screen, number_entry_screen, pin_screen, cps_screen, hotspot_screen,
    message_box_screen, calibration_screen, list_screen, pick_list_screen, key_settings_screen, firmware_info_screen,
    radio_info_screen;

static int ui_taken; // the posted events the fake UI task has seen

void fake_reset(void)
{
    memset(&fake, 0, sizeof(fake));
    memset(&settings, 0, sizeof(settings));
    memset(&scan_skipped_channels, 0, sizeof(scan_skipped_channels));
    memset(&scan_skipped_frequencies, 0, sizeof(scan_skipped_frequencies));
    ui_taken = 0;
    channel_screen_channel = 0;
    fake.ui_running = true;
    fake.top = &vfo_screen;
    fake.vfo_home = true;
    for (int v = 0; v < 2; v++) {
        codeplug_channel_t *c = &fake.vfo[v];

        memset(c, 0xFF, sizeof(c->name));
        c->rx_freq = c->tx_freq = (v == 0) ? 43350000 : 14552000;
        c->mode = CODEPLUG_MODE_FM;
        c->rx_tone = c->tx_tone = CODEPLUG_CSS_NONE;
        c->sql = 5;
        c->not_in_codeplug_flag = 1;
    }
    fake.dual.path[0] = -1;
    fake.dual.path[1] = -2;
    fake.dual.state = "watching";
    fake.state_name = "idle";
    fake.chip_name = "FD6818";
    fake.rf_locked = true;
    fake.aprs_result = 7;
    fake.position_result = true;
    fake.data_result = 9;
    fake.sms_format_kept = true;
    fake.sms_result = true;
    fake.fm_ok = true;
}

/* ---- The UI ---- */

bool ui_post(const ui_event_t *ev)
{
    if ((fake.post_fail_from > 0) && ((fake.posts + 1) >= fake.post_fail_from)) {
        return false;
    }
    if (fake.posts < FAKE_POSTS_MAX) {
        fake.posted[fake.posts++] = *ev;
    }
    return true;
}

void ui_redraw(void)
{
    fake.redraws++;
}

void ui_pop(void)
{
    fake.pops++;
    fake.top = fake.vfo_home ? &vfo_screen : &channel_screen;
}

bool ui_notify(text_id_t line1, text_id_t line2, ui_notice_kind_t kind, uint32_t ms)
{
    fake.notices++;
    fake.notice_line1 = (int)line1;
    fake.notice_line2 = (int)line2;
    fake.notice_kind = (int)kind;
    fake.notice_ms = ms;
    return ui_post(&(ui_event_t){.type = UI_EVENT_NOTICE});
}

const ui_screen_t *ui_top_screen(void)
{
    return fake.top;
}

static bool describe(const char *text, char *out, size_t size)
{
    if (!text) {
        return false;
    }
    snprintf(out, size, "%s", text);
    return true;
}

bool quick_menu_describe(char *out, size_t size)
{
    return describe(fake.quick_menu_text, out, size);
}

bool ui_list_describe(char *out, size_t size)
{
    return describe(fake.list_text, out, size);
}

bool key_settings_describe(char *out, size_t size)
{
    return describe(fake.key_settings_text, out, size);
}

// The UI task's turn: each data event posted goes to main.c's hook, then to the screen on top; the home screens take
// a "set" as vfo_screen.c and channel_screen.c do (UI_DATA_CLI_SET: cli_apply_set() on the VFO or channel shown)
void vTaskDelay(const TickType_t ticks)
{
    fake.delay_ms += ticks;
    while (fake.ui_running && (ui_taken < fake.posts)) {
        const ui_event_t *ev = &fake.posted[ui_taken++];

        cli_ui_event(ev);
        if ((ev->type == UI_EVENT_DATA) && (ev->what & UI_DATA_CLI_SET)) {
            if (fake.top == &vfo_screen) {
                (void)cli_apply_set(&fake.vfo[fake.vfo_current]);
            } else if (fake.top == &channel_screen) {
                (void)cli_apply_set(&fake.channel);
            }
        }
    }
}

/* ---- The home screens, the channel on the radio ---- */

bool vfo_screen_is_home(void)
{
    return fake.vfo_home;
}

int vfo_screen_current(void)
{
    return fake.vfo_current;
}

codeplug_channel_t *vfo_screen_vfo(int vfo)
{
    return &fake.vfo[vfo & 1];
}

void vfo_screen_mark_changed(int vfo)
{
    fake.vfo_marked[vfo & 1]++;
}

int vfo_screen_scanning(void)
{
    return fake.vfo_scanning;
}

int channel_screen_scanning(void)
{
    return fake.channel_scanning;
}

bool radio_get_channel(codeplug_channel_t *channel)
{
    if (fake.no_radio_channel) {
        return false;
    }
    *channel = fake.vfo_home ? fake.vfo[fake.vfo_current] : fake.channel;
    return true;
}

void tx_target_get(const codeplug_channel_t *channel, tx_target_t *target)
{
    (void)channel;
    memset(target, 0, sizeof(*target));
    target->id = fake.target_id;
}

/* ---- The dual watch ---- */

void dual_watch_info(dual_watch_info_t *info)
{
    *info = fake.dual;
}

bool dual_watch_is_on(void)
{
    return fake.dual.on;
}

void dual_watch_set(bool on)
{
    fake.dual_sets++;
    fake.dual.on = on;
}

bool dual_watch_show(void)
{
    fake.dual_shows++;
    fake.top = &dual_watch_screen;
    return true;
}

void dual_watch_paths_changed(void)
{
    fake.dual_paths_changed++;
}

/* ---- The radio ---- */

bool radio_is_receiving(void) { return fake.receiving; }
bool radio_is_transmitting(void) { return fake.transmitting; }
const char *radio_state_name(void) { return fake.state_name; }
int radio_signal_dbm(void) { return fake.dbm; }
uint8_t radio_signal_raw(void) { return fake.signal; }
uint8_t radio_noise(void) { return fake.noise; }
bool radio_rf_on_air(void) { return fake.rf_on_air; }
int scan_skip_count(void) { return fake.skip_count; }
bool trx_locked(void) { return fake.rf_locked; }
const char *trx_chip_name(void) { return fake.chip_name; }

void trx_start_ids(uint16_t *id, uint16_t *reg_3d)
{
    *id = fake.rf_id;
    *reg_3d = fake.rf_3d;
}

radio_request_t radio_aprs_send(const uint8_t *bits, uint16_t bit_count, bool baud300, uint32_t frequency)
{
    fake.aprs_sends++;
    memcpy(fake.aprs_bits, bits, ((bit_count + 7u) / 8u < sizeof(fake.aprs_bits)) ? (bit_count + 7u) / 8u
                                                                                    : sizeof(fake.aprs_bits));
    fake.aprs_bit_count = bit_count;
    fake.aprs_baud300 = baud300;
    fake.aprs_frequency = frequency;
    return fake.aprs_result;
}

radio_request_t radio_data_send(const radio_data_t *burst)
{
    fake.data_sends++;
    fake.data_burst = burst;
    return fake.data_result;
}

uint32_t systime_get_ms(void)
{
    return fake.now_ms;
}

/* ---- APRS, text messages ---- */

uint8_t extra_options_aprs_via(void) { return fake.aprs_via; }
uint32_t extra_options_aprs_dmr_gateway(void) { return fake.aprs_gateway; }

void extra_options_set_aprs_via(uint8_t via)
{
    fake.aprs_via_sets++;
    fake.aprs_via = via;
}

void extra_options_set_aprs_dmr_gateway(uint32_t id)
{
    fake.aprs_gateway_sets++;
    fake.aprs_gateway = id;
}

void aprs_debug_status(uint32_t *flags, int32_t *lat_e7, int32_t *lon_e7)
{
    *flags = fake.aprs_flags;
    *lat_e7 = fake.aprs_lat;
    *lon_e7 = fake.aprs_lon;
}

bool dmr_aprs_send_position(int32_t latitude_e7, int32_t longitude_e7, uint16_t speed_knots, uint16_t course,
                            uint32_t gateway_id, uint32_t source_id)
{
    fake.positions++;
    fake.position_lat = latitude_e7;
    fake.position_lon = longitude_e7;
    fake.position_speed = speed_knots;
    fake.position_course = course;
    fake.position_gateway = gateway_id;
    fake.position_id = source_id;
    return fake.position_result;
}

uint8_t sms_dmr_format(void) { return fake.sms_format; }

void sms_set_dmr_format(uint8_t format)
{
    fake.sms_format_sets++;
    if (fake.sms_format_kept) {
        fake.sms_format = format;
    }
}

bool sms_send(uint32_t dst, bool group, const char *m17_dst, const char *text)
{
    fake.sms_sends++;
    fake.sms_dst = dst;
    fake.sms_group = group;
    snprintf(fake.sms_m17, sizeof(fake.sms_m17), "%s", m17_dst ? m17_dst : "(null)");
    snprintf(fake.sms_text, sizeof(fake.sms_text), "%s", text);
    return fake.sms_result;
}

/* ---- The chips ---- */

uint16_t trx_spi_read(uint8_t reg)
{
    if (fake.spi_reads++ == 0) {
        fake.spi_first = reg;
    }
    fake.spi_last = reg;
    return (uint16_t)(0xA500 | reg); // a value naming its register
}

bool rda5807_read(uint8_t reg, uint16_t *value)
{
    fake.fm_reads++;
    *value = fake.fm_reg[reg];
    return fake.fm_ok;
}

bool rda5807_write(uint8_t reg, uint16_t value)
{
    fake.fm_writes++;
    if (fake.fm_ok) {
        fake.fm_reg[reg] = value;
    }
    return fake.fm_ok;
}

/* ---- Below the codeplug's text: English, no GB2312 names ---- */

const char *language_string(uint16_t id)
{
    (void)id;
    return NULL;
}

uint16_t font_cjk_gb2312_to_unicode(uint8_t high, uint8_t low)
{
    (void)high;
    (void)low;
    return 0;
}
