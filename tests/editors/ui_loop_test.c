// The UI task itself (src/ui/ui.c ui_task(), started by ui_start()) on the PC: its queue a ring of 16 as FreeRTOS's,
// time going by while it waits or draws (each window drawn takes draw_ms), the services' events posted by a scenario's
// script at their times (world(), each ms), the task run once through a scenario. What is checked comes from ui.c's comments and ui.h: keys drawn at once, anything else at most every
// 50 ms; data events merged; the screen's timer and the queue taken in turns under a stream of events (the dual watch
// stood still on a DMR signal); notices shown, timed out, closed by a key with the rest of its press; the key beeps.
#include <setjmp.h>
#include <stdio.h>
#include <string.h>

#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"
#include "framebuffer.h"
#include "theme.h"
#include "sound.h"
#include "radio.h"
#include "ui.h"
#include "widgets.h"
#include "scenario.h"

/* ---- time ---- */

static uint32_t now = 1000;
static uint32_t end_ms;
static jmp_buf task_exit;
static void (*world)(void); // the services: each ms that goes by
static TaskFunction_t task_fn;

uint32_t systime_get_ms(void) { return now; }
uint32_t systime_get_us(void) { return now * 1000; }

static void advance(uint32_t ms)
{
    for (uint32_t i = 0; i < ms; i++) {
        now++;
        if (world) {
            world();
        }
        if (now >= end_ms) {
            longjmp(task_exit, 1);
        }
    }
}

void vTaskDelay(const TickType_t ticks) { advance(ticks); }

TaskHandle_t xTaskCreateStatic(TaskFunction_t code, const char *const name, const configSTACK_DEPTH_TYPE depth,
                               void *const arg, UBaseType_t priority, StackType_t *const stack, StaticTask_t *const tcb)
{
    (void)name, (void)depth, (void)arg, (void)priority, (void)stack;
    task_fn = code;
    return (TaskHandle_t)tcb;
}

static void run_task(uint32_t ms)
{
    end_ms = now + ms;
    if (setjmp(task_exit) == 0) {
        task_fn(NULL);
    }
}

/* ---- the queue: 16 events ---- */

#define RING 16
static ui_event_t ring[RING];
static int ring_in, ring_out;

QueueHandle_t xQueueGenericCreateStatic(const UBaseType_t length, const UBaseType_t size, uint8_t *storage,
                                        StaticQueue_t *buffer, const uint8_t type)
{
    (void)storage, (void)type;
    check_int("the queue's length", length, RING);
    check_int("the queue's events", size, sizeof(ui_event_t));
    return (QueueHandle_t)buffer;
}

BaseType_t xQueueGenericSend(QueueHandle_t q, const void *item, TickType_t wait, const BaseType_t position)
{
    (void)q, (void)wait, (void)position;
    if (ring_in - ring_out >= RING) {
        return pdFALSE;
    }
    memcpy(&ring[ring_in++ % RING], item, sizeof(ui_event_t));
    return pdTRUE;
}

BaseType_t xQueueGenericSendFromISR(QueueHandle_t q, const void *const item, BaseType_t *const woken,
                                    const BaseType_t position)
{
    *woken = pdTRUE;
    return xQueueGenericSend(q, item, 0, position);
}

volatile uint32_t xPortSwitchRequired;

// The UI task's wait: an event at once if one is queued, else time goes by until one is posted or the wait is over
BaseType_t xQueueReceive(QueueHandle_t q, void *const buffer, TickType_t wait)
{
    (void)q;
    for (TickType_t waited = 0;; waited++) {
        if (ring_in != ring_out) {
            memcpy(buffer, &ring[ring_out++ % RING], sizeof(ui_event_t));
            return pdTRUE;
        }
        if (waited >= wait) {
            return pdFALSE;
        }
        advance(1);
    }
}

void vPortEnterCritical(void) {}
void vPortExitCritical(void) {}

/* ---- drawing ---- */

static uint32_t draw_ms; // each window drawn
static int frames, windows_left, strips;
static uint32_t frame_at[4000];
volatile uint32_t fb_capture_strip = FB_STRIPS;
volatile uint32_t fb_capture_held = FB_STRIPS;

void fb_hash_begin(void)
{
    if (frames < 4000) {
        frame_at[frames] = now;
    }
    frames++;
}
void fb_hash_end(void) { windows_left = 1; }
bool fb_next_window(void)
{
    if (windows_left > 0) {
        windows_left--;
        return true;
    }
    return false;
}
void fb_strip_begin(int32_t strip)
{
    (void)strip;
    strips++;
}
void fb_flush(void) { advance(draw_ms); }
void fb_clear(uint16_t colour) { (void)colour; }
uint16_t theme_colour(theme_colour_t colour)
{
    (void)colour;
    return 0;
}

static int notice_draws;
static text_id_t notice_line1, notice_line2;
static char notice_text[64];
void ui_notice_draw(text_id_t line1, text_id_t line2, const char *line2_text, ui_notice_kind_t kind)
{
    (void)kind;
    notice_draws++;
    notice_line1 = line1;
    notice_line2 = line2;
    snprintf(notice_text, sizeof(notice_text), "%s", line2_text ? line2_text : "");
}

// The banner over the screen (ui.h ui_notify_banner(), an APRS station heard, #381): drawn with the screen
static int banner_draws;
static char banner_title[32];
void card_banner_draw(const char *title, const char *right, const char *line)
{
    (void)right;
    (void)line;
    banner_draws++;
    snprintf(banner_title, sizeof(banner_title), "%s", title ? title : "");
}

static char keys_left[32], keys_right[32];
void bars_draw_keys(const char *left, const char *right)
{
    snprintf(keys_left, sizeof(keys_left), "%s", left ? left : "");
    snprintf(keys_right, sizeof(keys_right), "%s", right ? right : "");
}

static char text_buf[8][16];
const char *text(text_id_t id)
{
    static int n;
    char *t = text_buf[n++ % 8];
    snprintf(t, 16, "T%d", (int)id);
    return t;
}

/* ---- the beeps, the radio ---- */

const int16_t SOUND_KEY[] = {600, 60, -1, -1};
const int16_t SOUND_KEY_LONG[] = {880, 60, -1, -1};
const int16_t SOUND_ACK[] = {440, 120, -1, -1};
static const int16_t *beeps[64];
static int beep_n;
void sound_play(const int16_t *melody)
{
    if (beep_n < 64) {
        beeps[beep_n] = melody;
    }
    beep_n++;
}

static const codeplug_channel_t *tuned = UI_CHANNEL_UNDER;
static int tunes;
void radio_set_channel(const codeplug_channel_t *channel)
{
    tuned = channel;
    tunes++;
}

/* ---- the screens ---- */

typedef struct {
    ui_event_type_t type;
    uint8_t key;
    uint16_t what;
    uint32_t at;
} seen_t;
static seen_t seen[4000];
static int seen_n;
static int timers_seen;
static uint32_t timer_every; // the screen starts its timer again each time (0: not)
static const int16_t *beep_for_next; // the screen's own beep for the next key
static bool set_beep;
static int enters, leaves;
static void *entered_arg;
static int draws_home, draws_top;
static codeplug_channel_t channel_a, channel_b;
static const ui_screen_t over;

// What the screen does on a key, as screens do from handle(): its timer, another screen over it
static void screen_key(uint8_t k)
{
    if (k == UI_KEY_STAR) {
        ui_timer_start(200);
    } else if (k == UI_KEY_HASH) {
        ui_timer_start(100);
        ui_timer_stop();
    } else if (k == UI_KEY_0) {
        ui_timer_start(100);
        ui_push(&over, (void *)&channel_b);
    }
}

static bool handle(const ui_event_t *ev)
{
    if (seen_n < 4000) {
        seen[seen_n].type = ev->type;
        seen[seen_n].key = ev->key;
        seen[seen_n].what = ev->what;
        seen[seen_n].at = now;
    }
    seen_n++;
    if (ev->type == UI_EVENT_TIMER) {
        timers_seen++;
        if (timer_every) {
            ui_timer_start(timer_every);
        }
    }
    if (ev->type == UI_EVENT_KEY_PRESS) {
        if (set_beep) {
            ui_key_beep(beep_for_next);
            set_beep = false;
        }
        screen_key(ev->key);
    }
    return true;
}

static void enter(void *arg)
{
    enters++;
    entered_arg = arg;
}
static void leave(void) { leaves++; }
static void draw_home(void) { draws_home++; }
static void draw_top(void) { draws_top++; }
static const codeplug_channel_t *home_channel(void) { return &channel_a; }
static const codeplug_channel_t *kept_channel(void) { return UI_CHANNEL_KEPT; }
static const codeplug_channel_t *off_channel(void) { return NULL; }

static const ui_screen_t home = {enter, leave, handle, draw_home, home_channel};
static const ui_screen_t over = {enter, leave, handle, draw_top, NULL}; // the channel of the screen under it

static void post_key(ui_event_type_t type, uint8_t k)
{
    ui_event_t ev = {.type = type, .key = k};
    ui_post(&ev);
}

static void post_data(uint16_t what)
{
    ui_event_t ev = {.type = UI_EVENT_DATA, .what = what};
    ui_post(&ev);
}

static int seen_of(ui_event_type_t type)
{
    int n = 0;
    for (int i = 0; i < seen_n && i < 4000; i++) {
        n += seen[i].type == type;
    }
    return n;
}

static int frames_between(uint32_t from, uint32_t to)
{
    int n = 0;
    for (int i = 0; i < frames && i < 4000; i++) {
        n += (frame_at[i] >= from) && (frame_at[i] < to);
    }
    return n;
}

static uint32_t t0;
static uint32_t T(void) { return now - t0; } // ms into the scenario

static void start(const ui_screen_t *on_top, void (*script)(void), uint32_t ms)
{
    ui_start(&home, on_top);
    t0 = now;
    world = script;
    run_task(ms);
}

static void setup(void)
{
    draw_ms = 2;
}

/* ---- the scenarios ---- */

// Started: the home screen entered, the screen asked for over it pushed, the radio on the channel they make, drawn
static void u_start(void)
{
    start(&over, NULL, 10);
    check_int("entered: the home screen, then the one over it", enters, 2);
    check_int("the home screen left for it", leaves, 1);
    check("the screen on top", ui_top_screen() == &over);
    check("the radio on the home screen's channel (none of its own over it)", tuned == &channel_a);
    check("the screen on top drawn", (draws_top >= 2) && (draws_home == 0));
}

// A stream of data events drawn at most every 50 ms, their changes together; a key drawn at once
static void frames_script(void)
{
    if ((T() >= 100) && (T() < 1100) && ((now % 5) == 0)) {
        post_data(UI_DATA_SIGNAL);
    }
    if (T() == 1100) {
        int n = frames_between(t0 + 100, now);
        char line[96];
        snprintf(line, sizeof(line), "a data event every 5 ms for 1 s: 20 frames at most, some (%d)", n);
        check(line, (n >= 15) && (n <= 21));
    }
    if (T() == 1200) {
        post_key(UI_EVENT_KEY_PRESS, UI_KEY_UP);
    }
    if (T() == 1210) {
        check_int("a key: drawn at once", frames_between(t0 + 1200, t0 + 1201), 1);
    }
}

static void u_frames(void)
{
    start(NULL, frames_script, 1300);
}

// Data events merged: one in the queue, the others' UI_DATA_x added to it; the queue full: the event lost and
// counted, a data event's UI_DATA_x kept for the next one
extern volatile uint32_t ui_post_drops;
static int first;
static uint32_t drops;
static void merge_script(void)
{
    if (T() == 100) {
        for (int i = 0; i < RING; i++) {
            check("16 events queued", ui_post(&(ui_event_t){.type = UI_EVENT_KEY_PRESS, .key = UI_KEY_2}));
        }
        drops = ui_post_drops;
        check("the queue full: an event refused", !ui_post(&(ui_event_t){.type = UI_EVENT_KEY_PRESS, .key = UI_KEY_3}));
        check("the queue full: a data event refused",
              !ui_post(&(ui_event_t){.type = UI_EVENT_DATA, .what = UI_DATA_GPS}));
        check_int("the events lost counted", (long)(ui_post_drops - drops), 2);
    }
    if (T() == 300) {
        first = seen_n;
        post_data(UI_DATA_SMS);
    }
    if (T() == 310) {
        check_int("the next data event: with the refused one's UI_DATA_x", seen[first].what, UI_DATA_GPS | UI_DATA_SMS);
    }
}

static void u_data_merge(void)
{
    ui_start(&home, NULL);
    post_data(UI_DATA_BATTERY); // before the task takes them
    post_key(UI_EVENT_KEY_PRESS, UI_KEY_1);
    check("merged: taken", ui_post(&(ui_event_t){.type = UI_EVENT_DATA, .what = UI_DATA_TIME}));
    post_data(UI_DATA_SIGNAL);
    t0 = now;
    world = merge_script;
    run_task(400);
    check("one data event, then the key", (seen_n > 2) && (seen[0].type == UI_EVENT_DATA) &&
                                              (seen[1].type == UI_EVENT_KEY_PRESS) && (seen[1].key == UI_KEY_1));
    check_int("the data event with each UI_DATA_x merged into it", seen[0].what,
              UI_DATA_BATTERY | UI_DATA_TIME | UI_DATA_SIGNAL);
    check("from an interrupt", ui_post_from_isr(&(ui_event_t){.type = UI_EVENT_KEY_PRESS, .key = UI_KEY_4}) &&
                                   xPortSwitchRequired);
}

// The screen's timer: once, after its time; stopped, or another screen on top: none
static void timer_script(void)
{
    if (T() == 100) {
        post_key(UI_EVENT_KEY_PRESS, UI_KEY_STAR); // a 200 ms timer
    }
    if (T() == 600) {
        int i = seen_n - 1;
        check_int("one timer event", timers_seen, 1);
        check("after its time, to the ms", (seen[i].type == UI_EVENT_TIMER) && (seen[i].at == t0 + 300));
        post_key(UI_EVENT_KEY_PRESS, UI_KEY_HASH); // started, stopped
    }
    if (T() == 900) {
        check_int("stopped: none", timers_seen, 1);
        post_key(UI_EVENT_KEY_PRESS, UI_KEY_0); // started, another screen pushed
    }
}

static void u_timer(void)
{
    start(NULL, timer_script, 1300);
    check_int("another screen on top: none", timers_seen, 1);
    check("pushed with its argument", (entered_arg == &channel_b) && (ui_arg() == &channel_b));
}

// A timer the screen starts again each time it comes: every 50 ms to the ms
static void repeat_script(void)
{
    if (T() == 100) {
        timer_every = 50;
        post_key(UI_EVENT_KEY_PRESS, UI_KEY_STAR); // a 200 ms timer, then 50 ms ones
    }
    if (T() == 620) {
        timer_every = 0;
    }
}

static void u_timer_repeat(void)
{
    start(NULL, repeat_script, 1000);
    check_int("timers at 300, 350 .. 650 ms", timers_seen, 8);
    bool on_time = true;
    int k = 0;
    for (int i = 0; i < seen_n; i++) {
        if (seen[i].type == UI_EVENT_TIMER) {
            on_time = on_time && (seen[i].at == t0 + 300 + 50 * (uint32_t)k++);
        }
    }
    check("each 50 ms after the last, to the ms", on_time);
}

// A stream of data events and a 10 ms timer the screen starts again each time (the dual watch on a DMR signal), each
// frame as long as the frame interval (50 ms: a frame after every event): the timer and the queue taken in turns,
// each key within three frames (a timer's, the data event queued before it, its own), the timer going on
static int keys_posted;
static uint32_t key_posted_at[64];
static void flood_script(void)
{
    if (T() == 100) {
        draw_ms = 50;
        timer_every = 10;
        post_key(UI_EVENT_KEY_PRESS, UI_KEY_STAR);
    }
    if ((T() > 100) && (T() < 2100)) {
        post_data(UI_DATA_SIGNAL);
        if (((T() % 250) == 50) && (keys_posted < 64)) {
            key_posted_at[keys_posted++] = now;
            post_key(UI_EVENT_KEY_PRESS, UI_KEY_DOWN);
        }
    }
    if (T() == 2100) {
        timer_every = 0;
    }
}

static void u_flood(void)
{
    start(NULL, flood_script, 2300);
    char line[96];
    int k = 0;
    uint32_t longest = 0;
    for (int i = 0; i < seen_n; i++) {
        if ((seen[i].type == UI_EVENT_KEY_PRESS) && (seen[i].key == UI_KEY_DOWN) && (k < keys_posted)) {
            uint32_t waited = seen[i].at - key_posted_at[k++];
            longest = (waited > longest) ? waited : longest;
        }
    }
    check_int("every key taken", k, keys_posted);
    snprintf(line, sizeof(line), "each key within three frames (the longest wait %u ms)", (unsigned)longest);
    check(line, longest <= 3 * 50 + 10);
    snprintf(line, sizeof(line), "the timer going on (%d in 2 s)", timers_seen);
    check(line, timers_seen >= 15);
    snprintf(line, sizeof(line), "the data events taken (%d)", seen_of(UI_EVENT_DATA));
    check(line, seen_of(UI_EVENT_DATA) >= 10);
}

// A notice (drawn within 50 ms, as any change but a key's): drawn over the screen, closed after its time; a key closes it, the rest of that press taken with it; the
// PTT and the VOX go on to the screen; the knob closes it; the left key runs its action; a text of its own
static int actions;
static void action(void) { actions++; }
static int n_draws, n_seen;

#define NOTICE_ODD (1440 + 25800)

static void notice_script(void)
{
    char want[16];
    switch (T()) {
    case 100:
        check("notified", ui_notify(TEXT_UI_OK, TEXT_COUNT, UI_NOTICE_INFO, 1000));
        break;
    case 110:
        check("the notice drawn", (notice_draws > 0) && (notice_line1 == TEXT_UI_OK) && (notice_line2 == TEXT_COUNT));
        check_int("the screen never sees it", seen_n, 0);
        n_draws = notice_draws;
        post_data(UI_DATA_TIME); // drawn again before its time is up
        break;
    case 1050:
        check("shown until its time", notice_draws > n_draws);
        break;
    case 1150:
        n_draws = notice_draws;
        post_data(UI_DATA_TIME);
        break;
    case 1250:
        check_int("closed after its time", notice_draws, n_draws);
        ui_notify(TEXT_UI_OK, TEXT_COUNT, UI_NOTICE_INFO, 5000);
        break;
    case 1260:
        n_seen = seen_n;
        post_key(UI_EVENT_KEY_PRESS, UI_KEY_5);
        post_key(UI_EVENT_KEY_LONG, UI_KEY_5);
        post_key(UI_EVENT_KEY_REPEAT, UI_KEY_5);
        post_key(UI_EVENT_KEY_RELEASE, UI_KEY_5);
        post_key(UI_EVENT_KEY_PRESS, UI_KEY_6);
        break;
    case 1270:
        check("a key closing it: that press taken whole, the next one to the screen",
              (seen_n == n_seen + 1) && (seen[n_seen].key == UI_KEY_6));
        check_int("no beep for the press taken", beep_n, 0);
        n_draws = notice_draws;
        post_data(UI_DATA_TIME);
        break;
    case 1280:
        check_int("closed by the key", notice_draws, n_draws);
        ui_notify(TEXT_UI_OK, TEXT_COUNT, UI_NOTICE_TX, 5000);
        break;
    case 1290:
        n_seen = seen_n;
        post_key(UI_EVENT_KEY_PRESS, UI_KEY_PTT);
        break;
    case 1300:
        check("the PTT closes it and goes on to the screen", (seen_n == n_seen + 1) && (seen[n_seen].key == UI_KEY_PTT));
        post_key(UI_EVENT_KEY_RELEASE, UI_KEY_PTT);
        ui_notify(TEXT_UI_OK, TEXT_COUNT, UI_NOTICE_TX, 5000);
        break;
    case 1310:
        ui_post(&(ui_event_t){.type = UI_EVENT_KEY_PRESS, .key = UI_KEY_PTT, .what = UI_KEY_FROM_VOX});
        break;
    case 1320:
        check_int("the VOX's PTT goes on to the screen", seen[seen_n - 1].what, UI_KEY_FROM_VOX);
        ui_notify(TEXT_UI_OK, TEXT_COUNT, UI_NOTICE_TX, 5000);
        break;
    case 1330:
        n_seen = seen_n;
        ui_post(&(ui_event_t){.type = UI_EVENT_ROTARY, .steps = 1});
        break;
    case 1340:
        check_int("the knob closes it, taken", seen_n, n_seen);
        n_draws = notice_draws;
        post_data(UI_DATA_TIME);
        break;
    case 1350:
        check_int("closed by the knob", notice_draws, n_draws);
        ui_set_notice_action(UI_NOTICE_MAIL, action, TEXT_SMS_RESEND);
        ui_notify(TEXT_UI_OK, TEXT_COUNT, UI_NOTICE_MAIL, 5000);
        break;
    case 1410:
        snprintf(want, sizeof(want), "T%d", (int)TEXT_SMS_RESEND);
        check("its action's soft key shown", strcmp(keys_left, want) == 0);
        n_seen = seen_n;
        post_key(UI_EVENT_KEY_PRESS, UI_KEY_GREEN);
        post_key(UI_EVENT_KEY_RELEASE, UI_KEY_GREEN);
        break;
    case 1420:
        check_int("the left key: its action", actions, 1);
        check_int("the left key and its release taken", seen_n, n_seen);
        ui_notify(TEXT_UI_OK, TEXT_COUNT, UI_NOTICE_MAIL, 5000);
        break;
    case 1430:
        ui_post(&(ui_event_t){.type = UI_EVENT_KEY_PRESS, .key = UI_KEY_GREEN, .modifiers = UI_MODIFIER_SK1});
        break;
    case 1440:
        check_int("the left key with SK1: no action", actions, 1);
        check("a text of its own", ui_notify_text(TEXT_UI_OK, "VA3BPF Junqiang", UI_NOTICE_INFO, 60000));
        break;
    case 1500:
        check("its text drawn", strcmp(notice_text, "VA3BPF Junqiang") == 0);
        break;
    case 1440 + 25400:
        n_draws = notice_draws;
        post_data(UI_DATA_TIME);
        break;
    case 1440 + 25450:
        check("60 s asked: still shown at 25.4 s", notice_draws > n_draws);
        break;
    case 1440 + 25600:
        n_draws = notice_draws;
        post_data(UI_DATA_TIME);
        break;
    case 1440 + 25700:
        check_int("closed at 25.5 s, the longest", notice_draws, n_draws);
        break;
    case NOTICE_ODD: // a time not a multiple of 100 ms: rounded up
        ui_notify(TEXT_UI_OK, TEXT_COUNT, UI_NOTICE_INFO, 1050);
        break;
    case NOTICE_ODD + 1040:
        n_draws = notice_draws;
        post_data(UI_DATA_TIME);
        break;
    case NOTICE_ODD + 1095:
        check("1050 ms asked: still shown at 1.095 s (1.1 s, rounded up)", notice_draws > n_draws);
        break;
    case NOTICE_ODD + 1150:
        n_draws = notice_draws;
        post_data(UI_DATA_TIME);
        break;
    case NOTICE_ODD + 1250:
        check_int("1050 ms asked: closed after 1.1 s", notice_draws, n_draws);
        break;
    default:
        break;
    }
}

static void u_notice(void)
{
    start(NULL, notice_script, NOTICE_ODD + 1300);
}

// The key beep after the screen handled the key: on a short press's release, a long press, a step of the knob; the
// long press's own beep; none for the PTT or after a long press's release; a screen's own beep once
static void beeps_script(void)
{
    switch (T()) {
    case 100:
        post_key(UI_EVENT_KEY_PRESS, UI_KEY_1);
        break;
    case 105:
        check_int("a press: no beep yet", beep_n, 0);
        post_key(UI_EVENT_KEY_RELEASE, UI_KEY_1);
        break;
    case 110:
        check("its release: the key beep", (beep_n == 1) && (beeps[0] == SOUND_KEY));
        post_key(UI_EVENT_KEY_PRESS, UI_KEY_2);
        post_key(UI_EVENT_KEY_LONG, UI_KEY_2);
        ui_post(&(ui_event_t){.type = UI_EVENT_KEY_RELEASE, .key = UI_KEY_2, .long_press = true});
        break;
    case 120:
        check("a long press: its own beep, none at its release", (beep_n == 2) && (beeps[1] == SOUND_KEY_LONG));
        ui_post(&(ui_event_t){.type = UI_EVENT_ROTARY, .steps = -1});
        break;
    case 130:
        check("the knob: the key beep", (beep_n == 3) && (beeps[2] == SOUND_KEY));
        post_key(UI_EVENT_KEY_PRESS, UI_KEY_PTT);
        post_key(UI_EVENT_KEY_RELEASE, UI_KEY_PTT);
        break;
    case 140:
        check_int("the PTT: none", beep_n, 3);
        set_beep = true;
        beep_for_next = SOUND_ACK;
        post_key(UI_EVENT_KEY_PRESS, UI_KEY_3);
        post_key(UI_EVENT_KEY_RELEASE, UI_KEY_3);
        post_key(UI_EVENT_KEY_PRESS, UI_KEY_3);
        post_key(UI_EVENT_KEY_RELEASE, UI_KEY_3);
        break;
    case 160:
        check("the screen's own beep once, then the key beep",
              (beep_n == 5) && (beeps[3] == SOUND_ACK) && (beeps[4] == SOUND_KEY));
        set_beep = true;
        beep_for_next = NULL;
        post_key(UI_EVENT_KEY_PRESS, UI_KEY_4);
        post_key(UI_EVENT_KEY_RELEASE, UI_KEY_4);
        break;
    case 170:
        check_int("the screen's no beep: none", beep_n, 5);
        break;
    default:
        break;
    }
}

static void u_beeps(void)
{
    start(NULL, beeps_script, 200);
}

// The radio on the channel the screens make: the first from the top with one; a service's own (kept) left alone; none
// (the receiver off); an event hook taking an event: the screen does not see it, the radio tuned after it
static bool hook_takes;
static int hooked;
static bool hook(const ui_event_t *ev)
{
    (void)ev;
    hooked++;
    return hook_takes;
}

static void tune_script(void)
{
    switch (T()) {
    case 100:
        ui_set_event_hook(hook);
        hook_takes = true;
        tunes = 0;
        n_seen = seen_n;
        post_key(UI_EVENT_KEY_PRESS, UI_KEY_7);
        break;
    case 110:
        check("the hook took it: not to the screen", (hooked == 1) && (seen_n == n_seen));
        check_int("the radio tuned after it", tunes, 1);
        hook_takes = false;
        post_key(UI_EVENT_KEY_PRESS, UI_KEY_8);
        break;
    case 120:
        check("the hook passed it on: to the screen", (hooked == 2) && (seen_n == n_seen + 1));
        ui_set_event_hook(NULL);
        break;
    default:
        break;
    }
}

static void u_tune(void)
{
    static const ui_screen_t kept = {NULL, NULL, handle, draw_top, kept_channel};
    static const ui_screen_t off = {NULL, NULL, handle, draw_top, off_channel};
    start(NULL, tune_script, 200);
    check("the home screen's channel", tuned == &channel_a);
    ui_push(&over, NULL);
    ui_push(&kept, NULL);
    tunes = 0;
    ui_tune();
    check_int("a service's channel kept: not tuned", tunes, 0);
    ui_replace(&off, NULL);
    ui_tune();
    check("a screen without a channel: the receiver off", (tunes == 1) && (tuned == NULL));
    ui_pop();
    ui_tune();
    check("popped: the home screen's channel again", tuned == &channel_a);
}

// Done as by the screen under the top one (the dual watch giving the channel screen its keys): the top one left and
// put back without entering it again, unless fn put another screen on top or keep() says no
static bool changed(void *arg)
{
    (void)arg;
    return true;
}
static bool pushes(void *arg)
{
    ui_push(&over, arg);
    return true;
}
static bool keep_yes(void) { return true; }
static bool keep_no(void) { return false; }

static void u_under(void)
{
    start(NULL, NULL, 10);
    check("only the home screen: nothing under it", !ui_under(changed, NULL, NULL));
    ui_push(&over, (void *)&channel_b);
    int e = enters, l = leaves;
    check("done under: put back", ui_under(changed, NULL, keep_yes));
    check("the top one on top again, its argument kept", (ui_top_screen() == &over) && (ui_arg() == &channel_b));
    check("left for it, not entered again", (leaves == l + 1) && (enters == e));
    check("put back without keep() too", ui_under(changed, NULL, NULL) && (ui_top_screen() == &over));
    check("keep() says no: not put back", !ui_under(changed, NULL, keep_no) && (ui_top_screen() == &home));
    ui_push(&over, NULL);
    check("fn pushed a screen: not put back", !ui_under(pushes, (void *)&channel_a, NULL));
    check("the screen fn pushed on top", (ui_top_screen() == &over) && (ui_arg() == &channel_a));
    int n = seen_n;
    ui_event_t ev = {.type = UI_EVENT_KEY_PRESS, .key = UI_KEY_UP};
    check("an event to the screen under", ui_handle_under(&ev, NULL) && (seen_n == n + 1) && (seen[n].key == UI_KEY_UP));
}

// A screenshot: every strip drawn, the one asked for held until the tool has read it (at most 10 s), the hold not
// counted in the frame's time
extern volatile uint32_t ui_frame_us[2];
static uint32_t held_at;
static void capture_script(void)
{
    if (T() == 100) {
        fb_capture_strip = 3;
        post_key(UI_EVENT_KEY_PRESS, UI_KEY_9);
    }
    if ((fb_capture_held == 3) && !held_at) {
        held_at = now;
    }
    if (held_at && (now == held_at + 500)) {
        fb_capture_strip = FB_STRIPS; // the tool read it
    }
    if (T() == 1000) {
        check_int("every strip drawn", strips, FB_STRIPS);
        check("the strip held until the tool read it", held_at && (fb_capture_held == FB_STRIPS));
        check("the hold not in the frame's time", ui_frame_us[1] < 500000);
        fb_capture_strip = 2; // the tool gone
        strips = 0;
        post_key(UI_EVENT_KEY_PRESS, UI_KEY_9);
    }
    if (T() == 1000 + 9900) {
        check_int("the tool gone: held at 9.9 s", fb_capture_held, 2);
    }
    if (T() == 1000 + 10200) {
        check_int("the tool gone: let go after 10 s", fb_capture_held, FB_STRIPS);
        check_int("the tool gone: every strip drawn", strips, FB_STRIPS);
    }
}

static void u_capture(void)
{
    start(NULL, capture_script, 1000 + 10300);
}

static const scenario_t scenarios[] = {
    {"u_start", u_start},
    {"u_frames", u_frames},
    {"u_data_merge", u_data_merge},
    {"u_timer", u_timer},
    {"u_timer_repeat", u_timer_repeat},
    {"u_flood", u_flood},
    {"u_notice", u_notice},
    {"u_beeps", u_beeps},
    {"u_tune", u_tune},
    {"u_under", u_under},
    {"u_capture", u_capture},
    {NULL, NULL},
};

int main(int argc, char **argv)
{
    return check_main(argc, argv, scenarios, setup);
}
