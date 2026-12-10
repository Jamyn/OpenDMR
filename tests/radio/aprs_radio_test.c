// The APRS beacon on the radio task's side (src/services/radio_aprs.c): which requests are taken, the channel change
// that refuses one, the beacon's own frequency tuned and the user's channel back after, and the AFSK frame's tones
// and timing. The state machine that calls these is tests/radio/fsm_test.c; aprs.c's frame is tests/position.
// The transmit checks are the firmware's own (radio_tx_check.c, codeplug.c): only the RF lock is simulated.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "FreeRTOS.h"
#include "task.h"
#include "hotspot.h"
#include "radio_internal.h"
#include "settings.h"
#include "systime.h"
#include "trx.h"

settings_t settings;
radio_shared_t rs;
volatile uint8_t ssb_tx_enabled; // ssb_tx.c: Radio options' SSB TX (codeplug_mode_can_transmit() reads it)
static int failures;

#define CHECK(what, ok)                                                                                               \
    do {                                                                                                              \
        if (!(ok)) {                                                                                                  \
            printf("FAIL %s (line %d)\n", (what), __LINE__);                                                          \
            failures++;                                                                                               \
        }                                                                                                             \
    } while (0)

/* ---- the radio task's other parts, recorded ---- */

static bool locked = true, noise_busy;
static volatile bool hotspot;
static int wakes, squelch_closes, tunes;
static codeplug_channel_t tuned_to;
static bool tuned_valid;
static char events[256];

static void ev(const char *e)
{
    snprintf(events + strlen(events), sizeof(events) - strlen(events), "%s%s", events[0] ? " " : "", e);
}

bool trx_locked(void) { return locked; }
bool hotspot_active(void) { return hotspot; }
void radio_wake(void) { wakes++; }
bool rx_noise_busy(void) { return noise_busy; }
void squelch_close(void)
{
    squelch_closes++;
    ev("squelch_close");
}
// as radio_rx.c: the channel tuned is the task's from here
void tune_channel(const codeplug_channel_t *next, bool valid)
{
    tunes++;
    tuned_to = *next;
    tuned_valid = valid;
    rs.channel = *next;
    rs.has_channel = valid;
    ev("tune");
}
// as radio.c / radio_rx.c
bool radio_get_channel(codeplug_channel_t *out)
{
    if (rs.has_requested) {
        *out = rs.requested;
    }
    return rs.has_requested;
}
bool is_fm(void) { return rs.has_channel && (rs.channel.mode == CODEPLUG_MODE_FM); }
bool is_analog(void) { return rs.has_channel && codeplug_mode_is_analog(rs.channel.mode); }

// vPortEnterCritical() / vPortExitCritical(): tests/lib/c/critical_none.c's

/* ---- the clocks: the microsecond one moves a little at each reading (the frame's busy wait), a delay moves it ---- */

static uint32_t now_us;
#define READ_US 7

uint32_t systime_get_us(void)
{
    now_us += READ_US;
    return now_us;
}
uint32_t systime_get_ms(void) { return now_us / 1000u; }

// A delay moves the clock by its ticks. With tick_wake_us set, a one-tick delay is the kernel's: to the next tick (one
// each ms from tick_phase_us), then 0 to tick_wake_us late, varying from one wake to the next. The longest busy
// stretch between two delays (the CPU the lower tasks don't get) is kept, up to the frame's end
static uint32_t tick_wake_us, tick_phase_us, last_block_us, longest_busy_us;
static int delays;

static void busy_until_now(void)
{
    if ((delays > 0) && ((now_us - last_block_us) > longest_busy_us)) {
        longest_busy_us = now_us - last_block_us;
    }
}
void vTaskDelay(const TickType_t ticks)
{
    busy_until_now();
    delays++;
    if ((tick_wake_us != 0) && (ticks == 1)) {
        now_us = ((now_us - tick_phase_us) / 1000u + 1u) * 1000u + tick_phase_us +
                 (((uint32_t)delays * 2654435761u) >> 16) % (tick_wake_us + 1u);
    } else {
        now_us += (uint32_t)ticks * (1000000u / configTICK_RATE_HZ);
    }
    last_block_us = now_us;
}

/* ---- the tones sent ---- */

#define TONES_MAX 4096
static struct {
    uint32_t at_us;
    uint16_t hz;
} tones[TONES_MAX];
static int tone_count, tone_starts, tone_ends;
static uint8_t tone_gain;
static uint16_t tone_hz2 = 0xFFFF;
static uint32_t tone_end_us, delay_before_us;

void trx_tx_tone(uint16_t hz1, uint16_t hz2, uint8_t gain)
{
    tone_starts++;
    tone_gain = gain;
    tone_hz2 = hz2;
    delay_before_us = now_us;
    if (tone_count < TONES_MAX) {
        tones[tone_count].at_us = now_us;
        tones[tone_count++].hz = hz1;
    }
}
void trx_tx_tone_hz(uint16_t hz)
{
    if (tone_count < TONES_MAX) {
        tones[tone_count].at_us = now_us;
        tones[tone_count++].hz = hz;
    }
}
void trx_tx_tone_end(void)
{
    tone_ends++;
    tone_end_us = now_us;
    busy_until_now();
}

/* ---- the channels ---- */

#define APRS_2M   14439000u // 144.390 MHz, the beacon's own frequency
#define SIMPLEX   14652000u
#define AIRBAND   12500000u // no transmitter there (tx_frequency_ok())
#define DMR_UHF   43910000u

static codeplug_channel_t fm_channel(void)
{
    codeplug_channel_t c = {.mode = CODEPLUG_MODE_FM, .rx_freq = SIMPLEX, .tx_freq = SIMPLEX};

    c.rx_tone = 885; // 88.5 Hz, a tone the beacon's frequency must not use
    c.tx_tone = 885;
    c.flag4 = FLAG4_WIDE | FLAG4_VOX;
    return c;
}

static codeplug_channel_t dmr_channel(void)
{
    codeplug_channel_t c = {.mode = CODEPLUG_MODE_DMR, .rx_freq = DMR_UHF, .tx_freq = DMR_UHF};

    return c;
}

// The UI gave c, and the task tuned it
static void given(codeplug_channel_t c)
{
    rs.requested = c;
    rs.has_requested = true;
    rs.channel = c;
    rs.has_channel = true;
    rs.channel_gen++;
}

static void fresh(void)
{
    rs = (radio_shared_t){0};
    locked = true;
    hotspot = noise_busy = false;
    wakes = squelch_closes = tunes = 0;
    events[0] = '\0';
    tone_count = tone_starts = tone_ends = 0;
    delays = 0;
    longest_busy_us = 0;
}

// A request taken by the task and finished, so the next one may be asked
static void finish(uint16_t id, radio_result_t result)
{
    uint16_t taken = 0;

    (void)aprs_take_request(&taken);
    aprs_finished(id, result);
}

static const uint8_t FRAME[] = {0x7E, 0x96, 0x70, 0x9A, 0x9A, 0x9E, 0x40, 0xE0}; // any bits

/* ---- radio_aprs_send(): what is refused, before anything is recorded ---- */

static void refusals(void)
{
    static const char *const why[] = {"transmitting", "the PTT held", "a channel given, not applied yet", "scanning",
                                      "the hotspot on"};
    volatile bool *const busy[] = {&rs.is_transmitting, &rs.ptt_down, &rs.has_new_channel, &rs.is_scanning, &hotspot};

    fresh();
    given(fm_channel());
    for (unsigned i = 0; i < sizeof(busy) / sizeof(busy[0]); i++) {
        char what[96];

        *busy[i] = true;
        snprintf(what, sizeof(what), "%s: refused", why[i]);
        CHECK(what, radio_aprs_send(FRAME, 64, false, 0) == 0);
        *busy[i] = false;
    }
    CHECK("refused: nothing pending, the task not woken", !aprs_pending() && wakes == 0);

    rs.has_requested = false;
    CHECK("no channel: refused", radio_aprs_send(FRAME, 64, false, APRS_2M) == 0);
    codeplug_channel_t c = fm_channel();
    c.flag4 |= FLAG4_RX_ONLY;
    given(c);
    CHECK("an RX only channel: refused, even on the beacon's own frequency",
          radio_aprs_send(FRAME, 64, false, APRS_2M) == 0);
    c = dmr_channel();
    c.mode = CODEPLUG_MODE_P25;
    c.flag3 = CODEPLUG_FLAG3_P25_TRUNK;
    given(c);
    CHECK("a P25 control channel: refused (codeplug_channel_rx_only())",
          radio_aprs_send(FRAME, 64, false, APRS_2M) == 0);

    given(dmr_channel());
    CHECK("on the channel, a DMR one: refused (AFSK is FM)", radio_aprs_send(FRAME, 64, false, 0) == 0);
    c = fm_channel();
    c.mode = CODEPLUG_MODE_AM;
    given(c);
    CHECK("on the channel, an AM one: refused", radio_aprs_send(FRAME, 64, false, 0) == 0);
    c = fm_channel();
    c.tx_freq = AIRBAND;
    given(c);
    CHECK("on the channel, an FM one that cannot transmit there: refused", radio_aprs_send(FRAME, 64, false, 0) == 0);
    given(fm_channel());
    CHECK("the beacon's own frequency where nothing transmits: refused",
          radio_aprs_send(FRAME, 64, false, AIRBAND) == 0);
    locked = false;
    CHECK("the RF not locked: refused", radio_aprs_send(FRAME, 64, false, 0) == 0);
    locked = true;
    CHECK("after all of them: nothing pending, the task not woken", !aprs_pending() && wakes == 0);

    // the same channels that were refused on the channel, sent on the beacon's own frequency
    given(dmr_channel());
    uint16_t id = radio_aprs_send(FRAME, 64, false, APRS_2M);
    CHECK("a DMR channel, the beacon on its own frequency: taken", id != 0);
    finish(id, RADIO_SENT);
    c = fm_channel();
    c.tx_freq = AIRBAND;
    given(c);
    id = radio_aprs_send(FRAME, 64, false, APRS_2M);
    CHECK("an FM channel that cannot transmit, the beacon on its own frequency: taken", id != 0);
    finish(id, RADIO_SENT);
}

/* ---- a request: its id, one at a time, its result ---- */

static void requests(void)
{
    fresh();
    given(fm_channel());
    CHECK("before any request: the result of a made-up id is a failure", aprs_result(0x4001) == RADIO_FAILED);
    uint16_t id = radio_aprs_send(FRAME, 64, false, 0);
    CHECK("taken: an APRS id, not a data one", id != 0 && (id & RADIO_ID_APRS) && !(id & RADIO_ID_DATA));
    CHECK("taken: pending, the task woken once", aprs_pending() && aprs_result(id) == RADIO_PENDING && wakes == 1);
    CHECK("another while it is pending: refused", radio_aprs_send(FRAME, 8, true, APRS_2M) == 0 && wakes == 1);
    aprs_tune();
    CHECK("the refused one changed nothing: still on the channel, not its own frequency", tunes == 0);

    uint16_t taken = 0;
    CHECK("the task takes it, with its id", aprs_take_request(&taken) && taken == id);
    CHECK("taken once only", !aprs_take_request(&taken));
    aprs_finished((uint16_t)(id + 1), RADIO_BUSY);
    CHECK("another id's outcome: left", aprs_pending() && aprs_result(id) == RADIO_PENDING);
    aprs_finished(id, RADIO_SENT);
    CHECK("its outcome: sent, nothing pending", !aprs_pending() && aprs_result(id) == RADIO_SENT);
    CHECK("an older id: a failure, not this one's result", aprs_result((uint16_t)(id - 1)) == RADIO_FAILED);

    uint16_t next = radio_aprs_send(FRAME, 64, false, 0);
    CHECK("the next request: another id", next != 0 && next != id);
    finish(next, RADIO_SENT);

    // the ids wrap within their 14 bits, never 0, never a data id
    bool ids_ok = true;
    for (int i = 0; i < 0x4000 + 3; i++) {
        uint16_t n = radio_aprs_send(FRAME, 64, false, 0);

        ids_ok &= (n != 0) && ((n & (RADIO_ID_APRS | RADIO_ID_DATA)) == RADIO_ID_APRS) && (n != next);
        next = n;
        finish(n, RADIO_SENT);
    }
    CHECK("0x4003 requests in a row: each id an APRS one, never 0, never the last one's", ids_ok);
}

/* ---- a channel given after the request: refused when the task looks ---- */

static void channel_changed(void)
{
    uint16_t taken = 0;

    fresh();
    given(fm_channel());
    uint16_t id = radio_aprs_send(FRAME, 64, false, 0);
    given(fm_channel()); // the same channel given again still counts: the UI may have changed it in between
    CHECK("another channel given since: not taken", !aprs_take_request(&taken));
    CHECK("its result: refused, nothing pending", aprs_result(id) == RADIO_REFUSED && !aprs_pending());
    CHECK("refused once only (the request cleared)", !aprs_take_request(&taken));

    id = radio_aprs_send(FRAME, 64, false, 0);
    CHECK("a new request on the new channel: taken", id != 0 && aprs_take_request(&taken) && taken == id);
    aprs_finished(id, RADIO_SENT);
}

/* ---- aprs_can_start(): on an FM channel, or anywhere on the beacon's own frequency ---- */

static void can_start(void)
{
    fresh();
    given(fm_channel());
    finish(radio_aprs_send(FRAME, 64, false, 0), RADIO_SENT);
    CHECK("on the channel, FM: may start", aprs_can_start());
    rs.dmr_running = true; // the modem still running from a digital channel a moment ago
    CHECK("on the channel, the DMR engine still running: not yet", !aprs_can_start());
    rs.dmr_running = false;
    rs.channel.mode = CODEPLUG_MODE_DMR; // the task tuned another channel since
    CHECK("on the channel, now DMR: not", !aprs_can_start());
    rs.has_channel = false;
    CHECK("on the channel, none tuned: not", !aprs_can_start());

    given(dmr_channel());
    finish(radio_aprs_send(FRAME, 64, false, APRS_2M), RADIO_SENT);
    rs.dmr_running = true;
    CHECK("on its own frequency: may start from a DMR channel", aprs_can_start());
}

/* ---- the beacon's own frequency: tuned for the frame, the user's channel back after ---- */

static bool same_channel(const codeplug_channel_t *a, const codeplug_channel_t *b)
{
    return memcmp(a, b, sizeof(*a)) == 0;
}

static void retune(void)
{
    // from an FM channel with a tone, VOX and the wide filter
    fresh();
    codeplug_channel_t user = fm_channel();
    strcpy(user.name, "Simplex");
    user.sql = 3;
    given(user);
    CHECK("not tuned away: listens the usual 2 s", aprs_listen_ms() == 2000);
    uint16_t id = radio_aprs_send(FRAME, 64, false, APRS_2M);
    uint16_t taken = 0;
    CHECK("taken", id != 0 && aprs_take_request(&taken));

    now_us = 5000000;
    aprs_tune();
    CHECK("tuned away, once, valid", tunes == 1 && tuned_valid && aprs_tuned_away());
    CHECK("the squelch closed before the tune", strcmp(events, "squelch_close tune") == 0);
    CHECK("the beacon's frequency, receive and transmit", tuned_to.rx_freq == APRS_2M && tuned_to.tx_freq == APRS_2M);
    CHECK("FM, no tones", tuned_to.mode == CODEPLUG_MODE_FM && tuned_to.rx_tone == CODEPLUG_CSS_NONE &&
                              tuned_to.tx_tone == CODEPLUG_CSS_NONE);
    CHECK("no VOX there, the channel's width kept", !(tuned_to.flag4 & FLAG4_VOX) && (tuned_to.flag4 & FLAG4_WIDE));
    CHECK("the rest of the channel kept (its name, its squelch level)",
          strcmp(tuned_to.name, "Simplex") == 0 && tuned_to.sql == 3);
    CHECK("the UI's channel untouched", same_channel(&rs.requested, &user));
    CHECK("from FM: 300 ms to settle, then the usual 2 s", aprs_listen_ms() == 300 + 2000);

    noise_busy = false;
    now_us += 299 * 1000;
    CHECK("299 ms after the tune: busy, the noise reading not settled", aprs_channel_busy());
    now_us += 1000;
    CHECK("300 ms: the noise decides, quiet", !aprs_channel_busy());
    noise_busy = true;
    CHECK("300 ms: the noise decides, someone there", aprs_channel_busy());

    events[0] = '\0';
    aprs_restore();
    CHECK("back: the user's channel exactly as it was", tunes == 2 && same_channel(&tuned_to, &user) && tuned_valid);
    CHECK("back: not tuned away, the squelch left to the channel", !aprs_tuned_away() && strcmp(events, "tune") == 0);
    aprs_restore();
    CHECK("restored twice: tuned once", tunes == 2);
    CHECK("back: listens the usual 2 s again", aprs_listen_ms() == 2000);
    aprs_finished(id, RADIO_SENT);

    // from a DMR channel: a short busy wait, the receiver deaf to the digital channel meanwhile
    fresh();
    user = dmr_channel();
    given(user);
    id = radio_aprs_send(FRAME, 64, false, APRS_2M);
    (void)aprs_take_request(&taken);
    aprs_tune();
    CHECK("from DMR: tuned to FM on the beacon's frequency", tuned_to.mode == CODEPLUG_MODE_FM &&
                                                                   tuned_to.rx_freq == APRS_2M && aprs_tuned_away());
    CHECK("from DMR: 300 ms to settle, then 400 ms", aprs_listen_ms() == 300 + 400);
    aprs_restore();
    CHECK("from DMR: back on the DMR channel", same_channel(&tuned_to, &user) && rs.channel.mode == CODEPLUG_MODE_DMR);
    aprs_finished(id, RADIO_SENT);

    // on the channel: nothing tuned, nothing to restore
    fresh();
    given(fm_channel());
    id = radio_aprs_send(FRAME, 64, false, 0);
    (void)aprs_take_request(&taken);
    aprs_tune();
    aprs_restore();
    CHECK("on the channel: never tuned away", tunes == 0 && squelch_closes == 0 && !aprs_tuned_away());
    aprs_finished(id, RADIO_SENT);

    // the task has no channel tuned (none yet): nothing to keep, nothing tuned
    fresh();
    given(fm_channel());
    id = radio_aprs_send(FRAME, 64, false, APRS_2M);
    (void)aprs_take_request(&taken);
    rs.has_channel = false;
    aprs_tune();
    CHECK("no channel tuned: not tuned away", tunes == 0 && !aprs_tuned_away());
    aprs_finished(id, RADIO_SENT);
}

/* ---- the frame: 300 ms of carrier, then a tone per bit, LSB first, on time ---- */

// The frame sent with bits (count of them) at a baud rate: each tone change at its bit's time, the end at the last
static void frame_at(const char *name, const uint8_t *bits, uint16_t count, bool baud300, uint32_t start_us)
{
    const uint32_t baud = baud300 ? 300 : 1200;
    const uint16_t mark = baud300 ? 1600 : 1200, space = baud300 ? 1800 : 2200;
    char what[128];
    uint16_t taken;

    fresh();
    given(fm_channel());
    uint16_t id = radio_aprs_send(bits, count, baud300, 0);
    (void)aprs_take_request(&taken);
    now_us = start_us;
    aprs_frame();
    aprs_finished(id, RADIO_SENT);

    snprintf(what, sizeof(what), "%s: one tone start, one end, gain 66, one tone", name);
    CHECK(what, tone_starts == 1 && tone_ends == 1 && tone_gain == 66 && tone_hz2 == 0);
    snprintf(what, sizeof(what), "%s: 300 ms of carrier first, then the mark", name);
    CHECK(what, (uint32_t)(delay_before_us - start_us) >= 300000 && (uint32_t)(delay_before_us - start_us) < 300100 &&
                    tone_count > 0 && tones[0].hz == mark);

    // the tone of each bit, from the changes recorded
    const uint32_t t0 = tones[0].at_us;
    int change = 1, wrong_tone = -1, late = -1;
    uint16_t hz = mark;
    for (uint32_t i = 0; i < count; i++) {
        uint16_t want = ((bits[i / 8] >> (i % 8)) & 1) ? space : mark;
        uint32_t due = (uint32_t)(((uint64_t)i * 1000000u) / baud);

        if (want != hz) {
            if ((change >= tone_count) || (tones[change].hz != want)) {
                wrong_tone = (int)i;
                break;
            }
            uint32_t at = tones[change].at_us - t0; // the bit's tone, set when the one before it ended
            if ((at < due) || (at > due + 4 * READ_US)) {
                late = (int)i;
            }
            hz = want;
            change++;
        }
    }
    snprintf(what, sizeof(what), "%s: each bit's tone, LSB first (first wrong: bit %d)", name, wrong_tone);
    CHECK(what, wrong_tone < 0);
    snprintf(what, sizeof(what), "%s: no other tone change", name);
    CHECK(what, change == tone_count);
    snprintf(what, sizeof(what), "%s: each change on its bit's time (first off: bit %d)", name, late);
    CHECK(what, late < 0);
    uint32_t length = (uint32_t)(((uint64_t)count * 1000000u) / baud);
    snprintf(what, sizeof(what), "%s: the end after the last bit, no drift (%lu us, expected %lu)", name,
             (unsigned long)(tone_end_us - t0), (unsigned long)length);
    CHECK(what, (tone_end_us - t0) >= length && (tone_end_us - t0) <= length + 4 * READ_US);
}

static void frame(void)
{
    static uint8_t long_frame[256];

    for (unsigned i = 0; i < sizeof(long_frame); i++) {
        long_frame[i] = (uint8_t)(i * 37u + 11u);
    }
    static const uint8_t lsb_first[] = {0x01, 0x80}; // a space, 14 marks, a space
    frame_at("1200 baud", FRAME, (uint16_t)(sizeof(FRAME) * 8), false, 1000);
    frame_at("300 baud", FRAME, (uint16_t)(sizeof(FRAME) * 8), true, 1000);
    frame_at("LSB first", lsb_first, 16, false, 1000);
    frame_at("2048 bits at 1200 baud", long_frame, (uint16_t)(sizeof(long_frame) * 8), false, 1000);
    frame_at("over the microsecond clock's wrap", long_frame, (uint16_t)(sizeof(long_frame) * 8), false,
             0xFFFFFFFFu - 1000000u);
    frame_at("part of a byte: 5 bits", lsb_first, 5, false, 1000);
}

// The lower tasks (input each 10 ms, UI) not kept from the CPU for the frame (audit C-14), with the bits still on time
// when the kernel's tick wakes the task up to 90 us late, at any phase of the ticks against the bits
static void frame_blocks(void)
{
    static uint8_t long_frame[256];
    uint32_t longest = 0;

    for (unsigned i = 0; i < sizeof(long_frame); i++) {
        long_frame[i] = (uint8_t)(i * 37u + 11u);
    }
    tick_wake_us = 90;
    frame_at("1200 baud, tick wakes", long_frame, (uint16_t)(sizeof(long_frame) * 8), false, 1000);
    CHECK("1200 baud: no delay inside the frame (a bit is shorter than a tick)", delays == 1);
    for (tick_phase_us = 0; tick_phase_us < 1000; tick_phase_us += 25) {
        frame_at("300 baud, tick wakes", long_frame, (uint16_t)(sizeof(long_frame) * 8), true, 1000);
        longest = (longest_busy_us > longest) ? longest_busy_us : longest;
    }
    if (longest >= 10000) {
        printf("FAIL 300 baud, 2048 bits: busy less than an input pass (10 ms) at a time: %lu us\n",
               (unsigned long)longest);
        failures++;
    }
    tick_wake_us = tick_phase_us = 0;
}

int main(int argc, char **argv)
{
    static const struct {
        const char *name;
        void (*run)(void);
    } scenarios[] = {
        {"refusals", refusals}, {"requests", requests}, {"channel_changed", channel_changed},
        {"can_start", can_start}, {"retune", retune},   {"frame", frame},
        {"frame_blocks", frame_blocks},
    };

    for (unsigned i = 0; i < sizeof(scenarios) / sizeof(scenarios[0]); i++) {
        // [--no-dump]: nothing else is printed anyway (testlib/known_fault.py)
        if (((argc == 2) || ((argc == 3) && (strcmp(argv[2], "--no-dump") == 0))) &&
            (strcmp(argv[1], scenarios[i].name) == 0)) {
            scenarios[i].run();
            printf("END %d\n", failures);
            return failures ? 1 : 0;
        }
    }
    fprintf(stderr, "usage: %s SCENARIO\n", argv[0]);
    return 2;
}
