/*
 * tests/dmrsoft: a DMR signal as the FM discriminator gives it at 8 kHz, made without the firmware's demodulator.
 *
 * ETSI TS 102 361-1 10.2: 4800 symbols/s, dibit 01 +3, 00 +1, 10 -1, 11 -3 (Table 10.3), root raised cosine shaping
 * (alpha 0.2). A burst is 132 symbols; a BS signal sends its 12 CACH symbols before each one, an MS signal leaves 6
 * symbols of guard each side (no carrier). The CACH's TACT is Hamming (7,4) at the bits of Annex B.9.
 */
#ifndef DMR_SIGNAL_H
#define DMR_SIGNAL_H

#include <stdint.h>

#define SIG_SLOT_SYMS 144 // a 30 ms timeslot
#define SIG_MAX_SYMS  (SIG_SLOT_SYMS * 1400)

typedef struct {
    int8_t lv[SIG_MAX_SYMS]; // each symbol's level, 0: no carrier
    int n;
} sig_syms;

void sig_reset(sig_syms *s);
void sig_gap(sig_syms *s, int symbols);                      // no carrier
void sig_dibits(sig_syms *s, const uint8_t *dibits, int n);  // dibit values 0 .. 3
void sig_bs_slot(sig_syms *s, uint32_t cach, const uint8_t burst[33]);
void sig_ms_slot(sig_syms *s, const uint8_t burst[33]);      // guard, burst, guard
void sig_burst_dibits(const uint8_t burst[33], uint8_t out[132]);

// The CACH's 24 bits (first sent the MSB): TACT of at, tc, lcss; the CACH signalling bits 0
uint32_t sig_cach(int at, int tc, int lcss);

// The symbols as samples from sample offset t0 on (fractions allowed): scale sample units per level, plus dc and
// uniform noise of +-noise; returns the samples written (at most cap)
int sig_render(const sig_syms *s, double t0, double scale, double dc, int noise, uint32_t *seed, int16_t *out,
               int cap);
// noise alone: sum of 4 uniforms (roughly Gaussian), rms about amp
void sig_noise(int16_t *out, int n, int amp, uint32_t *seed);

#endif
