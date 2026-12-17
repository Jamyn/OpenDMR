/* The firmware's own src/dmr/vocoder.c (included) and encoder on the PC. Each mode's transmit loop is reduced to its
   buffer handling, read from the source: the buffer's slots, the reset at the start, how the frame group is finished. */
#include <stdio.h>
#include <stdlib.h>
#include "dmr/vocoder.c"
uint8_t __vocoder_ram_start[4], __vocoder_load_end[4], __vocoder_ram_end[4], __vocoder_flash_start[4];
uint8_t __p25_ram_start[4], __p25_load_end[4], __p25_ram_end[4], __p25_flash_start[4];
uint8_t __m17_ram_start[4], __m17_load_end[4], __m17_ram_end[4], __m17_flash_start[4];

static const uint8_t SIL[9] = {0xB9, 0xE8, 0x81, 0x52, 0x61, 0x73, 0x00, 0x2A, 0x6B};
static int16_t *wav; static int nwav, pos;
static void mic(int16_t *p) { for (int i = 0; i < 160; i++) p[i] = wav[pos++ % nwav]; }
static void hex(const uint8_t *f) { for (int i = 0; i < 9; i++) printf("%02X", f[i]); }
static double rms(const uint8_t *f)
{
    static ambe_decoder d; int16_t y[160]; double s = 0;
    ambe_dec_init(&d);
    for (int k = 0; k < 2; k++) { ambe_dec_frame(&d, f, y); }
    for (int i = 0; i < 160; i++) s += (double)y[i] * y[i];
    return __builtin_sqrt(s / 160);
}
enum { HRC, SOFT, NXDN, YSF };
static const char *name[] = {"DMR HR_C7000", "DMR software", "NXDN", "YSF"};
static const int slots[] = {12, 3, 4, 5};

/* one transmission of n mic frames, then the PTT released; first: the first frame sent */
static void transmission(int mode, uint8_t (*buf)[9], int n, uint8_t first[9])
{
    int16_t pcm[160]; int s = 0, k = 0, group = mode == SOFT ? 18 : slots[mode];
    vocoderReset();
    for (; k < n; k++) {
        mic(pcm); vocoderEncodeFrame(pcm, buf[s]);
        if (k == 0) memcpy(first, buf[0], 9);
        s = (s + 1) % slots[mode];
    }
    if (mode == HRC) return; /* the engine sends its own silence after the release */
    memset(pcm, 0, sizeof(pcm));
    for (; k % group; k++) {
        if (mode == SOFT) memcpy(buf[s], SIL, 9); else vocoderEncodeFrame(pcm, buf[s]);
        s = (s + 1) % slots[mode];
    }
}
int main(int argc, char **argv)
{
    FILE *f = fopen(argv[1], "rb"); (void)argc; fseek(f, 0, SEEK_END); nwav = (int)ftell(f) / 2; rewind(f);
    wav = malloc((size_t)nwav * 2); if (fread(wav, 2, (size_t)nwav, f) != (size_t)nwav) return 2; fclose(f);
    overlay = OVERLAY_AMBE;
    int bad = 0, old = 0;
    for (int mode = 0; mode < 4; mode++) {
        int old0 = old;
        for (int n = 91; n < 109; n++) {
            uint8_t buf[12][9], was[9], first[9];
            pos = 160 * 100; memset(buf, 0xA5, sizeof(buf));
            transmission(mode, buf, n, first); memcpy(was, buf[0], 9);
            if (n == 91) { printf("%-13s 1st transmission (buffer A5): ", name[mode]); hex(first); printf("\n"); }
            transmission(mode, buf, n, first);
            int stale = !memcmp(first, was, 9) && memcmp(first, SIL, 9);
            old += stale; bad += memcmp(first, SIL, 9) != 0;
            if (n < 94 || n == 108) { printf("%-13s after %3d frames: sent ", name[mode], n); hex(first);
                printf(" rms %5.0f %s\n", rms(first), memcmp(first, SIL, 9) ? (stale ? "OLD FRAME" : "other") : "silence"); }
        }
        printf("%-13s old frame first: %d of 18\n", name[mode], old - old0);
    }
    /* the encoder itself for zeros: is the silence frame the same for NXDN and YSF, which end on encoded zeros? */
    int16_t z[160] = {0}; uint8_t o[9]; vocoderReset(); for (int i = 0; i < 4; i++) vocoderEncodeFrame(z, o);
    printf("encoder on zeros: "); hex(o); printf(" %s\n", memcmp(o, SIL, 9) ? "differs" : "= the silence frame");
    uint8_t zero[9] = {0}; printf("all-zero frame decodes to rms %.0f, the silence frame to %.0f\n", rms(zero), rms(SIL));
#ifdef HAVE_BOOL
    int16_t pcm[160]; pos = 16000; vocoderReset();
    for (int i = 0; i < 4; i++) { mic(pcm); printf("call %d returns %d\n", i, vocoderEncodeFrame(pcm, o)); }
#endif
    printf("first frame not silence: %d of 72 transmissions (the previous one's frame %d)\n", bad, old);
    return bad != 0;
}
