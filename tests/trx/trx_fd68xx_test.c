// The FD68xx transceiver drivers (src/drivers/trx.c, trx_fd68xx.c, trx_fd6818.c, trx_fd6818b.c) over a register file
// in place of the chip's soft SPI: the AFC register (0x73) after each mode switch, through trx.c's flows in the order
// radio_rx.c sets a channel up (trx_set_fm(), then trx_set_demod() for AM and SSB; trx_set_dmr() for every digital
// mode: DMR, P25, NXDN, M17, YSF and D-STAR take the same call) and ssb_radio.c (trx_ssb_baseband() after the DMR
// settings, the CPU's SSB).
//
// va3bpf/OpenDMR#491: 0.12.3 had the AFC on in FM, a 37 Hz buzz on a strong carrier. Since: off in FM, AM and SSB, on
// at 550 Hz in the digital modes, off again for the CPU's SSB. The expected words are the PR's own readings of 0x73 on
// an FD6818 (COM23): off 0x6692, on 0x6682. They differ in bit 4 (the AFC off) and agree on bits 13:11 = 100 (550 Hz);
// the rest is the chip's power-on value, 0x4682 (bits 13:11 = 000, 2.2 kHz). The PR gives no FD6818B words: there the
// AFC bits alone (0x3810) are checked against the same readings.
#include <stdio.h>
#include <string.h>

#include "FreeRTOS.h"
#include "task.h"
#include "trx.h"
#include "trx_driver.h"
#include "trx_spi.h"
#include "scenario.h"

#define REG_AFC      0x73
#define AFC_BITS     0x3810 // bits 13:11 the range, bit 4 the AFC off
#define PR491_OFF    0x6692 // #491: FM / USB / LSB / AM on an FD6818
#define PR491_ON     0x6682 // #491: DMR / M17 / P25 on an FD6818
#define FD6818_RESET 0x4682 // the PR's words without the AFC bits: the chip's 0x73 at power on

/* ---- the chip: 256 registers; the ID at 0x00, the synthesizer locked (0x0C bit 9) ---- */

static uint16_t regs[256];
static uint16_t chip_id;

void trx_spi_init(void) {}

void trx_spi_write(uint8_t reg, uint16_t value)
{
    regs[reg] = value;
}

uint16_t trx_spi_read(uint8_t reg)
{
    if (reg == 0x00) {
        return chip_id;
    }
    if (reg == 0x0C) {
        return (uint16_t)(regs[reg] | 0x0200);
    }
    return regs[reg];
}

/* ---- the RTOS and the clock (the FSK and the lock check wait) ---- */

static TickType_t ticks;

void delay_ms(uint32_t ms) { ticks += ms; }
void delay_us(uint32_t us) { (void)us; }
TickType_t xTaskGetTickCount(void) { return ticks; }
void vTaskDelay(const TickType_t delay) { ticks += delay; }

/* ---- the flows ---- */

static const char *chip = "";
static bool exact; // the FD6818: the PR's whole words

static void power_on(uint16_t id)
{
    memset(regs, 0, sizeof(regs));
    regs[REG_AFC] = FD6818_RESET;
    regs[0x3D] = 0x2AAB; // the IF as some chip has it: any value, set back in FM
    chip_id = id;
    trx_init();
    trx_post_init();
}

static void tune(void)
{
    trx_set_frequency(14452000, false); // 144.52 MHz
}

static void fm(void)
{
    trx_set_fm(5);
    tune();
}

static void analog(trx_demod_t demod)
{
    trx_set_fm(5);
    trx_set_demod(demod);
    tune();
}

static void digital(void)
{
    trx_set_dmr();
    tune();
}

static void cpu_ssb(void)
{
    trx_set_dmr();
    tune();
    trx_ssb_baseband();
}

static void expect(const char *step, bool on)
{
    char what[96];
    uint16_t want = on ? PR491_ON : PR491_OFF;

    uint16_t mask = exact ? 0xFFFF : AFC_BITS;

    snprintf(what, sizeof(what), "%s %s: 0x73 AFC %s", chip, step, on ? "on, 550 Hz" : "off");
    if ((regs[REG_AFC] & mask) != (want & mask)) {
        printf("FAIL %s: is 0x%04X, expected 0x%04X (bits 0x%04X)\n", what, regs[REG_AFC], want, mask);
        failures++;
    }
}

static void modes(void)
{
    fm();
    expect("FM", false);
    digital();
    expect("DMR after FM", true);
    fm();
    expect("FM after DMR", false);
    analog(TRX_DEMOD_AM);
    expect("AM", false);
    digital();
    expect("DMR after AM", true);
    analog(TRX_DEMOD_SSB);
    expect("USB / LSB after DMR", false);
    digital();
    expect("DMR after USB / LSB", true);
    trx_dmr_burst_rx(14452000);
    trx_dmr_burst_tx(14452000);
    trx_dmr_burst_rx(14452000);
    expect("DMR after its bursts", true);
    cpu_ssb();
    expect("CPU SSB after DMR", false);
    digital();
    expect("DMR after CPU SSB", true);
    cpu_ssb();
    fm();
    expect("FM after CPU SSB", false);
}

static void fd6818_modes(void)
{
    chip = "FD6818";
    exact = true;
    power_on(trx_fd6818.id);
    check("FD6818: the chip found", (trx_chip_name() != NULL) && (strcmp(trx_chip_name(), "FD6818") == 0));
    modes();
}

static void fd6818b_modes(void)
{
    chip = "FD6818B";
    exact = false;
    power_on(trx_fd6818b.id);
    check("FD6818B: the chip found", (trx_chip_name() != NULL) && (strcmp(trx_chip_name(), "FD6818B") == 0));
    modes();
}

/* ---- the IF bandwidth (0x43) after each set up, narrow and wide (trx.c bandwidth()) ---- */

#define REG_BANDWIDTH 0x43
#define BW_25         0x3028 // trx_fd68xx.c's words
#define BW_12         0x4008
#define BW_DMR        0x4048
#define BW_SSB        0x3658

static void expect_bandwidth(const char *step, uint16_t want)
{
    if (regs[REG_BANDWIDTH] != want) {
        printf("FAIL %s %s: 0x43 is 0x%04X, expected 0x%04X\n", chip, step, regs[REG_BANDWIDTH], want);
        failures++;
    }
}

// FM narrow / wide; the digital modes DMR's, or 25 kHz's when wide (#510: NXDN96 received through it, radio_rx.c
// receive_on()); USB / LSB 6.25 kHz whatever "wide" says
static void bandwidths(void)
{
    static const struct {
        void (*set_up)(void);
        bool wide;
        const char *step;
        uint16_t want;
    } steps[] = {
        {fm, false, "FM", BW_12},
        {fm, true, "FM wide", BW_25},
        {digital, false, "DMR", BW_DMR},
        {digital, true, "digital wide (NXDN96)", BW_25},
        {fm, false, "FM after digital wide", BW_12},
        {digital, false, "DMR after digital wide", BW_DMR},
    };

    for (size_t i = 0; i < sizeof(steps) / sizeof(steps[0]); i++) {
        steps[i].set_up();
        trx_set_frequency(14452000, steps[i].wide);
        expect_bandwidth(steps[i].step, steps[i].want);
        trx_receive(steps[i].wide);
        expect_bandwidth(steps[i].step, steps[i].want);
    }
    analog(TRX_DEMOD_SSB);
    trx_set_frequency(14452000, true);
    expect_bandwidth("USB / LSB, wide asked", BW_SSB);
}

static void fd6818_bandwidth(void)
{
    chip = "FD6818";
    power_on(trx_fd6818.id);
    bandwidths();
}

static void fd6818b_bandwidth(void)
{
    chip = "FD6818B";
    power_on(trx_fd6818b.id);
    bandwidths();
}

static const scenario_t scenarios[] = {
    {"fd6818_afc", fd6818_modes},
    {"fd6818_bandwidth", fd6818_bandwidth},
    {"fd6818b_bandwidth", fd6818b_bandwidth},
    {"fd6818b_afc", fd6818b_modes},
    {NULL, NULL},
};

int main(int argc, char **argv)
{
    return check_main(argc, argv, scenarios, NULL);
}
