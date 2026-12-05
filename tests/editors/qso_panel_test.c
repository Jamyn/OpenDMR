// The caller panel of the channel and VFO screens (src/app/qso_panel.c) drawn on the real widgets, fonts and last heard
// list (last_heard.c): what each line says for a DMR caller (known, by its talker alias, unknown), the talk group by its
// contact, a private call, an All Call, and the P25, NXDN, M17, YSF and D-STAR panels. The DMR ID database is faked.
#include <stdlib.h>

#include "harness.h"
#include "settings_fakes.h"

#include "dmr_ids.h"
#include "extra_options.h"
#include "framebuffer.h"
#include "widgets.h"
#include "frame_values.h"
#include "last_heard.h"
#include "position.h"
#include "qso_panel.h"

/* ---- what the panel asks besides the UI ---- */

static bool alias_first;
bool dmr_ids_talker_alias_first(void) { return alias_first; }

// The database (tools/ids/id_db.py): one caller with its place; the country of any ID from its first three digits
bool dmr_ids_info(uint32_t id, dmr_ids_info_t *info)
{
    if (id != 3021234) {
        return false;
    }
    memset(info, 0, sizeof(*info));
    snprintf(info->callsign, sizeof(info->callsign), "VA3XYZ");
    snprintf(info->city, sizeof(info->city), "Toronto");
    snprintf(info->state, sizeof(info->state), "Ontario");
    return true; // no country in it: from the ID
}
bool dmr_ids_country(uint32_t id, char *country, size_t size)
{
    uint32_t mcc = id / 10000;
    snprintf(country, size, "%s", (mcc == 302) ? "Canada" : (mcc == 310) ? "United States" : "");
    return country[0] != '\0';
}
#if !defined(SCREENS_ONLY) // its program has the RSSI screen's (screens_fakes.c)
int16_t radio_signal_dbm(void) { return -80; }
#else
int radio_signal_dbm(void);
#endif
int frame_signal_dbm(void) { return radio_signal_dbm(); } // frame_values.c: once a frame, its calls from the radio
uint32_t frame_call_seconds(void) { return 0; }

// As last heard keeps a call: a talk group, or LAST_HEARD_PC_FLAG << 24 | the unit called (p25_radio.h, nxdn_radio.h)
uint32_t p25_call_tg_or_pc(const p25_call_t *c)
{
    return (c->lco == P25_LCO_UNIT) ? (((uint32_t)LAST_HEARD_PC_FLAG << 24) | (c->dst & 0xFFFFFF)) : c->tgid;
}
uint32_t nxdn_call_tg_or_pc(const nxdn_call_t *c)
{
    return (c->type == 4) ? (((uint32_t)LAST_HEARD_PC_FLAG << 24) | c->dst) : c->dst;
}

/* ---- a screen showing the panel ---- */

static enum { DMR, P25, NXDN, M17, YSF, DSTAR } mode;
static dmr_call_t dmr_call_shown;
static p25_call_t p25_call_shown;
static nxdn_call_t nxdn_call_shown;
static m17_call_t m17_call_shown;
static ysf_call_t ysf_call_shown;
static dstar_call_t dstar_call_shown;

static void panel_draw(void)
{
    switch (mode) {
        case DMR: qso_panel_draw(&dmr_call_shown, "Local 2", 1, "H"); break;
        case P25: qso_panel_draw_p25(&p25_call_shown, "P25 site", "H"); break;
        case NXDN: qso_panel_draw_nxdn(&nxdn_call_shown, "NXDN ch", "L"); break;
        case M17: qso_panel_draw_m17(&m17_call_shown, "M17 ch", "H"); break;
        case YSF: qso_panel_draw_ysf(&ysf_call_shown, "YSF ch", "H"); break;
        case DSTAR: qso_panel_draw_dstar(&dstar_call_shown, "DSTAR ch", "H"); break;
    }
}
static const ui_screen_t panel_screen = {.draw = panel_draw};

static void show(void)
{
    ui_push(&panel_screen, NULL);
    screen();
}

static int times_shown(const char *t)
{
    int n = 0;
    for (int i = 0; i < shown_count; i++) {
        n += (strcmp(shown[i].text, t) == 0);
    }
    return n;
}

// texts drawn that hold t (a number repeated in "ID <number>" counts)
static int times_within(const char *t)
{
    int n = 0;
    for (int i = 0; i < shown_count; i++) {
        n += (strstr(shown[i].text, t) != NULL);
    }
    return n;
}

static const shown_t *drawn(const char *t)
{
    for (int i = 0; i < shown_count; i++) {
        if (strcmp(shown[i].text, t) == 0) {
            return &shown[i];
        }
    }
    return NULL;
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

// a chip after another on the chips' line (qso_panel.c chip_add(): left to right while they fit)
static bool chip_after(const char *a, const char *b)
{
    const shown_t *da = drawn(a), *db = drawn(b);
    return da && db && (da->y == db->y) && (da->x > db->x);
}

static void dmr_shown(uint32_t source, uint32_t tg_or_pc, uint8_t timeslot)
{
    mode = DMR;
    dmr_call_shown = (dmr_call_t){.source = source, .tg_or_pc = tg_or_pc, .timeslot = timeslot};
    show();
}

/* ---- the scenarios ---- */

// A caller in the database: callsign large, then the name, its place, its country; its ID top right, the channel left;
// the talk group by its contact's name with the number after it; the timeslot and colour code in the mode's bar
static void qp_dmr_known(void)
{
    last_heard_add(3021234, 91, 1, "VA3XYZ Jo");
    dmr_shown(3021234, 91, 1);
    check("the callsign", screen_has("VA3XYZ"));
    check("the name under it", screen_has("Jo") && (y_of("Jo") > y_of("VA3XYZ")));
    check("the place from the database", screen_has("Toronto, Ontario"));
    check("the country from the ID", screen_has("Canada") && (y_of("Canada") > y_of("Toronto, Ontario")));
    check("its ID once", times_within("3021234") == 1);
    const shown_t *id = drawn("3021234");
    const shown_t *channel = drawn("Local 2");
    check("the channel top left, the ID top right on its line", id && channel && (channel->y == id->y) &&
          (channel->y < y_of("VA3XYZ")) && (channel->align == FONT_ALIGN_LEFT) && (id->align == FONT_ALIGN_RIGHT) &&
          (id->x > channel->x));
    check("the talk group by its contact (codeplug_fixture: 1 World, TG 91)", screen_has("World") && screen_has("TG 91"));
    check("TS2 and CC1", screen_has("TS2  CC1") && (y_of("TS2  CC1") > y_of("TG 91")));
    check("DMR in the bottom bar", screen_has("DMR"));

    extra_option_set(EXTRA_OPTION_HIDE_CALLER_PLACE, true);
    screen();
    check("the caller's place hidden (option): no city", !screen_has("Toronto, Ontario"));
    check("the country still", screen_has("Canada"));
}

// #33: the caller's text from any last heard entry, not only the newest (its talker alias came in a later LC, another
// caller since); #38: an unknown caller's number shown once, large, not repeated on the ID line
static void qp_dmr_lookup(void)
{
    last_heard_add(3109999, 9, 0, NULL);
    last_heard_set_talker_alias(3109999, "W1AW Hiram");
    last_heard_add(3101111, 91, 0, "VE3AAA Ann"); // another caller since: ours not at position 0
    dmr_shown(3109999, 9, 0);
    check("#33: the talker alias of an entry not the newest: its callsign", screen_has("W1AW"));
    check("#33: and the rest as the name", screen_has("Hiram"));
    check("its ID top right", screen_has("3109999"));
    check("United States from the ID", screen_has("United States"));
    int caller_y = y_of("W1AW");

    dmr_shown(3105555, 9, 0); // heard nowhere, not in the database
    check("#38: an unknown caller: its number on the caller's line", y_of("3105555") == caller_y);
    check("#38: and nowhere else (no \"ID 3105555\" line, 4c79360)", times_within("3105555") == 1);
}

// The talker alias against the text of the contacts or database, in the order the settings give (dmr_ids.c)
static void qp_dmr_alias_order(void)
{
    last_heard_add(3021234, 91, 0, "VA3XYZ Jo");
    last_heard_set_talker_alias(3021234, "VE3QQQ Mary");
    alias_first = false;
    dmr_shown(3021234, 91, 0);
    check("the database's text first: VA3XYZ", screen_has("VA3XYZ") && !screen_has("VE3QQQ"));
    alias_first = true;
    screen();
    check("the talker alias first: VE3QQQ Mary", screen_has("VE3QQQ") && screen_has("Mary"));
}

// Whom the call is for: me, another radio, All Call, a talk group without a contact
static void qp_dmr_called(void)
{
    char want[48];
    uint32_t own = codeplug_get_dmr_id();

    dmr_shown(3021234, ((uint32_t)LAST_HEARD_PC_FLAG << 24) | own, 0);
    snprintf(want, sizeof(want), "%s %lu", text(TEXT_UI_ME), (unsigned long)own);
    check("a private call to me", screen_has(want));
    dmr_shown(3021234, ((uint32_t)LAST_HEARD_PC_FLAG << 24) | 3107777, 0);
    snprintf(want, sizeof(want), "%s 3107777", text(TEXT_UI_PC_TO));
    check("a private call to another", screen_has(want));
    dmr_shown(3021234, 0xFFFFFF, 0);
    check("All Call", screen_has(text(TEXT_ALL_CALL)) && !screen_has("TG 16777215"));
    dmr_shown(3021234, 3100, 0);
    check("TG 3100 by its contact USA", screen_has("USA") && screen_has("TG 3100"));
    dmr_shown(3021234, 4242, 0);
    check("a talk group without a contact: its number alone", screen_has("TG 4242") && !screen_has("World"));
    put_contact(4, "TG 777", 777, CODEPLUG_CALL_GROUP, CODEPLUG_CONTACT_NO_TS_OVERRIDE);
    dmr_shown(3021234, 777, 0);
    check("a contact named as its number: shown once (as the channel screen)", times_shown("TG 777") == 1);
}

// P25: the NAC in a chip after the talk group's where it fits, the voice channel of a trunked call in the status bar
// (MHz, 4 or 5 decimals)
static void qp_p25(void)
{
    mode = P25;
    p25_call_shown = (p25_call_t){.active = true, .nac = 0x02A, .tgid = 5, .src = 3107777};
    show();
    check("a caller heard nowhere: its number", screen_has("3107777"));
    check("the NAC, three upper case hex digits", screen_has("NAC 02A"));
    check("the NAC after the talk group", chip_after("NAC 02A", "TG 5"));
    p25_call_shown.tgid = 91;
    last_heard_add(3021234, 91, 0, "VA3XYZ Jo");
    p25_call_shown.src = 3021234;
    screen();
    check("the caller as on DMR: its last heard text", screen_has("VA3XYZ") && screen_has("Jo"));
    check("the talk group by its contact", screen_has("World") && screen_has("TG 91"));
    check("P25 in the bottom bar", screen_has("P25"));
    p25_call_shown.voice_freq = 85106250; // 10 Hz: 851.0625 MHz
    screen();
    check("trunk following: the voice channel 851.0625", screen_has("851.0625"));
    p25_call_shown.voice_freq = 85106255;
    screen();
    check("five decimals only when needed: 851.06255", screen_has("851.06255"));
    p25_call_shown.lco = P25_LCO_UNIT;
    p25_call_shown.dst = 7777; // short enough beside the NAC, not cut
    screen();
    char want[48];
    snprintf(want, sizeof(want), "%s 7777", text(TEXT_UI_PC_TO));
    check("unit to unit: PC to", screen_has(want));
}

// NXDN: the RAN in a chip after the talk group's, 6.25K in the bottom bar (NXDN48)
static void qp_nxdn(void)
{
    mode = NXDN;
    nxdn_call_shown = (nxdn_call_t){.active = true, .type = 1, .ran = 7, .src = 1234, .dst = 100};
    show();
    check("the source's number large", screen_has("1234"));
    check("TG 100", screen_has("TG 100"));
    check("RAN 7 after the talk group", chip_after("RAN 7", "TG 100"));
    check("NXDN, 6.25K", screen_has("NXDN") && screen_has("6.25K") && !screen_has("12.5K"));
    nxdn_call_shown.type = 4;
    nxdn_call_shown.dst = 2222;
    screen();
    char want[48];
    snprintf(want, sizeof(want), "%s 2222", text(TEXT_UI_PC_TO));
    check("an individual call: PC to", screen_has(want));
}

// The modes with callsigns: the caller large (the mode's name until known), whom to, what the call carries
static void qp_callsign_modes(void)
{
    mode = M17;
    m17_call_shown = (m17_call_t){.active = true, .src = "VA3ABC", .dst = "ALL"};
    show();
    check("M17: the caller", screen_has("VA3ABC"));
    check("M17: ALL is All Call", screen_has(text(TEXT_ALL_CALL)));
    check("M17: no DATA for voice", !screen_has("DATA"));
    m17_call_shown = (m17_call_t){.active = true, .muted = true, .src = "", .dst = "VE3BBB"};
    screen();
    check("M17: the caller not known yet: M17 large and in the bottom bar", times_shown("M17") == 2);
    check("M17: to a callsign", screen_has("VE3BBB"));
    check("M17: not voice: DATA", screen_has("DATA"));

    mode = YSF;
    ysf_call_shown = (ysf_call_t){.active = true, .src = "VA3ABC", .dst = "**********", .dgid = 3};
    screen();
    check("YSF: ten stars, a group call", screen_has(text(TEXT_ALL_CALL)));
    check("YSF: its DG-ID", screen_has("DG-ID 3"));
    ysf_call_shown = (ysf_call_t){.active = true, .muted = true, .src = "VA3ABC", .dst = "VE3BBB"};
    screen();
    check("YSF: to a callsign", screen_has("VE3BBB"));
    check("YSF: VW (not played)", screen_has("VW"));

    mode = DSTAR;
    dstar_call_shown = (dstar_call_t){.active = true, .header = true, .my1 = "VA3ABC", .my2 = "ID51", .ur = "CQCQCQ",
                                      .rpt1 = "DIRECT"};
    screen();
    check("D-STAR: MY1/MY2", screen_has("VA3ABC/ID51"));
    check("D-STAR: CQCQCQ is All Call", screen_has(text(TEXT_ALL_CALL)));
    check("D-STAR: DIRECT not shown", !screen_has("DIRECT"));
    check("D-STAR: the channel name without a message", screen_has("DSTAR ch"));
    int channel_y = y_of("DSTAR ch");
    dstar_call_shown = (dstar_call_t){.active = true, .header = true, .my1 = "VA3ABC", .ur = "VE3BBB",
                                      .rpt1 = "VA3XYZ B", .msg = "Hello from Ottawa"};
    screen();
    check("D-STAR: MY1 alone without a suffix", screen_has("VA3ABC"));
    check("D-STAR: to a callsign", screen_has("VE3BBB"));
    check("D-STAR: the slow data's message in the channel's place", (y_of("Hello from Ottawa") == channel_y) &&
                                                                      !screen_has("DSTAR ch"));
}

// The chips after the caller's card: the repeater a D-STAR call came through, the NAC beside a talk group with a name
static void qp_chips_shown(void)
{
    mode = DSTAR;
    dstar_call_shown = (dstar_call_t){.active = true, .header = true, .my1 = "VA3ABC", .ur = "VE3BBB",
                                      .rpt1 = "VA3XYZ B"};
    show();
    check("D-STAR: its repeater", screen_has("VA3XYZ B"));
    mode = P25;
    p25_call_shown = (p25_call_t){.active = true, .nac = 0x02A, .tgid = 91, .src = 3107777};
    screen();
    check("P25: the NAC beside a talk group with a name", screen_has("World") && screen_has("NAC 02A"));
}

const scenario_t qso_panel_scenarios[] = {
    {"qp_dmr_known", qp_dmr_known},
    {"qp_chips_shown", qp_chips_shown},
    {"qp_dmr_lookup", qp_dmr_lookup},
    {"qp_dmr_alias_order", qp_dmr_alias_order},
    {"qp_dmr_called", qp_dmr_called},
    {"qp_p25", qp_p25},
    {"qp_nxdn", qp_nxdn},
    {"qp_callsign_modes", qp_callsign_modes},
    {NULL, NULL},
};
