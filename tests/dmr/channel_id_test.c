/*
 * The DMR ID a channel transmits (src/dmr/dmr_compat.c dmr_compat_set_channel()), on the PC.
 *
 * va3bpf/OpenDMR#194: a channel's own DMR ID (its details, or the CPS's optional DMR ID) was saved but never used;
 * the radio always sent its own. Expected, from the maintainer on #194 (2026-11-27): "a channel with its own ID now
 * transmits that ID (voice and DMR text messages); channels without one keep using the radio's ID". Fix dab900e (#197).
 *
 * dmr_compat.c is included here, after its header, so that the modem's colour code register (LOCAL_CC, a fixed
 * address) is a variable instead, and RAM_CODE (an ELF section) is nothing. tests/dmr/hal.h stands in for src/hal/hal.h.
 */
#include <stdio.h>
#include <string.h>
#include "hw.h"
#include "dmr_compat.h"

static volatile uint32_t local_cc; // the modem register, as dmr_compat.c writes it
#undef LOCAL_CC
#define LOCAL_CC (&local_cc)
#undef RAM_CODE
#define RAM_CODE

#include "../../src/dmr/dmr_compat.c"

#define RADIO_ID 2345678u

// Below dmr_compat.c: the codeplug (no contacts, no RX groups), the radio and the board, none of it reached here but
// the radio's ID
settings_t settings;
uint32_t codeplug_get_dmr_id(void)
{
    return RADIO_ID;
}
int codeplug_contact_find(uint32_t id, int call_type, int timeslot)
{
    (void)id, (void)call_type, (void)timeslot;
    return -1;
}
bool codeplug_get_contact(int index, codeplug_contact_t *contact)
{
    (void)index, (void)contact;
    return false;
}
bool codeplug_get_rx_group(int number, codeplug_rx_group_t *group)
{
    (void)number, (void)group;
    return false;
}
void delay_ms(uint32_t ms)
{
    (void)ms;
}
void delay_us(uint32_t us)
{
    (void)us;
}
const factory_cal_t *factory_cal_get(void)
{
    static factory_cal_t cal;
    return &cal;
}
uint16_t factory_cal_mod_bias(uint32_t frequency)
{
    (void)frequency;
    return 0;
}
void leds_green(bool on)
{
    (void)on;
}
void leds_red(bool on)
{
    (void)on;
}
void modem_set_frequency_calibration(bool valid, uint8_t osc_tune, uint16_t rx_adjust, uint16_t mod_bias)
{
    (void)valid, (void)osc_tune, (void)rx_adjust, (void)mod_bias;
}
void radio_dmr_audio(bool on)
{
    (void)on;
}
void radio_dmr_burst(bool on)
{
    (void)on;
}
void radio_dmr_rx_on(void)
{
}
void radio_dmr_tx_on(void)
{
}
uint8_t radio_noise(void)
{
    return 0;
}
uint8_t radio_signal_raw(void)
{
    return 0;
}
bool sound_is_playing(void)
{
    return false;
}
uint32_t systime_get_ms(void)
{
    return 0;
}
void vTaskDelay(const TickType_t ticks)
{
    (void)ticks;
}

static int failures;

// A DMR simplex channel, colour code 3; own: its optional DMR ID (0: none set)
static codeplug_channel_t dmr_channel(uint32_t own)
{
    codeplug_channel_t c;

    memset(&c, 0, sizeof(c));
    c.rx_freq = c.tx_freq = 43850000; // 438.500 MHz
    c.mode = CODEPLUG_MODE_DMR;
    c.tx_colour = 3;
    if (own != 0) { // as the channel details and the CPS store it (codeplug.h codeplug_channel_dmr_id())
        c.libre_dmr_flag1 |= CODEPLUG_FLAG1_OPTIONAL_DMR_ID;
        c.rx_signaling = (uint8_t)(own >> 16);
        c.arts_interval = (uint8_t)(own >> 8);
        c.encrypt = (uint8_t)own;
    }
    return c;
}

static void tuned(const char *what, uint32_t own, uint32_t want)
{
    codeplug_channel_t c = dmr_channel(own);

    local_cc = 0;
    dmr_compat_set_channel(&c);
    if (trxDMRID != want) {
        printf("FAIL %s: the DMR ID transmitted is %lu, expected %lu\n", what, (unsigned long)trxDMRID,
               (unsigned long)want);
        failures++;
    }
    if (local_cc != 3) {
        printf("FAIL %s: the modem's colour code is %lu, expected 3\n", what, (unsigned long)local_cc);
        failures++;
    }
}

int main(void)
{
    tuned("a channel without its own ID", 0, RADIO_ID);
    tuned("a channel with its own ID 3101234", 3101234, 3101234);
    tuned("then a channel without its own ID", 0, RADIO_ID); // the last channel's ID not kept
    tuned("a channel with its own ID 1", 1, 1);
    tuned("a channel with its own ID 16777215", 16777215, 16777215); // the largest 24-bit ID
    if (failures) {
        printf("%d checks failed\n", failures);
        return 1;
    }
    printf("channel DMR ID: all checks passed\n");
    return 0;
}
