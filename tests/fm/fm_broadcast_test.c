// The FM broadcast receiver (src/services/fm_broadcast.c) over a model of the RDA5807M's registers (its datasheet:
// 02H control, 03H channel and TUNE, 05H volume and LNA input, 0AH status: RDSR, STC, ST, READCHAN, 0BH RSSI, FM_TRUE,
// BLERB, 0CH - 0FH the RDS blocks A - D). The RDS groups are made here as IEC 62106 has them: group type 0A / 0B,
// the programme service name 2 characters a group (segment address in block B bits 1 - 0, block D); 2A, the radio
// text 4 characters a group in blocks C and D (segment in bits 3 - 0, the text A/B flag bit 4), 2B 2 in block D.
// pytest -k fm, or: ./fm_broadcast <scenario> [--no-dump]
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "FreeRTOS.h"
#include "task.h"

#include "fm_broadcast.h"
#include "radio_hooks.h"
#include "rda5807.h"

static int failures;
static bool dump = true;

static void check(const char *what, bool ok)
{
    if (!ok) {
        printf("FAIL %s\n", what);
        failures++;
    }
}

static void check_str(const char *what, const char *got, const char *want)
{
    if (strcmp(got, want) != 0) {
        printf("FAIL %s\n", what);
        if (dump) {
            printf("  is \"%s\", expected \"%s\"\n", got, want);
        }
        failures++;
    }
}

/* The RTOS: a tick a millisecond (configTICK_RATE_HZ 1000), vTaskDelay() moves it */

static TickType_t tick = 1000;
TickType_t xTaskGetTickCount(void) { return tick; }
void vTaskDelay(const TickType_t ticks) { tick += ticks; }

/* The chip */

#define CTRL_DHIZ   0x8000
#define CTRL_DMUTE  0x4000
#define CTRL_SEEKUP 0x0200
#define CTRL_SEEK   0x0100
#define CTRL_RDS    0x0008
#define CTRL_ENABLE 0x0001
#define CTRL_RESET  0x0002
#define TUNE        0x0010
#define RDSR        0x8000
#define STC         0x4000
#define ST          0x0400
#define FM_TRUE     0x0100

static bool present = true;
static uint16_t regs[0x10];
static int seq; // the order of the chip's writes and the amplifier's switching together
static struct {
    TickType_t at;
    int seq;
    uint8_t reg;
    uint16_t value;
} writes[64];
static int write_count;
static struct {
    TickType_t at;
    int seq;
    bool on;
} amp[8];
static int amp_count;

bool rda5807_write(uint8_t reg, uint16_t value)
{
    if (!present) {
        return false;
    }
    if (write_count < 64) {
        writes[write_count++] = (typeof(writes[0])){tick, ++seq, reg, value};
    }
    regs[reg & 0x0F] = value;
    if ((reg == 0x03) && (value & TUNE)) { // tuned at once here: READCHAN, STC
        regs[0x0A] = (uint16_t)((regs[0x0A] & ~0x03FF) | STC | (value >> 6));
    }
    return true;
}

bool rda5807_read(uint8_t reg, uint16_t *value)
{
    if (!present) {
        return false;
    }
    *value = regs[reg & 0x0F];
    return true;
}

void radio_broadcast_amp(bool on)
{
    if (amp_count < 8) {
        amp[amp_count++] = (typeof(amp[0])){tick, ++seq, on};
    }
}

static void forget(void)
{
    write_count = 0;
    amp_count = 0;
}

// The last write to reg (-1: none)
static int last(uint8_t reg)
{
    for (int i = write_count - 1; i >= 0; i--) {
        if (writes[i].reg == reg) {
            return writes[i].value;
        }
    }
    return -1;
}

static int index_of(uint8_t reg, uint16_t mask, uint16_t bits)
{
    for (int i = 0; i < write_count; i++) {
        if ((writes[i].reg == reg) && ((writes[i].value & mask) == bits)) {
            return i;
        }
    }
    return -1;
}

/* RDS (IEC 62106) */

#define PI 0xC201

// A group in the chip, as the receiver hands it: RDSR set, block B without errors (BLERB 0)
static void group(uint16_t b, uint16_t c, uint16_t d)
{
    regs[0x0A] |= RDSR;
    regs[0x0B] &= (uint16_t)~0x0003;
    regs[0x0C] = PI;
    regs[0x0D] = b;
    regs[0x0E] = c;
    regs[0x0F] = d;
}

// Group 0A, the name: segment s of name (8 characters) in block D
static void ps_group(int s, const char *name)
{
    group((uint16_t)((0 << 12) | (s & 3)), 0xE0CD, (uint16_t)(((uint8_t)name[2 * s] << 8) | (uint8_t)name[2 * s + 1]));
}

// Group 2A, radio text: segment s, characters 4s - 4s + 3 of text (padded with spaces), flag ab
static void rt_group(int s, const char *text, int ab)
{
    char c[4];
    for (int i = 0; i < 4; i++) {
        size_t at = (size_t)(4 * s + i);
        c[i] = (at < strlen(text)) ? text[at] : ' ';
    }
    group((uint16_t)((2 << 12) | (ab << 4) | (s & 0x0F)), (uint16_t)(((uint8_t)c[0] << 8) | (uint8_t)c[1]),
          (uint16_t)(((uint8_t)c[2] << 8) | (uint8_t)c[3]));
}

// Each group read once, a group every 88 ms (the RDS rate); true: a poll said the RDS changed
static bool poll(void)
{
    tick += 88;
    bool changed = fm_broadcast_poll_rds();
    regs[0x0A] &= (uint16_t)~RDSR;
    return changed;
}

static bool ps_turn(const char *name)
{
    bool changed = false;
    for (int s = 0; s < 4; s++) {
        ps_group(s, name);
        changed |= poll();
    }
    return changed;
}

static void on(uint16_t at)
{
    present = true;
    check("started", fm_broadcast_start(at));
    forget();
}

/* ---- the scenarios ---- */

// Powering up: a soft reset, enabled muted; the volume and the tune once the crystal has run 0.5 s (datasheet); the
// amplifier on, the sound 75 ms later (no click); the RDS on, the outputs driven
static void power_up(void)
{
    tick = 1000;
    forget();
    check("started", fm_broadcast_start(999));
    check("a soft reset first", (write_count > 0) && (writes[0].reg == 0x02) && (writes[0].value == CTRL_RESET));
    int enable = index_of(0x02, CTRL_ENABLE, CTRL_ENABLE);
    int volume = index_of(0x05, 0, 0);
    int tune = index_of(0x03, TUNE, TUNE);
    int unmute = index_of(0x02, CTRL_DMUTE, CTRL_DMUTE);
    check("enabled, muted", (enable > 0) && !(writes[enable].value & CTRL_DMUTE));
    check("then the volume", (enable > 0) && (volume > enable));
    check("0.5 s after enabling (the crystal)", (enable > 0) && (volume > enable) &&
                                                ((int32_t)(writes[volume].at - writes[enable].at) >= 500));
    check("volume 15, the LNAP input", (volume > 0) && ((writes[volume].value & 0x000F) == 0x0F) &&
                                       ((writes[volume].value & 0x00C0) == 0x0080));
    check("tuned after the volume", tune > volume);
    check("99.9 MHz: channel 129 of 87 MHz in 100 kHz", (tune > 0) && ((writes[tune].value >> 6) == 129) &&
                                                       ((writes[tune].value & 0x000F) == 0)); // band 00, spacing 00
    check("the amplifier on", (amp_count == 1) && amp[0].on);
    check("the sound 75 ms after the amplifier", (amp_count == 1) && (unmute > tune) && (writes[unmute].seq > amp[0].seq) &&
                                                 ((int32_t)(writes[unmute].at - amp[0].at) >= 75));
    int ctrl = last(0x02);
    check("on: outputs driven, RDS, enabled, not muted",
          (ctrl & (CTRL_DHIZ | CTRL_RDS | CTRL_ENABLE | CTRL_DMUTE)) == (CTRL_DHIZ | CTRL_RDS | CTRL_ENABLE | CTRL_DMUTE));
    check("is on", fm_broadcast_is_on());

    fm_broadcast_stop();
    forget();
    present = false;
    check("no chip: false", !fm_broadcast_start(999));
    check("no chip: not on", !fm_broadcast_is_on());
    check("no chip: no amplifier", amp_count == 0);
    present = true;
}

// Tuning: the channel number, wrapping at the band's edges; the status
static void tuning(void)
{
    fm_broadcast_status_t st;

    on(999);
    fm_broadcast_tune(869);
    check("below 87.0: 108.0 MHz", (last(0x03) >> 6) == 210);
    fm_broadcast_get_status(&st);
    check("its status: 1080", st.frequency == 1080);
    fm_broadcast_tune(1081);
    check("above 108.0: 87.0 MHz", (last(0x03) >> 6) == 0);
    fm_broadcast_tune(1013);
    regs[0x0B] = (uint16_t)((45 << 9) | FM_TRUE);
    regs[0x0A] |= ST;
    fm_broadcast_get_status(&st);
    check("101.3", st.frequency == 1013);
    check("RSSI 45 dBuV, a station", (st.rssi == 45) && st.station);
    check("stereo", st.stereo);
    regs[0x0B] = (uint16_t)(12 << 9);
    regs[0x0A] &= (uint16_t)~ST;
    fm_broadcast_get_status(&st);
    check("12 dBuV, no station, mono", (st.rssi == 12) && !st.station && !st.stereo);
    fm_broadcast_stop();
}

// A seek: the chip seeks (SEEK, SEEKUP), the status follows READCHAN until STC; the squelch's mute on the way does not
// stop it; a tune does
static void seeking(void)
{
    fm_broadcast_status_t st;

    on(900);
    regs[0x0A] = 0;
    fm_broadcast_seek(true);
    check("SEEK up, still heard", (last(0x02) & (CTRL_SEEK | CTRL_SEEKUP | CTRL_DMUTE)) ==
                                  (CTRL_SEEK | CTRL_SEEKUP | CTRL_DMUTE));
    regs[0x0A] = 35; // READCHAN: 90.5 on the way
    fm_broadcast_get_status(&st);
    check("seeking, at 90.5", st.seeking && (st.frequency == 905));
    fm_broadcast_mute(true);
    check("the mute keeps the seek going up", (last(0x02) & (CTRL_SEEK | CTRL_SEEKUP | CTRL_DMUTE)) ==
                                               (CTRL_SEEK | CTRL_SEEKUP));
    fm_broadcast_mute(false);
    regs[0x0A] = (uint16_t)(STC | 61); // found 93.1
    fm_broadcast_get_status(&st);
    check("STC: the seek over, at 93.1", !st.seeking && (st.frequency == 931));
    check("SEEK cleared", !(last(0x02) & CTRL_SEEK));
    fm_broadcast_get_status(&st);
    check("kept there", st.frequency == 931);

    regs[0x0A] = 0;
    fm_broadcast_seek(false);
    check("SEEK down", (last(0x02) & (CTRL_SEEK | CTRL_SEEKUP)) == CTRL_SEEK);
    fm_broadcast_tune(1000);
    check("a tune stops it", !(last(0x02) & CTRL_SEEK));
    fm_broadcast_get_status(&st);
    check("tuned, not seeking", !st.seeking && (st.frequency == 1000));

    fm_broadcast_seek(true);
    present = false;
    fm_broadcast_get_status(&st);
    check("the chip gone while seeking: the seek ends", !st.seeking);
    present = true;
    fm_broadcast_stop();
}

// The channel first (#135): paused, the sound off then the amplifier off, still tuned; back: the amplifier, then the
// sound 75 ms later. Stopped: powered down, once
static void pause_stop(void)
{
    on(999);
    fm_broadcast_pause(true);
    check("paused: muted", !(last(0x02) & CTRL_DMUTE));
    check("then the amplifier off", (amp_count == 1) && !amp[0].on && (write_count > 0) &&
                                    (amp[0].seq > writes[write_count - 1].seq));
    check("still on, still tuned", fm_broadcast_is_on() && (last(0x03) == -1));
    forget();
    fm_broadcast_pause(false);
    check("back: the amplifier on first", (amp_count == 1) && amp[0].on && (write_count > 0) &&
                                          (amp[0].seq < writes[0].seq));
    check("the sound 75 ms after it", (write_count > 0) && (amp_count == 1) && (last(0x02) & CTRL_DMUTE) &&
                                      ((int32_t)(writes[write_count - 1].at - amp[0].at) >= 75));
    forget();
    fm_broadcast_stop();
    check("stopped: muted, the amplifier off, powered down", (amp_count == 1) && !amp[0].on && (last(0x02) == 0) &&
                                                            (write_count == 2) && (amp[0].seq > writes[0].seq) &&
                                                            (amp[0].seq < writes[1].seq));
    check("not on", !fm_broadcast_is_on());
    forget();
    fm_broadcast_stop();
    fm_broadcast_pause(false);
    fm_broadcast_mute(false);
    check("off: stop, pause and mute touch nothing", (write_count == 0) && (amp_count == 0));
}

// The programme service name: shown once a whole turn of its 4 segments came twice the same, never a mix of two names
// (stations scroll text through it); a group with block errors is not taken; outside ASCII: a space
static void rds_name(void)
{
    on(999);
    check("first turn: not yet", !ps_turn("RADIO 1 ") && (strcmp(fm_broadcast_rds_name(), "") == 0));
    check("second turn the same: shown", ps_turn("RADIO 1 "));
    check_str("the name", fm_broadcast_rds_name(), "RADIO 1 ");
    check("the same again: no change", !ps_turn("RADIO 1 "));

    // scrolling: the name changes half way through a turn
    ps_group(0, "RADIO 1 ");
    poll();
    ps_group(1, "RADIO 1 ");
    poll();
    ps_group(2, "NEWS 24 ");
    poll();
    ps_group(3, "NEWS 24 ");
    poll();
    check_str("half a turn of another name: never mixed", fm_broadcast_rds_name(), "RADIO 1 ");
    ps_turn("NEWS 24 ");
    check_str("one whole turn of it: not yet", fm_broadcast_rds_name(), "RADIO 1 ");
    ps_turn("NEWS 24 ");
    check_str("two: shown", fm_broadcast_rds_name(), "NEWS 24 ");

    // a segment lost: that turn not taken
    ps_turn("JAZZ FM ");
    ps_group(0, "JAZZ FM ");
    poll();
    ps_group(1, "JAZZ FM ");
    poll();
    ps_group(3, "JAZZ FM ");
    poll();
    check_str("a turn with a segment lost: not taken", fm_broadcast_rds_name(), "NEWS 24 ");

    // block B reported in error (BLERB, 0BH bits 1 - 0, 1 to 3 errors or more): the group type is not certain. The
    // decoder's response to the report; when the chip reports it is the datasheet's (verbose mode)
    for (uint16_t blerb = 1; blerb <= 3; blerb++) {
        char what[48];
        fm_broadcast_tune(999);
        for (int t = 0; t < 2; t++) {
            for (int s = 0; s < 4; s++) {
                ps_group(s, "ERRORS  ");
                regs[0x0B] |= (s == 2) ? blerb : 0;
                poll();
            }
        }
        snprintf(what, sizeof(what), "BLERB %u: the group not taken", blerb);
        check_str(what, fm_broadcast_rds_name(), "");
    }

    ps_turn("CAF\xC9 FM ");
    ps_turn("CAF\xC9 FM ");
    check_str("outside ASCII: a space", fm_broadcast_rds_name(), "CAF  FM ");

    fm_broadcast_tune(1013);
    check_str("tuned elsewhere: no name", fm_broadcast_rds_name(), "");
    fm_broadcast_stop();
}

// The same group read twice (the receiver's RDSR stays set until the next one, polled every 20 ms) is one reception:
// else segment 0 twice looks like a turn begun again and no name is ever taken
static void rds_read_twice(void)
{
    on(999);
    for (int t = 0; t < 2; t++) {
        for (int s = 0; s < 4; s++) {
            ps_group(s, "TWICE   ");
            tick += 20;
            fm_broadcast_poll_rds();
            tick += 20;
            fm_broadcast_poll_rds();
            tick += 48;
            regs[0x0A] &= (uint16_t)~RDSR;
        }
    }
    check_str("each group read twice: the name all the same", fm_broadcast_rds_name(), "TWICE   ");

    // a station sending the same group twice in a row, 88 ms apart: two receptions, so segment 0 twice spoils that
    // turn (a segment 1 lost), and the name waits for a clean one
    fm_broadcast_tune(999);
    ps_turn("AGAIN   ");
    ps_group(0, "AGAIN   ");
    poll();
    ps_group(0, "AGAIN   ");
    poll();
    for (int s = 1; s < 4; s++) {
        ps_group(s, "AGAIN   ");
        poll();
    }
    check_str("the same group 88 ms later: a second reception, the turn not taken", fm_broadcast_rds_name(), "");
    ps_turn("AGAIN   ");
    check_str("then a clean turn: taken", fm_broadcast_rds_name(), "AGAIN   ");
    fm_broadcast_stop();
}

// Radio text: an empty place shows its character at once; a shown one changes when the new character comes twice;
// the carriage return ends it; the A/B flag a new text; 2B: 2 characters a group. Nothing while off or seeking.
static void rds_text(void)
{
    const char *hello = "Hello world\r";

    on(999);
    bool changed = false;
    for (int s = 0; s < 3; s++) {
        rt_group(s, hello, 0);
        changed |= poll();
    }
    check("2A: shown at once", changed);
    check_str("the text up to the carriage return", fm_broadcast_rds_text(), "Hello world");

    rt_group(0, "Jell", 0);
    poll();
    check_str("a character changed once: not yet", fm_broadcast_rds_text(), "Hello world");
    rt_group(0, "Jell", 0);
    check("twice: changed", poll());
    check_str("twice: shown", fm_broadcast_rds_text(), "Jello world");

    rt_group(0, "Song", 1);
    check("the A/B flag: a new text", poll());
    check_str("the old one gone", fm_broadcast_rds_text(), "Song");

    // 2B: two characters a group, in block D
    group((uint16_t)((2 << 12) | 0x0800 | (0 << 4) | 0), PI, ('O' << 8) | 'K');
    poll();
    group((uint16_t)((2 << 12) | 0x0800 | (0 << 4) | 1), PI, ('!' << 8) | '\r');
    poll();
    check_str("2B: 2 characters a group", fm_broadcast_rds_text(), "OK!");

    fm_broadcast_seek(true);
    rt_group(0, "Seek", 1);
    check("while seeking: not read", !poll());
    check_str("a seek clears it", fm_broadcast_rds_text(), "");
    fm_broadcast_stop();
    rt_group(0, "Off ", 0);
    check("off: not read", !poll());
}

static const struct {
    const char *name;
    void (*run)(void);
} scenarios[] = {
    {"power_up", power_up},     {"tuning", tuning},       {"seeking", seeking},     {"pause_stop", pause_stop},
    {"rds_name", rds_name},     {"rds_read_twice", rds_read_twice}, {"rds_text", rds_text},
};

int main(int argc, char **argv)
{
    if (argc < 2) {
        printf("usage: fm_broadcast <scenario> [--no-dump]\n");
        return 2;
    }
    dump = !((argc > 2) && (strcmp(argv[2], "--no-dump") == 0));
    for (unsigned i = 0; i < sizeof(scenarios) / sizeof(scenarios[0]); i++) {
        if (strcmp(argv[1], scenarios[i].name) == 0) {
            scenarios[i].run();
            printf("END %d\n", failures);
            return failures ? 1 : 0;
        }
    }
    printf("FAIL no scenario %s\n", argv[1]);
    return 2;
}
