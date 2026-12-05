// The firmware's Codec 2 3200 (src/services/c2enc.c, c2dec.c) on the PC, for tests/codec2/test_codec2.py:
//   c2_harness enc in.raw out.bin          8 kHz 16 bit in, 8 bytes a 20 ms frame out
//   c2_harness dec in.bin out.raw BOOST    c2dec_bass_boost BOOST (0: the firmware's default; 1: as the reference;
//                                          -: left as the firmware sets it)
//   c2_harness phases in.bin               per frame: 1 when its decoding drew random phases, else 0
//   c2_harness reset | edge                checks: FAIL lines, then END <failures>
// A file that is not whole frames is refused (exit 3).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "c2dec.h"
#include "c2enc.h"

extern volatile uint32_t c2dec_bass_boost;

static int failures;

static void check(const char *what, int ok)
{
    if (!ok) {
        printf("FAIL %s\n", what);
        failures++;
    }
}

static c2enc_t enc;
static c2dec_t dec;

// each frame of `in` (`size` bytes) to `fn`; 0, or 3 for a part frame at the end, 1 for a read error
static int each(const char *path, size_t size, void (*fn)(void *, FILE *), FILE *out)
{
    FILE *in = fopen(path, "rb");
    int16_t buf[C2DEC_SAMPLES]; // aligned for the samples
    size_t got;

    if (!in) {
        perror(path);
        return 1;
    }
    while ((got = fread(buf, 1, size, in)) == size) {
        fn(buf, out);
    }
    int err = ferror(in);
    fclose(in);
    return err ? 1 : got ? 3 : 0;
}

static void encode_one(void *pcm, FILE *out)
{
    uint8_t frame[C2DEC_BYTES];
    c2enc_encode(&enc, pcm, frame);
    if (fwrite(frame, 1, C2DEC_BYTES, out) != C2DEC_BYTES) {
        exit(1);
    }
}

static void decode_one(void *frame, FILE *out)
{
    int16_t pcm[C2DEC_SAMPLES];
    c2dec_decode(&dec, frame, pcm);
    if (fwrite(pcm, sizeof(int16_t), C2DEC_SAMPLES, out) != C2DEC_SAMPLES) {
        exit(1);
    }
}

static void phases_one(void *frame, FILE *out)
{
    int16_t pcm[C2DEC_SAMPLES];
    uint32_t before = dec.rand;
    c2dec_decode(&dec, frame, pcm);
    fprintf(out, "%d\n", dec.rand != before);
}

static int run(const char *in, const char *out_path, size_t size, void (*fn)(void *, FILE *))
{
    FILE *out = out_path ? fopen(out_path, "wb") : stdout;
    if (!out) {
        perror(out_path);
        return 1;
    }
    int r = each(in, size, fn, out);
    if (out_path && fclose(out)) {
        return 1;
    }
    return r;
}

// a deterministic input: a square wave, a ramp and a little noise
static void input(int k, int16_t pcm[C2DEC_SAMPLES])
{
    static uint32_t seed = 1;
    for (int i = 0; i < C2DEC_SAMPLES; i++) {
        int n = k * C2DEC_SAMPLES + i;
        seed = seed * 1103515245u + 12345u;
        int v = ((n * 37) % 160 < 80 ? 3000 : -3000) + ((n * 11) % 23) * 100 + (int)((seed >> 16) % 200) - 100;
        pcm[i] = (int16_t)v;
    }
}

// a frame from its fields (indices, Gray coded as sent)
static void pack(uint8_t frame[C2DEC_BYTES], unsigned v0, unsigned v1, unsigned wo, unsigned e, const unsigned lsp[10])
{
    unsigned bit = 0;
    unsigned v[14] = {v0, v1, wo, e}, w[14] = {1, 1, 7, 5};
    for (int i = 0; i < 10; i++) {
        v[4 + i] = lsp[i];
        w[4 + i] = 5;
    }
    memset(frame, 0, C2DEC_BYTES);
    for (int f = 0; f < 14; f++) {
        unsigned g = v[f] ^ (v[f] >> 1);
        for (unsigned i = 0; i < w[f]; i++, bit++) {
            if ((g >> (w[f] - 1 - i)) & 1) {
                frame[bit >> 3] |= 0x80 >> (bit & 7);
            }
        }
    }
}

// Each init starts from scratch, whatever came before: the same input gives the same frames, the same frames the
// same samples, after a clean start and after other input (two kinds), in both bass boost modes
static void reset(void)
{
    static int16_t in[40][C2DEC_SAMPLES], out[3][40][C2DEC_SAMPLES];
    static uint8_t frames[3][40][C2DEC_BYTES];
    int16_t pcm[C2DEC_SAMPLES];
    uint8_t frame[C2DEC_BYTES];
    static const unsigned odd_lsp[10] = {31, 0, 31, 0, 31, 0, 31, 0, 31, 0};

    for (int k = 0; k < 40; k++) {
        input(k, in[k]);
    }
    for (int run = 0; run < 3; run++) {
        for (int k = 0; k < 10 * run; k++) { // before it: nothing, full scale square waves, a falling ramp
            for (int i = 0; i < C2DEC_SAMPLES; i++) {
                pcm[i] = (run == 1) ? (int16_t)((i & 1) ? 32767 : -32768) : (int16_t)(20000 - 250 * i);
            }
            c2enc_encode(&enc, pcm, frame);
        }
        c2enc_init(&enc);
        for (int k = 0; k < 40; k++) {
            c2enc_encode(&enc, in[k], frames[run][k]);
        }
    }
    check("the encoder from scratch after loud input", memcmp(frames[0], frames[1], sizeof(frames[0])) == 0);
    check("the encoder from scratch after a ramp", memcmp(frames[0], frames[2], sizeof(frames[0])) == 0);
    for (uint32_t boost = 0; boost < 2; boost++) {
        c2dec_bass_boost = boost;
        for (int run = 0; run < 3; run++) {
            for (int k = 0; k < 10 * run; k++) { // before it: odd frames, or frames of the input
                pack(frame, 1, 1, (unsigned)k * 13 % 128, 31, odd_lsp);
                c2dec_decode(&dec, (run == 1) ? frame : frames[0][39 - k], pcm);
            }
            c2dec_init(&dec);
            for (int k = 0; k < 40; k++) {
                c2dec_decode(&dec, frames[0][k], out[run][k]);
            }
        }
        check(boost ? "the decoder from scratch after odd frames (boost)" : "the decoder from scratch after odd frames",
              memcmp(out[0], out[1], sizeof(out[0])) == 0);
        check(boost ? "the decoder from scratch after speech (boost)" : "the decoder from scratch after speech",
              memcmp(out[0], out[2], sizeof(out[0])) == 0);
        long sum = 0;
        for (int k = 10; k < 40; k++) {
            for (int i = 0; i < C2DEC_SAMPLES; i++) {
                sum += labs((long)out[0][k][i]);
            }
        }
        check("the decoded input not silent", sum > 30L * C2DEC_SAMPLES * 300);
    }
}

// The extremes: every field at its lowest and highest index (and the bits all 0, all 1), in turn and together; inputs
// at full scale (Nyquist, a square wave, DC at either rail), then silence
static void edge(void)
{
    int16_t pcm[C2DEC_SAMPLES];
    uint8_t frame[C2DEC_BYTES];
    static const unsigned lo[10] = {0}, hi[10] = {31, 31, 31, 31, 31, 31, 31, 31, 31, 31};
    static const unsigned mixed[10] = {31, 0, 31, 0, 31, 0, 31, 0, 31, 0};
    static const uint8_t bits[2][C2DEC_BYTES] = {{0}, {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF}};

    for (uint32_t boost = 0; boost < 2; boost++) {
        c2dec_bass_boost = boost;
        c2dec_init(&dec);
        for (int r = 0; r < 64; r++) {
            const unsigned *lsp = (r & 3) == 0 ? lo : (r & 3) == 1 ? hi : (r & 3) == 2 ? mixed : lo;
            unsigned wo = (r & 4) ? 127 : 0, e = (r & 8) ? 31 : 0;
            pack(frame, (r >> 4) & 1, (r >> 5) & 1, wo, e, lsp);
            c2dec_decode(&dec, frame, pcm);
            c2dec_decode(&dec, bits[r & 1], pcm);
        }
    }
    c2enc_init(&enc);
    for (int kind = 0; kind < 5; kind++) {
        for (int k = 0; k < 10; k++) {
            for (int i = 0; i < C2DEC_SAMPLES; i++) {
                pcm[i] = (kind == 0) ? (int16_t)((i & 1) ? 32767 : -32768)
                       : (kind == 1) ? (int16_t)(((i / 20) & 1) ? 32767 : -32768)
                       : (kind == 2) ? 32767
                       : (kind == 3) ? -32768
                                     : 0;
            }
            c2enc_encode(&enc, pcm, frame);
        }
    }
}

int main(int argc, char **argv)
{
    if ((argc == 4) && (strcmp(argv[1], "enc") == 0)) {
        c2enc_init(&enc);
        return run(argv[2], argv[3], 2 * C2DEC_SAMPLES, encode_one);
    }
    if ((argc == 5) && (strcmp(argv[1], "dec") == 0)) {
        if (strcmp(argv[4], "-") != 0) {
            c2dec_bass_boost = (uint32_t)atoi(argv[4]);
        }
        c2dec_init(&dec);
        return run(argv[2], argv[3], C2DEC_BYTES, decode_one);
    }
    if ((argc == 3) && (strcmp(argv[1], "phases") == 0)) {
        c2dec_init(&dec);
        return run(argv[2], NULL, C2DEC_BYTES, phases_one);
    }
    if ((argc == 2) && (strcmp(argv[1], "reset") == 0)) {
        reset();
    } else if ((argc == 2) && (strcmp(argv[1], "edge") == 0)) {
        edge();
    } else {
        printf("usage: c2_harness enc IN OUT | dec IN OUT BOOST|- | phases IN | reset | edge\n");
        return 2;
    }
    printf("END %d\n", failures);
    return failures ? 1 : 0;
}
