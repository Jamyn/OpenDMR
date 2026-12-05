// The channel: symbols to the 8 kHz discriminator samples the modem records (glue.h), levels from the standards, not
// from the receivers. NXDN48 (channel_symbols()): each symbol held for its 10 / 3 samples, a 3-tap moving average (an
// FM receiver's band limit, roughly), as tests/nxdn/loopback_test.c. C4FM and M17 at 4800: root raised cosine
// shaping at 24 kHz, every third sample taken. D-STAR: GMSK as tests/dstar/test_dstar.py's model.
#include "glue.h"

int16_t audio[AUDIO_MAX];
int audio_n;
static uint32_t noise_state = 12345;
static int prev[2];
static uint64_t symbols_sent, samples_made; // since the last change of symbol rate
static int rate;

static int16_t noise(int amplitude)
{
    noise_state = noise_state * 1103515245u + 12345u;
    return (int16_t)((int)((noise_state >> 16) % (uint32_t)(2 * amplitude + 1)) - amplitude);
}

static void put(int v)
{
    if (audio_n < AUDIO_MAX) {
        audio[audio_n++] = (int16_t)v;
    }
}

/* ---- C4FM: root raised cosine 0.2 at 24 kHz (5 samples a symbol), every third sample taken (8 kHz) ---- */

// h(k / 5 symbols), k -40 .. 40, Q12, summing to 5 (a level held gives itself); from the textbook formula
static const int16_t RRC[81] = {-12, 9, 26, 30, 18, -5, -25, -32, -19, 7, 32, 40, 23, -15, -54, -69, -46, 14, 84, 128, 112, 29, -95, -203, -236, -154, 31, 253, 410, 404, 190, -188, -597, -847, -754, -215, 743, 1948, 3130, 3992, 4307, 3992, 3130, 1948, 743, -215, -754, -847, -597, -188, 190, 404, 410, 253, 31, -154, -236, -203, -95, 29, 112, 128, 84, 14, -46, -69, -54, -15, 23, 40, 32, 7, -19, -32, -25, -5, 18, 30, 26, 9, -12};
// exp(-2 (pi 2400 t)^2 / ln 2) at t = k / 24000 s, k -10 .. 10, Q12 summing to 4096
static const int16_t GAUSS[21] = {0, 0, 0, 0, 0, 1, 13, 95, 395, 928, 1233, 928, 395, 95, 13, 1, 0, 0, 0, 0, 0};
// M17's: root raised cosine 0.5 (M17 specification, the physical layer), the same way
static const int16_t RRC05[81] = {-10, -6, 4, 12, 11, 1, -10, -13, -4, 10, 18, 11, -8, -23, -22, -3, 20, 27, 8, -23, -41, -25, 20, 62, 63, 12, -55, -80, -22, 93, 174, 109, -139, -473, -660, -435, 359, 1641, 3084, 4224, 4657, 4224, 3084, 1641, 359, -435, -660, -473, -139, 109, 174, 93, -22, -80, -55, 12, 63, 62, 20, -25, -41, -23, 8, 27, 20, -3, -22, -23, -8, 11, 18, 10, -4, -13, -10, 1, 11, 12, 4, -6, -10};
static bool gmsk;          // the stream's kind: GMSK bits, else 4FSK symbols
static const int16_t *rrc; // their filter
static int8_t pending[60000]; // the stream's levels (+-1, +-3; GMSK +-1) since it began
static int pending_n;
static int rendered_j; // the next sample at 24 kHz to make (a multiple of 3)

void channel_bits_gmsk(const uint8_t *bits, int count)
{
    if (pending_n && !gmsk) {
        channel_flush();
    }
    gmsk = true;
    for (int i = 0; (i < count) && (pending_n < (int)sizeof(pending)); i++) {
        pending[pending_n++] = bits[i] ? 1 : -1;
    }
}

static void symbols_shaped(const uint8_t *dibits, int count, const int16_t *taps)
{
    if (pending_n && (gmsk || (rrc != taps))) {
        channel_flush();
    }
    static const int8_t level[4] = {1, 3, -1, -3};

    gmsk = false;
    rrc = taps;
    for (int i = 0; (i < count) && (pending_n < (int)sizeof(pending)); i++) {
        pending[pending_n++] = level[dibits[i] & 3];
    }
}

void channel_symbols_rrc(const uint8_t *dibits, int count)
{
    symbols_shaped(dibits, count, RRC);
}

void channel_symbols_m17(const uint8_t *dibits, int count)
{
    symbols_shaped(dibits, count, RRC05);
}

// the samples whose symbols are all in (end: the stream over, its tail too)
static void render(bool end)
{
    if (!pending_n) {
        return;
    }
    int span = gmsk ? 10 : 40; // the filter's half length at 24 kHz
    int limit = (5 * pending_n) + (end ? span : -span);
    int j;
    for (j = rendered_j; gmsk && (j < limit); j += 3) {
        int32_t v = 0;
        for (int k = -10; k <= 10; k++) {
            int i = (j - k) / 5;
            if ((j - k >= 0) && (i < pending_n)) {
                v += pending[i] * GAUSS[k + 10];
            }
        }
        put((int)((v * 6000) / 4096) + 1500 + noise(150));
    }
    for (; !gmsk && (j < limit); j += 3) {
        int32_t v = 0;
        for (int i = (j - 40) / 5; i <= (j + 40) / 5; i++) {
            int k = j - (5 * i) + 40;
            if ((i >= 0) && (i < pending_n) && (k >= 0) && (k < 81)) {
                v += pending[i] * rrc[k];
            }
        }
        put((int)((v * 3000) / 4096) + noise(150));
    }
    rendered_j = j;
    if (end) {
        pending_n = 0;
        rendered_j = 0;
        symbols_sent = samples_made = 0;
    }
}

void channel_flush(void)
{
    render(true);
}

void channel_render(void)
{
    render(false);
}

void channel_reset(void)
{
    pending_n = 0;
    rendered_j = 0;
    audio_n = 0;
    prev[0] = prev[1] = 0;
    symbols_sent = samples_made = 0;
    rate = 0;
}

void channel_quiet(int samples)
{
    channel_flush();
    for (int i = 0; i < samples; i++) {
        put(noise(150));
    }
    symbols_sent = samples_made = 0; // the symbol clock starts again after a gap
}

void channel_noise(int samples, int rms)
{
    channel_flush();
    for (int i = 0; i < samples; i++) {
        put(noise((rms * 173) / 100)); // uniform: rms = amplitude / sqrt(3)
    }
    symbols_sent = samples_made = 0;
}

void channel_symbols(const uint8_t *dibits, int count, int symbols_per_s)
{
    static const int level[4] = {1, 3, -1, -3}; // dibit 00 +1, 01 +3, 10 -1, 11 -3

    channel_flush();
    if (symbols_per_s != rate) {
        rate = symbols_per_s;
        symbols_sent = samples_made = 0;
    }
    uint64_t until = ((symbols_sent + (uint64_t)count) * 8000u) / (uint64_t)symbols_per_s;
    for (; samples_made < until; samples_made++) {
        uint64_t sym = (samples_made * (uint64_t)symbols_per_s) / 8000u - symbols_sent;
        int v = level[dibits[(sym < (uint64_t)count) ? sym : (uint64_t)(count - 1)] & 3] * 3000;
        put(((v + prev[0] + prev[1]) / 3) + noise(150));
        prev[1] = prev[0];
        prev[0] = v;
    }
    symbols_sent += (uint64_t)count;
}
