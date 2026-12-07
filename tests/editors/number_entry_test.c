// The number entry (src/app/number_entry.c; docs/manual.en.md "Entering a talk group / private call"): # cycles TG,
// PC, all call, contact; UP / DOWN add / subtract 1; the menu key takes it (on its release). The own DMR ID, the own
// NXDN ID, the APRS gateway, the YSF DG-ID and room, and the FM DTMF code are entries of their own.
// The fixture's contacts: 1 TG 91 "World", 2 TG 3100 "USA", 3 PC 1234567 "Bob" (TS2 override); own ID 2345678.
#include "harness.h"
#include "widgets.h"
#include "lock_screen.h"
#include "number_entry.h"

#define DIGITS_Y (HEADER_LINE_Y + 16) // number_entry.c DIGITS_Y (FIELD_Y + 10): where the digits are drawn
#define OWN_ID   0x00E8 // codeplug.c ADDR_USER_DMRID

static void open_entry(void *arg)
{
    ui_push(&number_entry_screen, arg);
    flash_snapshot();
    fw_writes = 0;
}

static bool on_entry(void)
{
    return ui_top_screen() == &number_entry_screen;
}

static void ok(void)
{
    press(UI_KEY_GREEN);
    release(UI_KEY_GREEN);
}

// The digits as drawn, left to right (unlit zeros included: the entry's whole width)
static const char *digits(void)
{
    static char out[32];
    int n = 0;

    screen();
    for (int i = 0; (i < shown_count) && (n < (int)sizeof(out) - 1); i++) {
        if (shown[i].y == DIGITS_Y) {
            n += snprintf(&out[n], sizeof(out) - (size_t)n, "%s", shown[i].text);
        }
    }
    out[n] = '\0';
    return out;
}

static void talk_group(void)
{
    open_entry(NUMBER_ENTRY_TX_TARGET);
    screen();
    check("TG entry", screen_has(text(TEXT_TG_ENTRY)));
    check("# changes the type", screen_has(text(TEXT_UI_HASH_TYPE)));
    check_str("OK", soft_left(), text(TEXT_UI_OK));
    check_str("Back", soft_right(), text(TEXT_UI_BACK));
    type("91");
    check_str("typed 91", digits(), "91000000");
    check("the contact of TG 91 shown", screen_has("World") && screen_has("TG 91"));
    ok();
    check("taken: home", !on_entry() && (ui_unit_depth() == 1));
    check("taken: the ack beep", beep == SOUND_ACK);
    check("TG 91 the transmit target", (fake_tx_sets == 1) && (fake_tx_id == 91) && !fake_tx_private);
    check_int("no timeslot of its own", fake_tx_timeslot, 0);
    check_int("the codeplug not written", fw_writes, 0);

    open_entry(NUMBER_ENTRY_TX_TARGET); // a TG no contact has: no name
    type("777");
    screen();
    check("TG 777: no contact line", !screen_has("TG 777"));
    ok();
    check("TG 777 taken", fake_tx_id == 777);
}

static void private_call(void)
{
    open_entry(NUMBER_ENTRY_TX_TARGET);
    tap(UI_KEY_HASH);
    screen();
    check("PC entry", screen_has(text(TEXT_PC_ENTRY)));
    type("1234567");
    screen();
    check("the contact of PC 1234567 shown", screen_has("Bob") && screen_has("PC 1234567"));
    ok();
    check("PC 1234567 the transmit target", (fake_tx_id == 1234567) && fake_tx_private);
}

static void all_call(void)
{
    open_entry(NUMBER_ENTRY_TX_TARGET);
    tap(UI_KEY_HASH);
    tap(UI_KEY_HASH);
    screen();
    check("all call", screen_has(text(TEXT_ALL_CALL)));
    check_str("all call: 16777215, nothing to type", digits(), "16777215");
    type("5");
    tap(UI_KEY_UP);
    tap(UI_KEY_LEFT);
    check_str("all call: typing, UP and LEFT change nothing", digits(), "16777215");
    ok();
    check("the all call the transmit target", (fake_tx_id == 16777215) && !fake_tx_private);
}

static void contact_pick(void)
{
    open_entry(NUMBER_ENTRY_TX_TARGET);
    type("###");
    screen();
    check_str("the contact list", screen_title(), text(TEXT_UI_SELECT_CONTACT));
    check("position 1/3", screen_has("1/3"));
    check_str("a talk group's number", screen_value("World"), "TG 91");
    check_str("a private call", screen_value("Bob"), text(TEXT_PC));
    tap(UI_KEY_UP);
    check("UP on the first: the last", (screen(), screen_has("3/3")));
    tap(UI_KEY_DOWN);
    check("DOWN on the last: the first", (screen(), screen_has("1/3")));
    check("the first again: its beep", beep == SOUND_KEY_FIRST_ITEM);
    rotary(2);
    check("the knob: two on", (screen(), screen_has("3/3")));
    type("5"); // nothing typed in the list
    ok();
    check("Bob taken: home", ui_unit_depth() == 1);
    check("Bob the transmit target", (fake_tx_id == 1234567) && fake_tx_private);
    check_int("Bob's timeslot override", fake_tx_timeslot, 2);

    open_entry(NUMBER_ENTRY_TX_TARGET);
    type("####");
    screen();
    check("# after the contacts: TG again", screen_has(text(TEXT_TG_ENTRY)));
}

static void no_contacts(void)
{
    for (int i = 1; i <= 3; i++) {
        codeplug_delete_contact(i);
    }
    open_entry(NUMBER_ENTRY_TX_TARGET);
    type("###");
    screen();
    check("no contacts: # skips the list", screen_has(text(TEXT_TG_ENTRY)));
}

static void limits(void)
{
    open_entry(NUMBER_ENTRY_TX_TARGET);
    type("0");
    check_str("no leading 0", digits(), "00000000");
    type("123456789");
    check_str("8 digits at most", digits(), "12345678");
    tap(UI_KEY_LEFT);
    repeat(UI_KEY_LEFT);
    check_str("LEFT deletes, held too", digits(), "12345600");
    type("99");
    tap(UI_KEY_UP);
    check_str("UP: + 1", digits(), "12345700");
    tap(UI_KEY_DOWN);
    tap(UI_KEY_DOWN);
    check_str("DOWN: - 1", digits(), "12345698");
    for (int i = 0; i < 8; i++) {
        tap(UI_KEY_LEFT);
    }
    type("16777216");
    ok();
    check("16777216 refused: the error beep", beep == SOUND_ERROR);
    check("refused: still on the entry", on_entry());
    check_int("refused: nothing set", fake_tx_sets, 0);
    tap(UI_KEY_DOWN);
    ok();
    check("16777215 taken", (fake_tx_sets == 1) && (fake_tx_id == 16777215));

    open_entry(NUMBER_ENTRY_TX_TARGET);
    ok(); // nothing typed: 0
    check("nothing typed: refused", (beep == SOUND_ERROR) && on_entry() && (fake_tx_sets == 1));
    tap(UI_KEY_UP);
    check_str("UP with nothing typed: nothing", digits(), "00000000");
    type("1");
    tap(UI_KEY_DOWN);
    check_str("DOWN stops at 1", digits(), "10000000");
    type("6777215");
    tap(UI_KEY_UP);
    check_str("UP stops at 16777215", digits(), "16777215");
    rotary(-2);
    check_str("the knob: - 2", digits(), "16777213");
    release(UI_KEY_GREEN); // a release without its press (the press went to the screen before): nothing
    check("a lone release takes nothing", on_entry() && (fake_tx_sets == 1));
    release(UI_KEY_RED);
    check("a lone right key release: nothing", on_entry());
    tap(UI_KEY_RED);
    check("the right key: back", !on_entry());
    check_int("back: nothing set", fake_tx_sets, 1);
}

static void own_id(void)
{
    ui_push(&fake_home, NULL); // the general options under it
    open_entry(NUMBER_ENTRY_OWN_ID);
    screen();
    check("own ID: its label", screen_has(text(TEXT_USER_DMR_ID)));
    check_str("own ID: the one now", digits(), "23456780");
    char now[48];
    snprintf(now, sizeof(now), "%s: 2345678", text(TEXT_UI_NOW));
    check("own ID: the one now under it", screen_has(now));
    check("own ID: no # hint", !screen_has(text(TEXT_UI_HASH_TYPE)));
    tap(UI_KEY_HASH);
    check("own ID: # changes nothing", (screen(), screen_has(text(TEXT_USER_DMR_ID))));
    for (int i = 0; i < 7; i++) {
        tap(UI_KEY_LEFT);
    }
    type("3101234");
    ok();
    check("own ID: back to the options", !on_entry() && (ui_unit_depth() == 2));
    check_int("own ID: written", (long)codeplug_get_dmr_id(), 3101234);
    check("own ID: only its 4 octets", flash_changed_only(OWN_ID, 4, NULL));
    check_int("own ID: the DMR engine told", fake_own_id, 3101234);
    check_int("own ID: no transmit target", fake_tx_sets, 0);

    open_entry(NUMBER_ENTRY_OWN_ID);
    for (int i = 0; i < 7; i++) {
        tap(UI_KEY_LEFT);
    }
    ok();
    check("own ID 0: refused", on_entry() && (beep == SOUND_ERROR));
    check_int("own ID 0: nothing written", fw_writes, 0);
}

static void nxdn_id(void)
{
    fake_nxdn_id = 650;
    open_entry(NUMBER_ENTRY_NXDN_ID);
    screen();
    check("NXDN ID: its label", screen_has(text(TEXT_NXDN_ID)));
    check_str("NXDN ID: the one now", digits(), "65000000");
    for (int i = 0; i < 3; i++) {
        tap(UI_KEY_LEFT);
    }
    type("65536");
    ok();
    check("65536 refused (over 65535)", on_entry() && (beep == SOUND_ERROR) && (fake_nxdn_sets == 0));
    tap(UI_KEY_DOWN);
    ok();
    check("65535 taken", !on_entry() && (fake_nxdn_id == 65535));

    open_entry(NUMBER_ENTRY_NXDN_ID);
    for (int i = 0; i < 5; i++) {
        tap(UI_KEY_LEFT);
    }
    ok();
    check("0: not set, taken", !on_entry() && (fake_nxdn_sets == 2) && (fake_nxdn_id == 0));
}

static void aprs_gateway(void)
{
    open_entry(NUMBER_ENTRY_APRS_GATEWAY);
    screen();
    check("gateway: its label", screen_has(text(TEXT_APRS_GATEWAY)));
    check_str("gateway: the one now", digits(), "22299900");
    for (int i = 0; i < 6; i++) {
        tap(UI_KEY_LEFT);
    }
    ok();
    check("gateway 0 refused", on_entry() && (fake_gateway_sets == 0));
    type("16777216");
    ok();
    check("gateway over 24 bits refused", on_entry() && (fake_gateway_sets == 0));
    tap(UI_KEY_DOWN);
    ok();
    check("gateway 16777215 taken", !on_entry() && (fake_gateway == 16777215));
}

static void dtmf(void)
{
    open_entry(NUMBER_ENTRY_DTMF);
    screen();
    check("DTMF entry", screen_has(text(TEXT_DTMF_ENTRY)));
    ok();
    check("nothing typed: refused", on_entry() && (beep == SOUND_ERROR) && (fake_dtmf_sends == 0));
    type("12*#0");
    tap(UI_KEY_LEFT);
    check("typed 12*#, LEFT deleted the 0", (screen(), screen_has("12*#")));
    tap(UI_KEY_UP); // nothing
    ok();
    check("sent: back", !on_entry());
    check_int("sent once", fake_dtmf_sends, 1);
    check("the code: 1 2 * #, 0xFF after", (fake_dtmf[0] == 1) && (fake_dtmf[1] == 2) && (fake_dtmf[2] == 14) &&
                                             (fake_dtmf[3] == 15) && (fake_dtmf[4] == 0xFF) &&
                                             (fake_dtmf[15] == 0xFF));

    open_entry(NUMBER_ENTRY_DTMF);
    type("12345678901234567890");
    screen();
    check("16 at most", screen_has("1234567890123456"));
    fake_dtmf_ok = false;
    ok();
    check("not sent: the error sound", fake_sound == SOUND_ERROR);
    check_int("16 sent", fake_dtmf[15], 6);

    open_entry(NUMBER_ENTRY_DTMF);
    type("5");
    tap(UI_KEY_RED);
    check("back: not sent", !on_entry() && (fake_dtmf_sends == 2));
}

static int dgid_set;
static void set_dgid(uint8_t dgid) { dgid_set = dgid; }

static void dgid(void)
{
    dgid_set = -1;
    number_entry_open_dgid(12, set_dgid);
    screen();
    check("DG-ID entry", screen_has("DG-ID"));
    check_str("the one now", digits(), "12");
    char now[48];
    snprintf(now, sizeof(now), "%s: 12   (0 - 99)", text(TEXT_UI_NOW));
    check("now and the range", screen_has(now) && screen_has(text(TEXT_UI_UP_DOWN_STEP)));
    type("5");
    check_str("the first digit replaces it", digits(), "50");
    type("78");
    check_str("2 digits at most", digits(), "57");
    ok();
    check("57 taken", !on_entry() && (dgid_set == 57));

    number_entry_open_dgid(150, set_dgid); // out of range: 0
    check_str("out of range shown as 0", digits(), "00");
    type("0");
    type("8");
    check_str("a lone 0 replaced", digits(), "80");
    tap(UI_KEY_DOWN);
    check_str("DOWN: 7", digits(), "70");
    tap(UI_KEY_LEFT);
    ok();
    check("nothing left: refused", on_entry() && (beep == SOUND_ERROR));
    tap(UI_KEY_DOWN);
    check_str("DOWN stops at 0", digits(), "00");
    for (int i = 0; i < 120; i++) {
        repeat(UI_KEY_UP);
    }
    check_str("UP stops at 99", digits(), "99");
    tap(UI_KEY_HASH);
    check("# changes nothing", screen_has("DG-ID"));
    ok();
    check("99 taken", !on_entry() && (dgid_set == 99));

    number_entry_open_dgid(3, NULL); // nothing to give it to
    ok();
    check("no setter: refused", on_entry() && (beep == SOUND_ERROR));
}

static void ysf_room(void)
{
    open_entry(NUMBER_ENTRY_YSF_ROOM);
    screen();
    check("room: # already there", screen_has("#"));
    check("room: the hint", screen_has("YSF: # + 5 digits -> hotspot room"));
    tap(UI_KEY_LEFT);
    check("LEFT keeps the #", (screen(), screen_has("#")));
    type("123");
    ok();
    check("too short: refused", on_entry() && (beep == SOUND_ERROR) && (fake_ysf_sends == 0));
    type("4567");
    tap(UI_KEY_LEFT);
    type("5");
    screen();
    check("# and 5 digits at most", screen_has("#12345"));
    tap(UI_KEY_STAR); // only digits
    ok();
    check("sent: back", !on_entry());
    check("no key beep while it is sent", beep == NULL);
    check("the room command: # 1 2 3 4 5", (fake_ysf_code[0] == 15) && (fake_ysf_code[1] == 1) &&
                                               (fake_ysf_code[5] == 5) && (fake_ysf_code[6] == 0xFF));
    text_id_t line1;
    const char *line2 = NULL;
    screen();
    check("the notice: sent", ui_unit_notice(&line1, &line2) && line2 && (strcmp(line2, "YSF room sent") == 0));
    tap(UI_KEY_DOWN); // closes the notice

    fake_ysf_ok = false;
    open_entry(NUMBER_ENTRY_YSF_ROOM);
    type("54321");
    ok();
    screen();
    check("busy: the notice", ui_unit_notice(&line1, &line2) && line2 && (strcmp(line2, "YSF busy") == 0));
}

// The PTT locked (main menu, #): the YSF room command (DTMF data) is not sent, the lock notice instead
static void ysf_room_ptt_locked(void)
{
    text_id_t line1 = TEXT_COUNT;
    const char *line2;

    lock_screen_lock(false, true);
    rotary(1); // its notice taken and closed
    open_entry(NUMBER_ENTRY_YSF_ROOM);
    type("12345");
    ok();
    check("PTT locked: back", !on_entry());
    check_int("PTT locked: the room command not sent", fake_ysf_sends, 0);
    check("PTT locked: the lock notice", ui_unit_notice(&line1, &line2) && (line1 == TEXT_LOCKED) &&
                                             (ui_unit_notice_says() == TEXT_PTT));
}

// The knob steps a number as UP / DOWN do, never the all call or a code (audit C-28): one click left the all call a
// group call to TG 16777214, and a DTMF code or YSF room command the number strtoul() read from it, plus one
static void knob_codes(void)
{
    open_entry(NUMBER_ENTRY_TX_TARGET);
    tap(UI_KEY_HASH);
    tap(UI_KEY_HASH);
    rotary(-1);
    check_str("all call: the knob changes nothing", digits(), "16777215");
    ok();
    check("all call: still the all call", (fake_tx_id == 16777215) && !fake_tx_private);

    open_entry(NUMBER_ENTRY_DTMF);
    type("12*3");
    rotary(1);
    check("DTMF: the knob changes nothing", (screen(), screen_has("12*3")));
    ok();
    check("DTMF: the code sent as typed", (fake_dtmf_sends == 1) && (fake_dtmf[0] == 1) && (fake_dtmf[1] == 2) &&
                                              (fake_dtmf[2] == 14) && (fake_dtmf[3] == 3) && (fake_dtmf[4] == 0xFF));

    open_entry(NUMBER_ENTRY_YSF_ROOM);
    type("12345");
    rotary(1);
    check("YSF room: the knob changes nothing", (screen(), screen_has("#12345")));
    tap(UI_KEY_RED);
    check_int("YSF room: back, not sent", fake_ysf_sends, 0);
}

const scenario_t number_entry_scenarios[] = {
    {"ne_tg", talk_group},
    {"ne_pc", private_call},
    {"ne_all", all_call},
    {"ne_contact", contact_pick},
    {"ne_no_contacts", no_contacts},
    {"ne_limits", limits},
    {"ne_own_id", own_id},
    {"ne_nxdn_id", nxdn_id},
    {"ne_gateway", aprs_gateway},
    {"ne_dtmf", dtmf},
    {"ne_dgid", dgid},
    {"ne_ysf_room", ysf_room},
    {"ne_ysf_room_ptt_locked", ysf_room_ptt_locked},
    {"ne_knob_codes", knob_codes},
    {NULL, NULL},
};
