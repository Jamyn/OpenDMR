// The real UI framework (src/ui/ui.c) in this unit, so the test can run its event step without the UI task and see
// the key beep it would play. ui_unit_event() is one turn of ui_task()'s loop; ui_unit_draw() its draw().
#include "ui.c"

#include "harness.h"

static ui_event_t posted[16]; // ui_post(): notices (queue is never created, the UI task never runs)
static int posted_count;

void ui_unit_reset(const ui_screen_t *home)
{
    depth = 0;
    event_hook = NULL;
    ui_replace(home, NULL);
    redraw = false;
    key_beep = SOUND_KEY;
    timer_running = false;
    notice.showing = false;
    notice.swallowed_key = -1;
    posted_count = 0;
    data_queued = false;
    data_what = 0;
    queue = (QueueHandle_t)posted; // ui_post() then goes to xQueueGenericSend() below
}

// As ui_task() takes a data event from the queue: the ones posted since merged into it (ui_post())
static void take(ui_event_t *ev)
{
    if (ev->type == UI_EVENT_DATA) {
        ev->what = data_what;
        data_what = 0;
        data_queued = false;
    }
}

BaseType_t xQueueGenericSend(QueueHandle_t q, const void *item, TickType_t wait, const BaseType_t position)
{
    (void)q;
    (void)wait;
    (void)position;
    if (posted_count >= (int)(sizeof(posted) / sizeof(posted[0]))) {
        return pdFALSE;
    }
    memcpy(&posted[posted_count++], item, sizeof(ui_event_t));
    return pdTRUE;
}

// As ui_task(): the notices first, then the screen on top; the key beep after a short press, a long one or a step
const int16_t *ui_unit_event(const ui_event_t *ev)
{
    const int16_t *played = NULL;

    for (int i = 0; i < posted_count; i++) {
        take(&posted[i]);
        notice_event(&posted[i]);
    }
    posted_count = 0;
    if (notice_event(ev)) {
        return NULL;
    }
    if (event_hook && event_hook(ev)) {
        ui_tune();
        return NULL;
    }
    if (top() && top()->handle && top()->handle(ev)) {
        redraw = true;
    }
    ui_tune(); // the radio on the channel the screens make now
    if ((((ev->type == UI_EVENT_KEY_RELEASE) && !ev->long_press) || (ev->type == UI_EVENT_KEY_LONG) ||
         (ev->type == UI_EVENT_ROTARY)) &&
        (ev->key != UI_KEY_PTT)) {
        played = key_beep;
        key_beep = SOUND_KEY;
    }
    for (int i = 0; i < posted_count; i++) {
        take(&posted[i]);
        notice_event(&posted[i]);
    }
    posted_count = 0;
    return played;
}

// The data event ui_post() queued (its UI_DATA_x merged), taken from the queue as the UI task takes it: false, none
bool ui_unit_data_posted(uint16_t *what)
{
    bool queued = data_queued;
    int kept = 0;

    *what = queued ? data_what : 0;
    data_what = 0;
    data_queued = false;
    for (int i = 0; i < posted_count; i++) { // the queue's entry for it gone too
        if (posted[i].type != UI_EVENT_DATA) {
            posted[kept++] = posted[i];
        }
    }
    posted_count = kept;
    return queued;
}

bool ui_unit_timer_running(void)
{
    return timer_running;
}

uint32_t ui_unit_timer_due(void)
{
    return timer_due_ms;
}

static int draw_passes;

void ui_unit_draw(void)
{
    int sent = fake_windows_sent;

    fake_clock_held = true; // a frame is drawn at one instant (ui_frame_ms()), as on the radio
    draw();
    fake_clock_held = false;
    draw_passes = 1 + (fake_windows_sent - sent); // the hashing pass, then one per window of what changed
}

int ui_unit_draw_passes(void)
{
    return draw_passes;
}

bool ui_unit_notice(text_id_t *line1, const char **line2)
{
    if (notice.showing) {
        *line1 = notice.line1;
        *line2 = (notice.line2 == NOTICE_TEXT) ? notice_text : NULL;
    }
    return notice.showing;
}

bool ui_unit_redraw_asked(void)
{
    bool asked = redraw;

    redraw = false;
    return asked;
}

text_id_t ui_unit_notice_says(void)
{
    return notice.showing ? notice.line2 : TEXT_COUNT;
}

int ui_unit_depth(void)
{
    return depth;
}

/* The rest of the FreeRTOS calls of ui.c: linked, never reached (no ui_start()) */
BaseType_t xQueueGenericSendFromISR(QueueHandle_t q, const void *const item, BaseType_t *const woken,
                                    const BaseType_t position)
{
    (void)woken;
    return xQueueGenericSend(q, item, 0, position);
}
BaseType_t xQueueReceive(QueueHandle_t q, void *const buffer, TickType_t wait)
{
    (void)q;
    (void)buffer;
    (void)wait;
    return pdFALSE;
}
QueueHandle_t xQueueGenericCreateStatic(const UBaseType_t length, const UBaseType_t size, uint8_t *storage,
                                        StaticQueue_t *buffer, const uint8_t type)
{
    (void)length;
    (void)size;
    (void)storage;
    (void)type;
    return (QueueHandle_t)buffer;
}
TaskHandle_t xTaskCreateStatic(TaskFunction_t code, const char *const name, const configSTACK_DEPTH_TYPE depth_words,
                               void *const parameters, UBaseType_t priority, StackType_t *const stack_buffer,
                               StaticTask_t *const task)
{
    (void)code;
    (void)name;
    (void)depth_words;
    (void)parameters;
    (void)priority;
    (void)stack_buffer;
    return (TaskHandle_t)task;
}
volatile uint32_t xPortSwitchRequired;
void vPortEnterCritical(void) {}
void vPortExitCritical(void) {}
