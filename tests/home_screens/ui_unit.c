// src/ui/ui.c with its UI task's loop taken a step at a time: the task never starts on the PC, so the start and the
// body of ui_task() are the same steps in the same order, the events taken from the queue they were posted to.
#include "../../src/ui/ui.c"
#include "home_fakes.h"

void ui_unit_begin(void)
{
    enter_top(NULL);
    if (start_on_top) {
        ui_push(start_on_top, NULL);
    }
    ui_tune();
}

static void step(ui_event_t *ev)
{
    if (ev->type == UI_EVENT_DATA) { // with those merged into it (ui_post()): the next one queued again
        ev->what = data_what;
        data_what = 0;
        data_queued = false;
    }
    if (notice_event(ev)) {
        return;
    }
    if (event_hook && event_hook(ev)) {
        ui_tune();
        return;
    }
    if (top() && top()->handle && top()->handle(ev)) {
        redraw = true;
    }
    ui_tune();
    if ((((ev->type == UI_EVENT_KEY_RELEASE) && !ev->long_press) || (ev->type == UI_EVENT_KEY_LONG) ||
         (ev->type == UI_EVENT_ROTARY)) &&
        (ev->key != UI_KEY_PTT)) {
        if (key_beep) {
            sound_play(((ev->type == UI_EVENT_KEY_LONG) && (key_beep == SOUND_KEY)) ? SOUND_KEY_LONG : key_beep);
        }
        key_beep = SOUND_KEY;
    }
}

void ui_unit_run(void)
{
    ui_event_t ev;

    for (;;) {
        if (redraw) {
            redraw = false;
            draw();
        }
        if (xQueueReceive(queue, &ev, 0) != pdTRUE) {
            return;
        }
        step(&ev);
    }
}

bool ui_unit_timer_due(uint32_t *due)
{
    *due = timer_due_ms;
    return timer_running;
}

void ui_unit_fire_timer(void)
{
    ui_event_t ev = {.type = UI_EVENT_TIMER};

    timer_running = false;
    step(&ev);
    ui_unit_run();
}
