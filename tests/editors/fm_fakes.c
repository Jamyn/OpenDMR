// Under the real FM radio screen (fm_radio.c, the FM_RADIO program): the receiver as its API says (fm_broadcast.h;
// fm_broadcast.c has its own tests over the chip, tests/fm), and the channel's busy / quiet.
#include <string.h>

#include "harness.h"
#include "fm_fakes.h"

#include "fm_broadcast.h"
#include "radio.h"

fake_fm_t fake_fm;
bool fake_channel_busy;
bool fake_channel_quiet;

void fake_fm_reset(void)
{
    memset(&fake_fm, 0, sizeof(fake_fm));
    fake_fm.present = true;
    fake_fm.rssi = 50;
    fake_fm.station = true;
    fake_channel_busy = false;
    fake_channel_quiet = true;
}

static uint16_t wrapped(uint16_t to)
{
    return (to < FM_BROADCAST_FREQ_MIN) ? FM_BROADCAST_FREQ_MAX : (to > FM_BROADCAST_FREQ_MAX) ? FM_BROADCAST_FREQ_MIN : to;
}

bool fm_broadcast_start(uint16_t frequency)
{
    if (!fake_fm.present) {
        return false;
    }
    fake_fm.on = true;
    fake_fm.paused = false;
    fake_fm.muted = false;
    fake_fm.frequency = wrapped(frequency);
    fake_fm.starts++;
    return true;
}
void fm_broadcast_stop(void)
{
    fake_fm.on = false;
    fake_fm.seeking = false;
    fake_fm.stops++;
}
void fm_broadcast_pause(bool pause)
{
    if (fake_fm.on) {
        fake_fm.paused = pause;
    }
}
bool fm_broadcast_is_on(void) { return fake_fm.on; }
void fm_broadcast_tune(uint16_t frequency)
{
    fake_fm.frequency = wrapped(frequency);
    fake_fm.seeking = false;
    fake_fm.tunes++;
}
void fm_broadcast_seek(bool up)
{
    fake_fm.seeking = true;
    fake_fm.seek_up = up;
}
void fm_broadcast_get_status(fm_broadcast_status_t *status)
{
    status->frequency = fake_fm.frequency;
    status->rssi = fake_fm.rssi;
    status->stereo = fake_fm.stereo;
    status->station = fake_fm.station;
    status->seeking = fake_fm.seeking;
}
void fm_broadcast_mute(bool mute) { fake_fm.muted = mute; }
bool fm_broadcast_poll_rds(void)
{
    bool changed = fake_fm.rds_changed;
    fake_fm.rds_changed = false;
    return changed;
}
const char *fm_broadcast_rds_name(void) { return fake_fm.on ? fake_fm.name : ""; }
const char *fm_broadcast_rds_text(void) { return fake_fm.on ? fake_fm.text : ""; }

bool radio_channel_busy(void) { return fake_channel_busy; }
bool radio_channel_quiet(void) { return fake_channel_quiet; }
