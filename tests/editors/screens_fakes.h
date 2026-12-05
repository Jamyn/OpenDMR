// The CPS, hotspot, RSSI and boot screens' fakes (screens_fakes.c): the services under them, each recording its calls.
#ifndef EDITORS_SCREENS_FAKES_H
#define EDITORS_SCREENS_FAKES_H

#include <stdbool.h>
#include <stdint.h>
#include "codeplug.h"
#include "hotspot.h"

/* the hotspot (hotspot.h) */
extern bool fake_hotspot_wanted;
extern bool fake_hotspot_running;
extern int fake_hotspot_starts; // started from not running
extern int fake_hotspot_stops;
extern hotspot_status_t fake_hotspot;

/* the receiver (radio.h) */
extern int fake_rx_dbm;
extern uint8_t fake_rx_raw;
extern uint8_t fake_rx_noise;
extern uint8_t fake_rx_signal;
extern bool fake_rx_open;
// the channel given: sms_fakes.h fake_radio_has_channel, fake_radio_channel (its mode and RX frequency)
extern int fake_rx_reads;                   // radio_signal_dbm() calls

/* the display (display.h) */
extern int fake_theme_applies;

void screens_fakes_reset(void);

#endif
