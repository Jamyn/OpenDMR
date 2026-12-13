/*
 * Copyright (C) 2026 Junqiang Shi, VA3BPF / BG8AM
 *
 * Redistribution and use in source and binary forms, with or without modification, are permitted provided that the
 * following conditions are met:
 *
 * 1. Redistributions of source code must retain the above copyright notice, this list of conditions and the following
 *    disclaimer.
 *
 * 2. Redistributions in binary form must reproduce the above copyright notice, this list of conditions and the
 *    following disclaimer in the documentation and/or other materials provided with the distribution.
 *
 * 3. Neither the name of the copyright holder nor the names of its contributors may be used to endorse or promote
 *    products derived from this software without specific prior written permission.
 *
 * 4. Use of this source code or binary releases for commercial purposes is strictly forbidden without the written
 *    permission of the copyright holder. This includes, without limitation, incorporation in a commercial product or
 *    incorporation into a product or project which allows commercial use.
 *
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDER AND CONTRIBUTORS "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES,
 * INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
 * DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
 * SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
 * SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY,
 * WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
 * OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */

/*
 * OpenDMR, service: the frequency correction (freq_cal.h).
 *
 * Why the tuning and not the crystal's trim: the trim (RF_MOD_BIAS_CTRL's high half, the factory "RX Freq Adjust")
 * moves receive and transmit together, but in steps of 33 - 36 Hz at 433 MHz that differ from radio to radio, and
 * only +-16 steps were linear (measured 2026-12-12 on COM22 / COM23); SIG_CENTER did nothing in FM. The FD6818's
 * frequency words are 10 Hz: the correction there is within 5 Hz, in proportion to the frequency on every band.
 *
 * The estimate (measured offline on 0.5 s recordings of COM23 and an IC-705, 2026-12-12): an FM carrier, received as
 * USB 1.5 kHz under it, is a tone at 1500 Hz plus the offset with the modulation's sidebands around it. With a CTCSS
 * tone the carrier is not the strongest line (88.5 Hz: the third sideband was), but the spectrum is mirror symmetric
 * about the carrier: its centre of symmetry is where the self convolution of the amplitude spectrum peaks. The
 * spectrum: 512 point Hann windowed segments, half overlapping, their power averaged (within 0.5 Hz of one 4096
 * point FFT; DCS 1 Hz). Then a = power^(1/4) (the square root of the amplitude, to weigh the weak lines up), less its
 * median (the noise), negatives 0. A carrier: the strongest a at least 4 times the median (24 dB in power; the
 * receiver's own spurs without a signal were 16 dB, signals 26 - 62 dB).
 */

#include <string.h>
#include "flash.h"
#include "trx.h"
#include "freq_cal.h"

#define ADDRESS 0x6150     // after our options (extra_options.c, 0x6140, 16 bytes), in the settings' sector
#define MAGIC   0x4C414346 // "FCAL"

typedef struct {
    uint32_t magic;
    int32_t ppb;
    uint32_t spare[2]; // 0xFF
} block_t;

_Static_assert(sizeof(block_t) == 16, "the block's size is its place in the window");

static int32_t correction; // ppb

void freq_cal_load(void)
{
    block_t block;

    correction = 0;
    if (flash_read(ADDRESS, (uint8_t *)&block, sizeof(block)) && (block.magic == MAGIC) &&
        (block.ppb >= -FREQ_CAL_PPB_MAX) && (block.ppb <= FREQ_CAL_PPB_MAX)) {
        correction = block.ppb;
    }
    trx_set_correction(correction);
}

int32_t freq_cal_ppb(void)
{
    return correction;
}

bool freq_cal_set_ppb(int32_t ppb)
{
    block_t block;

    if ((ppb < -FREQ_CAL_PPB_MAX) || (ppb > FREQ_CAL_PPB_MAX)) {
        return false;
    }
    memset(&block, 0xFF, sizeof(block));
    block.magic = MAGIC;
    block.ppb = ppb;
    if (!flash_write(ADDRESS, (const uint8_t *)&block, sizeof(block))) {
        return false;
    }
    correction = ppb;
    trx_set_correction(ppb);
    return true;
}

// The CPS writes a 4 KB sector of the window: the correction belongs to this radio's crystal, not to the codeplug
void freq_cal_keep_block(uint32_t sector_address, uint8_t *sector)
{
    if ((ADDRESS >= sector_address) && ((ADDRESS + sizeof(block_t)) <= (sector_address + FLASH_SECTOR_SIZE))) {
        block_t stored;

        if (flash_read(ADDRESS, (uint8_t *)&stored, sizeof(stored))) {
            memcpy(&sector[ADDRESS - sector_address], &stored, sizeof(stored));
        }
    }
}

/* The estimate */

#define OVERLAY_BSS __attribute__((section(".ssbr_bss"))) // the SSB receiver's RAM (ckcpu.ld): only used while it runs
#define SEGMENT     512
#define HALF_N      (SEGMENT / 2) // the complex FFT's size: a real segment as z[m] = x[2m] + j x[2m + 1]
#define HOP         (SEGMENT / 2)
#define BIN_LO      19  // 300 Hz / 15.625 Hz
#define BIN_HI      172 // 2700 Hz, not included
#define BINS        (BIN_HI - BIN_LO)
#define CARRIER_MIN 4 // the strongest a over the median: 24 dB in power

static int32_t re[HALF_N] OVERLAY_BSS;
static int32_t im[HALF_N] OVERLAY_BSS;
static uint64_t power[BINS] OVERLAY_BSS;

// cos(2 pi k / 512), Q15, k = 0 .. 128
static const int16_t COS_QUARTER[129] = {
    32767, 32765, 32757, 32745, 32728, 32705, 32678, 32646, 32609, 32567, 32521, 32469,
    32412, 32351, 32285, 32213, 32137, 32057, 31971, 31880, 31785, 31685, 31580, 31470,
    31356, 31237, 31113, 30985, 30852, 30714, 30571, 30424, 30273, 30117, 29956, 29791,
    29621, 29447, 29268, 29085, 28898, 28706, 28510, 28310, 28105, 27896, 27683, 27466,
    27245, 27019, 26790, 26556, 26319, 26077, 25832, 25582, 25329, 25072, 24811, 24547,
    24279, 24007, 23731, 23452, 23170, 22884, 22594, 22301, 22005, 21705, 21403, 21096,
    20787, 20475, 20159, 19841, 19519, 19195, 18868, 18537, 18204, 17869, 17530, 17189,
    16846, 16499, 16151, 15800, 15446, 15090, 14732, 14372, 14010, 13645, 13279, 12910,
    12539, 12167, 11793, 11417, 11039, 10659, 10278, 9896, 9512, 9126, 8739, 8351,
    7962, 7571, 7179, 6786, 6393, 5998, 5602, 5205, 4808, 4410, 4011, 3612,
    3212, 2811, 2410, 2009, 1608, 1206, 804, 402, 0,
};

static int32_t cos512(uint32_t k)
{
    k &= SEGMENT - 1;
    if (k <= 128) {
        return COS_QUARTER[k];
    }
    if (k <= 256) {
        return -COS_QUARTER[256 - k];
    }
    if (k <= 384) {
        return -COS_QUARTER[k - 256];
    }
    return COS_QUARTER[512 - k];
}

static int32_t sin512(uint32_t k)
{
    return cos512(k + 384); // sin x = cos(x - pi / 2)
}

// x times e^(-j 2 pi k / 512), Q15
static void rotate(int32_t *xr, int32_t *xi, uint32_t k)
{
    int64_t c = cos512(k);
    int64_t s = sin512(k);
    int32_t r = (int32_t)(((*xr * c) + (*xi * s)) >> 15);
    int32_t i = (int32_t)(((*xi * c) - (*xr * s)) >> 15);

    *xr = r;
    *xi = i;
}

// re / im: the 256 point FFT in place (radix 2, the bit reversed order first). Grows by up to 256: inputs of 16 bits
// stay within 24
static void fft256(void)
{
    for (uint32_t i = 1, j = 0; i < HALF_N; i++) {
        uint32_t bit = HALF_N >> 1;

        for (; j & bit; bit >>= 1) {
            j ^= bit;
        }
        j ^= bit;
        if (i < j) {
            int32_t t = re[i];

            re[i] = re[j];
            re[j] = t;
            t = im[i];
            im[i] = im[j];
            im[j] = t;
        }
    }
    for (uint32_t len = 2; len <= HALF_N; len <<= 1) {
        uint32_t step = SEGMENT / len; // e^(-j 2 pi n / len) = e^(-j 2 pi (n step) / 512)

        for (uint32_t start = 0; start < HALF_N; start += len) {
            for (uint32_t n = 0; n < len / 2; n++) {
                uint32_t a = start + n;
                uint32_t b = a + (len / 2);
                int32_t br = re[b];
                int32_t bi = im[b];

                rotate(&br, &bi, n * step);
                re[b] = re[a] - br;
                im[b] = im[a] - bi;
                re[a] += br;
                im[a] += bi;
            }
        }
    }
}

// One segment's power added (the bins BIN_LO .. BIN_HI): from the packed complex FFT, X[k] = E[k] + W^k O[k] with
// E = (Z[k] + Z*[256 - k]) / 2, O = (Z[k] - Z*[256 - k]) / 2j
static void add_segment(const int16_t *x, int32_t mean)
{
    for (uint32_t m = 0; m < HALF_N; m++) {
        int32_t w0 = (32767 - cos512(2 * m)) / 2; // Hann, Q15
        int32_t w1 = (32767 - cos512((2 * m) + 1)) / 2;

        re[m] = ((x[2 * m] - mean) * w0) >> 15;
        im[m] = ((x[(2 * m) + 1] - mean) * w1) >> 15;
    }
    fft256();
    for (uint32_t k = BIN_LO; k < BIN_HI; k++) {
        int32_t cr = re[HALF_N - k]; // Z*[256 - k] (k > 0 here)
        int32_t ci = -im[HALF_N - k];
        int32_t er = (re[k] + cr) / 2;
        int32_t ei = (im[k] + ci) / 2;
        int32_t dr = re[k] - cr;
        int32_t di = im[k] - ci;
        int32_t or_ = di / 2; // (dr + j di) / 2j
        int32_t oi = -dr / 2;

        rotate(&or_, &oi, k);
        int64_t xr = er + or_;
        int64_t xi = ei + oi;

        power[k - BIN_LO] += (uint64_t)((xr * xr) + (xi * xi));
    }
}

static uint64_t isqrt64(uint64_t v)
{
    uint64_t root = 0;
    uint64_t bit = 1ULL << 62;

    while (bit > v) {
        bit >>= 2;
    }
    while (bit) {
        if (v >= root + bit) {
            v -= root + bit;
            root = (root >> 1) + bit;
        } else {
            root >>= 1;
        }
        bit >>= 2;
    }
    return root;
}

static int64_t self_convolution(const int32_t *b, int32_t k)
{
    int64_t sum = 0;
    int32_t first = (k >= BINS) ? (k - BINS + 1) : 0;
    int32_t last = (k < BINS) ? k : (BINS - 1);

    for (int32_t i = first; i <= last; i++) {
        sum += (int64_t)b[i] * b[k - i];
    }
    return sum;
}

bool freq_cal_estimate(const int16_t *samples, uint32_t count, int32_t *offset_centihz)
{
    int32_t mean = 0;
    int64_t sum = 0;

    if (count < SEGMENT) {
        return false;
    }
    for (uint32_t i = 0; i < count; i++) {
        sum += samples[i];
    }
    mean = (int32_t)(sum / (int64_t)count);
    memset(power, 0, sizeof(power));
    for (uint32_t at = 0; (at + SEGMENT) <= count; at += HOP) {
        add_segment(&samples[at], mean);
    }

    // a = power^(1/4) x 16, into re; its median through a sorted copy in im
    int32_t *a = re;
    int32_t *sorted = im;

    for (uint32_t i = 0; i < BINS; i++) {
        a[i] = (int32_t)isqrt64(isqrt64(power[i]) << 8);
        int32_t j = (int32_t)i - 1;

        for (; (j >= 0) && (sorted[j] > a[i]); j--) {
            sorted[j + 1] = sorted[j];
        }
        sorted[j + 1] = a[i];
    }
    int32_t median = sorted[BINS / 2];
    int32_t peak = sorted[BINS - 1];

    if ((peak <= 0) || (peak < (CARRIER_MIN * median))) {
        return false;
    }
    for (uint32_t i = 0; i < BINS; i++) {
        a[i] = (a[i] > median) ? (a[i] - median) : 0;
    }

    // The self convolution's peak: k = 2 x the centre's bin (less 2 BIN_LO), then a parabola through it
    int32_t best_k = 1;
    int64_t best = -1;

    for (int32_t k = 1; k < (2 * BINS) - 2; k++) {
        int64_t c = self_convolution(a, k);

        if (c > best) {
            best = c;
            best_k = k;
        }
    }
    int64_t y0 = self_convolution(a, best_k - 1);
    int64_t y2 = self_convolution(a, best_k + 1);
    int64_t num = y0 - y2;
    int64_t den = 2 * (y0 - (2 * best) + y2);
    int64_t d_q16 = 0;

    while ((den > (1LL << 30)) || (den < -(1LL << 30))) {
        den /= 2;
        num /= 2;
    }
    if (den != 0) {
        d_q16 = (num * 65536) / den;
    }
    // the centre in Hz: (2 BIN_LO + k + d) x 15.625 / 2 = (...) x 125 / 16; in 0.01 Hz
    int64_t centre = ((((int64_t)((2 * BIN_LO) + best_k) * 65536) + d_q16) * 12500) / (16 * 65536);

    *offset_centihz = (int32_t)centre - (FREQ_CAL_TONE_HZ * 100);
    return true;
}
