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
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDER AND CONTRIBUTORS "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES,
 * INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
 * DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
 * SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
 * SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY,
 * WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
 * OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */


/*
 * OpenDMR: what the scans leave out (scan.c).
 *
 * The main menu's "Scan lockouts": all of them, one row each, the kind on the right:
 *   Temp       a channel or VFO frequency locked out with * until power off (nuisance delete)
 *   Saved      a VFO frequency locked out for good (* held, or the quick menu)
 *   Zone skip  a channel with the codeplug's Zone Skip (* held in a zone, the quick menu, the CPS, channel details)
 *   All skip   a channel with All Skip (the all channels zone)
 * The menu key on a row unlocks it (back in the scans), the last row unlocks them all.
 *
 * The quick menu's "Scan lockout": the current channel or VFO frequency only, off, temp or permanent.
 *
 * P25 talk groups locked out of trunk following (p25_lockouts.h, after #276): * on a call followed, listed here too.
 */

#include <stdio.h>
#include "codeplug.h"
#include "codeplug_text.h"
#include "list_screen.h"
#include "scan.h"
#include "text.h"
#include "ui.h"
#include "channel_screen.h"
#include "vfo_screen.h"
#include "lockouts.h"
#include "p25_lockouts.h"
#include "p25_radio.h"
#include "sound.h"

#define FLAG4_ZONE_SKIP 0x20 // channel_details.c
#define FLAG4_ALL_SKIP  0x10
#define FLAG4_SKIPS     (FLAG4_ZONE_SKIP | FLAG4_ALL_SKIP)
#define FLAGGED_MAX     128 // channels with a skip flag listed

/* The current channel or VFO frequency (the quick menu) */

static bool channel_flags(int number, uint8_t *flags)
{
    codeplug_channel_t c;

    if ((number <= 0) || !codeplug_get_channel(number, &c)) {
        return false;
    }
    *flags = c.flag4;
    return true;
}

static void channel_unflag(int number)
{
    codeplug_channel_t c;

    if (codeplug_get_channel(number, &c) && (c.flag4 & FLAG4_SKIPS)) {
        c.flag4 &= (uint8_t)~FLAG4_SKIPS;
        (void)codeplug_write_channel(number, &c);
    }
}

static void temp_remove(scan_skipped_t *skipped, uint32_t value)
{
    for (int i = skipped->count - 1; i >= 0; i--) {
        if (skipped->item[i] == value) {
            scan_skipped_remove(skipped, i);
        }
    }
}

static void saved_remove(uint32_t f)
{
    for (int i = scan_skip_count() - 1; i >= 0; i--) {
        if (scan_skip_frequency(i) == f) {
            scan_skip_remove(i);
        }
    }
}

lockout_t lockouts_current(void)
{
    if (vfo_screen_is_home()) {
        uint32_t f = vfo_screen_vfo(vfo_screen_current())->rx_freq;

        return scan_skip_has(f) ? LOCKOUT_PERMANENT
                                 : (scan_skipped_has(&scan_skipped_frequencies, f) ? LOCKOUT_TEMP : LOCKOUT_OFF);
    }

    int number = channel_screen_channel;
    uint8_t flags = 0;

    if (channel_flags(number, &flags) && (flags & FLAG4_SKIPS)) {
        return LOCKOUT_PERMANENT;
    }
    return scan_skipped_has(&scan_skipped_channels, (uint32_t)number) ? LOCKOUT_TEMP : LOCKOUT_OFF;
}

bool lockouts_set_current(lockout_t state)
{
    if (vfo_screen_is_home()) {
        uint32_t f = vfo_screen_vfo(vfo_screen_current())->rx_freq;

        // one kind at a time: the other one taken off
        if (state != LOCKOUT_TEMP) {
            temp_remove(&scan_skipped_frequencies, f);
        }
        if (state != LOCKOUT_PERMANENT) {
            saved_remove(f);
        }
        return (state == LOCKOUT_TEMP)        ? scan_skipped_add(&scan_skipped_frequencies, f)
               : (state == LOCKOUT_PERMANENT) ? scan_skip_add(f)
                                              : true;
    }

    int number = channel_screen_channel;

    if (state != LOCKOUT_TEMP) {
        temp_remove(&scan_skipped_channels, (uint32_t)number);
    }
    if (state != LOCKOUT_PERMANENT) {
        channel_unflag(number);
    }
    return (state == LOCKOUT_TEMP)        ? scan_skipped_add(&scan_skipped_channels, (uint32_t)number)
           : (state == LOCKOUT_PERMANENT) ? channel_screen_lock_out(number)
                                          : true;
}

/* The P25 talk group followed */

bool lockouts_followed_group(bool saved)
{
    uint16_t tg = p25_radio_followed_group();

    if (tg == 0) {
        return false;
    }
    bool done = p25_lockouts_add(tg, saved);
    ui_key_beep(done ? (saved ? SOUND_ACK : SOUND_KEY) : SOUND_ERROR);
    if (done) {
        p25_radio_drop_group(tg);
    }
    return true;
}

/* The P25 talk group held (#402) */

bool lockouts_hold_followed_group(void)
{
    if (p25_radio_held_group() != 0) {
        p25_radio_hold(0); // released: all the talk groups followed again
        ui_key_beep(SOUND_KEY);
        return true;
    }
    uint16_t tg = p25_radio_followed_group();

    if (tg == 0) {
        ui_key_beep(SOUND_ERROR); // no call followed: nothing to hold
        return false;
    }
    p25_radio_hold(tg);
    ui_key_beep(SOUND_ACK);
    return true;
}

/* The list (the main menu) */

typedef enum {
    KIND_TEMP_CHANNEL, KIND_TEMP_FREQUENCY, KIND_SAVED, KIND_FLAGGED, KIND_P25_TEMP, KIND_P25_SAVED, KIND_ALL
} kind_t;

static uint16_t flagged[FLAGGED_MAX]; // the channel numbers with a skip flag, found when the list opens
static int flagged_count;

static void find_flagged(void)
{
    uint8_t flags;

    flagged_count = 0;
    for (int n = CODEPLUG_CHANNELS_MIN; (n <= CODEPLUG_CHANNELS_MAX) && (flagged_count < FLAGGED_MAX); n++) {
        if (codeplug_channel_in_use(n) && channel_flags(n, &flags) && (flags & FLAG4_SKIPS)) {
            flagged[flagged_count++] = (uint16_t)n;
        }
    }
}

static int entries(void)
{
    return scan_skipped_channels.count + scan_skipped_frequencies.count + scan_skip_count() + flagged_count +
           p25_lockouts_count(false) + p25_lockouts_count(true);
}

// What row index is: its kind and its index in that kind's list
static kind_t row(int index, int *at)
{
    if (index >= entries()) {
        return KIND_ALL;
    }
    if (index < scan_skipped_channels.count) {
        *at = index;
        return KIND_TEMP_CHANNEL;
    }
    index -= scan_skipped_channels.count;
    if (index < scan_skipped_frequencies.count) {
        *at = index;
        return KIND_TEMP_FREQUENCY;
    }
    index -= scan_skipped_frequencies.count;
    if (index < scan_skip_count()) {
        *at = index;
        return KIND_SAVED;
    }
    index -= scan_skip_count();
    if (index < flagged_count) {
        *at = index;
        return KIND_FLAGGED;
    }
    index -= flagged_count;
    if (index < p25_lockouts_count(false)) {
        *at = index;
        return KIND_P25_TEMP;
    }
    *at = index - p25_lockouts_count(false);
    return KIND_P25_SAVED;
}

static void frequency_text(uint32_t f, char *buffer, size_t size)
{
    snprintf(buffer, size, "%lu.%05lu", (unsigned long)(f / 100000), (unsigned long)(f % 100000));
}

static void channel_text(int number, char *buffer, size_t size)
{
    codeplug_channel_t c;

    if (codeplug_get_channel(number, &c)) {
        codeplug_text_name(c.name, CODEPLUG_NAME_LENGTH, buffer, size);
    } else {
        snprintf(buffer, size, "%d", number);
    }
}

static int count(void)
{
    int n = entries();

    return n ? (n + 1) : 0; // and "unlock all"; none: the list says it is empty
}

// Where the selection starts: the list is made again when it opens
static int current(void)
{
    find_flagged();
    return 0;
}

static void name(int index, char *buffer, size_t size)
{
    int at = 0;
    kind_t kind = row(index, &at);

    switch (kind) {
        case KIND_TEMP_CHANNEL:
            channel_text((int)scan_skipped_channels.item[at], buffer, size);
            break;
        case KIND_TEMP_FREQUENCY:
            frequency_text(scan_skipped_frequencies.item[at], buffer, size);
            break;
        case KIND_SAVED:
            frequency_text(scan_skip_frequency(at), buffer, size);
            break;
        case KIND_FLAGGED:
            channel_text(flagged[at], buffer, size);
            break;
        case KIND_P25_TEMP:
        case KIND_P25_SAVED:
            snprintf(buffer, size, "P25 TG %u", (unsigned)p25_lockouts_get(kind == KIND_P25_SAVED, at));
            break;
        default:
            snprintf(buffer, size, "%s", text(TEXT_UNLOCK_ALL));
            break;
    }
}

static void value(int index, char *buffer, size_t size)
{
    int at = 0;
    uint8_t flags = 0;

    buffer[0] = '\0';
    switch (row(index, &at)) {
        case KIND_TEMP_CHANNEL:
        case KIND_TEMP_FREQUENCY:
        case KIND_P25_TEMP:
            snprintf(buffer, size, "%s", text(TEXT_LOCKOUT_TEMP));
            break;
        case KIND_SAVED:
        case KIND_P25_SAVED:
            snprintf(buffer, size, "%s", text(TEXT_LOCKOUT_SAVED));
            break;
        case KIND_FLAGGED:
            if (channel_flags(flagged[at], &flags)) {
                snprintf(buffer, size, "%s", text((flags & FLAG4_ZONE_SKIP) ? TEXT_ZONE_SKIP : TEXT_ALL_SKIP));
            }
            break;
        default:
            break;
    }
}

static void pick(int index)
{
    int at = 0;
    kind_t kind = row(index, &at);
    bool done = true;

    switch (kind) {
        case KIND_TEMP_CHANNEL:
            scan_skipped_remove(&scan_skipped_channels, at);
            break;
        case KIND_TEMP_FREQUENCY:
            scan_skipped_remove(&scan_skipped_frequencies, at);
            break;
        case KIND_SAVED:
            scan_skip_remove(at);
            break;
        case KIND_FLAGGED:
            channel_unflag(flagged[at]);
            break;
        case KIND_P25_TEMP:
        case KIND_P25_SAVED:
            done = p25_lockouts_remove(kind == KIND_P25_SAVED, at);
            break;
        default:
            done = p25_lockouts_clear();
            scan_skipped_channels.count = 0;
            scan_skipped_frequencies.count = 0;
            scan_skip_clear();
            for (int i = 0; i < flagged_count; i++) {
                channel_unflag(flagged[i]);
            }
            break;
    }
    if (!done) {
        ui_key_beep(SOUND_ERROR); // the saved talk groups not written
    }
    find_flagged();
    if (*ui_state() >= count()) {
        *ui_state() = (count() > 0) ? (count() - 1) : 0;
    }
    ui_redraw(); // the list stays, a row less
}

const ui_pick_list_t lockouts_list = {
    .title = TEXT_SCAN_LOCKOUTS,
    .icon = ICONS_COUNT,
    .count = count,
    .current = current,
    .name = name,
    .value = value,
    .pick = pick,
    .action = TEXT_UNLOCK,
};
