/*
 * The dual watch screen (src/app/dual_watch.c) on the PC: the watch of two paths in turn, the hold on a signal, the
 * PTT's path, turning it on and off, the keys and the panels drawn.
 *
 * Expected values come from the file's header comment (the spec): a dwell on each path (FM 135 ms, DMR 150 ms) after a
 * 30 ms settle; a carrier or sync is checked for audio (FM 500 ms, DMR 1500 ms); a signal holds the path while it lasts
 * and 3 s after; the PTT goes to the path heard last for 10 s after its signal, else to the selected path.
 *
 * dual_watch.c is included so its static functions are reached through dual_watch_screen. The UI, the home screen
 * (channel or VFO), the codeplug and the radio are fakes that record what happened; drawing is logged as text.
 * One scenario per process (argv[1]): the screen's state is static.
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

/* ---- the codeplug ---- */

#define CHANNELS 16
static codeplug_channel_t channels[CHANNELS + 1];
static bool in_use[CHANNELS + 1];
static codeplug_contact_t contacts[5];
static codeplug_rx_group_t groups[2];

static void set_channel(int n, uint8_t mode, uint32_t freq)
{
    codeplug_channel_t *c = &channels[n];

    memset(c, 0, sizeof(*c));
    snprintf(c->name, sizeof(c->name), "Chan%d", n);
    c->rx_freq = c->tx_freq = freq;
    c->mode = mode;
    c->rx_tone = c->tx_tone = CODEPLUG_CSS_NONE;
    in_use[n] = true;
}

bool codeplug_channel_in_use(int number)
{
    return (number > 0) && (number <= CHANNELS) && in_use[number];
}
bool codeplug_get_channel(int number, codeplug_channel_t *channel)
{
    if (!codeplug_channel_in_use(number)) {
        return false;
    }
    memcpy(channel, &channels[number], sizeof(*channel));
    return true;
}
bool codeplug_get_contact(int i, codeplug_contact_t *c)
{
    if ((i <= 0) || (i >= 5) || (contacts[i].id == 0)) {
        return false;
    }
    *c = contacts[i];
    return true;
}
bool codeplug_get_rx_group(int n, codeplug_rx_group_t *g)
{
    if ((n <= 0) || (n >= 2)) {
        return false;
    }
    *g = groups[n];
    return true;
}
const char *codeplug_mode_name(uint8_t m)
{
    return (m == CODEPLUG_MODE_DMR) ? "DMR" : "FM";
}
void codeplug_text_name(const char *n, int l, char *o, size_t s)
{
    size_t i = 0;

    for (; (i + 1 < s) && ((int)i < l) && n[i] && ((uint8_t)n[i] != 0xFF); i++) {
        o[i] = n[i];
    }
    if (s) {
        o[i] = '\0';
    }
}

/* ---- settings ---- */

settings_t settings;
static int saves;
static bool changed;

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

/* ---- NXDN, M17, YSF and D-STAR targets: what the radio transmits to (audit C-16) ---- */

#include "nxdn_id.h"

#define NXDN_ID 4321
static struct {
    int sets;
    uint8_t ran;
    uint16_t src, dst;
    bool individual;
} nxdn_tx;
static struct {
    int sets;
    int value;
} m17_tx, ysf_tx, dstar_tx;

uint16_t nxdn_id_get(void) { return NXDN_ID; }
void nxdn_radio_set_target(uint8_t ran, uint16_t src, uint16_t dst, bool individual)
{
    nxdn_tx.sets++;
    nxdn_tx.ran = ran;
    nxdn_tx.src = src;
    nxdn_tx.dst = dst;
    nxdn_tx.individual = individual;
}
void m17_radio_set_can(uint8_t can) { m17_tx.sets++, m17_tx.value = can; }
void ysf_radio_set_dgid(uint8_t dgid) { ysf_tx.sets++, ysf_tx.value = dgid; }
void dstar_radio_set_channel(bool via_repeater) { dstar_tx.sets++, dstar_tx.value = via_repeater; }

// The home screen's tx_target_apply(), for these modes: its channel's RAN (TG 100), CAN, DG-ID or route
static void home_target(const codeplug_channel_t *c)
{
    if (c->mode == CODEPLUG_MODE_NXDN) {
        nxdn_radio_set_target(codeplug_nxdn_ran(c), NXDN_ID, 100, false);
    } else if (c->mode == CODEPLUG_MODE_M17) {
        m17_radio_set_can(codeplug_m17_can(c));
    } else if (c->mode == CODEPLUG_MODE_YSF) {
        ysf_radio_set_dgid(codeplug_ysf_dgid(c));
    } else if (c->mode == CODEPLUG_MODE_DSTAR) {
        dstar_radio_set_channel(codeplug_dstar_via_repeater(c));
    }
}

/* ---- the home screen (channel or VFO) ---- */

static int home_ref;           // channel_details_current_ref(): a channel, -1 / -2 VFO A / B, 0 none
static codeplug_channel_t home_ch;
static codeplug_channel_t vfos[2];
static bool vfo_home;
static int vfo_current;
static int typed;
static bool vfo_entry;
static int last_select_zone = -2; // channel_screen_select()'s own_zone: the path's zone (-1: none)
static int selects, last_select, vfo_shows, vfo_leaves, sql_sets, last_sql, step_marks;
static bool home_scanning;
static void (*home_key)(const ui_event_t *ev); // what the home screen does with a key given to it
static uint32_t target_id;                    // tx_target_get(): the home screen's target
// As ui.c (audit C-23): vfo_screen_leave() / vfo_screen_show() replace the home screen, whose enter() reads its channel
// again (the changes made there forgotten) and shows the dual watch again on a new level, so ui_under() is false
static bool swap_home, home_swapped;

// The home screen shows ref: its channel as the codeplug has it, or the VFO
static void home_on(int ref)
{
    home_ref = ref;
    if (ref > 0) {
        codeplug_get_channel(ref, &home_ch);
        vfo_home = false;
    } else if (ref < 0) {
        vfo_current = -1 - ref;
        memcpy(&home_ch, &vfos[vfo_current], sizeof(home_ch));
        vfo_home = true;
    }
}

static const codeplug_channel_t *home_channel_of_screen(void)
{
    home_target(&home_ch); // the radio gets its target when its channel is asked (tx_target_apply())
    return &home_ch;
}
const ui_screen_t channel_screen = {.channel = home_channel_of_screen};
const ui_screen_t vfo_screen = {.channel = home_channel_of_screen};

int channel_details_current_ref(void) { return home_ref; }
int channel_screen_scanning(void) { return home_scanning ? 1 : 0; }
int vfo_screen_scanning(void) { return 0; }
bool channel_screen_select(int n, int own_zone)
{
    selects++;
    last_select = n;
    last_select_zone = own_zone;
    if (own_zone >= 0) {
        settings.current_zone = (int16_t)own_zone; // its own zone opened (the channel still in it)
    }
    home_ref = n;
    codeplug_get_channel(n, &home_ch); // the channel screen on it (the VFO screen still on top, if it was)
    return true;
}
void channel_screen_set_squelch(uint8_t s)
{
    sql_sets++;
    last_sql = s;
    home_ch.sql = s;
}
int channel_screen_typed(void) { return typed; }
int vfo_screen_current(void) { return vfo_current; }
bool vfo_screen_is_home(void) { return vfo_home; }
void vfo_screen_leave(void)
{
    vfo_leaves++;
    vfo_home = false;
    if (swap_home) {
        home_on(home_ref);
        home_swapped = true;
    }
}
void vfo_screen_show(void)
{
    vfo_shows++;
    home_on(-1 - settings.current_vfo_number);
    home_swapped = swap_home;
}
codeplug_channel_t *vfo_screen_vfo(int v) { return &vfos[v & 1]; }
bool vfo_screen_draw_entry(int32_t x, int32_t y, const font_t *f) { (void)x, (void)y, (void)f; return vfo_entry; }
void vfo_screen_draw_step_marks(int32_t x, int32_t y, const char *fr, const freq_style_t *f, unsigned s, bool tx, int r)
{
    (void)x, (void)y, (void)fr, (void)f, (void)s, (void)tx, (void)r;
    step_marks++;
}
bool vfo_screen_editing_tx(void) { return false; }
unsigned vfo_screen_step(void) { return 0; }
bool vfo_screen_typing(void) { return vfo_entry; }
void tx_target_get(const codeplug_channel_t *c, tx_target_t *t)
{
    (void)c;
    memset(t, 0, sizeof(*t));
    t->id = target_id;
}

/* ---- the UI ---- */

static int pops, keymaps, posted;
static const ui_screen_t *pushed;
static uint32_t timer_ms;

bool ui_post(const ui_event_t *ev)
{
    posted += ((ev->type == UI_EVENT_DATA) && (ev->what & UI_DATA_DUAL_WATCH)) ? 1 : 0;
    return true;
}
void ui_push(const ui_screen_t *screen, void *arg)
{
    (void)arg;
    pushed = screen;
}
void ui_pop(void) { pops++; }
void ui_timer_start(uint32_t ms) { timer_ms = ms; }
// As ui.c: fn done by the screen under, then the dual watch back on top if keep() says so
static const ui_screen_t *top_screen;
bool ui_under(bool (*fn)(void *), void *arg, bool (*keep)(void))
{
    bool kept;

    home_swapped = false;
    if (swap_home) {
        dual_watch_screen.leave();
    }
    (void)fn(arg);
    if (home_swapped) { // the new home screen's enter(): dual_watch_show(), the screen pushed and entered
        kept = dual_watch_show();
        if (kept) {
            dual_watch_screen.enter(NULL);
        }
        top_screen = kept ? &dual_watch_screen : &channel_screen;
        return false;
    }
    kept = !keep || keep();
    top_screen = kept ? &dual_watch_screen : &channel_screen;
    return kept;
}
const ui_screen_t *ui_top_screen(void) { return top_screen; }
static bool under_replaced; // the home screen pushed a screen (the lock PIN's lock page): not back on top
bool ui_handle_under(const ui_event_t *ev, bool (*keep)(void))
{
    if (home_key) {
        home_key(ev);
    }
    return !under_replaced && (!keep || keep());
}
keymap_action_t keymap_action(const ui_event_t *ev, uint8_t s)
{
    (void)ev, (void)s;
    keymaps++;
    return (keymap_action_t)0;
}
static bool locked;
bool lock_screen_filter(const ui_event_t *ev) { (void)ev; return locked; }

/* ---- the radio and DMR ---- */

static uint32_t now;
static bool audio, carrier, sync, scanning, receiving;
static int tx_ids;
static uint32_t last_tx_id;
static int txs;
static codeplug_channel_t tx_channel;
static char tx_name[32];
static bool call_on;
static uint32_t call_source;
static const char *caller_text = "";

uint32_t systime_get_ms(void) { return now; }
uint32_t ui_frame_ms(void) { return now; } // the frame drawn at once: its time is the time now
bool radio_audio_heard(void) { return audio; }
bool radio_has_carrier(void) { return carrier; }
bool dmr_has_sync(void) { return sync; }
bool radio_is_receiving(void) { return receiving; }
static bool dual_watch_radio, p25_following, monitored;
static bool scan_without_dual_watch; // the scan began before the radio was told it is the dual watch (ends a monitor)
void radio_set_scanning(bool on)
{
    scan_without_dual_watch = scan_without_dual_watch || (on && !dual_watch_radio);
    scanning = on;
}
static uint16_t p25_nac, p25_tg;
static int p25_targets;
void radio_set_dual_watch(bool on) { dual_watch_radio = on; }
static bool path_held; // radio_set_dual_watch_held(): the APRS receiver runs there (#541)
void radio_set_dual_watch_held(bool held) { path_held = held; }
bool radio_monitoring_channel(const codeplug_channel_t *c) { return monitored && (c != NULL); }
bool p25_radio_following(void) { return p25_following; }
// NXDN, M17, YSF and D-STAR: a frame heard by the receiver of frame_heard_mode (audit C-05)
static uint8_t frame_heard_mode = CODEPLUG_MODE_FM;
bool dstar_radio_heard_within(uint32_t ms); // not in dstar_radio.h before audit C-05's fix
bool nxdn_radio_heard_within(uint32_t ms) { (void)ms; return frame_heard_mode == CODEPLUG_MODE_NXDN; }
bool m17_radio_heard_within(uint32_t ms) { (void)ms; return frame_heard_mode == CODEPLUG_MODE_M17; }
bool ysf_radio_heard_within(uint32_t ms) { (void)ms; return frame_heard_mode == CODEPLUG_MODE_YSF; }
bool dstar_radio_heard_within(uint32_t ms) { (void)ms; return frame_heard_mode == CODEPLUG_MODE_DSTAR; }
void p25_radio_set_target(uint16_t nac, uint16_t tgid)
{
    p25_targets++;
    p25_nac = nac;
    p25_tg = tgid;
}
int radio_band_of(uint32_t f) { (void)f; return 1; }
int radio_signal_dbm(void) { return -90; }
// frame_values.c: the calls read once a frame; here as the radio has them (only DMR calls are heard)
bool frame_receiving(void) { return radio_is_receiving(); }
int frame_signal_dbm(void) { return radio_signal_dbm(); }
bool frame_dmr_call(dmr_call_t *c);
bool frame_p25_call(p25_call_t *c) { (void)c; return false; }
bool frame_nxdn_call(nxdn_call_t *c) { (void)c; return false; }
bool frame_m17_call(m17_call_t *c) { (void)c; return false; }
bool frame_ysf_call(ysf_call_t *c) { (void)c; return false; }
bool frame_dstar_call(dstar_call_t *c) { (void)c; return false; }
void dmr_set_tx_id(uint32_t id)
{
    tx_ids++;
    last_tx_id = id;
}
void tx_screen_open(const char *l, const char *t, const codeplug_channel_t *c)
{
    (void)l;
    txs++;
    snprintf(tx_name, sizeof(tx_name), "%s", t);
    memcpy(&tx_channel, c, sizeof(tx_channel));
}
bool dmr_call(dmr_call_t *c)
{
    if (call_on) {
        memset(c, 0, sizeof(*c));
        c->source = call_source;
    }
    return call_on;
}
bool frame_dmr_call(dmr_call_t *c) { return dmr_call(c); }
void dmr_ids_caller_text(uint32_t id, char *t, size_t s)
{
    (void)id;
    snprintf(t, s, "%s", caller_text);
}

/* ---- drawing: a log of the text and icons, with where they went ---- */

typedef struct {
    char text[48];
    int32_t y;
} drawn_t;
static drawn_t log_[256];
static int logged;
static int tx_icon_y[4];
static int tx_icons;
static char soft_left[24], soft_right[24];
static bool hide_freq;

static void log_text(const char *t, int32_t y)
{
    if (logged < (int)(sizeof(log_) / sizeof(log_[0]))) {
        snprintf(log_[logged].text, sizeof(log_[logged].text), "%s", t);
        log_[logged++].y = y;
    }
}

void bars_draw_keys(const char *l, const char *r)
{
    snprintf(soft_left, sizeof(soft_left), "%s", l);
    snprintf(soft_right, sizeof(soft_right), "%s", r);
}
const char *bars_power_label(int level)
{
    static char b[8];

    snprintf(b, sizeof(b), "P%d", level);
    return b;
}
void draw_fill_rect(int32_t x, int32_t y, int32_t w, int32_t h, theme_colour_t c) { (void)x, (void)y, (void)w, (void)h, (void)c; }
void draw_text(int32_t x, int32_t y, const char *t, const font_t *f, font_align_t a, theme_colour_t c)
{
    (void)x, (void)f, (void)a, (void)c;
    log_text(t, y);
}
void draw_text_fitted(int32_t x, int32_t y, const char *t, const font_t *f, int32_t w, theme_colour_t c)
{
    (void)x, (void)f, (void)w, (void)c;
    log_text(t, y);
}
bool extra_option(uint32_t b) { (void)b; return hide_freq; }
int32_t font_draw_text(int32_t x, int32_t y, const char *t, const font_t *f, font_align_t a, uint16_t c)
{
    (void)f, (void)a, (void)c;
    log_text(t, y);
    return x + 10;
}
const font_t font_roboto14, font_roboto17, font_roboto20, font_roboto24_bold, font_roboto32_bold;
int32_t font_text_width(const font_t *f, const char *t) { (void)f, (void)t; return 0; }
int32_t icons_draw(int32_t x, int32_t y, icons_id_t i, theme_colour_t c)
{
    (void)c;
    if ((i == ICONS_TX) && (tx_icons < 4)) {
        tx_icon_y[tx_icons++] = y;
    }
    return x;
}
// The cards and their parts (card.c): the TX tag logged as the TX icon was, the mode's box and a frequency as text
void card_draw(int32_t y0, int32_t y1, int32_t r, bool e, uint16_t c) { (void)y0, (void)y1, (void)r, (void)e, (void)c; }
void card_draw_faded(int32_t y0, int32_t y1, int32_t r, bool e, uint16_t c)
{
    (void)y0, (void)y1, (void)r, (void)e, (void)c;
}
void card_draw_framed(int32_t y0, int32_t y1, int32_t r, uint16_t c, int32_t t, bool e)
{
    (void)y0, (void)y1, (void)r, (void)c, (void)t, (void)e;
}
int32_t tag_width(icons_id_t i, const char *t, const font_t *f) { (void)i, (void)t, (void)f; return 20; }
int32_t tag_draw(int32_t x, int32_t y, int32_t h, icons_id_t i, const char *t, const font_t *f, theme_colour_t c)
{
    (void)h, (void)f, (void)c;
    (void)icons_draw(x, y, i, THEME_COLOUR_WHITE);
    if (t) {
        log_text(t, y);
    }
    return x + 20;
}
int32_t mode_box_width(const font_t *f) { (void)f; return 40; }
int32_t mode_box_draw(int32_t x, int32_t y, int32_t h, const char *m, const font_t *f)
{
    (void)h, (void)f;
    log_text(m, y);
    return x + 40;
}
const freq_style_t FREQ_STYLE_DUAL_WATCH = {&font_roboto17, NULL, 0};
int32_t freq_text_draw(int32_t x, int32_t y, const char *t, const freq_style_t *s, theme_colour_t c)
{
    (void)s, (void)c;
    log_text(t, y);
    return x + 10;
}
// The frame buffer's window: the whole screen, or a strip of rows [win_top, win_bottom) redrawn (framebuffer.c)
static int32_t win_top = 0, win_bottom = 320;
bool fb_window_rows(int32_t y0, int32_t y1) { return (y0 < win_bottom) && (y1 > win_top); }
// As layout.c: a row drawn in the strip with 4 rows over and under it for its glyphs, and over more rows below
bool layout_row_drawn(const layout_row_t *r, int32_t over)
{
    return !r->removed && fb_window_rows(r->y - 4, r->y + r->height + 4 + over);
}
void s_meter_draw_bar(int32_t x, int32_t y, int32_t w, int32_t h, const s_meter_data_t *d)
{
    (void)x, (void)y, (void)w, (void)h, (void)d;
}
// As layout.c: the rows from the top, a removed one's room given to the row g that grows; g's height with it
int32_t layout_column(layout_row_t *r, int n, int g, int32_t t)
{
    int32_t freed = 0;

    for (int i = 0; i < n; i++) {
        freed += (r[i].removed && (i != g)) ? r[i].height : 0;
    }
    for (int i = 0; i < n; i++) {
        r[i].y = t;
        t += (i == g) ? (r[i].height + freed) : (r[i].removed ? 0 : r[i].height);
    }
    return r[g].height + freed;
}
void layout_text(const char *t, const font_t *const *f, int n, int32_t x, int32_t y, int32_t w, int32_t h, theme_colour_t c)
{
    (void)f, (void)n, (void)x, (void)w, (void)h, (void)c;
    log_text(t, y);
}
void s_meter_draw(int32_t y, const s_meter_data_t *d) { (void)y, (void)d; }
void s_meter_set_signal(s_meter_data_t *d, int dbm) { (void)d, (void)dbm; }
void bars_draw_status(const bars_status_t *d) { (void)d; }
const char *text(text_id_t id)
{
    switch (id) {
        case TEXT_UI_OK: return "OK";
        case TEXT_UI_DELETE: return "Delete";
        case TEXT_UI_CLOSE: return "Close";
        case TEXT_APRS_CHANNEL: return "Channel";
        case TEXT_MENU: return "Menu";
        case TEXT_UI_RX: return "RX";
        case TEXT_UI_TX: return "TX";
        case TEXT_KEY_MONITOR: return "Monitor";
        default: return "";
    }
}
uint16_t theme_colour(theme_colour_t c) { (void)c; return 0; }
// As tones.c: "88.5Hz", DCS "D023N" / "D023I"
void tones_format(uint16_t t, char *o, size_t s)
{
    if (t == CODEPLUG_CSS_NONE) {
        snprintf(o, s, "None");
    } else if (t & TONES_DCS) {
        snprintf(o, s, "D%03X%c", t & TONES_DCS_CODE, (t & TONES_DCS_INVERTED) ? 'I' : 'N');
    } else {
        snprintf(o, s, "%u.%uHz", t / 10u, t % 10u);
    }
}

/* ---- helpers ---- */

#define FREQ_A 43300000u // 433.000 MHz (10 Hz units)
#define FREQ_B 43302500u
#define FREQ_C 14550000u

static uint32_t listening(void)
{
    return dual_watch_screen.channel()->rx_freq;
}

static bool tick(uint32_t t)
{
    ui_event_t ev = {.type = UI_EVENT_TIMER};

    now = t;
    return dual_watch_screen.handle(&ev);
}

static bool key(ui_event_type_t type, uint8_t k, uint8_t modifiers)
{
    ui_event_t ev = {.type = type, .key = k, .modifiers = modifiers};

    return dual_watch_screen.handle(&ev);
}

static void ptt(void)
{
    (void)key(UI_EVENT_KEY_PRESS, UI_KEY_PTT, 0);
}

// Dual watch on with paths p0 / p1, sel the selected one (the home screen on it), entered at 1000 ms
static void start(int p0, int p1, int sel)
{
    memset(&settings, 0, sizeof(settings));
    settings_set_option(BIT_DUAL_WATCH, true);
    settings_set_option(sel ? BIT_DW_TX_2 : BIT_DW_TX_1, true);
    settings.dual_watch_path[0] = (int16_t)p0;
    settings.dual_watch_path[1] = (int16_t)p1;
    set_channel(1, CODEPLUG_MODE_FM, FREQ_A);
    set_channel(2, CODEPLUG_MODE_FM, FREQ_B);
    vfos[0] = channels[1];
    vfos[0].rx_freq = vfos[0].tx_freq = FREQ_C;
    vfos[1] = vfos[0];
    vfos[1].rx_freq = vfos[1].tx_freq = FREQ_C + 2500u;
    transmitted = false; // a fresh start, not back from an earlier case's transmission
    now = 1000;
}

static void enter_on(int sel_ref)
{
    home_on(sel_ref);
    dual_watch_screen.enter(NULL);
}

static void draw_now(void)
{
    logged = 0;
    tx_icons = 0;
    soft_left[0] = soft_right[0] = '\0';
    dual_watch_screen.draw();
}

// The panel (0 upper, 1 lower) a y is in; -1: neither
static int panel_of(int32_t y)
{
    for (int i = 0; i < 2; i++) {
        int32_t top = CARD_TOP + (i * CARD_STEP);

        if ((y >= top) && (y < (top + CARD_H))) {
            return i;
        }
    }
    return -1;
}

// The panel a text was drawn in; -1: not drawn
static int drawn_in(const char *t)
{
    for (int i = 0; i < logged; i++) {
        if (strcmp(log_[i].text, t) == 0) {
            return panel_of(log_[i].y);
        }
    }
    return -1;
}

// The panel a DMR detail line "TS<ts>  CC<n>  TG <tg>" was drawn in; -1: not drawn
static int detail_in(int ts, unsigned long tg)
{
    for (int i = 0; i < logged; i++) {
        int t;
        unsigned cc;
        unsigned long g;

        if ((sscanf(log_[i].text, "TS%d  CC%u  TG %lu", &t, &cc, &g) == 3) && (t == ts) && (g == tg)) {
            return panel_of(log_[i].y);
        }
    }
    return -1;
}

// How many times a text was drawn in a panel
static int times_in(const char *t, int panel)
{
    int n = 0;

    for (int i = 0; i < logged; i++) {
        n += (strcmp(log_[i].text, t) == 0) && (panel_of(log_[i].y) == panel);
    }
    return n;
}

static int tx_panel(void)
{
    return (tx_icons == 1) ? panel_of(tx_icon_y[0]) : -2;
}

/* ---- the scenarios ---- */

// Watched in turn: a dwell of 135 ms on an FM path, 150 ms on a DMR path; a same path twice: no switching
static void alternate(void)
{
    start(1, 2, 0);
    enter_on(1);
    CHECK(scanning && (timer_ms == DW_TICK_MS), "enter: radio scanning (no RX beeps) and the tick started");
    CHECK(listening() == FREQ_A, "enter: on the selected path A");
    CHECK(!tick(1134) && (listening() == FREQ_A), "FM: still on A at 134 ms");
    CHECK(tick(1135) == false && (listening() == FREQ_B), "FM: on B at 135 ms");
    CHECK(listening() == FREQ_B && !tick(1269), "FM: still on B at 134 ms");
    (void)tick(1270);
    CHECK(listening() == FREQ_A, "FM: back on A after B's dwell");

    // DMR dwell; the dwell of each path is its own mode's
    start(1, 2, 0);
    channels[1].mode = CODEPLUG_MODE_DMR;
    enter_on(1);
    (void)tick(1149);
    CHECK(listening() == FREQ_A, "DMR: still on A at 149 ms");
    (void)tick(1150);
    CHECK(listening() == FREQ_B, "DMR: on B at 150 ms");
    (void)tick(1150 + 135);
    CHECK(listening() == FREQ_A, "FM path B after a DMR path A: its own 135 ms dwell");

    // the same path on both: one path watched, never switched
    start(1, 1, 0);
    enter_on(1);
    for (uint32_t t = 1010; t <= 3000; t += 10) {
        (void)tick(t);
        if ((listening() != FREQ_A) || (current != 0)) { // one path watched: never retuned to its copy
            CHECK(false, "the same path twice: switched at %lu", (unsigned long)t);
            break;
        }
    }
    // a signal without audio on it: checked, then watching again on the same path
    carrier = true;
    (void)tick(3010);
    (void)tick(3510);
    carrier = false;
    (void)tick(3520);
    CHECK(listening() == FREQ_A && (state == STATE_WATCHING), "the same path twice: back to watching it");

    dual_watch_screen.leave();
    CHECK(!scanning, "leave: the radio scanning flag cleared (receive beeps again)");
}

// A carrier (FM) or sync (DMR) seen: checked for audio, FM 500 ms, DMR 1500 ms, then on to the other path
static void checking(void)
{
    start(1, 2, 0);
    enter_on(1);
    carrier = true;
    (void)tick(1029);
    CHECK(state == STATE_WATCHING, "a carrier in the first 30 ms (settling) is not looked at");
    CHECK(tick(1030) && (state == STATE_CHECKING), "a carrier after the settle: checked (and redrawn)");
    CHECK(!path_held, "checking: the radio told the watch stays on the path");
    (void)tick(1300);
    CHECK(listening() == FREQ_A, "checking: stays on A past its dwell");
    (void)tick(1529);
    CHECK(listening() == FREQ_A, "checking: still on A at 499 ms");
    carrier = false;
    (void)tick(1530);
    CHECK(listening() == FREQ_B && (state == STATE_WATCHING), "checking without audio: on to B at 500 ms");

    // a carrier, then the audio opens: received
    start(1, 2, 0);
    enter_on(1);
    carrier = true;
    (void)tick(1030);
    audio = true;
    (void)tick(1040);
    CHECK(state == STATE_RECEIVING, "checking, then audio: receiving");
    audio = carrier = false;

    // DMR: an FM carrier alone is not a DMR signal; sync is, checked 1500 ms
    start(1, 2, 0);
    channels[1].mode = CODEPLUG_MODE_DMR;
    enter_on(1);
    carrier = true;
    (void)tick(1040);
    CHECK(state == STATE_WATCHING, "DMR path: a carrier alone is not checked");
    carrier = false;
    sync = true;
    (void)tick(1050);
    CHECK(state == STATE_CHECKING, "DMR path: sync is checked");
    (void)tick(1050 + 1499);
    CHECK(listening() == FREQ_A, "DMR checking: still on A at 1499 ms");
    sync = false;
    (void)tick(1050 + 1500);
    CHECK(listening() == FREQ_B, "DMR checking without audio: on to B at 1500 ms");
}

// Audio on a path: it is held while the audio lasts and 3 s after it, then the watch goes on
static void hold(void)
{
    start(1, 2, 0);
    enter_on(1);
    (void)tick(1135); // on B
    audio = true;
    CHECK(!tick(1164) && (state == STATE_WATCHING), "audio on B in its 30 ms settle: not looked at yet");
    CHECK(!path_held, "watching: the radio told the watch stays on the path");
    CHECK(tick(1165) && (state == STATE_RECEIVING), "audio on B: receiving, redrawn");
    CHECK(path_held, "receiving: the radio not told the watch stays on the path");
    for (uint32_t t = 1175; t <= 2000; t += 10) {
        (void)tick(t);
    }
    CHECK(listening() == FREQ_B, "audio lasting: held on B");
    CHECK(tick(2400), "receiving: redrawn at least every 250 ms (the S meter)");
    audio = false;
    CHECK(tick(2410) && (state == STATE_HANG), "audio gone: the hang, redrawn");
    CHECK(path_held, "the hang: the radio not told the watch stays on the path");
    (void)tick(2400 + 2999);
    CHECK(listening() == FREQ_B && (state == STATE_HANG), "held on B at 2999 ms after the audio");
    (void)tick(2400 + 3000);
    CHECK(listening() == FREQ_B && (state == STATE_WATCHING), "watching again 3 s after the audio, from B");
    CHECK(!path_held, "watching again: the radio still told the watch stays on the path");
    (void)tick(2400 + 3000 + 135);
    CHECK(listening() == FREQ_A, "the watch goes on: A after B's dwell");

    // audio again during the hang: the hang starts over
    start(1, 2, 0);
    enter_on(1);
    audio = true;
    (void)tick(1040);
    (void)tick(1050);
    audio = false;
    (void)tick(1060);
    (void)tick(3000);
    audio = true;
    (void)tick(3010);
    CHECK(state == STATE_RECEIVING, "audio during the hang: receiving again");
    audio = false;
    (void)tick(3020);
    (void)tick(3010 + 2999);
    CHECK(state == STATE_HANG && (listening() == FREQ_A), "the hang counted from the last audio");
    CHECK(path_held, "held: the radio not told");
    dual_watch_screen.leave();
    CHECK(!path_held, "leave in the hang: the radio still told the watch stays on the path");
}

// Audio heard on B (several ticks), then silence; returns when the hang is over (watching, from B)
static uint32_t heard_on_b(void)
{
    (void)tick(1135); // on B
    audio = true;
    for (uint32_t t = 1170; t <= 1500; t += 10) {
        (void)tick(t);
    }
    audio = false;
    (void)tick(1510);
    (void)tick(1500 + DW_HANG_MS);
    return 1500;
}

// P25 paths (#290): a 300 ms dwell (the control channel's grants); the signal a grant followed to its voice channel
// (p25_radio_following()), not a carrier or a sync, checked while it follows; the other path's NAC and talk group
// (16 bits) given to the receiver
static void p25_paths(void)
{
    start(1, 2, 0);
    set_channel(1, CODEPLUG_MODE_P25, FREQ_A);
    scan_without_dual_watch = false;
    enter_on(1);
    CHECK(dual_watch_radio && scanning && !scan_without_dual_watch,
          "enter: the radio told of the dual watch before its scan (a monitor kept)");
    (void)tick(1299);
    CHECK(listening() == FREQ_A, "P25: still on A at 299 ms");
    (void)tick(1300);
    CHECK(listening() == FREQ_B, "P25: on B at 300 ms");
    (void)tick(1300 + 135);
    CHECK(listening() == FREQ_A, "FM path B after a P25 path A: its own 135 ms dwell");
    dual_watch_screen.leave();
    CHECK(!dual_watch_radio && !scanning, "leave: the dual watch and the scan off");

    start(1, 2, 0);
    set_channel(1, CODEPLUG_MODE_P25, FREQ_A);
    enter_on(1);
    carrier = sync = true;
    (void)tick(1040);
    CHECK(state == STATE_WATCHING, "P25: a carrier or a sync alone not checked (the control channel is no call)");
    carrier = sync = false;
    p25_following = true;
    (void)tick(1050);
    CHECK(state == STATE_CHECKING, "P25: a grant followed is checked");
    (void)tick(1050 + 3000);
    CHECK(listening() == FREQ_A && (state == STATE_CHECKING), "P25: held as long as it follows");
    p25_following = false;
    (void)tick(1050 + 3010);
    CHECK(state == STATE_WATCHING, "P25: the follow over without audio: watching again");

    // the other path's target as its own: its NAC, its contact's talk group, 16 bits at most (else 1); #477: none is
    // TG 1, as tx_target_apply() gives the same channel on the home screen
    static const struct {
        int contact;
        uint16_t tg;
    } targets[] = {{0, 1}, {2, 1234}, {3, 1}, {4, 1}};
    contacts[2] = (codeplug_contact_t){.id = 1234, .call_type = CODEPLUG_CALL_GROUP};
    contacts[3] = (codeplug_contact_t){.id = 70000, .call_type = CODEPLUG_CALL_GROUP};
    contacts[4] = (codeplug_contact_t){.id = 2345678, .call_type = CODEPLUG_CALL_PRIVATE};
    for (size_t i = 0; i < sizeof(targets) / sizeof(targets[0]); i++) {
        start(1, 2, 0);
        set_channel(2, CODEPLUG_MODE_P25, FREQ_B);
        channels[2].contact = (uint16_t)targets[i].contact;
        enter_on(1);
        p25_targets = 0;
        p25_tg = 0;
        (void)tick(1135);
        CHECK((listening() == FREQ_B) && (p25_targets >= 1) && (p25_tg == targets[i].tg) &&
                  (p25_nac == codeplug_p25_nac(&channels[2])),
              "P25 path B, contact %d: TG %u (expected %u), NAC %03X", targets[i].contact, p25_tg, targets[i].tg,
              p25_nac);
    }

    // the monitored path: "Monitor" in its squelch's place (#313)
    start(1, 2, 0);
    enter_on(1);
    monitored = true;
    draw_now();
    CHECK(drawn_in("Monitor") >= 0, "the monitored path: Monitor not drawn");
    monitored = false;
    draw_now();
    CHECK(drawn_in("Monitor") == -1, "no monitor: Monitor drawn");
}

// NXDN, M17, YSF and D-STAR paths (audit C-05): the signal a frame their receiver heard since the path was tuned, as the
// scan has it (the FM squelch doesn't run there: a carrier never comes); checked as an FM carrier is, 500 ms
static void frame_paths(void)
{
    static const struct {
        uint8_t mode;
        const char *checked;
    } modes[] = {
        {CODEPLUG_MODE_NXDN, "NXDN path: a frame heard is checked"},
        {CODEPLUG_MODE_M17, "M17 path: a frame heard is checked"},
        {CODEPLUG_MODE_YSF, "YSF path: a frame heard is checked"},
        {CODEPLUG_MODE_DSTAR, "D-STAR path: a frame heard is checked"},
    };

    for (size_t i = 0; i < sizeof(modes) / sizeof(modes[0]); i++) {
        start(1, 2, 0);
        channels[1].mode = modes[i].mode;
        enter_on(1);
        (void)tick(1040);
        CHECK(state == STATE_WATCHING, "a digital path, nothing heard: watching");
        frame_heard_mode = modes[i].mode;
        (void)tick(1050);
        CHECK((state == STATE_CHECKING) && (listening() == FREQ_A), "%s", modes[i].checked);
        frame_heard_mode = CODEPLUG_MODE_FM;
        dual_watch_screen.leave();
    }
}

// NXDN, M17, YSF and D-STAR (audit C-16): the other path transmits to its own target (RAN and TG, CAN, DG-ID, route),
// not the selected path's, as the home screen would give its channel (tx_target_apply()); the selected one the home's
static bool other_target(uint8_t mode, uint16_t dst, bool individual)
{
    switch (mode) {
        case CODEPLUG_MODE_NXDN:
            return (nxdn_tx.sets > 0) && (nxdn_tx.ran == 17) && (nxdn_tx.src == NXDN_ID) && (nxdn_tx.dst == dst) &&
                   (nxdn_tx.individual == individual);
        case CODEPLUG_MODE_M17: return (m17_tx.sets > 0) && (m17_tx.value == 9);
        case CODEPLUG_MODE_YSF: return (ysf_tx.sets > 0) && (ysf_tx.value == 42);
        default: return (dstar_tx.sets > 0) && (dstar_tx.value == 1);
    }
}

static bool selected_target(uint8_t mode)
{
    switch (mode) {
        case CODEPLUG_MODE_NXDN: return (nxdn_tx.ran == 2) && (nxdn_tx.dst == 100);
        case CODEPLUG_MODE_M17: return m17_tx.value == 3;
        case CODEPLUG_MODE_YSF: return ysf_tx.value == 10;
        default: return dstar_tx.value == 0;
    }
}

static void set_targets(uint8_t mode)
{
    set_channel(1, mode, FREQ_A);
    set_channel(2, mode, FREQ_B);
    if (mode == CODEPLUG_MODE_DSTAR) {
        codeplug_set_dstar_via_repeater(&channels[1], false);
        codeplug_set_dstar_via_repeater(&channels[2], true);
    } else if (mode == CODEPLUG_MODE_YSF) {
        codeplug_set_ysf_dgid(&channels[1], 10);
        codeplug_set_ysf_dgid(&channels[2], 42);
    } else {
        channels[1].tx_colour = (mode == CODEPLUG_MODE_NXDN) ? 2 : 3; // the RAN or CAN
        channels[2].tx_colour = (mode == CODEPLUG_MODE_NXDN) ? 17 : 9;
    }
    memset(&nxdn_tx, 0, sizeof(nxdn_tx));
    memset(&m17_tx, 0, sizeof(m17_tx));
    memset(&ysf_tx, 0, sizeof(ysf_tx));
    memset(&dstar_tx, 0, sizeof(dstar_tx));
}

static void mode_targets(void)
{
    static const struct {
        uint8_t mode;
        const char *name;
    } modes[] = {
        {CODEPLUG_MODE_NXDN, "NXDN"},
        {CODEPLUG_MODE_M17, "M17"},
        {CODEPLUG_MODE_YSF, "YSF"},
        {CODEPLUG_MODE_DSTAR, "D-STAR"},
    };

    contacts[1] = (codeplug_contact_t){.id = 200, .call_type = CODEPLUG_CALL_GROUP};
    for (size_t i = 0; i < sizeof(modes) / sizeof(modes[0]); i++) {
        uint8_t mode = modes[i].mode;

        // the watch on B, then the PTT on B (its signal the last heard): B's target
        start(1, 2, 0);
        set_targets(mode);
        channels[2].contact = 1;
        enter_on(1);
        CHECK(selected_target(mode), "%s: on the selected path A, A's target", modes[i].name);
        (void)tick(1135);
        CHECK((listening() == FREQ_B) && other_target(mode, 200, false), "%s path B: B's target when watched",
              modes[i].name);
        uint32_t signal = heard_on_b();
        (void)tick(signal + DW_HANG_MS + 135);
        CHECK(listening() == FREQ_A, "%s: the watch back on A", modes[i].name);
        CHECK(selected_target(mode), "%s: back on the selected path A, A's target again", modes[i].name);
        now = signal + 1000;
        ptt();
        (void)listening(); // the UI task asks for the channel after the event (ui_tune())
        CHECK((txs > 0) && (tx_channel.rx_freq == FREQ_B) && other_target(mode, 200, false),
              "%s path B: the PTT transmits to B's target", modes[i].name);
        txs = 0;
    }

    // NXDN path B: its contact's TG or unit, 16 bits at most (else TG 1); without a contact TG 1, as on the home screen
    static const struct {
        int contact;
        uint16_t dst;
        bool individual;
    } nxdn[] = {{2, 300, true}, {3, 1, false}, {0, 1, false}};
    contacts[2] = (codeplug_contact_t){.id = 300, .call_type = CODEPLUG_CALL_PRIVATE};
    contacts[3] = (codeplug_contact_t){.id = 70000, .call_type = CODEPLUG_CALL_GROUP};
    for (size_t i = 0; i < sizeof(nxdn) / sizeof(nxdn[0]); i++) {
        start(1, 2, 0);
        set_targets(CODEPLUG_MODE_NXDN);
        channels[2].contact = (uint16_t)nxdn[i].contact;
        enter_on(1);
        (void)tick(1135);
        CHECK((listening() == FREQ_B) && other_target(CODEPLUG_MODE_NXDN, nxdn[i].dst, nxdn[i].individual),
              "NXDN path B, contact %d: %s %u (expected %u), RAN %u", nxdn[i].contact, nxdn_tx.individual ? "PC" : "TG",
              nxdn_tx.dst, nxdn[i].dst, nxdn_tx.ran);
    }
}

// The settings as before a transmission: a PTT under the dual watch changes and saves none of them
static settings_t settings_before;
static void settings_mark(void)
{
    settings_before = settings;
    changed = false;
    saves = 0;
}
static bool settings_untouched(void)
{
    return !changed && (saves == 0) && (memcmp(&settings, &settings_before, sizeof(settings)) == 0);
}

// The PTT: the path heard last for 10 s after its signal, else the selected path; never the other one
static void ptt_path(void)
{
    // nothing heard: the selected path, even when the watch is on the other one
    start(1, 2, 0);
    enter_on(1);
    (void)tick(1135);
    CHECK(listening() == FREQ_B, "before the PTT: the watch on B");
    settings_mark();
    ptt();
    CHECK(txs == 1, "PTT: transmitted once (%d)", txs);
    CHECK((tx_channel.rx_freq == FREQ_A) && (listening() == FREQ_A),
          "PTT, nothing heard: on the selected path A, not B (tx %lu, radio %lu)", (unsigned long)tx_channel.rx_freq,
          (unsigned long)listening());
    CHECK(strcmp(tx_name, "Chan1") == 0, "PTT: the transmit screen names path A (%s)", tx_name);
    CHECK(state == STATE_HANG, "after the PTT: staying on that path for the answer");

    // back from the transmit screen: on the transmit path, 3 s for the answer, then watching
    now = 5000;
    dual_watch_screen.enter(NULL);
    CHECK(listening() == FREQ_A && (state == STATE_HANG), "back from TX: on its path, in the hang");
    (void)tick(5000 + 2999);
    CHECK(listening() == FREQ_A && (state == STATE_HANG), "back from TX: held 2999 ms");
    (void)tick(5000 + 3000);
    CHECK(state == STATE_WATCHING, "back from TX: watching after 3 s");
    CHECK(settings_untouched(), "PTT on the selected path and back: the settings changed or saved");

    // heard on B: the answer goes to B within 10 s of its signal, with the watch on A
    start(1, 2, 0);
    enter_on(1);
    txs = 0;
    uint32_t signal = heard_on_b();
    (void)tick(signal + DW_HANG_MS + 135);
    CHECK(listening() == FREQ_A, "after B's hang: the watch back on A");
    now = signal + DW_FOLLOW_MS - 1;
    settings_mark();
    ptt();
    CHECK((txs == 1) && (tx_channel.rx_freq == FREQ_B) && (listening() == FREQ_B),
          "PTT 9.999 s after B's signal: on B, the answer (tx %lu)", (unsigned long)tx_channel.rx_freq);
    CHECK(strcmp(tx_name, "Chan2") == 0, "PTT on B: the transmit screen names B (%s)", tx_name);
    now += 4000;
    dual_watch_screen.enter(NULL); // back from the transmit screen
    CHECK((selected() == 0) && (listening() == FREQ_B), "back from TX on B: on B, A still the selected path");
    CHECK(settings_untouched(), "PTT on the other path and back: the settings changed or saved");

    // more than 10 s after: the selected path again
    start(1, 2, 0);
    enter_on(1);
    txs = 0;
    signal = heard_on_b();
    (void)tick(signal + DW_FOLLOW_MS - 20); // the watch goes on meanwhile
    (void)tick(signal + DW_FOLLOW_MS - 10);
    now = signal + DW_FOLLOW_MS;
    ptt();
    CHECK((txs == 1) && (tx_channel.rx_freq == FREQ_A), "PTT 10 s after B's signal: on the selected A (tx %lu)",
          (unsigned long)tx_channel.rx_freq);

    // while receiving on B: on B
    start(1, 2, 0);
    enter_on(1);
    txs = 0;
    (void)tick(1135);
    audio = true;
    (void)tick(1170);
    ptt();
    audio = false;
    CHECK((txs == 1) && (tx_channel.rx_freq == FREQ_B), "PTT while receiving on B: on B (tx %lu)",
          (unsigned long)tx_channel.rx_freq);

    // the same path twice: the selected one
    start(2, 2, 1);
    enter_on(2);
    txs = 0;
    ptt();
    CHECK((txs == 1) && (tx_channel.rx_freq == FREQ_B), "the same path twice: PTT on it");

    // the keys locked, or not a press: no transmission
    start(1, 2, 0);
    enter_on(1);
    txs = 0;
    locked = true;
    ptt();
    locked = false;
    (void)key(UI_EVENT_KEY_RELEASE, UI_KEY_PTT, 0);
    (void)key(UI_EVENT_KEY_LONG, UI_KEY_PTT, 0);
    CHECK(txs == 0, "PTT locked, released or held: %d transmissions, expected none", txs);
}

// A DMR path's TX ID: the selected one's from the home screen's target; the other's from its contact or RX group
static void tx_id(void)
{
    contacts[2] = (codeplug_contact_t){.id = 91, .call_type = CODEPLUG_CALL_GROUP};
    contacts[3] = (codeplug_contact_t){.id = 2345678, .call_type = CODEPLUG_CALL_PRIVATE};
    contacts[4] = (codeplug_contact_t){.id = 3100, .call_type = CODEPLUG_CALL_GROUP};
    groups[1].contacts[0] = 4;
    groups[1].contact_count = 1;

    // B with a group contact
    start(1, 3, 0);
    set_channel(3, CODEPLUG_MODE_DMR, FREQ_B);
    channels[3].contact = 2;
    enter_on(1);
    tx_ids = 0;
    (void)tick(1135);
    // set at the tune and again each time the screen's channel is asked (radio_channel(): tx_target_apply() runs
    // after every event), so only that it is set and to what
    CHECK((listening() == FREQ_B) && (tx_ids >= 1) && (last_tx_id == 91), "B's contact TG 91 as the TX ID (%lu)",
          (unsigned long)last_tx_id);

    // a private contact: the private call flag in the top byte
    start(1, 3, 0);
    set_channel(3, CODEPLUG_MODE_DMR, FREQ_B);
    channels[3].contact = 3;
    enter_on(1);
    (void)tick(1135);
    CHECK(last_tx_id == (2345678u | ((uint32_t)TX_TARGET_PC_FLAG << 24)), "B's private contact: %08lx",
          (unsigned long)last_tx_id);

    // only an RX group: its first contact; neither: none (TG 9)
    start(1, 3, 0);
    set_channel(3, CODEPLUG_MODE_DMR, FREQ_B);
    channels[3].rx_group_list = 1;
    enter_on(1);
    (void)tick(1135);
    CHECK(last_tx_id == 3100, "B's RX group: its first contact (%lu)", (unsigned long)last_tx_id);
    start(1, 3, 0);
    set_channel(3, CODEPLUG_MODE_DMR, FREQ_B);
    enter_on(1);
    (void)tick(1135);
    // #477: none given to the radio as 0 (it calls TG 9), TG 9 shown
    CHECK(last_tx_id == 0, "B with no contact: none for the radio (%lu)", (unsigned long)last_tx_id);
    draw_now();
    CHECK(detail_in(1, 9) == 1, "B's panel: TS1 TG 9");

    // the selected DMR path: the home screen's target, not set again by the dual watch
    start(3, 1, 0);
    set_channel(3, CODEPLUG_MODE_DMR, FREQ_A);
    channels[3].flag2 = 0x40;
    target_id = 777;
    enter_on(3);
    tx_ids = 0;
    (void)tick(1150);
    (void)tick(1150 + 135); // back on the selected A
    CHECK((listening() == FREQ_A) && (tx_ids == 0), "the selected path: its TX ID is the home screen's (%d set)",
          tx_ids);
    draw_now();
    CHECK(detail_in(2, 777) == 0, "the selected path's panel: TS2 and the home screen's target");
    target_id = 0;
}

// On and off: the editing screen's Dual tile, SK2 + the right key; the paths when turned on
static void on_off(void)
{
    // the first time: the home screen's VFO A on top, VFO B the other
    start(0, 0, 0);
    memset(&settings, 0, sizeof(settings));
    set_channel(5, CODEPLUG_MODE_FM, FREQ_B);
    saves = 0;
    dual_watch_set(true);
    CHECK(dual_watch_is_on() && (saves == 1), "turned on: on and saved (%d)", saves);
    CHECK(dual_watch_show() && (pushed == &dual_watch_screen), "turned on: the screen shown");
    enter_on(-1);
    CHECK((settings.dual_watch_path[0] == -1) && (settings.dual_watch_path[1] == -2) && (selected() == 0),
          "first time from VFO A: paths %d / %d, selected %d", settings.dual_watch_path[0],
          settings.dual_watch_path[1], selected());
    CHECK(listening() == FREQ_C, "first time from VFO A: listening on VFO A");

    // the first time from a channel: VFO A the other
    memset(&settings, 0, sizeof(settings));
    dual_watch_set(true);
    enter_on(5);
    CHECK((settings.dual_watch_path[0] == 5) && (settings.dual_watch_path[1] == -1),
          "first time from channel 5: paths %d / %d", settings.dual_watch_path[0], settings.dual_watch_path[1]);

    // again later from channel 7: on top, the other of the last time below
    memset(&settings, 0, sizeof(settings));
    settings.dual_watch_path[0] = 1;
    settings.dual_watch_path[1] = 2;
    settings_set_option(BIT_DW_TX_2, true); // 2 was selected
    set_channel(1, CODEPLUG_MODE_FM, FREQ_A);
    set_channel(2, CODEPLUG_MODE_FM, FREQ_B);
    set_channel(7, CODEPLUG_MODE_FM, FREQ_C);
    dual_watch_set(true);
    enter_on(7);
    CHECK((settings.dual_watch_path[0] == 7) && (settings.dual_watch_path[1] == 1) && (selected() == 0),
          "on again from 7: paths %d / %d, selected %d", settings.dual_watch_path[0], settings.dual_watch_path[1],
          selected());
    // on again from the other one of the last time: the selected one of the last time below
    memset(&settings, 0, sizeof(settings));
    settings.dual_watch_path[0] = 1;
    settings.dual_watch_path[1] = 2;
    settings_set_option(BIT_DW_TX_2, true);
    dual_watch_set(true);
    enter_on(1);
    CHECK((settings.dual_watch_path[0] == 1) && (settings.dual_watch_path[1] == 2),
          "on again from 1: paths %d / %d", settings.dual_watch_path[0], settings.dual_watch_path[1]);
    // turned on when on: the paths stay
    dual_watch_set(true);
    home_on(7);
    dual_watch_screen.enter(NULL);
    CHECK((settings.dual_watch_path[0] == 7) && (settings.dual_watch_path[1] == 2),
          "on when on, home on 7: the selected path follows it (%d / %d)", settings.dual_watch_path[0],
          settings.dual_watch_path[1]);
    // no channel shown: nothing changed
    home_ref = 0;
    dual_watch_screen.enter(NULL);
    CHECK(settings.dual_watch_path[0] == 7, "no channel shown: the paths kept");

    // SK2 + the right key: off, saved, back to the home screen; the right key shows Close while SK2 is held
    start(1, 2, 0);
    enter_on(1);
    pops = keymaps = saves = 0;
    (void)key(UI_EVENT_KEY_PRESS, UI_KEY_SK2, 0);
    draw_now();
    CHECK(strcmp(soft_right, "Close") == 0, "SK2 held: the right soft key says Close (%s)", soft_right);
    (void)key(UI_EVENT_KEY_RELEASE, UI_KEY_SK2, 0);
    draw_now();
    CHECK(strcmp(soft_right, "VFO") == 0, "SK2 released: the right soft key says VFO (%s)", soft_right);
    locked = true;
    (void)key(UI_EVENT_KEY_PRESS, UI_KEY_RED, UI_MODIFIER_SK2);
    locked = false;
    CHECK(dual_watch_is_on() && (pops == 0), "SK2 + right key locked: stays on");
    (void)key(UI_EVENT_KEY_PRESS, UI_KEY_RED, UI_MODIFIER_SK2);
    CHECK(!dual_watch_is_on() && !(settings.bitfield_options & BIT_DUAL_WATCH), "SK2 + right key: turned off");
    CHECK((pops == 1) && (saves == 1), "SK2 + right key: back to the home screen (%d pops), saved (%d)", pops, saves);
    (void)key(UI_EVENT_KEY_RELEASE, UI_KEY_RED, UI_MODIFIER_SK2);
    CHECK((keymaps == 3) && (pops == 1), "SK2 + right key: the keymap sees each event (%d), one pop", keymaps);
    pushed = NULL;
    CHECK(!dual_watch_show() && (pushed == NULL), "off: the screen not shown");
}

// UP / DOWN select a path, the home screen goes to it; other keys are the home screen's
static int new_home; // the channel the home screen goes to on a key
static void home_goes(const ui_event_t *ev)
{
    (void)ev;
    if (new_home) {
        home_on(new_home);
    }
}
static void home_scans(const ui_event_t *ev)
{
    (void)ev;
    home_scanning = true;
}

static void keys(void)
{
    start(1, 2, 0);
    enter_on(1);
    selects = 0;
    CHECK(key(UI_EVENT_KEY_PRESS, UI_KEY_DOWN, 0) && (selected() == 1), "DOWN: the lower path selected");
    CHECK((selects == 1) && (last_select == 2) && (home_ref == 2), "DOWN: the home screen on channel 2");
    CHECK(!key(UI_EVENT_KEY_RELEASE, UI_KEY_DOWN, 0) && (selects == 1), "DOWN released: nothing more");
    (void)key(UI_EVENT_KEY_PRESS, UI_KEY_DOWN, 0);
    CHECK(selects == 1, "DOWN on the lower path: nothing");
    txs = 0;
    ptt();
    CHECK((txs == 1) && (tx_channel.rx_freq == FREQ_B), "PTT after DOWN: on the newly selected B");

    // with SK1, or a number being typed: the home screen's key
    start(1, 2, 0);
    enter_on(1);
    selects = 0;
    (void)key(UI_EVENT_KEY_PRESS, UI_KEY_DOWN, UI_MODIFIER_SK1);
    typed = 3;
    (void)key(UI_EVENT_KEY_PRESS, UI_KEY_DOWN, 0);
    draw_now();
    CHECK(drawn_in("-> 3") == 0, "typing a channel number: shown on the selected panel");
    CHECK(strcmp(soft_left, "OK") == 0 && strcmp(soft_right, "Delete") == 0, "typing: OK / Delete soft keys");
    typed = 0;
    CHECK((selects == 0) && (selected() == 0), "SK1 + DOWN, DOWN while typing: no path selected");

    // a key the home screen takes and changes the channel: the selected path follows, listened to at once
    set_channel(4, CODEPLUG_MODE_FM, FREQ_C);
    (void)tick(1135);
    CHECK(listening() == FREQ_B, "before the key: the watch on B");
    home_key = home_goes;
    new_home = 4;
    CHECK(key(UI_EVENT_KEY_PRESS, UI_KEY_1, 0), "a home screen key: kept on top, redrawn");
    CHECK((settings.dual_watch_path[0] == 4) && (listening() == FREQ_C), "the home screen on 4: path A is 4, tuned");
    new_home = 0;
    (void)tick(1200);
    CHECK(key(UI_EVENT_ROTARY, 0, 0) && (listening() == FREQ_C), "the knob: the home screen's, unchanged: no retune");
    // the scan started there: paused, not kept on top (#198)
    home_key = home_scans;
    CHECK(!key(UI_EVENT_KEY_PRESS, UI_KEY_UP, UI_MODIFIER_SK1) && !dual_watch_is_on(), "a scan started: paused");
    CHECK(settings.bitfield_options & BIT_DUAL_WATCH, "a scan started: the option kept on");
    home_scanning = false;
    home_key = NULL;
    dual_watch_scan_ended();
    CHECK((posted == 1) && dual_watch_is_on(), "the scan ended: on again");
    enter_on(4);
    (void)tick(1200 + 135);
    CHECK(listening() == FREQ_B, "after the scan: the watch alternates again");

    // other events
    ui_event_t other = {.type = UI_EVENT_NOTICE};
    CHECK(!dual_watch_screen.handle(&other), "an unknown event: not taken");
    channels[2].rx_freq = FREQ_B + 5000u;
    ui_event_t data = {.type = UI_EVENT_DATA, .what = UI_DATA_DUAL_WATCH};
    CHECK(dual_watch_screen.handle(&data), "a data event: redrawn");
    CHECK(paths[1].channel.rx_freq == FREQ_B + 5000u, "a data event: the paths read again");
}

// The other path selected with a VFO; a channel's squelch changed on the home screen kept (#175)
static void vfo_and_squelch(void)
{
    start(1, -2, 0);
    enter_on(1);
    vfo_shows = vfo_leaves = 0;
    (void)key(UI_EVENT_KEY_PRESS, UI_KEY_DOWN, 0);
    CHECK((settings.current_vfo_number == 1) && (vfo_shows == 1) && vfo_home, "DOWN to VFO B: the VFO screen on B");
    CHECK(paths[1].vfo && (paths[1].channel.rx_freq == vfos[1].rx_freq), "DOWN to VFO B: path B is VFO B");
    draw_now();
    CHECK(drawn_in("VFO") == 1 && drawn_in("VFO B") == 1, "VFO B's panel: VFO, its name");
    CHECK(strcmp(soft_right, "Channel") == 0, "the VFO home screen: the right key goes to the channel (%s)",
          soft_right);
    CHECK(step_marks == 1, "the selected VFO: its step marks under the edited frequency (%d)", step_marks);
    vfo_entry = true;
    draw_now();
    CHECK(strcmp(soft_left, "OK") == 0, "typing a VFO frequency: OK / Delete");
    vfo_entry = false;
    (void)key(UI_EVENT_KEY_PRESS, UI_KEY_UP, 0);
    CHECK((last_select == 1) && (vfo_leaves == 1) && !vfo_home, "UP to channel 1: the channel screen again");

    // the squelch of channel 1 changed on the home screen: kept when the other path is selected, given back
    start(1, 2, 0);
    channels[1].sql = 3;
    enter_on(1);
    home_ch.sql = 11; // changed with the keys there (50 %)
    ui_event_t data = {.type = UI_EVENT_DATA};
    (void)dual_watch_screen.handle(&data);
    (void)key(UI_EVENT_KEY_PRESS, UI_KEY_DOWN, 0);
    CHECK(paths[0].channel.sql == 11, "the squelch of A kept while B is selected (%u)", paths[0].channel.sql);
    draw_now();
    CHECK(drawn_in("50%") == 0, "A's panel: its squelch 50 %%");
    sql_sets = 0;
    (void)key(UI_EVENT_KEY_PRESS, UI_KEY_UP, 0);
    CHECK((sql_sets == 1) && (last_sql == 11), "UP to A: the home screen given its squelch back (%d, %d)", sql_sets,
          last_sql);

    // VFO A selected already on VFO A: no settings change, no new screen
    start(-1, 1, 0);
    vfo_current = 0;
    enter_on(-1);
    (void)key(UI_EVENT_KEY_PRESS, UI_KEY_DOWN, 0);
    vfo_shows = 0;
    vfo_home = true;
    vfo_current = 0;
    (void)key(UI_EVENT_KEY_PRESS, UI_KEY_UP, 0);
    CHECK(vfo_shows == 0 && settings.current_vfo_number == 0, "UP to VFO A on VFO A: nothing to change");
}

// From a VFO path to a channel path (audit C-23): the channel screen replaces the VFO screen and shows the dual watch
// again (ui_under() false); the squelch changed on that channel there (#175) given back all the same
static void vfo_channel_squelch(void)
{
    start(1, -2, 0);
    channels[1].sql = 3;
    enter_on(1);
    home_ch.sql = 11; // changed with the keys there (50 %)
    ui_event_t data = {.type = UI_EVENT_DATA};
    (void)dual_watch_screen.handle(&data);
    swap_home = true;
    (void)key(UI_EVENT_KEY_PRESS, UI_KEY_DOWN, 0);
    CHECK(vfo_home && (selected() == 1) && (top_screen == &dual_watch_screen), "DOWN to VFO B: shown over the VFO");
    CHECK(paths[0].channel.sql == 11, "DOWN to VFO B: the squelch of A kept");
    sql_sets = 0;
    (void)key(UI_EVENT_KEY_PRESS, UI_KEY_UP, 0);
    CHECK(!vfo_home && (home_ref == 1) && (selected() == 0) && (top_screen == &dual_watch_screen),
          "UP to A: shown over the channel screen on channel 1");
    CHECK((sql_sets == 1) && (home_ch.sql == 11), "UP to A from the VFO: the home screen given its squelch back");
    CHECK((current == 0) && (dual_watch_screen.channel()->sql == 11), "UP to A from the VFO: listened to with it");
    swap_home = false;
}

// The panels: the PTT tag on the transmit path only, the header, the tones, a caller
static void panels(void)
{
    start(1, 2, 0);
    channels[1].rx_tone = channels[1].tx_tone = 885;
    channels[2].tx_tone = 885;
    channels[2].rx_tone = 1000;
    enter_on(1);
    draw_now();
    CHECK(tx_panel() == 0, "nothing heard: the PTT tag on the selected upper panel only (%d)", tx_panel());
    CHECK(drawn_in("CH 1") == 0 && drawn_in("CH 2") == 1, "the headers CH 1 / CH 2");
    CHECK(drawn_in("Chan1") == 0 && drawn_in("Chan2") == 1, "the names, large");
    CHECK(drawn_in("CT 88.5") == 0, "the same CTCSS both ways: CT 88.5");
    CHECK(drawn_in("T 88.5  R 100.0") == 1, "different tones: T 88.5  R 100.0");
    CHECK(times_in("433.00000", 0) == 2, "the frequencies shown: receive and transmit (simplex: the same)");
    CHECK(strcmp(soft_left, "Menu") == 0 && strcmp(soft_right, "VFO") == 0, "soft keys Menu / VFO");

    // heard on B: the PTT tag on B
    uint32_t signal = heard_on_b();
    (void)tick(signal + DW_HANG_MS + 135);
    draw_now();
    CHECK(tx_panel() == 1, "B heard last: the PTT tag on the lower panel only (%d)", tx_panel());

    // the frequencies hidden: a channel without them; tones one way only, DCS, none
    start(1, 2, 0);
    channels[1].tx_tone = 885;
    channels[2].rx_tone = 1000;
    enter_on(1);
    hide_freq = true;
    draw_now();
    hide_freq = false;
    CHECK(drawn_in("433.00000") == -1 && drawn_in("RX") == -1, "the frequencies hidden on a channel");
    CHECK(drawn_in("T 88.5") == 0 && drawn_in("R 100.0") == 1, "a tone one way: T 88.5 / R 100.0");
    start(1, 2, 0);
    channels[1].rx_tone = channels[1].tx_tone = TONES_DCS | 0x023;
    enter_on(1);
    draw_now();
    CHECK(drawn_in("D023N") == 0, "the same DCS both ways: D023N alone");

    // a DMR call heard on A: the caller's callsign large, the name in the header, its ID on the right
    start(1, 2, 0);
    channels[1].mode = CODEPLUG_MODE_DMR;
    channels[1].libre_dmr_power = 4;
    enter_on(1);
    audio = true;
    (void)tick(1040);
    call_on = true;
    call_source = 3021234;
    caller_text = "VA3XYZ John";
    draw_now();
    CHECK(drawn_in("VA3XYZ") == 0 && drawn_in("Chan1") == 0 && drawn_in("ID 3021234") == 0,
          "a known caller: callsign large, the path's name in the header, the ID");
    CHECK(tx_panel() == 0, "receiving on A: the PTT tag on A");
    caller_text = "";
    draw_now();
    CHECK(drawn_in("3021234") == 0 && drawn_in("DMR") == 0 && drawn_in("P3") == 0,
          "an unknown caller: the ID large, mode and power");
    call_on = false;
    audio = false;
}

// #478: a strip of rows drawn again (the other path's S meter while it receives) draws the name of a channel with its
// frequencies hidden over all of its grown row, not only its own 32 rows: else the strip cuts off its descenders
static void strip(int32_t y0, int32_t y1)
{
    win_top = y0;
    win_bottom = y1;
}

static void name_redraw(void)
{
    // from the card's top: the name's own rows with its glyphs' 4 under them, then with the frequencies' room added
    const int32_t own_end = ROWS_TOP + row_heights[ROW_HEADER] + row_heights[ROW_NAME] + 4;
    const int32_t grown_end = own_end + row_heights[ROW_FREQ];
    static const char *const names[2] = {"Chan1", "Chan2"};

    start(1, 2, 0);
    enter_on(1);
    for (int i = 0; i < 2; i++) {
        int32_t top = CARD_TOP + (i * CARD_STEP);

        hide_freq = true;
        strip(top + own_end + 5, top + own_end + 15);
        draw_now();
        CHECK(drawn_in(names[i]) == i, "frequencies hidden: a strip under the name's own rows: %s drawn again",
              names[i]);
        strip(top + grown_end + 5, top + grown_end + 15);
        draw_now();
        CHECK(drawn_in(names[i]) == -1, "frequencies hidden: a strip under the name's grown row: %s not drawn",
              names[i]);
        hide_freq = false;
        strip(top + own_end + 5, top + own_end + 15);
        draw_now();
        CHECK(drawn_in(names[i]) == -1, "frequencies shown: the same strip on their row: %s not drawn", names[i]);
    }

    // a VFO path keeps its frequencies (the option is for channels): its name's row not grown
    start(-1, 2, 0);
    enter_on(-1);
    hide_freq = true;
    strip(CARD_TOP + own_end + 5, CARD_TOP + own_end + 15);
    draw_now();
    CHECK(drawn_in("VFO A") == -1, "a VFO path, frequencies hidden: the strip on its frequencies: its name not drawn");
    strip(CARD_TOP, CARD_TOP + ROWS_TOP + row_heights[ROW_HEADER] + 10);
    draw_now();
    CHECK(drawn_in("VFO A") == 0, "a VFO path: a strip over its name's rows: drawn");
    hide_freq = false;
    strip(0, 320);
}

// #479: a channel path goes back to the zone it was picked in (channel_screen_select()'s own zone), kept for the other
// path when the dual watch is turned on again. In RAM only: a path without one, as at this process's start (a power
// off), gives -1 (the zone in use); a VFO path has none
static int16_t new_zone;
static void home_picks_zone(const ui_event_t *ev)
{
    (void)ev;
    settings.current_zone = new_zone; // another zone picked there, the channel shown still in it
}

static void path_zones(void)
{
    start(1, 2, 0);
    settings.current_zone = 3;
    enter_on(1);
    selects = 0;
    (void)key(UI_EVENT_KEY_PRESS, UI_KEY_DOWN, 0);
    CHECK((selects == 1) && (last_select == 2) && (last_select_zone == -1),
          "after a power off: B selected without a zone of its own, the zone in use (%d)", last_select_zone);
    home_key = home_picks_zone;
    new_zone = 5;
    (void)key(UI_EVENT_KEY_PRESS, UI_KEY_1, 0);
    home_key = NULL;
    (void)key(UI_EVENT_KEY_PRESS, UI_KEY_UP, 0);
    CHECK((last_select == 1) && (last_select_zone == 3), "UP: A in the zone it was picked in, 3 (%d)",
          last_select_zone);
    (void)key(UI_EVENT_KEY_PRESS, UI_KEY_DOWN, 0);
    CHECK((last_select == 2) && (last_select_zone == 5), "DOWN: B in the zone picked there while on it, 5 (%d)",
          last_select_zone);

    // off, then on again from channel 7 in zone 8: the path not selected before (A, zone 3) the other one
    dual_watch_set(false);
    set_channel(7, CODEPLUG_MODE_FM, FREQ_C);
    settings.current_zone = 8;
    dual_watch_set(true);
    enter_on(7);
    (void)key(UI_EVENT_KEY_PRESS, UI_KEY_DOWN, 0);
    CHECK((last_select == 1) && (last_select_zone == 3), "on again from 7: the other path, 1, kept its zone 3 (%d)",
          last_select_zone);
    (void)key(UI_EVENT_KEY_PRESS, UI_KEY_UP, 0);
    CHECK((last_select == 7) && (last_select_zone == 8), "on again from 7: 7 in the zone it was picked in, 8 (%d)",
          last_select_zone);

    // off, then on again from the other path (1, shown in zone 9): the one selected before (7) the other, its zone
    dual_watch_set(false);
    settings.current_zone = 9;
    dual_watch_set(true);
    enter_on(1);
    (void)key(UI_EVENT_KEY_PRESS, UI_KEY_DOWN, 0);
    CHECK((last_select == 7) && (last_select_zone == 8),
          "on again from the other path: the one selected before, 7, kept its zone 8 (%d)", last_select_zone);

    // a VFO path: no channel selected; the zone changed while on it is not the channel path's
    start(1, -2, 0);
    settings.current_zone = 4;
    enter_on(1);
    selects = vfo_shows = 0;
    (void)key(UI_EVENT_KEY_PRESS, UI_KEY_DOWN, 0);
    CHECK((selects == 0) && (vfo_shows == 1) && vfo_screen_is_home(), "DOWN to VFO B: the VFO shown, no channel");
    home_key = home_picks_zone;
    new_zone = 6;
    (void)key(UI_EVENT_KEY_PRESS, UI_KEY_1, 0);
    home_key = NULL;
    (void)key(UI_EVENT_KEY_PRESS, UI_KEY_UP, 0);
    CHECK((selects == 1) && (last_select == 1) && (last_select_zone == 4),
          "UP to A after VFO B: A in its own zone 4, not the one in use (%d)", last_select_zone);
}

// What the home screen under the dual watch is given of the data events (#458)
static int under_data;
static uint16_t under_what;
static void home_records(const ui_event_t *ev)
{
    if (ev->type == UI_EVENT_DATA) {
        under_data++;
        under_what = ev->what;
    }
    dual_watch_screen.leave(); // as ui_under(): the dual watch left while the home screen has the event,
    timer_ms = 0;              // its timer stopped; put back on top without its enter()
}

// #458: the auto lock (idle.c posts UI_DATA_AUTOLOCK to the screen on top) locks from the home screen; with the dual
// watch on top, it is given to the home screen under it, as a key is; only that bit, the others stay the dual watch's
static void autolock(void)
{
    start(1, 2, 0);
    enter_on(1);
    home_key = home_records;
    under_data = 0;
    under_what = 0;
    pops = 0;

    ui_event_t lock = {.type = UI_EVENT_DATA, .what = UI_DATA_AUTOLOCK};
    (void)dual_watch_screen.handle(&lock);
    CHECK((under_data == 1) && (under_what == UI_DATA_AUTOLOCK),
          "the auto lock: given to the home screen under the dual watch: %d events, what 0x%04x", under_data,
          under_what);
    CHECK(dual_watch_is_on() && (pops == 0), "the auto lock: the dual watch stays on, on top");
    CHECK(scanning && dual_watch_radio && (timer_ms == DW_TICK_MS),
          "the auto lock: the watch goes on (radio scanning, the tick started again)");

    // merged with other changes (ui_post()): only the auto lock goes down, the paths are read again here
    under_data = 0;
    under_what = 0;
    channels[2].rx_freq = FREQ_B + 5000u;
    ui_event_t merged = {.type = UI_EVENT_DATA, .what = UI_DATA_AUTOLOCK | UI_DATA_DUAL_WATCH};
    CHECK(dual_watch_screen.handle(&merged), "auto lock with other changes: redrawn");
    CHECK((under_data == 1) && (under_what == UI_DATA_AUTOLOCK),
          "auto lock with other changes: only the auto lock given down: %d events, what 0x%04x", under_data,
          under_what);
    CHECK(paths[1].channel.rx_freq == FREQ_B + 5000u, "auto lock with other changes: the paths read again");

    // any other data event: the dual watch's own, the home screen under it not asked
    under_data = 0;
    ui_event_t other = {.type = UI_EVENT_DATA, .what = UI_DATA_DUAL_WATCH};
    (void)dual_watch_screen.handle(&other);
    CHECK(under_data == 0, "another data event: not given to the home screen (%d)", under_data);

    // with the lock PIN the lock page is pushed over the home screen: the dual watch is not back, nothing restarted
    under_replaced = true;
    CHECK(!dual_watch_screen.handle(&lock), "the auto lock, lock PIN: not redrawn here");
    CHECK(!scanning && !dual_watch_radio && (timer_ms == 0),
          "the auto lock, lock PIN: the watch not started again under the lock page");
    under_replaced = false;
    home_key = NULL;
}

int main(int argc, char **argv)
{
    static const struct {
        const char *name;
        void (*fn)(void);
    } scenarios[] = {
        {"alternate", alternate}, {"checking", checking}, {"hold", hold},   {"ptt_path", ptt_path},
        {"tx_id", tx_id},         {"on_off", on_off},     {"keys", keys},   {"vfo_and_squelch", vfo_and_squelch},
        {"panels", panels},       {"p25_paths", p25_paths},
        {"frame_paths", frame_paths}, {"mode_targets", mode_targets},
        {"vfo_channel_squelch", vfo_channel_squelch}, {"autolock", autolock},
        {"name_redraw", name_redraw}, {"path_zones", path_zones},
    };

    // [--no-dump]: only the FAIL lines and END <failures> (testlib/known_fault.py)
    bool quiet = (argc == 3) && (strcmp(argv[2], "--no-dump") == 0);

    for (size_t i = 0; ((argc == 2) || quiet) && (i < sizeof(scenarios) / sizeof(scenarios[0])); i++) {
        if (strcmp(argv[1], scenarios[i].name) == 0) {
            scenarios[i].fn();
            if (!quiet) {
                printf(failures ? "%s: some checks failed\n" : "%s: all checks passed\n", argv[1]);
            }
            printf("END %d\n", failures);
            return failures ? 1 : 0;
        }
    }
    printf("usage: dual_watch_test <scenario>\n");
    return 2;
}
