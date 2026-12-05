// src/ui/ui.c with its UI task's loop taken a step at a time: the task never starts on the PC, so the start and the
// body of ui_task() are the same steps in the same order, the events taken from the queue they were posted to.
#include <stdio.h>
#include "../../src/ui/ui.c"
#include "home_fakes.h"

// frames whose LCD, after only the windows of what changed, differs from the screen drawn whole, or drawn whole lacks
// a text its hashing pass has
int frames_not_whole;

// The tiles path (framebuffer.h) against the truth: the LCD as the frame left it, then the same screen drawn whole
// (draw_screen(): the frame's count and clock left alone, its texts the same), each text hashed drawn in a window.
// The LCD then shows the whole picture.
static void check_whole(void)
{
    static uint16_t was[FB_HEIGHT][FB_WIDTH];
    int sent = lcd_pixels;

    for (int32_t y = 0; y < FB_HEIGHT; y++) {
        for (int32_t x = 0; x < FB_WIDTH; x++) {
            was[y][x] = lcd_pixel(x, y);
        }
    }
    fb_invalidate();
    shown_whole_begin();
    fb_hash_begin();
    draw_screen();
    fb_hash_end();
    while (fb_next_window()) {
        draw_screen();
        fb_flush();
    }
    bool whole = ((lcd_pixels - sent) == (FB_WIDTH * FB_HEIGHT)) && (shown_whole_end() == 0);

    for (int32_t y = 0; whole && (y < FB_HEIGHT); y++) {
        for (int32_t x = 0; x < FB_WIDTH; x++) {
            if (was[y][x] != lcd_pixel(x, y)) {
                if (frames_not_whole == 0) {
                    printf("frame %u: the LCD at %d,%d is %04x, drawn whole %04x\n", (unsigned)frame_number, (int)x,
                           (int)y, was[y][x], lcd_pixel(x, y));
                }
                whole = false;
                break;
            }
        }
    }
    if (!whole) {
        frames_not_whole++;
    }
}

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
            check_whole();
            shown_frame_done(); // after the frame, sent or not: no window is drawn when nothing changed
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
