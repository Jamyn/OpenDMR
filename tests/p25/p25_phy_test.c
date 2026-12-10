/*
 * The HR_C7000 physical layer (src/services/p25_phy.c) against a model of the modem written from docs/p25.md 1 - 2
 * and nxdn/README.md (the FM recording), not from p25_phy.c:
 * - the registers as the documents give them (WORK_MODE 0x100, LAYER2_CONTROL 0x400, LAYER2_TXRX_CTRL 0x408, the
 *   syncs 0x13C - 0x148 with the P25 frame sync, SYS_INTERP_LIST 0x398 bit 0x800, RX_TYPE_INFO 0x390, FM_BANDWIDTH
 *   0x500, FM_DEV_COEF 0x504, FM_ADDR_SW 0x56C), the receive block at 0x160004E0;
 * - transmit (docs/p25.md 2): the send RAM's halves at 0x16000000 / 0x16000024 read in turn, 30 ms each, on a timer
 *   of the modem's own that the physical layer soft reset (SYS_SOFT_RSTN bit 1) starts again; the transmit interrupt
 *   n at the 10th symbol of half n & 1 after such a reset. The dibits read go "on the air" and are decoded with the
 *   p25 submodule's receiver (p25_rx_dibit()) and IMBE decoder;
 * - the FM recording (nxdn/README.md): 8 kHz, 16 bit big endian, two halves of 256 samples from 0x160004E0, FM_ADDR_SW
 *   naming the half last finished (2: the second, at +512, as p25_phy.c reads it; the documents give no values).
 * Each register access gets a fresh copy of the registers (p25_phy_unit.c): the writes are seen in their order, so
 * the reset pulse (SYS_SOFT_RSTN bit 1 low, then high) and the receive timing reset (0x800000, then 0x41) are required;
 * a value written that was there already is not seen. While interrupts are off the clock stands still (docs/p25.md 2).
 *
 * p25_phy_test <scenario>: FAIL lines, then END <failures>.
 */
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "FreeRTOS.h"
#include "task.h"
#include "imbe.h"
#include "p25_frame.h"
#include "p25_phy.h"
#include "radio_hooks.h"
#include "systime.h"

bool modem_ram_map(uintptr_t address, size_t size);

// p25_phy.c's globals the header leaves out
extern volatile uint32_t p25_phy_tx_xor, afrec_early_late, nxdn_af_rewrites, nxdn_af_settle_ms;
#ifdef OPENDMR_DEBUG_MODEM
extern volatile uint32_t afrec_early_checks, afrec_early_mismatch;
#endif

/* ---- the modem: registers (docs/p25.md 1, nxdn/README.md), RAM ---- */

#define REG_SOFT_RSTN   0x000
#define REG_WORK_MODE   0x100
#define REG_MS_SYNC_H   0x13C
#define REG_MS_SYNC_L   0x140
#define REG_BS_SYNC_H   0x144
#define REG_BS_SYNC_L   0x148
#define REG_RX_TYPE     0x390
#define REG_SYS_LIST    0x398
#define REG_SYS_MASK    0x39C
#define REG_L2_CONTROL  0x400
#define REG_L2_SLOTON   0x404
#define REG_L2_TXRX     0x408
#define REG_L2_STATUS   0x41C
#define REG_FM_BW       0x500
#define REG_FM_DEV      0x504
#define REG_FM_ADDR_SW  0x56C

#define SYS_PHY_RX      0x800
#define PHY_RESET_BIT   0x02

#define RAM_BASE   0x16000000u
#define RAM        ((volatile uint8_t *)(uintptr_t)RAM_BASE)
#define SEND_HALF  36     // SEND_DATA0 at 0x00, SEND_DATA1 at 0x24
#define RX_BLOCK   0x4E0  // the receive block, 36 bytes
#define AF_RAM     0x4E0  // the FM recording, two halves of 512 bytes

#define REG_WORDS (0x600 / 4)
#define VIEWS     8
static volatile uint32_t regs[REG_WORDS]; // the registers
static volatile uint32_t views[VIEWS][REG_WORDS];
static uint32_t view_base[VIEWS][REG_WORDS];
static uint8_t view_age[VIEWS]; // flushes since handed out: a store may come after the next access (*a = *b)
static uint8_t view_ram[VIEWS][2 * SEND_HALF]; // the send RAM when the copy was handed out: before its stores
static unsigned view_next;

static void reg_written(unsigned view, uint32_t off, uint32_t value);

// the stores into the copies handed out, in their order, into the registers. Several stores through one pointer
// with no register access between them are seen as the last one only.
static void regs_flush(void)
{
    for (unsigned j = 0; j < VIEWS; j++) {
        unsigned i = (view_next + j) % VIEWS; // the oldest first
        if (view_age[i] >= 3) {
            continue;
        }
        view_age[i]++;
        for (unsigned w = 0; w < REG_WORDS; w++) {
            if (views[i][w] != view_base[i][w]) {
                view_base[i][w] = views[i][w];
                regs[w] = views[i][w];
                reg_written(i, w * 4, views[i][w]);
            }
        }
    }
}

// MODEM_REG_BASE for p25_phy.c (p25_phy_unit.c): each access a fresh copy of the registers
uintptr_t modem_reg_access(void)
{
    regs_flush();
    unsigned i = view_next;
    view_next = (view_next + 1) % VIEWS;
    for (unsigned w = 0; w < REG_WORDS; w++) {
        views[i][w] = regs[w];
        view_base[i][w] = regs[w];
    }
    for (unsigned b = 0; b < sizeof(view_ram[i]); b++) {
        view_ram[i][b] = RAM[b];
    }
    view_age[i] = 0;
    return (uintptr_t)views[i];
}

static volatile uint32_t *reg_ptr(uint32_t off)
{
    regs_flush();
    return &regs[off / 4];
}
#define R(off) (*reg_ptr(off))


// what a DMR channel left in the registers the physical layer changes: each its own value, to be put back
static const struct {
    uint32_t off, value;
} dmr_regs[] = {
    {REG_WORK_MODE, 0x22},       {REG_L2_CONTROL, 0x13},      {REG_L2_TXRX, 0x05},          {REG_SYS_MASK, 0x0001037F},
    {REG_MS_SYNC_H, 0x00755FD7}, {REG_MS_SYNC_L, 0x00DF75F7}, {REG_BS_SYNC_H, 0x00DFF57D}, {REG_BS_SYNC_L, 0x0075F7DF},
    {REG_FM_BW, 0x4F},           {REG_FM_DEV, 0x51234},
};
#define SOFT_RSTN_OTHER 0xA5A50005u // SYS_SOFT_RSTN's other bits: kept by a reset

/* ---- checks ---- */

static int failures;

static void check(const char *what, bool ok)
{
    if (!ok) {
        printf("FAIL %s\n", what);
        failures++;
    }
}

static void check_int(const char *what, int64_t got, int64_t want)
{
    if (got != want) {
        printf("FAIL %s: is %lld, expected %lld\n", what, (long long)got, (long long)want);
        failures++;
    }
}

static void finish(void)
{
    printf("END %d\n", failures);
    exit(failures ? 1 : 0);
}

static void regs_dmr(void)
{
    for (unsigned i = 0; i < sizeof(dmr_regs) / sizeof(dmr_regs[0]); i++) {
        R(dmr_regs[i].off) = dmr_regs[i].value;
    }
}

static void check_regs_dmr(const char *when)
{
    char line[160];

    for (unsigned i = 0; i < sizeof(dmr_regs) / sizeof(dmr_regs[0]); i++) {
        snprintf(line, sizeof(line), "%s: register 0x%03X back to the DMR channel's", when, (unsigned)dmr_regs[i].off);
        check_int(line, (int64_t)R(dmr_regs[i].off), (int64_t)dmr_regs[i].value);
    }
}

/* ---- time: the clock, the FM recording and the transmitter run on it ---- */

static uint64_t now_us = 1000000;
#define SIM_LIMIT_US 120000000ull // a loop that never ends fails here

/* The FM recording (nxdn/README.md): while WORK_MODE bit 7 is set, sample k (8 kHz from time 0) into half
   (k / 256) & 1,
   16 bit big endian; FM_ADDR_SW then names the half finished. af_sample() is what the AF input carries. */
static uint64_t af_k = 8000; // the next sample (now_us / 125)
static bool af_rewrite_quarter; // a half's first quarter written again before it is finished (the debug check's case)
static uint64_t af_meddle_at; // FM_BANDWIDTH set back by someone else at this time (0: never)
static uint64_t af_mode_meddle_at; // WORK_MODE so

static int16_t af_sample(uint64_t k)
{
    return (int16_t)(uint16_t)((k * 2654435761u) >> 11);
}

static void af_write(uint64_t k, int16_t v)
{
    uint32_t at = AF_RAM + (uint32_t)(((k / 256) & 1) * 512) + (uint32_t)((k % 256) * 2);

    RAM[at] = (uint8_t)((uint16_t)v >> 8);
    RAM[at + 1] = (uint8_t)v;
}

static void af_until(uint64_t t)
{
    for (; (af_k + 1) * 125 <= t; af_k++) {
        if (!(R(REG_WORK_MODE) & 0x80)) {
            continue;
        }
        af_write(af_k, af_sample(af_k));
        if (af_rewrite_quarter && ((af_k % 256) == 255)) {
            for (uint64_t q = af_k - 255; q < af_k - 127; q++) {
                af_write(q, (int16_t)(af_sample(q) ^ 0x0100));
            }
        }
        if ((af_k % 256) == 255) {
            R(REG_FM_ADDR_SW) = ((af_k / 256) & 1) ? 2 : 1;
        }
    }
}

static void advance(uint64_t us)
{
    uint64_t end = now_us + us;

    if (af_meddle_at && (end >= af_meddle_at)) {
        af_meddle_at = 0;
        R(REG_FM_BW) = 0x5F;
    }
    if (af_mode_meddle_at && (end >= af_mode_meddle_at)) {
        af_mode_meddle_at = 0;
        R(REG_WORK_MODE) = 0x02;
    }
    af_until(end);
    now_us = end;
    if (now_us > SIM_LIMIT_US) {
        printf("FAIL the simulated time passed %llu s: a loop that does not end\n",
               (unsigned long long)(SIM_LIMIT_US / 1000000));
        failures++;
        finish();
    }
}

static int critical;      // interrupts off: the clock stands still (docs/p25.md 2: 6)
static unsigned stalled;  // clock reads since

static void clock_read(uint64_t us)
{
    if (!critical) {
        advance(us);
    } else if (++stalled > 100000) {
        printf("FAIL the clock read 100000 times with interrupts off: it stands still there, a wait never ends\n");
        failures++;
        finish();
    }
}

uint32_t systime_get_us(void)
{
    clock_read(1);
    return (uint32_t)now_us;
}

uint32_t systime_get_ms(void)
{
    clock_read(20);
    return (uint32_t)(now_us / 1000);
}

/* The transmitter (docs/p25.md 2): the reading of the halves runs on its own timer from `origin` (the last physical
   layer reset): dibit k of the stream read at origin + k * 30000 / 144 us from half (k / 144) & 1, first dibit in the
   byte's high bits; the transmit interrupt n at the enable + 2083 us + n * 30 ms. */
static struct {
    bool on;
    uint64_t origin;
    uint64_t enable;
    uint64_t k; // the next dibit read
    uint32_t n; // the next interrupt
    uint64_t irq_at[8];
} tx;

#define AIR_MAX 200000
static uint8_t air[AIR_MAX];
static int air_n;
static int phy_resets_tx;      // resets found at the transmit enable
static int reset_after_send;   // ... and at the RF off after it
static int stale_taken;        // interrupts during the RF set up that took a block
static int rf_on_calls, rf_off_calls;
static bool rf_low;
static uint64_t rf_on_at, rf_off_at;
static uint32_t fifo_max;      // the most the transmit FIFO held at a task's delay (p25_phy.c TX_FIFO: 4096)
static bool rst_low;           // SYS_SOFT_RSTN bit 1 written low, not yet high again
static int resets;             // physical layer resets (the pulse)
static int reset_bits_changed; // ... that wrote SYS_SOFT_RSTN's other bits
static int resets_at_rf_on, resets_at_tx_off;
static bool rx_timing_reset;   // LAYER2_TXRX_CTRL 0x800000 written, 0x41 to follow
static bool rx_armed;          // receiving, waiting for a sync: blocks come
static int rx_arms;

static bool sending(void)
{
    return (R(REG_WORK_MODE) == 0x02) && (R(REG_L2_CONTROL) == 0x82) && (R(REG_L2_TXRX) == 0x81);
}

static void run_until(uint64_t t)
{
    while (tx.on && sending()) {
        uint64_t td = tx.origin + ((tx.k * 30000) + 143) / 144;
        uint64_t ti = tx.enable + 2083 + ((uint64_t)tx.n * 30000);
        uint64_t e = (td < ti) ? td : ti;

        if (e > t) {
            break;
        }
        if (now_us < e) {
            advance(e - now_us);
        }
        if (td <= ti) {
            uint32_t p = (uint32_t)(tx.k % 144);
            uint32_t half = (uint32_t)((tx.k / 144) & 1);
            uint8_t b = RAM[(half * SEND_HALF) + (p / 4)];

            if (air_n < AIR_MAX) {
                air[air_n++] = (uint8_t)((b >> (6 - (2 * (p % 4)))) & 3);
            }
            tx.k++;
        } else {
            if (tx.n < 8) {
                tx.irq_at[tx.n] = now_us;
            }
            tx.n++;
            p25_phy_tx_isr();
        }
    }
    if (now_us < t) {
        advance(t - now_us);
    }
}

static void send_ram_wipe(void)
{
    for (int i = 0; i < 2 * SEND_HALF; i++) {
        RAM[i] = 0xA5; // what an earlier transmission left
    }
}

static void tx_model_reset(void)
{
    send_ram_wipe();
    rst_low = false;
    memset(&tx, 0, sizeof(tx));
    fifo_max = 0;
    air_n = 0;
    phy_resets_tx = reset_after_send = stale_taken = rf_on_calls = rf_off_calls = 0;
    rf_on_at = rf_off_at = 0;
    R(REG_SOFT_RSTN) = SOFT_RSTN_OTHER | PHY_RESET_BIT;
    R(REG_L2_STATUS) = 0x80000123;
    R(REG_L2_SLOTON) = 0x0000BEEF;
}

/* ---- FreeRTOS and the radio, as far as p25_phy.c uses them ---- */

void vTaskDelay(const TickType_t ticks)
{
    if (p25_phy_tx_level() > fifo_max) {
        fifo_max = p25_phy_tx_level();
    }
    run_until(now_us + ((uint64_t)ticks * 1000));
}

TickType_t xTaskGetTickCount(void)
{
    return (TickType_t)(now_us / 1000);
}

// A register write as the modem takes it, through the copy handed out as view
static void reg_written(unsigned view, uint32_t off, uint32_t value)
{
    if (off == REG_SOFT_RSTN) {
        reset_bits_changed += ((value & ~PHY_RESET_BIT) != SOFT_RSTN_OTHER);
        if (!(value & PHY_RESET_BIT)) {
            rst_low = true;
        } else if (rst_low) { // the physical layer reset: the send timer from the start
            rst_low = false;
            resets++;
            tx.origin = now_us;
        }
    } else if (off == REG_L2_TXRX) {
        if (value == 0x800000) {
            rx_timing_reset = true;
        } else if (value == 0x41) {
            rx_armed = rx_timing_reset; // docs/p25.md 1: 0x800000, then 0x41: waiting for a sync
            rx_arms += rx_timing_reset;
            rx_timing_reset = false;
        } else {
            rx_armed = rx_timing_reset = false;
        }
        if ((value == 0x81) && !tx.on && (regs[REG_WORK_MODE / 4] == 0x02) && (regs[REG_L2_CONTROL / 4] == 0x82)) {
            // the send enabled (docs/p25.md 2: 5): the first block in both halves before the enable's register access,
            // half 0 read first
            bool both = true;
            for (int i = 0; i < SEND_HALF; i++) {
                both = both && (view_ram[view][i] == view_ram[view][SEND_HALF + i]) && (view_ram[view][i] == RAM[i]);
            }
            check("the send enabled with the first block in both halves (docs/p25.md 2: 5)", both);
            phy_resets_tx = resets - resets_at_rf_on;
            tx.on = true;
            tx.enable = now_us;
            tx.k = (((now_us - tx.origin) * 144) + 29999) / 30000;
            tx.n = 0;
        } else if ((value != 0x81) && tx.on) {
            tx.on = false;
            resets_at_tx_off = resets;
            send_ram_wipe(); // the next send's first block must be written again
        }
    }
}

void vPortEnterCritical(void)
{
    regs_flush();
    critical++;
}

void vPortExitCritical(void)
{
    regs_flush();
    critical--;
    stalled = 0;
}

void radio_phy_tx(bool on, bool low_power)
{
    if (on) {
        uint32_t level = p25_phy_tx_level(), blocks = p25_phy_tx_blocks;

        rf_on_calls++;
        rf_low = low_power;
        rf_on_at = now_us;
        regs_flush();
        resets_at_rf_on = resets;
        // the last transmission's timer still runs: its interrupts come during the set up (p25_phy.c)
        p25_phy_tx_isr();
        p25_phy_tx_isr();
        stale_taken += (p25_phy_tx_level() != level) || (p25_phy_tx_blocks != blocks);
    } else {
        rf_off_calls++;
        rf_off_at = now_us;
        regs_flush();
        reset_after_send += (resets > resets_at_tx_off) && !tx.on;
    }
}

static TaskFunction_t task_fn;
static int notified;
static jmp_buf task_wait;

TaskHandle_t xTaskCreateStatic(TaskFunction_t fn, const char *const name, const uint32_t depth, void *const arg,
                               UBaseType_t priority, StackType_t *const stack, StaticTask_t *const tcb)
{
    (void)name;
    (void)depth;
    (void)arg;
    (void)priority;
    (void)stack;
    task_fn = fn;
    return (TaskHandle_t)tcb;
}

BaseType_t xTaskGenericNotify(TaskHandle_t task, UBaseType_t index, uint32_t value, eNotifyAction action,
                              uint32_t *previous)
{
    (void)task;
    (void)index;
    (void)value;
    (void)action;
    (void)previous;
    notified++;
    return pdPASS;
}

// the task's wait: taken once notified, else the test goes on (the task waits for good)
uint32_t ulTaskGenericNotifyTake(UBaseType_t index, BaseType_t clear, TickType_t wait)
{
    (void)index;
    (void)clear;
    (void)wait;
    if (notified) {
        notified = 0;
        return 1;
    }
    longjmp(task_wait, 1);
}

static void run_task(void)
{
    if (!task_fn) {
        check("the transmit test task created", false);
        return;
    }
    if (!setjmp(task_wait)) {
        task_fn(NULL);
    }
}

/* The test call's IMBE frame n as the PC side checks the radio's (tools/debug/p25_phy.py tx_frame()): Marsaglia's
   xorshift32 (13, 17, 5) from 0x25 + n * 0x9E3779B9, a bit the low bit of each step */
static void ref_frame(uint32_t n, uint8_t u88[88])
{
    uint32_t x = 0x25u + (n * 0x9E3779B9u);

    for (int i = 0; i < 88; i++) {
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        u88[i] = (uint8_t)(x & 1);
    }
}

/* ---- the air: decoded with the p25 submodule's receiver ---- */

typedef struct {
    int duid;
    int end; // its last dibit in air[]
    p25_frame f;
} unit_t;

#define UNITS_MAX 160
static unit_t units[UNITS_MAX];
static int units_n;

static void decode_air(void)
{
    static p25_rx rx;

    p25_rx_init(&rx, P25_NAC_ANY);
    units_n = 0;
    for (int i = 0; i < air_n; i++) {
        int duid = p25_rx_dibit(&rx, air[i]);

        if ((duid >= 0) && (units_n < UNITS_MAX)) {
            units[units_n].duid = duid;
            units[units_n].end = i;
            units[units_n].f = rx.frame;
            units_n++;
        }
    }
}

// The test call of p25_phy_tx_test() (p25_phy.h): HDU, LDU1 / LDU2 pairs, TDU; NAC 0x293, group call TG 1 from 1234567,
// the IMBE frames tx_frame(k * 9 + f) of tools/debug/p25_phy.py; clean (no bit corrected anywhere). Returns the LDUs.
static int check_test_call(const char *what)
{
    char line[200];
    int ldus = 0;
    bool frames_ok = true, lsd_ok = true, clean = true, lc_ok = true, order_ok = true;

    snprintf(line, sizeof(line), "%s: the FIFO within its 4096 dibits: held %u", what, (unsigned)fifo_max);
    check(line, fifo_max <= 4096);
    decode_air();
    snprintf(line, sizeof(line), "%s: data units decoded", what);
    check(line, units_n >= 4);
    if (units_n < 4) {
        return 0;
    }
    snprintf(line, sizeof(line), "%s: the HDU first", what);
    check_int(line, units[0].duid, P25_DUID_HDU);
    snprintf(line, sizeof(line), "%s: HDU NAC", what);
    check_int(line, units[0].f.nac, 0x293);
    snprintf(line, sizeof(line), "%s: HDU talk group", what);
    check_int(line, units[0].f.tgid, 1);
    snprintf(line, sizeof(line), "%s: HDU clear", what);
    check_int(line, units[0].f.es.algid, P25_ALGID_CLEAR);
    snprintf(line, sizeof(line), "%s: the TDU last", what);
    check_int(line, units[units_n - 1].duid, P25_DUID_TDU);
    for (int i = 0; i < units_n; i++) {
        const p25_frame *f = &units[i].f;

        clean = clean && (f->nid_errors == 0) && (f->fec_errors == 0) && (f->nac == 0x293);
        if ((i == 0) || (i == units_n - 1)) {
            continue;
        }
        int k = i - 1;
        order_ok = order_ok && (units[i].duid == ((k & 1) ? P25_DUID_LDU2 : P25_DUID_LDU1));
        lsd_ok = lsd_ok && (f->lsd[0] == (uint8_t)k) && (f->lsd[1] == (uint8_t)(k >> 8));
        if (units[i].duid == P25_DUID_LDU1) {
            lc_ok = lc_ok && f->lc.ok && (f->lc.lco == 0) && (f->lc.tgid == 1) && (f->lc.src == 1234567);
        }
        for (int j = 0; j < 9; j++) {
            uint8_t got[88], want[88];
            imbe_errors err;

            imbe_decode_frame(f->imbe[j], got, &err);
            ref_frame((uint32_t)((k * 9) + j), want);
            frames_ok = frames_ok && !memcmp(got, want, sizeof(got)) && (err.etotal == 0) && !err.bad;
        }
        ldus++;
    }
    snprintf(line, sizeof(line), "%s: LDU1 and LDU2 in turn", what);
    check(line, order_ok);
    snprintf(line, sizeof(line), "%s: ends on an LDU2", what);
    check(line, (ldus % 2) == 0);
    snprintf(line, sizeof(line), "%s: no bit corrected, NAC 0x293 throughout", what);
    check(line, clean);
    snprintf(line, sizeof(line), "%s: LDU1 link control: group call TG 1 from 1234567", what);
    check(line, lc_ok);
    snprintf(line, sizeof(line), "%s: low speed data counts the LDUs", what);
    check(line, lsd_ok);
    snprintf(line, sizeof(line), "%s: every IMBE frame tools/debug/p25_phy.py's tx_frame(k * 9 + f), in order", what);
    check(line, frames_ok);
    bool tail = true;
    for (int i = units[units_n - 1].end + 1; i < air_n; i++) {
        tail = tail && (air[i] == 0);
    }
    snprintf(line, sizeof(line), "%s: after the TDU zeros only (the padding, the modem drained)", what);
    check(line, tail);
    return ldus;
}

/* ---- receive ---- */

static uint32_t cb_calls, cb_type;
static const volatile uint8_t *cb_data;
static uint8_t cb_bytes[P25_PHY_BLOCK_BYTES];

static void on_block(uint32_t type, const volatile uint8_t *data)
{
    cb_calls++;
    cb_type = type;
    cb_data = data;
    for (int i = 0; i < P25_PHY_BLOCK_BYTES; i++) {
        cb_bytes[i] = data[i];
    }
}

static void rx_block(uint8_t seed, uint32_t type, uint32_t list)
{
    for (int i = 0; i < P25_PHY_BLOCK_BYTES; i++) {
        RAM[RX_BLOCK + i] = (uint8_t)((seed * 37) + (i * 11));
    }
    R(REG_RX_TYPE) = type;
    R(REG_SYS_LIST) = list;
}

static bool rx_block_is(const volatile uint8_t *got, uint8_t seed)
{
    for (int i = 0; i < P25_PHY_BLOCK_BYTES; i++) {
        if (got[i] != (uint8_t)((seed * 37) + (i * 11))) {
            return false;
        }
    }
    return true;
}

// the modem's block interrupt: blocks come only once it receives, waiting for a sync (docs/p25.md 1)
static void rx_irq(void)
{
    regs_flush();
    if (rx_armed) {
        p25_phy_isr();
    }
}

static void check_p25_receive_regs(const char *when, bool p25_sync, int resets_before)
{
    char line[160];
    uint64_t ms = ((uint64_t)(R(REG_MS_SYNC_H) & 0xFFFFFF) << 24) | (R(REG_MS_SYNC_L) & 0xFFFFFF);
    uint64_t bs = ((uint64_t)(R(REG_BS_SYNC_H) & 0xFFFFFF) << 24) | (R(REG_BS_SYNC_L) & 0xFFFFFF);

    snprintf(line, sizeof(line), "%s: WORK_MODE physical layer, continuous", when);
    check_int(line, (int64_t)R(REG_WORK_MODE), 0x02);
    snprintf(line, sizeof(line), "%s: LAYER2_CONTROL physical layer receive", when);
    check_int(line, (int64_t)R(REG_L2_CONTROL), 0x40);
    snprintf(line, sizeof(line), "%s: LAYER2_TXRX_CTRL receive on", when);
    check_int(line, (int64_t)R(REG_L2_TXRX), 0x41);
    snprintf(line, sizeof(line), "%s: the receive timing reset (0x800000), then receive on: waiting for a sync", when);
    check(line, rx_armed);
    snprintf(line, sizeof(line), "%s: the block interrupt enabled, the others kept", when);
    check_int(line, (int64_t)R(REG_SYS_MASK), 0x0001037F | SYS_PHY_RX);
    if (p25_sync) {
        snprintf(line, sizeof(line), "%s: the MS sync the P25 frame sync (TIA-102.BAAA 0x5575F5FF77FF)", when);
        check(line, ms == P25_SYNC);
        snprintf(line, sizeof(line), "%s: the BS sync the P25 frame sync", when);
        check(line, bs == P25_SYNC);
        snprintf(line, sizeof(line), "%s: the sync registers 0x805575F5 / 0x00FF77FF (docs/p25.md 1)", when);
        check(line, (R(REG_MS_SYNC_H) == 0x805575F5u) && (R(REG_MS_SYNC_L) == 0x00FF77FFu) &&
                    (R(REG_BS_SYNC_H) == 0x805575F5u) && (R(REG_BS_SYNC_L) == 0x00FF77FFu));
    } else {
        snprintf(line, sizeof(line), "%s: the DMR syncs left", when);
        check(line, (R(REG_MS_SYNC_H) == 0x00755FD7) && (R(REG_BS_SYNC_L) == 0x0075F7DF));
    }
    snprintf(line, sizeof(line), "%s: the physical layer reset (bit 1 low, then high) once", when);
    check_int(line, resets - resets_before, 1);
    snprintf(line, sizeof(line), "%s: SYS_SOFT_RSTN's other bits kept", when);
    check(line, (R(REG_SOFT_RSTN) == (SOFT_RSTN_OTHER | PHY_RESET_BIT)) && !reset_bits_changed);
}

// The P25 receiver's stream (p25_radio.c): set up, each block handed over, stopped
static void rx_stream(void)
{
    regs_dmr();
    int before = resets;
    p25_phy_rx_start(on_block);
    check("active", p25_phy_active());
    check("not transmitting", !p25_phy_tx_active());
    check_p25_receive_regs("receiving", true, before);

    rx_block(1, 2, SYS_PHY_RX);
    rx_irq();
    check_int("a block handed over", (int64_t)cb_calls, 1);
    check_int("its RX_TYPE_INFO", (int64_t)cb_type, 2);
    check("the receive RAM from 0x160004E0", cb_data == RAM + RX_BLOCK);
    check("its 36 bytes", rx_block_is(cb_bytes, 1));
    rx_block(2, 1, 0x0001); // another interrupt of the modem's
    rx_irq();
    check_int("no block without SYS_INTERP_LIST 0x800", (int64_t)cb_calls, 1);
    rx_block(3, 0, SYS_PHY_RX | 0x0001);
    rx_irq();
    check_int("the next block", (int64_t)cb_calls, 2);
    check("its bytes", rx_block_is(cb_bytes, 3) && (cb_type == 0));

    // while the stream runs: the capture's and the slot interrupt's calls change nothing, the others are refused
    p25_phy_rx_slot_isr();
    p25_phy_stop();
    check("the capture's stop leaves the stream", p25_phy_active());
    check_int("no capture meanwhile", p25_phy_capture(1, 1), -1);
    check("no FM recording meanwhile", !afrec_start(AFREC_BW_NXDN, false));
    afrec_stop();
    check("afrec_stop() leaves the stream", p25_phy_active() && (R(REG_WORK_MODE) == 0x02));
    check_int("no transmission meanwhile", p25_phy_tx_begin(true), -1);
    check_int("no transmit test meanwhile", p25_phy_tx_test(0, 100, 0), -1);
    check_int("no RF switched", rf_on_calls, 0);
    p25_phy_rx_start(on_block); // again: ignored
    int arms = rx_arms;
    p25_phy_rx_rearm();
    regs_flush(); // its last write taken
    check_int("rearmed: the receive timing reset, then receive on", rx_arms - arms, 1);
    check("rearmed: waiting for a sync", rx_armed && (R(REG_L2_TXRX) == 0x41));

    p25_phy_rx_stop();
    check("stopped", !p25_phy_active());
    check_regs_dmr("stopped");
    rx_block(4, 2, SYS_PHY_RX);
    p25_phy_isr();
    check_int("no block after the stop", (int64_t)cb_calls, 2);
    arms = rx_arms;
    p25_phy_rx_rearm();
    regs_flush();
    check("no rearm after the stop", (R(REG_L2_TXRX) == 0x05) && (rx_arms == arms) && !rx_armed);
    p25_phy_rx_stop(); // again: nothing
    check_regs_dmr("stopped twice");
}

// The capture over the cable (tools/debug/p25_phy.py): the blocks recorded, each read again at the slot interrupt, the
// registers put back once full
static void rx_capture(void)
{
    regs_dmr();
    now_us = 5000000;
    int before = resets;
    check_int("started", p25_phy_capture(0, 1), 0);
    check_p25_receive_regs("capturing with the DMR syncs", false, before);
    check_int("a second capture refused", p25_phy_capture(0, 1), -1);
    p25_phy_rx_slot_isr();
    check_int("nothing before the first block", (int64_t)p25_phy_count, 0);
    rx_block(5, 3, SYS_PHY_RX | 0x10);
    rx_irq();
    check_int("one block", (int64_t)p25_phy_count, 1);
    check_int("its type", (int64_t)p25_phy_buf[0].type, 3);
    check_int("its interrupt list", (int64_t)p25_phy_buf[0].sys, SYS_PHY_RX | 0x10);
    check("its time", (p25_phy_buf[0].us > 5000000) && (p25_phy_buf[0].us < 5000100));
    check("its bytes", rx_block_is(p25_phy_buf[0].data, 5));
    check_int("not read again yet", (int64_t)p25_phy_buf[0].us2, 0);
    advance(2000);
    rx_block(6, 3, SYS_PHY_RX);
    p25_phy_rx_slot_isr();
    check("read again at the slot interrupt", rx_block_is(p25_phy_buf[0].data2, 6));
    check("its time", p25_phy_buf[0].us2 >= p25_phy_buf[0].us + 2000);
    check("ended once full", !p25_phy_active());
    check_regs_dmr("capture ended");

    // capturing with the P25 sync, more blocks asked than kept: at most P25_PHY_BLOCKS; stopped by hand
    regs_dmr();
    before = resets;
    check_int("started with the P25 sync", p25_phy_capture(1, P25_PHY_BLOCKS + 5), 0);
    check_p25_receive_regs("capturing with the P25 sync", true, before);
    check("the buffer cleared", (p25_phy_buf[0].us == 0) && (p25_phy_buf[0].data[0] == 0));
    for (int i = 0; i < P25_PHY_BLOCKS + 3; i++) {
        rx_block((uint8_t)(10 + i), 0, SYS_PHY_RX);
        rx_irq();
    }
    check_int("P25_PHY_BLOCKS kept", (int64_t)p25_phy_count, P25_PHY_BLOCKS);
    check("the last kept is the last that fitted", rx_block_is(p25_phy_buf[P25_PHY_BLOCKS - 1].data,
                                                               (uint8_t)(10 + P25_PHY_BLOCKS - 1)));
    p25_phy_rx_stop(); // the stream's stop: not the capture's
    check("p25_phy_rx_stop() leaves a capture", p25_phy_active());
    p25_phy_stop();
    check("stopped", !p25_phy_active());
    check_regs_dmr("capture stopped");
    p25_phy_stop();
}

#ifdef OPENDMR_DEBUG_MODEM
// DEBUG=modem: 64 blocks; each read again once only
static void rx_capture_many(void)
{
    regs_dmr();
    check_int("started", p25_phy_capture(1, 3), 0);
    for (int i = 0; i < 3; i++) {
        rx_block((uint8_t)(20 + i), (uint32_t)i, SYS_PHY_RX);
        rx_irq();
        advance(1000);
        rx_block((uint8_t)(40 + i), (uint32_t)i, SYS_PHY_RX);
        p25_phy_rx_slot_isr();
        rx_block((uint8_t)(60 + i), (uint32_t)i, SYS_PHY_RX);
        if (i < 2) {
            p25_phy_rx_slot_isr(); // a second slot interrupt: the first read again kept
            check("still capturing", p25_phy_active());
        }
        advance(29000);
    }
    check_int("three blocks", (int64_t)p25_phy_count, 3);
    bool ok = true;
    for (int i = 0; i < 3; i++) {
        ok = ok && rx_block_is(p25_phy_buf[i].data, (uint8_t)(20 + i)) &&
             rx_block_is(p25_phy_buf[i].data2, (uint8_t)(40 + i)) &&
             (p25_phy_buf[i].type == (uint32_t)i);
    }
    check("each block and its first read again", ok);
    uint32_t apart = p25_phy_buf[2].us - p25_phy_buf[1].us;
    check("30 ms apart", (apart >= 30000) && (apart < 30100));
    check("ended at the last block's read again", !p25_phy_active());
    check_regs_dmr("capture ended");
}
#endif

/* ---- transmit ---- */

// The transmit test's call (tools/debug/p25_phy.py txtest): after the delay, at 50 mW, decoded whole
static void tx_test_call(void)
{
    regs_dmr();
    tx_model_reset();
    uint64_t start = now_us;
    check_int("started", p25_phy_tx_test(100, 1500, 0), 0);
    check_int("waiting", (int64_t)p25_phy_tx_state, 1);
    check_int("a second test refused while the first waits", p25_phy_tx_test(0, 100, 0), -1);
    run_task();
    check_int("done", (int64_t)p25_phy_tx_state, 3);
    check("idle again", !p25_phy_active() && !p25_phy_tx_active());
    check_regs_dmr("after the call");
    check_int("the RF on once", rf_on_calls, 1);
    check_int("the RF off once", rf_off_calls, 1);
    check("at 50 mW", rf_low);
    check("the RF on after the 100 ms delay", rf_on_at >= start + 100000);
    check("the send after the RF set up", tx.enable >= rf_on_at + 30000);
    check_int("the physical layer reset before the send", phy_resets_tx, 1);
    check_int("... and after it", reset_after_send, 1);
    check_int("the last transmission's interrupts in the set up taken nothing", stale_taken, 0);
    int ldus = check_test_call("1.5 s test call");
    // the FIFO keeps up to 4096 dibits (0.85 s) ahead: the call ends on the LDU2 after the time is up
    check("LDUs for 1.5 s", (ldus * 180 >= 1500) && (ldus * 180 <= 1500 + 1100));
    check("the RF off after the TDU went out", rf_off_at >= tx.enable + (uint64_t)air_n * 30000 / 144 - 30000);
}

// the call's length at most 20 s; a negative delay none
static void tx_test_clamp(void)
{
    tx_model_reset();
    uint64_t start = now_us;
    check_int("started", p25_phy_tx_test(-50, 30000, 0), 0);
    run_task();
    check("no delay", rf_on_at < start + 1000);
    int ldus = check_test_call("over 20 s asked");
    check("20 s sent", (ldus * 180 >= 20000) && (ldus * 180 <= 20000 + 1100));
}

static uint8_t pattern[P25_PHY_TX_LOOP];

// The loop mode (write_mode 1, nxdn/py/radio_tx.py): p25_phy_tx_loop's dibits again and again, then zeros
static void tx_loop_case(const char *what, uint32_t len, uint32_t period, int ms, uint32_t xor)
{
    char line[160];

    tx_model_reset();
    for (int i = 0; i < P25_PHY_TX_LOOP; i++) {
        pattern[i] = (uint8_t)(((i * 7) + (i >> 3)) & 3);
        p25_phy_tx_loop[i] = pattern[i];
    }
    p25_phy_tx_loop_len = len;
    p25_phy_tx_xor = xor;
    snprintf(line, sizeof(line), "%s: started", what);
    check_int(line, p25_phy_tx_test(0, ms, 1), 0);
    run_task();
    p25_phy_tx_xor = 0;
    snprintf(line, sizeof(line), "%s: done", what);
    check_int(line, (int64_t)p25_phy_tx_state, 3);
    snprintf(line, sizeof(line), "%s: at 50 mW", what);
    check(line, rf_low && (rf_on_calls == 1) && (rf_off_calls == 1));
    snprintf(line, sizeof(line), "%s: the FIFO within its 4096 dibits: held %u", what, (unsigned)fifo_max);
    check(line, fifo_max <= 4096);
    int i = 0;
    while ((i < air_n) && (air[i] == (pattern[i % period] ^ xor))) {
        i++;
    }
    int rest = i;
    while ((rest < air_n) && (air[rest] == xor)) { // zeros (sent XOR p25_phy_tx_xor too)
        rest++;
    }
    snprintf(line, sizeof(line), "%s: the pattern of %u again and again, then zeros: first other dibit %d of %d",
             what, (unsigned)period, rest, air_n);
    check(line, (rest == air_n) && (i >= (ms * 48 / 10)));
}

// a whole block's length: the FIFO's level stays whole blocks, no padding at the end
static void tx_loop(void)
{
    tx_loop_case("144 dibits", 144, 144, 300, 0);
    tx_loop_case("XOR 2 (every symbol turned over)", 144, 144, 300, 2);
    tx_loop_case("more than the buffer: its 768", 1000, P25_PHY_TX_LOOP, 400, 0);
    tx_model_reset();
    p25_phy_tx_loop_len = 0;
    check_int("none: started", p25_phy_tx_test(0, 300, 1), 0);
    run_task();
    check_int("none: given up", (int64_t)p25_phy_tx_state, 5);
    check_int("none: no RF", rf_on_calls, 0);
}

// a length not a whole block: zeros up to a whole block after the last pattern
static void tx_loop_pad(void)
{
    tx_loop_case("100 dibits", 100, 100, 300, 0);
}

#define STREAM 20000
static uint8_t stream[STREAM];

// The P25 transmitter's use (p25_radio.c): data units put as they come, the FIFO going round several times, padded at
// the end; the channel's power
static void tx_stream(void)
{
    uint32_t x = 12345;
    int put = 0;
    bool room_ok = true;

    regs_dmr();
    tx_model_reset();
    for (int i = 0; i < STREAM; i++) {
        x = (x * 1103515245u) + 12345u;
        stream[i] = (uint8_t)((x >> 16) & 3);
    }
    p25_phy_tx_reset();
    check_int("empty", (int64_t)p25_phy_tx_level(), 0);
    check_int("room for 4096", (int64_t)p25_phy_tx_room(), 4096);
    p25_phy_tx_put(stream, 500);
    put = 500;
    check_int("500 in", (int64_t)p25_phy_tx_level(), 500);
    check_int("begun", p25_phy_tx_begin(false), 0);
    check("transmitting", p25_phy_tx_active() && p25_phy_active());
    check_int("the state", (int64_t)p25_phy_tx_state, 2);
    check("at the channel's power", !rf_low);
    check("WORK_MODE, LAYER2_CONTROL, LAYER2_TXRX_CTRL as docs/p25.md 2", sending());
    while (put < STREAM) {
        int n = (int)p25_phy_tx_room();
        if (n > 700) {
            n = 700;
        }
        if (n > STREAM - put) {
            n = STREAM - put;
        }
        p25_phy_tx_put(&stream[put], n);
        put += n;
        room_ok = room_ok && (p25_phy_tx_level() + p25_phy_tx_room() == 4096) && (p25_phy_tx_level() <= 4096);
        vTaskDelay(pdMS_TO_TICKS(5));
    }
    p25_phy_tx_pad();
    check_int("padded to a whole block", (int64_t)(p25_phy_tx_level() % 144), 0);
    while (p25_phy_tx_level() >= 144) {
        vTaskDelay(pdMS_TO_TICKS(5));
    }
    vTaskDelay(pdMS_TO_TICKS(60));
    uint32_t underruns = p25_phy_tx_underrun;
    p25_phy_tx_end();
    check("level and room always 4096", room_ok);
    check("the FIFO never over its 4096 dibits", fifo_max <= 4096);
    check("idle again", !p25_phy_tx_active());
    check_int("done", (int64_t)p25_phy_tx_state, 3);
    check_regs_dmr("after the stream");
    check("the stream on the air as put", (air_n >= STREAM) && !memcmp(air, stream, STREAM));
    bool zeros = true;
    for (int i = STREAM; i < air_n; i++) {
        zeros = zeros && (air[i] == 0);
    }
    check("then zeros", zeros);
    check("at most 3 blocks of zeros after the stream", underruns <= 3);
    check_int("the blocks handed over", (int64_t)p25_phy_tx_blocks, (int64_t)tx.n);
    check("the last interrupt numbered", p25_phy_tx_isr_n == tx.n - 1);
    bool times = true;
    for (int i = 0; i < 4; i++) {
        times = times && (p25_phy_tx_isr_first[i] >= (uint32_t)tx.irq_at[i]) &&
                (p25_phy_tx_isr_first[i] < (uint32_t)tx.irq_at[i] + 20);
    }
    check("the first interrupts' times", times);
    check_int("no reset log beyond its size", (int64_t)p25_phy_txlog_n, P25_PHY_TXLOG);
    check_int("the log: the begin first", p25_phy_txlog[0].event, 0);
    check_int("... before the set up", p25_phy_txlog[0].arg, 0);
    check_int("... LAYER2_STATUS", (int64_t)p25_phy_txlog[0].status, 0x80000123);
    check_int("... LAYER2_SLOTON", (int64_t)p25_phy_txlog[0].sloton, 0xBEEF);
    p25_phy_tx_end(); // again: nothing
    check_int("the RF off once", rf_off_calls, 1);
}

// The stream not kept up: zeros sent in its place, counted; 10 or more of them: stopped on underruns (state 4)
static void tx_underrun(void)
{
    uint8_t blocks[3 * 144];

    tx_model_reset();
    for (int i = 0; i < (int)sizeof(blocks); i++) {
        blocks[i] = (uint8_t)(1 + (i % 3));
    }
    p25_phy_tx_reset();
    p25_phy_tx_put(blocks, sizeof(blocks));
    check_int("begun", p25_phy_tx_begin(true), 0);
    vTaskDelay(pdMS_TO_TICKS(35));
    check("the next block has data", p25_phy_tx_isr_next);
    vTaskDelay(pdMS_TO_TICKS(30 * 14));
    check("the next block zeros", !p25_phy_tx_isr_next);
    check_int("underruns: the interrupts after the 3 blocks", (int64_t)p25_phy_tx_underrun, (int64_t)tx.n - 2);
    p25_phy_tx_end();
    check_int("stopped on underruns", (int64_t)p25_phy_tx_state, 4);
    check("the 3 blocks on the air", (air_n >= 432) && !memcmp(air, blocks, sizeof(blocks)));
    bool zeros = true;
    for (int i = 432; i < air_n; i++) {
        zeros = zeros && (air[i] == 0);
    }
    check("then zeros", zeros);

    // a few only: done
    tx_model_reset();
    p25_phy_tx_reset();
    check_int("reset: no underruns", (int64_t)p25_phy_tx_underrun, 0);
    check_int("reset: no blocks", (int64_t)p25_phy_tx_blocks, 0);
    check("reset: no interrupt", p25_phy_tx_isr_n == UINT32_MAX);
    p25_phy_tx_put(blocks, 100);
    p25_phy_tx_pad();
    check_int("100 padded to 144", (int64_t)p25_phy_tx_level(), 144);
    p25_phy_tx_pad();
    check_int("a whole block not padded", (int64_t)p25_phy_tx_level(), 144);
    check_int("begun", p25_phy_tx_begin(true), 0);
    vTaskDelay(pdMS_TO_TICKS(30 * 5));
    p25_phy_tx_end();
    check_int("a few underruns: done", (int64_t)p25_phy_tx_state, 3);
    check("the block and its padding", (air_n >= 144) && !memcmp(air, blocks, 100));
}

// Started at a given time (p25_radio.c: a repeater's timing): the reset there, the interrupts from it
static void tx_begin_at(void)
{
    uint8_t blocks[4 * 144];

    tx_model_reset();
    memset(blocks, 1, sizeof(blocks));
    p25_phy_tx_reset();
    p25_phy_tx_put(blocks, sizeof(blocks));
    uint64_t at = now_us + 50000;
    check_int("begun", p25_phy_tx_begin_at(true, (uint32_t)at), 0);
    check("the reset at the time asked",
          (p25_phy_tx_reset_us >= (uint32_t)at) && (p25_phy_tx_reset_us < (uint32_t)at + 50));
    check("the send enabled there", (tx.enable >= at) && (tx.enable < at + 50));
    vTaskDelay(pdMS_TO_TICKS(3));
    check("the first interrupt 2.1 ms after", (tx.n == 1) && (tx.irq_at[0] >= at + 2083) && (tx.irq_at[0] < at + 2150));
    vTaskDelay(pdMS_TO_TICKS(150));
    p25_phy_tx_end();
    check("4 blocks on the air", (air_n >= 576) && !memcmp(air, blocks, sizeof(blocks)));
    check("not stopped as underrun", p25_phy_tx_state == 3);

    // a time already past: at once
    tx_model_reset();
    p25_phy_tx_reset();
    p25_phy_tx_put(blocks, 144);
    at = now_us + 1000; // before the RF set up's 30 ms are over
    check_int("late: begun", p25_phy_tx_begin_at(false, (uint32_t)at), 0);
    check("late: at once after the set up", (tx.enable >= rf_on_at + 30000) && (tx.enable < rf_on_at + 30100));
    vTaskDelay(pdMS_TO_TICKS(40));
    p25_phy_tx_end();
    check("late: the block on the air", (air_n >= 144) && !memcmp(air, blocks, 144));
}

// A time far ahead (dmr_soft.c rmo_plan() from a clock gone wrong: 805 s after 9.32 h of receive) is refused before the
// transmitter is keyed, not waited for with it set up; the times the repeater's timing gives (under 100 ms) are kept
static void tx_begin_at_far(void)
{
    uint8_t blocks[144];

    tx_model_reset();
    memset(blocks, 1, sizeof(blocks));
    p25_phy_tx_reset();
    p25_phy_tx_put(blocks, sizeof(blocks));
    uint64_t start = now_us;
    int begun = p25_phy_tx_begin_at(false, (uint32_t)(now_us + 10000000));
    check_int("10 s ahead: refused", begun, -1);
    check("10 s ahead: at once", now_us - start < 1000);
    check_int("10 s ahead: no RF", rf_on_calls, 0);
    check("10 s ahead: the physical layer free", !p25_phy_tx_active());
    if (begun == 0) {
        p25_phy_tx_end();
    }

    tx_model_reset();
    p25_phy_tx_reset();
    p25_phy_tx_put(blocks, sizeof(blocks));
    uint64_t at = now_us + 150000;
    check_int("150 ms ahead: begun", p25_phy_tx_begin_at(false, (uint32_t)at), 0);
    check("150 ms ahead: the send enabled there", (tx.enable >= at) && (tx.enable < at + 50));
    vTaskDelay(pdMS_TO_TICKS(40));
    p25_phy_tx_end();
    check("150 ms ahead: the block on the air", (air_n >= 144) && !memcmp(air, blocks, 144));
}

// Each of the physical layer's users waits for the others
static void refused(void)
{
    regs_dmr();
    tx_model_reset();
    p25_phy_tx_reset();
    check_int("begun", p25_phy_tx_begin(true), 0);
    check_int("a second begin refused", p25_phy_tx_begin(true), -1);
    check_int("no capture", p25_phy_capture(1, 1), -1);
    check("no FM recording", !afrec_start(AFREC_BW_FLAT, false));
    check_int("no NXDN capture", nxdn_af_capture(1, 0x1F, 0x80), -1);
    p25_phy_rx_start(on_block);
    check("no receive stream", sending());
    p25_phy_stop();
    p25_phy_rx_stop();
    check("the transmission left alone", p25_phy_tx_active() && sending());
    check_int("one RF on", rf_on_calls, 1);
    check_int("no transmit test", p25_phy_tx_test(0, 100, 0), -1);
    p25_phy_tx_end();
    check_regs_dmr("after");

    // the physical layer taken during the test's delay: the test gives up (state 5), the RF never on
    for (int mode = 0; mode < 2; mode++) {
        tx_model_reset();
        p25_phy_tx_loop_len = 144;
        check_int("a test started", p25_phy_tx_test(100, 300, mode), 0);
        p25_phy_rx_start(on_block);
        run_task();
        check_int("given up: the receiver had it", (int64_t)p25_phy_tx_state, 5);
        check_int("given up: no RF", rf_on_calls, 0);
        check("given up: the receiver left alone", p25_phy_active() && (R(REG_L2_TXRX) == 0x41));
        p25_phy_rx_stop();
    }
    check_regs_dmr("after the tests given up");
}

/* ---- the FM recording (afrx.c's software receivers) ---- */

static int16_t got[200000];
static int got_n;
static int first_half_end = -1; // got[] from here: whole halves
static int half_ends_bad, reads_early, reads_whole, reads_other;

static void afrec_reset_reader(void)
{
    got_n = 0;
    first_half_end = -1;
    half_ends_bad = reads_early = reads_whole = reads_other = 0;
}

// one read; returns its count, -1 for the end of a half
static int afrec_poll(void)
{
    int16_t out[256];
    bool half_end = true;
    int n = afrec_read(out, &half_end);

    if (n == 128 && !half_end) {
        reads_early++;
    } else if ((n == 256) || (n == 128)) {
        reads_whole++;
    } else if (n != 0) {
        reads_other++;
    }
    if ((n == 0) && half_end) {
        half_ends_bad++;
    }
    if (first_half_end < 0) {
        if (half_end) {
            first_half_end = 0; // the half after the start: only from the next on whole
        }
        return half_end ? -1 : n;
    }
    if (got_n + n <= (int)(sizeof(got) / sizeof(got[0]))) {
        memcpy(&got[got_n], out, (size_t)n * sizeof(out[0]));
        got_n += n;
    }
    if (half_end && (got_n % 256)) {
        half_ends_bad++;
    }
    return half_end ? -1 : n;
}

// got[from ..) holds whole halves of the AF input, each one of the model's halves; returns how many follow each other
// without a gap (the rest after a gap), -1 if a half is not one of the model's
static int halves_from(int from, int *gaps)
{
    int run = 0;
    uint64_t last = 0;

    *gaps = 0;
    for (int h = from; h + 256 <= got_n; h += 256) {
        uint64_t k = UINT64_MAX;
        for (uint64_t j = 0; j * 256 <= af_k; j++) { // which half of the recording it is
            if ((af_sample(j * 256) == got[h]) && (af_sample(j * 256 + 1) == got[h + 1])) {
                k = j * 256;
                break;
            }
        }
        if (k == UINT64_MAX) {
            return -1;
        }
        for (int i = 0; i < 256; i++) {
            if (got[h + i] != af_sample(k + (uint64_t)i)) {
                return -1;
            }
        }
        if ((h > from) && (k != last + 256)) {
            (*gaps)++;
        }
        last = k;
        run++;
    }
    return run;
}

static void check_afrec_regs(const char *when, uint32_t bw)
{
    char line[160];

    snprintf(line, sizeof(line), "%s: WORK_MODE FM", when);
    check_int(line, (int64_t)R(REG_WORK_MODE), 0x80);
    snprintf(line, sizeof(line), "%s: FM_BANDWIDTH", when);
    check_int(line, (int64_t)R(REG_FM_BW), (int64_t)bw);
    snprintf(line, sizeof(line), "%s: FM_DEV_COEF 0x40A25 (nxdn/README.md)", when);
    check_int(line, (int64_t)R(REG_FM_DEV), 0x40A25);
    snprintf(line, sizeof(line), "%s: the playback keeps WORK_MODE FM", when);
    check_int(line, (int64_t)p25_phy_work_mode, 0x80);
}

// polled every `poll` ms for `ms` ms: whole halves in order, each from the AF input, the half's end told
static void afrec_run(const char *what, uint32_t bw, int poll, int ms, bool meddle)
{
    char line[200];
    int gaps;

    regs_dmr();
    afrec_reset_reader();
    p25_phy_work_mode = 0x02;
    check(what, afrec_start(bw, false));
    check_afrec_regs(what, bw);
    snprintf(line, sizeof(line), "%s: a second start refused", what);
    check(line, !afrec_start(bw, false));
    for (int t = 0; t < ms; t += poll) {
        vTaskDelay(pdMS_TO_TICKS(poll));
        if (meddle && (t == 500)) { // the playback (dmr_sound.c) set them back
            R(REG_WORK_MODE) = 0x02;
            R(REG_FM_BW) = 0x5F;
        }
        afrec_poll();
    }
    snprintf(line, sizeof(line), "%s: the recording still as set", what);
    check(line, (R(REG_WORK_MODE) == 0x80) && (R(REG_FM_BW) == bw));
    snprintf(line, sizeof(line), "%s: set back once, put back once", what);
    check_int(line, (int64_t)afrec_rewrites, meddle ? 1 : 0);
    int halves = halves_from(0, &gaps);
    snprintf(line, sizeof(line), "%s: whole halves of the AF input, in order (%d samples)", what, got_n);
    check(line, (halves >= (ms / 32) - 3) && (gaps == 0) && (((got_n % 256) == 0) || ((got_n % 256) == 128)));
    snprintf(line, sizeof(line), "%s: each half's end told with its last samples", what);
    check_int(line, half_ends_bad, 0);
    snprintf(line, sizeof(line), "%s: no other count than 0, 128, 256", what);
    check_int(line, reads_other, 0);
    afrec_stop();
    snprintf(line, sizeof(line), "%s: stopped", what);
    check(line, !p25_phy_active());
    check_regs_dmr(what);
    snprintf(line, sizeof(line), "%s: the playback's WORK_MODE back", what);
    check_int(line, (int64_t)p25_phy_work_mode, 0x02);
}

static void afrec(void)
{
    uint32_t rewrites = afrec_rewrites;

    afrec_rewrites = 0;
    afrec_run("NXDN, polled every 4 ms", AFREC_BW_NXDN, 4, 2000, true);
    check("the first quarter of a half read early once the changes are known", reads_early >= 50);
    check("early: a quarter before each half's end", reads_early + 3 >= reads_whole);
#ifdef OPENDMR_DEBUG_MODEM
    check("the early quarters checked", afrec_early_checks >= 50);
    check_int("each the same once its half was finished", (int64_t)afrec_early_mismatch, 0);
#endif
    afrec_rewrites = 0;
    afrec_run("M17 / DMR (flat), every 2 ms", AFREC_BW_FLAT, 2, 1000, false);
    afrec_rewrites = rewrites;
    // before the start: a recording that doesn't run, nothing to stop
    afrec_stop();
    check("a stop without a start: nothing", !p25_phy_active());

    // the half being written not read early: whole halves only
    afrec_early = 0;
    afrec_run("without early reads", AFREC_BW_NXDN, 5, 1000, false);
    afrec_early = 1;
    check_int("without early reads: none", reads_early, 0);

    // afrec_half_switched(): a half finished that afrec_read() has not given yet
    regs_dmr();
    check("started", afrec_start(AFREC_BW_NXDN, false));
    vTaskDelay(pdMS_TO_TICKS(70));
    int16_t out[256];
    bool end;
    afrec_read(out, &end);
    check("switched: no half new after a read", !afrec_half_switched());
    uint64_t next = ((now_us / 32000) + 1) * 32000; // the next half's end
    vTaskDelay(pdMS_TO_TICKS((uint32_t)((next - now_us) / 1000) + 1));
    check("switched: the half finished since", afrec_half_switched());
    afrec_read(out, &end);
    check("switched: given", !afrec_half_switched() && end);
    afrec_stop();
}

// A reader late: 30 ms into a half not read early yet, its first quarter is given up (counted), the half comes whole at
// its end; over a half late (no quarter read early) whole halves are lost
static void afrec_late(void)
{
    int gaps, skips = 0, lost = 0;

    regs_dmr();
    afrec_reset_reader();
    uint32_t late = afrec_early_late;
    check("started", afrec_start(AFREC_BW_NXDN, false));
    for (int t = 0; t < 3000; t++) {
        vTaskDelay(pdMS_TO_TICKS(1));
        if (afrec_poll() != -1) {
            continue;
        }
        if ((t % 300) < 32) { // a half's end just seen: away 30 ms, before its first quarter is read
            vTaskDelay(pdMS_TO_TICKS(30));
            skips += (afrec_poll() == 0);
        } else if ((t > 2000) && !lost) {
            vTaskDelay(pdMS_TO_TICKS(70));
            lost = 1;
        }
    }
    check("30 ms late: no samples", skips >= 5);
    // the long wait counted too when the halves gone were two (the same half named again)
    check("each quarter given up counted", (afrec_early_late - late >= (uint32_t)skips) &&
                                           (afrec_early_late - late <= (uint32_t)skips + 1));
    int halves = halves_from(0, &gaps);
    check("whole halves of the AF input, each", halves > 50);
    check_int("one gap, of whole halves", gaps, 1);
    check_int("each half's end told", half_ends_bad, 0);
    afrec_stop();
}

// Over a half late after a quarter was read early: the samples lost a whole number of halves (p25_phy.h), so each
// sample after keeps its place in a half: the half's first quarter given, the second quarter of a later one after it
static void afrec_late_early(void)
{
    bool away = false;
    int jumps = 0, jump_at = -1;
    uint64_t k = UINT64_MAX, lost = 0;

    regs_dmr();
    afrec_reset_reader();
    check("started", afrec_start(AFREC_BW_NXDN, false));
    for (int t = 0; t < 1500; t++) {
        vTaskDelay(pdMS_TO_TICKS(1));
        int n = afrec_poll();
        if ((n == 128) && (t > 500) && !away) {
            vTaskDelay(pdMS_TO_TICKS(70));
            away = true;
        }
    }
    check("a quarter read early, then away", away);
    for (uint64_t j = 0; (j * 256 <= af_k) && (got_n > 1); j++) { // got[0]: a half's first sample
        if ((af_sample(j * 256) == got[0]) && (af_sample(j * 256 + 1) == got[1])) {
            k = j * 256;
            break;
        }
    }
    bool same = (k != UINT64_MAX) && (got_n > 256 * 20);
    for (int i = 0; same && (i < got_n); i++) {
        if (got[i] == af_sample(k + lost + (uint64_t)i)) {
            continue;
        }
        uint64_t m = 1; // halves lost here
        while ((m < 8) && (got[i] != af_sample(k + lost + (m * 256) + (uint64_t)i))) {
            m++;
        }
        same = (m < 8);
        lost += m * 256;
        jumps++;
        jump_at = i;
    }
    check("late after an early quarter: the AF input with whole halves lost", same);
    check_int("late after an early quarter: one place samples are lost", jumps, 1);
    check_int("late after an early quarter: there, a half's second quarter", jump_at % 256, 128);
    // away from 18 ms into half H for 70 ms: H and H + 1 end meanwhile, H + 2 then ends seen; lost: H's second quarter,
    // H + 1, H + 2's first quarter
    check_int("late after an early quarter: two halves' samples lost (70 ms away)", (int64_t)lost, 512);
    afrec_stop();
}

/* #485 read_parts (afrec_start(bw, true)): the half being written read as it comes, at least 8 samples at a time, those
   written 2 ms before (p25_phy.h); none of it before the second change of FM_ADDR_SW (its time unknown till then) */
static int parts_reads, parts_n_min, parts_before_two, parts_half_ends;
static int64_t parts_age_min, parts_age_max; // the newest sample of each read in parts: how long since it was written

static void afrec_parts_reset(void)
{
    afrec_reset_reader();
    parts_reads = parts_before_two = parts_half_ends = 0;
    parts_n_min = 256;
    parts_age_min = INT64_MAX;
    parts_age_max = 0;
}

// one read as afrec_poll(), the reads in parts measured
static int afrec_parts_poll(void)
{
    int16_t out[256];
    bool half_end = true;
    int n = afrec_read(out, &half_end);

    if ((n > 0) && !half_end) {
        parts_reads++;
        parts_before_two += parts_half_ends < 2;
        parts_n_min = (n < parts_n_min) ? n : parts_n_min;
        for (uint64_t k = now_us / 125; k + 600 > now_us / 125; k--) { // the newest sample's place in the AF input
            if ((af_sample(k) == out[n - 1]) && ((n < 2) || (af_sample(k - 1) == out[n - 2]))) {
                int64_t age = (int64_t)now_us - (int64_t)((k + 1) * 125);
                parts_age_min = (age < parts_age_min) ? age : parts_age_min;
                parts_age_max = (age > parts_age_max) ? age : parts_age_max;
                break;
            }
        }
    }
    parts_half_ends += (n > 0) && half_end;
    if ((n == 0) && half_end) {
        half_ends_bad++;
    }
    if (first_half_end < 0) {
        if (half_end) {
            first_half_end = 0;
        }
        return half_end ? -1 : n;
    }
    if (got_n + n <= (int)(sizeof(got) / sizeof(got[0]))) {
        memcpy(&got[got_n], out, (size_t)n * sizeof(out[0]));
        got_n += n;
    }
    if (half_end && (got_n % 256)) {
        half_ends_bad++;
    }
    return half_end ? -1 : n;
}

// Polled every 1 ms (afrx.c with read_parts): every sample of the AF input in order, whole halves with their ends told,
// each half in some 30 reads of 8 or more, never a sample written less than 2 ms before, each read up to those
static void afrec_parts(void)
{
    int gaps;

    regs_dmr();
    afrec_parts_reset();
    p25_phy_work_mode = 0x02;
    check("in parts: started", afrec_start(AFREC_BW_NXDN, true));
    check_afrec_regs("in parts", AFREC_BW_NXDN);
    for (int t = 0; t < 2000; t++) {
        vTaskDelay(pdMS_TO_TICKS(1));
        afrec_parts_poll();
    }
    char line[160];
    check_int("in parts: nothing of a half being written before the second half switch", parts_before_two, 0);
    int halves = halves_from(0, &gaps);
    snprintf(line, sizeof(line), "in parts: whole halves of the AF input, in order (%d samples)", got_n);
    check(line, (halves >= (2000 / 32) - 3) && (gaps == 0));
    check_int("in parts: each half's end told with its last samples", half_ends_bad, 0);
    snprintf(line, sizeof(line), "in parts: %d reads for %d halves, some 30 each", parts_reads, halves);
    check(line, parts_reads >= 25 * halves);
    snprintf(line, sizeof(line), "in parts: at least 8 samples a read (%d)", parts_n_min);
    check(line, parts_n_min >= 8);
    snprintf(line, sizeof(line), "in parts: no sample written less than 2 ms before (%lld us)",
             (long long)parts_age_min);
    check(line, parts_age_min >= 2000);
    // the half switch seen up to the 1 ms poll late, a sample's 125 us
    snprintf(line, sizeof(line), "in parts: each read up to the samples written 2 ms before (%lld us)",
             (long long)parts_age_max);
    check(line, parts_age_max <= 3125 + 200);
    afrec_stop();
    check("in parts: stopped", !p25_phy_active());
    check_regs_dmr("in parts");

    // polled every 0.5 ms (4 samples written between reads): still 8 or more a read
    regs_dmr();
    afrec_parts_reset();
    check("every 0.5 ms: started", afrec_start(AFREC_BW_NXDN, true));
    for (int t = 0; t < 2000; t++) {
        advance(500);
        afrec_parts_poll();
    }
    snprintf(line, sizeof(line), "every 0.5 ms: at least 8 samples a read (%d)", parts_n_min);
    check(line, (parts_reads > 100) && (parts_n_min >= 8));
    halves = halves_from(0, &gaps);
    check("every 0.5 ms: whole halves of the AF input, in order", (halves >= 25) && (gaps == 0));
    afrec_stop();

    // the next start without parts: whole halves and quarters again
    regs_dmr();
    afrec_parts_reset();
    check("whole halves after parts: started", afrec_start(AFREC_BW_NXDN, false));
    for (int t = 0; t < 500; t += 4) {
        vTaskDelay(pdMS_TO_TICKS(4));
        afrec_parts_poll();
    }
    check_int("whole halves after parts: the half being written read only as its first quarter", parts_n_min, 128);
    afrec_stop();
}

// A reader held up: 30 ms after a half switch was seen, the half being written given up (counted) and the rest of it
// read at its end, no sample lost; over a half away (two switches unseen), whole halves lost, each sample after in its
// place in a half
static void afrec_parts_late(void)
{
    int gaps, skips = 0;
    bool away = false;

    regs_dmr();
    afrec_parts_reset();
    uint32_t late = afrec_early_late;
    check("started", afrec_start(AFREC_BW_NXDN, true));
    for (int t = 0; t < 2000; t++) {
        vTaskDelay(pdMS_TO_TICKS(1));
        int n = afrec_parts_poll();
        if ((n == -1) && (t > 200) && ((t % 300) < 32) && (t < 1700)) { // a half's end just seen: some parts, then away
            for (int i = 0; i < 10; i++) {
                vTaskDelay(pdMS_TO_TICKS(1));
                afrec_parts_poll();
            }
            vTaskDelay(pdMS_TO_TICKS(20)); // 30 ms after the switch was seen, before the half's end (32)
            skips += (afrec_parts_poll() == 0);
        }
    }
    check("30 ms after the switch seen: nothing", skips >= 4);
    char line[120];
    snprintf(line, sizeof(line), "each half given up counted (%u for %d)", (unsigned)(afrec_early_late - late), skips);
    check(line, afrec_early_late - late >= (uint32_t)skips);
    int halves = halves_from(0, &gaps);
    check("given up: the rest of each half at its end, every sample in order", (halves > 50) && (gaps == 0));
    check_int("given up: each half's end told", half_ends_bad, 0);
    afrec_stop();

    // away 70 ms some 10 ms into a half
    regs_dmr();
    afrec_parts_reset();
    check("started again", afrec_start(AFREC_BW_NXDN, true));
    for (int t = 0; t < 1500; t++) {
        vTaskDelay(pdMS_TO_TICKS(1));
        int n = afrec_parts_poll();
        if ((n > 0) && (t > 500) && !away && (got_n % 256 >= 64)) {
            vTaskDelay(pdMS_TO_TICKS(70));
            away = true;
        }
    }
    check("read in parts, then away", away);
    uint64_t k = UINT64_MAX, lost = 0;
    int jumps = 0, jump_at = -1;
    for (uint64_t j = 0; (j * 256 <= af_k) && (got_n > 1); j++) { // got[0]: a half's first sample
        if ((af_sample(j * 256) == got[0]) && (af_sample(j * 256 + 1) == got[1])) {
            k = j * 256;
            break;
        }
    }
    bool same = (k != UINT64_MAX) && (got_n > 256 * 20);
    for (int i = 0; same && (i < got_n); i++) {
        if (got[i] == af_sample(k + lost + (uint64_t)i)) {
            continue;
        }
        uint64_t m = 1; // halves lost here
        while ((m < 8) && (got[i] != af_sample(k + lost + (m * 256) + (uint64_t)i))) {
            m++;
        }
        same = (m < 8);
        lost += m * 256;
        jumps++;
        jump_at = i;
    }
    check("away 70 ms in parts: the AF input with whole halves lost", same);
    check_int("away 70 ms in parts: one place samples are lost", jumps, 1);
    check("away 70 ms in parts: there, where the parts stopped", (jump_at % 256) >= 64);
    check_int("away 70 ms in parts: two halves' samples lost", (int64_t)lost, 512);
    afrec_stop();
}

// A reader in parts never late (polled every 1 ms): no half given up, afrec_early_late ("the reader came too late")
// left as it was
static void afrec_parts_never_late(void)
{
    regs_dmr();
    afrec_parts_reset();
    uint32_t late = afrec_early_late;
    check("started", afrec_start(AFREC_BW_NXDN, true));
    for (int t = 0; t < 1000; t++) {
        vTaskDelay(pdMS_TO_TICKS(1));
        afrec_parts_poll();
    }
    char line[120];
    snprintf(line, sizeof(line), "in parts, never late: none given up: %u counted",
             (unsigned)(afrec_early_late - late));
    check(line, afrec_early_late == late);
    afrec_stop();
}

#ifdef OPENDMR_DEBUG_MODEM
// DEBUG=modem: an early quarter that changed before its half was finished is counted
static void afrec_changed(void)
{
    regs_dmr();
    afrec_reset_reader();
    af_rewrite_quarter = true;
    uint32_t mismatch = afrec_early_mismatch;
    check("started", afrec_start(AFREC_BW_NXDN, false));
    for (int t = 0; t < 1000; t += 4) {
        vTaskDelay(pdMS_TO_TICKS(4));
        afrec_poll();
    }
    af_rewrite_quarter = false;
    check("the changed quarters counted", afrec_early_mismatch >= mismatch + 20);
    afrec_stop();
}
#endif

// The NXDN experiment's FM capture over the cable (nxdn_af_capture()): the halves into p25_phy_buf as the modem has
// them; FM_BANDWIDTH set back meanwhile put back; the registers as they were after
static void nxdn_capture(void)
{
    int max = (int)(sizeof(p25_phy_buf) / 512);
    int want[] = {5, 0, 1000};

    for (int c = 0; c < 3; c++) {
        char what[80];
        int asked = want[c];
        int expect = ((asked <= 0) || (asked > max)) ? max : asked;

        snprintf(what, sizeof(what), "%d halves asked", asked);
        regs_dmr();
        p25_phy_work_mode = 0x02;
        uint64_t start = now_us;
        af_meddle_at = now_us + 700000;
        af_mode_meddle_at = now_us + 300000; // while settling
        int n = nxdn_af_capture(asked, 0x1F, 0x80);
        check("WORK_MODE set back while settling (put back there: one rewrite counted after)", af_mode_meddle_at == 0);
        af_meddle_at = af_mode_meddle_at = 0;
        check_int(what, n, expect);
        check_int("the count kept", (int64_t)p25_phy_count, expect);
        check("the settling's 0.6 s waited", now_us >= start + 600000);
        check_regs_dmr("after the capture");
        check_int("the playback's WORK_MODE back", (int64_t)p25_phy_work_mode, 0x02);
        check("idle again", !p25_phy_active());
        if (expect && (now_us >= start + 800000)) {
            check_int("FM_BANDWIDTH set back once: put back", (int64_t)nxdn_af_rewrites, 1);
        }
        // each half one of the AF input's, one after the other
        const uint8_t *buf = (const uint8_t *)p25_phy_buf;
        bool ok = true;
        got_n = 0;
        for (int i = 0; i < n * 256; i++) {
            got[got_n++] = (int16_t)((buf[2 * i] << 8) | buf[(2 * i) + 1]);
        }
        int gaps;
        ok = (halves_from(0, &gaps) == n) && (gaps == 0);
        check("the halves of the AF input, in order", ok);
        for (int i = 1; i < n; i++) {
            ok = ok && (nxdn_af_sw_log[i] != nxdn_af_sw_log[i - 1]) &&
                 ((nxdn_af_sw_log[i] == 1) || (nxdn_af_sw_log[i] == 2));
        }
        check("FM_ADDR_SW logged, each change", ok);
    }
}

/* ---- p25_phy_tx_frame(): the test call's IMBE parameters ---- */

// each frame as tools/debug/p25_phy.py makes it; frame 0 xorshift32 from 0x25 itself
static void tx_frames(void)
{
    uint8_t u[88], want[88];
    bool same = true;

    for (uint32_t n = 0; n < 1000; n++) {
        p25_phy_tx_frame(n, u);
        ref_frame(n, want);
        same = same && !memcmp(u, want, sizeof(u));
    }
    p25_phy_tx_frame(0xFFFFFFFFu, u);
    ref_frame(0xFFFFFFFFu, want);
    check("frames 0 - 999 and the last as tools/debug/p25_phy.py's", same && !memcmp(u, want, sizeof(u)));
}

typedef struct {
    const char *name;
    void (*run)(void);
} scenario_t;

static const scenario_t scenarios[] = {
    {"rx_stream", rx_stream},
    {"rx_capture", rx_capture},
    {"tx_test_call", tx_test_call},
    {"tx_test_clamp", tx_test_clamp},
    {"tx_loop", tx_loop},
    {"tx_loop_pad", tx_loop_pad},
    {"tx_stream", tx_stream},
    {"tx_underrun", tx_underrun},
    {"tx_begin_at", tx_begin_at},
    {"tx_begin_at_far", tx_begin_at_far},
    {"refused", refused},
    {"afrec", afrec},
    {"afrec_late", afrec_late},
    {"afrec_late_early", afrec_late_early},
    {"afrec_parts", afrec_parts},
    {"afrec_parts_late", afrec_parts_late},
    {"afrec_parts_never_late", afrec_parts_never_late},
    {"nxdn_capture", nxdn_capture},
    {"tx_frames", tx_frames},
#ifdef OPENDMR_DEBUG_MODEM
    {"rx_capture_many", rx_capture_many},
    {"afrec_changed", afrec_changed},
#endif
    {NULL, NULL},
};

int main(int argc, char **argv)
{
    if (argc < 2) {
        printf("usage: p25_phy_test <scenario>\n");
        return 2;
    }
    if (!modem_ram_map(RAM_BASE, 0x1000)) {
        printf("FAIL the modem's RAM could not be mapped at 0x%08X\n", (unsigned)RAM_BASE);
        return 1;
    }
    memset(view_age, 3, sizeof(view_age)); // no copy handed out yet
    R(REG_FM_ADDR_SW) = 2;
    R(REG_SOFT_RSTN) = SOFT_RSTN_OTHER | PHY_RESET_BIT;
    for (const scenario_t *s = scenarios; s->name; s++) {
        if (strcmp(s->name, argv[1]) == 0) {
            s->run();
            finish();
        }
    }
    printf("FAIL no scenario %s\n", argv[1]);
    return 2;
}
