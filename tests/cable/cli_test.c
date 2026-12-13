// The cable command line (src/app/cli.c, cli_ui.c, cli_radio.c, cli_debug.c; docs/cli.md): each line sent as main.c
// hands a 'D' 't' request to cli_command(), its reply checked whole, and what it did to the faked firmware
// (cli_fakes.c) checked: the events posted to the UI, the VFO or channel set, the radio's requests, flash and memory.
// Expected replies, names and ranges come from docs/cli.md and the headers (ui.h, codeplug.h, tones.h), not cli*.c.
#include <errno.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cli.h"
#include "cable_link.h"
#include "codeplug.h"
#include "flash.h"
#include "flash_window.h"
#include "settings.h"
#include "tones.h"
#include "extra_options.h"
#include "aprs_dmr.h"
#include "dmr_sms.h"
#include "FreeRTOS.h"
#include "task.h"
#include "scan.h"
#include "channel_screen.h"
#include "cli_fakes.h"

void *cli_low_memory(size_t size); // cli_low_memory.c

static int failures;

static void fail(const char *check, const char *format, ...) __attribute__((format(printf, 2, 3)));

static void fail(const char *check, const char *format, ...)
{
    va_list args;

    printf("FAIL %s: ", check);
    va_start(args, format);
    vprintf(format, args);
    va_end(args);
    printf("\n");
    failures++;
}

static void expect(bool ok, const char *check, const char *what)
{
    if (!ok) {
        fail(check, "%s", what);
    }
}

// A reply as one line for a FAIL message: \n written as \n
static const char *shown(const char *s, int which)
{
    static char out[3][4 * CABLE_LINK_BUFFER_SIZE];
    size_t o = 0;

    for (; *s && (o + 5 < sizeof(out[0])); s++) {
        if (*s == '\n') {
            out[which][o++] = '\\';
            out[which][o++] = 'n';
        } else if (((unsigned char)*s < 0x20) || ((unsigned char)*s >= 0x7F)) {
            o += (size_t)snprintf(&out[which][o], 5, "\\x%02x", (unsigned char)*s);
        } else {
            out[which][o++] = *s;
        }
    }
    out[which][o] = '\0';
    return out[which];
}

/* ---- A request as the cable link hands it over (cable_link.c: cable_link_cli(request, reply, its buffer size)) ---- */

static uint8_t *request;  // malloc'd at the cable buffer's size, so that a reach past it is caught
static uint8_t *reply;
static uint32_t replied;  // octets of text in the last reply
static char answer[CABLE_LINK_BUFFER_SIZE + 1];

// The request: 'D' 't', `stated` as its length, then the line's octets; the reply's text (NUL ended)
static const char *request_with(const char *line, uint32_t stated)
{
    size_t n = strlen(line);

    memset(request, 0, CABLE_LINK_BUFFER_SIZE);
    request[0] = 'D';
    request[1] = 't';
    request[2] = (uint8_t)(stated >> 8);
    request[3] = (uint8_t)stated;
    memcpy(&request[4], line, (n < CABLE_LINK_BUFFER_SIZE - 4) ? n : CABLE_LINK_BUFFER_SIZE - 4);
    memset(reply, 0xCC, CABLE_LINK_BUFFER_SIZE);

    uint32_t length = cli_command(request, reply, CABLE_LINK_BUFFER_SIZE);

    if ((length < 4) || (length > CABLE_LINK_BUFFER_SIZE) || (reply[0] != 'D') || (reply[1] != 't') ||
        ((((uint32_t)reply[2] << 8) | reply[3]) != length - 4)) {
        fail("framing", "the reply to \"%s\": %u octets, header %02x %02x %02x %02x", shown(line, 0),
             (unsigned)length, reply[0], reply[1], reply[2], reply[3]);
        replied = 0;
        answer[0] = '\0';
        return answer;
    }
    replied = length - 4;
    memcpy(answer, &reply[4], replied);
    answer[replied] = '\0';
    return answer;
}

static const char *cli(const char *line)
{
    return request_with(line, (uint32_t)strlen(line));
}

// The last reply is want, octet for octet (its stated length too: no text hidden after a NUL)
static bool is_reply(const char *want)
{
    return (replied == strlen(want)) && (memcmp(answer, want, replied) == 0);
}

static bool reply_is(const char *check, const char *line, const char *want)
{
    const char *got = cli(line);

    if (strcmp(got, want) != 0) {
        fail(check, "the reply to \"%s\" is \"%s\", expected \"%s\"", shown(line, 0), shown(got, 1), shown(want, 2));
        return false;
    }
    if (strlen(got) != replied) { // a text reply: its stated length is the text's, no NUL in it
        fail(check, "the reply to \"%s\" states %u octets for its %u of text", shown(line, 0), (unsigned)replied,
             (unsigned)strlen(got));
        return false;
    }
    return true;
}

// The line's reply checked, and nothing posted to the UI by it
static void refused(const char *check, const char *line, const char *want)
{
    int before = fake.posts;

    reply_is(check, line, want);
    if (fake.posts != before) {
        fail(check, "\"%s\" posted %d UI events, expected none", line, fake.posts - before);
    }
}

static const char *formatted(const char *format, ...) __attribute__((format(printf, 1, 2)));

static const char *formatted(const char *format, ...)
{
    static char lines[4][256];
    static int next;
    char *out = lines[next++ & 3];
    va_list args;

    va_start(args, format);
    vsnprintf(out, sizeof(lines[0]), format, args);
    va_end(args);
    return out;
}

// The UI event posted at i (0 the first since the last fake_reset())
static void event_is(const char *check, int i, ui_event_type_t type, uint8_t key, uint8_t modifiers, bool long_press)
{
    if (i >= fake.posts) {
        fail(check, "%d events posted, expected event %d", fake.posts, i + 1);
        return;
    }
    const ui_event_t *ev = &fake.posted[i];

    if ((ev->type != type) || (ev->key != key) || (ev->modifiers != modifiers) || (ev->long_press != long_press)) {
        fail(check, "event %d is type %d key %d modifiers %d long %d, expected type %d key %d modifiers %d long %d",
             i + 1, ev->type, ev->key, ev->modifiers, ev->long_press, type, key, modifiers, long_press);
    }
}

static void posts_are(const char *check, int n)
{
    if (fake.posts != n) {
        fail(check, "%d UI events posted, expected %d", fake.posts, n);
    }
}

/* ---- The line, the words, the reply ---- */

static void scenario_framing(void)
{
    memcpy(request, "DK\0\7version", 11); // another 'D' request: cable_link.c hands over 't' only, cli_command() checks
    memset(reply, 0xCC, 16);
    expect((cli_command(request, reply, CABLE_LINK_BUFFER_SIZE) == 0) && (reply[0] == 0xCC),
           "not_cli", "D K: not the command line's, no reply written");

    refused("empty", "", "error: \n");
    refused("spaces", "    ", "error: \n");
    refused("unknown", "frobnicate now", "error: frobnicate\n");
    refused("case", "KEY up", "error: KEY\n");
    refused("half_name", "aprs", "error: aprs\n");     // only the first word of "aprs beacon" ...
    refused("half_name_mem", "mem", "error: mem\n");
    refused("joined_name", "aprsbeacon", "error: aprsbeacon\n");
    reply_is("extra_spaces", "  key   up  ", "ok\n");
    expect((fake.posts == 2) && (fake.posted[0].key == UI_KEY_UP), "extra_spaces", "key up posted with spaces around");

    // up to CLI_ARGS_MAX (16) words after a command's name; one more: error: args
    char first[64];

    snprintf(first, sizeof(first), "%s", cli("version"));
    reply_is("args_16", "version 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16", first);
    refused("args_17", "version 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 17", "error: args\n");
    refused("args_30", "key up 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 17 18 19 20 21 22 23 24 25 26 27 28",
            "error: args\n");

    // a length over 255: its high octet counts (the key's name at octet 305)
    char wide[320];

    fake.posts = 0;
    snprintf(wide, sizeof(wide), "key%300sup", "");
    expect(strlen(wide) == 305, "length_high", "the line is 305 octets");
    reply_is("length_high", wide, "ok\n");
    expect((fake.posts == 2) && (fake.posted[0].key == UI_KEY_UP), "length_high", "key up posted");

    // the length counts, not what follows it in the buffer
    reply_is("length", "ptt onXYZ", "error: args\n");
    expect(strcmp(request_with("ptt onXYZ", 6), "ok\n") == 0, "length", "ptt on as its 6 stated octets: ok");

    // a stated length past the buffer: the line ends at the buffer's end (no read past it: ASan)
    char line[CABLE_LINK_BUFFER_SIZE];

    memset(line, ' ', sizeof(line) - 1);
    memcpy(line, "redraw", 6);
    line[sizeof(line) - 1] = '\0';
    expect(strcmp(request_with(line, 0xFFFF), "ok\n") == 0, "too_long", "redraw stated as 65535 octets: ok");

    // the reply's header: big endian length of the text that follows
    cli("fd read 0 64");
    expect((replied > 255) && (reply[2] == (replied >> 8)) && (reply[3] == (replied & 0xFF)), "big_endian",
           "a reply over 255 octets: its length's high octet first");
}

// Numbers: decimal, 0x hex, the limits of each command (docs/cli.md); refused words are named in the error
static void scenario_numbers(void)
{
    reply_is("knob_max", "knob 100", "ok\n");
    reply_is("knob_min", "knob -100", "ok\n");
    reply_is("knob_hex", "knob 0x1f", "ok\n");
    reply_is("knob_plus", "knob +7", "ok\n");
    posts_are("knob_posts", 4);
    expect((fake.posted[0].steps == 100) && (fake.posted[1].steps == -100) && (fake.posted[2].steps == 31) &&
           (fake.posted[3].steps == 7), "knob_steps", "the knob's steps 100, -100, 31, 7");
    for (int i = 0; i < 4; i++) {
        expect((fake.posted[i].type == UI_EVENT_ROTARY) && (fake.posted[i].key == 0) &&
                   (fake.posted[i].modifiers == 0), "knob_event", formatted("knob event %d: type %d", i + 1,
                                                                            fake.posted[i].type));
    }
    refused("knob_over", "knob 101", "error: 101\n");
    refused("knob_under", "knob -101", "error: -101\n");
    refused("knob_word", "knob left", "error: left\n");
    refused("knob_tail", "knob 5x", "error: 5x\n");
    refused("knob_sign", "knob -", "error: -\n");
    refused("knob_none", "knob", "error: args\n");
    refused("knob_two", "knob 1 2", "error: args\n");

    // unsigned words (addresses, registers): no sign
    reply_is("unsigned", "fm read 0xff", "value=0x0000\n");
    reply_is("unsigned_minus", "fm read -1", "error: -1\n");
    reply_is("unsigned_max", "fm read 0x100", "error: 0x100\n");
    reply_is("unsigned_word", "fm read two", "error: two\n");
    expect(fake.fm_reads == 1, "unsigned_reads", "only fm read 0xff read the chip");
}

// docs/cli.md: "Numbers: decimal or 0x hex" (cli.h cli_number(): "decimal, or hex with 0x")
static void scenario_decimal_leading_zero(void)
{
    // the fault's own outcome (8 steps; error: 09) is named knob_decimal / sql_decimal, any other one *_other
    const char *got = cli("knob 010");
    int steps = (fake.posts == 1) ? fake.posted[0].steps : -1000;

    if (!is_reply("ok\n") || (steps != 10)) {
        fail((is_reply("ok\n") && (steps == 8)) ? "knob_decimal" : "knob_other",
             "knob 010: \"%s\", %d steps, expected 10", shown(got, 0), steps);
    }
    got = cli("set sql=09");
    if (!is_reply("ok\n") || (fake.vfo[0].sql != 9)) {
        fail((is_reply("error: 09\n") && (fake.vfo[0].sql == 5)) ? "sql_decimal" : "sql_other",
             "set sql=09: \"%s\", squelch %u, expected ok and 9", shown(got, 0), fake.vfo[0].sql);
    }
}

// The commands of docs/cli.md's tables, each once
static const char *const DOC_COMMANDS[] = {
    "version", "help", "state", "set", "dual", "key", "knob", "ptt", "redraw", "notice", "aprs beacon",
    "aprs position", "aprs gateway", "aprs via", "aprs rx", "sms format", "sms send", "data", "mem read", "mem write", "mem get",
    "mem set", "mem bits", "call", "reboot", "power off", "fd read", "fm read", "fm write",
    "flash write", "ssb tone", "ssb env", "ssb wave", "ssb fm", "ssb off", // #481: the SSB transmit tests
};
#define DOC_COMMAND_COUNT ((int)(sizeof(DOC_COMMANDS) / sizeof(DOC_COMMANDS[0])))

static void scenario_help(void)
{
    char all[CABLE_LINK_BUFFER_SIZE + 1];
    int seen[DOC_COMMAND_COUNT] = {0};
    int lines = 0;

    snprintf(all, sizeof(all), "%s", cli("help"));
    for (char *line = strtok(all, "\n"); line; line = strtok(NULL, "\n")) {
        bool known = false;

        lines++;
        for (int i = 0; i < DOC_COMMAND_COUNT; i++) {
            if (strcmp(line, DOC_COMMANDS[i]) == 0) {
                seen[i]++;
                known = true;
            }
        }
        expect(known, "help_names", formatted("help lists \"%s\", not a command of docs/cli.md", line));
    }
    for (int i = 0; i < DOC_COMMAND_COUNT; i++) {
        expect(seen[i] == 1, "help_names", formatted("help lists \"%s\" %d times", DOC_COMMANDS[i], seen[i]));
    }
    expect(lines == DOC_COMMAND_COUNT, "help_names", formatted("help: %d lines", lines));
    expect(answer[replied - 1] == '\n', "help_names", "help's reply ends with its line's end");

    reply_is("help_group", "help aprs", "aprs beacon\naprs position\naprs gateway\naprs via\naprs rx\n");
    reply_is("help_mem", "help mem", "mem read\nmem write\nmem get\nmem set\nmem bits\n");
    reply_is("help_ssb", "help ssb", "ssb tone\nssb env\nssb wave\nssb fm\nssb off\n"); // #481
    // #483: the ysf group
    reply_is("help_state", "help state", "state\nstate groups: ui channel dual radio aprs sms ysf reset counters\n");
    reply_is("help_none", "help nothing", "");
    posts_are("help_posts", 0);
}

static void scenario_version(void)
{
    const char *got = cli("version");
    int day, year, h, m, s;
    char month[4];

    expect(strncmp(got, "proto=1\nbuild=", 14) == 0, "version", formatted("version is \"%s\"", shown(got, 0)));
    expect((sscanf(got + 14, "%3s %d %d %d:%d:%d", month, &day, &year, &h, &m, &s) == 6) &&
           (strchr(got + 14, '\n') == got + replied - 1), "version_build",
           formatted("build: the date and time, one line: \"%s\"", shown(got, 0)));
    char first[256];

    snprintf(first, sizeof(first), "%s", got);
    reply_is("version_words", "version please", first); // words after it: ignored
}

/* ---- The state ---- */

static void scenario_state_groups(void)
{
    // #483: ysf after sms
    static const char *const GROUPS[] = {"ui", "channel", "dual", "radio", "aprs", "sms", "ysf", "reset", "counters"};
    char each[CABLE_LINK_BUFFER_SIZE + 1] = "";

    fake.target_id = 91;
    for (size_t g = 0; g < sizeof(GROUPS) / sizeof(GROUPS[0]); g++) {
        const char *got = cli(formatted("state %s", GROUPS[g]));

        expect((replied > 0) && (strncmp(got, "error", 5) != 0), "state_group",
               formatted("state %s: \"%s\"", GROUPS[g], shown(got, 0)));
        strncat(each, got, sizeof(each) - strlen(each) - 1);
    }
    reply_is("state_all", "state", each);
    refused("state_unknown", "state nothing", "error: nothing\n");
    refused("state_case", "state UI", "error: UI\n");
}

static void scenario_state_ui(void)
{
    // The screens with a name (docs/cli.md "ui": vfo, channel, list, channel_grid ... other)
    static const struct {
        const ui_screen_t *screen;
        const char *name;
    } SCREENS[] = {
        {&channel_screen, "channel"},           {&vfo_screen, "vfo"},
        {&list_screen, "list"},                 {&pick_list_screen, "pick_list"},
        {&dual_watch_screen, "dual_watch"},     {&channel_details_screen, "channel_details"},
        {&fm_radio_screen, "fm_radio"},         {&gps_screen, "gps"},
        {&rssi_screen, "rssi"},                 {&satellite_screen, "satellite"},
        {&last_heard_screen, "last_heard"},     {&number_entry_screen, "number_entry"},
        {&pin_screen, "pin"},                   {&cps_screen, "cps"},
        {&hotspot_screen, "hotspot"},           {&key_settings_screen, "key_settings"},
        {&message_box_screen, "message_box"},   {&calibration_screen, "calibration"},
        {&firmware_info_screen, "firmware_info"}, {&radio_info_screen, "radio_info"},
        {&channel_grid_screen, "channel_grid"}, {&channel_value_screen, "channel_value"},
        {&freq_cal_screen, "freq_cal"},
    };
    static const ui_screen_t another = {0};

    for (size_t i = 0; i < sizeof(SCREENS) / sizeof(SCREENS[0]); i++) {
        fake.top = SCREENS[i].screen;
        reply_is("screen_name", "state ui", formatted("screen=%s\nhome=vfo\n", SCREENS[i].name));
    }
    fake.top = &another;
    reply_is("screen_other", "state ui", "screen=other\nhome=vfo\n");
    fake.vfo_home = false;
    fake.top = &channel_screen;
    reply_is("home_channel", "state ui", "screen=channel\nhome=channel\n");

    fake.top = &list_screen;
    fake.list_text = "title=Options\nsel=2\ncount=9\nrow=Beep\nvalue=On\n";
    reply_is("list_lines", "state ui", "screen=list\ntitle=Options\nsel=2\ncount=9\nrow=Beep\nvalue=On\nhome=channel\n");
    fake.list_text = NULL;
    fake.top = &channel_grid_screen; // the editing screen's lines (channel_grid_describe()): its tile
    fake.channel_grid_text = "sel=4\ncount=17\nrow=Power\nvalue=High\n";
    reply_is("channel_grid", "state ui", "screen=channel_grid\nsel=4\ncount=17\nrow=Power\nvalue=High\nhome=channel\n");
    fake.top = &channel_value_screen; // its value page over it: the grid describes nothing then
    fake.channel_grid_text = NULL;
    reply_is("channel_value", "state ui", "screen=channel_value\nhome=channel\n");
    fake.top = &key_settings_screen;
    fake.key_settings_text = "row=SK1\nvalue=Monitor\n";
    reply_is("key_settings", "state ui", "screen=key_settings\nrow=SK1\nvalue=Monitor\nhome=channel\n");
}

static void scenario_state_channel_vfo(void)
{
    reply_is("vfo_a", "state channel",
             "vfo=A\nrx=43350000\ntx=43350000\nmode=FM\nscan=off\n"
             "use=mode=FM ts=1 sql=5 power=0 bw=12.5 tg=0\n"
             "on_rx=43350000\non_tx=43350000\non_name=\non_mode=FM rx_tone=none tx_tone=none\n");

    codeplug_channel_t *b = &fake.vfo[1];

    fake.vfo_current = 1;
    fake.vfo_scanning = 2;
    fake.target_id = 3100;
    b->tx_freq = 14612000;
    b->mode = CODEPLUG_MODE_DMR;
    b->tx_colour = 0x93; // a P25 NAC's low byte left there: colour code 3 (codeplug.h)
    b->flag2 = 0x40;     // timeslot 2
    b->flag4 = 0x02;     // 25 kHz
    b->libre_dmr_power = 7;
    b->sql = 12;
    memcpy(b->name, "VFO B", 5);
    fake_tune();
    reply_is("vfo_b", "state channel",
             "vfo=B\nrx=14552000\ntx=14612000\nmode=DMR\nscan=paused\n"
             "use=mode=DMR ts=2 sql=12 power=7 bw=25 tg=3100\n"
             "on_rx=14552000\non_tx=14612000\non_name=VFO B\non_mode=DMR cc=3\n");
    fake.vfo_scanning = 1;
    expect(strstr(cli("state channel"), "\nscan=on\n") != NULL, "scan_on", "scanning: scan=on");
    b->rx_freq = 14554000; // the VFO changed, the radio not tuned yet: rx= the VFO's, on_rx= the radio's
    const char *now = cli("state channel");

    expect(strstr(now, "\nrx=14554000\n") && strstr(now, "\non_rx=14552000\n"), "on_air",
           formatted("rx= the VFO, on_rx= the radio: \"%s\"", shown(now, 0)));
    b->rx_freq = 14552000;

    // each mode's own value (docs/cli.md: DMR cc=1, P25 NAC 293, NXDN ran=1, M17 can=0, YSF dgid=0, FM tones)
    static const struct {
        uint8_t mode;
        uint8_t colour, unused2;
        uint16_t rx_tone, tx_tone;
        const char *on_mode;
    } MODES[] = {
        {CODEPLUG_MODE_P25, 0x93, 0xA2, 0, 0, "P25 NAC 293"},
        {CODEPLUG_MODE_P25, 0x7E, 0xAF, 0, 0, "P25 NAC All"},
        {CODEPLUG_MODE_P25, 0x93, 0x00, 0, 0, "P25 NAC 293"}, // not set by the CPS: the default
        {CODEPLUG_MODE_NXDN, 63, 0, 0, 0, "NXDN ran=63 rate=48"},
        {CODEPLUG_MODE_M17, 15, 0, 0, 0, "M17 can=15"},
        {CODEPLUG_MODE_YSF, 99, CODEPLUG_YSF_DGID_TAG, 0, 0, "YSF dgid=99"},
        {CODEPLUG_MODE_FM, 0, 0, 885, TONES_DCS | 0x023, "FM rx_tone=88.5 tx_tone=D023N"},
        {CODEPLUG_MODE_FM, 0, 0, TONES_DCS | TONES_DCS_INVERTED | 0x754, 2541, "FM rx_tone=D754I tx_tone=254.1"},
        {CODEPLUG_MODE_AM, 0, 0, CODEPLUG_CSS_NONE, CODEPLUG_CSS_NONE, "AM rx_tone=none tx_tone=none"},
    };
    for (size_t i = 0; i < sizeof(MODES) / sizeof(MODES[0]); i++) {
        b->mode = MODES[i].mode;
        b->tx_colour = MODES[i].colour;
        b->unused2 = MODES[i].unused2;
        b->rx_tone = MODES[i].rx_tone;
        b->tx_tone = MODES[i].tx_tone;
        fake_tune();
        const char *got = cli("state channel");
        const char *on = strstr(got, "on_mode=");

        expect(on && (strcmp(on + 8, formatted("%s\n", MODES[i].on_mode)) == 0), "on_mode",
               formatted("on_mode of \"%s\": \"%s\"", MODES[i].on_mode, on ? shown(on, 0) : "none"));
    }

    b->mode = CODEPLUG_MODE_NXDN; // NXDN96 (#510): flag3's own bit
    b->tx_colour = 63;
    b->flag3 = CODEPLUG_FLAG3_NXDN96;
    fake_tune();
    expect(strstr(cli("state channel"), "on_mode=NXDN ran=63 rate=96\n") != NULL, "on_mode_nxdn96",
           shown(cli("state channel"), 0));
    b->flag3 = 0;
    b->mode = CODEPLUG_MODE_AM;

    fake.no_radio_channel = true; // the radio on no channel: the VFO's lines only
    reply_is("no_channel", "state channel", "vfo=B\nrx=14552000\ntx=14612000\nmode=AM\nscan=on\n");
}

static void scenario_state_channel_memory(void)
{
    codeplug_channel_t c;

    memset(&c, 0, sizeof(c));
    memset(c.name, 0xFF, sizeof(c.name));
    memcpy(c.name, "Repeater 7", 10);
    c.rx_freq = 43872500;
    c.tx_freq = 43112500;
    c.mode = CODEPLUG_MODE_DMR;
    c.rx_tone = c.tx_tone = CODEPLUG_CSS_NONE;
    c.tx_colour = 1;
    c.sql = 3;
    expect(codeplug_write_channel(5, &c), "setup", "channel 5 written to the codeplug");

    fake.vfo_home = false;
    fake.top = &channel_screen;
    channel_screen_channel = 5;
    settings.current_zone = 2;
    fake.channel = c; // the channel screen's copy, changed by the keys: the cc
    fake.channel.tx_colour = 4;
    fake.channel.libre_dmr_power = 2;
    fake_tune();
    reply_is("channel", "state channel",
             "channel=5\nname=Repeater 7\nrx=43872500\ntx=43112500\nmode=DMR\nzone=2\nscan=off\n"
             "use=mode=DMR ts=1 sql=3 power=2 bw=12.5 tg=0\n"
             "on_rx=43872500\non_tx=43112500\non_name=Repeater 7\non_mode=DMR cc=4\n");

    channel_screen_channel = CODEPLUG_CHANNELS_MAX + 1; // no such channel: its number, the zone, the scan
    fake.channel_scanning = 1;
    fake.no_radio_channel = true;
    reply_is("no_channel", "state channel", "channel=1025\nzone=2\nscan=on\n");
}

static void scenario_state_dual(void)
{
    reply_is("dual_off", "state dual",
             "dual=off\ndual_path1=A\ndual_path2=B\ndual_selected=1\ndual_current=1\ndual_tx=1\ndual_state=watching\n");
    fake.dual.on = true;
    fake.dual.path[0] = 12;
    fake.dual.path[1] = -1;
    fake.dual.selected = 1;
    fake.dual.current = 0;
    fake.dual.tx = 1;
    fake.dual.state = "receiving";
    reply_is("dual_on", "state dual",
             "dual=on\ndual_path1=12\ndual_path2=A\ndual_selected=2\ndual_current=1\ndual_tx=2\n"
             "dual_state=receiving\n");
}

static void scenario_state_radio(void)
{
    fake.receiving = true;
    fake.state_name = "rx_dmr";
    fake.dbm = -97;
    fake.signal = 201;
    fake.noise = 17;
    scan_skipped_channels.count = 3;
    scan_skipped_frequencies.count = 4;
    fake.skip_count = 6;
    fake.rf_id = 0x6818;
    fake.rf_3d = 0x00AB;
    fake.rf_on_air = true;
    reply_is("radio", "state radio",
             "receiving=1\ntransmitting=0\nradio=rx_dmr\ndbm=-97\nsignal=201\nnoise=17\nlockouts=3,4,6\n"
             "rf_lock=1\nrf_chip=6818,00ab\nrf_name=FD6818\nrf_on_air=1\n");
    fake.receiving = false;
    fake.transmitting = true;
    fake.rf_locked = false;
    fake.chip_name = NULL; // an unknown chip ID
    reply_is("radio_unknown_chip", "state radio",
             "receiving=0\ntransmitting=1\nradio=rx_dmr\ndbm=-97\nsignal=201\nnoise=17\nlockouts=3,4,6\n"
             "rf_lock=0\nrf_chip=6818,00ab\nrf_name=?\nrf_on_air=1\n");
}

static void scenario_state_aprs_sms(void)
{
    reply_is("aprs_blank", "state aprs", "aprs_via=0\naprs_gateway=222999\naprs_flags=0\naprs_lat=0\naprs_lon=0\n");
    reply_is("sms_blank", "state sms", "sms_format=1\n"); // a new radio: the default gateway, Motorola (dmr_sms.h)
    extra_options_set_aprs_via(APRS_VIA_BOTH);
    extra_options_set_aprs_dmr_gateway(310999);
    fake.aprs_flags = 0x80000005;
    fake.aprs_lat = -337000000;
    fake.aprs_lon = 1512000000;
    reply_is("aprs", "state aprs",
             "aprs_via=2\naprs_gateway=310999\naprs_flags=2147483653\naprs_lat=-337000000\naprs_lon=1512000000\n");
    // #483: Send via YSF and All, read as the menu saved them (the cable's "aprs via" sets only afsk, dmr, both)
    extra_options_set_aprs_via(APRS_VIA_YSF);
    expect(strstr(cli("state aprs"), "aprs_via=3\n") != NULL, "aprs_via_ysf", "state aprs: via YSF is 3");
    extra_options_set_aprs_via(APRS_VIA_ALL);
    expect(strstr(cli("state aprs"), "aprs_via=4\n") != NULL, "aprs_via_all", "state aprs: via All is 4");
    refused("aprs_via_ysf_word", "aprs via ysf", "error: args\n");
    extra_options_set_sms_format(DMR_SMS_DMR);
    reply_is("sms", "state sms", "sms_format=2\n");
}

// #483: the last YSF call, its position from the DT fields; its fields stay after it ends
static void scenario_state_ysf(void)
{
    reply_is("ysf_blank", "state ysf",
             "ysf_active=0\nysf_src=\nysf_dst=\nysf_dgid=0\nysf_has_location=0\nysf_lat=0\nysf_lon=0\n");
    snprintf(fake.ysf_call.src, sizeof(fake.ysf_call.src), "%s", "KD0ABC");
    snprintf(fake.ysf_call.dst, sizeof(fake.ysf_call.dst), "%s", "ALL");
    fake.ysf_call.active = true;
    fake.ysf_call.dgid = 99;
    fake.ysf_call.has_location = true;
    fake.ysf_call.latitude_e5 = 4053750;    // 40.5375 N
    fake.ysf_call.longitude_e5 = -10511980; // 105.1198 W
    fake.ysf_active = true;
    reply_is("ysf_call", "state ysf",
             "ysf_active=1\nysf_src=KD0ABC\nysf_dst=ALL\nysf_dgid=99\nysf_has_location=1\nysf_lat=4053750\n"
             "ysf_lon=-10511980\n");
    fake.ysf_active = false; // the call over: its fields kept
    reply_is("ysf_after", "state ysf",
             "ysf_active=0\nysf_src=KD0ABC\nysf_dst=ALL\nysf_dgid=99\nysf_has_location=1\nysf_lat=4053750\n"
             "ysf_lon=-10511980\n");
    fake.ysf_call.has_location = false; // a call without GPS data
    fake.ysf_call.latitude_e5 = fake.ysf_call.longitude_e5 = 0;
    fake.ysf_call.src[0] = '\0';        // late entry: the caller not known yet
    fake.ysf_active = true;
    reply_is("ysf_no_location", "state ysf",
             "ysf_active=1\nysf_src=\nysf_dst=ALL\nysf_dgid=99\nysf_has_location=0\nysf_lat=0\nysf_lon=0\n");
    posts_are("ysf_posts", 0);
}

/* ---- Keys, the knob, the PTT, a redraw, a notice ---- */

static void scenario_key_names(void)
{
    // docs/cli.md's names, and the key each is (ui.h)
    static const struct {
        const char *name;
        uint8_t key;
    } KEYS[] = {
        {"green", UI_KEY_GREEN}, {"red", UI_KEY_RED},   {"up", UI_KEY_UP},     {"down", UI_KEY_DOWN},
        {"left", UI_KEY_LEFT},   {"right", UI_KEY_RIGHT}, {"star", UI_KEY_STAR}, {"hash", UI_KEY_HASH},
        {"0", UI_KEY_0},         {"1", UI_KEY_1},       {"2", UI_KEY_2},       {"3", UI_KEY_3},
        {"4", UI_KEY_4},         {"5", UI_KEY_5},       {"6", UI_KEY_6},       {"7", UI_KEY_7},
        {"8", UI_KEY_8},         {"9", UI_KEY_9},       {"sk1", UI_KEY_SK1},   {"sk2", UI_KEY_SK2},
        {"ptt", UI_KEY_PTT},
    };
    for (size_t i = 0; i < sizeof(KEYS) / sizeof(KEYS[0]); i++) { // no kind: pressed and released
        fake.posts = 0;
        const char *check = formatted("key_%s", KEYS[i].name);

        reply_is(check, formatted("key %s", KEYS[i].name), "ok\n");
        posts_are(check, 2);
        event_is(check, 0, UI_EVENT_KEY_PRESS, KEYS[i].key, 0, false);
        event_is(check, 1, UI_EVENT_KEY_RELEASE, KEYS[i].key, 0, false);
    }
    fake.posts = 0;
    refused("unknown", "key enter", "error: enter\n");
    refused("case", "key UP", "error: UP\n");
    refused("ten", "key 10", "error: 10\n");
    refused("long_name", "key greengreengreengreen", "error: greengreengreengreen\n");
}

static void scenario_key_kinds(void)
{
    reply_is("press", "key up press", "ok\n");
    posts_are("press", 1);
    event_is("press", 0, UI_EVENT_KEY_PRESS, UI_KEY_UP, 0, false);

    fake.posts = 0;
    reply_is("release", "key up release", "ok\n");
    posts_are("release", 1);
    event_is("release", 0, UI_EVENT_KEY_RELEASE, UI_KEY_UP, 0, false);

    fake.posts = 0; // held long: pressed, the long press, released as after a long press (input.c's order)
    reply_is("long", "key red long", "ok\n");
    posts_are("long", 3);
    expect((fake.posts == 3) && (fake.posted[0].type == UI_EVENT_KEY_PRESS) &&
           (fake.posted[1].type == UI_EVENT_KEY_LONG) && (fake.posted[1].key == UI_KEY_RED) &&
           (fake.posted[2].type == UI_EVENT_KEY_RELEASE) && fake.posted[2].long_press &&
           (fake.posted[2].key == UI_KEY_RED),
           "long", "press, long, release (long_press) of red");

    fake.posts = 0; // a side key held: star with SK1, 0 with SK2 held long
    reply_is("sk1_star", "key sk1+star", "ok\n");
    posts_are("sk1_star", 2);
    event_is("sk1_star", 0, UI_EVENT_KEY_PRESS, UI_KEY_STAR, UI_MODIFIER_SK1, false);
    event_is("sk1_star", 1, UI_EVENT_KEY_RELEASE, UI_KEY_STAR, UI_MODIFIER_SK1, false);
    fake.posts = 0;
    reply_is("sk2_0_long", "key sk2+0 long", "ok\n");
    posts_are("sk2_0_long", 3);
    event_is("sk2_0_long", 0, UI_EVENT_KEY_PRESS, UI_KEY_0, UI_MODIFIER_SK2, false);
    if ((fake.posts > 1) && ((fake.posted[1].type != UI_EVENT_KEY_LONG) || (fake.posted[1].key != UI_KEY_0) ||
                             (fake.posted[1].modifiers != UI_MODIFIER_SK2))) {
        fail("sk2_0_long", "event 2 is type %d key %d modifiers %d, expected the long press of 0 with SK2",
             fake.posted[1].type, fake.posted[1].key, fake.posted[1].modifiers);
    }
    event_is("sk2_0_long", 2, UI_EVENT_KEY_RELEASE, UI_KEY_0, UI_MODIFIER_SK2, true);
    fake.posts = 0;
    reply_is("sk2_ptt_press", "key sk2+ptt press", "ok\n");
    event_is("sk2_ptt_press", 0, UI_EVENT_KEY_PRESS, UI_KEY_PTT, UI_MODIFIER_SK2, false);

    fake.posts = 0;
    refused("kind_unknown", "key up hold", "error: hold\n");
    refused("kind_empty_slot", "key up 2", "error: 2\n");
    refused("kind_case", "key up LONG", "error: LONG\n");
    refused("modifier_unknown", "key sk3+star", "error: sk3+star\n");
    refused("modifier_not_side", "key ptt+star", "error: ptt+star\n");
    refused("modifier_key_unknown", "key sk1+enter", "error: sk1+enter\n");
    refused("modifier_no_key", "key sk1+", "error: sk1+\n");
    refused("none", "key", "error: args\n");
    refused("three", "key up press now", "error: args\n");
}

static void scenario_key_busy(void)
{
    fake.post_fail_from = 1; // the UI queue full
    reply_is("full", "key up", "error: busy\n");
    reply_is("full_knob", "knob 3", "error: busy\n");
    reply_is("full_ptt", "ptt on", "error: busy\n");
    reply_is("full_redraw", "redraw", "error: busy\n");
    reply_is("full_notice", "notice 3", "error: busy\n");
    fake.post_fail_from = 2; // the press taken, the release lost: not ok
    reply_is("release_lost", "key up", "error: busy\n");
    fake.posts = 0;
    fake.post_fail_from = 2; // held long, the long press lost
    reply_is("long_lost", "key up long", "error: busy\n");
}

static void scenario_ptt(void)
{
    reply_is("on", "ptt on", "ok\n");
    reply_is("off", "ptt off", "ok\n");
    posts_are("ptt", 2);
    event_is("on", 0, UI_EVENT_KEY_PRESS, UI_KEY_PTT, 0, false);
    event_is("off", 1, UI_EVENT_KEY_RELEASE, UI_KEY_PTT, 0, false);
    refused("none", "ptt", "error: args\n");
    refused("word", "ptt yes", "error: args\n");
    refused("two", "ptt on off", "error: args\n");
}

static void scenario_redraw(void)
{
    reply_is("redraw", "redraw", "ok\n");
    expect(fake.redraws == 1, "redraw", "ui_redraw() once");
    posts_are("redraw", 1);
    expect((fake.posts == 1) && (fake.posted[0].type == UI_EVENT_DATA) && (fake.posted[0].what == UI_DATA_SIGNAL),
           "redraw", "a data event (the signal) for the screen on top");
}

static void scenario_notice(void)
{
    reply_is("defaults", "notice 5", "ok\n"); // one line, info, 3 s
    expect((fake.notices == 1) && (fake.notice_line1 == 5) && (fake.notice_line2 == TEXT_COUNT) &&
           (fake.notice_kind == UI_NOTICE_INFO) && (fake.notice_ms == 3000) && (fake.notice_shown_ms == 3000),
           "defaults",
           formatted("ui_notify(%d, %d, %d, %u), expected (5, TEXT_COUNT, info, 3000)", fake.notice_line1,
                     fake.notice_line2, fake.notice_kind, (unsigned)fake.notice_ms));
    reply_is("two_lines", "notice 5 0x20", "ok\n");
    expect((fake.notice_line1 == 5) && (fake.notice_line2 == 32) && (fake.notice_kind == UI_NOTICE_INFO),
           "two_lines", "lines 5 and 32");

    static const struct {
        const char *name;
        int kind;
    } KINDS[] = {{"info", UI_NOTICE_INFO}, {"tx", UI_NOTICE_TX},     {"ok", UI_NOTICE_OK},
                 {"error", UI_NOTICE_ERROR}, {"mail", UI_NOTICE_MAIL}, {"lock", UI_NOTICE_LOCK}};
    for (size_t i = 0; i < sizeof(KINDS) / sizeof(KINDS[0]); i++) {
        reply_is("kind", formatted("notice 1 2 %s", KINDS[i].name), "ok\n");
        expect((fake.notice_kind == KINDS[i].kind) && (fake.notice_ms == 3000), "kind",
               formatted("%s: kind %d", KINDS[i].name, fake.notice_kind));
    }
    reply_is("seconds", "notice 1 2 tx 10", "ok\n");
    expect((fake.notice_ms == 10000) && (fake.notice_shown_ms == 10000) && (fake.notice_kind == UI_NOTICE_TX),
           "seconds", "10 s");
    reply_is("seconds_max", "notice 1 2 ok 600", "ok\n"); // taken, and shown as long as a notice can be (ui.c)
    expect((fake.notice_ms == 600000) && (fake.notice_shown_ms == UI_NOTICE_MS_MAX), "seconds_max",
           formatted("600 s asked, %u ms shown", (unsigned)fake.notice_shown_ms));
    reply_is("text_max", "notice 0xffff", "ok\n");
    expect(fake.notice_line1 == 0xFFFF, "text_max", "line 0xFFFF");

    int notices = fake.notices;

    fake.posts = 0;
    refused("none", "notice", "error: args\n");
    refused("five", "notice 1 2 ok 3 4", "error: args\n");
    refused("line1", "notice 0x10000", "error: 0x10000\n");
    refused("line1_minus", "notice -1", "error: -1\n");
    refused("line2", "notice 1 x", "error: x\n");
    refused("kind_unknown", "notice 1 2 unlock", "error: unlock\n");
    refused("seconds_zero", "notice 1 2 ok 0", "error: 0\n");
    refused("seconds_over", "notice 1 2 ok 601", "error: 601\n");
    expect(fake.notices == notices, "refused", "no notice for the refused lines");
}

/* ---- set ---- */

static codeplug_channel_t vfo_start[2]; // the VFOs as fake_reset() makes them

static bool vfo_unchanged(int v)
{
    return memcmp(&fake.vfo[v], &vfo_start[v], sizeof(vfo_start[v])) == 0;
}

// The line's reply checked, and neither VFO changed by it
static void set_refused(const char *check, const char *line, const char *want)
{
    codeplug_channel_t before[2] = {fake.vfo[0], fake.vfo[1]};

    reply_is(check, line, want);
    expect(memcmp(before, fake.vfo, sizeof(before)) == 0, check, formatted("\"%s\" changed a VFO", line));
}

static void scenario_set_vfo(void)
{
    codeplug_channel_t *a = &fake.vfo[0];
    uint32_t delay = fake.delay_ms;

    reply_is("dmr", "set rx=14600000 tx=14660000 mode=DMR cc=1 ts=2", "ok\n");
    expect((a->rx_freq == 14600000) && (a->tx_freq == 14660000) && (a->mode == CODEPLUG_MODE_DMR) &&
           (codeplug_colour_code(a) == 1) && ((a->flag2 & 0x40) != 0), "dmr",
           formatted("VFO A: rx %u tx %u mode %u cc %u flag2 %02x", (unsigned)a->rx_freq, (unsigned)a->tx_freq,
                     a->mode, codeplug_colour_code(a), a->flag2));
    expect((a->sql == 5) && (a->rx_tone == CODEPLUG_CSS_NONE) && (a->libre_dmr_power == 0) && (a->flag4 == 0),
           "dmr_others", "the keys not given kept");
    expect((fake.posts == 1) && (fake.posted[0].type == UI_EVENT_DATA) && (fake.posted[0].what == UI_DATA_CLI_SET),
           "dmr_event", "one UI_DATA_CLI_SET event");
    expect((delay == 0) && (fake.set_taken_ms > 0) && (fake.delay_ms - fake.set_taken_ms >= 50), "tuned",
           formatted("ok %u ms after the screen took it, expected 50 (docs/cli.md: the radio tuned)",
                     (unsigned)(fake.delay_ms - fake.set_taken_ms)));
    expect((fake.vfo_marked[0] == 0) && (fake.dual_paths_changed == 0), "screen_vfo",
           "the VFO screen's own set: not the hook's (no mark, no dual watch paths)");
    expect(strstr(cli("state channel"), "on_rx=14600000\non_tx=14660000\non_name=\non_mode=DMR cc=1\n") != NULL,
           "state_after", "state channel: the radio on the values set");

    reply_is("ts1", "set ts=1", "ok\n");
    expect((a->flag2 & 0x40) == 0, "ts1", "timeslot 1");
    reply_is("power_sql_bw", "set power=10 sql=21 bw=25", "ok\n");
    expect((a->libre_dmr_power == 10) && (a->sql == 21) && (a->flag4 == 0x02), "power_sql_bw", "power 10 sql 21 25 kHz");
    reply_is("min", "set power=0 sql=0 bw=12.5 cc=0", "ok\n");
    expect((a->libre_dmr_power == 0) && (a->sql == 0) && (a->flag4 == 0) && (codeplug_colour_code(a) == 0), "min",
           "power 0 sql 0 12.5 kHz cc 0");
    reply_is("cc_max", "set cc=15", "ok\n");
    expect(codeplug_colour_code(a) == 15, "cc_max", "cc 15");

    reply_is("tones", "set mode=FM rx_tone=88.5 tx_tone=D023N", "ok\n");
    expect((a->mode == CODEPLUG_MODE_FM) && (a->rx_tone == 885) && (a->tx_tone == (TONES_DCS | 0x023)), "tones",
           formatted("rx_tone %04x tx_tone %04x", a->rx_tone, a->tx_tone));
    reply_is("tones2", "set rx_tone=D754I tx_tone=67", "ok\n");
    expect((a->rx_tone == (TONES_DCS | TONES_DCS_INVERTED | 0x754)) && (a->tx_tone == 670), "tones2",
           formatted("rx_tone %04x tx_tone %04x", a->rx_tone, a->tx_tone));
    reply_is("tones_edges", "set rx_tone=60 tx_tone=260.9", "ok\n");
    expect((a->rx_tone == 600) && (a->tx_tone == 2609), "tones_edges", "60.0 and 260.9 Hz");
    reply_is("tones_none", "set rx_tone=none tx_tone=none", "ok\n");
    expect((a->rx_tone == CODEPLUG_CSS_NONE) && (a->tx_tone == CODEPLUG_CSS_NONE), "tones_none", "no tones");
    reply_is("tones_dcs_added", "set rx_tone=D455N tx_tone=D036I", "ok\n"); // codes added by #378
    expect((a->rx_tone == (TONES_DCS | 0x455)) && (a->tx_tone == (TONES_DCS | TONES_DCS_INVERTED | 0x036)),
           "tones_dcs_added", "D455N / D036I stored");
    expect(strstr(cli("set rx_tone=D023N tx_tone=88.5"), "ok") &&
           strstr(cli("state channel"), "on_mode=FM rx_tone=D023N tx_tone=88.5\n"), "tone_round_trip",
           "a tone set reads back in the same words");

    // each mode's own value, in the mode it is given with
    reply_is("p25", "set mode=P25 nac=293", "ok\n");
    expect((a->mode == CODEPLUG_MODE_P25) && (codeplug_p25_nac(a) == 0x293), "p25", "NAC 293");
    reply_is("p25_max", "set nac=fff", "ok\n");
    expect(codeplug_p25_nac(a) == 0xFFF, "p25_max", "NAC FFF");
    reply_is("p25_zero", "set nac=0", "ok\n");
    expect(codeplug_p25_nac(a) == 0, "p25_zero", "NAC 0");
    reply_is("nxdn", "set mode=NXDN ran=63", "ok\n");
    expect((a->mode == CODEPLUG_MODE_NXDN) && (codeplug_nxdn_ran(a) == 63), "nxdn", "RAN 63");
    a->flag3 = 0x01; // rate= changes NXDN96's bit only (#510)
    reply_is("nxdn96", "set rate=96", "ok\n");
    expect(a->flag3 == (0x01 | CODEPLUG_FLAG3_NXDN96), "nxdn96", formatted("flag3 0x%02X", a->flag3));
    reply_is("nxdn48", "set rate=48", "ok\n");
    expect(a->flag3 == 0x01, "nxdn48", formatted("flag3 0x%02X", a->flag3));
    a->flag3 = 0;
    a->mode = CODEPLUG_MODE_FM;
    reply_is("nxdn96_with_mode", "set mode=NXDN rate=96", "ok\n");
    expect(codeplug_channel_nxdn96(a), "nxdn96_with_mode", "NXDN96");
    a->flag3 = 0;
    reply_is("m17", "set mode=M17 can=15", "ok\n");
    expect((a->mode == CODEPLUG_MODE_M17) && (codeplug_m17_can(a) == 15), "m17", "CAN 15");
    reply_is("ysf", "set mode=YSF dgid=99", "ok\n");
    expect((a->mode == CODEPLUG_MODE_YSF) && (codeplug_ysf_dgid(a) == 99), "ysf", "DG-ID 99");
    reply_is("ysf_in_mode", "set dgid=7", "ok\n"); // the mode the VFO has
    expect(codeplug_ysf_dgid(a) == 7, "ysf_in_mode", "DG-ID 7");

    static const struct {
        const char *word;
        uint8_t mode;
    } MODES[] = {{"FM", CODEPLUG_MODE_FM},     {"DMR", CODEPLUG_MODE_DMR},   {"AM", CODEPLUG_MODE_AM},
                 {"USB", CODEPLUG_MODE_USB},   {"LSB", CODEPLUG_MODE_LSB},   {"P25", CODEPLUG_MODE_P25},
                 {"NXDN", CODEPLUG_MODE_NXDN}, {"M17", CODEPLUG_MODE_M17},   {"YSF", CODEPLUG_MODE_YSF},
                 {"D-STAR", CODEPLUG_MODE_DSTAR}};
    for (size_t i = 0; i < sizeof(MODES) / sizeof(MODES[0]); i++) {
        reply_is("modes", formatted("set mode=%s", MODES[i].word), "ok\n");
        expect(a->mode == MODES[i].mode, "modes", formatted("mode=%s: mode %u", MODES[i].word, a->mode));
    }

    // the bands (codeplug.c): receive only aviation, VHF, 220, UHF edges
    reply_is("band_edges", "set rx=10800000 tx=52000000", "ok\n");
    expect((a->rx_freq == 10800000) && (a->tx_freq == 52000000), "band_edges", "108.000 and 520.000 MHz");
    expect(fake.vfo_marked[0] + fake.vfo_marked[1] == 0, "not_marked", "no VFO marked by the screen's own set");
}

static void scenario_set_refusals(void)
{
    set_refused("none", "set", "error: args\n");
    set_refused("unknown", "set foo=1", "error: foo=1\n");
    set_refused("no_value", "set rx", "error: rx\n");
    set_refused("prefix", "set rxx=14600000", "error: rxx=14600000\n");
    set_refused("vfo_prefix", "set vfoo=A rx=14600000", "error: vfoo=A\n");
    set_refused("rx_word", "set rx=abc", "error: abc\n");
    set_refused("rx_empty", "set rx=", "error: \n");
    set_refused("rx_band", "set rx=52000001", "error: rx\n");
    set_refused("rx_gap", "set rx=19000000", "error: rx\n");
    set_refused("tx_band", "set rx=14600000 tx=10799999", "error: tx\n");
    set_refused("rx_negative", "set rx=-14600000", "error: -14600000\n");
    set_refused("mode", "set mode=SSB", "error: mode=SSB\n");
    set_refused("mode_case", "set mode=fm", "error: mode=fm\n");
    set_refused("ts", "set ts=3", "error: 3\n");
    set_refused("ts0", "set ts=0", "error: 0\n");
    set_refused("power", "set power=11", "error: 11\n");
    set_refused("sql", "set sql=22", "error: 22\n");
    set_refused("bw", "set bw=20", "error: bw=20\n");
    set_refused("bw_unit", "set bw=25k", "error: bw=25k\n");
    set_refused("tone_low", "set rx_tone=59.9", "error: rx_tone=59.9\n");
    set_refused("tone_high", "set tx_tone=261", "error: tx_tone=261\n");
    set_refused("tone_hundredth", "set rx_tone=88.55", "error: rx_tone=88.55\n");
    set_refused("tone_dot", "set rx_tone=88.", "error: rx_tone=88.\n");
    set_refused("tone_word", "set rx_tone=off", "error: rx_tone=off\n");
    set_refused("dcs_octal", "set rx_tone=D028N", "error: rx_tone=D028N\n");
    set_refused("dcs_not_a_code", "set tx_tone=D457N", "error: tx_tone=D457N\n"); // octal, not a DCS code (#378)
    set_refused("dcs_polarity", "set tx_tone=D023X", "error: tx_tone=D023X\n");
    set_refused("dcs_short", "set tx_tone=D23N", "error: tx_tone=D23N\n");
    set_refused("dcs_case", "set tx_tone=d023N", "error: tx_tone=d023N\n");
    // the mode's own value belongs to the mode the channel will have (docs/cli.md: set mode=P25 cc=1 is error: cc)
    set_refused("cc_fm", "set cc=1", "error: cc\n");
    set_refused("cc_p25", "set mode=P25 cc=1", "error: cc\n");
    set_refused("nac_dmr", "set mode=DMR nac=293", "error: nac\n");
    set_refused("ran_m17", "set mode=M17 ran=1", "error: ran\n");
    set_refused("dgid_dstar", "set mode=D-STAR dgid=1", "error: dgid\n");
    set_refused("can_am", "set mode=AM can=1", "error: can\n");
    set_refused("cc_max", "set mode=DMR cc=16", "error: cc=16\n");
    set_refused("nac_max", "set mode=P25 nac=1000", "error: nac=1000\n");
    set_refused("nac_0x", "set mode=P25 nac=0x293", "error: nac=0x293\n");
    set_refused("nac_word", "set mode=P25 nac=29G", "error: nac=29G\n");
    set_refused("ran_max", "set mode=NXDN ran=64", "error: ran=64\n");
    set_refused("rate_fm", "set mode=FM rate=96", "error: rate=96\n"); // NXDN only
    set_refused("rate_value", "set mode=NXDN rate=64", "error: rate=64\n");
    set_refused("can_max", "set mode=M17 can=16", "error: can=16\n");
    set_refused("dgid_max", "set mode=YSF dgid=100", "error: dgid=100\n");
    set_refused("vfo_name", "set vfo=C rx=14600000", "error: vfo=C\n");
    set_refused("vfo_case", "set vfo=a rx=14600000", "error: vfo=a\n");
    // all checked first: one wrong word and nothing is set (docs/cli.md: error: nac=FFFF)
    set_refused("whole", "set rx=14600000 mode=P25 nac=FFFF", "error: nac=FFFF\n");
    set_refused("whole_last", "set rx=14600000 tx=14600000 mode=DMR ts=2 sql=9 bw=nine", "error: bw=nine\n");
    set_refused("vfo_only", "set vfo=B", "error: args\n");
    expect(vfo_unchanged(0) && vfo_unchanged(1), "unchanged", "the VFOs as at the start");
    expect(fake.delay_ms == 0, "no_wait", "a refused set does not wait for the UI");
    posts_are("no_event", 0);

    fake.no_radio_channel = true;
    set_refused("no_channel", "set rx=14600000", "error: channel\n");
}

// docs/cli.md: "nac: P25 NAC, hex, 0 .. FFF"; a word longer than the buffer it is copied to is still the word typed
static void scenario_set_nac_word(void)
{
    const char *got = cli("set mode=P25 nac=000000001zz");
    const codeplug_channel_t *a = &fake.vfo[0];

    if (!is_reply("error: nac=000000001zz\n") || !vfo_unchanged(0)) {
        bool cut = is_reply("ok\n") && (a->mode == CODEPLUG_MODE_P25) && (codeplug_p25_nac(a) == 0x001);

        fail(cut ? "nac_long_word" : "nac_other", "\"%s\", VFO A mode %u NAC %03X, expected error and FM",
             shown(got, 0), a->mode, codeplug_p25_nac(a));
    }
}

static void scenario_set_channel(void)
{
    codeplug_channel_t c;
    codeplug_channel_t stored;

    memset(&c, 0, sizeof(c));
    memset(&stored, 0, sizeof(stored));
    memset(c.name, 0xFF, sizeof(c.name));
    memcpy(c.name, "Simplex", 7);
    c.rx_freq = c.tx_freq = 14652000;
    c.mode = CODEPLUG_MODE_FM;
    c.rx_tone = c.tx_tone = CODEPLUG_CSS_NONE;
    if (!codeplug_write_channel(9, &c) || !codeplug_get_channel(9, &stored)) {
        fail("setup", "channel 9 not written");
        return;
    }
    fake.vfo_home = false;
    fake.top = &channel_screen;
    channel_screen_channel = 9;
    fake.channel = stored;
    fake_tune();

    reply_is("channel", "set rx=43350000 tx=43950000 mode=P25 nac=1f5", "ok\n");
    expect((fake.channel.rx_freq == 43350000) && (fake.channel.tx_freq == 43950000) &&
           (fake.channel.mode == CODEPLUG_MODE_P25) && (codeplug_p25_nac(&fake.channel) == 0x1F5), "channel",
           "the channel screen's channel set");
    expect(vfo_unchanged(0) && vfo_unchanged(1), "channel_vfos", "the VFOs untouched");

    codeplug_channel_t after;
    memset(&after, 0, sizeof(after)); // as stored: memcmp() compares the struct's padding too

    expect(codeplug_get_channel(9, &after) && (memcmp(&after, &stored, sizeof(after)) == 0), "codeplug_kept",
           "the codeplug never written (docs/cli.md: in RAM only)");
    const char *got = cli("state channel");

    expect(strstr(got, "channel=9\nname=Simplex\nrx=14652000\ntx=14652000\nmode=FM\n") &&
           strstr(got, "on_rx=43350000\non_tx=43950000\non_name=Simplex\non_mode=P25 NAC 1F5\n"), "state_after",
           formatted("state channel: the stored channel, the radio on the one set: \"%s\"", shown(got, 0)));
}

// Not on the channel or VFO screen: error: screen, and the set never lands later
static void scenario_set_not_home(void)
{
    fake.top = &list_screen;
    uint32_t delay = fake.delay_ms;

    set_refused("screen", "set rx=14600000", "error: screen\n");
    expect(fake.delay_ms - delay >= 400, "screen_wait", formatted("waited %u ms for the home screen",
                                                                  (unsigned)(fake.delay_ms - delay)));
    fake.top = &vfo_screen; // the home screen back, and a data event of another kind
    vTaskDelay(0);
    expect(!cli_apply_set(&fake.vfo[0]) && vfo_unchanged(0), "late", "the set refused is not applied later");

    // other events through main.c's hook and the home screen: nothing set
    reply_is("other_events", "key up", "ok\n");
    reply_is("other_events", "redraw", "ok\n");
    vTaskDelay(0);
    expect(vfo_unchanged(0) && vfo_unchanged(1), "other_events", "keys and other data events set nothing");

    fake.ui_running = false; // the UI task stuck
    set_refused("stuck", "set sql=9", "error: screen\n");
    fake.ui_running = true;
    vTaskDelay(0);
    expect(vfo_unchanged(0), "stuck_late", "the set refused is not applied when the UI task goes on");

    fake.post_fail_from = 1; // the queue full
    set_refused("busy", "set sql=9", "error: busy\n");
    fake.post_fail_from = 0;
    expect(!cli_apply_set(&fake.vfo[0]) && vfo_unchanged(0), "busy_late", "the set refused is not applied later");

    reply_is("then_ok", "set sql=9", "ok\n"); // and the next one is taken
    expect(fake.vfo[0].sql == 9, "then_ok", "squelch 9");
}

// set vfo=A|B: that VFO, whatever is shown, by main.c's hook; marked to be saved, the dual watch told
static void scenario_set_vfo_named(void)
{
    fake.top = &list_screen;
    reply_is("vfo_b", "set vfo=B rx=14600000 mode=DMR cc=2", "ok\n");
    expect((fake.vfo[1].rx_freq == 14600000) && (fake.vfo[1].mode == CODEPLUG_MODE_DMR) &&
           (codeplug_colour_code(&fake.vfo[1]) == 2), "vfo_b", "VFO B set");
    expect(vfo_unchanged(0), "vfo_a_kept", "VFO A untouched");
    expect((fake.vfo_marked[1] == 1) && (fake.vfo_marked[0] == 0) && (fake.dual_paths_changed == 1), "vfo_b_marked",
           formatted("marked A %d B %d, dual watch paths changed %d", fake.vfo_marked[0], fake.vfo_marked[1],
                     fake.dual_paths_changed));

    // the mode's value checked against that VFO's mode, not the radio's (VFO A, FM)
    reply_is("vfo_b_cc", "set vfo=B cc=5", "ok\n");
    expect(codeplug_colour_code(&fake.vfo[1]) == 5, "vfo_b_cc", "VFO B cc 5");
    set_refused("vfo_a_cc", "set vfo=A cc=5", "error: cc\n");

    // the VFO screen on top with A: B named is B's, not the screen's A
    fake.top = &vfo_screen;
    reply_is("vfo_b_home", "set vfo=B sql=1", "ok\n");
    expect((fake.vfo[1].sql == 1) && (fake.vfo[0].sql == 5), "vfo_b_home", "VFO B's squelch, not A's");
    reply_is("vfo_a", "set vfo=A rx=14400000", "ok\n");
    expect((fake.vfo[0].rx_freq == 14400000) && (fake.vfo_marked[0] == 1), "vfo_a", "VFO A set and marked");

    fake.ui_running = false;
    set_refused("stuck", "set vfo=B sql=2", "error: screen\n");
    fake.ui_running = true;
    vTaskDelay(0);
    expect(fake.vfo[1].sql == 1, "stuck_late", "the set refused is not applied when the UI task goes on");
}

static void scenario_dual(void)
{
    reply_is("on", "dual on", "ok\n"); // on, shown over the home screen
    expect(fake.dual.on && (fake.dual_sets == 1) && (fake.dual_shows == 1) && (fake.top == &dual_watch_screen), "on",
           "the dual watch on and shown");
    reply_is("off", "dual off", "ok\n"); // off, back to the home screen
    expect(!fake.dual.on && (fake.dual_sets == 2) && (fake.pops == 1) && (fake.top == &vfo_screen), "off",
           "the dual watch off, its screen closed");
    reply_is("off_again", "dual off", "ok\n");
    expect((fake.dual_sets == 2) && (fake.pops == 1), "off_again", "off already: nothing done");

    fake.top = &list_screen; // on from a menu: on, not shown over the menu
    reply_is("on_in_menu", "dual on", "ok\n");
    expect(fake.dual.on && (fake.dual_sets == 3) && (fake.dual_shows == 1) && (fake.top == &list_screen),
           "on_in_menu", "on, the menu left on top");
    reply_is("off_in_menu", "dual off", "ok\n");
    expect(!fake.dual.on && (fake.pops == 1) && (fake.top == &list_screen), "off_in_menu", "off, the menu not closed");

    fake.top = &channel_screen;
    fake.vfo_home = false;
    reply_is("on_channel", "dual on", "ok\n");
    expect((fake.dual_shows == 2) && (fake.top == &dual_watch_screen), "on_channel", "shown over the channel screen");

    int sets = fake.dual_sets;

    refused("none", "dual", "error: args\n");
    refused("word", "dual yes", "error: args\n");
    refused("two", "dual on off", "error: args\n");

    fake.ui_running = false; // not taken in time: busy, and not done later
    reply_is("stuck", "dual off", "error: busy\n");
    fake.ui_running = true;
    vTaskDelay(0);
    expect(fake.dual.on && (fake.dual_sets == sets), "stuck_late", "the dual off refused is not done later");
    fake.post_fail_from = 1;
    reply_is("full", "dual off", "error: busy\n");
    fake.post_fail_from = 0;
    vTaskDelay(0);
    expect(fake.dual.on && (fake.dual_sets == sets), "full_late", "the dual off refused is not done later");
}

/* ---- The radio's commands ---- */

static void scenario_aprs(void)
{
    reply_is("beacon", "aprs beacon", "ok\n"); // 400 bits of HDLC flags at 1200 baud, on the channel
    bool flags = true;

    for (int i = 0; i < 50; i++) {
        flags = flags && (fake.aprs_bits[i] == 0x7E);
    }
    expect((fake.aprs_sends == 1) && (fake.aprs_bit_count == 400) && flags && !fake.aprs_baud300 &&
           (fake.aprs_frequency == 0), "beacon", "400 bits of 0x7E, 1200 baud, on the channel");
    reply_is("beacon_freq", "aprs beacon 14439000", "ok\n");
    expect(fake.aprs_frequency == 14439000, "beacon_freq", "on 144.390 MHz");
    fake.aprs_result = 0;
    reply_is("beacon_refused", "aprs beacon", "error: refused\n");
    refused("beacon_two", "aprs beacon 1 2", "error: args\n");
    refused("beacon_word", "aprs beacon 2m", "error: 2m\n");
    refused("beacon_minus", "aprs beacon -1", "error: -1\n");
    expect(fake.aprs_sends == 3, "beacon_sends", "only the three good lines sent");

    // a whole APRS frame for the receiver's tests (#381): aprs.c's test frame, on FREQ or (0) the channel
    fake.aprs_result = 7;
    reply_is("beacon_frame", "aprs beacon 14439000 frame", "ok\n");
    expect((fake.aprs_sends == 4) && (fake.aprs_bit_count == 24) && !memcmp(fake.aprs_bits, fake_aprs_test_frame, 3) &&
           !fake.aprs_baud300 && (fake.aprs_frequency == 14439000), "beacon_frame",
           formatted("%u bits on %u, expected the test frame's 24 on 14439000", fake.aprs_bit_count,
                     (unsigned)fake.aprs_frequency));
    reply_is("beacon_frame_channel", "aprs beacon 0 frame", "ok\n");
    expect((fake.aprs_sends == 5) && (fake.aprs_bit_count == 24) && (fake.aprs_frequency == 0), "beacon_frame_channel",
           "the test frame on the channel");
    expect(fake.aprs_test_flags == 32, "beacon_frame_flags", "32 flags before the frame when none are given");
    reply_is("beacon_frame_flags_given", "aprs beacon 14439000 frame 8", "ok\n");
    expect((fake.aprs_sends == 6) && (fake.aprs_test_flags == 8), "beacon_frame_flags_given", "8 flags asked for");
    reply_is("beacon_frame_flags_max", "aprs beacon 0 frame 64", "ok\n");
    expect(fake.aprs_test_flags == 64, "beacon_frame_flags_max", "64 flags, the most");
    refused("beacon_frame_flags_0", "aprs beacon 0 frame 0", "error: 0\n");
    refused("beacon_frame_flags_65", "aprs beacon 0 frame 65", "error: 65\n");
    refused("beacon_frame_flags_extra", "aprs beacon 0 frame 8 9", "error: args\n");
    expect(fake.aprs_sends == 7, "beacon_frame_flags_refused", "no frame sent for a refused line");
    refused("beacon_frame_alone", "aprs beacon frame", "error: frame\n");
    refused("beacon_frame_word", "aprs beacon 14439000 flags", "error: args\n");
    // #475: a third word after "frame" is FLAGS, 1 the fewest
    reply_is("beacon_frame_flags_min", "aprs beacon 14439000 frame 1", "ok\n");
    expect((fake.aprs_sends == 8) && (fake.aprs_test_flags == 1), "beacon_frame_flags_min", "1 flag, the fewest");

    // aprs rx on|off: the receiver on any FM channel, in RAM (#381)
    reply_is("rx_on", "aprs rx on", "ok\n");
    expect((fake.aprs_rx_calls == 1) && (fake.aprs_rx_who == RADIO_APRS_RX_CABLE) && fake.aprs_rx_on, "rx_on",
           "the cable's receiver request on");
    reply_is("rx_off", "aprs rx off", "ok\n");
    expect((fake.aprs_rx_calls == 2) && (fake.aprs_rx_who == RADIO_APRS_RX_CABLE) && !fake.aprs_rx_on, "rx_off",
           "the cable's receiver request off");
    refused("rx_none", "aprs rx", "error: args\n");
    refused("rx_word", "aprs rx yes", "error: args\n");
    refused("rx_two", "aprs rx on off", "error: args\n");
    refused("rx_case", "aprs rx ON", "error: args\n");
    expect(fake.aprs_rx_calls == 2, "rx_kept", "refused: the receiver not asked");

    fake.aprs_lat = 437000000;
    fake.aprs_lon = -794000000;
    extra_options_set_aprs_dmr_gateway(310999);
    expect(codeplug_set_dmr_id(3021234), "setup", "the radio's DMR ID written");
    reply_is("position", "aprs position", "ok\n");
    expect((fake.positions == 1) && (fake.position_lat == 437000000) && (fake.position_lon == -794000000) &&
           (fake.position_speed == APRS_DMR_SPEED_UNKNOWN) && (fake.position_course == APRS_DMR_COURSE_UNKNOWN) &&
           (fake.position_gateway == 310999) && (fake.position_id == 3021234), "position",
           formatted("position %d %d speed %u course %u to %u from %u", fake.position_lat, fake.position_lon,
                     fake.position_speed, fake.position_course, (unsigned)fake.position_gateway,
                     (unsigned)fake.position_id));
    fake.position_result = false;
    reply_is("position_refused", "aprs position", "error: refused\n");

    // the options' own (extra_options.c): saved, read back as at power on
    reply_is("gateway", "aprs gateway 3100999", "ok\n");
    extra_options_load();
    expect(extra_options_aprs_dmr_gateway() == 3100999, "gateway", "gateway 3100999 saved");
    expect(strstr(cli("state aprs"), "\naprs_gateway=3100999\n") != NULL, "gateway", "state aprs: the gateway");
    reply_is("gateway_min", "aprs gateway 1", "ok\n");
    extra_options_load();
    expect(extra_options_aprs_dmr_gateway() == 1, "gateway_min", "gateway 1");
    reply_is("gateway_zero", "aprs gateway 0", "error: 0\n");
    reply_is("gateway_max", "aprs gateway 16777216", "error: 16777216\n");
    reply_is("gateway_none", "aprs gateway", "error: args\n");
    reply_is("gateway_two", "aprs gateway 1 2", "error: args\n");
    expect(extra_options_aprs_dmr_gateway() == 1, "gateway_kept", "refused: nothing saved");

    static const struct {
        const char *word;
        uint8_t via;
    } VIA[] = {{"dmr", APRS_VIA_DMR}, {"both", APRS_VIA_BOTH}, {"afsk", APRS_VIA_AFSK}};
    for (size_t i = 0; i < 3; i++) {
        reply_is("via", formatted("aprs via %s", VIA[i].word), "ok\n");
        extra_options_load();
        expect(extra_options_aprs_via() == VIA[i].via, "via",
               formatted("via %s: %u after a restart", VIA[i].word, extra_options_aprs_via()));
    }
    reply_is("via_unknown", "aprs via rf", "error: args\n");
    reply_is("via_none", "aprs via", "error: args\n");
    reply_is("via_two", "aprs via dmr afsk", "error: args\n");
    expect(extra_options_aprs_via() == APRS_VIA_AFSK, "via_kept", "refused: nothing saved");
    posts_are("posts", 0);
}

static void scenario_sms(void)
{
    // the formats of dmr_sms.h (0 Hytera, 1 Motorola, 2 DMR), saved in the options
    reply_is("format", "sms format 2", "ok\n");
    extra_options_load();
    expect(extra_options_sms_format() == DMR_SMS_DMR, "format", "format 2 saved");
    reply_is("format_zero", "sms format 0", "ok\n");
    extra_options_load();
    expect(extra_options_sms_format() == DMR_SMS_HYTERA, "format_zero", "format 0 saved");
    reply_is("format_unknown", "sms format 3", "error: refused\n"); // a number, not a format: not taken
    reply_is("format_max", "sms format 255", "error: refused\n");
    reply_is("format_over", "sms format 256", "error: 256\n");
    reply_is("format_none", "sms format", "error: args\n");
    reply_is("format_two", "sms format 1 2", "error: args\n");
    extra_options_load();
    expect(extra_options_sms_format() == DMR_SMS_HYTERA, "format_kept", "the refused lines saved nothing");

    reply_is("private", "sms send 3021234 private hello  there", "ok\n");
    expect((fake.sms_sends == 1) && (fake.sms_dst == 3021234) && !fake.sms_group && (strcmp(fake.sms_m17, "") == 0) &&
           (strcmp(fake.sms_text, "hello there") == 0), "private",
           formatted("sent to %u group %d m17 \"%s\": \"%s\"", (unsigned)fake.sms_dst, fake.sms_group, fake.sms_m17,
                     fake.sms_text));
    reply_is("group", "sms send 91 group CQ", "ok\n");
    expect((fake.sms_dst == 91) && fake.sms_group && (strcmp(fake.sms_text, "CQ") == 0), "group", "to TG 91: CQ");
    reply_is("max_id", "sms send 16777215 group x", "ok\n");
    expect(fake.sms_dst == 0xFFFFFF, "max_id", "to 16777215");

    // more words than a command takes in its arguments (16): the text is still whole
    reply_is("many_words", "sms send 1 group a b c d e f g h i j k l m n o p q r s t", "ok\n");
    expect(strcmp(fake.sms_text, "a b c d e f g h i j k l m n o p q r s t") == 0, "many_words",
           formatted("the text sent: \"%s\"", fake.sms_text));
    // SMS_CHARS (140) characters sent whole; one more is the text messages' to refuse, and it gets it whole
    char line[300];
    char words[200];

    memset(words, 'w', 141);
    words[140] = '\0';
    snprintf(line, sizeof(line), "sms send 1 private %s", words);
    reply_is("long_text", line, "ok\n");
    expect(strcmp(fake.sms_text, words) == 0, "long_text", "140 characters sent whole");
    words[140] = 'w';
    words[141] = '\0';
    snprintf(line, sizeof(line), "sms send 1 private %s", words);
    reply_is("too_long", line, "error: refused\n");
    expect(strcmp(fake.sms_text, words) == 0, "too_long", "141 characters given whole to sms_send()");

    fake.sms_result = false;
    reply_is("refused", "sms send 1 group hi", "error: refused\n");
    fake.sms_result = true;
    int sends = fake.sms_sends;

    reply_is("id_zero", "sms send 0 group hi", "error: 0\n");
    reply_is("id_over", "sms send 16777216 group hi", "error: 16777216\n");
    reply_is("id_word", "sms send tg91 group hi", "error: tg91\n");
    reply_is("kind", "sms send 1 all hi", "error: args\n");
    reply_is("no_text", "sms send 1 group", "error: args\n");
    reply_is("none", "sms send", "error: args\n");
    expect(fake.sms_sends == sends, "not_sent", "the refused lines sent nothing");
}

// sms_send() takes up to SMS_CHARS (140) characters of UTF-8 (sms.h); the command line hands it the text typed
static void scenario_sms_utf8(void)
{
    char words[256] = "";
    char line[300];

    for (int i = 0; i < 70; i++) { // 70 characters, 210 octets
        strcat(words, "\xe4\xbd\xa0");
    }
    snprintf(line, sizeof(line), "sms send 1 private %s", words);
    const char *got = cli(line);

    if ((strcmp(fake.sms_text, words) != 0) || !is_reply("ok\n") || (fake.sms_sends != 1)) {
        bool cut = (strlen(fake.sms_text) == 199) && (strncmp(fake.sms_text, words, 199) == 0) && is_reply("ok\n") &&
                   (fake.sms_sends == 1);

        fail(cut ? "utf8_text" : "utf8_other", "70 characters of 3 octets: %u octets reached sms_send(), reply \"%s\"",
             (unsigned)strlen(fake.sms_text), shown(got, 0));
    }
}

static void scenario_data(void)
{
    fake.now_ms = 1000;
    reply_is("data", "data 500", "ok\n");
    const radio_data_t *b = fake.data_burst;

    expect((fake.data_sends == 1) && b && b->start && b->sending && b->failed && b->cancel, "data",
           "a burst with its four functions given to the radio task");
    if (b) {
        fake.now_ms = 2000; // the radio task starts it later
        bool started = b->start();

        fake.now_ms = 2499;
        bool sending = b->sending();

        fake.now_ms = 2500;
        expect(started && sending && !b->sending() && !b->failed(), "data_timing",
               "sending for 500 ms from its start, not failed");
        b->cancel();
    }
    reply_is("data_fail", "data 1 fail", "ok\n");
    b = fake.data_burst;
    expect(b && b->start() && b->failed(), "data_fail", "the burst fails");
    reply_is("data_max", "data 60000", "ok\n");
    fake.data_result = 0;
    reply_is("refused", "data 5", "error: refused\n");
    int sends = fake.data_sends;

    reply_is("zero", "data 0", "error: 0\n");
    reply_is("over", "data 60001", "error: 60001\n");
    reply_is("word", "data 5 ok", "error: args\n");
    reply_is("none", "data", "error: args\n");
    reply_is("three", "data 5 fail now", "error: args\n");
    expect(fake.data_sends == sends, "not_sent", "the refused lines sent nothing");
}

/* ---- The debug commands ---- */

#define LOW_SIZE 0x4000
#define SKIPPED  3 // exit status: the scenario could not run here (test_cli.py)

static uint16_t u16_at(const uint8_t *p)
{
    uint16_t v;

    memcpy(&v, p, sizeof(v));
    return v;
}

static uint32_t u32_at(const uint8_t *p)
{
    uint32_t v;

    memcpy(&v, p, sizeof(v));
    return v;
}

static void u32_put(uint8_t *p, uint32_t v)
{
    memcpy(p, &v, sizeof(v));
}

static uint8_t *low;      // memory the 32-bit addresses reach
static unsigned long at0; // its address

static bool low_memory(void)
{
    low = cli_low_memory(LOW_SIZE);
    if (!low || ((uintptr_t)low > 0xFFFFFFFFu - LOW_SIZE)) { // test_cli.py skips the scenario
        printf("SKIP no memory below 4 GB from this system for the debug commands' 32-bit addresses\n");
        exit(SKIPPED);
    }
    at0 = (unsigned long)(uintptr_t)low;
    for (int i = 0; i < LOW_SIZE; i++) {
        low[i] = (uint8_t)(i * 7 + 3);
    }
    return true;
}

static void scenario_mem(void)
{
    if (!low_memory()) {
        return;
    }
    // mem read: the bytes as they are, up to the reply's room (CABLE_LINK_BUFFER_SIZE less the 4 header octets)
    cli(formatted("mem read 0x%lx 16", at0 + 0x100));
    expect((replied == 16) && (memcmp(answer, &low[0x100], 16) == 0), "read", "16 octets as they are");
    cli(formatted("mem read %lu %d", at0, CABLE_LINK_BUFFER_SIZE - 4));
    expect((replied == CABLE_LINK_BUFFER_SIZE - 4) && (memcmp(answer, low, replied) == 0), "read_max",
           formatted("the whole room: %u octets", (unsigned)replied));
    reply_is("read_over", formatted("mem read %lu %d", at0, CABLE_LINK_BUFFER_SIZE - 3),
             formatted("error: %d\n", CABLE_LINK_BUFFER_SIZE - 3));
    reply_is("read_zero", formatted("mem read %lu 0", at0), "error: 0\n");
    reply_is("read_args", formatted("mem read %lu", at0), "error: args\n");
    reply_is("read_address", "mem read 0x1g 4", "error: 0x1g\n");

    // mem write: hex digits, either case, to their bytes; nothing else touched
    reply_is("write", formatted("mem write 0x%lx 0102fFA0", at0 + 0x200), "ok\n");
    expect((low[0x200] == 0x01) && (low[0x201] == 0x02) && (low[0x202] == 0xFF) && (low[0x203] == 0xA0) &&
           (low[0x1FF] == (uint8_t)(0x1FF * 7 + 3)) && (low[0x204] == (uint8_t)(0x204 * 7 + 3)), "write",
           "01 02 ff a0 written, the neighbours kept");
    uint8_t before[16];

    memcpy(before, &low[0x300], sizeof(before));
    reply_is("write_odd", formatted("mem write 0x%lx 012", at0 + 0x300), "error: hex\n");
    reply_is("write_digit", formatted("mem write 0x%lx 01zz", at0 + 0x300), "error: hex\n");
    reply_is("write_prefix", formatted("mem write 0x%lx 0x01", at0 + 0x300), "error: hex\n");
    reply_is("write_args", formatted("mem write 0x%lx", at0 + 0x300), "error: args\n");
    expect(memcmp(before, &low[0x300], sizeof(before)) == 0, "write_refused", "the refused writes wrote nothing");

    // mem get / set / bits: one value of 8, 16 or 32 bits, read and written as the host's own integers
    u32_put(&low[0x400], 0x12345678);
    reply_is("get1", formatted("mem get 0x%lx 1", at0 + 0x400), formatted("value=0x%x\n", low[0x400]));
    reply_is("get2", formatted("mem get 0x%lx 2", at0 + 0x400), formatted("value=0x%x\n", u16_at(&low[0x400])));
    reply_is("get4", formatted("mem get 0x%lx 4", at0 + 0x400), "value=0x12345678\n");
    reply_is("get_width3", formatted("mem get 0x%lx 3", at0 + 0x400), "error: 3\n");
    reply_is("get_width0", formatted("mem get 0x%lx 0", at0 + 0x400), "error: 0\n");
    reply_is("get_width8", formatted("mem get 0x%lx 8", at0 + 0x400), "error: 8\n");
    reply_is("get_args", formatted("mem get 0x%lx", at0 + 0x400), "error: args\n");

    reply_is("set2", formatted("mem set 0x%lx 2 0xbeef", at0 + 0x410), "value=0xbeef\n");
    expect((u16_at(&low[0x410]) == 0xBEEF) && (low[0x412] == (uint8_t)(0x412 * 7 + 3)) &&
               (low[0x40F] == (uint8_t)(0x40F * 7 + 3)), "set2", "two octets written");
    reply_is("set1_cut", formatted("mem set 0x%lx 1 0x1ff", at0 + 0x418), "value=0xff\n");
    expect((low[0x418] == 0xFF) && (low[0x419] == (uint8_t)(0x419 * 7 + 3)), "set1_cut", "one octet written");
    reply_is("set4", formatted("mem set 0x%lx 4 4294967295", at0 + 0x420), "value=0xffffffff\n");
    expect(u32_at(&low[0x420]) == 0xFFFFFFFFu, "set4", "four octets written");
    reply_is("set_width", formatted("mem set 0x%lx 3 1", at0 + 0x430), "error: 3\n");
    reply_is("set_value", formatted("mem set 0x%lx 4 -1", at0 + 0x430), "error: -1\n");
    reply_is("set_args", formatted("mem set 0x%lx 4", at0 + 0x430), "error: args\n");

    u32_put(&low[0x440], 0x0000F00F);
    u32_put(&low[0x444], 0);
    reply_is("bits", formatted("mem bits 0x%lx 4 0x0000ff00 0x0000a500", at0 + 0x440), "old=0xf00f\nnew=0xa50f\n");
    expect(u32_at(&low[0x440]) == 0xA50F, "bits", "only the mask's bits changed");
    reply_is("bits1", formatted("mem bits 0x%lx 1 0x0f 0xff", at0 + 0x444), "old=0x0\nnew=0xf\n");
    expect(memcmp(&low[0x444], "\x0f\x00\x00\x00", 4) == 0, "bits1", "one octet changed");
    reply_is("bits_args", formatted("mem bits 0x%lx 4 1", at0 + 0x440), "error: args\n");
    reply_is("bits_mask", formatted("mem bits 0x%lx 4 m 1", at0 + 0x440), "error: m\n");
    expect(u32_at(&low[0x440]) == 0xA50F, "bits_refused", "the refused lines changed nothing");
}

// A number past 32 bits (cli.h: "an unsigned 32-bit number"): refused, as one past a command's limit is. The radio's
// strtoul() saturates it at 0xFFFFFFFF (cli_long32.h gives a 64-bit host the radio's)
static void scenario_unsigned_range(void)
{
    low_memory();
    u32_put(&low[0x500], 0x11223344);

    const char *got = cli(formatted("mem set 0x%lx 4 4294967296", at0 + 0x500));

    if (!is_reply("error: 4294967296\n") || (u32_at(&low[0x500]) != 0x11223344)) {
        bool saturated = is_reply("value=0xffffffff\n") && (u32_at(&low[0x500]) == 0xFFFFFFFFu);

        fail(saturated ? "unsigned_range" : "unsigned_other", "mem set ADDR 4 4294967296: \"%s\", memory %08x",
             shown(got, 0), (unsigned)u32_at(&low[0x500]));
    }
}

// A signed number past 31 bits, where the limit is the largest: the radio's strtol() saturates it at 0x7FFFFFFF, which
// is still refused (no band there): nothing sent, nothing set
static void scenario_number_range(void)
{
    const char *got = cli("aprs beacon 2147483648");

    // either refused as a number (the radio never asked), or saturated and refused by the radio (asked once)
    expect((is_reply("error: 2147483648\n") && (fake.aprs_sends == 0)) ||
               (is_reply("error: refused\n") && (fake.aprs_sends == 1) && (fake.aprs_frequency == 0x7FFFFFFF)),
           "beacon", formatted("aprs beacon 2147483648: \"%s\", %d asked", shown(got, 0), fake.aprs_sends));
    got = cli("set rx=2147483648");
    expect((is_reply("error: rx\n") || is_reply("error: 2147483648\n")) && vfo_unchanged(0) && (fake.posts == 0),
           "set_rx", formatted("set rx=2147483648: \"%s\"", shown(got, 0)));
    got = cli("knob -2147483649");
    expect(is_reply("error: -2147483649\n") && (fake.posts == 0), "knob",
           formatted("knob -2147483649: \"%s\"", shown(got, 0)));
}

// strtol() / strtoul() as C has them with a 32-bit long (cli_long32.h's on a 64-bit host, the library's on Windows)
static void scenario_long32(void)
{
    static const struct {
        const char *word;
        unsigned long value;
        int used; // octets converted; 0: none (end at the word)
        bool range;
    } U[] = {
        {"-+1", 0, 0, false},           {"+-1", 0, 0, false},          {"\r-1", 0xFFFFFFFFUL, 3, false},
        {" \t+0x10", 16, 7, false},     {"4294967295", 0xFFFFFFFFUL, 10, false},
        {"4294967296", 0xFFFFFFFFUL, 10, true}, {"-4294967296", 0xFFFFFFFFUL, 11, true},
        {"-4294967295", 1, 11, false},  {"x1", 0, 0, false},           {"12z", 12, 2, false},
    };
    for (size_t i = 0; i < sizeof(U) / sizeof(U[0]); i++) {
        char *end;

        errno = 0;
        unsigned long v = strtoul(U[i].word, &end, 0);
        bool range = (errno == ERANGE);

        expect((v == U[i].value) && (end == U[i].word + U[i].used) && (range == U[i].range), "strtoul",
               formatted("strtoul(\"%s\"): %lx, %d used, ERANGE %d", shown(U[i].word, 0), v,
                         (int)(end - U[i].word), range));
    }
    errno = 0;
    expect((strtoul("123", NULL, 10) == 123) && (errno == 0), "strtoul_no_end", "strtoul(\"123\", NULL, 10): 123");
#if LONG_MAX > 0x7FFFFFFFL // cli_long32.h's (Windows' C library may stop the program on a base it refuses)
    errno = 0;
    expect((strtoul("123", NULL, 1) == 0) && (errno == EINVAL), "strtoul_base", "base 1: 0 and EINVAL");
#endif
    static const struct {
        const char *word;
        long value;
        int used;
        bool range;
    } S[] = {
        {"2147483647", 2147483647L, 10, false},  {"2147483648", 2147483647L, 10, true},
        {"-2147483648", -2147483647L - 1, 11, false}, {"-2147483649", -2147483647L - 1, 11, true},
        {" +5", 5, 3, false},  {"-+5", 0, 0, false},  {"010", 8, 3, false},
    };
    for (size_t i = 0; i < sizeof(S) / sizeof(S[0]); i++) {
        char *end;

        errno = 0;
        long v = strtol(S[i].word, &end, 0);
        bool range = (errno == ERANGE);

        expect((v == S[i].value) && (end == S[i].word + S[i].used) && (range == S[i].range), "strtol",
               formatted("strtol(\"%s\"): %ld, %d used, ERANGE %d", shown(S[i].word, 0), v, (int)(end - S[i].word),
                         range));
    }
}

// aprs gateway ID: 1 .. 16777215 taken (docs/cli.md: the gateway's DMR ID)
static void scenario_aprs_gateway_all_ones(void)
{
    const char *got = cli("aprs gateway 16777215");
    uint32_t now = extra_options_aprs_dmr_gateway();

    if (!((is_reply("ok\n") && (now == 0xFFFFFF)) || (is_reply("error: 16777215\n") && (now == APRS_DMR_GATEWAY_DEFAULT)))) {
        bool lost = is_reply("ok\n") && (now == APRS_DMR_GATEWAY_DEFAULT);

        fail(lost ? "gateway_all_ones" : "gateway_other", "aprs gateway 16777215: \"%s\", the gateway reads %u",
             shown(got, 0), (unsigned)now);
    }
}

// call: only its refusals (a call runs code at an address of the radio's firmware)
static void scenario_call(void)
{
    reply_is("none", "call", "error: args\n");
    reply_is("six", "call 1 2 3 4 5 6", "error: args\n");
    reply_is("address", "call main", "error: main\n");
    reply_is("argument", "call 0x1000 1 2 r3", "error: r3\n");
    reply_is("negative", "call 0x1000 -1", "error: -1\n");
}

static void scenario_fd_read(void)
{
    reply_is("one", "fd read 0x10", "10=a510\n");
    // past 0x7f: the read command of the register 0x80 lower (trx_spi.c sets bit 7), labelled as asked
    reply_is("two", "fd read 0xfe 2", "fe=a57e\nff=a57f\n");
    expect((fake.spi_reads == 3) && (fake.spi_first == 0x90) && (fake.spi_last == 0xFF), "reads",
           formatted("%d reads, the first command %02x, the last %02x", fake.spi_reads, fake.spi_first,
                     fake.spi_last));
    fake.spi_reads = 0;
    const char *got = cli("fd read 0 16");

    expect((fake.spi_reads == 16) && (strncmp(got, "00=a500\n01=a501\n", 16) == 0) &&
           (strcmp(got + 15 * 8, "0f=a50f\n") == 0), "sixteen", formatted("fd read 0 16: \"%s\"", shown(got, 0)));
    fake.spi_reads = 0;
    reply_is("past_end", "fd read 0xff 2", "error: 2\n");
    reply_is("count_zero", "fd read 0 0", "error: 0\n");
    reply_is("first_over", "fd read 0x100", "error: 0x100\n");
    reply_is("none", "fd read", "error: args\n");
    reply_is("three", "fd read 1 2 3", "error: args\n");
    expect(fake.spi_reads == 0, "refused", "the refused lines read nothing");
}

// fd read FIRST COUNT, docs/cli.md: "XX=YYYY lines"; COUNT may be 256, the reply has room for 191 of them
static void scenario_fd_read_all(void)
{
    static char all[256 * 8 + 1]; // every register's line: what a fix gives, or the COUNT refused
    static char cut[192 * 8];     // the fault: 191 lines, then "bf=" (the reply's 1531 octets)
    const char *got = cli("fd read 0 256");

    for (int r = 0; r < 256; r++) {
        snprintf(&all[r * 8], 9, "%02x=a5%02x\n", r, r & 0x7F); // the chip reads the low 7 bits (trx_spi.c)
    }
    memcpy(cut, all, 191 * 8);
    strcpy(&cut[191 * 8], "bf=");
    if (!is_reply(all) && !is_reply("error: 256\n")) {
        fail(is_reply(cut) ? "fd_read_all" : "fd_read_other", "fd read 0 256: %u octets, ending \"%s\"",
             (unsigned)replied, shown(got + (replied > 12 ? replied - 12 : 0), 0));
    }
}

static void scenario_fm(void)
{
    fake.fm_reg[2] = 0xC001;
    reply_is("read", "fm read 2", "value=0xc001\n");
    reply_is("write", "fm write 0x05 0x88af", "ok\n");
    expect((fake.fm_reg[5] == 0x88AF) && (fake.fm_writes == 1), "write", "register 5 written 0x88af");
    reply_is("write_max", "fm write 0xff 65535", "ok\n");
    expect((fake.fm_reg[0xFF] == 0xFFFF) && (fake.fm_reg[0x7F] == 0), "write_max", "register 0xff written, not 0x7f");
    reply_is("value_over", "fm write 5 0x10000", "error: 0x10000\n");
    reply_is("reg_over", "fm write 256 1", "error: 256\n");
    reply_is("write_args", "fm write 5", "error: args\n");
    reply_is("read_args", "fm read", "error: args\n");
    expect((fake.fm_writes == 2) && (fake.fm_reads == 1), "refused", "the refused lines reached no register");
    fake.fm_ok = false; // no answer from the chip
    reply_is("read_i2c", "fm read 2", "error: i2c\n");
    reply_is("write_i2c", "fm write 2 1", "error: i2c\n");
}

/* ---- The SSB transmit tests (#481, docs/cli.md "ssb tone|env|wave|fm|off"): the test handed to the radio ---- */

// The test the radio was last handed is want, field for field; pa_pin is the radio's to fill in, left 0
static void ssb_is(const char *check, const ssb_tx_test_t *want)
{
    const ssb_tx_test_t *got = &fake.ssb;

    if ((got->tone1_hz != want->tone1_hz) || (got->tone2_hz != want->tone2_hz) || (got->lsb != want->lsb) ||
        (got->peak != want->peak) || (got->env_lo != want->env_lo) || (got->env_hi != want->env_hi) ||
        (got->pa_pin != 0) || (got->mic != want->mic) || (got->wave != want->wave) || (got->fm_amp != want->fm_amp)) {
        fail(check, "test tones %u %u lsb %d peak %u env %u..%u pin %u mic %d wave %d fm_amp %u, expected tones %u %u "
             "lsb %d peak %u env %u..%u pin 0 mic %d wave %d fm_amp %u", got->tone1_hz, got->tone2_hz, got->lsb,
             got->peak, got->env_lo, got->env_hi, (unsigned)got->pa_pin, got->mic, got->wave, got->fm_amp,
             want->tone1_hz, want->tone2_hz, want->lsb, want->peak, want->env_lo, want->env_hi, want->mic, want->wave,
             want->fm_amp);
    }
}

// A line taken: ok, one test handed over, not "off", nothing posted to the UI
static void ssb_taken(const char *check, const char *line, const ssb_tx_test_t *want)
{
    int calls = fake.ssb_calls;

    refused(check, line, "ok\n");
    expect((fake.ssb_calls == calls + 1) && !fake.ssb_off, check, formatted("\"%s\": one test handed over", line));
    ssb_is(check, want);
}

// A line refused before the radio: its error, the radio not asked
static void ssb_not_asked(const char *check, const char *line, const char *want)
{
    int calls = fake.ssb_calls;

    refused(check, line, want);
    expect(fake.ssb_calls == calls, check, formatted("\"%s\": the radio not asked", line));
}

// PEAK as ssb_tx.h's peak: Q15 of the PA curve's top, 100 % its 32767
static uint16_t q15_percent(int percent)
{
    return (uint16_t)((percent * 32767) / 100);
}

// The Hz limits are not in docs/cli.md: 50 .. 3500 for a tone (0: no second one), 1 .. 3500 for the other tests'
static void scenario_ssb_tone(void)
{
    ssb_taken("tone_two", "ssb tone 700 1900 usb 50",
              &(ssb_tx_test_t){.tone1_hz = 700, .tone2_hz = 1900, .peak = q15_percent(50)});
    ssb_taken("tone_one", "ssb tone 1000 0 lsb 100",
              &(ssb_tx_test_t){.tone1_hz = 1000, .lsb = true, .peak = 32767});
    ssb_taken("tone_limits", "ssb tone 50 3500 usb 1",
              &(ssb_tx_test_t){.tone1_hz = 50, .tone2_hz = 3500, .peak = q15_percent(1)});
    ssb_taken("tone_hex", "ssb tone 0x3e8 0 usb 0x64", &(ssb_tx_test_t){.tone1_hz = 1000, .peak = 32767});
    ssb_not_asked("tone_low", "ssb tone 49 0 usb 50", "error: 49\n");
    ssb_not_asked("tone_high", "ssb tone 3501 0 usb 50", "error: 3501\n");
    ssb_not_asked("tone2_high", "ssb tone 1000 3501 usb 50", "error: 3501\n");
    ssb_not_asked("tone2_minus", "ssb tone 1000 -1 usb 50", "error: -1\n");
    ssb_not_asked("tone_side", "ssb tone 1000 0 am 50", "error: am\n");
    ssb_not_asked("tone_side_case", "ssb tone 1000 0 USB 50", "error: USB\n");
    ssb_not_asked("tone_peak_0", "ssb tone 1000 0 usb 0", "error: 0\n");
    ssb_not_asked("tone_peak_101", "ssb tone 1000 0 usb 101", "error: 101\n");
    ssb_not_asked("tone_peak_word", "ssb tone 1000 0 usb half", "error: half\n");
    ssb_not_asked("tone_short", "ssb tone 1000 0 usb", "error: args\n");
    ssb_not_asked("tone_long", "ssb tone 1000 0 usb 50 1", "error: args\n");
    ssb_not_asked("tone_none", "ssb tone", "error: args\n");
    ssb_not_asked("ssb_alone", "ssb", "error: ssb\n");
    // refused by the radio (not transmitting FM, a test already on): handed over, the reply refused
    fake.ssb_refuse = true;
    reply_is("tone_refused", "ssb tone 1000 0 usb 50", "error: refused\n");
    expect(fake.ssb_calls == 5, "tone_refused", "the refused test was handed over");
}

static void scenario_ssb_env(void)
{
    ssb_taken("env", "ssb env 100 3000 50", &(ssb_tx_test_t){.tone1_hz = 50, .env_lo = 100, .env_hi = 3000});
    ssb_taken("env_limits", "ssb env 0 4095 3500", &(ssb_tx_test_t){.tone1_hz = 3500, .env_hi = 4095});
    ssb_taken("env_least", "ssb env 0 1 1", &(ssb_tx_test_t){.tone1_hz = 1, .env_hi = 1});
    // ssb_tx.h: env_hi 0 is no PA test, so HI is 1 at least
    ssb_not_asked("env_hi_0", "ssb env 0 0 50", "error: 0\n");
    ssb_not_asked("env_lo_over", "ssb env 4096 4095 50", "error: 4096\n");
    ssb_not_asked("env_hi_over", "ssb env 0 4096 50", "error: 4096\n");
    ssb_not_asked("env_lo_minus", "ssb env -1 4095 50", "error: -1\n");
    ssb_not_asked("env_hz_0", "ssb env 0 4095 0", "error: 0\n");
    ssb_not_asked("env_hz_over", "ssb env 0 4095 3501", "error: 3501\n");
    ssb_not_asked("env_short", "ssb env 0 4095", "error: args\n");
    ssb_not_asked("env_long", "ssb env 0 4095 50 1", "error: args\n");
    fake.ssb_refuse = true;
    reply_is("env_refused", "ssb env 0 4095 50", "error: refused\n");
}

static void scenario_ssb_wave(void)
{
    ssb_taken("wave_usb", "ssb wave usb 60",
              &(ssb_tx_test_t){.peak = q15_percent(60), .mic = true, .wave = true});
    ssb_taken("wave_lsb", "ssb wave lsb 100", &(ssb_tx_test_t){.lsb = true, .peak = 32767, .mic = true, .wave = true});
    ssb_taken("wave_least", "ssb wave usb 1", &(ssb_tx_test_t){.peak = q15_percent(1), .mic = true, .wave = true});
    ssb_not_asked("wave_side", "ssb wave fm 50", "error: fm\n");
    ssb_not_asked("wave_peak_0", "ssb wave usb 0", "error: 0\n");
    ssb_not_asked("wave_peak_101", "ssb wave usb 101", "error: 101\n");
    ssb_not_asked("wave_short", "ssb wave usb", "error: args\n");
    ssb_not_asked("wave_long", "ssb wave usb 50 50", "error: args\n");
    fake.ssb_refuse = true;
    reply_is("wave_refused", "ssb wave usb 50", "error: refused\n");
}

// The amplitude's limit (5000 units) is not in docs/cli.md; ssb_tx.h: fm_amp 0 is no FM test
static void scenario_ssb_fm(void)
{
    ssb_taken("fm", "ssb fm 400 2000 1500", &(ssb_tx_test_t){.tone1_hz = 400, .fm_amp = 2000, .env_hi = 1500});
    ssb_taken("fm_limits", "ssb fm 3500 5000 4095", &(ssb_tx_test_t){.tone1_hz = 3500, .fm_amp = 5000, .env_hi = 4095});
    ssb_taken("fm_least", "ssb fm 1 1 1", &(ssb_tx_test_t){.tone1_hz = 1, .fm_amp = 1, .env_hi = 1});
    ssb_not_asked("fm_hz_0", "ssb fm 0 2000 1500", "error: 0\n");
    ssb_not_asked("fm_hz_over", "ssb fm 3501 2000 1500", "error: 3501\n");
    ssb_not_asked("fm_amp_0", "ssb fm 400 0 1500", "error: 0\n");
    ssb_not_asked("fm_amp_over", "ssb fm 400 5001 1500", "error: 5001\n");
    ssb_not_asked("fm_drive_0", "ssb fm 400 2000 0", "error: 0\n");
    ssb_not_asked("fm_drive_over", "ssb fm 400 2000 4096", "error: 4096\n");
    ssb_not_asked("fm_short", "ssb fm 400 2000", "error: args\n");
    ssb_not_asked("fm_long", "ssb fm 400 2000 1500 1", "error: args\n");
    fake.ssb_refuse = true;
    reply_is("fm_refused", "ssb fm 400 2000 1500", "error: refused\n");
}

// ssb off: back to FM, ok whatever the radio answers (nothing to refuse)
static void scenario_ssb_off(void)
{
    refused("off", "ssb off", "ok\n");
    expect((fake.ssb_calls == 1) && fake.ssb_off, "off", "the radio asked back to FM");
    fake.ssb_refuse = true;
    reply_is("off_any", "ssb off", "ok\n");
    expect((fake.ssb_calls == 2) && fake.ssb_off, "off_any", "back to FM asked, ok whatever the radio answered");
    ssb_not_asked("off_word", "ssb off now", "error: args\n");
    ssb_not_asked("off_case", "ssb OFF", "error: ssb\n");
}

static uint32_t may_write_from, may_write_to; // the octets the "flash write" line being sent names (none: equal)
static unsigned writes_elsewhere;              // flash_write() calls outside them

static void write_named_only(uint32_t address, uint32_t length)
{
    writes_elsewhere += (address < may_write_from) || ((uint64_t)address + length > may_write_to);
}

static void may_write(uint32_t from, uint32_t to)
{
    may_write_from = from;
    may_write_to = to;
}

static void scenario_flash_write(void)
{
    uint8_t got[6];

    fw_on_write = write_named_only;
    may_write(0x9000, 0x9004);
    reply_is("write", "flash write 0x9000 a55a0001", "ok\n");
    expect(flash_read(0x8FFF, got, 6) && (memcmp(got, "\xff\xa5\x5a\x00\x01\xff", 6) == 0), "write",
           formatted("flash at 0x8fff: %02x %02x %02x %02x %02x %02x", got[0], got[1], got[2], got[3], got[4],
                     got[5]));
    may_write(0x9010, 0x9011);
    reply_is("write_decimal", "flash write 36880 c3", "ok\n"); // 0x9010
    may_write(0, 0);
    expect(flash_read(0x9010, got, 2) && (got[0] == 0xC3) && (got[1] == 0xFF), "write_decimal", "c3 at 0x9010");
    reply_is("odd", "flash write 0x9100 abc", "error: hex\n");
    reply_is("empty_digits", "flash write 0x9100 zz", "error: hex\n");
    reply_is("address", "flash write 9100h 00", "error: 9100h\n");
    reply_is("args", "flash write 0x9100", "error: args\n");
    expect(flash_read(0x9100, got, 2) && (got[0] == 0xFF) && (got[1] == 0xFF), "refused", "nothing written");
    may_write(0x9200, 0x9201);
    fw_fails = true;
    reply_is("flash_fails", "flash write 0x9200 00", "error: flash\n");
    fw_fails = false;
    fw_on_write = NULL;
    expect(writes_elsewhere == 0, "write", formatted("%u writes outside the octets named", writes_elsewhere));
}

static const struct {
    const char *name;
    void (*run)(void);
} SCENARIOS[] = {
    {"framing", scenario_framing},
    {"numbers", scenario_numbers},
    {"decimal_leading_zero", scenario_decimal_leading_zero},
    {"help", scenario_help},
    {"version", scenario_version},
    {"state_groups", scenario_state_groups},
    {"state_ui", scenario_state_ui},
    {"state_channel_vfo", scenario_state_channel_vfo},
    {"state_channel_memory", scenario_state_channel_memory},
    {"state_dual", scenario_state_dual},
    {"state_radio", scenario_state_radio},
    {"state_aprs_sms", scenario_state_aprs_sms},
    {"state_ysf", scenario_state_ysf},
    {"key_names", scenario_key_names},
    {"key_kinds", scenario_key_kinds},
    {"key_busy", scenario_key_busy},
    {"ptt", scenario_ptt},
    {"redraw", scenario_redraw},
    {"notice", scenario_notice},
    {"set_vfo", scenario_set_vfo},
    {"set_refusals", scenario_set_refusals},
    {"set_nac_word", scenario_set_nac_word},
    {"set_channel", scenario_set_channel},
    {"set_not_home", scenario_set_not_home},
    {"set_vfo_named", scenario_set_vfo_named},
    {"dual", scenario_dual},
    {"aprs", scenario_aprs},
    {"sms", scenario_sms},
    {"sms_utf8", scenario_sms_utf8},
    {"data", scenario_data},
    {"mem", scenario_mem},
    {"call", scenario_call},
    {"fd_read", scenario_fd_read},
    {"fd_read_all", scenario_fd_read_all},
    {"fm", scenario_fm},
    {"unsigned_range", scenario_unsigned_range},
    {"number_range", scenario_number_range},
    {"long32", scenario_long32},
    {"aprs_gateway_all_ones", scenario_aprs_gateway_all_ones},
    {"flash_write", scenario_flash_write},
    {"ssb_tone", scenario_ssb_tone},
    {"ssb_env", scenario_ssb_env},
    {"ssb_wave", scenario_ssb_wave},
    {"ssb_fm", scenario_ssb_fm},
    {"ssb_off", scenario_ssb_off},
};

int main(int argc, char **argv)
{
    const char *name = (argc > 1) ? argv[1] : "";

    request = malloc(CABLE_LINK_BUFFER_SIZE);
    reply = malloc(CABLE_LINK_BUFFER_SIZE);
    fw_erase();
    codeplug_init();
    extra_options_load();
    fake_reset();
    memcpy(vfo_start, fake.vfo, sizeof(vfo_start));
    for (size_t i = 0; i < sizeof(SCENARIOS) / sizeof(SCENARIOS[0]); i++) {
        if (strcmp(name, SCENARIOS[i].name) == 0) {
            SCENARIOS[i].run();
            printf("END %d\n", failures);
            free(request);
            free(reply);
            return failures ? 1 : 0;
        }
    }
    printf("FAIL scenario: no scenario \"%s\"\n", name);
    return 2;
}
