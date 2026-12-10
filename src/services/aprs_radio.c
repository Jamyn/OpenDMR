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
 * OpenDMR, service: the APRS receiver (#366), aprs_radio.h. The recording comes in halves of 256 samples (8 kHz,
 * every 32 ms) from afrx.c, aprs_demod.c finds the frames in it; the prototype keeps them for tools over the cable.
 */

#include <string.h>

#include "afrx.h"
#include "aprs_radio.h"
#include "p25_phy.h"
#include "vocoder.h"

#define OVERLAY_BSS __attribute__((section(".aprs_bss"))) // the overlay RAM (ckcpu.ld .aprs_rx), not zeroed

int16_t aprs_radio_tap[APRS_RADIO_TAP] OVERLAY_BSS;
volatile uint32_t aprs_radio_tap_n;
volatile uint32_t aprs_radio_tap_arm;
volatile aprs_radio_stats_t aprs_radio_stats;
uint8_t aprs_radio_heard[APRS_RADIO_HEARD][APRS_DEMOD_FRAME_MAX] OVERLAY_BSS;
volatile uint16_t aprs_radio_heard_len[APRS_RADIO_HEARD];
volatile uint32_t aprs_radio_heard_n;

static aprs_demod demod OVERLAY_BSS;
static volatile uint32_t loud_halves; // halves over aprs_radio_loud
// A half's level (its mean distance from its mean) that is audio: a quiet carrier 13 to 45, a voice 350 to 600, AFSK
// 2400 to 3300, noise 1500 to 2700 (COM22, 2026-12-09)
volatile uint16_t aprs_radio_loud = 150;
volatile uint16_t aprs_radio_levels[APRS_RADIO_LEVELS]; // the last halves' levels (tests), the next at levels_n % 64
volatile uint32_t aprs_radio_levels_n;

static void heard(void *ctx, const uint8_t *frame, int length)
{
    uint32_t k = aprs_radio_heard_n % APRS_RADIO_HEARD;

    (void)ctx;
    memcpy(aprs_radio_heard[k], frame, (size_t)length);
    aprs_radio_heard_len[k] = (uint16_t)length;
    aprs_radio_heard_n++;
}

static void rx_init(void)
{
    aprs_demod_init(&demod, heard, NULL);
    aprs_radio_heard_n = 0;
}

// The half's level: its mean distance from its mean (the DC out)
static uint16_t level(const int16_t *x, int n)
{
    int32_t sum = 0;
    uint32_t distance = 0;

    for (int k = 0; k < n; k++) {
        sum += x[k];
    }
    int32_t mean = sum / n;

    for (int k = 0; k < n; k++) {
        int32_t d = x[k] - mean;

        distance += (uint32_t)((d < 0) ? -d : d);
    }
    distance /= (uint32_t)n;
    return (uint16_t)((distance > UINT16_MAX) ? UINT16_MAX : distance);
}

static void samples(int16_t *x, int n)
{
    uint16_t l = level(x, n);

    aprs_radio_levels[aprs_radio_levels_n % APRS_RADIO_LEVELS] = l;
    aprs_radio_levels_n++;
    if (l >= aprs_radio_loud) {
        loud_halves++;
    }
    aprs_demod_samples(&demod, x, n);
    aprs_radio_stats.crc_errors = demod.crc_errors;
    if (aprs_radio_tap_arm == 1) { // armed: from this half on
        aprs_radio_tap_n = 0;
        aprs_radio_tap_arm = 2;
    }
    if (aprs_radio_tap_arm != 2) {
        return;
    }
    uint32_t room = APRS_RADIO_TAP - aprs_radio_tap_n;
    uint32_t take = ((uint32_t)n < room) ? (uint32_t)n : room;

    memcpy(&aprs_radio_tap[aprs_radio_tap_n], x, take * sizeof(x[0]));
    aprs_radio_tap_n += take;
    if (aprs_radio_tap_n >= APRS_RADIO_TAP) {
        aprs_radio_tap_arm = 0;
    }
}

static const afrx_ops_t ops = {
    .bw = AFREC_BW_FLAT,
    .overlay = OVERLAY_APRS,
    .rx_init = rx_init,
    .samples = samples,
    .stats = {
        .halves = &aprs_radio_stats.halves,
        .missed = &aprs_radio_stats.missed_halves,
        .busy_us_max = &aprs_radio_stats.busy_max_us,
    },
};

bool aprs_radio_start(void)
{
    aprs_radio_tap_arm = 0;
    return afrx_start(&ops);
}

uint32_t aprs_radio_loud_halves(void)
{
    return loud_halves;
}

uint32_t aprs_radio_flag_runs(void)
{
    return demod.flag_runs;
}

void aprs_radio_stop(void)
{
    if (afrx_running(&ops)) {
        afrx_stop();
    }
}
