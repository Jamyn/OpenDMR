/*
 * The DMR hotspot on the PC: src/services/hotspot.c (built by hotspot_unit.c) as the MMDVM modem of MMDVMHost.
 *
 * The host's frames go in through hotspot_rx_byte() (the cable link's interrupt), the radio's received bursts through
 * hotspotRxFrameHandler() (the HR_C7000 task), and the hotspot task runs one loop per step(): the fake
 * ulTaskNotifyTake() advances the clock on its first call and jumps back out on its second. The replies are what
 * uart0_write() got; the radio, the UI and the engine's transmit buffer are fakes. Expected values: the MMDVM serial
 * protocol as MMDVMHost (Modem.cpp, DMRSlot.cpp) and the MMDVM_HS firmware (SerialPort.cpp, DMRDMOTX.cpp) define it,
 * and the DMR bursts as ETSI TS 102 361-1/-2 define them, checked with src/services/dmr_l2.c (written from the
 * standard). argv[1]: the scenario.
 */
#include <setjmp.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "FreeRTOS.h"
#include "task.h"
#include "hw.h"
#include "dmr_compat.h"
#include "hr_c7000.h"
#include "settings.h"
#include "codeplug.h"
#include "radio.h"
#include "ui.h"
#include "uart.h"
#include "idle.h"
#include "last_heard.h"
#include "dmr_ids.h"
#include "systime.h"
#include "hotspot.h"
#include "dmr_l2.h"

/* The MMDVM protocol (MMDVM_HS SerialPort.cpp, MMDVMHost Modem.cpp) */

#define FRAME_START  0xE0
#define GET_VERSION  0x00
#define GET_STATUS   0x01
#define SET_CONFIG   0x02
#define SET_MODE     0x03
#define SET_FREQ     0x04
#define CAL_DATA     0x08
#define SEND_CWID    0x0A
#define DSTAR_HEADER 0x10
#define DMR_DATA1    0x18
#define DMR_DATA2    0x1A
#define DMR_LOST2    0x1B
#define DMR_SHORTLC  0x1C
#define DMR_START    0x1D
#define DMR_ABORT    0x1E
#define YSF_DATA     0x20
#define P25_HDR      0x30
#define NXDN_DATA    0x40
#define POCSAG_DATA  0x50
#define ACK          0x70
#define NAK          0x7F
#define TRANSPARENT  0x90
#define QSO_INFO     0x91

#define MODE_IDLE   0
#define MODE_DMR    2
#define MODE_YSF    3
#define MODE_POCSAG 6
#define MODE_CWID   97 // MMDVM_HS Globals.h STATE_CWID

#define DMR_SYNC_DATA_BIT  0x40 // the control byte of a DMR frame (MMDVMHost DMRDefines.h)
#define DMR_SYNC_AUDIO_BIT 0x20

#define MS 1u

/* Checks */

static int failures;

static void __attribute__((format(printf, 3, 4))) check(bool ok, int line, const char *fmt, ...)
{
    va_list ap;

    if (ok) {
        return;
    }
    printf("FAIL "); // the check's own words first, the line last: a known fault names its checks by their words
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    printf(": line %d\n", line);
    failures++;
}
#define CHECK(c, ...) check((c), __LINE__, __VA_ARGS__)

/* The firmware's globals the hotspot uses */

settings_t settings;
volatile int settingsUsbMode;
uint32_t trxTalkGroupOrPcId;
uint32_t trxDMRID;
volatile int16_t wavbuffer_read_idx;
volatile int16_t wavbuffer_write_idx;
volatile int16_t wavbuffer_count;
audio_and_hotspot_buffer_t audioAndHotspotDataBuffer;
volatile uint32_t xPortSwitchRequired;

/* The clock */

static uint32_t now_ms = 1000;

uint32_t systime_get_ms(void)
{
    return now_ms;
}
uint32_t ticksGetMillis(void)
{
    return now_ms;
}
// as dmr_compat.c ticksTimerStart() / ticksTimerHasExpired()
void ticksTimerStart(ticksTimer_t *timer, uint32_t timeout)
{
    timer->start = now_ms;
    timer->timeout = timeout;
}
bool ticksTimerHasExpired(ticksTimer_t *timer)
{
    return (timer->timeout == 0) || ((now_ms - timer->start) >= timer->timeout);
}
static int crit_depth;
uint32_t dmr_critical_enter(void)
{
    return (uint32_t)crit_depth++;
}
void dmr_critical_exit(uint32_t state)
{
    crit_depth = (int)state;
}

/* The RTOS: the task runs one loop per step() */

static TaskFunction_t task_fn;
static jmp_buf task_jmp;
static int take_calls;
static uint32_t step_ms;
static TickType_t last_wait;
static int notifies, isr_notifies;

TaskHandle_t xTaskCreateStatic(TaskFunction_t fn, const char *const name, const configSTACK_DEPTH_TYPE depth,
                               void *const arg, UBaseType_t prio, StackType_t *const stack, StaticTask_t *const tcb)
{
    (void)name;
    (void)depth;
    (void)arg;
    (void)prio;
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
    notifies++;
    return pdPASS;
}
void vTaskGenericNotifyGiveFromISR(TaskHandle_t task, UBaseType_t index, BaseType_t *woken)
{
    (void)task;
    (void)index;
    (void)woken;
    isr_notifies++;
}
uint32_t ulTaskGenericNotifyTake(UBaseType_t index, BaseType_t clear, TickType_t wait)
{
    (void)index;
    (void)clear;
    if (take_calls++ == 0) {
        last_wait = wait;
        now_ms += step_ms;
        return 1;
    }
    longjmp(task_jmp, 1);
}

// One loop of the hotspot task, ms milliseconds after the last (the state machine runs once per ms)
static void step(uint32_t ms)
{
    take_calls = 0;
    step_ms = ms;
    if (setjmp(task_jmp) == 0) {
        task_fn(NULL);
    }
}

static void run_ms(uint32_t ms) // ms loops of 1 ms
{
    for (uint32_t i = 0; i < ms; i++) {
        step(1);
    }
}

/* The cable: what the hotspot sent */

static uint8_t out[16384];
static size_t out_n, out_pos;

void uart0_write(const uint8_t *data, uint32_t length)
{
    if (out_n + length <= sizeof(out)) {
        memcpy(out + out_n, data, length);
        out_n += length;
    }
}

// the next frame sent (its length), 0: none
static int next_frame(uint8_t *f)
{
    if (out_pos >= out_n) {
        return 0;
    }
    if ((out[out_pos] != FRAME_START) || (out_pos + 2 > out_n) || (out[out_pos + 1] < 3) ||
        (out_pos + out[out_pos + 1] > out_n)) {
        printf("FAIL a broken frame on the cable at %u\n", (unsigned)out_pos);
        failures++;
        out_pos = out_n;
        return 0;
    }
    int n = out[out_pos + 1];

    memcpy(f, out + out_pos, (size_t)n);
    out_pos += (size_t)n;
    return n;
}

static void flush_out(void)
{
    out_pos = out_n;
}

static void expect_ack(int line, uint8_t cmd)
{
    uint8_t f[256];
    int n = next_frame(f);

    check((n == 4) && (f[2] == ACK) && (f[3] == cmd), line, "ACK of 0x%02X expected, got %d bytes cmd 0x%02X 0x%02X",
          cmd, n, n ? f[2] : 0, n > 3 ? f[3] : 0);
}

static void expect_nak(int line, uint8_t cmd, uint8_t err)
{
    uint8_t f[256];
    int n = next_frame(f);

    check((n == 5) && (f[2] == NAK) && (f[3] == cmd) && (f[4] == err), line,
          "NAK of 0x%02X err %u expected, got %d bytes 0x%02X 0x%02X %u", cmd, err, n, n ? f[2] : 0, n > 3 ? f[3] : 0,
          n > 4 ? f[4] : 0);
}

static void expect_none(int line)
{
    uint8_t f[256];
    int n = next_frame(f);

    check(n == 0, line, "nothing expected on the cable, got %d bytes cmd 0x%02X", n, n ? f[2] : 0);
}

// MMDVM ACKs nothing but errors for data frames; an ACK is tolerated (MMDVMHost ignores it), a NAK is not
static void expect_no_nak(int line, uint8_t cmd)
{
    uint8_t f[256];
    size_t save = out_pos;
    int n = next_frame(f);

    if ((n == 4) && (f[2] == ACK) && (f[3] == cmd)) {
        return;
    }
    if (n != 0) {
        out_pos = save;
    }
    check((n == 0) || (f[2] != NAK), line, "no NAK of 0x%02X expected, got 0x%02X err %u", cmd, f[2], n > 4 ? f[4] : 0);
}

/* The host's frames */

static void send_raw(const uint8_t *b, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        CHECK(hotspot_rx_byte(b[i], true), "byte %u of a frame (0x%02X) not taken", (unsigned)i, b[i]);
    }
}

static void send_cmd(uint8_t cmd, const uint8_t *payload, size_t n)
{
    uint8_t f[256] = {FRAME_START, (uint8_t)(n + 3), cmd};

    if (n) {
        memcpy(f + 3, payload, n);
    }
    send_raw(f, n + 3);
}

static void le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

// MMDVMHost setConfig1(): 26 bytes; [5] TX delay / 10 ms, [6] modem state, [9] colour code
static void send_config(uint32_t tx_delay_ms, uint8_t state, uint8_t cc)
{
    uint8_t p[23] = {0};

    p[0] = 0x80;                     // simplex
    p[1] = 0x02 | 0x20;              // DMR, POCSAG
    p[2] = (uint8_t)(tx_delay_ms / 10);
    p[3] = state;
    p[4] = 128;
    p[5] = 128;
    p[6] = cc;
    p[7] = 0;
    p[8] = 128;
    send_cmd(SET_CONFIG, p, sizeof(p));
}

// MMDVMHost setFrequency(): 17 bytes, Hz little endian, [12] the RF level (0 - 255), then the POCSAG frequency
static void send_freq(uint32_t rx_hz, uint32_t tx_hz, uint8_t level)
{
    uint8_t p[14] = {0};

    le32(p + 1, rx_hz);
    le32(p + 5, tx_hz);
    p[9] = level;
    le32(p + 10, 439987500);
    send_cmd(SET_FREQ, p, sizeof(p));
}

static void send_mode(uint8_t mode)
{
    send_cmd(SET_MODE, &mode, 1);
}

static void send_dmr2(uint8_t control, const uint8_t burst[DMR_BURST_BYTES])
{
    uint8_t p[1 + DMR_BURST_BYTES];

    p[0] = control;
    memcpy(p + 1, burst, DMR_BURST_BYTES);
    send_cmd(DMR_DATA2, p, sizeof(p));
}

/* The radio */

static codeplug_channel_t radio_channel, tuned;
static bool radio_has_channel = true;
static int set_channels;
static bool transmitting, plain;
static int transmit_on_calls, transmit_off_calls;
static radio_tx_check_t tx_check_result = RADIO_TX_OK;
static uint8_t rssi_raw = 0x5A;
static int timeslot = 1;

#define SIG_LOG 256
static struct {
    uint32_t t;
    uint16_t hz;
} sig_log[SIG_LOG];
static int sig_n;

void radio_set_channel(const codeplug_channel_t *channel)
{
    tuned = *channel;
    set_channels++;
}
bool radio_get_channel(codeplug_channel_t *channel)
{
    if (radio_has_channel) {
        *channel = radio_channel;
    }
    return radio_has_channel;
}
// codeplug.c bands[] (codeplug.c:530): 108 - 136.99975 MHz receive only
static const struct {
    uint32_t min, max;
    bool tx;
} bands[] = {{10800000, 13699750, false}, {13700000, 18000000, true}, {20000000, 27997500, true},
             {28000000, 52000000, true}};

bool codeplug_frequency_is_valid(uint32_t f)
{
    for (size_t i = 0; i < sizeof(bands) / sizeof(bands[0]); i++) {
        if ((f >= bands[i].min) && (f <= bands[i].max)) {
            return true;
        }
    }
    return false;
}
static bool can_transmit(uint32_t f)
{
    for (size_t i = 0; i < sizeof(bands) / sizeof(bands[0]); i++) {
        if ((f >= bands[i].min) && (f <= bands[i].max)) {
            return bands[i].tx;
        }
    }
    return false;
}
radio_tx_check_t radio_tx_check(void)
{
    if (tx_check_result != RADIO_TX_OK) {
        return tx_check_result;
    }
    return can_transmit(tuned.tx_freq) ? RADIO_TX_OK : RADIO_TX_OUT_OF_BAND;
}
void radio_transmit(bool on)
{
    transmitting = on;
    if (on) {
        transmit_on_calls++;
    } else {
        transmit_off_calls++;
        plain = false;
    }
}
void radio_transmit_plain(void)
{
    transmitting = true;
    plain = true;
}
void radio_tx_signal(uint16_t hz1, uint16_t hz2)
{
    (void)hz2;
    if (sig_n < SIG_LOG) {
        sig_log[sig_n].t = now_ms;
        sig_log[sig_n].hz = hz1;
        sig_n++;
    }
}
uint8_t radio_signal_raw(void)
{
    return rssi_raw;
}
int trxGetDMRTimeSlot(void)
{
    return timeslot;
}

/* The rest of the firmware */

static int ui_posts, idle_calls, ts_resets;

bool ui_post(const ui_event_t *ev)
{
    CHECK((ev->type == UI_EVENT_DATA) && (ev->what == UI_DATA_HOTSPOT), "a UI event of another kind");
    ui_posts++;
    return true;
}
void idle_activity(void)
{
    idle_calls++;
}
void HRC7000ResetTimeSlotDetection(void)
{
    ts_resets++;
}
#define OWN_DMR_ID 3021234u
uint32_t codeplug_get_dmr_id(void)
{
    return OWN_DMR_ID;
}
void dmr_ids_caller_text(uint32_t id, char *text, size_t size)
{
    snprintf(text, size, "%s", (id == 2345678) ? "VE3ABC Ann" : "");
}

#define HEARD_MAX 64
static struct {
    uint32_t id, tg_or_pc;
    uint8_t ts;
    char text[LAST_HEARD_TEXT_SIZE];
} heard[HEARD_MAX];
static int heard_n;

void last_heard_add(uint32_t id, uint32_t tg_or_pc, uint8_t ts, const char *text)
{
    if (heard_n < HEARD_MAX) {
        heard[heard_n].id = id;
        heard[heard_n].tg_or_pc = tg_or_pc;
        heard[heard_n].ts = ts;
        snprintf(heard[heard_n].text, sizeof(heard[heard_n].text), "%s", text ? text : "");
        heard_n++;
    }
}

/* DMR bursts (dmr_l2.c) */

#define SRC 2345678u
#define TG  91u

static void make_lc(uint8_t lc[9], uint8_t flco, uint32_t dst, uint32_t src)
{
    dmr_lc_make(lc, flco, 0, dst, src);
}

static void ambe_of(int n, uint8_t ambe[3][DMR_AMBE_BYTES])
{
    for (int f = 0; f < 3; f++) {
        for (int i = 0; i < DMR_AMBE_BYTES; i++) {
            ambe[f][i] = (uint8_t)(0x11 * (f + 1) + 7 * i + 13 * n);
        }
    }
}

static void lc_burst(uint8_t b[DMR_BURST_BYTES], const uint8_t lc[9], uint32_t mask, uint8_t dt, uint8_t cc)
{
    uint8_t full[12];

    dmr_full_lc_make(lc, mask, full);
    dmr_burst_data(b, full, cc, dt, DMR_SYNC_BS_DATA);
}

// the n-th voice burst of a network call (A - F of superframe n / 6), the LC embedded in B - E
static void voice_burst(uint8_t b[DMR_BURST_BYTES], int n, const uint8_t lc[9], uint8_t cc, uint8_t *control)
{
    static const uint8_t LCSS[6] = {0, DMR_LCSS_FIRST, DMR_LCSS_CONT, DMR_LCSS_CONT, DMR_LCSS_LAST, DMR_LCSS_SINGLE};
    uint8_t ambe[3][DMR_AMBE_BYTES], frags[4][4];
    int seq = n % 6;

    ambe_of(n, ambe);
    if (seq == 0) {
        dmr_burst_voice_sync(b, (const uint8_t(*)[DMR_AMBE_BYTES])ambe, DMR_SYNC_BS_VOICE);
        *control = DMR_SYNC_AUDIO_BIT;
    } else {
        uint8_t null_frag[4] = {0};

        dmr_emb_lc_make(lc, frags);
        dmr_burst_voice_emb(b, (const uint8_t(*)[DMR_AMBE_BYTES])ambe, cc, 0, LCSS[seq],
                            (seq <= 4) ? frags[seq - 1] : null_frag);
        *control = (uint8_t)seq;
    }
}

// the 27 audio bytes of a burst as the engine keeps them: its 3 AMBE frames, 216 bits without the middle 48
static void audio_of_burst(const uint8_t b[DMR_BURST_BYTES], uint8_t a[27])
{
    uint8_t v[3][DMR_AMBE_BYTES];

    dmr_voice_frames(b, v);
    memcpy(a, v, 27);
}

/* The radio's received frames, as the HR_C7000 engine gives them: LC 12, audio 27, command, sequence number */

static void rf_frame(uint8_t command, uint8_t flco, uint32_t dst, uint32_t src, const uint8_t audio[27], uint8_t seq)
{
    uint8_t f[HOTSPOT_BUFFER_SIZE] = {0};
    uint8_t lc[9];

    make_lc(lc, flco, dst, src);
    memcpy(f, lc, 9);
    if (audio) {
        memcpy(f + LC_DATA_LENGTH, audio, 27);
    }
    f[AMBE_AUDIO_LENGTH + LC_DATA_LENGTH] = command;
    f[AMBE_AUDIO_LENGTH + LC_DATA_LENGTH + 1] = seq;
    hotspotRxFrameHandler(f);
}

static void rf_audio(int n, uint8_t audio[27])
{
    for (int i = 0; i < 27; i++) {
        audio[i] = (uint8_t)(0x3C + 11 * i + 29 * n);
    }
}

/* Set up */

static void reset_all(void)
{
    memset(&settings, 0, sizeof(settings));
    settings.hotspot_type = 1; // MMDVM
    settings.tx_power_level = 4;
    settings.dmr_destination_filter = 2;
    settings.dmr_cc_ts_filter = 0;
    trxTalkGroupOrPcId = 0x00000009;
    trxDMRID = OWN_DMR_ID;
    memset(&radio_channel, 0, sizeof(radio_channel));
    radio_channel.mode = CODEPLUG_MODE_DMR;
    radio_channel.rx_freq = radio_channel.tx_freq = 44612500;
    radio_channel.flag4 = 0x04 | 0x40 | 0x01; // RX only, VOX, squelch
    radio_channel.tot = 4;
    radio_channel.tx_colour = 3;
}

static void start_hotspot(void)
{
    hotspot_init();
    CHECK(task_fn != NULL, "hotspot_init() created no task");
    step(1);
    hotspot_start();
    step(1);
}

// a host connected (MMDVMHost's start: version, config, frequency, DMR mode), the replies taken
static void connect_host(uint8_t cc)
{
    uint8_t f[256];

    send_cmd(GET_VERSION, NULL, 0);
    step(1);
    CHECK(next_frame(f) > 4 && f[2] == GET_VERSION, "no version reply");
    send_config(100, MODE_IDLE, cc);
    step(1);
    expect_ack(__LINE__, SET_CONFIG);
    send_freq(439450000, 439450000, 255);
    step(1);
    expect_ack(__LINE__, SET_FREQ);
    send_mode(MODE_DMR);
    step(1);
    expect_ack(__LINE__, SET_MODE);
    run_ms(5);
}

static void get_status(uint8_t st[16])
{
    send_cmd(GET_STATUS, NULL, 0);
    step(0);
    int n = next_frame(st);

    CHECK((n == 13) && (st[2] == GET_STATUS), "status reply: %d bytes, cmd 0x%02X", n, n ? st[2] : 0);
}

static hotspot_status_t hs(void)
{
    hotspot_status_t s;

    hotspot_get_status(&s);
    return s;
}

/* Scenarios */

// The cable link's bytes: only an MMDVM frame (start byte, at a frame start, hotspot type set) is the hotspot's
static void s_framing(void)
{
    hotspot_init();
    settings.hotspot_type = 0;
    CHECK(!hotspot_rx_byte(FRAME_START, true), "hotspot type off: a frame start byte taken");
    settings.hotspot_type = 1;
    CHECK(!hotspot_rx_byte(0x55, true), "a CPS byte taken as a frame start");
    CHECK(!hotspot_rx_byte(FRAME_START, false), "a start byte inside a CPS request taken");

    // E0 with a length under 3: no frame, the next byte is the cable link's again
    CHECK(hotspot_rx_byte(FRAME_START, true) && hotspot_rx_byte(2, true), "E0 02 not taken");
    CHECK(!hotspot_rx_byte(0x00, true), "the byte after E0 02 taken");

    // a frame cut short: dropped after a gap (FRAME_GAP_MS), the next frame read whole
    CHECK(hotspot_rx_byte(FRAME_START, true) && hotspot_rx_byte(5, true), "E0 05 not taken");
    now_ms += 150;
    CHECK(!hotspot_rx_byte(0x55, true), "a byte after a gap continues a dead frame");
    int before = isr_notifies;

    send_cmd(GET_VERSION, NULL, 0);
    CHECK(isr_notifies == before + 1, "a whole frame doesn't wake the task (%d)", isr_notifies - before);

    // no host frames handled before the hotspot screen starts it: the screen is asked for
    step(1);
    CHECK(hotspot_wanted() && !hotspot_active(), "a host frame doesn't ask for the hotspot screen");
    CHECK(ui_posts == 1, "UI events %d", ui_posts);
    CHECK(last_wait == portMAX_DELAY, "the task doesn't sleep while the hotspot is off");
    expect_none(__LINE__);
    step(1);
    CHECK(ui_posts == 1, "the hotspot screen asked again (%d)", ui_posts);

    // up to 8 frames wait (RX_FRAMES); the 9th, 10th are dropped
    for (int i = 0; i < 9; i++) {
        send_cmd(GET_STATUS, NULL, 0);
    }
    hotspot_start();
    CHECK(hotspot_active() && (settingsUsbMode == USB_MODE_HOTSPOT), "hotspot_start(): not running");
    step(1);
    CHECK(last_wait == pdMS_TO_TICKS(1), "running: the task doesn't run each ms");
    uint8_t f[256];
    int versions = 0, statuses = 0;

    while (next_frame(f)) {
        versions += (f[2] == GET_VERSION);
        statuses += (f[2] == GET_STATUS);
    }
    CHECK((versions == 1) && (statuses == 7), "8 frames waiting expected: %d version %d status", versions, statuses);
    CHECK(idle_calls == 8, "idle_activity() per frame: %d", idle_calls);
}

// GET_VERSION: E0 len 00, protocol 1, the description (MMDVMHost v1 reads it from [4])
static void s_version(void)
{
    uint8_t f[256];
    const char *mmdvm = "OpenGD77_HS v0.1.18 (Radio:DM-32, Mode:MMDVM)";

    start_hotspot();
    CHECK(hs().show == HOTSPOT_SHOW_WAITING, "no host yet: show %d", hs().show);
    send_cmd(GET_VERSION, NULL, 0);
    step(1);
    int n = next_frame(f);

    CHECK((n == (int)(4 + strlen(mmdvm))) && (f[1] == n) && (f[2] == GET_VERSION) && (f[3] == 1),
          "version reply %d bytes, len %u, cmd %u, protocol %u", n, f[1], f[2], f[3]);
    CHECK((n > 4) && (memcmp(f + 4, mmdvm, strlen(mmdvm)) == 0), "description \"%.*s\"", n - 4, f + 4);
    CHECK(hs().show == HOTSPOT_SHOW_IDLE, "host connected: show %d", hs().show);
    CHECK(!hs().bluedv, "MMDVM shown as BlueDV");

    settings.hotspot_type = 2;
    send_cmd(GET_VERSION, NULL, 0);
    step(1);
    n = next_frame(f);
    f[(n > 0) ? n : 0] = 0;
    CHECK((n > 4) && (strcmp((const char *)f + 4, "OpenGD77_HS v0.1.18 (Radio:DM-32, Mode:BlueDV)") == 0),
          "BlueDV description \"%s\"", (n > 4) ? (const char *)f + 4 : "");
}

// GET_STATUS (MMDVMHost readStatus v1): modes, state, flags, the DMR space
static void s_status(void)
{
    uint8_t st[16];

    start_hotspot();
    get_status(st);
    CHECK(st[1] == 13, "length %u", st[1]);
    CHECK(st[3] == (0x02 | 0x20), "modes 0x%02X: DMR and POCSAG expected", st[3]);
    CHECK(st[4] == MODE_IDLE, "state %u", st[4]);
    CHECK(st[5] == 0, "flags 0x%02X", st[5]);
    CHECK((st[6] == 0) && (st[9] == 0) && (st[10] == 0) && (st[11] == 0), "D-Star/YSF/P25/NXDN space given");
    CHECK(st[8] == HOTSPOT_BUFFER_COUNT, "DMR space %u, expected the whole buffer %u", st[8], HOTSPOT_BUFFER_COUNT);
    CHECK(st[12] >= 1, "no POCSAG space");
    CHECK(hs().show == HOTSPOT_SHOW_IDLE, "a status request connects the host: show %d", hs().show);

    send_mode(MODE_DMR);
    step(1);
    expect_ack(__LINE__, SET_MODE);
    run_ms(3);
    wavbuffer_count = 10;
    get_status(st);
    CHECK(st[4] == MODE_DMR, "state %u after SET_MODE DMR", st[4]);
    CHECK(st[8] == HOTSPOT_BUFFER_COUNT - 10, "DMR space %u with 10 frames buffered", st[8]);
    wavbuffer_count = HOTSPOT_BUFFER_COUNT;
    get_status(st);
    CHECK((st[8] == 0) && (st[5] & 0x08), "full transmit buffer: space %u flags 0x%02X", st[8], st[5]);
    wavbuffer_count = 0;
}

// The RF buffer overrun: more received bursts than it holds before the task reads them
static void s_rx_overflow(void)
{
    uint8_t st[16], audio[27];

    start_hotspot();
    connect_host(1);
    rf_audio(0, audio);
    for (unsigned i = 0; i <= HOTSPOT_BUFFER_COUNT; i++) { // one more than it holds: the oldest overwritten
        rf_frame(HOTSPOT_RX_IDLE, 0, TG, SRC, audio, 1);
    }
    get_status(st);
    CHECK(st[5] & 0x04, "%u bursts into %u places: RX overflow not reported (flags 0x%02X)", HOTSPOT_BUFFER_COUNT + 1,
          HOTSPOT_BUFFER_COUNT, st[5]);
}

// SET_CONFIG: TX delay, modem state, colour code checked (NAK 4), the colour code tuned
static void s_config(void)
{
    uint8_t st[16];

    start_hotspot();
    send_config(100, MODE_IDLE, 7);
    step(1);
    expect_ack(__LINE__, SET_CONFIG);
    CHECK((tuned.tx_colour & 0x0F) == 7, "colour code %u tuned", tuned.tx_colour);
    CHECK(hs().colour_code == 7, "colour code %u shown", hs().colour_code);

    send_config(100, MODE_DMR, 1);
    step(1);
    expect_ack(__LINE__, SET_CONFIG);
    get_status(st);
    CHECK(st[4] == MODE_DMR, "SET_CONFIG's state %u", st[4]);
    CHECK(hs().show == HOTSPOT_SHOW_IDLE, "DMR configured: show %d", hs().show);

    send_config(100, MODE_YSF, 1);
    step(1);
    expect_nak(__LINE__, SET_CONFIG, 4);
    send_config(100, MODE_IDLE, 16);
    step(1);
    expect_nak(__LINE__, SET_CONFIG, 4);
    CHECK(hs().colour_code == 1, "a refused colour code kept: %u", hs().colour_code);
    send_config(2550, MODE_IDLE, 1);
    step(1);
    expect_nak(__LINE__, SET_CONFIG, 4);
    uint8_t short_cfg[5] = {0x80, 0x02, 10, 0, 128};

    send_cmd(SET_CONFIG, short_cfg, sizeof(short_cfg));
    step(1);
    expect_nak(__LINE__, SET_CONFIG, 4);
}

// SET_MODE: DMR, POCSAG, CW ID and idle; others NAK 4 (MMDVM setMode())
static void s_mode(void)
{
    uint8_t st[16];

    start_hotspot();
    send_mode(MODE_POCSAG);
    step(1);
    expect_ack(__LINE__, SET_MODE);
    CHECK(hs().pocsag, "POCSAG mode not shown");
    get_status(st);
    CHECK(st[4] == MODE_POCSAG, "state %u", st[4]);
    send_mode(MODE_POCSAG);
    step(1);
    expect_ack(__LINE__, SET_MODE);
    send_mode(MODE_DMR);
    step(1);
    expect_ack(__LINE__, SET_MODE);
    CHECK(!hs().pocsag, "POCSAG still shown");
    send_mode(MODE_CWID);
    step(1);
    expect_ack(__LINE__, SET_MODE);
    send_mode(MODE_YSF);
    step(1);
    expect_nak(__LINE__, SET_MODE, 4);
    get_status(st);
    CHECK(st[4] == MODE_CWID, "a refused mode changed the state to %u", st[4]);
    send_cmd(SET_MODE, NULL, 0);
    step(1);
    expect_nak(__LINE__, SET_MODE, 4);
    send_mode(MODE_IDLE);
    step(1);
    expect_ack(__LINE__, SET_MODE);
}

// SET_FREQ: little endian Hz, the radio's bands, no satellite TX, the RF level as power
static void s_freq(void)
{
    start_hotspot();
    // the channel: the radio's, DMR simplex, not RX only nor VOX, no TOT, 430 MHz until the host sets one
    CHECK(tuned.mode == CODEPLUG_MODE_DMR, "mode %u", tuned.mode);
    CHECK(tuned.libre_dmr_flag1 & 0x04, "not forced DMO");
    CHECK(!(tuned.flag4 & (0x04 | 0x40)) && (tuned.flag4 & 0x01), "flag4 0x%02X", tuned.flag4);
    CHECK(tuned.tot == 0, "TOT %u", tuned.tot);
    CHECK((tuned.rx_freq == 43000000) && (tuned.tx_freq == 43000000), "default %u/%u", tuned.rx_freq, tuned.tx_freq);

    send_freq(439450000, 434650000, 255);
    step(1);
    expect_ack(__LINE__, SET_FREQ);
    CHECK((tuned.rx_freq == 43945000) && (tuned.tx_freq == 43465000), "tuned %u/%u", tuned.rx_freq, tuned.tx_freq);
    CHECK((hs().rx_freq == 43945000) && (hs().tx_freq == 43465000), "shown %u/%u", hs().rx_freq, hs().tx_freq);
    CHECK(hs().power_level == -1, "RF level 255: the settings' power expected, %d", hs().power_level);
    CHECK(tuned.libre_dmr_power == 0, "RF level 255: channel power %u", tuned.libre_dmr_power);

    // the RF level: the radio's levels 0 - 9, rising with it
    int last = -1;

    for (int level = 0; level <= 254; level += 2) {
        send_freq(144950000, 144950000, (uint8_t)level);
        step(1);
        expect_ack(__LINE__, SET_FREQ);
        int p = hs().power_level;

        CHECK((p >= 0) && (p <= 9) && (p >= last), "RF level %d: power %d after %d", level, p, last);
        CHECK(tuned.libre_dmr_power == p + 1, "RF level %d: channel power %u for level %d", level,
              tuned.libre_dmr_power, p);
        last = p;
    }
    CHECK(last >= 8, "RF level 254: power %d, not near the top", last);
    send_freq(144950000, 144950000, 0);
    step(1);
    expect_ack(__LINE__, SET_FREQ);
    CHECK(hs().power_level == 0, "RF level 0: power %d, not the lowest", hs().power_level);

    // a DV-Mega style frame (MMDVMHost: 12 bytes, no RF level): full power
    uint8_t p9[9] = {0};

    le32(p9 + 1, 145500000);
    le32(p9 + 5, 145500000);
    send_cmd(SET_FREQ, p9, sizeof(p9));
    step(1);
    expect_ack(__LINE__, SET_FREQ);
    CHECK(hs().power_level == -1, "no RF level: power %d", hs().power_level);

    // refused: satellite TX, out of the radio's bands, receive only, the settings' band limits, too short
    static const uint32_t bad_tx[] = {145800000, 145900000, 146000000, 435000000, 437000000, 438000000, 120000000};

    for (size_t i = 0; i < sizeof(bad_tx) / sizeof(bad_tx[0]); i++) {
        send_freq(439450000, bad_tx[i], 255);
        step(1);
        expect_nak(__LINE__, SET_FREQ, 4);
    }
    CHECK(hs().tx_freq == 14550000, "a satellite frequency kept: %u", hs().tx_freq);
    send_freq(190000000, 439450000, 255);
    step(1);
    expect_nak(__LINE__, SET_FREQ, 4);
    send_freq(439450000, 530000000, 255);
    step(1);
    expect_nak(__LINE__, SET_FREQ, 4);
    send_freq(145799000, 145799000, 255);
    step(1);
    expect_ack(__LINE__, SET_FREQ);
    tx_check_result = RADIO_TX_OUT_OF_BAND;
    send_freq(439450000, 439450000, 255);
    step(1);
    expect_nak(__LINE__, SET_FREQ, 4);
    tx_check_result = RADIO_TX_OK;
    send_cmd(SET_FREQ, p9, 8);
    step(1);
    expect_nak(__LINE__, SET_FREQ, 4);
}

// SEND_CWID: in idle only (else NAK 5), Morse in FM at 60 ms a unit, then DMR again
static void s_cwid(void)
{
    uint8_t st[16];

    start_hotspot();
    connect_host(1);
    send_cmd(SEND_CWID, (const uint8_t *)"AB", 2);
    step(1);
    expect_nak(__LINE__, SEND_CWID, 5);

    send_mode(MODE_IDLE);
    step(1);
    expect_ack(__LINE__, SET_MODE);
    send_cmd(SEND_CWID, (const uint8_t *)"", 0);
    step(1);
    expect_nak(__LINE__, SEND_CWID, 4);
    send_cmd(SEND_CWID, (const uint8_t *)"##", 2);
    step(1);
    expect_nak(__LINE__, SEND_CWID, 4);
    char longid[40];

    memset(longid, '0', sizeof(longid)); // 22 units each: more than the hotspot's 64 bytes
    send_cmd(SEND_CWID, (const uint8_t *)longid, sizeof(longid));
    step(1);
    expect_nak(__LINE__, SEND_CWID, 4);

    sig_n = 0;
    send_cmd(SEND_CWID, (const uint8_t *)"AB", 2);
    step(1);
    expect_ack(__LINE__, SEND_CWID);
    CHECK(transmitting && plain, "CW ID: not transmitting plain FM");
    CHECK((tuned.mode == CODEPLUG_MODE_FM) && (tuned.rx_tone == CODEPLUG_CSS_NONE) &&
              (tuned.tx_tone == CODEPLUG_CSS_NONE), "CW ID channel: mode %u tones %04X/%04X", tuned.mode,
          tuned.rx_tone, tuned.tx_tone);
    CHECK(hs().show == HOTSPOT_SHOW_CW, "show %d during the CW ID", hs().show);
    get_status(st);
    CHECK(st[5] & 0x01, "CW ID: the TX flag not set (0x%02X)", st[5]);

    uint32_t t0 = now_ms;

    for (int i = 0; (i < 4000) && hs().show == HOTSPOT_SHOW_CW; i++) {
        step(1);
    }
    CHECK(!transmitting && (tuned.mode == CODEPLUG_MODE_DMR), "after the CW ID: tx %d mode %u", transmitting,
          tuned.mode);
    CHECK(hs().show == HOTSPOT_SHOW_IDLE, "show %d after the CW ID", hs().show);

    // the keying: tone on/off edges, in 60 ms units (ITU-R M.1677: dot 1, dash 3, gaps 1 and 3 between letters)
    int on[8], gaps[8], n_on = 0, n_gap = 0;
    uint32_t edge = 0;
    bool tone = false;

    for (int i = 0; i < sig_n; i++) {
        bool t = (sig_log[i].hz == 880);

        if (sig_log[i].hz == 0) {
            break; // the end: the mic back
        }
        if (t != tone) {
            if (edge && (t ? n_gap < 8 : n_on < 8)) {
                int ms = (int)(sig_log[i].t - edge);
                int units = ((ms % 60) <= 2) ? (ms / 60) : -ms; // whole 60 ms units, else the ms (negative)

                if (t) {
                    gaps[n_gap++] = units;
                } else {
                    on[n_on++] = units;
                }
            }
            edge = sig_log[i].t;
            tone = t;
        }
    }
    static const int want_on[6] = {1, 3, 3, 1, 1, 1};  // A .-  B -...
    static const int want_gap[5] = {1, 3, 1, 1, 1};
    bool ok = (n_on == 6) && (n_gap == 5);

    for (int i = 0; ok && i < 6; i++) {
        ok = (on[i] == want_on[i]) && ((i >= 5) || (gaps[i] == want_gap[i]));
    }
    CHECK(ok, "\"AB\" keyed as %d tones %d %d %d %d %d %d, gaps %d %d %d %d %d", n_on, on[0], on[1], on[2], on[3],
          on[4], on[5], gaps[0], gaps[1], gaps[2], gaps[3], gaps[4]);
    CHECK((sig_n > 0) && (sig_log[0].t >= t0 - 1) && (sig_log[0].hz == RADIO_TX_SILENT), "CW ID not starting silent");
    CHECK(now_ms - t0 < 2500, "CW ID of \"AB\" took %u ms", now_ms - t0);
}

// The network's call (DMR_DATA2) to the transmitter: LC, buffered bursts, transmit after the buffering, the end
static void s_net_call(void)
{
    uint8_t b[DMR_BURST_BYTES], lc[9], control, st[16];

    start_hotspot();
    connect_host(1);
    flush_out();

    send_cmd(DMR_DATA1, (const uint8_t *)"\x41", 1);
    step(1);
    expect_nak(__LINE__, DMR_DATA1, 2); // simplex: no slot 1 (MMDVM_HS)

    make_lc(lc, DMR_FLCO_GROUP, TG, SRC);
    lc_burst(b, lc, DMR_MASK_VOICE_LC_HEADER, DMR_DT_VOICE_LC_HEADER, 1);
    b[2] ^= 0x10; // a bit error: the BPTC corrects it
    send_dmr2(DMR_SYNC_DATA_BIT | DMR_DT_VOICE_LC_HEADER, b);
    step(1);
    expect_no_nak(__LINE__, DMR_DATA2);
    CHECK((trxDMRID == SRC) && (trxTalkGroupOrPcId == TG), "the call's IDs %u/%08X", trxDMRID, trxTalkGroupOrPcId);
    CHECK((heard_n == 1) && (heard[0].id == SRC) && (heard[0].tg_or_pc == TG) && (heard[0].ts == timeslot) &&
              (strcmp(heard[0].text, "VE3ABC Ann") == 0), "last heard %d: %u %08X ts %u \"%s\"", heard_n,
          heard[0].id, heard[0].tg_or_pc, heard[0].ts, heard[0].text);
    CHECK(!transmitting, "transmitting on the header alone");

    int16_t first = wavbuffer_write_idx;

    for (int n = 0; n < 12; n++) {
        voice_burst(b, n, lc, 1, &control);
        if (n == 9) {
            b[16] ^= 0x01; // D of the second superframe: an embedded signalling bit error the Hamming code corrects
        }
        send_dmr2(control, b);
        step(60);
        expect_no_nak(__LINE__, DMR_DATA2);
        if (n < 4) {
            CHECK(!transmitting, "transmitting with %d bursts buffered", n + 1);
        }
        if (n == 4) {
            CHECK(transmitting && (transmit_on_calls == 1), "not transmitting with 5 bursts buffered");
        }
    }
    CHECK(wavbuffer_count == 12, "%d bursts buffered of 12", wavbuffer_count);
    for (int n = 0; n < 12; n++) {
        const volatile uint8_t *e = audioAndHotspotDataBuffer.hotspotBuffer[(first + n) % HOTSPOT_BUFFER_COUNT];
        uint8_t want[27], got[27], lc_got[9];

        voice_burst(b, n, lc, 1, &control);
        audio_of_burst(b, want);
        for (int i = 0; i < 27; i++) {
            got[i] = e[LC_DATA_LENGTH + i];
        }
        for (int i = 0; i < 9; i++) {
            lc_got[i] = e[i];
        }
        CHECK(memcmp(got, want, 27) == 0, "burst %d: its AMBE frames not buffered as received", n);
        CHECK(memcmp(lc_got, lc, 9) == 0, "burst %d: LC %02X %02X %02X %02X.. buffered", n, lc_got[0], lc_got[1],
              lc_got[2], lc_got[3]);
    }
    CHECK(heard_n >= 2, "the embedded LC doesn't refresh the last heard");
    CHECK((hs().show == HOTSPOT_SHOW_TX) && (hs().source == SRC) && (hs().destination == TG) && !hs().private_call,
          "TX shown as %d %u -> %u private %d", hs().show, hs().source, hs().destination, hs().private_call);
    get_status(st);
    CHECK((st[5] & 0x01) && (st[8] == HOTSPOT_BUFFER_COUNT - 12), "status while transmitting: flags 0x%02X space %u",
          st[5], st[8]);

    // the engine sends them; the terminator; a short network gap doesn't unkey, the end does
    wavbuffer_count = 0;
    wavbuffer_read_idx = wavbuffer_write_idx;
    lc_burst(b, lc, DMR_MASK_TERMINATOR_LC, DMR_DT_TERMINATOR_LC, 1);
    send_dmr2(DMR_SYNC_DATA_BIT | DMR_DT_TERMINATOR_LC, b);
    step(1);
    expect_no_nak(__LINE__, DMR_DATA2);
    CHECK(wavbuffer_count == 0, "the terminator buffered as audio");
    run_ms(200);
    CHECK(transmitting, "unkeyed 200 ms after the last burst");
    for (int i = 0; (i < 3000) && transmitting; i++) {
        step(1);
    }
    CHECK(!transmitting, "still transmitting 3 s after the call");
    CHECK(hs().show == HOTSPOT_SHOW_IDLE, "show %d after the call", hs().show);

    // a private call; MMDVMHost's idle mode ends a transmission at once
    make_lc(lc, DMR_FLCO_UNIT, 3021999, SRC);
    lc_burst(b, lc, DMR_MASK_VOICE_LC_HEADER, DMR_DT_VOICE_LC_HEADER, 1);
    send_dmr2(DMR_SYNC_DATA_BIT | DMR_DT_VOICE_LC_HEADER, b);
    step(1);
    CHECK(trxTalkGroupOrPcId == ((3u << 24) | 3021999), "private call: TG/PC %08X", trxTalkGroupOrPcId);
    for (int n = 0; n < 6; n++) {
        voice_burst(b, n, lc, 1, &control);
        send_dmr2(control, b);
        step(60);
    }
    CHECK(transmitting && hs().private_call && (hs().destination == 3021999), "private call: tx %d shown %d %u",
          transmitting, hs().private_call, hs().destination);
    flush_out();
    send_mode(MODE_IDLE);
    step(1);
    expect_ack(__LINE__, SET_MODE);
    run_ms(3);
    CHECK(!transmitting, "still transmitting after MMDVMHost's idle");
}

// A header alone and no bursts: the hotspot goes back to receiving without keying
static void s_net_no_audio(void)
{
    uint8_t b[DMR_BURST_BYTES], lc[9], f[256], audio[27];

    start_hotspot();
    connect_host(1);
    make_lc(lc, DMR_FLCO_GROUP, TG, SRC);
    lc_burst(b, lc, DMR_MASK_VOICE_LC_HEADER, DMR_DT_VOICE_LC_HEADER, 1);
    send_dmr2(DMR_SYNC_DATA_BIT | DMR_DT_VOICE_LC_HEADER, b);
    step(1);
    run_ms(1500);
    CHECK(transmit_on_calls == 0, "keyed for a header alone");
    flush_out();
    rf_audio(0, audio);
    rf_frame(HOTSPOT_RX_START, DMR_FLCO_GROUP, TG, 3020001, audio, 0);
    run_ms(2);
    CHECK((next_frame(f) == 39) && (f[3] == (DMR_SYNC_DATA_BIT | DMR_DT_VOICE_LC_HEADER)),
          "not receiving after the network header timed out");

    // BlueDV: a call on an idle modem puts it in DMR
    settings.hotspot_type = 2;
    send_mode(MODE_IDLE);
    step(1);
    expect_ack(__LINE__, SET_MODE);
    send_dmr2(DMR_SYNC_DATA_BIT | DMR_DT_VOICE_LC_HEADER, b);
    step(1);
    expect_no_nak(__LINE__, DMR_DATA2);
    uint8_t st[16];

    get_status(st);
    CHECK(st[4] == MODE_DMR, "BlueDV call on an idle modem: state %u", st[4]);
}

// MMDVM (DMRDMOTX::writeData()): a DMR frame is the control byte and 33 bytes, else NAK 4
static void s_net_short(void)
{
    uint8_t b[DMR_BURST_BYTES], lc[9];

    start_hotspot();
    connect_host(1);
    make_lc(lc, DMR_FLCO_GROUP, TG, SRC);
    lc_burst(b, lc, DMR_MASK_VOICE_LC_HEADER, DMR_DT_VOICE_LC_HEADER, 1);
    send_dmr2(DMR_SYNC_DATA_BIT | DMR_DT_VOICE_LC_HEADER, b); // a whole header first: its bytes stay behind
    step(1);
    flush_out();
    trxDMRID = OWN_DMR_ID;
    trxTalkGroupOrPcId = 9;
    uint8_t part[11] = {DMR_SYNC_DATA_BIT | DMR_DT_VOICE_LC_HEADER};

    memcpy(part + 1, b, 10);
    for (int i = 0; i < 8; i++) { // through each of the 8 frame slots, so one holds the old header's tail
        send_cmd(DMR_DATA2, part, sizeof(part));
        step(1);
        expect_nak(__LINE__, DMR_DATA2, 4);
    }
    CHECK(trxDMRID == OWN_DMR_ID, "a 14 byte DMR frame taken as a call from %u", trxDMRID);
}

// The callsign of MMDVMHost's QSO info as the network call's talker alias (two blocks, ETSI TS 102 361-2 7.2.18)
static void net_call_with_qso(const char *src20)
{
    uint8_t b[DMR_BURST_BYTES], lc[9], control, q[44] = {0};

    start_hotspot();
    connect_host(1);
    make_lc(lc, DMR_FLCO_GROUP, TG, SRC);
    lc_burst(b, lc, DMR_MASK_VOICE_LC_HEADER, DMR_DT_VOICE_LC_HEADER, 1);
    send_dmr2(DMR_SYNC_DATA_BIT | DMR_DT_VOICE_LC_HEADER, b);
    step(1);
    flush_out();
    // MMDVMHost writeDMRInfo(): 47 bytes, [3] DMR, [4] slot, [5] source %20.20s, [25] G, [26] destination, [46] type
    q[0] = MODE_DMR;
    q[1] = 2;
    memcpy(q + 2, src20, 20);
    q[22] = 'G';
    memcpy(q + 23, "                TG91", 20);
    q[43] = 'N';
    send_cmd(QSO_INFO, q, sizeof(q));
    step(1);
    expect_ack(__LINE__, QSO_INFO);

    int16_t first = wavbuffer_write_idx;

    for (int n = 0; n < 42; n++) {
        voice_burst(b, n, lc, 1, &control);
        send_dmr2(control, b);
        step(60);
        if (wavbuffer_count > 40) {
            wavbuffer_count = 0; // the engine sent them
        }
    }
    static const uint8_t ta_header[9] = {0x04, 0x00, (1 << 6) | (6 << 1), 'N', '0', 'C', 'A', 'L', 'L'};
    static const uint8_t ta_block1[9] = {0x05, 0, 0, 0, 0, 0, 0, 0, 0};
    bool header = false, block1 = false;

    for (int n = 0; n < 42; n++) {
        const volatile uint8_t *e = audioAndHotspotDataBuffer.hotspotBuffer[(first + n) % HOTSPOT_BUFFER_COUNT];
        uint8_t got[9];

        for (int i = 0; i < 9; i++) {
            got[i] = e[i];
        }
        header |= (memcmp(got, ta_header, 9) == 0);
        block1 |= (memcmp(got, ta_block1, 9) == 0);
    }
    CHECK(header && block1, "callsign talker alias \"N0CALL\" not sent: header %d block 1 %d", header, block1);
}

static void s_qso_ta(void)
{
    net_call_with_qso("N0CALL              ");
}

static void s_qso_ta_mmdvmhost(void)
{
    net_call_with_qso("              N0CALL"); // MMDVMHost: sprintf("%20.20s")
}

// QSO info: the IP of the CAST display driver, other modes ignored, a DMR one of the wrong length NAK 5
static void s_qso_info(void)
{
    start_hotspot();
    connect_host(1);
    const char ip[] = "\xFA" "eth0:192.168.1.10";

    send_cmd(QSO_INFO, (const uint8_t *)ip, strlen(ip));
    step(1);
    expect_ack(__LINE__, QSO_INFO);
    CHECK(strcmp(hs().ip, "192.168.1.10") == 0, "IP shown \"%s\"", hs().ip);
    const char ip2[] = "\xFA" "10.0.0.2";

    send_cmd(QSO_INFO, (const uint8_t *)ip2, strlen(ip2));
    step(1);
    expect_ack(__LINE__, QSO_INFO);
    CHECK(strcmp(hs().ip, "10.0.0.2") == 0, "IP shown \"%s\"", hs().ip);

    uint8_t q[44] = {MODE_DMR, 2};

    send_cmd(QSO_INFO, q, 20);
    step(1);
    expect_nak(__LINE__, QSO_INFO, 5);
    q[0] = MODE_YSF;
    send_cmd(QSO_INFO, q, sizeof(q));
    step(1);
    expect_ack(__LINE__, QSO_INFO);
    send_cmd(QSO_INFO, q, 0);
    step(1);
    expect_ack(__LINE__, QSO_INFO);
    // digits only (an ID, no callsign): no talker alias; empty: none
    q[0] = MODE_DMR;
    memcpy(q + 2, "             2345678", 20);
    send_cmd(QSO_INFO, q, sizeof(q));
    step(1);
    expect_ack(__LINE__, QSO_INFO);
    memcpy(q + 2, "                    ", 20);
    send_cmd(QSO_INFO, q, sizeof(q));
    step(1);
    expect_ack(__LINE__, QSO_INFO);
    // POCSAG: acknowledged
    uint8_t pq[60] = {MODE_POCSAG};

    send_cmd(QSO_INFO, pq, sizeof(pq));
    step(1);
    expect_no_nak(__LINE__, QSO_INFO);
    flush_out();
}

// The radio's received call to the host: DMR_DATA2 header, bursts A - F, terminator (MMDVMHost DMRSlot::writeModem)
static void rf_call(uint8_t flco, uint32_t dst)
{
    uint8_t f[256], audio[27], lc[12], cc, dt, want_lc[9];
    dmr_lc_t p;
    dmr_emb_lc e;

    start_hotspot();
    connect_host(1);
    flush_out();
    make_lc(want_lc, flco, dst, SRC);
    rf_audio(0, audio);
    rf_frame(HOTSPOT_RX_START, flco, dst, SRC, audio, 0);
    step(1);
    int n = next_frame(f);

    CHECK((n == 39) && (f[2] == DMR_DATA2) && (f[3] == (DMR_SYNC_DATA_BIT | DMR_DT_VOICE_LC_HEADER)),
          "header: %d bytes cmd 0x%02X control 0x%02X", n, f[2], f[3]);
    CHECK((f[37] == 0) && (f[38] == rssi_raw), "header RSSI %02X %02X", f[37], f[38]);
    CHECK(dmr_sync_kind(dmr_burst_middle(f + 4), 0) == DMR_SYNC_MS_DATA, "header: not MS sourced data sync");
    CHECK(dmr_slot_type(f + 4, &cc, &dt) && (dt == DMR_DT_VOICE_LC_HEADER), "header slot type: data type %u", dt);
    CHECK(dmr_bptc196(f + 4, lc) && dmr_full_lc_check(lc, DMR_MASK_VOICE_LC_HEADER), "header: LC doesn't decode");
    dmr_lc_parse(lc, &p);
    CHECK((p.flco == flco) && (p.dst == dst) && (p.src == SRC), "header LC %u %u -> %u", p.flco, p.src, p.dst);
    CHECK((hs().show == HOTSPOT_SHOW_RX) && (hs().source == SRC) && (hs().destination == dst) &&
              (hs().private_call == (flco == DMR_FLCO_UNIT)), "RX shown %d %u -> %u", hs().show, hs().source,
          hs().destination);

    dmr_emb_lc_reset(&e);
    bool emb_ok = false;

    for (int i = 0; i < 6; i++) {
        uint8_t v[3][DMR_AMBE_BYTES];

        rf_audio(i + 1, audio);
        rf_frame(HOTSPOT_RX_AUDIO_FRAME, flco, dst, SRC, audio, (uint8_t)(i + 1));
        step(60);
        n = next_frame(f);
        CHECK((n == 39) && (f[2] == DMR_DATA2), "burst %c: %d bytes cmd 0x%02X", 'A' + i, n, f[2]);
        dmr_voice_frames(f + 4, v);
        CHECK(memcmp(v, audio, 27) == 0, "burst %c: AMBE frames changed", 'A' + i);
        CHECK(f[38] == rssi_raw, "burst %c: RSSI %02X", 'A' + i, f[38]);
        if (i == 0) {
            CHECK(f[3] == DMR_SYNC_AUDIO_BIT, "burst A control 0x%02X", f[3]);
            CHECK(dmr_sync_kind(dmr_burst_middle(f + 4), 0) == DMR_SYNC_MS_VOICE, "burst A: no MS voice sync");
        } else {
            static const uint8_t LCSS[6] = {0, DMR_LCSS_FIRST, DMR_LCSS_CONT, DMR_LCSS_CONT, DMR_LCSS_LAST,
                                            DMR_LCSS_SINGLE};
            uint8_t ecc, pi, lcss, frag[4], got[9];

            CHECK(f[3] == i, "burst %c control 0x%02X", 'A' + i, f[3]);
            CHECK(dmr_emb(f + 4, &ecc, &pi, &lcss) && (lcss == LCSS[i]), "burst %c: EMB LCSS %u", 'A' + i, lcss);
            dmr_embedded(f + 4, frag);
            if ((i <= 4) && dmr_emb_lc_add(&e, lcss, frag, got)) {
                emb_ok = (memcmp(got, want_lc, 9) == 0);
            }
        }
    }
    CHECK(emb_ok, "the embedded LC of B - E doesn't give the call's LC");

    rf_frame(HOTSPOT_RX_STOP, flco, dst, SRC, NULL, 0);
    step(1);
    n = next_frame(f);
    CHECK((n == 39) && (f[3] == (DMR_SYNC_DATA_BIT | DMR_DT_TERMINATOR_LC)), "terminator: %d bytes control 0x%02X",
          n, f[3]);
    CHECK(dmr_slot_type(f + 4, &cc, &dt) && (dt == DMR_DT_TERMINATOR_LC), "terminator slot type: data type %u", dt);
    CHECK(dmr_bptc196(f + 4, lc) && dmr_full_lc_check(lc, DMR_MASK_TERMINATOR_LC), "terminator: LC doesn't decode");
    dmr_lc_parse(lc, &p);
    CHECK((p.dst == dst) && (p.src == SRC), "terminator LC %u -> %u", p.src, p.dst);
    CHECK(p.flco == flco, "terminator LC FLCO %u, the call's is %u", p.flco, flco);
    CHECK(hs().show == HOTSPOT_SHOW_IDLE, "show %d after the call", hs().show);
    run_ms(500);
    expect_none(__LINE__);
}

static void s_rf_call(void)
{
    rf_call(DMR_FLCO_GROUP, TG);
}

static void s_rf_private(void)
{
    rf_call(DMR_FLCO_UNIT, 3021999);
}

// A call joined late: bursts without the header, the header made from their LC; then lost: DMR_LOST2
static void s_rf_late_lost(void)
{
    uint8_t f[256], audio[27], lc[12];
    dmr_lc_t p;

    start_hotspot();
    connect_host(1);
    flush_out();
    rf_audio(3, audio);
    rf_frame(HOTSPOT_RX_AUDIO_FRAME, DMR_FLCO_GROUP, TG, SRC, audio, 4);
    step(1);
    int n = next_frame(f);

    CHECK((n == 39) && (f[3] == (DMR_SYNC_DATA_BIT | DMR_DT_VOICE_LC_HEADER)), "late: no header (control 0x%02X)",
          f[3]);
    CHECK(dmr_bptc196(f + 4, lc) && dmr_full_lc_check(lc, DMR_MASK_VOICE_LC_HEADER), "late header doesn't decode");
    dmr_lc_parse(lc, &p);
    CHECK((p.src == SRC) && (p.dst == TG), "late header %u -> %u", p.src, p.dst);
    CHECK(hs().show == HOTSPOT_SHOW_RX, "late: show %d", hs().show);
    rf_frame(HOTSPOT_RX_AUDIO_FRAME, DMR_FLCO_GROUP, TG, SRC, audio, 5);
    step(1);
    n = next_frame(f);
    CHECK((n == 39) && (f[3] == 4), "late: burst E control 0x%02X", f[3]);

    run_ms(250);
    expect_none(__LINE__);
    run_ms(100);
    n = next_frame(f);
    CHECK((n == 3) && (f[2] == DMR_LOST2), "no DMR_LOST2 300 ms after the last burst (%d bytes 0x%02X)", n, f[2]);
    CHECK(hs().show == HOTSPOT_SHOW_IDLE, "lost: show %d", hs().show);
    run_ms(500);
    expect_none(__LINE__);

    // an unknown command from the engine is skipped
    rf_frame(9, DMR_FLCO_GROUP, TG, SRC, audio, 1);
    step(1);
    expect_none(__LINE__);

    // IDs 0: not a call to forward; POCSAG mode: received bursts dropped
    rf_frame(HOTSPOT_RX_START, DMR_FLCO_GROUP, TG, 0, audio, 0);
    rf_frame(HOTSPOT_RX_AUDIO_FRAME, DMR_FLCO_GROUP, 0, SRC, audio, 1);
    run_ms(5);
    expect_none(__LINE__);
    send_mode(MODE_POCSAG);
    step(1);
    expect_ack(__LINE__, SET_MODE);
    rf_frame(HOTSPOT_RX_START, DMR_FLCO_GROUP, TG, SRC, audio, 0);
    rf_frame(HOTSPOT_RX_AUDIO_FRAME, DMR_FLCO_GROUP, TG, SRC, audio, 1);
    run_ms(5);
    expect_none(__LINE__);
}

// The other commands: duplex only and disabled modes as MMDVM answers them
static void s_commands(void)
{
    start_hotspot();
    connect_host(1);
    flush_out();
    uint8_t one = 1;

    send_cmd(DMR_START, &one, 1);
    step(1);
    expect_no_nak(__LINE__, DMR_START);
    send_cmd(DMR_ABORT, &one, 1);
    step(1);
    expect_no_nak(__LINE__, DMR_ABORT);
    uint8_t slc[9] = {0};

    send_cmd(DMR_SHORTLC, slc, sizeof(slc));
    step(1);
    expect_no_nak(__LINE__, DMR_SHORTLC);
    send_cmd(TRANSPARENT, slc, 4);
    step(1);
    expect_none(__LINE__);
    static const uint8_t disabled[] = {DSTAR_HEADER, YSF_DATA, P25_HDR, NXDN_DATA, CAL_DATA};

    for (size_t i = 0; i < sizeof(disabled); i++) {
        send_cmd(disabled[i], slc, 4);
        step(1);
        expect_nak(__LINE__, disabled[i], 2);
    }
    send_cmd(0x55, NULL, 0);
    step(1);
    expect_nak(__LINE__, 0x55, 1);
    // POCSAG data: refused in DMR (MMDVM: idle or POCSAG only), taken otherwise
    send_cmd(POCSAG_DATA, slc, 4);
    step(1);
    expect_nak(__LINE__, POCSAG_DATA, 2);
    send_mode(MODE_POCSAG);
    step(1);
    expect_ack(__LINE__, SET_MODE);
    send_cmd(POCSAG_DATA, slc, 4);
    step(1);
    expect_no_nak(__LINE__, POCSAG_DATA);
    expect_none(__LINE__);
}

// Garbage on the cable: the next good frame is answered
static void s_garbage(void)
{
    uint8_t f[256];

    start_hotspot();
    for (int i = 0; i < 64; i++) {
        uint8_t c = (uint8_t)(0x13 * i + 1);

        if (c != FRAME_START) {
            CHECK(!hotspot_rx_byte(c, true), "garbage byte 0x%02X taken", c);
        }
    }
    CHECK(hotspot_rx_byte(FRAME_START, true) && hotspot_rx_byte(1, true), "E0 01 not taken");
    CHECK(!hotspot_rx_byte(0x42, true), "after E0 01: a byte taken");
    CHECK(hotspot_rx_byte(FRAME_START, true) && hotspot_rx_byte(20, true) && hotspot_rx_byte(0x01, true),
          "a frame start not taken");
    now_ms += 200;
    send_cmd(GET_VERSION, NULL, 0);
    step(1);
    CHECK((next_frame(f) > 4) && (f[2] == GET_VERSION), "no version reply after garbage");
    expect_none(__LINE__);
    // CPS bytes while it runs are the cable link's
    CHECK(!hotspot_rx_byte(FRAME_START, false), "a CPS request's byte taken while running");
}

// MMDVMHost silent for 20 s ends the hotspot (not BlueDV); the radio as it was
static void s_timeout(void)
{
    start_hotspot();
    CHECK((settings.dmr_destination_filter == 0) && (settings.dmr_cc_ts_filter == 3), "filters not overridden");
    // never a host frame
    step(19900);
    CHECK(hotspot_active(), "ended before 20 s without a host");
    step(200);
    CHECK(!hotspot_active() && !hotspot_wanted(), "not ended 20 s without a host");
    CHECK((settings.dmr_destination_filter == 2) && (settings.dmr_cc_ts_filter == 0), "filters %u/%u not restored",
          settings.dmr_destination_filter, settings.dmr_cc_ts_filter);
    CHECK(settingsUsbMode == USB_MODE_CPS, "the cable not back to the CPS");
    CHECK((trxDMRID == OWN_DMR_ID) && (trxTalkGroupOrPcId == 9), "IDs %u/%08X not restored", trxDMRID,
          trxTalkGroupOrPcId);
    CHECK(!transmitting, "transmitting after the end");

    // connected, then silent
    hotspot_start();
    step(1);
    connect_host(1);
    step(15000);
    send_cmd(GET_STATUS, NULL, 0);
    step(1);
    flush_out();
    step(19000);
    CHECK(hotspot_active(), "ended 19 s after the last status request");
    int posts = ui_posts;

    step(1500);
    CHECK(!hotspot_active(), "not ended 20 s after the last host frame");
    CHECK(ui_posts > posts, "the end not told to the UI");
    CHECK(hs().show == HOTSPOT_SHOW_IDLE || hs().show == HOTSPOT_SHOW_WAITING, "show %d", hs().show);

    // BlueDV: no time out; the right key ends it
    settings.hotspot_type = 2;
    radio_has_channel = false;
    hotspot_start();
    step(1);
    hotspot_start(); // twice: no change
    connect_host(1);
    step(60000);
    CHECK(hotspot_active() && hs().bluedv, "BlueDV ended by silence");
    hotspot_stop();
    step(1);
    CHECK(!hotspot_active(), "hotspot_stop() didn't end it");
}

// One network header (any DMR_DATA2 frame): its BPTC decoding must stay inside its buffers (seen with ASan only)
static void s_bptc_bounds(void)
{
    uint8_t b[DMR_BURST_BYTES], lc[9];

    start_hotspot();
    connect_host(1);
    make_lc(lc, DMR_FLCO_GROUP, TG, SRC);
    lc_burst(b, lc, DMR_MASK_VOICE_LC_HEADER, DMR_DT_VOICE_LC_HEADER, 1);
    send_dmr2(DMR_SYNC_DATA_BIT | DMR_DT_VOICE_LC_HEADER, b);
    step(1);
    expect_no_nak(__LINE__, DMR_DATA2);
    CHECK(trxDMRID == SRC, "header not decoded");
}

// One voice burst's embedded signalling (any network voice frame B - E): 5 octets into its bit array must stay inside
// it (seen with ASan only)
bool hotspot_test_emb_add(const uint8_t *burst, uint8_t lcss);
static void s_emb_bounds(void)
{
    uint8_t b[DMR_BURST_BYTES];

    memset(b, 0x55, sizeof(b));
    hotspot_test_emb_add(b, 1);
}

typedef struct {
    const char *name;
    void (*fn)(void);
} scenario_t;

static const scenario_t SCENARIOS[] = {
    {"framing", s_framing},       {"version", s_version},         {"status", s_status},
    {"rx_overflow", s_rx_overflow}, {"config", s_config},         {"mode", s_mode},
    {"freq", s_freq},             {"cwid", s_cwid},               {"net_call", s_net_call},
    {"net_no_audio", s_net_no_audio}, {"net_short", s_net_short}, {"qso_ta", s_qso_ta},
    {"qso_ta_mmdvmhost", s_qso_ta_mmdvmhost}, {"qso_info", s_qso_info}, {"rf_call", s_rf_call},
    {"rf_private", s_rf_private}, {"rf_late_lost", s_rf_late_lost}, {"commands", s_commands},
    {"garbage", s_garbage},       {"timeout", s_timeout},       {"bptc_bounds", s_bptc_bounds}, {"emb_bounds", s_emb_bounds},
};

int main(int argc, char **argv)
{
    setvbuf(stdout, NULL, _IONBF, 0); // each FAIL line out before a sanitizer stops it (_IOLBF: buffered on Windows)
    if (argc < 2) {
        printf("usage: hotspot_test <scenario>\n");
        return 2;
    }
    for (size_t i = 0; i < sizeof(SCENARIOS) / sizeof(SCENARIOS[0]); i++) {
        if (strcmp(argv[1], SCENARIOS[i].name) == 0) {
            reset_all();
            SCENARIOS[i].fn();
            printf("END %d\n", failures);
            return failures ? 1 : 0;
        }
    }
    printf("unknown scenario %s\n", argv[1]);
    return 2;
}
