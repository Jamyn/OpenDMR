// The satellite screen's fakes (satellite_fakes.c)
#ifndef SATELLITE_FAKES_H
#define SATELLITE_FAKES_H

#include <stdbool.h>
#include <stdint.h>

#include "codeplug.h"

extern int32_t fake_shown_offset;
extern bool fake_aprs_sending;
extern char fake_aprs_satellite[16];
extern int fake_aprs_satellite_sends;
extern int fake_sky_points; // gps_screen_sky_point() calls
extern codeplug_channel_t fake_tx_channel;
extern char fake_tx_label[32];
extern char fake_tx_title[32];
extern int fake_tx_opens;

#endif
