// The settings screens' fakes (settings_fakes.c): what each records.
#ifndef EDITORS_SETTINGS_FAKES_H
#define EDITORS_SETTINGS_FAKES_H

#include <stdbool.h>
#include <stdint.h>

extern uint8_t fake_theme;
extern int fake_brightness_applied;
extern uint8_t fake_language;
extern int fake_tx_tones_changed;
extern int fake_tx_tones_saves;
extern int fake_tone_tries;
extern int fake_gps_enables;
extern bool fake_gps_on;
extern uint32_t fake_utc;
extern bool fake_cable_recent;
extern int fake_aprs_sends;
extern int fake_target_forgets;
extern int fake_vfo_power;
extern int fake_channel_power_forgets;
extern uint32_t fake_extra_bits;
extern uint8_t fake_aprs_via;
extern int fake_extra_saves;
extern uint8_t fake_p25_hang_stored; // extra_options' P25 voice channel hang byte: its step + 1, 0 erased (#498)
extern uint8_t fake_sat_elevation; // extra_options_sat_elevation(): degrees (20 at the start, as an erased block)

#endif
