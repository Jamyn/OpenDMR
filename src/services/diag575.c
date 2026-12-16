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
 * DIAGNOSTIC BUILD for issue 575. A record per DMR transmission, kept in RAM while it lasts and written to the debug
 * log after it: for each second, the CPU time of every task and interrupt in 1/1000 (the tasks' without the interrupts
 * that came meanwhile), the voice frames encoded, how long the UI task wanted the CPU without getting it. Sampled by
 * the input task: it went on running in the stalls measured.
 */

#include <stdio.h>
#include <string.h>
#include "FreeRTOS.h"
#include "task.h"
#include "hw.h"
#include "hal.h"
#include "systime.h"
#include "datetime.h"
#include "settings.h"
#include "radio.h"
#include "codeplug.h"
#include "aprs.h"
#include "ui.h"
#include "dual_watch.h"
#include "dmr_compat.h"
#include "hr_c7000.h"
#include "gps.h"
#include "cable_link.h"
#include "p25_phy.h"
#include "dmr_soft.h"
#include "debug_log.h"
#include "diag575.h"

#define TASKS_MAX 20
#define IRQS      12
#define ROWS_HEAD 6  // the row before the PTT, then the first 5 s
#define ROWS      20 // ... then the last 14 s
#define RECORDS   3
#define ROW_US    1000000u
#define SHOWN_MIN 5 // 1/1000: less is left out
#define STALL_MS  300
#define TAIL_MS   1500 // the release taken to the end
#define LINES     4    // of a record before its rows

typedef struct {
    uint32_t at_ms; // its end
    uint16_t ms;    // its length
    uint16_t task[TASKS_MAX];
    uint16_t irq[IRQS];
    uint16_t irq_all, frames, enc_max, ui_wait, backlog;
} row_t; // enc_max in 0.1 ms, ui_wait in ms

typedef struct {
    uint32_t number, begin_ms, end_ms, seen_ms, posted_ms, taken_ms, last_rx_ms;
    uint32_t wakes, wakes_failed, underruns, enc_us, frames, drops;
    uint32_t wait_from_ms, wait_max; // the UI task's first wait over STALL_MS, its longest
    uint8_t repeater, cable, gps, fix, soft;
    char clock[8]; // at the PTT
    uint8_t split, cc, slot, scan, dual, ta, aprs, mic, eco, light;
    uint32_t rows; // closed so far: row[ROWS_HEAD ..] as a ring
    row_t row[ROWS];
} record_t;

static const uint8_t irq_number[IRQS] = {1, 2, 4, 10, 12, 27, 28, 29, 30, 31, 32, 33};
static const char *const irq_name[IRQS] = {"tick",  "systime", "timer4", "gpsuart", "cable",   "pcmrd",
                                           "pcmwr", "modem",   "slottx", "slotrx",  "txburst", "rfrx"};

volatile uint32_t diag575_off;
volatile bool diag575_on;
volatile uint32_t diag575_total[2];
volatile uint32_t diag575_irq_all;
volatile uint32_t diag575_irq_of[64];

static TaskStatus_t status[TASKS_MAX];
static TaskHandle_t handle[TASKS_MAX];
static const char *name[TASKS_MAX];
static uint32_t tasks, tasks_seen, ui_index = TASKS_MAX;
static uint32_t task_was[TASKS_MAX], irq_was[IRQS], irq_all_was, row_from_us, row_from;
static record_t record[RECORDS];
static uint32_t taken_n, printed_n; // records begun, written
static bool on;
static row_t now_row, before;
static uint32_t ui_row, last_rx_ms, wakes_was, failed_was, drops_was;
static uint32_t line_at; // of the record being written
static volatile uint32_t seen_ms, posted_ms, released_ms;
static volatile bool begun, rmo_now;
static volatile uint32_t frames, enc_sum, enc_max, backlog_max;

#define CURRENT record[(taken_n - 1) % RECORDS]

// As systime_get_us() without its division: it runs at each interrupt and task switch
uint32_t RAM_CODE diag575_counts(void)
{
    uint32_t load = TIMER_LOADCOUNT(1);
    uint32_t ms = systime_ms;
    uint32_t current = TIMER_CURRENT(1);

    if ((TIMER_INTSTAT(1) & 0x01) && (current > (load / 2))) {
        ms++;
    }
    return (ms * load) + (load - current);
}

// The FreeRTOS run time counter: stands still in the interrupts
unsigned long RAM_CODE diag575_task_counts(void)
{
    if (!diag575_on) {
        return 0;
    }

    uint32_t psr = irq_save();
    uint32_t counts = diag575_counts() - diag575_irq_all;

    irq_restore(psr);
    return counts;
}

void diag575_release_seen(void)
{
    if (on && !seen_ms) {
        seen_ms = systime_get_ms();
    }
}

void diag575_release_posted(void)
{
    if (on && !posted_ms) {
        posted_ms = systime_get_ms();
    }
}

void diag575_release_taken(void)
{
    if (on && !released_ms) {
        released_ms = systime_get_ms();
    }
}

void diag575_begin(bool repeater)
{
    rmo_now = repeater;
    begun = true;
}

void diag575_encoded(uint32_t us, uint32_t backlog)
{
    taskENTER_CRITICAL();
    diag575_total[0]++;
    diag575_total[1] += us;
    frames++;
    enc_sum += us;
    enc_max = (us > enc_max) ? us : enc_max;
    backlog_max = (backlog > backlog_max) ? backlog : backlog_max;
    taskEXIT_CRITICAL();
}

static uint32_t counts_now(void)
{
    uint32_t psr = irq_save();
    uint32_t counts = diag575_counts();

    irq_restore(psr);
    return counts;
}

static void counters_restart(void)
{
    for (uint32_t i = 0; i < tasks; i++) {
        task_was[i] = ulTaskGetRunTimeCounter(handle[i]);
    }
    for (int i = 0; i < IRQS; i++) {
        irq_was[i] = diag575_irq_of[irq_number[i]];
    }
    irq_all_was = diag575_irq_all;
    row_from_us = systime_get_us();
    row_from = counts_now();
}

static void tasks_find(void)
{
    tasks_seen = uxTaskGetNumberOfTasks();
    tasks = uxTaskGetSystemState(status, TASKS_MAX, NULL); // 0: more than TASKS_MAX
    ui_index = TASKS_MAX;
    for (uint32_t i = 0; i < tasks; i++) {
        handle[i] = status[i].xHandle;
        name[i] = status[i].pcTaskName;
        if (strcmp(name[i], "ui") == 0) {
            ui_index = i;
        }
    }
    counters_restart();
}

static uint16_t share(uint32_t part, uint32_t whole)
{
    return (uint16_t)((((uint64_t)part * 1000u) + (whole / 2)) / whole);
}

static void row_close(row_t *out, uint32_t now_ms)
{
    uint32_t us = systime_get_us() - row_from_us;
    uint32_t whole = counts_now() - row_from;

    row_from += whole;
    row_from_us += us;
    whole = whole ? whole : 1;
    now_row.at_ms = now_ms;
    now_row.ms = (uint16_t)(us / 1000);
    for (uint32_t i = 0; i < tasks; i++) {
        uint32_t t = ulTaskGetRunTimeCounter(handle[i]);

        now_row.task[i] = share(t - task_was[i], whole);
        task_was[i] = t;
    }
    for (int i = 0; i < IRQS; i++) {
        uint32_t t = diag575_irq_of[irq_number[i]];

        now_row.irq[i] = share(t - irq_was[i], whole);
        irq_was[i] = t;
    }
    uint32_t all = diag575_irq_all;

    now_row.irq_all = share(all - irq_all_was, whole);
    irq_all_was = all;
    taskENTER_CRITICAL();
    now_row.frames = (uint16_t)frames;
    now_row.enc_max = (uint16_t)(enc_max / 100);
    now_row.backlog = (uint16_t)backlog_max;
    if (on) {
        CURRENT.frames += frames;
        CURRENT.enc_us += enc_sum;
    }
    frames = enc_sum = enc_max = backlog_max = 0;
    taskEXIT_CRITICAL();
    *out = now_row;
    memset(&now_row, 0, sizeof(now_row));
}

// Where row n (0: before the PTT) is kept
static uint32_t row_place(uint32_t n)
{
    return (n < ROWS_HEAD) ? n : (ROWS_HEAD + ((n - ROWS_HEAD) % (ROWS - ROWS_HEAD)));
}

static void row_keep(uint32_t now_ms)
{
    record_t *r = &CURRENT;

    row_close(&r->row[row_place(r->rows)], now_ms);
    r->rows++;
}

static void settings_keep(record_t *r)
{
    codeplug_channel_t channel;

    if (radio_get_channel(&channel)) {
        r->split = (channel.rx_freq != channel.tx_freq);
        r->cc = codeplug_colour_code(&channel);
        r->slot = (channel.flag2 & 0x40) ? 2 : 1;
    }
    r->scan = radio_is_scanning();
    r->dual = dual_watch_is_on();
    r->ta = getCurrentTATxFlag();
    r->aprs = aprs_is_active();
    r->mic = settings.mic_gain_dmr;
    r->eco = settings.eco_level;
    r->light = settings.backlight_mode;
    r->gps = settings.gps;
    r->fix = gps_has_fix();
}

static void begin(uint32_t now_ms)
{
    record_t *r;

    if (((systime_get_us() - row_from_us) > 300000u) || (before.ms == 0)) {
        row_close(&before, now_ms);
    } else {
        row_t unused;

        row_close(&unused, now_ms);
    }
    if ((taken_n - printed_n) >= RECORDS) { // not written yet: the oldest is lost
        printed_n++;
        line_at = 0;
    }
    taken_n++;
    r = &CURRENT;
    memset(r, 0, sizeof(*r));
    r->number = taken_n;
    r->begin_ms = now_ms;
    r->last_rx_ms = last_rx_ms;
    r->row[0] = before;
    r->rows = 1;
    settings_keep(r);
    (void)datetime_format_local_time(r->clock, sizeof(r->clock));
    if (r->clock[0] == '\0') { // not set
        r->clock[0] = '?';
    }
    wakes_was = dmr_soft_rmo_stats[0];
    failed_was = dmr_soft_rmo_stats[2];
    drops_was = ui_post_drops;
    seen_ms = posted_ms = released_ms = 0;
    ui_row = 0;
    on = true;
}

static void end(uint32_t now_ms)
{
    record_t *r = &CURRENT;

    row_keep(now_ms);
    on = false;
    r->end_ms = now_ms;
    r->seen_ms = seen_ms;
    r->posted_ms = posted_ms;
    r->taken_ms = released_ms;
    r->drops = ui_post_drops - drops_was;
    r->soft = begun;
    begun = false; // not in begin(): diag575_begin() can come before it
    r->repeater = rmo_now;
    rmo_now = false;
    r->wakes = dmr_soft_rmo_stats[0] - wakes_was;
    r->wakes_failed = dmr_soft_rmo_stats[2] - failed_was;
    r->underruns = p25_phy_tx_underrun;
}

// ms from a to b; -1: one of them never came
static long since(uint32_t a, uint32_t b)
{
    return (a && b) ? (long)(int32_t)(b - a) : -1;
}

static size_t put(char *line, size_t at, size_t size, const char *what, unsigned value)
{
    int n = (at < size) ? snprintf(&line[at], size - at, " %s %u", what, value) : 0;

    return at + ((n > 0) ? (size_t)n : 0);
}

// The next line of the oldest record, one every fifth pass (the log's queue is 16 lines)
static void write_line(void)
{
    const record_t *r = &record[printed_n % RECORDS];
    uint32_t kept = (r->rows < ROWS) ? r->rows : ROWS;
    char line[92];

    if (line_at == 0) {
        long wait = since(r->seen_ms, r->taken_ms);
        long tail = since(r->taken_ms, r->end_ms);
        const char *verdict = ((wait < 0) || (tail < 0)) ? "NO-RELEASE" : "ok";

        verdict = (tail > TAIL_MS) ? "LATE-END" : verdict;
        verdict = (wait > STALL_MS) ? "STALL" : verdict;
        debug_log("TX%lu %s %s held %ld release_wait %ld queue_full %ld end %ld rx_ago %ld", (unsigned long)r->number,
                  r->clock, verdict, since(r->begin_ms, r->seen_ms), wait, since(r->seen_ms, r->posted_ms),
                  since(r->taken_ms, r->end_ms), since(r->last_rx_ms, r->begin_ms));
    } else if (line_at == 1) {
        debug_log("TX%lu soft %u rpt %u wake %lu/%lu cable %u gps %u/%u frames %lu enc_us %lu underruns %lu",
                  (unsigned long)r->number, r->soft, r->repeater, (unsigned long)r->wakes,
                  (unsigned long)r->wakes_failed, r->cable, r->gps, r->fix, (unsigned long)r->frames,
                  (unsigned long)(r->frames ? (r->enc_us / r->frames) : 0), (unsigned long)r->underruns);
    } else if (line_at == 2) {
        debug_log("TX%lu ui_longest %lu ui_first %ld drops %lu rows %lu prio_fix 1", (unsigned long)r->number,
                  (unsigned long)r->wait_max, since(r->begin_ms, r->wait_from_ms), (unsigned long)r->drops,
                  (unsigned long)r->rows);
    } else if (line_at == 3) {
        debug_log("TX%lu split %u cc %u ts %u scan %u dual %u ta %u aprs %u mic %u eco %u light %u",
                  (unsigned long)r->number, r->split, r->cc, r->slot, r->scan, r->dual, r->ta, r->aprs, r->mic, r->eco,
                  r->light);
    } else {
        uint32_t n = (line_at - LINES) / 3; // 0: before the PTT
        const row_t *w = &r->row[row_place((n < ROWS_HEAD) ? n : (n + r->rows - kept))];
        size_t at = 0;

        line[0] = '\0';
        if (((line_at - LINES) % 3) == 0) {
            debug_log("TX%lu @%ld len %u irq %u frames %u enc_max %u.%u backlog %u ui_ready %u",
                      (unsigned long)r->number, (long)(int32_t)(w->at_ms - r->begin_ms), w->ms, w->irq_all, w->frames,
                      w->enc_max / 10, w->enc_max % 10, w->backlog, w->ui_wait);
        } else if (((line_at - LINES) % 3) == 1) {
            for (uint32_t i = 0; i < tasks; i++) {
                if (w->task[i] >= SHOWN_MIN) {
                    at = put(line, at, sizeof(line), name[i], w->task[i]);
                }
            }
            debug_log(" tasks%s", line);
        } else {
            for (int i = 0; i < IRQS; i++) {
                if (w->irq[i] >= SHOWN_MIN) {
                    at = put(line, at, sizeof(line), irq_name[i], w->irq[i]);
                }
            }
            debug_log(" irqs%s", line);
        }
    }
    line_at++;
    if (line_at >= (LINES + (3 * kept))) {
        line_at = 0;
        printed_n++;
    }
}

void diag575_tick(void)
{
    static uint32_t passes, settle;
    uint32_t now_ms = systime_get_ms();
    bool tx = radio_is_transmitting() && (on || radio_channel_is_dmr());

    if (diag575_on != !diag575_off) {
        if (on) {
            end(now_ms);
        }
        diag575_on = !diag575_off;
        settle = 5; // passes until every task's counter is sane again
        tasks_seen = 0;
    }
    if (!diag575_on || (settle && settle--)) {
        return;
    }
    if (!on && (printed_n == taken_n) && (uxTaskGetNumberOfTasks() != tasks_seen)) {
        tasks_find(); // not while a record is kept: its columns
    }
    if (tx && !on) {
        begin(now_ms);
    } else if (!tx && on) {
        end(now_ms);
    }
    if (dmr_soft_busy()) {
        last_rx_ms = now_ms;
    }
    if (ui_index < tasks) { // in a row: the UI task wanting the CPU
        ui_row = (eTaskGetState(handle[ui_index]) == eReady) ? (ui_row + 1) : 0;
        uint32_t wait = ui_row * 10;

        if (on && (wait > CURRENT.wait_max)) {
            CURRENT.wait_max = wait;
            if ((wait > STALL_MS) && !CURRENT.wait_from_ms) {
                CURRENT.wait_from_ms = now_ms - wait;
            }
        }
        now_row.ui_wait = (wait > now_row.ui_wait) ? (uint16_t)((wait > 65535u) ? 65535u : wait) : now_row.ui_wait;
    }
    if (on && cable_link_is_busy()) {
        CURRENT.cable = 1;
    }
    if ((systime_get_us() - row_from_us) >= ROW_US) {
        if (on) {
            row_keep(now_ms);
        } else {
            row_close(&before, now_ms);
        }
    }
    if (!on && (printed_n != taken_n) && ((++passes % 5) == 0)) {
        write_line();
    }
}
