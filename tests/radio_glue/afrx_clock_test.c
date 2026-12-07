// afrx_sample_us() (src/services/afrx.c) however long the receiver has run: a burst's time (dmr_demod.h: samples since
// the receiver's start, Q4, in 32 bits, so it wraps after 2^28 samples, 9.32 h at 8 kHz) to the CPU's microseconds,
// against the clock the task keeps from the recording's halves. The task's statics set directly (afrx.c included):
// tests/radio_glue/afrx_test.c's model of the task cannot run 9.32 h (its clock wraps after 71 minutes).
#include <stdint.h>

#include "afrx.c"
#include "scenario.h"

/* ---- what afrx.c calls, never reached here ---- */
void vTaskDelay(const TickType_t t) { (void)t; }
TickType_t xTaskGetTickCount(void) { return 0; }
uint32_t systime_get_us(void) { return 0; }
int afrec_read(int16_t out[256], bool *half_end) { (void)out; (void)half_end; return 0; }
bool afrec_start(uint32_t bw) { (void)bw; return true; }
void afrec_stop(void) {}
bool afrec_half_switched(void) { return false; }
volatile uint32_t afrec_half_us;
void modem_set_mod_scale(uint32_t scale) { (void)scale; }
void overlay_claim(int which) { (void)which; }
void overlay_release(int which) { (void)which; }
int p25_phy_tx_begin(bool low_power) { (void)low_power; return -1; }
int p25_phy_tx_begin_at(bool low_power, uint32_t at) { (void)low_power; (void)at; return -1; }
void p25_phy_tx_end(void) {}
uint32_t p25_phy_tx_level(void) { return 0; }
void p25_phy_tx_pad(void) {}
void p25_phy_tx_reset(void) {}
volatile uint32_t p25_phy_tx_underrun;
void sound_mic_start(void) {}
void soundStopMicCapture(void) {}
void voice_play_start(const voice_play_cfg_t *cfg) { (void)cfg; }
void voice_play_stop(void) {}
TaskHandle_t xTaskCreateStatic(TaskFunction_t f, const char *const name, const configSTACK_DEPTH_TYPE depth, void *const arg,
                               UBaseType_t prio, StackType_t *const stack, StaticTask_t *const tcb)
{
    (void)f; (void)name; (void)depth; (void)arg; (void)prio; (void)stack; (void)tcb;
    return NULL;
}

#define OFF 0x12345678u // the halves' offset: a half's end as seen less its samples' time (us)

/* the task's clock after `samples` samples (their true count; clk_samples keeps its low 32 bits), every half's end
   seen on time, then a burst whose symbol 0 is `age_q4` (1/16 samples) older than the newest sample */
static void one(uint64_t samples, uint32_t age_q4)
{
    clk_samples = (uint32_t)samples;
    clk_n = CLOCK_HALVES;
    for (int i = 0; i < CLOCK_HALVES; i++) {
        clk_off[i] = OFF;
    }
    uint64_t burst_q4 = (samples << 4) - age_q4; // its true time
    uint32_t at = (uint32_t)burst_q4;            // as dmr_demod.c gives it: (rebased << 4) + (t >> (Q - 4))
    uint32_t want = OFF + (uint32_t)((burst_q4 * 125u + 125u * 16u) >> 4);
    uint32_t now = OFF + (uint32_t)(samples * 125u); // the newest sample's end
    uint32_t us = 0;
    check("the clock known", afrx_sample_us(at, &us));
    check("the time as the samples counted", us == want);
    int32_t ahead = (int32_t)(us - now); // the burst is in the past: up to its age, at most one sample later
    check("within its age before now", (ahead <= 125) && (ahead >= -(int32_t)(age_q4 * 125u / 16u) - 125));
}

#define WRAP (1ull << 28) // the burst time's wrap, in samples

// before the wrap: any age the ring holds (DMR_DEMOD_RING: 2048 samples)
static void clock_before_wrap(void)
{
    for (uint64_t s = 4096; s < WRAP; s = s * 3 + 7) {
        for (uint32_t age = 0; age < 2048u * 16u; age += 5003u) {
            one(s, age);
        }
    }
    one(WRAP - 1, 300u * 16u);
}

// after it (dmr_soft.c's repeater timing then planned 805 s ahead, keyed meanwhile), and after the sample count's own
static void clock_after_wrap(void)
{
    one(WRAP + 100u, 300u * 16u + 7u); // the burst before the wrap, now after it
    one(WRAP + 5000u, 240u * 16u + 3u);
    one(WRAP + 8000ull * 3600u, 1000u * 16u);
    one(2 * WRAP + 1234u, 2000u * 16u + 15u);
    one(3 * WRAP + 4321u, 17u);
    one((1ull << 32) - 10u, 500u * 16u);
    one((1ull << 32) + 100u, 500u * 16u);
    one((1ull << 32) + 4000u, 500u * 16u);
}

static const scenario_t scenarios[] = {
    {"clock_before_wrap", clock_before_wrap},
    {"clock_after_wrap", clock_after_wrap},
    {NULL, NULL},
};

int main(int argc, char **argv)
{
    return check_main(argc, argv, scenarios, NULL);
}
