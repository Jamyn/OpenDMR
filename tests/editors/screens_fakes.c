// What the CPS, hotspot, RSSI and boot screens call beyond fakes.c and settings_fakes.c: the hotspot service, the
// receiver's readings and the display's theme. Each records what the tests check (screens_fakes.h).
#include <string.h>

#include "harness.h"
#include "screens_fakes.h"
#include "radio.h"
#include "sms_fakes.h"

/* ---- the hotspot (services/hotspot.c): wanted when a host talks MMDVM, running from hotspot_start() ---- */

bool fake_hotspot_wanted;
bool fake_hotspot_running;
int fake_hotspot_starts;
int fake_hotspot_stops;
hotspot_status_t fake_hotspot;

bool hotspot_wanted(void) { return fake_hotspot_wanted; }
bool hotspot_active(void) { return fake_hotspot_running; }
void hotspot_start(void)
{
    if (fake_hotspot_running) {
        return; // as hotspot.c: running already, nothing done
    }
    fake_hotspot_starts++;
    fake_hotspot_running = true;
}
void hotspot_stop(void) { fake_hotspot_stops++; } // asks its task to end: it ends later (hotspot.c)
void hotspot_get_status(hotspot_status_t *status) { *status = fake_hotspot; }

/* ---- the receiver (services/radio.c) ---- */

int fake_rx_dbm;
uint8_t fake_rx_raw;
uint8_t fake_rx_noise;
uint8_t fake_rx_signal;
bool fake_rx_open;
int fake_rx_reads;

int radio_signal_dbm(void)
{
    fake_rx_reads++;
    return fake_rx_dbm;
}
uint8_t radio_signal_raw(void) { return fake_rx_raw; }
uint8_t radio_noise(void) { return fake_rx_noise; }
uint8_t radio_signal(void) { return fake_rx_signal; }
bool radio_is_receiving(void) { return fake_rx_open; }
// The channel given: radio_get_channel() of sms_fakes.c, fake_radio_has_channel and fake_radio_channel
uint32_t radio_rx_frequency(void) { return fake_radio_has_channel ? fake_radio_channel.rx_freq : 0; } // as radio.c
bool radio_channel_is_dmr(void) { return fake_radio_has_channel && (fake_radio_channel.mode == CODEPLUG_MODE_DMR); }

/* ---- the display (display.c) ---- */

int fake_theme_applies;
void display_theme_apply(void) { fake_theme_applies++; }

void screens_fakes_reset(void)
{
    fake_hotspot_wanted = false;
    fake_hotspot_running = false;
    fake_hotspot_starts = fake_hotspot_stops = 0;
    memset(&fake_hotspot, 0, sizeof(fake_hotspot));
    fake_hotspot.power_level = -1;
    fake_rx_dbm = -130;
    fake_rx_raw = fake_rx_noise = fake_rx_signal = 0;
    fake_rx_open = false;
    fake_radio_has_channel = false;
    memset(&fake_radio_channel, 0, sizeof(fake_radio_channel));
    fake_rx_reads = 0;
    fake_theme_applies = 0;
}
