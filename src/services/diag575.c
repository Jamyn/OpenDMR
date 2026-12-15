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
#include "gps.h"
#include "cable_link.h"
#include "p25_phy.h"
#include "dmr_soft.h"
#include "debug_log.h"
#include "diag575.h"

#define TASKS_MAX 20
#define IRQS      12
#define ROWS      14 // the row before the PTT, then the last 13 s
#define RECORDS   3
#define ROW_US    1000000u
#define SHOWN_MIN 5  // 1/1000: less is left out
#define STALL_MS  300

typedef struct {
    uint32_t at_ms; // its end
    uint16_t ms;    // its length
    uint16_t task[TASKS_MAX];
    uint16_t irq[IRQS];
    uint16_t irq_all, frames, enc_max, ui_wait, backlog;
} row_t; // enc_max in 0.1 ms, ui_wait in ms

typedef struct {
    uint32_t number, begin_ms, end_ms, posted_ms, taken_ms, last_rx_ms;
    uint32_t wakes, wakes_failed, underruns, enc_us, frames;
    uint8_t repeater, cable, gps, fix, soft;
    uint32_t rows; // rows[1 ..] as a ring
    row_t row[ROWS];
} record_t;

static const uint8_t irq_number[IRQS] = {1, 2, 4, 10, 12, 27, 28, 29, 30, 31, 32, 33};
static const char *const irq_name[IRQS] = {"tick", "systime", "timer4", "gpsuart", "cable", "pcmrd",
                                           "pcmwr", "modem", "slottx", "slotrx", "txburst", "rfrx"};

volatile uint32_t diag575_irq_us;
volatile uint32_t diag575_irq_of[64];

static TaskStatus_t status[TASKS_MAX];
static TaskHandle_t handle[TASKS_MAX];
static const char *name[TASKS_MAX];
static uint32_t tasks, tasks_seen, ui_index = TASKS_MAX;
static uint32_t task_was[TASKS_MAX], irq_was[IRQS], irq_all_was, row_from_us;
static record_t record[RECORDS];
static uint32_t taken_n, printed_n; // records begun, written
static bool on;
static row_t now_row, before;
static uint32_t ui_row, last_rx_ms, wakes_was, failed_was;
static uint32_t line_at; // of the record being written
static volatile uint32_t posted_ms, released_ms;
static volatile bool begun, rmo_now;
static volatile uint32_t frames, enc_sum, enc_max, backlog_max;

#define CURRENT record[(taken_n - 1) % RECORDS]

// The FreeRTOS run time counter: stands still in the interrupts
unsigned long RAM_CODE diag575_task_us(void)
{
    return systime_get_us() - diag575_irq_us;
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
    frames++;
    enc_sum += us;
    enc_max = (us > enc_max) ? us : enc_max;
    backlog_max = (backlog > backlog_max) ? backlog : backlog_max;
    taskEXIT_CRITICAL();
}

static void counters_restart(void)
{
    for (uint32_t i = 0; i < tasks; i++) {
        task_was[i] = ulTaskGetRunTimeCounter(handle[i]);
    }
    for (int i = 0; i < IRQS; i++) {
        irq_was[i] = diag575_irq_of[irq_number[i]];
    }
    irq_all_was = diag575_irq_us;
    row_from_us = systime_get_us();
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
    uint32_t whole = systime_get_us() - row_from_us;

    whole = whole ? whole : 1;
    now_row.at_ms = now_ms;
    now_row.ms = (uint16_t)(whole / 1000);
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
    uint32_t all = diag575_irq_us;

    now_row.irq_all = share(all - irq_all_was, whole);
    irq_all_was = all;
    row_from_us += whole;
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

static void row_keep(uint32_t now_ms)
{
    record_t *r = &CURRENT;

    row_close(&r->row[1 + (r->rows % (ROWS - 1))], now_ms);
    r->rows++;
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
    r->gps = settings.gps;
    r->fix = gps_has_fix();
    wakes_was = dmr_soft_rmo_stats[0];
    failed_was = dmr_soft_rmo_stats[2];
    posted_ms = released_ms = 0;
    begun = false;
    ui_row = 0;
    on = true;
}

static void end(uint32_t now_ms)
{
    record_t *r = &CURRENT;

    row_keep(now_ms);
    on = false;
    r->end_ms = now_ms;
    r->posted_ms = posted_ms;
    r->taken_ms = released_ms;
    r->soft = begun;
    r->repeater = rmo_now;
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
    uint32_t kept = (r->rows < (ROWS - 1)) ? r->rows : (ROWS - 1);
    char line[92];

    if (line_at == 0) {
        long wait = since(r->posted_ms, r->taken_ms);
        char clock[8] = "?";

        (void)datetime_format_local_time(clock, sizeof(clock));
        debug_log("TX%lu %s %s held %ld ui_wait %ld end %ld rx_ago %ld", (unsigned long)r->number, clock,
                  (wait > STALL_MS) ? "STALL" : "ok", since(r->begin_ms, r->posted_ms), wait,
                  since(r->taken_ms, r->end_ms), since(r->last_rx_ms, r->begin_ms));
    } else if (line_at == 1) {
        debug_log("TX%lu soft %u rpt %u wake %lu/%lu cable %u gps %u/%u frames %lu enc_us %lu underruns %lu",
                  (unsigned long)r->number, r->soft, r->repeater, (unsigned long)r->wakes,
                  (unsigned long)r->wakes_failed, r->cable, r->gps, r->fix, (unsigned long)r->frames,
                  (unsigned long)(r->frames ? (r->enc_us / r->frames) : 0), (unsigned long)r->underruns);
    } else {
        uint32_t n = (line_at - 2) / 3; // 0: before the PTT
        const row_t *w = (n == 0) ? &r->row[0] : &r->row[1 + ((r->rows - kept + n - 1) % (ROWS - 1))];
        size_t at = 0;

        line[0] = '\0';
        if (((line_at - 2) % 3) == 0) {
            debug_log("TX%lu @%ld len %u irq %u frames %u enc_max %u.%u backlog %u ui_ready %u", (unsigned long)r->number,
                      (long)(int32_t)(w->at_ms - r->begin_ms), w->ms, w->irq_all, w->frames, w->enc_max / 10,
                      w->enc_max % 10, w->backlog, w->ui_wait);
        } else if (((line_at - 2) % 3) == 1) {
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
    if (line_at >= (2 + (3 * (1 + kept)))) {
        line_at = 0;
        printed_n++;
    }
}

void diag575_tick(void)
{
    static uint32_t passes;
    uint32_t now_ms = systime_get_ms();
    bool tx = radio_is_transmitting() && (on || radio_channel_is_dmr());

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
