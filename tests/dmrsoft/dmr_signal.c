/*
 * tests/dmrsoft: the DMR signal at 8 kHz (dmr_signal.h). The shaping is a textbook root raised cosine, alpha 0.2,
 * over +-8 symbols, scaled so a long run of one level gives that level.
 */
#include <math.h>
#include <string.h>

#include "dmr_signal.h"

#define SPAN   8   // symbols each side of the pulse
#define FINE   64  // pulse table points per symbol
#define ALPHA  0.2
#define SPS    (8000.0 / 4800.0)

static double pulse[2 * SPAN * FINE + 1];
static int pulse_ready;

static double rrc(double t)
{
    const double pi = 3.14159265358979323846, a = ALPHA;
    if (fabs(t) < 1e-9) {
        return 1.0 - a + 4.0 * a / pi;
    }
    if (fabs(fabs(t) - 1.0 / (4.0 * a)) < 1e-9) {
        return a / sqrt(2.0) * ((1.0 + 2.0 / pi) * sin(pi / (4.0 * a)) + (1.0 - 2.0 / pi) * cos(pi / (4.0 * a)));
    }
    return (sin(pi * t * (1.0 - a)) + 4.0 * a * t * cos(pi * t * (1.0 + a))) / (pi * t * (1.0 - pow(4.0 * a * t, 2)));
}

static void make_pulse(void)
{
    if (pulse_ready) {
        return;
    }
    double sum = 0;
    for (int k = -SPAN; k <= SPAN; k++) {
        sum += rrc(k);
    }
    for (int i = 0; i <= 2 * SPAN * FINE; i++) {
        pulse[i] = rrc((double)(i - SPAN * FINE) / FINE) / sum;
    }
    pulse_ready = 1;
}

void sig_reset(sig_syms *s)
{
    s->n = 0;
}

void sig_gap(sig_syms *s, int symbols)
{
    for (int i = 0; (i < symbols) && (s->n < SIG_MAX_SYMS); i++) {
        s->lv[s->n++] = 0;
    }
}

void sig_dibits(sig_syms *s, const uint8_t *dibits, int n)
{
    static const int8_t level[4] = {1, 3, -1, -3}; // Table 10.3: 00 +1, 01 +3, 10 -1, 11 -3
    for (int i = 0; (i < n) && (s->n < SIG_MAX_SYMS); i++) {
        s->lv[s->n++] = level[dibits[i] & 3];
    }
}

void sig_burst_dibits(const uint8_t burst[33], uint8_t out[132])
{
    for (int k = 0; k < 132; k++) {
        out[k] = (uint8_t)((burst[k >> 2] >> (6 - 2 * (k & 3))) & 3);
    }
}

void sig_bs_slot(sig_syms *s, uint32_t cach, const uint8_t burst[33])
{
    uint8_t d[132];
    for (int k = 0; k < 12; k++) {
        d[k] = (uint8_t)((cach >> (22 - 2 * k)) & 3);
    }
    sig_dibits(s, d, 12);
    sig_burst_dibits(burst, d);
    sig_dibits(s, d, 132);
}

void sig_ms_slot(sig_syms *s, const uint8_t burst[33])
{
    uint8_t d[132];
    sig_gap(s, 6);
    sig_burst_dibits(burst, d);
    sig_dibits(s, d, 132);
    sig_gap(s, 6);
}

uint32_t sig_cach(int at, int tc, int lcss)
{
    // Hamming (7,4): H2 = d0 ^ d1 ^ d2, H1 = d1 ^ d2 ^ d3, H0 = d0 ^ d1 ^ d3 (d0 AT, d1 TC, d2 d3 LCSS)
    int d0 = at & 1, d1 = tc & 1, d2 = (lcss >> 1) & 1, d3 = lcss & 1;
    int v[7] = {d0, d1, d2, d3, d0 ^ d1 ^ d2, d1 ^ d2 ^ d3, d0 ^ d1 ^ d3};
    static const int pos[7] = {23, 19, 15, 11, 9, 5, 1}; // B.9: TX(23), TX(19) .. TX(1)
    uint32_t c = 0;
    for (int i = 0; i < 7; i++) {
        c |= (uint32_t)v[i] << pos[i];
    }
    return c;
}

static int uniform(uint32_t *seed, int amp)
{
    *seed = *seed * 1103515245u + 12345u;
    return (int)((*seed >> 8) % (uint32_t)(2 * amp + 1)) - amp;
}

int sig_render(const sig_syms *s, double t0, double scale, double dc, int noise, uint32_t *seed, int16_t *out,
               int cap)
{
    make_pulse();
    int total = (int)ceil(t0 + (s->n + SPAN) * SPS);
    if (total > cap) {
        total = cap;
    }
    for (int i = 0; i < total; i++) {
        double u = (i - t0) / SPS; // in symbols
        int k0 = (int)floor(u);
        double v = 0;
        for (int k = k0 - SPAN; k <= k0 + SPAN + 1; k++) {
            if ((k < 0) || (k >= s->n) || !s->lv[k]) {
                continue;
            }
            double d = (u - k) * FINE + SPAN * FINE;
            int j = (int)floor(d);
            if ((j < 0) || (j >= 2 * SPAN * FINE)) {
                continue;
            }
            double f = d - j;
            v += s->lv[k] * (pulse[j] * (1 - f) + pulse[j + 1] * f);
        }
        double x = v * scale + dc + (noise ? uniform(seed, noise) : 0);
        out[i] = (int16_t)((x > 32767) ? 32767 : (x < -32768) ? -32768 : lrint(x));
    }
    return total;
}

void sig_noise(int16_t *out, int n, int amp, uint32_t *seed)
{
    for (int i = 0; i < n; i++) {
        int v = 0;
        for (int j = 0; j < 4; j++) {
            v += uniform(seed, amp);
        }
        v = v * 7 / 8; // 4 uniforms of +-amp: rms amp * 1.15
        out[i] = (int16_t)((v > 32767) ? 32767 : (v < -32768) ? -32768 : v);
    }
}
