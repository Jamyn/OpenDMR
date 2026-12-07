// The text messages' screens (src/app/sms_screen.c) on the real UI stack, over a store in RAM (sms_fakes.c): the boxes'
// rows, reading, Send again and Reply in the message's own mode only (#244), deleting with SK2 + the left key (#164),
// writing to the channel's talk group or a radio, the quick texts, the DMR format option, the PTT's reason when a
// message is not sent (Rx Only, out of band, RF no lock).
#include <stdlib.h>

#include "harness.h"
#include "settings_fakes.h"
#include "sms_fakes.h"

#include "lock_screen.h"
#include "dmr_sms.h"
#include "sms_screen.h"
#include "datetime.h"
#include "widgets.h"
#include "tx_target.h"
#include "config_snapshot.h"
#include "flash_window.h"
#include "list_screen.h"
#include "options.h"
#include "settings.h"

static sms_t message(uint8_t mode, uint32_t src, uint32_t dst, bool group, const char *peer, const char *body)
{
    sms_t m = {.mode = mode, .src = src, .dst = dst, .group = group, .unread = SMS_UNREAD, .status = SMS_SENT};

    snprintf(m.peer, sizeof(m.peer), "%s", peer);
    snprintf(m.text, sizeof(m.text), "%s", body);
    return m;
}

// The main menu's Messages, then its row (0 Inbox, 1 Outbox, 2 Write message, 3 Quick texts)
static void open_menu_row(int row)
{
    sms_menu_entry.select();
    for (int i = 0; i < row; i++) {
        tap(UI_KEY_DOWN);
    }
    tap(UI_KEY_GREEN);
}

// The notice says what, and is dismissed with a key as the user would (ui.c swallows that key press and its release)
static bool notice_says(text_id_t what)
{
    bool said = (ui_unit_notice_says() == what);

    if (ui_unit_notice_says() != TEXT_COUNT) {
        tap(UI_KEY_RED);
    }
    return said;
}

static bool question_asked(text_id_t what)
{
    screen();
    return screen_has(text(what));
}

static int y_of(const char *t)
{
    for (int i = 0; i < shown_count; i++) {
        if (strcmp(shown[i].text, t) == 0) {
            return shown[i].y;
        }
    }
    return -1;
}

// a and b drawn in the same two-line row of a box (list_view_draw_row2(): the name at its top, the value centred)
static int row2_of(int y)
{
    return (y < LIST_VIEW_TOP) ? -1 : ((y - LIST_VIEW_TOP) / LIST_VIEW_ROW2_HEIGHT);
}

static bool same_row(const char *a, const char *b)
{
    return (y_of(a) >= 0) && (y_of(b) >= 0) && (row2_of(y_of(a)) == row2_of(y_of(b)));
}

// The characters counted in the writing screen's title ("n/140")
static int counted(void)
{
    for (int i = 0; i < shown_count; i++) {
        const char *slash = strstr(shown[i].text, "/140");
        if (slash && (slash[4] == '\0')) {
            return atoi(shown[i].text);
        }
    }
    return -1;
}

static void sent_check(const char *what, int index, uint32_t dst, bool group, const char *m17_dst, const char *body)
{
    char label[96];
    const fake_sms_sent_t *s = &fake_sms_sent[index];

    snprintf(label, sizeof(label), "%s: the destination", what);
    check_int(label, (long)s->dst, (long)dst);
    snprintf(label, sizeof(label), "%s: a talk group", what);
    check_int(label, s->group, group);
    snprintf(label, sizeof(label), "%s: the M17 callsign", what);
    check_str(label, s->m17_dst, m17_dst);
    snprintf(label, sizeof(label), "%s: the text", what);
    check_str(label, s->text, body);
}

// #244: a message sent again goes out in its own mode only; a DMR one on an M17 channel went to ALL (its M17
// callsign empty), an M17 one on a DMR channel to ID 0
static void sms_resend_own_mode(void)
{
    fake_sms_reset();
    sms_t dmr = message(SMS_MODE_DMR, 1234, 91, true, "", "net tonight");
    sms_t m17 = message(SMS_MODE_M17, 0, 0, false, "VA3ABC", "qsy 446.100");
    fake_sms_add(SMS_OUTBOX, &dmr);
    fake_sms_add(SMS_OUTBOX, &m17); // the newest: row 0

    fake_radio_on(CODEPLUG_MODE_M17);
    open_menu_row(1);
    tap(UI_KEY_DOWN);
    tap(UI_KEY_GREEN); // the DMR one
    screen();
    check_str("reading the DMR one: titled by its talk group", screen_title(), "TG 91");
    check_str("the left key: Send again", soft_left(), text(TEXT_SMS_RESEND));
    int depth = ui_unit_depth();
    tap(UI_KEY_GREEN);
    check_int("on an M17 channel: nothing sent", fake_sms_sends, 0);
    check("an error beep", beep == SOUND_ERROR);
    check("a DMR or M17 channel needed, it says", notice_says(TEXT_SMS_NO_CHANNEL));
    check_int("still reading it", ui_unit_depth(), depth);

    fake_radio_on(CODEPLUG_MODE_FM);
    tap(UI_KEY_GREEN);
    check_int("on an FM channel: nothing sent", fake_sms_sends, 0);
    check("on an FM channel: a channel needed", notice_says(TEXT_SMS_NO_CHANNEL));

    fake_radio_on(CODEPLUG_MODE_DMR);
    tap(UI_KEY_GREEN);
    check("on a DMR channel: sent", (fake_sms_sends == 1) && fake_sms_sent[0].accepted);
    sent_check("sent again", 0, 91, true, "", "net tonight");
    check_int("back to the outbox", ui_unit_depth(), depth - 1);
    check("sending, it says", notice_says(TEXT_SMS_SENDING));
    screen();
    check("the outbox: the new one on top, sending", (sms_count(SMS_OUTBOX) == 3) &&
                                                   (fake_sms_box(SMS_OUTBOX, 0)->status == SMS_SENDING) &&
                                                   same_row("TG 91", text(TEXT_SMS_SENDING)));

    // the selection stays on row 1: now the M17 one
    tap(UI_KEY_GREEN);
    screen();
    check_str("reading the M17 one", screen_title(), "VA3ABC");
    tap(UI_KEY_GREEN);
    check_int("the M17 one on a DMR channel: nothing sent", fake_sms_sends, 1);
    check("an error beep", beep == SOUND_ERROR);
    check("a channel needed", notice_says(TEXT_SMS_NO_CHANNEL));

    fake_radio_on(CODEPLUG_MODE_M17);
    tap(UI_KEY_GREEN);
    check("the last still going: refused by the store", (fake_sms_sends == 2) && !fake_sms_sent[1].accepted);
    check("refused: an error beep", beep == SOUND_ERROR);
    check("refused: said", notice_says(TEXT_SMS_NO_CHANNEL));
    check_int("refused: still reading it", ui_unit_depth(), depth);

    fake_sms_finish(SMS_SENT);
    tap(UI_KEY_GREEN);
    check("on an M17 channel, the last one done: sent", (fake_sms_sends == 3) && fake_sms_sent[2].accepted);
    sent_check("the M17 one", 2, 0, false, "VA3ABC", "qsy 446.100");
    check("sending", notice_says(TEXT_SMS_SENDING));
}

// The PTT's reasons a message is not sent, and what the notice says
static const struct {
    radio_tx_check_t why;
    text_id_t notice;
    const char *name;
} refusals[] = {
    {RADIO_TX_RX_ONLY, TEXT_RX_ONLY, "Rx Only"},
    {RADIO_TX_OUT_OF_BAND, TEXT_OUT_OF_BAND, "out of band"},
    {RADIO_TX_RF_NO_LOCK, TEXT_RF_NO_LOCK, "RF no lock"},
};

// A message is not sent where the PTT may not transmit, and the notice says the PTT's reason, as the transmit screen
// does (manual: "Messages Rx Only")
static void sms_send_refused_why(void)
{
    char label[96];

    fake_sms_reset();
    fake_sms_preset("QRT");
    fake_radio_on(CODEPLUG_MODE_DMR);
    fake_tx_target_id = 91;
    open_menu_row(2);
    tap(UI_KEY_HASH);
    tap(UI_KEY_GREEN); // a quick text inserted: the text to send
    screen();
    check("QRT inserted: 3 of 140", screen_has("3/140"));
    int depth = ui_unit_depth();

    for (unsigned i = 0; i < sizeof(refusals) / sizeof(refusals[0]); i++) {
        int asked = fake_sms_sends;

        fake_tx_check = refusals[i].why;
        tap(UI_KEY_GREEN);
        snprintf(label, sizeof(label), "%s: the store asked and refused", refusals[i].name);
        check(label, (fake_sms_sends == asked + 1) && !fake_sms_sent[asked].accepted);
        snprintf(label, sizeof(label), "%s: an error beep", refusals[i].name);
        check(label, beep == SOUND_ERROR);
        snprintf(label, sizeof(label), "%s: the notice says why", refusals[i].name);
        check(label, notice_says(refusals[i].notice));
        snprintf(label, sizeof(label), "%s: still writing", refusals[i].name);
        check_int(label, ui_unit_depth(), depth);
        screen();
        snprintf(label, sizeof(label), "%s: the text kept", refusals[i].name);
        check(label, screen_has("3/140"));
    }

    int sends = fake_sms_sends;
    fake_tx_check = RADIO_TX_OK;
    tap(UI_KEY_GREEN);
    check("allowed again: sent", (fake_sms_sends == sends + 1) && fake_sms_sent[sends].accepted);
    sent_check("allowed again", sends, 91, true, "", "QRT");
    check_int("allowed again: the writing screen closed", ui_unit_depth(), depth - 1);
    check("allowed again: sending", notice_says(TEXT_SMS_SENDING));
    fake_sms_finish(SMS_SENT);

    // M17 has the PTT's reason too
    fake_radio_on(CODEPLUG_MODE_M17);
    tap(UI_KEY_GREEN); // Write message again
    tap(UI_KEY_DOWN);
    tap(UI_KEY_HASH);
    tap(UI_KEY_GREEN);
    fake_tx_check = RADIO_TX_RX_ONLY;
    tap(UI_KEY_GREEN);
    check("an M17 channel, Rx Only: an error beep", beep == SOUND_ERROR);
    check("an M17 channel, Rx Only: the notice says why", notice_says(TEXT_RX_ONLY));

    // a channel that cannot carry a message says that first
    fake_radio_on(CODEPLUG_MODE_FM);
    tap(UI_KEY_GREEN);
    check("an FM channel, Rx Only: an error beep", beep == SOUND_ERROR);
    check("an FM channel, Rx Only: a channel needed, it says", notice_says(TEXT_SMS_NO_CHANNEL));
    fake_tx_check = RADIO_TX_OK;
}

// Send again, reading an outbox message: refused for the PTT's reason too
static void sms_resend_refused_why(void)
{
    char label[96];

    fake_sms_reset();
    sms_t dmr = message(SMS_MODE_DMR, 1234, 91, true, "", "net tonight");
    sms_t m17 = message(SMS_MODE_M17, 0, 0, false, "VA3ABC", "qsy 446.100");
    fake_sms_add(SMS_OUTBOX, &dmr);
    fake_sms_add(SMS_OUTBOX, &m17); // the newest: row 0

    fake_radio_on(CODEPLUG_MODE_DMR);
    open_menu_row(1);
    tap(UI_KEY_DOWN);
    tap(UI_KEY_GREEN); // the DMR one
    screen();
    check_str("reading the DMR one: titled by its talk group", screen_title(), "TG 91");
    int depth = ui_unit_depth();

    for (unsigned i = 0; i < sizeof(refusals) / sizeof(refusals[0]); i++) {
        int asked = fake_sms_sends;

        fake_tx_check = refusals[i].why;
        tap(UI_KEY_GREEN);
        snprintf(label, sizeof(label), "%s: the store asked and refused", refusals[i].name);
        check(label, (fake_sms_sends == asked + 1) && !fake_sms_sent[asked].accepted);
        snprintf(label, sizeof(label), "%s: an error beep", refusals[i].name);
        check(label, beep == SOUND_ERROR);
        snprintf(label, sizeof(label), "%s: the notice says why", refusals[i].name);
        check(label, notice_says(refusals[i].notice));
        snprintf(label, sizeof(label), "%s: still reading it", refusals[i].name);
        check_int(label, ui_unit_depth(), depth);
    }

    int sends = fake_sms_sends;
    fake_tx_check = RADIO_TX_OK;
    tap(UI_KEY_GREEN);
    check("allowed again: sent", (fake_sms_sends == sends + 1) && fake_sms_sent[sends].accepted);
    sent_check("sent again", sends, 91, true, "", "net tonight");
    check_int("allowed again: back to the outbox", ui_unit_depth(), depth - 1);
    check("allowed again: sending", notice_says(TEXT_SMS_SENDING));
    fake_sms_finish(SMS_SENT);

    // the selection stays on row 1: now the M17 one
    fake_radio_on(CODEPLUG_MODE_M17);
    tap(UI_KEY_GREEN);
    screen();
    check_str("reading the M17 one", screen_title(), "VA3ABC");
    fake_tx_check = RADIO_TX_OUT_OF_BAND;
    tap(UI_KEY_GREEN);
    check("the M17 one: an error beep", beep == SOUND_ERROR);
    check("the M17 one: the notice says why", notice_says(TEXT_OUT_OF_BAND));
    check_int("the M17 one: still reading it", ui_unit_depth(), depth);
    fake_tx_check = RADIO_TX_OK;
}

// #244: Reply opens the writing screen to the sender, in the message's own mode only (an M17 one on a DMR channel
// opened with an empty To)
static void sms_reply_own_mode(void)
{
    fake_sms_reset();
    sms_t group = message(SMS_MODE_DMR, 3021234, 91, true, "", "anyone on?");
    sms_t direct = message(SMS_MODE_DMR, 3021234, 1234, false, "", "hi Jo here");
    sms_t m17 = message(SMS_MODE_M17, 0, 0, false, "VA3ABC", "on M17");
    fake_sms_add(SMS_INBOX, &group);
    fake_sms_add(SMS_INBOX, &direct);
    fake_sms_add(SMS_INBOX, &m17); // rows: m17, direct, group

    fake_radio_on(CODEPLUG_MODE_DMR);
    open_menu_row(0);
    tap(UI_KEY_GREEN);
    screen();
    check_str("the M17 one: titled by its callsign", screen_title(), "VA3ABC");
    check_str("the left key: Reply", soft_left(), text(TEXT_SMS_REPLY));
    int depth = ui_unit_depth();
    tap(UI_KEY_GREEN);
    check_int("on a DMR channel: no writing screen", ui_unit_depth(), depth);
    check("an error beep", beep == SOUND_ERROR);
    check("a DMR or M17 channel needed, it says", notice_says(TEXT_SMS_NO_CHANNEL));

    fake_radio_on(CODEPLUG_MODE_M17);
    tap(UI_KEY_GREEN);
    screen();
    check_int("on an M17 channel: writing", ui_unit_depth(), depth + 1);
    check_str("to its callsign", screen_value(text(TEXT_SMS_TO)), "VA3ABC");
    tap(UI_KEY_GREEN);
    check_int("no text yet: nothing sent", fake_sms_sends, 0);
    check("no text yet: an error beep", beep == SOUND_ERROR);
    tap(UI_KEY_RED); // back to the message
    tap(UI_KEY_RED); // and the inbox

    // a DMR one on an M17 channel: no reply (it would go to ALL, with no callsign)
    tap(UI_KEY_DOWN);
    tap(UI_KEY_GREEN);
    depth = ui_unit_depth();
    tap(UI_KEY_GREEN);
    check_int("a DMR one on an M17 channel: no writing screen", ui_unit_depth(), depth);
    check("a DMR one on an M17 channel: a channel needed", notice_says(TEXT_SMS_NO_CHANNEL));

    fake_radio_on(CODEPLUG_MODE_DMR);
    tap(UI_KEY_GREEN);
    screen();
    char want[48];
    snprintf(want, sizeof(want), "%s 3021234", text(TEXT_PRIVATE_CALL));
    check_str("a private one: a reply to its sender", screen_value(text(TEXT_SMS_TO)), want);
    tap(UI_KEY_RED);
    tap(UI_KEY_RED);

    tap(UI_KEY_DOWN);
    tap(UI_KEY_GREEN);
    tap(UI_KEY_GREEN);
    screen();
    check_str("a talk group one: a reply to the talk group", screen_value(text(TEXT_SMS_TO)), "TG 91");
}

// #164: SK2 + the left key deletes, asked first; while SK2 is held the left soft key says so
static void sms_delete_keys(void)
{
    fake_sms_reset();
    sms_t a = message(SMS_MODE_DMR, 3020001, 1234, false, "", "first");
    sms_t b = message(SMS_MODE_DMR, 3020002, 1234, false, "", "second");
    sms_t c = message(SMS_MODE_DMR, 3020003, 1234, false, "", "third");
    fake_sms_add(SMS_INBOX, &a);
    fake_sms_add(SMS_INBOX, &b);
    fake_sms_add(SMS_INBOX, &c); // rows: third, second, first

    open_menu_row(0);
    screen();
    check_str("the left key: Read", soft_left(), text(TEXT_SMS_READ));
    ui_unit_redraw_asked();
    press(UI_KEY_SK2);
    check("SK2 pressed: drawn again", ui_unit_redraw_asked());
    screen();
    check_str("SK2 held: Delete", soft_left(), text(TEXT_UI_DELETE));
    release(UI_KEY_SK2);
    check("SK2 let go: drawn again", ui_unit_redraw_asked());
    screen();
    check_str("SK2 let go: Read again", soft_left(), text(TEXT_SMS_READ));

    tap(UI_KEY_DOWN);
    sk2_tap(UI_KEY_GREEN);
    check("asked first", question_asked(TEXT_SMS_DELETE_QM));
    tap(UI_KEY_RED);
    check_int("No: all kept", sms_count(SMS_INBOX), 3);
    sk2_tap(UI_KEY_GREEN);
    press(UI_KEY_GREEN); // Yes
    release(UI_KEY_GREEN);
    check_int("Yes: one gone", sms_count(SMS_INBOX), 2);
    check("the selected one gone, the others kept in order", (strcmp(fake_sms_box(SMS_INBOX, 0)->text, "third") == 0) &&
                                                             (strcmp(fake_sms_box(SMS_INBOX, 1)->text, "first") == 0));
    screen();
    check_str("still in the inbox", screen_title(), text(TEXT_SMS_INBOX));

    tap(UI_KEY_UP);
    tap(UI_KEY_GREEN); // reading the newest
    screen();
    check_str("reading: Reply", soft_left(), text(TEXT_SMS_REPLY));
    press(UI_KEY_SK2);
    screen();
    check_str("reading, SK2 held: Delete", soft_left(), text(TEXT_UI_DELETE));
    release(UI_KEY_SK2);
    sk2_tap(UI_KEY_GREEN);
    press(UI_KEY_GREEN);
    release(UI_KEY_GREEN);
    check_int("deleted while reading", sms_count(SMS_INBOX), 1);
    check_str("the one read gone", fake_sms_box(SMS_INBOX, 0)->text, "first");
    screen();
    check_str("back to the inbox", screen_title(), text(TEXT_SMS_INBOX));
    check("its count", screen_has("1/1"));

    sk2_tap(UI_KEY_GREEN);
    press(UI_KEY_GREEN);
    release(UI_KEY_GREEN);
    check_int("the last deleted", sms_count(SMS_INBOX), 0);
    press(UI_KEY_SK2);
    screen();
    check_str("an empty box, SK2 held: no Delete", soft_left(), text(TEXT_SMS_READ));
    release(UI_KEY_SK2);
    sk2_tap(UI_KEY_GREEN);
    screen();
    check("an empty box: nothing asked", !screen_has(text(TEXT_SMS_DELETE_QM)));

    // the outbox the same way
    sms_t sent1 = message(SMS_MODE_DMR, 1234, 91, true, "", "out one");
    sms_t sent2 = message(SMS_MODE_DMR, 1234, 92, true, "", "out two");
    fake_sms_add(SMS_OUTBOX, &sent1);
    fake_sms_add(SMS_OUTBOX, &sent2);
    tap(UI_KEY_RED); // the menu
    tap(UI_KEY_DOWN);
    tap(UI_KEY_GREEN); // the outbox
    tap(UI_KEY_DOWN);
    sk2_tap(UI_KEY_GREEN);
    press(UI_KEY_GREEN);
    release(UI_KEY_GREEN);
    check("the outbox: the selected one deleted", (sms_count(SMS_OUTBOX) == 1) &&
                                                  (strcmp(fake_sms_box(SMS_OUTBOX, 0)->text, "out two") == 0));
    check_int("the inbox left alone", sms_count(SMS_INBOX), 0);
}

// The boxes' rows: who, when (inbox) or how it went (outbox), the start of the text; unread counted on the menu
static void sms_rows(void)
{
    fake_sms_reset();
    sms_t named = message(SMS_MODE_DMR, 3021234, 1234, false, "", "from a known ID");
    sms_t number = message(SMS_MODE_DMR, 3029999, 1234, false, "", "from an unknown ID");
    sms_t m17 = message(SMS_MODE_M17, 0, 0, false, "", "an M17 one\nto all");
    named.time = fake_utc - 300;
    number.time = fake_utc - (3 * 3600);
    m17.time = fake_utc - 30;
    fake_sms_add(SMS_INBOX, &named);
    fake_sms_add(SMS_INBOX, &number);
    fake_sms_add(SMS_INBOX, &m17);
    sms_t tg = message(SMS_MODE_DMR, 1234, 91, true, "", "to a talk group");
    sms_t failed = message(SMS_MODE_DMR, 1234, 3021234, false, "", "failed");
    tg.status = SMS_DELIVERED;
    failed.status = SMS_FAILED;
    fake_sms_add(SMS_OUTBOX, &tg);
    fake_sms_add(SMS_OUTBOX, &failed);

    char value[32];
    sms_menu_entry.format(value, sizeof(value));
    check_str("the main menu's Messages: 3 unread", value, "3");
    sms_menu_entry.select();
    screen();
    snprintf(value, sizeof(value), "3 %s", text(TEXT_SMS_UNREAD));
    check_str("Inbox: 3 new", screen_value(text(TEXT_SMS_INBOX)), value);
    check_str("Outbox: 2", screen_value(text(TEXT_SMS_OUTBOX)), "2");
    tap(UI_KEY_GREEN);
    screen();
    check("the inbox: 1/3", screen_has("1/3"));
    check("an M17 one to all: All, half a minute ago <1m", same_row(text(TEXT_SMS_ALL), "<1m"));
    check("its text after M17 on one line", screen_has("M17  an M17 one to all"));
    check("an unknown ID by its number, 3 hours ago: 3h", same_row("3029999", "3h"));
    check("a known ID by its callsign and name, 5 minutes ago: 5m", same_row("VA3XYZ Jo", "5m"));
    check("newest first", (y_of(text(TEXT_SMS_ALL)) < y_of("3029999")) && (y_of("3029999") < y_of("VA3XYZ Jo")));

    tap(UI_KEY_GREEN); // read the newest
    tap(UI_KEY_RED);
    tap(UI_KEY_RED);
    screen();
    snprintf(value, sizeof(value), "2 %s", text(TEXT_SMS_UNREAD));
    check_str("one read: 2 new", screen_value(text(TEXT_SMS_INBOX)), value);

    tap(UI_KEY_DOWN);
    tap(UI_KEY_GREEN);
    screen();
    check("the outbox: a private one by the name of its ID, not sent", same_row("VA3XYZ Jo", text(TEXT_SMS_FAILED)));
    check("a talk group one: TG 91, delivered", same_row("TG 91", text(TEXT_SMS_DELIVERED)));

    fake_utc = DATETIME_VALID_MIN - 1; // a clock never set, though after the messages' times: no ages
    fake_sms_reset();
    named.time = fake_utc - 300;
    m17.time = fake_utc - 30;
    fake_sms_add(SMS_INBOX, &named);
    fake_sms_add(SMS_INBOX, &m17);
    tap(UI_KEY_RED);
    tap(UI_KEY_UP);
    tap(UI_KEY_GREEN);
    screen();
    check("no clock: no age", !screen_has("<1m") && !screen_has("5m"));
}

// Writing: to the channel's talk group or private call, # switching between them; a quick text inserted; sent
static void sms_compose(void)
{
    fake_sms_reset();
    fake_sms_preset("On my way");
    fake_sms_preset("QRT");
    fake_radio_on(CODEPLUG_MODE_DMR);
    fake_tx_target_id = 91;

    open_menu_row(2);
    screen();
    check_str("written to the channel's talk group", screen_value(text(TEXT_SMS_TO)), "TG 91");
    check("0 of 140 characters", screen_has("0/140"));
    tap(UI_KEY_GREEN);
    check_int("no text: nothing sent", fake_sms_sends, 0);
    check("no text: an error beep", beep == SOUND_ERROR);
    check("no text: no notice, still writing", ui_unit_notice_says() == TEXT_COUNT);

    tap(UI_KEY_HASH); // the text has the focus: the quick texts
    tap(UI_KEY_DOWN);
    tap(UI_KEY_GREEN);
    screen();
    check("QRT inserted: 3 of 140", screen_has("3/140"));
    tap(UI_KEY_UP); // the To row
    tap(UI_KEY_HASH);
    screen();
    char want[48];
    snprintf(want, sizeof(want), "%s 91", text(TEXT_PRIVATE_CALL));
    check_str("# on the To row: a private call", screen_value(text(TEXT_SMS_TO)), want);
    tap(UI_KEY_HASH);
    screen();
    check_str("# again: the talk group", screen_value(text(TEXT_SMS_TO)), "TG 91");
    int depth = ui_unit_depth();
    tap(UI_KEY_GREEN);
    check_int("sent", fake_sms_sends, 1);
    sent_check("the message", 0, 91, true, "", "QRT");
    check_int("the writing screen closed", ui_unit_depth(), depth - 1);
    check("sending", notice_says(TEXT_SMS_SENDING));
    fake_sms_finish(SMS_SENT);

    // a channel on a private call: to that radio
    fake_tx_target_id = ((uint32_t)TX_TARGET_PC_FLAG << 24) | 3021234;
    tap(UI_KEY_GREEN); // Write message again
    screen();
    snprintf(want, sizeof(want), "%s 3021234", text(TEXT_PRIVATE_CALL));
    check_str("the channel on a private call: to that radio", screen_value(text(TEXT_SMS_TO)), want);
    tap(UI_KEY_HASH);
    tap(UI_KEY_GREEN);
    tap(UI_KEY_GREEN);
    sent_check("a private one", 1, 3021234, false, "", "On my way");
    check("sending", notice_says(TEXT_SMS_SENDING));
    fake_sms_finish(SMS_DELIVERED);

    // M17: to all unless a callsign is typed
    fake_radio_on(CODEPLUG_MODE_M17);
    tap(UI_KEY_GREEN);
    screen();
    check_str("M17: to all", screen_value(text(TEXT_SMS_TO)), text(TEXT_SMS_ALL));
    tap(UI_KEY_DOWN);
    tap(UI_KEY_HASH);
    tap(UI_KEY_GREEN);
    tap(UI_KEY_GREEN);
    sent_check("an M17 one", 2, 0, false, "", "On my way");
    check("sending", notice_says(TEXT_SMS_SENDING));
    fake_sms_finish(SMS_SENT);

    // no DMR / M17 channel: refused by the store, the text kept
    fake_radio_on(CODEPLUG_MODE_FM);
    tap(UI_KEY_GREEN);
    tap(UI_KEY_DOWN);
    tap(UI_KEY_HASH);
    tap(UI_KEY_GREEN);
    depth = ui_unit_depth();
    tap(UI_KEY_GREEN);
    check("an FM channel: an error beep", beep == SOUND_ERROR);
    check("a DMR or M17 channel needed, it says", notice_says(TEXT_SMS_NO_CHANNEL));
    check_int("still writing", ui_unit_depth(), depth);
}

// A quick text from the messages' menu: a new message with it
static void sms_quick_text_menu(void)
{
    fake_sms_reset();
    fake_sms_preset("73");
    fake_radio_on(CODEPLUG_MODE_DMR);
    fake_tx_target_id = 9;
    open_menu_row(3);
    screen();
    check_str("the quick texts", screen_title(), text(TEXT_SMS_PRESETS));
    tap(UI_KEY_GREEN);
    screen();
    check("a new message with it: 2 characters", screen_has("2/140"));
    tap(UI_KEY_GREEN);
    sent_check("sent", 0, 9, true, "", "73");
}

// Typing stops at 140 characters (compose_handle(): the one too many taken out again, as sms.c sends no more);
// quick texts must stop there too, or the message can never be sent
static void sms_quick_text_too_long(void)
{
    fake_sms_reset();
    const char *sixty = "123456789 123456789 123456789 123456789 123456789 123456789 ";
    fake_sms_preset(sixty);
    fake_radio_on(CODEPLUG_MODE_DMR);
    fake_tx_target_id = 9;
    open_menu_row(2);
    for (int i = 0; i < 3; i++) {
        tap(UI_KEY_HASH);
        tap(UI_KEY_GREEN);
    }
    screen();
    int n = counted();
    check("three quick texts of 60: no more than 140 characters", (n >= 0) && (n <= SMS_CHARS));
    tap(UI_KEY_GREEN);
    check("what is written can be sent", (fake_sms_sends == 1) && fake_sms_sent[0].accepted &&
                                         (dmr_sms_units(fake_sms_sent[0].text) <= SMS_CHARS));
}

// The options' DMR format: Hytera, Motorola, DMR, round
static void sms_format_option(void)
{
    fake_sms_reset();
    char value[32];
    static const char *const names[] = {"Hytera", "Motorola", "DMR", "Hytera"};
    for (int i = 0; i < 4; i++) {
        sms_format_item.format(value, sizeof(value));
        check_str("the format", value, names[i]);
        sms_format_item.change(1, 0);
    }
    sms_format_item.change(-1, 0);
    sms_format_item.change(-1, 0);
    sms_format_item.format(value, sizeof(value));
    check_str("LEFT from Motorola, twice: DMR", value, "DMR");
}

// A new message's notice (sms.c: ui_notify_text(TEXT_SMS_NEW, who, UI_NOTICE_MAIL)): GREEN reads it, the newest;
// not while the keypad is locked
static void sms_notice_read(void)
{
    fake_sms_reset();
    sms_t old = message(SMS_MODE_DMR, 3020001, 1234, false, "", "older");
    sms_t new = message(SMS_MODE_DMR, 3021234, 1234, false, "", "just in");
    fake_sms_add(SMS_INBOX, &old);
    fake_sms_add(SMS_INBOX, &new);
    sms_screen_init();

    lock_screen_lock(true, false);
    ui_notify_text(TEXT_SMS_NEW, "VA3XYZ Jo", UI_NOTICE_MAIL, 8000);
    int depth = ui_unit_depth();
    tap(UI_KEY_GREEN);
    check_int("keypad locked: GREEN opens nothing", ui_unit_depth(), depth);
    check_int("keypad locked: still unread", sms_unread(), 2);
    lock_screen_unlock();

    ui_notify_text(TEXT_SMS_NEW, "VA3XYZ Jo", UI_NOTICE_MAIL, 8000);
    tap(UI_KEY_GREEN);
    screen();
    check_int("GREEN on the notice: reading", ui_unit_depth(), depth + 1);
    check_str("the newest, by its sender", screen_title(), "VA3XYZ Jo");
    check("its text", screen_has("just in"));
    check_int("marked read", sms_unread(), 1);
    check("the inbox newest one read, the other not", (fake_sms_box(SMS_INBOX, 0)->unread == 0) &&
                                                      (fake_sms_box(SMS_INBOX, 1)->unread == SMS_UNREAD));
    tap(UI_KEY_RED);
    check_int("Back: where it was", ui_unit_depth(), depth);
}

// DOWN on the list on top until its row named label is selected
static bool list_go(text_id_t label)
{
    char described[256];

    for (int i = 0; i < 32; i++) {
        if (ui_list_describe(described, sizeof(described)) &&
            (strcmp(described_field(described, "row"), text(label)) == 0)) {
            return true;
        }
        tap(UI_KEY_DOWN);
    }
    return false;
}

// A settings list with a change not confirmed (OK / Cancel), the notice's Read over it, then home from the reader
// (the right key held): the change goes, as Cancel; the next list asks OK / Cancel again, and the power off puts
// back nothing confirmed since
static void sms_read_over_edited_list(void)
{
    fake_sms_reset();
    sms_t new = message(SMS_MODE_DMR, 3021234, 1234, false, "", "just in");
    fake_sms_add(SMS_INBOX, &new);
    sms_screen_init();
    config_snapshot_init();
    settings.mic_gain_dmr = 16;
    settings.keypad_timer_long = 10;

    ui_push(&list_screen, (void *)&sound_options);
    check("the sound options: DMR mic gain", list_go(TEXT_DMR_MIC_GAIN));
    tap(UI_KEY_RIGHT);
    check("a change not confirmed", settings.mic_gain_dmr != 16);
    ui_notify_text(TEXT_SMS_NEW, "VA3XYZ Jo", UI_NOTICE_MAIL, 8000);
    tap(UI_KEY_GREEN);
    screen();
    check_str("Read: the reader over the list", screen_title(), "VA3XYZ Jo");
    hold(UI_KEY_RED);
    check("the right key held: home", ui_top_screen() == &fake_home);
    check_int("home: the change not confirmed put back, as Cancel", settings.mic_gain_dmr, 16);

    ui_push(&list_screen, (void *)&general_options);
    check("the general options: key long", list_go(TEXT_KEY_LONG));
    tap(UI_KEY_RIGHT);
    screen();
    check_str("the next list's change: OK asked", soft_left(), text(TEXT_UI_OK));
    tap(UI_KEY_GREEN);
    check("OK: home", ui_top_screen() == &fake_home);
    int changed = settings.keypad_timer_long;
    check("OK: key long changed", changed != 10);
    fw_power_off();
    check_int("power off: key long as confirmed", settings.keypad_timer_long, changed);
    check_int("power off: DMR mic gain as before", settings.mic_gain_dmr, 16);
}

const scenario_t sms_scenarios[] = {
    {"sms_notice_read", sms_notice_read},
    {"sms_read_over_edited_list", sms_read_over_edited_list},
    {"sms_resend_own_mode", sms_resend_own_mode},
    {"sms_resend_refused_why", sms_resend_refused_why},
    {"sms_send_refused_why", sms_send_refused_why},
    {"sms_reply_own_mode", sms_reply_own_mode},
    {"sms_delete", sms_delete_keys},
    {"sms_rows", sms_rows},
    {"sms_compose", sms_compose},
    {"sms_quick_text_menu", sms_quick_text_menu},
    {"sms_quick_text_too_long", sms_quick_text_too_long},
    {"sms_format_option", sms_format_option},
    {NULL, NULL},
};
