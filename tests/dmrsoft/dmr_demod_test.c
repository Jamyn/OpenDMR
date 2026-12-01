/*
 * src/services/dmr_demod.c on the PC: a DMR signal made here (dmr_signal.c, from ETSI TS 102 361-1 10.2, not from the
 * demodulator) through dmr_demod_samples(), the bursts it gives checked against those sent.
 *
 * Expected, from dmr_demod.h's contract: each burst's 264 bits and the CACH's 24 as sent, the sync kind of Table 9.2
 * found, its time (symbol 0, Q4 samples, the receive filter's 10 samples of delay in) within half a sample; the
 * time line found wherever it starts; noise or 4FSK without a sync never locks; a signal gone is let go after 26
 * bursts without a sync and found again when it comes back.
 *   dmr_demod_test <scenario>
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dmr_demod.h"
#include "dmr_l2.h"
#include "dmr_signal.h"

#define SCALE     3000 // sample units per level: +3 near 9000, as a strong signal on the radio
#define RRC_DELAY 10   // the receive filter's 21 taps
#define MAXB      1400
#define MAXS      (SIG_MAX_SYMS * 5 / 3 + 4000)

// Table 9.2, as hex: BS voice, BS data, MS voice, MS data, TS1 voice, TS1 data, TS2 voice, TS2 data
static const uint64_t sync_hex[DMR_SYNC_KINDS] = {0, 0x755FD7DF75F7, 0xDFF57D75DF5D, 0x7F7D5DD57DFD, 0xD5D7F77FD757,
                                                  0x5D577F7757FF, 0xF7FDD5DDFD55, 0x7DFFD5F55D5F, 0xD7557F5FF7F5};

static int failures;
static dmr_demod dm;
static sig_syms syms;
static int16_t audio[MAXS];
static uint32_t seed = 1;

#define CHECK(cond, ...)                                                                                              \
    do {                                                                                                               \
        if (!(cond)) {                                                                                                 \
            printf("FAIL " __VA_ARGS__);                                                                               \
            printf("\n");                                                                                              \
            failures++;                                                                                                \
        }                                                                                                              \
    } while (0)

/* ---- what was sent ---- */

typedef struct {
    uint8_t bits[33];
    uint32_t cach;
    int kind;     // the sync in it, DMR_SYNC_NONE: none
    double at;    // its symbol 0's time, samples (receive filter delay in)
    int bs;       // with a CACH
} sent_t;

static sent_t sent[MAXB];
static int n_sent;
static double t0_samples; // the stream's sample offset

static void random_burst(uint8_t b[33], int kind)
{
    for (int i = 0; i < 33; i++) {
        seed = seed * 1103515245u + 12345u;
        b[i] = (uint8_t)(seed >> 16);
    }
    if (kind == DMR_SYNC_NONE) {
        return;
    }
    for (int i = 0; i < 48; i++) { // bits 108 - 155
        int bit = 108 + i, v = (int)((sync_hex[kind] >> (47 - i)) & 1);
        b[bit >> 3] = (uint8_t)((b[bit >> 3] & ~(0x80 >> (bit & 7))) | (v << (7 - (bit & 7))));
    }
}

static void add_slot(int kind, int bs, int tc)
{
    sent_t *s = &sent[n_sent++];
    random_burst(s->bits, kind);
    s->kind = kind;
    s->bs = bs;
    s->cach = bs ? sig_cach(1, tc, n_sent & 3) : 0;
    int sym0 = syms.n + (bs ? 12 : 6);
    s->at = t0_samples + RRC_DELAY + sym0 * 5.0 / 3.0;
    if (bs) {
        sig_bs_slot(&syms, s->cach, s->bits);
    } else {
        sig_ms_slot(&syms, s->bits);
    }
}

/* ---- what came out ---- */

typedef struct {
    dmr_burst_t b;
} got_t;

static got_t got[MAXB * 2];
static int n_got;
static int cach_skip = -1; // a burst out whose CACH is not checked (see scenario_late)

static void on_burst(void *ctx, const dmr_burst_t *b)
{
    (void)ctx;
    if (n_got < MAXB * 2) {
        got[n_got++].b = *b;
    }
}

// sent burst nearest in time to a burst out (-1: none within a sample)
static int match(const dmr_burst_t *b)
{
    double at = b->at / 16.0;
    int best = -1;
    double bd = 1.0;
    for (int i = 0; i < n_sent; i++) {
        double d = at - sent[i].at;
        d = (d < 0) ? -d : d;
        if (d < bd) {
            bd = d;
            best = i;
        }
    }
    return best;
}

static void start(void)
{
    dmr_demod_init(&dm, on_burst, NULL);
    sig_reset(&syms);
    n_sent = n_got = 0;
    cach_skip = -1;
}

// the symbols so far rendered and fed in chunks (the recording's halves of 256)
static void feed(double scale, double dc, int noise, int chunk)
{
    int n = sig_render(&syms, t0_samples, scale, dc, noise, &seed, audio, MAXS);
    for (int i = 0; i < n; i += chunk) {
        dmr_demod_samples(&dm, &audio[i], (n - i < chunk) ? (n - i) : chunk);
    }
}

// every burst out with a sync: the bits, the CACH (BS), the kind, the time as sent; returns the bursts matched
static int check_all(const char *what, int need_from, int need_to)
{
    int matched = 0;
    for (int g = 0; g < n_got; g++) {
        const dmr_burst_t *b = &got[g].b;
        int i = match(b);
        if (i < 0) {
            continue;
        }
        matched++;
        const sent_t *s = &sent[i];
        double err = b->at / 16.0 - s->at;
        CHECK((err > -0.5) && (err < 0.5), "%s: burst %d at %.2f samples, sent at %.2f", what, i, b->at / 16.0, s->at);
        if (s->kind != DMR_SYNC_NONE) {
            CHECK(b->sync == s->kind, "%s: burst %d sync %d, expected %d", what, i, b->sync, s->kind);
            CHECK(b->since_sync == 0, "%s: burst %d since_sync %d, expected 0", what, i, b->since_sync);
        }
        int bad = 0;
        for (int k = 0; k < 33; k++) {
            bad += __builtin_popcount((unsigned)(b->bits[k] ^ s->bits[k]));
        }
        CHECK(bad == 0, "%s: burst %d has %d bit errors, expected 0", what, i, bad);
        if (s->bs && (g != cach_skip)) {
            CHECK(b->cach == s->cach, "%s: burst %d CACH %06X, expected %06X", what, i, (unsigned)b->cach,
                  (unsigned)s->cach);
        }
        CHECK(b->mse < 77, "%s: burst %d mse %d (Q8 level^2), expected a clean signal's < 0.3", what, i, (int)b->mse);
    }
    for (int i = need_from; i < need_to; i++) {
        int found = 0;
        for (int g = 0; g < n_got; g++) {
            found |= (match(&got[g].b) == i);
        }
        CHECK(found, "%s: burst %d sent, not given", what, i);
    }
    return matched;
}

/* ---- the scenarios ---- */

// a repeater's downlink: data sync in TS1, voice sync in TS2, every burst; at a sample offset
static void clean(double offset, double scale, double dc, int noise)
{
    start();
    t0_samples = offset;
    sig_gap(&syms, 200);
    for (int j = 0; j < 30; j++) {
        add_slot((j & 1) ? DMR_SYNC_BS_VOICE : DMR_SYNC_BS_DATA, 1, j & 1);
    }
    sig_gap(&syms, 400);
    feed(scale, dc, noise, 256);
    check_all("clean", 0, 30);
    CHECK(dm.syncs == 1, "clean: syncs %u, expected 1 (found once, then followed)", (unsigned)dm.syncs);
    CHECK(dm.relocks == 0, "clean: relocks %u, expected 0", (unsigned)dm.relocks);
    CHECK(((dm.g >> 8) > scale * 0.8) && ((dm.g >> 8) < scale * 1.2), "clean: gain %d per level, expected near %.0f",
          (int)(dm.g >> 8), scale);
}

static void scenario_clean(void)
{
    clean(0, SCALE, 0, 150);
}

static void scenario_offset(void)
{
    // the time line anywhere: odd fractions of a sample and a long lead in
    static const double offs[] = {0.37, 1234.5, 777.81, 3001.2};
    for (unsigned k = 0; k < sizeof(offs) / sizeof(offs[0]); k++) {
        clean(offs[k], SCALE, 0, 150);
    }
}

static void scenario_level(void)
{
    clean(10.3, 700, 0, 60);     // weak: +3 near 2100
    clean(50.6, 3000, 4000, 150); // the discriminator's DC off by more than a level
    clean(20.1, 3000, -3500, 150);
    // under the gain the hunting takes (80 a level): nothing
    start();
    t0_samples = 5;
    sig_gap(&syms, 200);
    for (int j = 0; j < 20; j++) {
        add_slot(DMR_SYNC_BS_DATA, 1, j & 1);
    }
    feed(40, 0, 2, 256);
    CHECK(dm.syncs == 0, "too weak: syncs %u, expected 0", (unsigned)dm.syncs);
    CHECK(n_got == 0, "too weak: %d bursts given, expected none", n_got);
}

// every sync kind, also MS and direct mode signals (guard, no CACH), the voice ones every 6th slot as in a superframe
static void scenario_kinds(void)
{
    for (int kind = DMR_SYNC_BS_VOICE; kind < DMR_SYNC_KINDS; kind++) {
        start();
        t0_samples = 3.3 * kind;
        int bs = DMR_SYNC_IS_BS(kind);
        sig_gap(&syms, 300);
        for (int j = 0; j < 24; j++) {
            add_slot(((j % 6) == 0) ? kind : DMR_SYNC_NONE, bs, 0);
        }
        add_slot(kind, bs, 0);
        sig_gap(&syms, 400);
        feed(SCALE, 0, 150, 128);
        check_all("kinds", 0, 25);
        int with = 0;
        for (int g = 0; g < n_got; g++) {
            with += (got[g].b.sync == kind);
            CHECK((got[g].b.sync == kind) || (got[g].b.sync == DMR_SYNC_NONE), "kinds: sync %d found, sent only %d",
                  got[g].b.sync, kind);
        }
        CHECK(with == 5, "kinds %d: %d bursts with its sync, expected 5", kind, with);
        // between syncs the slots since one count up (the 5 slots after each)
        for (int g = 1; g < n_got; g++) {
            if (got[g].b.sync == DMR_SYNC_NONE) {
                CHECK(got[g].b.since_sync == got[g - 1].b.since_sync + 1, "kinds: since_sync %d after %d",
                      got[g].b.since_sync, got[g - 1].b.since_sync);
            }
        }
    }
}

// noise only, then 4FSK of random symbols (a carrier, no sync): never locked
static void scenario_noise(void)
{
    start();
    static int16_t x[8000 * 4];
    sig_noise(x, 8000 * 4, 6000, &seed);
    for (int i = 0; i < 8000 * 4; i += 256) {
        dmr_demod_samples(&dm, &x[i], 256);
    }
    CHECK(dm.syncs == 0, "noise: syncs %u, expected 0", (unsigned)dm.syncs);
    CHECK(!dm.locked, "noise: locked");
    CHECK(n_got == 0, "noise: %d bursts given, expected none", n_got);
    start();
    t0_samples = 0;
    for (int j = 0; j < 120; j++) {
        add_slot(DMR_SYNC_NONE, 1, j & 1);
    }
    feed(SCALE, 0, 150, 256);
    CHECK(dm.syncs == 0, "random symbols: syncs %u, expected 0", (unsigned)dm.syncs);
    CHECK(n_got == 0, "random symbols: %d bursts given, expected none", n_got);
}

// a signal that stops: followed 26 bursts without a sync (since_sync 1 .. 26), then let go; found again later
static void scenario_lost(void)
{
    start();
    t0_samples = 100.25;
    sig_gap(&syms, 100);
    for (int j = 0; j < 10; j++) {
        add_slot(DMR_SYNC_BS_DATA, 1, j & 1);
    }
    int stop = syms.n;
    sig_gap(&syms, 144 * 40); // 1.2 s of nothing
    for (int j = 0; j < 10; j++) {
        add_slot(DMR_SYNC_MS_DATA, 0, 0);
    }
    sig_gap(&syms, 300);
    feed(SCALE, 0, 150, 256);
    check_all("lost", 0, 20);
    CHECK(dm.lost == 1, "lost: lost %u, expected 1", (unsigned)dm.lost);
    CHECK(dm.syncs == 2, "lost: syncs %u, expected 2 (again after the gap)", (unsigned)dm.syncs);
    int after = 0, max_since = 0;
    double stop_at = t0_samples + RRC_DELAY + stop * 5.0 / 3.0;
    for (int g = 0; g < n_got; g++) {
        if ((got[g].b.at / 16.0 > stop_at) && (got[g].b.at / 16.0 < sent[10].at - 100)) {
            after++;
            max_since = (got[g].b.since_sync > max_since) ? got[g].b.since_sync : max_since;
        }
    }
    CHECK(after == 26, "lost: %d bursts given after the signal stopped, expected 26", after);
    CHECK(max_since == 26, "lost: since_sync reached %d, expected 26", max_since);
}

// locked on one transmission, another with its own timing (70.4 samples off the time line) takes over
static void scenario_relock(void)
{
    start();
    t0_samples = 3;
    sig_gap(&syms, 100);
    for (int j = 0; j < 8; j++) {
        add_slot(DMR_SYNC_BS_DATA, 1, j & 1);
    }
    // no gap in time: the next signal's slots are offset by 42 symbols and a fraction of a sample
    sig_gap(&syms, 42);
    t0_samples += 0.4;
    for (int j = 0; j < 12; j++) {
        add_slot(DMR_SYNC_TS1_DATA, 0, 0);
    }
    sig_gap(&syms, 300);
    feed(SCALE, 0, 150, 256);
    // dmr_demod.c:226: a new time line's first burst not before the next one due on the old line, so the new signal's
    // first burst, in a slot the old line already gave (without a sync), is skipped: from its second on
    check_all("relock", 0, 8);
    check_all("relock", 9, 20);
    CHECK(dm.relocks == 1, "relock: relocks %u, expected 1", (unsigned)dm.relocks);
}

// the task late: more than the ring in one go while locked; the time line lost, found again after
static void scenario_late(void)
{
    start();
    t0_samples = 0;
    sig_gap(&syms, 100);
    for (int j = 0; j < 60; j++) {
        add_slot(DMR_SYNC_BS_DATA, 1, j & 1);
    }
    int n = sig_render(&syms, t0_samples, SCALE, 0, 150, &seed, audio, MAXS);
    int i = 0;
    for (; i < 3000; i += 256) {
        dmr_demod_samples(&dm, &audio[i], 256);
    }
    CHECK(dm.locked, "late: not locked before the gap");
    // 375 ms at once, more than the 256 ms kept (afrx.c hands at most a half, 256, so only a host can do this): the
    // first burst found after it can start, CACH first, before the oldest sample kept, so its CACH is not checked
    cach_skip = n_got;
    dmr_demod_samples(&dm, &audio[i], 3000);
    i += 3000;
    CHECK(dm.lost == 1, "late: lost %u after the late read, expected 1", (unsigned)dm.lost);
    for (; i < n; i += 256) {
        dmr_demod_samples(&dm, &audio[i], (n - i < 256) ? (n - i) : 256);
    }
    check_all("late", 0, 5);
    CHECK(dm.syncs == 2, "late: syncs %u, expected 2", (unsigned)dm.syncs);
    CHECK(dm.locked, "late: not locked again");
}

// past the times' rebase (2^18 samples, 33 s): the bursts and their times go on as before
static void scenario_rebase(void)
{
    start();
    t0_samples = 0.5;
    sig_gap(&syms, 20);
    int slots = 1150; // 34.5 s
    for (int j = 0; j < slots; j++) {
        add_slot(((j % 12) < 2) ? DMR_SYNC_BS_DATA : DMR_SYNC_NONE, 1, j & 1);
    }
    feed(SCALE, 0, 150, 256);
    int m = check_all("rebase", 0, slots - 2);
    CHECK(m >= slots - 2, "rebase: %d bursts matched, expected %d", m, slots - 2);
    CHECK(dm.rebased > 0, "rebase: never rebased");
    CHECK(dm.lost == 0, "rebase: lost %u, expected 0", (unsigned)dm.lost);
}

int main(int argc, char **argv)
{
    static const struct {
        const char *name;
        void (*fn)(void);
    } list[] = {
        {"clean", scenario_clean}, {"offset", scenario_offset}, {"level", scenario_level},
        {"kinds", scenario_kinds}, {"noise", scenario_noise},   {"lost", scenario_lost},
        {"relock", scenario_relock}, {"late", scenario_late},  {"rebase", scenario_rebase},
    };
    int ran = 0;
    for (unsigned i = 0; i < sizeof(list) / sizeof(list[0]); i++) {
        if ((argc < 2) || !strcmp(argv[1], list[i].name)) {
            list[i].fn();
            ran++;
        }
    }
    if (!ran) {
        printf("FAIL unknown scenario %s\n", argv[1]);
        return 1;
    }
    if (failures) {
        printf("%d failures\n", failures);
        return 1;
    }
    printf("ok\n");
    return 0;
}
