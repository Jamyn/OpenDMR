// The input task's keys (src/services/input.c scan(), included) on the PC: the keys read from a fake keypad and
// buttons, the UI's queue a model of ui.c's 16 events (xQueueSend without a wait: refused when full), taken by the UI
// task between passes unless it is held up (a long draw, a flash write, the screenshot tool's capture_hold()).
// What is checked comes from input.c's header and ui.h: a press, the long press after keypad_timer_long x 100 ms
// (400 ms unset), a repeat every keypad_timer_repeat x 100 ms (200 ms), the release saying whether it was long.
// Audit C-25: a release the full queue refused was never posted again; the PTT's left the radio transmitting.
#include <stdio.h>
#include <string.h>

#include "input.c"
#include "scenario.h"

/* ---- the UI's queue ---- */
#define QUEUE_LEN 16 // ui.c's queue
static ui_event_t queue[QUEUE_LEN];
static int queued;
static bool ui_held; // the UI task takes nothing
static ui_event_t taken[256]; // what the UI task took, in order
static int n_taken;

bool ui_post(const ui_event_t *ev)
{
    if (queued >= QUEUE_LEN) {
        return false;
    }
    queue[queued++] = *ev;
    return true;
}

static void ui_take(void)
{
    for (int i = 0; i < queued && n_taken < (int)(sizeof(taken) / sizeof(taken[0])); i++) {
        taken[n_taken++] = queue[i];
    }
    queued = 0;
}

// the queue filled by other events (knob steps, notices) while the UI is held
static void ui_fill(void)
{
    ui_event_t ev = {.type = UI_EVENT_ROTARY, .steps = 1};

    while (ui_post(&ev)) {
    }
}

/* ---- the keys and the clock ---- */
static uint32_t keypad, buttons;
static uint32_t last_keys, now_ms;

uint32_t keys_read_keypad(void) { return keypad; }
uint32_t keys_read_buttons(void) { return buttons; }

static void down(int key, bool on)
{
    uint32_t *m = (key == UI_KEY_PTT) ? &buttons : &keypad;
    uint32_t bit = (key == UI_KEY_PTT) ? KEYS_BUTTON_PTT : (1UL << key);

    *m = on ? (*m | bit) : (*m & ~bit);
}

// n input passes of 10 ms, the UI task taking the queue after each unless held
static void passes(int n)
{
    while (n-- > 0) {
        scan(&last_keys, now_ms);
        if (!ui_held) {
            ui_take();
        }
        now_ms += INPUT_PERIOD_MS;
    }
}

/* the events of one key as letters: P press, L long, R repeat, U release (u: release after a long press) */
static const char *events_of(int key)
{
    static char s[128];
    int n = 0;

    for (int i = 0; i < n_taken && n < (int)sizeof(s) - 1; i++) {
        const ui_event_t *e = &taken[i];

        if (e->type > UI_EVENT_KEY_RELEASE || e->key != key) {
            continue;
        }
        s[n++] = "PLRU"[e->type - UI_EVENT_KEY_PRESS];
        if (e->type == UI_EVENT_KEY_RELEASE && e->long_press) {
            s[n - 1] = 'u';
        }
    }
    s[n] = 0;
    return s;
}

static void check_events(const char *what, int key, const char *want)
{
    const char *got = events_of(key);

    if (strcmp(got, want) != 0) {
        printf("FAIL %s: is \"%s\", expected \"%s\"\n", what, got, want);
        failures++;
    }
}

/* ---- what input.c calls besides ---- */
settings_t settings;
bool settings_valid(void) { return false; } // the defaults: 400 ms long press, 200 ms repeat
void idle_activity(void) {}
void radio_eco_activity(void) {}
void radio_vox_key(bool ptt_held) { (void)ptt_held; }
void display_light_key(bool sk1_alone) { (void)sk1_alone; }
// input_task(), never run here
int32_t rotary_get_count(void) { return 0; }
int battery_percent(void) { return 0; }
uint32_t datetime_now(void) { return 0; }
uint32_t systime_get_ms(void) { return 0; }
volatile uint32_t systime_app_passes;
bool power_off_pending(void) { return false; }
void power_off(void) {}
void power_off_save_all(void) {}
bool settings_save_if_changed(void) { return false; }
bool idle_check_1s(void) { return false; }
void display_light_tick(uint32_t elapsed_ms) { (void)elapsed_ms; }
void aprs_tick(void) {}
void aprs_heard_tick(void) {}
void sms_tick(void) {}
TickType_t xTaskGetTickCount(void) { return 0; }
BaseType_t xTaskDelayUntil(TickType_t *const prev, const TickType_t inc) { (void)prev; (void)inc; return pdTRUE; }
TaskHandle_t xTaskCreateStatic(TaskFunction_t f, const char *const name, const configSTACK_DEPTH_TYPE depth, void *const arg,
                               UBaseType_t prio, StackType_t *const stack, StaticTask_t *const tcb)
{
    (void)f; (void)name; (void)depth; (void)arg; (void)prio; (void)stack; (void)tcb;
    return NULL;
}

/* ---- scenarios ---- */

// Unchanged by C-25: a short press; a held key's press, long press at 400 ms, repeats every 200 ms, its release
// marked long; two keys at once; a side button held given as the modifier
static void keys(void)
{
    down(UI_KEY_5, true);
    passes(5);
    down(UI_KEY_5, false);
    passes(1);
    check_events("a short press", UI_KEY_5, "PU");

    n_taken = 0;
    down(UI_KEY_UP, true);
    passes(40); // 0 .. 390 ms: no long press yet
    check_events("no long press before 400 ms", UI_KEY_UP, "P");
    passes(1); // 400 ms
    check_events("the long press at 400 ms", UI_KEY_UP, "PL");
    passes(60); // 410 .. 1000 ms: repeats at 600, 800, 1000 ms
    check_events("a repeat every 200 ms", UI_KEY_UP, "PLRRR");
    down(UI_KEY_UP, false);
    passes(1);
    check_events("the release after a long press", UI_KEY_UP, "PLRRRu");

    n_taken = 0;
    down(UI_KEY_SK1, true);
    passes(1);
    down(UI_KEY_1, true);
    down(UI_KEY_2, true);
    passes(1);
    down(UI_KEY_1, false);
    down(UI_KEY_2, false);
    down(UI_KEY_SK1, false);
    passes(1);
    check_events("key 1 with SK1", UI_KEY_1, "PU");
    check_events("key 2 with SK1", UI_KEY_2, "PU");
    check_int("key 1's press with SK1 as its modifier", taken[1].modifiers, UI_MODIFIER_SK1);
    check_events("SK1", UI_KEY_SK1, "PU");

    // refused presses, long presses and repeats are left out as before (the UI catches up on what follows)
    n_taken = 0;
    ui_held = true;
    ui_fill();
    down(UI_KEY_9, true);
    passes(50);
    ui_held = false;
    passes(20);
    check_events("a held key's refused events not posted again", UI_KEY_9, "R");
    down(UI_KEY_9, false);
    passes(1);
    check_int("nothing left in the queue", queued, 0);
}

// Audit C-25: the PTT held (its long press, then a repeat every 200 ms fill the 16 events), the UI task held up for
// 3.5 s, the PTT let go: its release refused by the full queue. The transmit screen ends the transmission only on that
// release (app/tx_screen.c handle()), so it must reach the UI once the queue has room, still marked long.
static void ptt_release_refused(void)
{
    down(UI_KEY_PTT, true);
    passes(1);
    check_events("the PTT pressed", UI_KEY_PTT, "P");
    ui_held = true;
    passes(350); // the long press at 400 ms and a repeat every 200 ms from 600 ms: the 16 slots full
    ui_fill();
    down(UI_KEY_PTT, false);
    passes(5); // released: refused
    ui_held = false;
    passes(3);
    char got[128];

    strcpy(got, events_of(UI_KEY_PTT)); // events_of()'s buffer is used again below
    size_t n = strlen(got);

    passes(100);
    // the events of the whole press end with its one release, marked long
    check("the PTT release posted once the queue has room",
          (n > 0) && (got[n - 1] == 'u') && (strchr(got, 'u') == got + n - 1) && !strchr(got, 'U') &&
              (strcmp(events_of(UI_KEY_PTT), got) == 0));
    check_int("nothing left in the queue", queued, 0);
}

// Audit C-25: a release refused, then the key pressed again: its release first, then the new press, as on the keys
static void release_before_next_press(void)
{
    // the queue has room again in the pass the key goes down again
    down(UI_KEY_GREEN, true);
    passes(2);
    ui_held = true;
    ui_fill();
    down(UI_KEY_GREEN, false);
    passes(1); // refused
    ui_take();
    ui_held = false;
    down(UI_KEY_GREEN, true);
    passes(1);
    down(UI_KEY_GREEN, false);
    passes(1);
    check_events("a release before the next press", UI_KEY_GREEN, "PUPU");

    // still full when it goes down again, for 0.5 s: the new press (and its long press) wait behind the release
    n_taken = 0;
    down(UI_KEY_RED, true);
    passes(2);
    ui_held = true;
    ui_fill();
    down(UI_KEY_RED, false);
    passes(3); // refused
    down(UI_KEY_RED, true);
    passes(50);
    ui_held = false;
    passes(2); // the UI takes the queue after the first pass
    down(UI_KEY_RED, false);
    passes(1);
    check_events("a release before the next press", UI_KEY_RED, "PUPU");
}

int main(int argc, char **argv)
{
    static const scenario_t scenarios[] = {
        {"keys", keys},
        {"ptt_release_refused", ptt_release_refused},
        {"release_before_next_press", release_before_next_press},
        {NULL, NULL},
    };

    return check_main(argc, argv, scenarios, NULL);
}
