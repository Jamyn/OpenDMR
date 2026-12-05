// The firmware around the cable command line (src/app/cli*.c), faked for tests/cable/cli_test.c: each fake records
// what the command line asked of it, and gives back what the test set. The codeplug, its text and the English texts
// are the firmware's own, over tests/codeplug/flash_stub.c.
#ifndef CLI_FAKES_H
#define CLI_FAKES_H

#include <stdbool.h>
#include <stdint.h>
#include "ui.h"
#include "radio.h"
#include "dual_watch.h"

#define FAKE_POSTS_MAX 32

typedef struct {
    // the UI queue (ui_post()): what was posted, in order; post_fail_from: the first post (1 ..) refused, 0 none
    ui_event_t posted[FAKE_POSTS_MAX];
    int posts;
    int post_fail_from;
    int redraws, pops;
    // ui_notify()
    int notices;
    int notice_line1, notice_line2, notice_kind;
    uint32_t notice_ms;
    // the UI task, run by vTaskDelay() while ui_running: main.c's hook (cli_ui_event()) on the data events posted,
    // then the home screen on top taking a "set" (vfo_screen.c / channel_screen.c)
    bool ui_running;
    uint32_t delay_ms; // vTaskDelay()s, in all
    const ui_screen_t *top;
    const char *quick_menu_text, *list_text, *key_settings_text; // their *_describe(); NULL: not shown
    // the home screens
    bool vfo_home;
    int vfo_current;
    int vfo_scanning, channel_scanning;
    codeplug_channel_t vfo[2];
    int vfo_marked[2]; // vfo_screen_mark_changed() per VFO
    codeplug_channel_t channel; // the channel screen's channel in RAM
    bool no_radio_channel;      // radio_get_channel(): false (else the home screen's channel)
    uint32_t target_id;         // tx_target_get()
    // the dual watch
    dual_watch_info_t dual;
    int dual_sets, dual_shows, dual_paths_changed;
    // the radio's state
    bool receiving, transmitting, rf_on_air, rf_locked;
    const char *state_name, *chip_name;
    int dbm, skip_count;
    uint8_t signal, noise;
    uint16_t rf_id, rf_3d;
    // APRS
    uint8_t aprs_via;
    uint32_t aprs_gateway;
    int aprs_via_sets, aprs_gateway_sets;
    uint32_t aprs_flags;
    int32_t aprs_lat, aprs_lon;
    int aprs_sends;
    uint8_t aprs_bits[64];
    uint16_t aprs_bit_count;
    bool aprs_baud300;
    uint32_t aprs_frequency;
    radio_request_t aprs_result;
    int positions;
    int32_t position_lat, position_lon;
    uint16_t position_speed, position_course;
    uint32_t position_gateway, position_id;
    bool position_result;
    // a data burst
    int data_sends;
    const radio_data_t *data_burst;
    radio_request_t data_result;
    uint32_t now_ms; // systime_get_ms()
    // text messages
    uint8_t sms_format;
    bool sms_format_kept; // sms_set_dmr_format() takes the value given
    int sms_format_sets;
    int sms_sends;
    uint32_t sms_dst;
    bool sms_group;
    char sms_m17[32];
    char sms_text[1600];
    bool sms_result;
    // the chips
    int spi_reads;
    uint8_t spi_first, spi_last;
    uint16_t fm_reg[256];
    bool fm_ok;
    int fm_reads, fm_writes;
} fake_t;

extern fake_t fake;

// Everything back as at power on: the VFO screen home with VFO A on 433.500 MHz FM, the UI task running
void fake_reset(void);

// The screens SCREENS[] names in cli_ui.c (each its own object, so the state's "screen" names it)
extern const ui_screen_t channel_screen, vfo_screen, dual_watch_screen, channel_details_screen, fm_radio_screen,
    gps_screen, rssi_screen, satellite_screen, last_heard_screen, number_entry_screen, pin_screen, cps_screen,
    hotspot_screen, message_box_screen, calibration_screen, list_screen, pick_list_screen, key_settings_screen,
    firmware_info_screen, radio_info_screen;

#endif
