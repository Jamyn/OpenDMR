/*
 * The dual watch after a scan (src/app/dual_watch.c), on the PC.
 *
 * va3bpf/OpenDMR#198: a scan started from the dual watch (SK1 + UP, the home screen's key) turned the dual watch off
 * for good. Expected (the fix 5b0a16e, #204, and Codex review #14 of the test plan): the scan only pauses it; the
 * option stays on and nothing is saved, so a power off during the scan keeps it; when the scan stops, the dual watch
 * comes back with the channel the scan stopped on as the selected path and the other path as it was. Control: the
 * dual watch off before the scan stays off. The editing screen during the scan does what it says.
 *
 * dual_watch.c is included so its screen's static enter() and handle() are reached through dual_watch_screen. Below
 * it: the UI (push, pop, post, the screen under), the home screen (its channel, whether it scans) and the settings
 * are small fakes that record what happened; the rest (drawing, the radio, DMR) does nothing.
 */
#include <stdio.h>
#include "../../src/app/dual_watch.c"

static int failures;

#define CHECK(cond, ...)                 \
    do {                                 \
        if (!(cond)) {                   \
            printf("FAIL " __VA_ARGS__); \
            printf("\n");                \
            failures++;                  \
        }                                \
    } while (0)

/* ---- the fakes that matter ---- */

settings_t settings;
static int saves;                // settings_save_if_changed() with something changed
static bool changed;
static int home_ref;             // the channel the home screen shows (channel_details_current_ref())
static bool home_scanning;       // the home screen's scan
static bool key_starts_scan;     // the key given to the home screen starts its scan
static codeplug_channel_t home_ch;
static int posted_dual_watch;    // ui_post() of UI_DATA_DUAL_WATCH
static const ui_screen_t *pushed;
static int pops;

static const codeplug_channel_t *home_channel_of_screen(void)
{
    return &home_ch;
}
const ui_screen_t channel_screen = {.channel = home_channel_of_screen};
const ui_screen_t vfo_screen = {0};

void settings_set_option(uint32_t bit, bool on)
{
    settings.bitfield_options = on ? (settings.bitfield_options | bit) : (settings.bitfield_options & ~bit);
}
void settings_changed(void)
{
    changed = true;
}
bool settings_save_if_changed(void)
{
    saves += changed ? 1 : 0;
    changed = false;
    return true;
}
int channel_details_current_ref(void)
{
    return home_ref;
}
int channel_screen_scanning(void)
{
    return home_scanning ? 1 : 0;
}
bool codeplug_channel_in_use(int number)
{
    return number > 0;
}
bool codeplug_get_channel(int number, codeplug_channel_t *channel)
{
    memset(channel, 0, sizeof(*channel));
    channel->rx_freq = channel->tx_freq = 43300000u + (uint32_t)number * 2500u;
    return true;
}
bool ui_post(const ui_event_t *ev)
{
    posted_dual_watch += ((ev->type == UI_EVENT_DATA) && (ev->what & UI_DATA_DUAL_WATCH)) ? 1 : 0;
    return true;
}
void ui_push(const ui_screen_t *screen, void *arg)
{
    (void)arg;
    pushed = screen;
}
void ui_pop(void)
{
    pops++;
}
// As ui.c: the screen under (the home screen) takes the event; the dual watch stays on top if keep() says so
bool ui_handle_under(const ui_event_t *ev, bool (*keep)(void))
{
    (void)ev;
    if (key_starts_scan) {
        home_scanning = true;
    }
    return !keep || keep();
}

/* ---- the rest: nothing ---- */

void bars_draw_keys(const char *l, const char *r) { (void)l, (void)r; }
void bars_draw_status(const bars_status_t *d) { (void)d; }
const char *bars_power_label(int level) { (void)level; return ""; }
bool channel_screen_select(int n, int own_zone) { (void)n; (void)own_zone; return true; }
void channel_screen_set_squelch(uint8_t s) { (void)s; }
int channel_screen_typed(void) { return 0; }
bool codeplug_get_contact(int i, codeplug_contact_t *c) { (void)i, (void)c; return false; }
bool codeplug_get_rx_group(int n, codeplug_rx_group_t *g) { (void)n, (void)g; return false; }
const char *codeplug_mode_name(uint8_t m) { (void)m; return ""; }
void codeplug_text_name(const char *n, int l, char *o, size_t s) { (void)n, (void)l; if (s) o[0] = 0; }
bool dmr_call(dmr_call_t *c) { (void)c; return false; }
bool dmr_has_sync(void) { return false; }
void dmr_ids_caller_text(uint32_t id, char *t, size_t s) { (void)id; if (s) t[0] = 0; }
void dmr_set_tx_id(uint32_t id) { (void)id; }
void draw_fill_rect(int32_t x, int32_t y, int32_t w, int32_t h, theme_colour_t c) { (void)x, (void)y, (void)w, (void)h, (void)c; }
void draw_text(int32_t x, int32_t y, const char *t, const font_t *f, font_align_t a, theme_colour_t c) { (void)x, (void)y, (void)t, (void)f, (void)a, (void)c; }
void draw_text_fitted(int32_t x, int32_t y, const char *t, const font_t *f, int32_t w, theme_colour_t c) { (void)x, (void)y, (void)t, (void)f, (void)w, (void)c; }
bool extra_option(uint32_t b) { (void)b; return false; }
int32_t font_draw_text(int32_t x, int32_t y, const char *t, const font_t *f, font_align_t a, uint16_t c) { (void)y, (void)t, (void)f, (void)a, (void)c; return x; }
const font_t font_roboto14, font_roboto17, font_roboto20, font_roboto24_bold, font_roboto32_bold;
int32_t font_text_width(const font_t *f, const char *t) { (void)f, (void)t; return 0; }
int32_t icons_draw(int32_t x, int32_t y, icons_id_t i, theme_colour_t c) { (void)y, (void)i, (void)c; return x; }
keymap_action_t keymap_action(const ui_event_t *ev, uint8_t s) { (void)ev, (void)s; return (keymap_action_t)0; }
int32_t layout_column(layout_row_t *r, int n, int g, int32_t t) { (void)r, (void)n, (void)g; return t; }
void layout_text(const char *t, const font_t *const *f, int n, int32_t x, int32_t y, int32_t w, int32_t h, theme_colour_t c) { (void)t, (void)f, (void)n, (void)x, (void)y, (void)w, (void)h, (void)c; }
bool lock_screen_filter(const ui_event_t *ev) { (void)ev; return false; }
bool radio_audio_heard(void) { return false; }
int radio_band_of(uint32_t f) { (void)f; return 0; }
bool radio_has_carrier(void) { return false; }
bool radio_is_receiving(void) { return false; }
void radio_set_scanning(bool on) { (void)on; }
void radio_set_dual_watch(bool on) { (void)on; }
void radio_set_dual_watch_held(bool held) { (void)held; }
bool radio_monitoring_channel(const codeplug_channel_t *c) { (void)c; return false; }
bool p25_radio_following(void) { return false; }
bool dstar_radio_heard_within(uint32_t ms); // not in dstar_radio.h before audit C-05's fix
bool nxdn_radio_heard_within(uint32_t ms) { (void)ms; return false; }
bool m17_radio_heard_within(uint32_t ms) { (void)ms; return false; }
bool ysf_radio_heard_within(uint32_t ms) { (void)ms; return false; }
bool dstar_radio_heard_within(uint32_t ms) { (void)ms; return false; }
void p25_radio_set_target(uint16_t nac, uint16_t tgid) { (void)nac; (void)tgid; }
// NXDN, M17, YSF and D-STAR targets (audit C-16's fix sets them for the other path)
uint16_t nxdn_id_get(void); // nxdn_id.h, not included by dual_watch.c before that fix
uint16_t nxdn_id_get(void) { return 0; }
void nxdn_radio_set_target(uint8_t ran, uint16_t src, uint16_t dst, bool individual)
{
    (void)ran, (void)src, (void)dst, (void)individual;
}
void m17_radio_set_can(uint8_t can) { (void)can; }
void ysf_radio_set_dgid(uint8_t dgid) { (void)dgid; }
void dstar_radio_set_channel(bool via_repeater) { (void)via_repeater; }
int radio_signal_dbm(void) { return -130; }
bool frame_receiving(void) { return false; }
int frame_signal_dbm(void) { return -130; }
bool frame_dmr_call(dmr_call_t *c) { (void)c; return false; }
bool frame_p25_call(p25_call_t *c) { (void)c; return false; }
bool frame_nxdn_call(nxdn_call_t *c) { (void)c; return false; }
bool frame_m17_call(m17_call_t *c) { (void)c; return false; }
bool frame_ysf_call(ysf_call_t *c) { (void)c; return false; }
bool frame_dstar_call(dstar_call_t *c) { (void)c; return false; }
void card_draw(int32_t y0, int32_t y1, int32_t r, bool e, uint16_t c) { (void)y0, (void)y1, (void)r, (void)e, (void)c; }
void card_draw_faded(int32_t y0, int32_t y1, int32_t r, bool e, uint16_t c) { (void)y0, (void)y1, (void)r, (void)e, (void)c; }
void card_draw_framed(int32_t y0, int32_t y1, int32_t r, uint16_t c, int32_t t, bool e) { (void)y0, (void)y1, (void)r, (void)c, (void)t, (void)e; }
int32_t tag_width(icons_id_t i, const char *t, const font_t *f) { (void)i, (void)t, (void)f; return 0; }
int32_t tag_draw(int32_t x, int32_t y, int32_t h, icons_id_t i, const char *t, const font_t *f, theme_colour_t c) { (void)y, (void)h, (void)i, (void)t, (void)f, (void)c; return x; }
int32_t mode_box_width(const font_t *f) { (void)f; return 0; }
int32_t mode_box_draw(int32_t x, int32_t y, int32_t h, const char *m, const font_t *f) { (void)y, (void)h, (void)m, (void)f; return x; }
const freq_style_t FREQ_STYLE_DUAL_WATCH = {&font_roboto17, NULL, 0};
int32_t freq_text_draw(int32_t x, int32_t y, const char *t, const freq_style_t *s, theme_colour_t c) { (void)y, (void)t, (void)s, (void)c; return x; }
bool fb_window_rows(int32_t y0, int32_t y1) { (void)y0, (void)y1; return true; }
bool layout_row_drawn(const layout_row_t *r, int32_t over) { (void)over; return !r->removed; }
void s_meter_draw_bar(int32_t x, int32_t y, int32_t w, int32_t h, const s_meter_data_t *d) { (void)x, (void)y, (void)w, (void)h, (void)d; }
void s_meter_draw(int32_t y, const s_meter_data_t *d) { (void)y, (void)d; }
void s_meter_set_signal(s_meter_data_t *d, int dbm) { (void)d, (void)dbm; }
uint32_t systime_get_ms(void) { return 1000; }
uint32_t ui_frame_ms(void) { return 1000; }
const char *text(text_id_t id) { (void)id; return ""; }
uint16_t theme_colour(theme_colour_t c) { (void)c; return 0; }
void tones_format(uint16_t t, char *o, size_t s) { (void)t; if (s) o[0] = 0; }
void tx_screen_open(const char *l, const char *t, const codeplug_channel_t *c) { (void)l, (void)t, (void)c; }
void tx_target_get(const codeplug_channel_t *c, tx_target_t *t) { (void)c; memset(t, 0, sizeof(*t)); }
void ui_timer_start(uint32_t ms) { (void)ms; }
bool ui_under(bool (*fn)(void *), void *arg, bool (*keep)(void)) { (void)fn, (void)arg, (void)keep; return false; }
const ui_screen_t *ui_top_screen(void) { return NULL; } // dual_watch.c select_path() (audit C-23)
int vfo_screen_current(void) { return 0; }
bool vfo_screen_draw_entry(int32_t x, int32_t y, const font_t *f) { (void)x, (void)y, (void)f; return false; }
void vfo_screen_draw_step_marks(int32_t x, int32_t y, const char *fr, const freq_style_t *f, unsigned s, bool tx, int r) { (void)x, (void)y, (void)fr, (void)f, (void)s, (void)tx, (void)r; }
bool vfo_screen_editing_tx(void) { return false; }
bool vfo_screen_is_home(void) { return false; }
void vfo_screen_leave(void) {}
int vfo_screen_scanning(void) { return 0; }
void vfo_screen_show(void) {}
unsigned vfo_screen_step(void) { return 0; }
bool vfo_screen_typing(void) { return false; }
codeplug_channel_t *vfo_screen_vfo(int v) { static codeplug_channel_t vfo[2]; return &vfo[v & 1]; }

/* ---- the test ---- */

// The radio as the user left it: dual watch on or off, paths channel 1 (selected) and channel 2, channel 1 shown
static void start(bool dual_watch)
{
    memset(&settings, 0, sizeof(settings));
    settings_set_option(BIT_DUAL_WATCH, dual_watch);
    settings_set_option(BIT_DW_TX_1, true);
    settings.dual_watch_path[0] = 1;
    settings.dual_watch_path[1] = 2;
    home_ref = 1;
    home_scanning = false;
    key_starts_scan = false;
    posted_dual_watch = 0;
    pushed = NULL;
    pops = 0;
    saves = 0;
    changed = false;
    codeplug_get_channel(1, &home_ch);
}

// SK1 + UP on the dual watch screen: the home screen's key, which starts its scan
static bool scan_key(void)
{
    ui_event_t ev = {.type = UI_EVENT_KEY_PRESS, .key = UI_KEY_UP, .modifiers = UI_MODIFIER_SK1};

    key_starts_scan = true;
    (void)dual_watch_screen.handle(&ev);
    key_starts_scan = false;
    return home_scanning;
}

// The scan stops on a channel (scan_stop() calls dual_watch_scan_ended()), then the home screen gets the event
static void scan_stops_on(int channel)
{
    home_scanning = false;
    home_ref = channel;
    codeplug_get_channel(channel, &home_ch);
    dual_watch_scan_ended();
    if (posted_dual_watch) {
        (void)dual_watch_show(); // channel_screen.c on UI_DATA_DUAL_WATCH
    }
}

static void dual_watch_on_scan_stops(void)
{
    start(true);
    if (!dual_watch_show()) {
        CHECK(false, "dual watch on: not shown");
        return;
    }
    dual_watch_screen.enter(NULL);
    CHECK(scan_key(), "dual watch on: the scan key did not start the home screen's scan");

    // during the scan: paused, the option kept, nothing saved
    CHECK(!dual_watch_is_on(), "dual watch on, during the scan: still watching (the scan has the receiver)");
    CHECK(settings.bitfield_options & BIT_DUAL_WATCH, "dual watch on, during the scan: the option turned off (#198)");
    CHECK(saves == 0, "dual watch on, during the scan: settings saved %d times, expected none", saves);

    // the scan stops on channel 5: back, channel 5 the selected path, channel 2 the other
    pushed = NULL;
    scan_stops_on(5);
    CHECK(posted_dual_watch == 1, "dual watch on, scan stopped: %d dual watch events, expected 1", posted_dual_watch);
    CHECK(dual_watch_is_on(), "dual watch on, scan stopped: not watching again (#198)");
    CHECK(pushed == &dual_watch_screen, "dual watch on, scan stopped: the dual watch screen not shown again (#198)");
    dual_watch_screen.enter(NULL);
    CHECK(settings.dual_watch_path[selected()] == 5, "dual watch on, scan stopped: the selected path is %d, expected 5",
          settings.dual_watch_path[selected()]);
    CHECK(settings.dual_watch_path[1 - selected()] == 2, "dual watch on, scan stopped: the other path is %d, expected 2",
          settings.dual_watch_path[1 - selected()]);
    CHECK(dual_watch_screen.channel()->rx_freq == home_ch.rx_freq,
          "dual watch on, scan stopped: listening on %lu, expected channel 5 (%lu)",
          (unsigned long)dual_watch_screen.channel()->rx_freq, (unsigned long)home_ch.rx_freq);

    // a second stop (stop mode, then leaving the screen): nothing more
    dual_watch_scan_ended();
    CHECK(posted_dual_watch == 1, "dual watch on, scan stopped twice: %d events, expected 1", posted_dual_watch);
}

static void dual_watch_off_scan_stops(void)
{
    start(false);
    CHECK(!dual_watch_show(), "dual watch off: shown");
    home_scanning = true; // the scan from the home screen
    scan_stops_on(5);
    CHECK(posted_dual_watch == 0, "dual watch off, scan stopped: %d dual watch events, expected none", posted_dual_watch);
    CHECK(!dual_watch_is_on() && (pushed == NULL), "dual watch off, scan stopped: the dual watch came on");
}

static void grid_during_scan(void)
{
    // turned off from the editing screen during the scan: off, and the scan's end does not bring it back
    start(true);
    (void)dual_watch_show();
    dual_watch_screen.enter(NULL);
    (void)scan_key();
    dual_watch_set(false);
    CHECK(!(settings.bitfield_options & BIT_DUAL_WATCH), "editing screen off during the scan: the option still on");
    scan_stops_on(5);
    CHECK(posted_dual_watch == 0 && !dual_watch_is_on(), "editing screen off during the scan: back on after it");

    // turned on again during the scan: on at once (as asked), the scan's end posts nothing more
    start(true);
    (void)dual_watch_show();
    dual_watch_screen.enter(NULL);
    (void)scan_key();
    dual_watch_set(true);
    CHECK(dual_watch_is_on(), "editing screen on during the scan: not on");
    scan_stops_on(5);
    CHECK(posted_dual_watch == 0, "editing screen on during the scan: %d events at its end, expected none",
          posted_dual_watch);
}

int main(void)
{
    dual_watch_on_scan_stops();
    dual_watch_off_scan_stops();
    grid_during_scan();
    if (failures) {
        printf("%d checks failed\n", failures);
        return 1;
    }
    printf("dual watch after a scan: all checks passed\n");
    return 0;
}
