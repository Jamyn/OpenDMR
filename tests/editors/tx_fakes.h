// The transmit screen's fakes (tx_fakes.c)
#ifndef TX_FAKES_H
#define TX_FAKES_H

#include <stdbool.h>

#include "radio.h"

extern char fake_tx_log[512]; // the transmitter's changes in order: "on;" "off;" "plain;" "sig <hz1> <hz2>;"
extern uint32_t fake_tx_at[32]; // when each change in fake_tx_log was made (fake_now_ms())
extern radio_tx_check_t fake_tx_check; // radio_tx_check() (fakes.c: sms_screen.c asks it too)
extern bool fake_repeater_failed;
extern bool fake_sound_playing;
extern int fake_aprs_after_ptt;
bool fake_tx_keyed(void);
bool fake_speaker_quiet(void); // no DTMF pair nor 1750 Hz left on the speaker

#endif
