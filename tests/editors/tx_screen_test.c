// The transmit screen (src/app/tx_screen.c) on the real UI stack, over a faked transmitter (tx_fakes.c): it keys on its
// first timer, unkeys on the PTT's release; the refusals; the PTT latch (#62): only with a channel timeout, not the
// VOX's, ended by a PTT press or RED, its timeout page closing by itself; the timeout and its warning beeps; the DMR
// start beep and a repeater that doesn't answer; 1750 Hz and DTMF keys; a DTMF sequence.
#include "harness.h"
#include "sms_fakes.h"
#include "tx_fakes.h"

#include "lock_screen.h"
#include "settings.h"
#include "sound.h"
#include "systime.h"
#include "tx_screen.h"

static int depth_before;

// Texts drawn one after the other (freq_text_draw(): a frequency's digits in two sizes, "146.520" then "00")
static bool drawn_then(const char *first, const char *second)
{
    for (int i = 0; i + 1 < shown_count; i++) {
        if ((strcmp(shown[i].text, first) == 0) && (strcmp(shown[i + 1].text, second) == 0)) {
            return true;
        }
    }
    return false;
}

static void open_tx(codeplug_channel_t *ch)
{
    fake_tx_log[0] = '\0';
    depth_before = ui_unit_depth();
    tx_screen_open("Zone 1", ch->name[0] ? "Ch 1" : "VFO A", ch);
}

static bool on_tx(void) { return ui_unit_depth() == depth_before + 1; }

static uint32_t t0; // fake_now_ms() when it keyed

// The first timer: the screen is drawn, now it keys (t0)
static void key_up(void)
{
    timer();
    t0 = fake_now_ms();
}

// The clock to at ms after t0, each timer of the screen fired when it is due (not before)
static void elapse_to(uint32_t at)
{
    while (on_tx() && ui_unit_timer_running() && ((int32_t)(ui_unit_timer_due() - (t0 + at)) <= 0)) {
        uint32_t due = ui_unit_timer_due();
        if ((int32_t)(due - fake_now_ms()) > 0) {
            fake_advance_ms(due - fake_now_ms());
        }
        timer();
    }
    if ((int32_t)((t0 + at) - fake_now_ms()) > 0) {
        fake_advance_ms(t0 + at - fake_now_ms());
    }
}

// change n of fake_tx_log made at ms after t0 (the harness clock moves 10 ms a call: 30 ms either way)
static bool change_at(int n, uint32_t ms)
{
    int32_t off = (int32_t)(fake_tx_at[n] - (t0 + ms));
    return (off >= -30) && (off <= 30);
}

// change n made ms after change n - 1 (each step is timed from the last, as on the radio)
static bool change_after(int n, uint32_t ms)
{
    int32_t off = (int32_t)(fake_tx_at[n] - fake_tx_at[n - 1] - ms);
    return (off >= -30) && (off <= 30);
}

static void log_is(const char *what, const char *want)
{
    check_str(what, fake_tx_log, want);
}

static void vox_release(void)
{
    ui_event_t ev = {.type = UI_EVENT_KEY_RELEASE, .key = UI_KEY_PTT, .what = UI_KEY_FROM_VOX};
    beep = ui_unit_event(&ev);
}

static codeplug_channel_t fm(uint8_t tot)
{
    codeplug_channel_t ch = fm_test_channel("Ch 1", 14652000, 14652000);
    ch.tot = tot;
    return ch;
}

static void latch(bool on)
{
    if (on) {
        settings.bitfield_options |= SETTINGS_BIT_PTT_LATCH;
    } else {
        settings.bitfield_options &= ~SETTINGS_BIT_PTT_LATCH;
    }
}

// FM: drawn first, keyed on the first timer, unkeyed on the PTT's release; the APRS PTT beacon told
static void tx_fm_ptt(void)
{
    codeplug_channel_t ch = fm(0);
    open_tx(&ch);
    log_is("drawn first: not keyed yet", "");
    timer();
    log_is("the first timer: keyed", "on;");
    screen();
    check("the channel's name", screen_has("Ch 1"));
    check("its frequency", drawn_then("146.520", "00") && screen_has("MHz"));
    check("no timeout: the time elapsed", screen_has("0:00") && screen_has(text(TEXT_UI_ELAPSED)));
    elapse_to(65500);
    screen();
    check("65 s later: 1:05", screen_has("1:05"));
    check("drawn again at the next second", ui_unit_timer_running() && (ui_unit_timer_due() - t0 > 65500) &&
                                            (ui_unit_timer_due() - t0 <= 66030));
    release(UI_KEY_PTT);
    log_is("PTT up: unkeyed", "on;off;");
    check("closed", !on_tx());
    check_int("the APRS PTT beacon told", fake_aprs_after_ptt, 1);
}

// Refused: nothing keyed, the reason shown, the error sound; it waits for the PTT's release
static void tx_refused(void)
{
    static const struct { radio_tx_check_t why; text_id_t says; } reasons[] = {
        {RADIO_TX_RX_ONLY, TEXT_RX_ONLY},
        {RADIO_TX_OUT_OF_BAND, TEXT_OUT_OF_BAND},
        {RADIO_TX_RF_NO_LOCK, TEXT_RF_NO_LOCK},
    };
    for (unsigned i = 0; i < sizeof(reasons) / sizeof(reasons[0]); i++) {
        codeplug_channel_t ch = fm(0);
        fake_tx_check = reasons[i].why;
        fake_sound = NULL;
        open_tx(&ch);
        timer();
        screen();
        check("refused: not keyed", fake_tx_log[0] == '\0');
        check("refused: the error sound", fake_sound == SOUND_ERROR);
        check("refused: said", screen_has(text(TEXT_UI_TX_REFUSED)) && screen_has(text(reasons[i].says)));
        tap(UI_KEY_GREEN);
        check("refused: other keys do nothing", on_tx());
        release(UI_KEY_PTT);
        check("refused: closed on the PTT's release", !on_tx());
        check("refused: never keyed", fake_tx_log[0] == '\0');
    }
    check_int("refused: no APRS PTT beacon", fake_aprs_after_ptt, 0);
}

// #62: with the PTT latch, the PTT's release keeps transmitting (the option was never read); a press of the PTT or RED
// ends it
static void tx_latch(void)
{
    latch(true);
    codeplug_channel_t ch = fm(4); // 60 s
    open_tx(&ch);
    key_up();
    release(UI_KEY_PTT);
    log_is("#62: PTT up with the latch: still keyed", "on;");
    check("#62: still on the transmit screen", on_tx());
    press(UI_KEY_PTT);
    log_is("a PTT press: unkeyed", "on;off;");
    check("closed", !on_tx());
    release(UI_KEY_PTT); // to the screen under it: no new transmission
    check("its release: nothing reopened", !on_tx());

    open_tx(&ch);
    key_up();
    release(UI_KEY_PTT);
    press(UI_KEY_RED);
    log_is("RED: unkeyed", "on;off;");
    check("RED: closed", !on_tx());
    release(UI_KEY_RED);
    check("RED: no key beep for it", beep == NULL);

    open_tx(&ch);
    key_up();
    press(UI_KEY_5);
    release(UI_KEY_PTT); // latched with a DTMF key held: its tone stops, the carrier stays
    log_is("latched with a key held: its tone stopped, still keyed", "on;sig 770 1336;sig 0 0;");
    release(UI_KEY_5);
    press(UI_KEY_PTT);
    log_is("then a PTT press unkeys", "on;sig 770 1336;sig 0 0;off;");
}

// Never an endless transmission: no latch without a channel timeout; never the VOX's
static void tx_latch_refused(void)
{
    latch(true);
    codeplug_channel_t ch = fm(0);
    open_tx(&ch);
    key_up();
    release(UI_KEY_PTT);
    log_is("no channel timeout: PTT up unkeys", "on;off;");
    check("no channel timeout: closed", !on_tx());

    ch = fm(4);
    open_tx(&ch);
    key_up();
    vox_release();
    log_is("the VOX's PTT up: unkeyed", "on;off;");
    check("the VOX's: closed", !on_tx());

    latch(false);
    open_tx(&ch);
    key_up();
    release(UI_KEY_PTT);
    log_is("the option off: PTT up unkeys", "on;off;");
}

// A quick tap: released before the transmitter keyed, latched all the same, then keyed
static void tx_latch_quick_tap(void)
{
    latch(true);
    codeplug_channel_t ch = fm(4);
    open_tx(&ch);
    release(UI_KEY_PTT);
    log_is("released before keying: nothing yet", "");
    check("still open", on_tx());
    timer();
    log_is("then keyed", "on;");
    fake_advance_ms(5000);
    timer();
    log_is("and kept", "on;");
    press(UI_KEY_PTT);
    log_is("a press ends it", "on;off;");
}

// The timeout (codeplug tot: 15 s units): unkeyed at 15 s, its page; without the latch it waits for the PTT's
// release, latched it closes by itself 3 s later (no PTT to release)
static void tx_timeout(void)
{
    codeplug_channel_t ch = fm(1); // 15 s
    open_tx(&ch);
    key_up();
    screen();
    check("15 s left: 0:15", screen_has("0:15"));
    elapse_to(14900);
    log_is("14.9 s: still keyed", "on;");
    fake_sound = NULL;
    elapse_to(15100);
    log_is("15 s: unkeyed", "on;off;");
    check("at 15 s", change_at(1, 15000));
    check("the timeout sound", fake_sound == SOUND_TX_TIMEOUT);
    screen();
    check("the timeout page, the PTT to release", screen_has(text(TEXT_UI_TX_TIMEOUT)) &&
                                                  screen_has(text(TEXT_UI_RELEASE_PTT)));
    check("it waits", on_tx() && !ui_unit_timer_running());
    release(UI_KEY_PTT);
    check("closed on the PTT's release", !on_tx());
    log_is("not keyed again", "on;off;");

    latch(true);
    open_tx(&ch);
    key_up();
    release(UI_KEY_PTT);
    elapse_to(15100);
    log_is("latched, 15 s: unkeyed", "on;off;");
    screen();
    check("latched: no PTT to release", screen_has(text(TEXT_UI_TX_TIMEOUT)) &&
                                        !screen_has(text(TEXT_UI_RELEASE_PTT)));
    elapse_to(17900);
    check("latched: still shown 2.9 s on", on_tx());
    elapse_to(18100);
    check("latched: closed by itself 3 s on", !on_tx());
}

// The seconds before a 30 s timeout at which the warning beep (SOUND_TOT_WARN) plays, with Timeout beep at beep
static void timeout_beeps_heard(uint8_t beep, char *heard, size_t size)
{
    settings.tx_timeout_beep_x5_secs = beep;
    codeplug_channel_t ch = fm(2); // 30 s
    open_tx(&ch);
    key_up();
    heard[0] = '\0';
    while (on_tx() && ui_unit_timer_running() && ((int32_t)(ui_unit_timer_due() - (t0 + 29900)) <= 0)) {
        fake_advance_ms(ui_unit_timer_due() - fake_now_ms());
        fake_sound = NULL;
        timer();
        if (fake_sound == SOUND_TOT_WARN) {
            char t[16];
            snprintf(t, sizeof(t), "%lu ", (unsigned long)((t0 + 30000 - fake_now_ms() + 500) / 1000));
            strncat(heard, t, size - strlen(heard) - 1);
        }
    }
    elapse_to(30100);
    release(UI_KEY_PTT);
}

// #470: Timeout beep on: one beep a second in the last 5 s of the timeout, its own sound; off: none. A value stored
// by the older 5 s steps (1 .. 4) counts as on
static void tx_timeout_beeps(void)
{
    char heard[64];

    timeout_beeps_heard(2, heard, sizeof(heard));
    check_str("on: a beep each of the last 5 s before the timeout", heard, "5 4 3 2 1 ");
    timeout_beeps_heard(0, heard, sizeof(heard));
    check_str("off: no beep", heard, "");
    timeout_beeps_heard(4, heard, sizeof(heard));
    check_str("an older 20 s value: the same 5 beeps", heard, "5 4 3 2 1 ");
    timeout_beeps_heard(1, heard, sizeof(heard));
    check_str("an older 5 s value: the same 5 beeps", heard, "5 4 3 2 1 ");
}

// DMR: the start beep first (the options), keyed once it has played; the timeslot and colour code shown
static void tx_dmr_beep(void)
{
    codeplug_channel_t ch = dmr_test_channel("DMR 1", 43900000, 43900000);
    fake_tx_target_timeslot = 2;
    settings.beep_options = 0x01;
    settings.audio_prompt_mode = SOUND_PROMPT_SILENT + 1;
    fake_sound = NULL;
    fake_sound_playing = true;
    open_tx(&ch);
    key_up();
    check("the start beep", fake_sound == SOUND_DMR_TX_START);
    log_is("not keyed while it plays", "");
    timer();
    log_is("still playing: not keyed", "");
    fake_sound_playing = false;
    timer();
    log_is("played: keyed", "on;");
    screen();
    check("the target's timeslot and the channel's colour code (dmr_test_channel(): 1) in the status bar",
          screen_has("TS2") && screen_has("CC1"));
    release(UI_KEY_PTT);
    log_is("unkeyed", "on;off;");
    check_int("DMR: no APRS PTT beacon", fake_aprs_after_ptt, 0);

    settings.audio_prompt_mode = SOUND_PROMPT_SILENT;
    fake_sound = NULL;
    open_tx(&ch);
    key_up();
    log_is("prompts silent: keyed at once", "on;");
    check("prompts silent: no start beep", fake_sound != SOUND_DMR_TX_START);
    release(UI_KEY_PTT);
}

// DMR: a repeater that doesn't wake up: unkeyed, said, the error sound
static void tx_no_repeater(void)
{
    codeplug_channel_t ch = dmr_test_channel("DMR 1", 43900000, 43900000);
    settings.beep_options = 0;
    open_tx(&ch);
    key_up();
    fake_repeater_failed = true;
    fake_sound = NULL;
    elapse_to(1100);
    log_is("no repeater: unkeyed", "on;off;");
    check("the error sound", fake_sound == SOUND_ERROR);
    screen();
    check("said", screen_has(text(TEXT_UI_NO_REPEATER)) && screen_has(text(TEXT_UI_RELEASE_PTT)));
    release(UI_KEY_PTT);
    check("closed on the PTT's release", !on_tx());
    log_is("not keyed again", "on;off;");
}

// FM: SK2 held sends 1750 Hz, a keypad key its DTMF pair (ITU-T Q.23: 5 is 770 + 1336 Hz), no key beep; not on DMR
static void tx_signal_keys(void)
{
    codeplug_channel_t ch = fm(0);
    open_tx(&ch);
    key_up();
    press(UI_KEY_SK2);
    log_is("SK2 down: 1750 Hz sent", "on;sig 1750 0;");
    check("SK2 down: heard", fake_sound == SOUND_1750);
    release(UI_KEY_SK2);
    log_is("SK2 up: stopped", "on;sig 1750 0;sig 0 0;");
    check("SK2 up: quiet, no key beep", fake_speaker_quiet() && (beep == NULL));
    fake_tx_log[0] = '\0';
    press(UI_KEY_5);
    release(UI_KEY_5);
    press(UI_KEY_STAR);
    release(UI_KEY_STAR);
    press(UI_KEY_HASH);
    release(UI_KEY_HASH);
    log_is("5, *, #: their DTMF pairs", "sig 770 1336;sig 0 0;sig 941 1209;sig 0 0;sig 941 1477;sig 0 0;");
    check("the keys' pairs off the speaker", fake_speaker_quiet());
    fake_tx_log[0] = '\0';
    press(UI_KEY_5);
    release(UI_KEY_PTT); // the PTT let go with the key still held
    log_is("PTT up with a key held: its tone stopped, unkeyed", "sig 770 1336;sig 0 0;off;");
    check("PTT up with a key held: the speaker quiet", fake_speaker_quiet());
    release(UI_KEY_5);

    codeplug_channel_t d = dmr_test_channel("DMR 1", 43900000, 43900000);
    settings.beep_options = 0;
    open_tx(&d);
    key_up();
    press(UI_KEY_SK2);
    release(UI_KEY_SK2);
    press(UI_KEY_5);
    release(UI_KEY_5);
    log_is("DMR: no tones", "on;");
    release(UI_KEY_PTT);
}

// A DTMF sequence (the contacts' DTMF codes): FM only, keyed plain (no tones, no MDC1200), each digit's pair then a
// pause, closed at the end; RED stops it. The codeplug's timing (uiUtilities.c dtmfGetToneDuration()): 5 digits a
// second, a tone and a pause of 100 ms each; the first digit +100 ms, * and # +200 ms; 300 ms before the first
// (first digit delay x 100 ms) and 200 ms more after the last (tail x 100 ms)
static void tx_dtmf_sequence(void)
{
    static const uint8_t code[] = {1, 0, 14, 15, 0xFF}; // "10*#"
    static const uint8_t timing[5] = {3, 10, 20, 5, 2};  // first digit delay, first, * and #, rate, tail
    static const uint32_t gap[] = {0, 300, 200, 100, 100, 100, 300, 100, 300, 300}; // from the change before
    fw_put(0x1400 + 0x72, timing, sizeof(timing)); // codeplug.c ADDR_DTMF_DURATIONS
    fake_radio_on(CODEPLUG_MODE_DMR);
    check("a DMR channel: refused", !tx_screen_send_dtmf(code));
    fake_radio_on(CODEPLUG_MODE_FM);
    static const uint8_t none[] = {0xFF};
    check("no digits: refused", !tx_screen_send_dtmf(none));

    fake_tx_log[0] = '\0';
    depth_before = ui_unit_depth();
    check("FM: taken", tx_screen_send_dtmf(code));
    screen();
    check("the digits shown", screen_has("10*#"));
    key_up();
    tap(UI_KEY_5); // other keys do nothing while it sends
    elapse_to(1700);
    check("still sending before the tail's end", on_tx());
    elapse_to(2000);
    log_is("keyed plain, 1 0 * # (ITU-T Q.23), then unkeyed",
           "plain;sig 697 1209;sig 0 0;sig 941 1336;sig 0 0;sig 941 1209;sig 0 0;sig 941 1477;sig 0 0;off;");
    for (int i = 1; i < (int)(sizeof(gap) / sizeof(gap[0])); i++) {
        char what[48];
        snprintf(what, sizeof(what), "change %d %lu ms after the one before", i, (unsigned long)gap[i]);
        check(what, change_after(i, gap[i]));
    }
    check("closed by itself", !on_tx());
    check("the speaker quiet", fake_speaker_quiet());

    fake_tx_log[0] = '\0';
    tx_screen_send_dtmf(code);
    key_up();
    elapse_to(350);
    press(UI_KEY_RED);
    release(UI_KEY_RED);
    check("RED: stopped", !on_tx());
    log_is("RED in a tone: the tone stopped, unkeyed", "plain;sig 697 1209;sig 0 0;off;");
    check("RED: the speaker quiet", fake_speaker_quiet());

    // a voice transmission after it: with its tones again
    codeplug_channel_t ch = fm(0);
    open_tx(&ch);
    key_up();
    log_is("then a PTT transmission: keyed with its tones", "on;");
    release(UI_KEY_PTT);
}

// The PTT locked (main menu, #): a DTMF code (number entry, DTMF contacts) is not sent, the lock notice instead; the
// next PTT once unlocked is voice, not that code
static void tx_dtmf_ptt_locked(void)
{
    static const uint8_t code[] = {1, 2, 0xFF};
    ui_event_t idle = {.type = UI_EVENT_TIMER};
    text_id_t line1 = TEXT_COUNT;
    const char *line2;

    fake_radio_on(CODEPLUG_MODE_FM);
    lock_screen_lock(false, true);
    rotary(1); // its notice taken and closed
    fake_tx_log[0] = '\0';
    depth_before = ui_unit_depth();
    check("PTT locked: DTMF refused", !tx_screen_send_dtmf(code));
    check("PTT locked: no transmit screen", !on_tx());
    (void)ui_unit_event(&idle); // the notice posted is taken, as by ui_task()
    log_is("PTT locked: nothing keyed", "");
    check("PTT locked: the lock notice", ui_unit_notice(&line1, &line2) && (line1 == TEXT_LOCKED) &&
                                             (ui_unit_notice_says() == TEXT_PTT));

    lock_screen_unlock();
    codeplug_channel_t ch = fm(0);
    open_tx(&ch);
    key_up();
    log_is("unlocked, the PTT: voice, not the code refused", "on;");
    release(UI_KEY_PTT);
}

const scenario_t tx_screen_scenarios[] = {
    {"tx_fm_ptt", tx_fm_ptt},
    {"tx_refused", tx_refused},
    {"tx_latch", tx_latch},
    {"tx_latch_refused", tx_latch_refused},
    {"tx_latch_quick_tap", tx_latch_quick_tap},
    {"tx_timeout", tx_timeout},
    {"tx_timeout_beeps", tx_timeout_beeps},
    {"tx_dmr_beep", tx_dmr_beep},
    {"tx_no_repeater", tx_no_repeater},
    {"tx_signal_keys", tx_signal_keys},
    {"tx_dtmf_sequence", tx_dtmf_sequence},
    {"tx_dtmf_ptt_locked", tx_dtmf_ptt_locked},
    {NULL, NULL},
};
