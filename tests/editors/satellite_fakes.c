// Under the real satellite screen (satellite_screen.c, the SATELLITE_SCREEN program): the time shown, APRS, the polar
// plot of the GPS screen (counted: the track is worked out once a pass, #104) and the transmit screen it opens.
#include <string.h>

#include "harness.h"
#include "satellite_fakes.h"

#include "aprs.h"
#include "datetime.h"
#include "frame_values.h"
#include "gps_screen.h"
#include "radio.h"
#include "tx_screen.h"

int32_t fake_shown_offset; // datetime_shown() - datetime_now(): the time zone
bool fake_aprs_sending;
char fake_aprs_satellite[16];
int fake_aprs_satellite_sends;
int fake_sky_points;
codeplug_channel_t fake_tx_channel;
char fake_tx_label[32];
char fake_tx_title[32];
int fake_tx_opens;

uint32_t datetime_shown(void) { return datetime_now() + (uint32_t)fake_shown_offset; }

bool aprs_is_sending(void) { return fake_aprs_sending; }
void aprs_send_satellite(const char *name)
{
    strncpy(fake_aprs_satellite, name, sizeof(fake_aprs_satellite) - 1);
    fake_aprs_satellite_sends++;
}

// APRS receive through the satellite (#381): an APRS configuration named for the satellite turns the receiver on
int fake_aprs_config;          // what aprs_config_find() answers: the configuration's number, 0 none
char fake_aprs_config_name[16]; // the name it was asked for
int fake_aprs_rx_calls;        // radio_aprs_receive() calls
bool fake_aprs_rx_on;          // the last one's on, for RADIO_APRS_RX_SATELLITE
int aprs_config_find(const char *name, codeplug_aprs_config_t *config)
{
    strncpy(fake_aprs_config_name, name, sizeof(fake_aprs_config_name) - 1);
    memset(config, 0, sizeof(*config));
    return fake_aprs_config;
}
void radio_aprs_receive(uint8_t who, bool on)
{
    fake_aprs_rx_calls++;
    if (who == RADIO_APRS_RX_SATELLITE) {
        fake_aprs_rx_on = on;
    }
}

void gps_screen_draw_sky(int32_t cx, int32_t cy, int32_t r, bool labels)
{
    (void)cx;
    (void)cy;
    (void)r;
    (void)labels;
}

void gps_screen_sky_point(int32_t cx, int32_t cy, int32_t r, int32_t azimuth, int32_t elevation, int32_t *x,
                          int32_t *y)
{
    (void)r;
    fake_sky_points++;
    *x = cx + azimuth / 10;
    *y = cy - elevation / 2;
}

void tx_screen_open(const char *label, const char *title, const codeplug_channel_t *channel)
{
    strncpy(fake_tx_label, label, sizeof(fake_tx_label) - 1);
    strncpy(fake_tx_title, title, sizeof(fake_tx_title) - 1);
    fake_tx_channel = *channel;
    fake_tx_opens++;
}

uint32_t fake_sat_rx_frequency;
uint8_t fake_sat_signal;
bool fake_sat_transmitting;
bool fake_sat_receiving;
uint32_t radio_rx_frequency(void) { return fake_sat_rx_frequency; }
uint8_t radio_signal(void) { return fake_sat_signal; }
bool radio_is_transmitting(void) { return fake_sat_transmitting; }
bool frame_receiving(void) { return fake_sat_receiving; }
