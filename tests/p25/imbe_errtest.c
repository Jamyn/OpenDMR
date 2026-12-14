/*
 * (tests/p25/imbe_errtest.c, run by tests/p25/test_imbe_errors.py.)
 * The decoder's error handling on the PC: speech -> our encoder -> 144-bit frames -> bit errors -> our decoder.
 *
 *   imbe_errtest in.raw out_prefix [seed]
 *
 * in.raw: 8 kHz 16-bit mono. The reference is the same decoder on the error-free frames. Per scenario (bit errors iid
 * over the 144 bits, or bursty: Gilbert-Elliott a frame) it prints the frames muted and repeated, the mean log-spectral
 * distance to the reference over the frames neither muted nor silent in the reference (20 ms, Hann, 256-point FFT,
 * 100..3800 Hz, floor 60 dB under the reference frame's peak), the share of those above 6 dB, and writes
 * out_prefix_<scenario>.wav. The noise generator is reseeded every frame, the same in the reference; row "floor": the
 * error-free frames with other seeds (the metric's floor from the noise alone).
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "imbe.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define NFFT 256
#define SILENT_RMS 100.0 /* reference frames below this (-50 dBFS) are not scored */

static uint64_t rng_s;

static double urand(void) /* splitmix64 -> [0, 1) */
{
    uint64_t z = (rng_s += 0x9E3779B97F4A7C15ull);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    z ^= z >> 31;
    return (double)(z >> 11) / 9007199254740992.0;
}

static void put_le(FILE *f, uint32_t v, int n)
{
    for (int i = 0; i < n; i++) {
        fputc((int)((v >> (8 * i)) & 0xFF), f);
    }
}

static int write_wav(const char *name, const int16_t *s, long n) /* 0: written */
{
    FILE *f = fopen(name, "wb");
    if (!f) {
        perror(name);
        return 1;
    }
    fwrite("RIFF", 1, 4, f);
    put_le(f, (uint32_t)(36 + 2 * n), 4);
    fwrite("WAVEfmt ", 1, 8, f);
    put_le(f, 16, 4);
    put_le(f, 1, 2);
    put_le(f, 1, 2);
    put_le(f, 8000, 4);
    put_le(f, 16000, 4);
    put_le(f, 2, 2);
    put_le(f, 16, 2);
    fwrite("data", 1, 4, f);
    put_le(f, (uint32_t)(2 * n), 4);
    for (long i = 0; i < n; i++) {
        put_le(f, (uint16_t)s[i], 2);
    }
    int bad = ferror(f);
    if (fclose(f) != 0 || bad) {
        perror(name);
        return 1;
    }
    return 0;
}

static void fft(double *re, double *im, int n)
{
    for (int i = 1, j = 0; i < n; i++) {
        int bit = n >> 1;
        for (; j & bit; bit >>= 1) {
            j ^= bit;
        }
        j ^= bit;
        if (i < j) {
            double t = re[i];
            re[i] = re[j];
            re[j] = t;
            t = im[i];
            im[i] = im[j];
            im[j] = t;
        }
    }
    for (int len = 2; len <= n; len <<= 1) {
        double a = -2 * M_PI / len;
        for (int i = 0; i < n; i += len) {
            for (int j = 0; j < len / 2; j++) {
                double wr = cos(a * j), wi = sin(a * j);
                double *ar = &re[i + j], *ai = &im[i + j], *br = &re[i + j + len / 2], *bi = &im[i + j + len / 2];
                double vr = *br * wr - *bi * wi, vi = *br * wi + *bi * wr;
                *br = *ar - vr;
                *bi = *ai - vi;
                *ar += vr;
                *ai += vi;
            }
        }
    }
}

/* power spectrum of one frame in dB, bins k0..k1 */
static void spectrum_db(const int16_t *x, double *db, int k0, int k1)
{
    double re[NFFT], im[NFFT];
    memset(re, 0, sizeof(re));
    memset(im, 0, sizeof(im));
    for (int n = 0; n < IMBE_N; n++) {
        re[n] = x[n] * (0.5 - 0.5 * cos(2 * M_PI * (n + 0.5) / IMBE_N));
    }
    fft(re, im, NFFT);
    for (int k = k0; k <= k1; k++) {
        db[k] = 10 * log10(re[k] * re[k] + im[k] * im[k] + 1e-12);
    }
}

static double frame_lsd(const int16_t *ref, const int16_t *x)
{
    int k0 = (int)ceil(100.0 * NFFT / 8000), k1 = (int)floor(3800.0 * NFFT / 8000);
    double a[NFFT], b[NFFT], mx = -1e9, s = 0;
    spectrum_db(ref, a, k0, k1);
    spectrum_db(x, b, k0, k1);
    for (int k = k0; k <= k1; k++) {
        mx = a[k] > mx ? a[k] : mx;
    }
    for (int k = k0; k <= k1; k++) {
        double fa = a[k] < mx - 60 ? mx - 60 : a[k], fb = b[k] < mx - 60 ? mx - 60 : b[k];
        s += (fa - fb) * (fa - fb);
    }
    return sqrt(s / (k1 - k0 + 1));
}

static double rms(const int16_t *x)
{
    double s = 0;
    for (int n = 0; n < IMBE_N; n++) {
        s += (double)x[n] * x[n];
    }
    return sqrt(s / IMBE_N);
}

static imbe_encoder enc;
static imbe_decoder dec;

static void decode_all(const uint8_t *fr, long nf, int16_t *pcm, char *kind, uint32_t rng)
{
    imbe_dec_init(&dec);
    for (long i = 0; i < nf; i++) {
        /* the noise seed a frame, so that an error does not change the noise of every later frame */
        dec.rng = (uint32_t)(i + 1) * 0x9E3779B1u ^ rng;
        dec.rng = dec.rng ? dec.rng : 1;
        kind[i] = (char)imbe_dec_frame(&dec, fr + 18 * i, pcm + IMBE_N * i);
    }
}

static void flip(uint8_t *f, double ber)
{
    for (int b = 0; b < 144; b++) {
        if (urand() < ber) {
            f[b >> 3] ^= (uint8_t)(0x80 >> (b & 7));
        }
    }
}

int main(int argc, char **argv)
{
    if (argc < 3) {
        fprintf(stderr, "imbe_errtest in.raw out_prefix [seed]\n");
        return 2;
    }
    unsigned long seed = argc > 3 ? strtoul(argv[3], NULL, 0) : 1;
    FILE *in = fopen(argv[1], "rb");
    if (!in) {
        perror(argv[1]);
        return 1;
    }
    long size = fseek(in, 0, SEEK_END) == 0 ? ftell(in) : -1;
    if (size < 2 * IMBE_N || fseek(in, 0, SEEK_SET) != 0) {
        fprintf(stderr, "%s: no whole frame of input\n", argv[1]);
        return 1;
    }
    long nread = size / 2 / IMBE_N, nin = nread + IMBE_ENC_DELAY; /* then silence, to flush the encoder's delay */
    uint8_t *clean = malloc((size_t)nin * 18), *bad = malloc((size_t)nin * 18);
    if (!clean || !bad) {
        fprintf(stderr, "out of memory\n");
        return 1;
    }
    int16_t pcm[IMBE_N];
    long nf = 0;
    imbe_enc_init(&enc);
    for (long i = 0; i < nin; i++) {
        if (i >= nread) {
            memset(pcm, 0, sizeof(pcm));
        } else if (fread(pcm, 2, IMBE_N, in) != IMBE_N) {
            fprintf(stderr, "%s: short read\n", argv[1]);
            return 1;
        }
        if (imbe_enc_frame18(&enc, pcm, clean + 18 * nf)) {
            nf++;
        }
    }
    fclose(in);
    int16_t *ref = malloc(sizeof(int16_t) * IMBE_N * (size_t)nf), *out = malloc(sizeof(int16_t) * IMBE_N * (size_t)nf);
    char *kr = malloc((size_t)nf), *kind = malloc((size_t)nf);
    if (!ref || !out || !kr || !kind) {
        fprintf(stderr, "out of memory\n");
        return 1;
    }
    int failed = 0;
    decode_all(clean, nf, ref, kr, 0);
    char name[1024];
    snprintf(name, sizeof(name), "%s_ref.wav", argv[2]);
    failed |= write_wav(name, ref, nf * IMBE_N);

    static const char *names[] = {"clean", "floor", "iid1", "iid2", "iid3", "iid5", "burst"};
    static const double ber[] = {0, 0, 0.01, 0.02, 0.03, 0.05, 0};
    printf("%-6s %6s %6s %6s %6s %8s %8s %7s\n", "", "frames", "muted%", "rep%", "bits/f", "LSD dB", "garbled%",
           "scored");
    for (int s = 0; s < 7; s++) {
        rng_s = seed * 1000003ull + (uint64_t)s;
        memcpy(bad, clean, (size_t)nf * 18);
        int ge_bad = 0;
        long flips = 0;
        for (long i = 0; i < nf && s >= 2; i++) {
            uint8_t before[18];
            memcpy(before, bad + 18 * i, 18);
            if (s == 6) { /* Gilbert-Elliott: P(good -> bad) 1/12, P(bad -> good) 1/3: 20% bad, bursts of 3 */
                ge_bad = ge_bad ? urand() >= 1.0 / 3 : urand() < 1.0 / 12;
                flip(bad + 18 * i, ge_bad ? 0.08 : 0.005);
            } else {
                flip(bad + 18 * i, ber[s]);
            }
            for (int b = 0; b < 18; b++) {
                flips += __builtin_popcount(before[b] ^ bad[18 * i + b]);
            }
        }
        decode_all(bad, nf, out, kind, s == 1 ? 0x5A5A5A5Au : 0);
        long muted = 0, rep = 0, scored = 0, garbled = 0;
        double lsd = 0;
        for (long i = 0; i < nf; i++) {
            muted += kind[i] == 'M';
            rep += kind[i] == 'R';
            if (kind[i] == 'M' || rms(ref + IMBE_N * i) < SILENT_RMS) {
                continue;
            }
            double d = frame_lsd(ref + IMBE_N * i, out + IMBE_N * i);
            lsd += d;
            garbled += d > 6;
            scored++;
        }
        printf("%-6s %6ld %6.1f %6.1f %6.2f %8.2f %8.1f %7ld\n", names[s], nf, 100.0 * muted / nf, 100.0 * rep / nf,
               (double)flips / nf, scored ? lsd / scored : 0, scored ? 100.0 * garbled / scored : 0, scored);
        snprintf(name, sizeof(name), "%s_%s.wav", argv[2], names[s]);
        failed |= write_wav(name, out, nf * IMBE_N);
    }
    free(clean);
    free(bad);
    free(ref);
    free(out);
    free(kr);
    free(kind);
    return failed;
}
