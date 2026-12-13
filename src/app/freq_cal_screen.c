/*
 * Copyright (C) 2026 Junqiang Shi, VA3BPF / BG8AM
 *
 * Redistribution and use in source and binary forms, with or without modification, are permitted provided that the
 * following conditions are met:
 *
 * 1. Redistributions of source code must retain the above copyright notice, this list of conditions and the following
 *    disclaimer.
 *
 * 2. Redistributions in binary form must reproduce the above copyright notice, this list of conditions and the
 *    following disclaimer in the documentation and/or other materials provided with the distribution.
 *
 * 3. Neither the name of the copyright holder nor the names of its contributors may be used to endorse or promote
 *    products derived from this software without specific prior written permission.
 *
 * 4. Use of this source code or binary releases for commercial purposes is strictly forbidden without the written
 *    permission of the copyright holder. This includes, without limitation, incorporation in a commercial product or
 *    incorporation into a product or project which allows commercial use.
 *
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDER AND CONTRIBUTORS "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES,
 * INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
 * DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
 * SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
 * SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY,
 * WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
 * OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */

/*
 * OpenDMR, screen: the frequency calibrated to another station (freq_cal_screen.h). The other station, taken as
 * right, sends FM on the frequency of the channel or VFO under the menu (no speech needed; a CTCSS or DCS tone is
 * fine). Meanwhile the radio receives USB 1.5 kHz under it (receive only), through the CPU (ssb_radio.c): every
 * 0.5 s recording gives one reading of the carrier's offset (freq_cal_estimate()). The median of the last READINGS
 * is the result; the green key adds it to the correction (in ppb, so it holds on every band) and the readings start
 * over on the corrected frequency, to show what is left (within the 10 Hz steps of the tuning). With a correction
 * and no result yet, the green key asks to clear it. Back: the channel as before.
 */

#include <stdio.h>
#include <string.h>
#include "widgets.h"
#include "message_box.h"
#include "list_screen.h"
#include "radio.h"
#include "ssb_radio.h"
#include "systime.h"
#include "freq_cal.h"
#include "freq_cal_screen.h"

#define READINGS     10
#define POLL_MS      100
#define SETTLE_MS    1500 // after the channel is set up or retuned: the receiver's RF gain settled
#define RECORDING_MS 1500 // a recording not done by then: the receiver isn't running, started again
#define RX_ONLY      0x04 // codeplug_channel_t flag4

static struct {
    bool has_channel;
    codeplug_channel_t channel;   // the one measured on: USB 1.5 kHz under the station, receive only
    uint32_t station;             // the station's frequency (10 Hz units)
    int32_t readings[READINGS];   // offsets, 0.01 Hz, the last first
    uint8_t count;                // readings so far (READINGS at most)
    bool carrier;                 // the last recording had one
    bool recording;               // a recording asked for
    uint32_t recording_at;
    uint32_t settled_at;
} fc;

static void start_over(void)
{
    fc.count = 0;
    fc.carrier = false;
    fc.recording = false;
    ssb_radio_tap_left = 0;
    fc.settled_at = systime_get_ms() + SETTLE_MS;
}

static message_box_t clear_question; // shown while it is on top (message_box.h)
static char clear_line[24];

static void enter(void *arg)
{
    if (arg == NULL) {
        ui_timer_start(POLL_MS); // back on top (the question answered): going on
        return;
    }
    fc.has_channel = radio_get_channel(&fc.channel);
    if (fc.has_channel) {
        fc.station = fc.channel.rx_freq;
        fc.channel.mode = CODEPLUG_MODE_USB;
        fc.channel.rx_freq = fc.station - (FREQ_CAL_TONE_HZ / 10);
        fc.channel.tx_freq = fc.channel.rx_freq;
        fc.channel.flag4 |= RX_ONLY;
        fc.channel.rx_tone = CODEPLUG_CSS_NONE;
        fc.channel.tx_tone = CODEPLUG_CSS_NONE;
    }
    start_over();
    ui_timer_start(POLL_MS);
}

// Popped, or covered by the question: the timer stopped (the screen on top would get it: the message box takes a timer
// as its answer, yes)
static void leave(void)
{
    ui_timer_stop();
    fc.recording = false;
    ssb_radio_tap_left = 0;
}

static const codeplug_channel_t *channel(void)
{
    return fc.has_channel ? &fc.channel : NULL;
}

// The readings sorted (a copy): the median and the spread
static void summary(int32_t *median, int32_t *spread)
{
    int32_t sorted[READINGS];

    for (int i = 0; i < fc.count; i++) {
        int j = i - 1;

        for (; (j >= 0) && (sorted[j] > fc.readings[i]); j--) {
            sorted[j + 1] = sorted[j];
        }
        sorted[j + 1] = fc.readings[i];
    }
    *median = sorted[fc.count / 2];
    *spread = sorted[fc.count - 1] - sorted[0];
}

// 0.01 Hz at the station's frequency in ppb
static int32_t to_ppb(int32_t centihz)
{
    return (int32_t)(((int64_t)centihz * 10000000LL) / ((int64_t)fc.station * 10));
}

static void poll(void)
{
    uint32_t now = systime_get_ms();

    if (!fc.has_channel || ((int32_t)(now - fc.settled_at) < 0)) {
        return;
    }
    if (fc.recording && (ssb_radio_tap_left == 0)) {
        int32_t offset;

        fc.recording = false;
        fc.carrier = freq_cal_estimate(ssb_radio_tap_out, SSB_RADIO_TAP, &offset);
        if (fc.carrier) {
            memmove(&fc.readings[1], &fc.readings[0], (READINGS - 1) * sizeof(fc.readings[0]));
            fc.readings[0] = offset;
            if (fc.count < READINGS) {
                fc.count++;
            }
        }
        ui_redraw();
    }
    if (fc.recording && ((now - fc.recording_at) >= RECORDING_MS)) {
        fc.recording = false; // the receiver wasn't running: asked again
    }
    if (!fc.recording) {
        fc.recording = true;
        fc.recording_at = now;
        ssb_radio_tap_left = SSB_RADIO_TAP;
    }
}

static void save(void)
{
    int32_t median;
    int32_t spread;

    summary(&median, &spread);
    if (freq_cal_set_ppb(freq_cal_ppb() + to_ppb(median))) {
        ui_notify(TEXT_FREQ_CAL_SAVED, TEXT_COUNT, UI_NOTICE_OK, 2000);
    } else {
        ui_notify(TEXT_FREQ_CAL_TOO_FAR, TEXT_COUNT, UI_NOTICE_ERROR, 3000);
    }
    radio_retune();
    start_over();
}

static void format_signed(char *out, size_t size, int32_t hundredths, const char *unit);

static void clear_answered(bool yes)
{
    if (yes) {
        (void)freq_cal_set_ppb(0);
        radio_retune();
        start_over();
    }
}

static void ask_clear(void)
{
    format_signed(clear_line, sizeof(clear_line), freq_cal_ppb() / 10, "ppm");
    clear_question = (message_box_t){.title = text(TEXT_FREQ_CAL),
                                     .line1 = text(TEXT_FREQ_CAL_CLEAR_ASK),
                                     .line2 = clear_line,
                                     .buttons = MESSAGE_BOX_YES_NO,
                                     .answered = clear_answered};
    ui_push(&message_box_screen, &clear_question);
}

static bool handle(const ui_event_t *ev)
{
    if (ev->type == UI_EVENT_TIMER) {
        poll();
        ui_timer_start(POLL_MS);
        return false;
    }
    if ((ev->type == UI_EVENT_KEY_PRESS) && (ev->key == UI_KEY_GREEN) && fc.has_channel) {
        if (fc.count >= READINGS) {
            save();
        } else if (freq_cal_ppb() != 0) {
            ask_clear();
        }
        return true;
    }
    list_handle_back(ev);
    return false;
}

// +12.34 / -0.05: 0.01 units, a sign always
static void format_signed(char *out, size_t size, int32_t hundredths, const char *unit)
{
    uint32_t magnitude = (uint32_t)((hundredths < 0) ? -hundredths : hundredths);

    snprintf(out, size, "%c%lu.%02lu %s", (hundredths < 0) ? '-' : '+', (unsigned long)(magnitude / 100),
             (unsigned long)(magnitude % 100), unit);
}

static void row(int index, text_id_t name, const char *value)
{
    list_view_row_t data = {.icon = ICONS_COUNT, .name = text(name), .value = value};

    list_view_draw_row(index, &data);
}

static void draw(void)
{
    char value[32];
    int32_t median = 0;
    int32_t spread = 0;
    bool ready = fc.count >= READINGS;

    bars_draw_title(text(TEXT_FREQ_CAL), NULL);
    if (!fc.has_channel) {
        list_view_draw_text(text(TEXT_N_A), NULL, THEME_COLOUR_TEXT_LABEL);
        bars_draw_keys(NULL, text(TEXT_UI_BACK));
        return;
    }
    if (fc.count > 0) {
        summary(&median, &spread);
    }

    snprintf(value, sizeof(value), "%lu.%04lu", (unsigned long)(fc.station / 100000),
             (unsigned long)((fc.station % 100000) / 10));
    row(0, TEXT_FREQ_CAL_STATION, value);
    if (fc.count > 0) {
        format_signed(value, sizeof(value), median, "Hz");
    } else {
        snprintf(value, sizeof(value), "%s", text(TEXT_FREQ_CAL_NO_CARRIER));
    }
    row(1, TEXT_UI_OFFSET, value);
    if (fc.count > 0) {
        format_signed(value, sizeof(value), to_ppb(median) / 10, "ppm"); // ppb / 10: 0.01 ppm
        row(2, TEXT_FREQ_CAL_PPM, value);
    }
    snprintf(value, sizeof(value), "%u/%u", fc.count, READINGS);
    row(3, TEXT_FREQ_CAL_READINGS, value);
    if (fc.count > 1) {
        format_signed(value, sizeof(value), spread, "Hz");
        row(4, TEXT_FREQ_CAL_SPREAD, &value[1]); // no sign
    }
    format_signed(value, sizeof(value), freq_cal_ppb() / 10, "ppm");
    row(5, TEXT_FREQ_CAL_CORRECTION, value);
    row(7, TEXT_FREQ_CAL_HINT, NULL);

    if (ready) {
        bars_draw_keys(text(TEXT_UI_SAVE), text(TEXT_UI_BACK));
    } else if (freq_cal_ppb() != 0) {
        bars_draw_keys(text(TEXT_FREQ_CAL_CLEAR), text(TEXT_UI_BACK));
    } else {
        bars_draw_keys(NULL, text(TEXT_UI_BACK));
    }
}

const ui_screen_t freq_cal_screen = {
    .enter = enter,
    .leave = leave,
    .handle = handle,
    .draw = draw,
    .channel = channel,
};
