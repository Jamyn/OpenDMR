// The contacts (src/app/contacts.c; docs/manual.en.md "Contact list", "Main menu -> Contacts"): one call type at a
// time (# changes it), the menu key opens Select TX / Edit / Delete (deleting asks first, a talk group in an RX group
// list can't be deleted); the quick list selects at once; the details edit name, number, type and timeslot, the menu
// key saves into the codeplug. The fixture: 1 TG 91 "World", 2 TG 3100 "USA" (in RX group list 1), 3 PC 1234567
// "Bob" (TS2 override); DTMF contacts "Gate" 12*#, "Node" 4567.
#include "harness.h"
#include "contacts.h"
#include "list_screen.h"
#include "message_box.h"

#define CONTACT_RECORD(i) (0x20000u + 0x87620u + ((uint32_t)(i) - 1u) * 24u) // codeplug.c ADDR_CONTACTS

static void open_item(int item)
{
    ui_list_open_item(&contacts_menu.items[item]);
    flash_snapshot();
    flash_stub_writes = 0;
}

static bool on(const ui_screen_t *s)
{
    return ui_top_screen() == s;
}

static codeplug_contact_t read_contact(int index)
{
    codeplug_contact_t c;

    codeplug_get_contact(index, &c);
    return c;
}

static void down(int n)
{
    for (int i = 0; i < n; i++) {
        tap(UI_KEY_DOWN);
    }
}

static void list_shown(void)
{
    check_int("the menu: 3 items", contacts_menu.count, 3);
    open_item(0);
    screen();
    check_str("group calls first", screen_title(), text(TEXT_GROUP_CALL));
    check("1/2", screen_has("1/2"));
    check("World and USA", screen_has("World") && screen_has("USA") && !screen_has("Bob"));
    check_str("Select", soft_left(), text(TEXT_UI_SELECT));
    check_str("Back", soft_right(), text(TEXT_UI_BACK));
    tap(UI_KEY_UP);
    check("UP on the first: the last", (screen(), screen_has("2/2")));
    tap(UI_KEY_DOWN);
    check("DOWN on the last: the first", (screen(), screen_has("1/2")));
    tap(UI_KEY_HASH);
    screen();
    check_str("# private calls", screen_title(), text(TEXT_PRIVATE_CALL));
    check("Bob only", screen_has("Bob") && !screen_has("World"));
    tap(UI_KEY_HASH);
    screen();
    check_str("# all calls", screen_title(), text(TEXT_ALL_CALL));
    check("no all call contact: list empty", screen_has(text(TEXT_LIST_EMPTY)));
    tap(UI_KEY_DOWN);
    press(UI_KEY_GREEN);
    check("empty: the menu key opens nothing", on(&contact_list_screen));
    tap(UI_KEY_HASH);
    check_str("# group calls again", (screen(), screen_title()), text(TEXT_GROUP_CALL));
    tap(UI_KEY_RED);
    check("back", !on(&contact_list_screen));
    check_int("looking writes nothing", flash_stub_writes, 0);
}

static void select_tx(void)
{
    open_item(0);
    tap(UI_KEY_DOWN); // USA
    press(UI_KEY_GREEN);
    screen();
    check_str("the actions of USA", screen_title(), "USA");
    check("the three actions", screen_has(text(TEXT_SELECT_TX)) && screen_has(text(TEXT_EDIT_CONTACT)) &&
                                   screen_has(text(TEXT_DELETE_CONTACT)));
    tap(UI_KEY_UP);
    tap(UI_KEY_DOWN); // Select TX again (wraps)
    press(UI_KEY_GREEN);
    check("selected: home", ui_unit_depth() == 1);
    check("TG 3100 the transmit target", (fake_tx_id == 3100) && !fake_tx_private);
    check_int("no timeslot override", fake_tx_timeslot, 0);

    open_item(0);
    tap(UI_KEY_HASH); // Bob
    press(UI_KEY_GREEN);
    press(UI_KEY_GREEN);
    check("Bob the transmit target", (fake_tx_id == 1234567) && fake_tx_private);
    check_int("Bob's TS2", fake_tx_timeslot, 2);
    check_int("selecting writes no contact", flash_stub_writes, 0);
}

static void delete_contact(void)
{
    open_item(0);
    press(UI_KEY_GREEN); // World
    down(2);
    press(UI_KEY_GREEN); // Delete
    screen();
    check_str("asks: the contact's name", screen_title(), "World");
    check("asks: delete?", screen_has(text(TEXT_DELETE_CONTACT_QM)));
    check_str("asks: Yes", soft_left(), text(TEXT_YES));
    press(UI_KEY_RED);
    release(UI_KEY_RED); // No
    check("no: back in the list", on(&contact_list_screen));
    check_int("no: nothing written", flash_stub_writes, 0);

    press(UI_KEY_GREEN);
    down(2);
    press(UI_KEY_GREEN);
    press(UI_KEY_GREEN); // yes
    screen();
    check("deleted: the result", screen_has(text(TEXT_CONTACT_DELETED)));
    check("deleted: only contact 1's octets", flash_changed_only(CONTACT_RECORD(1), 24, NULL));
    check_int("deleted: one group call left", codeplug_contact_count(CODEPLUG_CALL_GROUP), 1);
    check("deleted: free again", (uint8_t)read_contact(1).name[0] == 0xFF);
    timer(); // the result closes by itself
    check("then the list", on(&contact_list_screen));
    screen();
    check("the list without World", screen_has("USA") && !screen_has("World") && screen_has("1/1"));

    tap(UI_KEY_DOWN); // USA, in the RX group list: refused
    press(UI_KEY_GREEN);
    down(2);
    flash_snapshot();
    press(UI_KEY_GREEN);
    screen();
    check("used: refused", screen_has(text(TEXT_CONTACT_USED)) && screen_has(text(TEXT_IN_TG_LIST)));
    check_int("used: nothing written", flash_stub_writes, 1);
    check("used: the codeplug as before", flash_changed_only(0, 0, NULL));
    tap(UI_KEY_RED);
    check("used: back in the list", on(&contact_list_screen));
    check_int("USA kept", codeplug_contact_count(CODEPLUG_CALL_GROUP), 1);
}

static void delete_clamps(void)
{
    open_item(0);
    tap(UI_KEY_DOWN); // the last: USA ... deleted from elsewhere while its actions show
    press(UI_KEY_GREEN);
    codeplug_delete_contact(2);
    tap(UI_KEY_RED); // back: the selection past the end goes to the first
    screen();
    check("back after a delete: the first selected", screen_has("1/1"));
}

static void quick_lists(void)
{
    contacts_open_quick_list(false);
    tap(UI_KEY_DOWN);
    press(UI_KEY_GREEN);
    check("quick list: selected at once, home", ui_unit_depth() == 1);
    check("quick list: TG 3100", fake_tx_id == 3100);

    contacts_open_quick_list(true);
    screen();
    check_str("DTMF quick list", screen_title(), "DTMF");
    check("Gate and Node", screen_has("Gate") && screen_has("Node"));
    tap(UI_KEY_HASH);
    check_str("DTMF: # changes nothing", (screen(), screen_title()), "DTMF");
    press(UI_KEY_GREEN);
    check("DTMF: the code sent", (fake_dtmf_sends == 1) && (fake_dtmf[0] == 1) && (fake_dtmf[1] == 2) &&
                                     (fake_dtmf[2] == 14) && (fake_dtmf[3] == 15) && (fake_dtmf[4] == 0xFF));
    fake_dtmf_ok = false;
    tap(UI_KEY_DOWN);
    press(UI_KEY_GREEN);
    release(UI_KEY_GREEN);
    check("DTMF refused: the error beep", beep == SOUND_ERROR);
    check("DTMF: Node's code", (fake_dtmf[0] == 4) && (fake_dtmf[3] == 7));
}

static void dtmf_list(void)
{
    open_item(1);
    screen();
    check_str("DTMF contacts", screen_title(), "DTMF");
    press(UI_KEY_GREEN);
    screen();
    check("DTMF: select TX only", screen_has(text(TEXT_SELECT_TX)) && !screen_has(text(TEXT_EDIT_CONTACT)));
    tap(UI_KEY_DOWN); // one action: stays
    press(UI_KEY_GREEN);
    check("DTMF: sent", (fake_dtmf_sends == 1) && (fake_dtmf[0] == 1));
    sk2_tap(UI_KEY_5);
    check_int("DTMF: no quick key", fake_quick_key_contact, 0);
}

static void quick_key(void)
{
    open_item(0);
    tap(UI_KEY_DOWN);
    sk2_tap(UI_KEY_5); // SK2 + digit: a quick key to it
    check_int("the quick key to USA", fake_quick_key_contact, 2);
}

static void new_contact(void)
{
    open_item(2);
    screen();
    check_str("new contact", screen_title(), text(TEXT_NEW_CONTACT));
    check_str("no name yet", screen_value(text(TEXT_NAME)), "");
    check_str("no number yet", screen_value(text(TEXT_UI_NUMBER)), "TG None");
    check_str("group", screen_value(text(TEXT_TYPE)), text(TEXT_GROUP));
    check_str("no timeslot override", screen_value(text(TEXT_TIMESLOT)), text(TEXT_NONE));
    check_str("Save", soft_left(), text(TEXT_UI_SAVE));
    press(UI_KEY_GREEN);
    check("no number: nothing saved", on(&contact_details_screen) && (flash_stub_writes == 0));
    tap(UI_KEY_DOWN);
    type("99901");
    tap(UI_KEY_LEFT);
    check_str("the number typed", (screen(), screen_value(text(TEXT_UI_NUMBER))), "TG 9990");
    tap(UI_KEY_DOWN);
    tap(UI_KEY_RIGHT);
    check_str("private", (screen(), screen_value(text(TEXT_TYPE))), text(TEXT_PRIVATE));
    check_str("PC", screen_value(text(TEXT_UI_NUMBER)), "PC 9990");
    tap(UI_KEY_DOWN);
    tap(UI_KEY_RIGHT);
    tap(UI_KEY_RIGHT);
    tap(UI_KEY_RIGHT);
    check_str("timeslot stops at 2", (screen(), screen_value(text(TEXT_TIMESLOT))), "2");
    rotary(-1);
    check_str("the knob: timeslot 1", (screen(), screen_value(text(TEXT_TIMESLOT))), "1");
    press(UI_KEY_GREEN);
    screen();
    check("saved: the result", screen_has(text(TEXT_CONTACT_SAVED)));
    check_str("saved: named after its number", screen_title(), "PC 9990");
    check("saved: only contact 4's octets", flash_changed_only(CONTACT_RECORD(4), 24, NULL));
    codeplug_contact_t c = read_contact(4);
    check("saved: PC 9990 on TS1", (c.id == 9990) && (c.call_type == CODEPLUG_CALL_PRIVATE) &&
                                       (codeplug_contact_timeslot(&c) == 1));
    check("saved: the name", memcmp(c.name, "PC 9990", 7) == 0);
    timer();
    check("then back", !on(&contact_details_screen) && !on(&message_box_screen));

    open_item(2); // a name, the all call
    tap(UI_KEY_2);
    timer();
    tap(UI_KEY_DOWN);
    tap(UI_KEY_DOWN);
    tap(UI_KEY_RIGHT);
    tap(UI_KEY_RIGHT);
    tap(UI_KEY_RIGHT);
    screen();
    check_str("all call: stops there", screen_value(text(TEXT_TYPE)), text(TEXT_ALL));
    check_str("all call: its number", screen_value(text(TEXT_UI_NUMBER)), "All 16777215");
    tap(UI_KEY_UP);
    type("5"); // the all call's number is not typed
    tap(UI_KEY_DOWN);
    tap(UI_KEY_LEFT);
    tap(UI_KEY_LEFT);
    tap(UI_KEY_LEFT);
    check_str("type stops at group", (screen(), screen_value(text(TEXT_TYPE))), text(TEXT_GROUP));
    tap(UI_KEY_RIGHT);
    tap(UI_KEY_RIGHT);
    press(UI_KEY_GREEN);
    c = read_contact(5);
    check("saved: the all call with its name", (c.id == 16777215) && (c.call_type == CODEPLUG_CALL_ALL) &&
                                                   (c.name[0] == 'a') && ((uint8_t)c.name[1] == 0xFF));
    tap(UI_KEY_GREEN); // the result closed with a key
    check("closed with the menu key", !on(&message_box_screen));
}

static void duplicate(void)
{
    open_item(2);
    tap(UI_KEY_DOWN);
    type("91"); // TG 91 without override: World is that
    press(UI_KEY_GREEN);
    screen();
    check("duplicate: said", screen_has(text(TEXT_DUPLICATE)));
    check_int("duplicate: nothing written", flash_stub_writes, 0);
    timer();
    check("duplicate: back to the details to change it", on(&contact_details_screen));
    tap(UI_KEY_DOWN);
    tap(UI_KEY_DOWN);
    tap(UI_KEY_RIGHT); // TS1 override: another contact
    press(UI_KEY_GREEN);
    screen();
    check("TS1 override: saved", screen_has(text(TEXT_CONTACT_SAVED)));
    check_int("TS1 override: written", flash_stub_writes, 1);
}

static void edit_contact(void)
{
    open_item(0);
    press(UI_KEY_GREEN); // World
    tap(UI_KEY_DOWN);
    press(UI_KEY_GREEN); // Edit
    screen();
    check_str("edit: the title", screen_title(), text(TEXT_EDIT_CONTACT));
    check_str("edit: the name", screen_value(text(TEXT_NAME)), "World");
    check_str("edit: the number", screen_value(text(TEXT_UI_NUMBER)), "TG 91");
    tap(UI_KEY_DOWN);
    tap(UI_KEY_LEFT);
    type("2");
    press(UI_KEY_GREEN);
    check("edit: only contact 1's octets", flash_changed_only(CONTACT_RECORD(1), 24, NULL));
    codeplug_contact_t c = read_contact(1);
    check("edit: TG 92, the name kept", (c.id == 92) && (memcmp(c.name, "World", 5) == 0));
    timer();
    check("edit: back in the list", on(&contact_list_screen));
}

static void full_list(void)
{
    for (int i = 4; i <= CODEPLUG_CONTACTS_MAX; i++) {
        put_contact(i, "TG", (uint32_t)(10000 + i), CODEPLUG_CALL_GROUP, CODEPLUG_CONTACT_NO_TS_OVERRIDE);
    }
    open_item(2);
    screen();
    check("full: said", screen_has(text(TEXT_LIST_FULL)));
    check_str("full: OK only", soft_left(), text(TEXT_UI_OK));
    tap(UI_KEY_DOWN);
    press(UI_KEY_GREEN);
    check("full: OK goes back", !on(&contact_details_screen));
    check_int("full: nothing written", flash_stub_writes, 0);

    ui_push(&contact_details_screen, (void *)(uintptr_t)(CODEPLUG_CONTACTS_MAX + 7)); // unreadable
    screen();
    check("unreadable: an error", screen_has(text(TEXT_ERROR)));
    tap(UI_KEY_RED);
    check("unreadable: back", !on(&contact_details_screen));
}

static void save_error(void)
{
    open_item(2);
    tap(UI_KEY_DOWN);
    type("4321");
    flash_stub_fails = true;
    press(UI_KEY_GREEN);
    flash_stub_fails = false;
    screen();
    check("not written: an error", screen_has(text(TEXT_ERROR)));
    check_int("not written: no contact 4", codeplug_contact_count(-1), 3);
}

const scenario_t contacts_scenarios[] = {
    {"ct_list", list_shown},
    {"ct_select_tx", select_tx},
    {"ct_delete", delete_contact},
    {"ct_delete_clamps", delete_clamps},
    {"ct_quick", quick_lists},
    {"ct_dtmf", dtmf_list},
    {"ct_quick_key", quick_key},
    {"ct_new", new_contact},
    {"ct_duplicate", duplicate},
    {"ct_edit", edit_contact},
    {"ct_full", full_list},
    {"ct_save_error", save_error},
    {NULL, NULL},
};
