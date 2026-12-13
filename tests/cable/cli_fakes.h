// The firmware around the cable command line (src/app/cli*.c), faked for tests/cable/cli_test.c: each fake records
// what the command line asked of it, and gives back what the test set. The codeplug, its text and the English texts
// are the firmware's own, over tests/lib/c/flash_window.c.
#ifndef CLI_FAKES_H
#define CLI_FAKES_H

#include <stdbool.h>
#include <stdint.h>
#include "ui.h"
#include "radio.h"
#include "dual_watch.h"
#include "ssb_tx.h"
#include "ysf_radio.h"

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
    uint32_t notice_ms;       // as asked
    uint32_t notice_shown_ms; // as ui.c ui_notify() shows it: at most UI_NOTICE_MS_MAX, in 100 ms steps
    // the UI task, run by vTaskDelay() while ui_running: main.c's hook (cli_ui_event()) on the data events posted,
    // then the home screen on top taking a "set" (vfo_screen.c / channel_screen.c)
    bool ui_running;
    uint32_t delay_ms; // vTaskDelay()s, in all
    const ui_screen_t *top;
    const char *channel_grid_text, *list_text, *key_settings_text; // their *_describe(); NULL: not shown
    // the home screens
    bool vfo_home;
    int vfo_current;
    int vfo_scanning, channel_scanning;
    codeplug_channel_t vfo[2];
    int vfo_marked[2]; // vfo_screen_mark_changed() per VFO
    codeplug_channel_t channel; // the channel screen's channel in RAM
    // the channel the radio is on (radio_get_channel()): changed only when the UI task tunes (fake_tune(), as
    // ui.c ui_tune() after each event), never by a screen's own edit
    codeplug_channel_t radio_channel;
    bool no_radio_channel; // radio_get_channel(): false
    uint32_t set_taken_ms;  // delay_ms when a home screen or the hook took a "set" (0: none)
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
    uint32_t aprs_flags;
    int32_t aprs_lat, aprs_lon;
    int aprs_sends;
    uint8_t aprs_bits[64];
    uint16_t aprs_bit_count;
    int aprs_test_flags; // aprs_test_frame(): the flags asked for before the frame
    bool aprs_baud300;
    uint32_t aprs_frequency;
    radio_request_t aprs_result;
    int aprs_rx_calls;   // radio_aprs_receive() (#381)
    uint8_t aprs_rx_who;
    bool aprs_rx_on;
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
    int sms_sends; // sms_send() asked, whatever it answered
    uint32_t sms_dst;
    bool sms_group;
    char sms_m17[32];
    char sms_text[1600];
    bool sms_result; // the radio's answer for a text sms.c takes (sms.c sms_send(): 1 .. SMS_CHARS units)
    // the chips
    int spi_reads;
    uint8_t spi_first, spi_last; // the command octets sent (trx_spi.c: the register with bit 7 set, a read)
    uint16_t fm_reg[256];
    bool fm_ok;
    int fm_reads, fm_writes;
    // radio_ssb_test(): the last test asked for (ssb_off: NULL, back to FM), what it answers
    int ssb_calls;
    bool ssb_off;
    ssb_tx_test_t ssb;
    bool ssb_refuse;
    // ysf_radio_call(): the last YSF call and whether it is on now
    ysf_call_t ysf_call;
    bool ysf_active;
} fake_t;

extern fake_t fake;
extern const uint8_t fake_aprs_test_frame[3]; // aprs_test_frame(): what "aprs beacon FREQ frame" sends

// Everything back as at power on: the VFO screen home with VFO A on 433.500 MHz FM, the UI task running
void fake_reset(void);
// The radio tuned to the home screen's channel (the UI task's ui_tune()); a test calls it after changing one itself
void fake_tune(void);

// The screens SCREENS[] names in cli_ui.c (each its own object, so the state's "screen" names it)
extern const ui_screen_t channel_screen, vfo_screen, dual_watch_screen, channel_details_screen, fm_radio_screen,
    gps_screen, rssi_screen, satellite_screen, last_heard_screen, number_entry_screen, pin_screen, cps_screen,
    hotspot_screen, message_box_screen, calibration_screen, list_screen, pick_list_screen, key_settings_screen,
    firmware_info_screen, radio_info_screen, channel_grid_screen, channel_value_screen, freq_cal_screen;

#endif
