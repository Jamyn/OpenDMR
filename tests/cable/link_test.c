// Cable link request framing (src/services/cable_link.c, #323): bytes fed to the UART handler with a clock under the
// test's control, the task's wake ups stood in for by a cable_link_handle_pending() each millisecond. The flash, radio,
// screens and debug commands are fakes; what the radio answered and what it did is checked.
#include <setjmp.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "FreeRTOS.h"
#include "task.h"
#include "uart.h"
#include "cable_link.h"
#include "codeplug.h"
#include "flash.h"
#include "language.h"
#include "font_cjk.h"
#include "debug_log.h"
#include "flash_window.h"

static uint32_t now_ms = 1000;
static uart_rx_handler_t rx;
static uint8_t replies[8192];
static uint32_t replied;
static uint8_t *flash; // the window the CPS reads and writes ('R' 1, 'X'): tests/lib/c/flash_window.c's
static uint8_t written[4096];
static uint32_t written_at; // the raw address of the last sector written
static int raw_reads, writes, debug_calls, datetimes, saves, closes, rescans, id_inits, restarts, updates;
static uint32_t datetime_value;
static bool secured, transmitting;
static uint32_t divisors[8], divisor_ms[8], divisor_changes;
static uint32_t reply_ms; // when the last reply went out
static uint32_t divisor_now = 46; // the UART's divisor (115200 baud at start)
static uint32_t reply_divisor;    // the one the last reply went out at
static uint32_t delay_ticks;      // vTaskDelay()s' ticks, in all
static char events[256];  // what the update did, in order

static void event(const char *what)
{
    strncat(events, what, sizeof(events) - strlen(events) - 1);
}

// The raw flash outside the window (the language slots, font files, debug area): a pattern of the address
static uint8_t raw_byte(uint32_t address)
{
    return (uint8_t)(address ^ (address >> 8) ^ (address >> 16) ^ 0x5C);
}

// The link task itself (cable_link_task()): its waits are where the clock moves; it stops at the end of the time
// given (run_task()) or when it restarts the radio or starts an update, neither of which returns on the radio
static TaskFunction_t task_fn;
static jmp_buf task_out;
static bool task_running;
static uint32_t task_until;

static void task_wait(TickType_t ticks)
{
    if (!task_running) {
        return;
    }
    if ((ticks == portMAX_DELAY) || ((now_ms + ticks) >= task_until)) {
        now_ms = task_until;
        longjmp(task_out, 1);
    }
    now_ms += ticks;
}

static void run_task(uint32_t ms)
{
    task_until = now_ms + ms;
    task_running = true;
    if (setjmp(task_out) == 0) {
        task_fn(NULL);
    }
    task_running = false;
}

// The stall monitor (systime.c): cable_link_handle_pending(true) from the 1 ms interrupt, once, when the countdown
// reaches 0 at one of the calls the link makes below
static int reenter_countdown = -1;

static void maybe_reenter(void)
{
    if ((reenter_countdown >= 0) && (reenter_countdown-- == 0)) {
        cable_link_handle_pending(true);
    }
}

// The fakes cable_link.c links against
void systime_mark_restart(void) {}
uint32_t systime_get_ms(void)
{
    maybe_reenter();
    return now_ms;
}
TickType_t xTaskGetTickCountFromISR(void)
{
    maybe_reenter();
    return now_ms;
}
volatile uint32_t xPortSwitchRequired;
TaskHandle_t xTaskCreateStatic(TaskFunction_t code, const char *const name, const configSTACK_DEPTH_TYPE depth,
                               void *const parameters, UBaseType_t priority, StackType_t *const stack,
                               StaticTask_t *const tcb)
{
    task_fn = code;
    return NULL; // no wake ups from the UART: the test calls cable_link_handle_pending() or runs the task itself
}
uint32_t ulTaskGenericNotifyTake(UBaseType_t index, BaseType_t clear, TickType_t ticks)
{
    task_wait(ticks);
    return 0;
}
void vTaskGenericNotifyGiveFromISR(TaskHandle_t task, UBaseType_t index, BaseType_t *woken) {}
void vTaskDelay(const TickType_t ticks)
{
    event("delay;");
    delay_ticks += ticks;
    task_wait(ticks);
}
void uart0_init(uint32_t baud, uart_rx_handler_t handler) { rx = handler; }
uint32_t uart0_divisor(uint32_t baud) { return ((84000000 / 16) + (baud / 2)) / baud; } // uart.c's, rounded
void uart0_set_divisor(uint32_t divisor)
{
    divisor_now = divisor;
    if (divisor_changes < 8) {
        divisors[divisor_changes] = divisor;
        divisor_ms[divisor_changes] = now_ms;
    }
    divisor_changes++;
}
void uart0_write(const uint8_t *data, uint32_t length)
{
    maybe_reenter();
    memcpy(&replies[replied], data, length);
    replied += length;
    reply_ms = now_ms;
    reply_divisor = divisor_now;
    event("reply;");
}
bool hotspot_rx_byte(uint8_t c, bool frame_start) { return false; }
bool flash_read_raw(uint32_t address, uint8_t *data, uint32_t length)
{
    raw_reads++;
    if ((length == 0) || (address >= FLASH_SIZE) || (length > (FLASH_SIZE - address))) {
        return false; // flash.c's limits
    }
    for (uint32_t i = 0; i < length; i++) {
        data[i] = raw_byte(address + i);
    }
    return true;
}
bool flash_write_sector_raw(uint32_t address, const uint8_t *data)
{
    if (((address % FLASH_SECTOR_SIZE) != 0) || (address >= FLASH_SIZE)) {
        return false; // flash.c's limits
    }
    memcpy(written, data, sizeof(written));
    written_at = address;
    writes++;
    return true;
}
uint32_t flash_part_id(void) { return 0x4018; }
bool security_secured(void) { return secured; }
void security_keep_block(uint32_t sector_address, uint8_t *sector) {}
void extra_options_keep_block(uint32_t sector_address, uint8_t *sector) {}
void freq_cal_keep_block(uint32_t sector_address, uint8_t *sector) {}
void dmr_ids_init(void) { id_inits++; }
void cps_screen_transfer(int area, uint32_t address, uint32_t bytes, bool writing) {}
void cps_screen_close(void) { closes++; }
void language_rescan_ask(void) { rescans++; }
bool settings_save_if_changed(void)
{
    event("save;");
    saves++;
    return false;
}
bool datetime_set(uint32_t utc_seconds)
{
    datetimes++;
    datetime_value = utc_seconds;
    return true;
}
void watchdog_reset(void)
{
    restarts++;
    if (task_running) {
        longjmp(task_out, 1); // the radio restarts: the task goes no further
    }
    abort();
}
bool radio_is_transmitting(void) { return transmitting; }
volatile bool trxTransmissionEnabled;
uint32_t serial_update_area(void) { return 0x44400; } // tools/debug/fw_update.py UPDATER_AREA
uint32_t serial_update_area_size(void) { return 0x1B000; }
void serial_update_run(void)
{
    event("update;");
    updates++;
    if (task_running) {
        longjmp(task_out, 1);
    }
    abort();
}
void radio_set_channel(const codeplug_channel_t *channel) { event(channel ? "channel;" : "off;"); }
void panel_bus_take(void) { event("panel;"); }
// The command line (app/cli.c) as main.c hooks it: 'D' 't', two length octets, the line; the request recorded
static uint8_t debug_seen[32];
static uint32_t fake_cli(volatile uint8_t *request, volatile uint8_t *reply, uint32_t reply_size)
{
    (void)reply_size;
    maybe_reenter();
    debug_calls++;
    for (uint32_t i = 0; i < sizeof(debug_seen); i++) {
        debug_seen[i] = request[i];
    }
    reply[0] = 'D';
    reply[1] = 't';
    return 2;
}
static const uint8_t DT[] = {'D', 't', 0, 1, 'q'}; // a whole command line of one octet (its length in its header)

static int failures;
static bool dump = true; // --no-dump: the FAIL lines only (tests/lib/testlib/known_fault.py)

static void expect(bool ok, const char *what)
{
    if (!ok) {
        printf("FAIL %s\n", what);
        failures++;
    }
}

// ms milliseconds pass, the link task looking at the request each one
static void pass(uint32_t ms)
{
    for (uint32_t i = 0; i < ms; i++) {
        now_ms++;
        cable_link_handle_pending(false);
    }
}

static void send(const uint8_t *data, uint32_t length)
{
    for (uint32_t i = 0; i < length; i++) {
        rx(data[i]);
    }
    cable_link_handle_pending(false);
}

// The reply that came for one request (after up to ms of silence), the replies cleared for the next
static bool answered(const char *want, uint32_t length, uint32_t ms)
{
    pass(ms);
    bool ok = (replied == length) && (memcmp(replies, want, length) == 0);

    if (!ok) {
        printf("  reply of %u octets:", (unsigned)replied);
        for (uint32_t i = 0; (i < replied) && (i < 12); i++) {
            printf(" %02x", replies[i]);
        }
        printf("\n");
    }
    replied = 0;
    return ok;
}

static void x1(uint32_t sector)
{
    uint8_t r[] = {'X', 1, sector >> 16, sector >> 8, sector};

    send(r, sizeof(r));
    expect(answered("X\1", 2, 300), "X 1 answered");
}

static void x2(uint32_t address, uint8_t fill, uint16_t length)
{
    uint8_t r[8 + 1024] = {'X', 2, address >> 24, address >> 16, address >> 8, address, length >> 8, length};

    memset(&r[8], fill, length);
    send(r, 8 + length);
    expect(answered("X\2", 2, 300), "X 2 answered");
}

static void x3(void)
{
    send((const uint8_t *)"X\3", 2);
    expect(answered("X\3", 2, 300), "X 3 answered");
}

static bool all(const uint8_t *p, uint8_t value, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++) {
        if (p[i] != value) {
            return false;
        }
    }
    return true;
}

// zlib's CRC-32, bit by bit: what the CPS checks a written sector with ('D' 'K'), apart from crc.c's table
static uint32_t crc32_bits(const uint8_t *p, uint32_t n)
{
    uint32_t crc = 0xFFFFFFFF;

    for (uint32_t i = 0; i < n; i++) {
        crc ^= p[i];
        for (int b = 0; b < 8; b++) {
            crc = (crc >> 1) ^ ((crc & 1) ? 0xEDB88320 : 0);
        }
    }
    return ~crc;
}

static uint32_t be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

// 'R' area address length: the reply's length, or 0 for a refusal ('-'); the data left at replies[3]
static uint32_t read_area(uint8_t area, uint32_t address, uint16_t length)
{
    uint8_t r[] = {'R', area, address >> 24, address >> 16, address >> 8, address, length >> 8, length};

    replied = 0;
    send(r, sizeof(r));
    pass(6);
    if ((replied == 1) && (replies[0] == '-')) {
        replied = 0;
        return 0;
    }
    if ((replied < 3) || (replies[0] != 'R') || (replied != (3u + ((replies[1] << 8) | replies[2])))) {
        printf("  read of area %u at 0x%x: a reply of %u octets\n", area, (unsigned)address, (unsigned)replied);
        replied = 0;
        return 0xFFFFFFFF;
    }
    replied = 0; // the data stays in replies[] for the caller
    return (replies[1] << 8) | replies[2];
}

// Octets from the PC that wake the link task, which then runs for ms: what it answered left in replies
static void task_send(const uint8_t *data, uint32_t length, uint32_t ms)
{
    replied = 0;
    for (uint32_t i = 0; i < length; i++) {
        rx(data[i]);
    }
    run_task(ms);
}

static bool raw_data(uint32_t address, const uint8_t *p, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++) {
        if (p[i] != raw_byte(address + i)) {
            return false;
        }
    }
    return true;
}

// A reply: what was asked for, a refusal ('-' alone), or anything else (a fault of its own)
enum { REFUSED = 0, DONE = 1, MALFORMED = -1 };

static int outcome(const char *want, uint32_t length)
{
    int r = ((replied == length) && (memcmp(replies, want, length) == 0)) ? DONE
            : ((replied == 1) && (replies[0] == '-'))                      ? REFUSED
                                                                            : MALFORMED;
    replied = 0;
    return r;
}

// 'X' 1 of a sector
static int prepared(uint32_t sector)
{
    uint8_t r[] = {'X', 1, sector >> 16, sector >> 8, sector};

    send(r, sizeof(r));
    pass(6);
    return outcome("X\1", 2);
}

static int sector_written(void)
{
    send((const uint8_t *)"X\3", 2);
    pass(6);
    return outcome("X\3", 2);
}

// 'D' 'K': the sector's CRC as the radio answers it, or 0 with *refused set
static uint32_t sector_crc(uint32_t address, bool *refused)
{
    uint8_t r[] = {'D', 'K', address >> 24, address >> 16, address >> 8, address};

    send(r, sizeof(r));
    pass(6);
    *refused = (replied == 1) && (replies[0] == '-');
    uint32_t crc = ((replied == 6) && (replies[0] == 'D') && (replies[1] == 'K')) ? be32(&replies[2]) : 0;
    replied = 0;
    return crc;
}

// 'D' 'S' divisor: DONE when answered "D" "S" 1, REFUSED when "D" "S" 0
static int speed_asked(uint16_t divisor)
{
    uint8_t r[] = {'D', 'S', divisor >> 8, divisor};

    send(r, sizeof(r));
    pass(6);
    if ((replied == 3) && (memcmp(replies, "DS\0", 3) == 0)) {
        replied = 0;
        return REFUSED;
    }
    return outcome("DS\1", 3);
}

// A whole request left to the stall monitor alone (the link task not running): what it answered after 300 ms of
// silence, by the 1 ms interrupt's cable_link_handle_pending(true)
static int monitor_only(const uint8_t *data, uint32_t length, const char *want, uint32_t want_length)
{
    replied = 0;
    for (uint32_t i = 0; i < length; i++) {
        rx(data[i]);
    }
    now_ms += 300;
    cable_link_handle_pending(true);
    return outcome(want, want_length);
}

// 'D' 't' with a command line of the test's (fake_cli() sees it in debug_seen[])
static uint32_t line_request(uint8_t *r, const char *line)
{
    uint32_t n = (uint32_t)strlen(line);

    r[0] = 'D';
    r[1] = 't';
    r[2] = 0;
    r[3] = (uint8_t)n;
    memcpy(&r[4], line, n);
    return 4 + n;
}

#define SECTOR 0x20
#define BAUD_DIVISOR 46 // 115200 baud: 84 MHz / 16 / 46 (opendmr-cps link.js MAX_DIVISOR)
#define DEBUG_AREA_END (DEBUG_AREA_BASE + (DEBUG_AREA_SECTORS * 4096))

int main(int argc, char **argv)
{
    const char *how = (argc > 1) ? argv[1] : "";

    dump = !((argc > 2) && (strcmp(argv[2], "--no-dump") == 0));

    fw_erase();
    fw_quiet = !dump;
    flash = fw_at(0);
    cable_link_init();
    cable_link_cli = fake_cli;

    if (strcmp(how, "whole") == 0) { // whole requests: answered as before
        uint8_t info[] = {'R', 9, 0, 0, 0, 0, 0, 64};

        send(info, sizeof(info));
        expect((replied > 3) && (replies[0] == 'R'), "R area 9 answered at once, nothing waited");
        replied = 0;
        x1(SECTOR);
        x2(SECTOR * 4096 + 0x400, 0xA5, 16);
        x3();
        expect((writes == 1) && all(&written[0x400], 0xA5, 16) && all(&written[0x410], 0xFF, 16), "the sector written");
        send((const uint8_t *)"C\5", 2);
        expect(answered("", 0, 4), "C 5: nothing before 5 ms of silence");
        expect(answered("-", 1, 1), "C 5 answered at 5 ms of silence");
        send(DT, sizeof(DT));
        expect(answered("Dt", 2, 0) && (debug_calls == 1), "D t answered at once");
        uint8_t dm[] = {'D', 'm', 0x20, 0, 0, 0, 0, 8}; // debug.c's memory read, gone: a 'D' of no length known
        send(dm, sizeof(dm));
        expect(answered("-", 1, 6) && (debug_calls == 1), "D m refused after the silence, the command line not run");
        uint8_t dk[] = {'D', 'K', 0, 0x02, 0, 0};
        send(dk, sizeof(dk));
        pass(6);
        expect((replied == 6) && (replies[0] == 'D') && (replies[1] == 'K'), "D K answered after the silence");
        replied = 0;
        uint8_t time[] = {'C', 6, 7, 0x78, 0x56, 0x34, 0x12};
        send(time, sizeof(time));
        expect(answered("-", 1, 6) && (datetimes == 1) && (datetime_value == 0x12345678), "C 6 7 sets the clock");
        uint8_t text[] = {'C', 2, 0, 0, 1, 0, 0, 'O', 'p', 'e', 'n', 'D', 'M', 'R'}; // another CPS's screen text
        send(text, 2);
        pass(3); // its text 3 ms after the header: the same request
        send(&text[2], sizeof(text) - 2);
        expect(answered("", 0, 4), "C 2: nothing before 5 ms of silence after its text");
        expect(answered("-", 1, 1), "C 2 with its text: one reply, the text not taken for a request");
        send((const uint8_t *)"Q", 1);
        expect(answered("-", 1, 6), "a request of none of ours: refused after the 5 ms silence, as before");
    } else if (strcmp(how, "x2_short") == 0) { // #323: an 'X' 2 header cut after 5 octets
        x1(SECTOR);
        x2(SECTOR * 4096 + 0x400, 0xA5, 16);
        uint8_t cut[] = {'X', 2, 0, 0x02, 0x08};
        send(cut, sizeof(cut));
        expect(answered("", 0, 199), "nothing before 200 ms of silence");
        expect(answered("-", 1, 1), "refused at 200 ms of silence");
        send(DT, sizeof(DT));
        expect(answered("Dt", 2, 0), "a whole request right after the refusal: answered");
        x3();
        expect(all(&written[0x800], 0xFF, 16), "the previous data not copied to 0x800");
        expect(all(&written[0x400], 0xA5, 16), "the sector stays prepared with the earlier data");
    } else if (strcmp(how, "x2_data_short") == 0) { // a whole 'X' 2 header, its data stopping short (#125's path)
        x1(SECTOR);
        uint8_t r[8 + 16] = {'X', 2, 0, 0x02, 0x08, 0, 0, 16};
        memset(&r[8], 0x5A, 16);
        send(r, 8 + 10);
        expect(answered("", 0, 199), "nothing before 200 ms of silence");
        expect(answered("-", 1, 1), "refused at 200 ms of silence");
        x3();
        expect(all(&written[0x800], 0xFF, 16), "none of its data in the sector");
    } else if (strcmp(how, "x2_pause") == 0) { // the rest of an 'X' 2 after a 20 ms pause: one whole request
        x1(SECTOR);
        x2(SECTOR * 4096 + 0x400, 0xA5, 16);
        uint8_t r[8 + 16] = {'X', 2, 0, 0x02, 0x0C, 0, 0, 16};
        memset(&r[8], 0x5A, 16);
        send(r, 5);
        pass(20);
        send(&r[5], sizeof(r) - 5);
        expect(answered("X\2", 2, 300), "one reply, X 2");
        x3();
        expect(all(&written[0xC00], 0x5A, 16), "its own data at its own address");
    } else if (strcmp(how, "x1_short") == 0) {
        uint8_t cut[] = {'X', 1, 0, 0};
        send(cut, sizeof(cut));
        expect(answered("-", 1, 300), "X 1 of 4 octets refused");
        send((const uint8_t *)"X\3", 2);
        expect(answered("-", 1, 300) && (writes == 0), "no sector prepared, nothing written");
    } else if (strcmp(how, "lone_byte") == 0) { // a lost octet: 'D' alone after 'D' 't' (audit 3c-3)
        send(DT, sizeof(DT));
        expect(answered("Dt", 2, 0), "D t answered");
        send((const uint8_t *)"D", 1);
        expect(answered("-", 1, 300) && (debug_calls == 1), "a lone D refused, D t not run again");
        send((const uint8_t *)"X", 1);
        expect(answered("-", 1, 300), "a lone X refused");
    } else if (strcmp(how, "debug_short") == 0) { // a command line request of a known length cut short: not run
        uint8_t head[] = {'D', 't', 0};
        send(head, sizeof(head));
        expect(answered("-", 1, 300) && (debug_calls == 0), "D t with its length cut: refused, no command run");
        uint8_t line[] = {'D', 't', 0, 5, 's', 't'};
        send(line, sizeof(line));
        expect(answered("-", 1, 300) && (debug_calls == 0), "D t of a 5 octet line cut after 2: refused, no command run");
    } else if (strcmp(how, "cli_oversized") == 0) { // a line longer than the buffer: refused, as an 'X' 2 is (#125)
        send(DT, sizeof(DT));
        expect(answered("Dt", 2, 0), "D t answered");
        uint8_t big[] = {'D', 't', 0xFF, 0xFF, 'p', 't', 't'};
        send(big, sizeof(big));
        pass(300);
        expect((debug_calls == 1) && (replied == 1) && (replies[0] == '-'),
               "D t stating 65535 octets: refused, the buffer not run as a line");
    } else if (strcmp(how, "cli_stale") == 0) { // audit C-12: a short or garbled D t after a longer line, not run
        uint8_t r[64];
        uint32_t n = line_request(r, "flash write 0x6000 0102");
        send(r, n);
        expect(answered("Dt", 2, 0) && (debug_calls == 1), "the longer line answered");
        n = line_request(r, "flash write 0x6000 0102");
        memmove(&r[17], &r[18], n - 18); // its '6' lost on the cable: the length still says 23
        send(r, n - 1);
        expect(answered("", 0, 199) && answered("-", 1, 1) && (debug_calls == 1),
               "D t with an octet lost: refused at 200 ms of silence, not run with the earlier line's last octet");
        n = line_request(r, "reboot");
        send(r, n);
        expect(answered("Dt", 2, 0) && (debug_calls == 2), "a one word line answered");
        n = line_request(r, "version");
        r[2] = 0x40; // its high length octet garbled: more than the buffer holds
        send(r, n);
        pass(300);
        expect((debug_calls == 2) && (replied == 1) && (replies[0] == '-'),
               "D t with a garbled length: refused, the earlier line not run again");
        replied = 0;
        n = line_request(r, "version");
        debug_calls = 0;
        send(r, n);
        expect(answered("Dt", 2, 0) && (debug_calls == 1) && (memcmp(debug_seen, r, n) == 0),
               "the next whole line answered as it came");
    } else if (strcmp(how, "cps_short") == 0) { // the CPS's short requests with an octet lost
        uint8_t dk[] = {'D', 'K', 0, 0x03, 0};
        send(dk, sizeof(dk));
        expect(answered("-", 1, 300), "D K of 5 octets refused");
        uint8_t ds[] = {'D', 'S', 0};
        send(ds, sizeof(ds));
        expect(answered("-", 1, 300), "D S of 3 octets refused");
        uint8_t c6[] = {'C', 6};
        send(c6, sizeof(c6));
        expect(answered("-", 1, 300) && (datetimes == 0), "C 6 without its command: refused");
        uint8_t time[] = {'C', 6, 7, 0x78, 0x56};
        send(time, sizeof(time));
        expect(answered("-", 1, 300) && (datetimes == 0), "C 6 7 cut short: the clock not set");
    } else if (strcmp(how, "secured") == 0) { // the radio locked (security.h): the cable gets nothing, not even an update
        secured = true;
        expect(read_area(9, 0, 64) == 0, "R area 9 refused");
        expect(read_area(1, 0, 64) == 0, "R of the codeplug refused");
        expect((prepared(SECTOR) == REFUSED) && (sector_written() == REFUSED) && (writes == 0),
               "X 1 and X 3 refused, nothing written");
        send(DT, sizeof(DT));
        expect(answered("-", 1, 6) && (debug_calls == 0), "D t refused, no command run");
        task_send((const uint8_t *)"DUUPD!", 6, 1000);
        expect((outcome("-", 1) == DONE) && (updates == 0), "D U refused, no update");
        task_send((const uint8_t *)"C\6\1", 3, 1000);
        expect((outcome("-", 1) == DONE) && (saves == 0) && (restarts == 0), "C 6 1: nothing saved, no restart");
        uint8_t time[] = {'C', 6, 7, 0x78, 0x56, 0x34, 0x12};
        send(time, sizeof(time));
        expect(answered("-", 1, 6) && (datetimes == 0), "C 6 7: the clock not set");
        bool refused;
        sector_crc(SECTOR * 4096, &refused);
        expect(refused, "D K refused");
        secured = false;
        expect(read_area(9, 0, 64) == 46, "unlocked: R area 9 answered again");
    } else if (strcmp(how, "reads") == 0) { // 'R': the areas the CPS may read, and no further (opendmr-cps link.js)
        for (uint32_t i = 0; i < FLASH_WINDOW_SIZE; i++) {
            flash[i] = (uint8_t)(i * 13 + (i >> 12));
        }
        expect((read_area(1, 0x1230, 64) == 64) && (memcmp(&replies[3], &flash[0x1230], 64) == 0),
               "area 1: the window's data at its address");
        expect((read_area(2, 0x1230, 16) == 16) && (memcmp(&replies[3], &flash[0x1230], 16) == 0),
               "area 2 (the EEPROM): the same window");
        expect(read_area(1, FLASH_WINDOW_SIZE - 16, 16) == 16, "area 1: the window's last octets");
        expect(read_area(1, FLASH_WINDOW_SIZE - 16, 32) == 0, "area 1: a read past the window's end refused");
        // the reply buffer holds 1536 octets: 'R', the length, then at most 1533 of data (opendmr-cps link.js)
        expect(read_area(1, 0, 1533) == 1533, "a read of 1533 octets answered whole");
        expect(read_area(1, 0, 1534) == 1533, "a read of 1534 octets: 1533 answered, the reply buffer not overrun");
        expect(read_area(1, 0, 1536) == 1533, "a read of 1536 octets: 1533 answered");
        expect(read_area(1, 0, 0xFFFF) == 1533, "a read of 65535 octets: 1533 answered");
        expect((read_area(10, LANGUAGE_FLASH_ADDRESS, 64) == 64) && raw_data(LANGUAGE_FLASH_ADDRESS, &replies[3], 64),
               "area 10: the first language slot, raw");
        expect(read_area(10, FONT_FLASH_END - 64, 64) == 64, "area 10: the font files' last octets");
        expect(read_area(10, FONT_FLASH_END - 32, 64) == 0, "area 10: a read into the debug area refused");
        expect(read_area(10, LANGUAGE_FLASH_ADDRESS - 1, 2) == 0, "area 10: a read starting below the slots refused");
        expect(read_area(10, 0, 64) == 0, "area 10: the bootloader refused");
        expect((read_area(11, DEBUG_AREA_BASE, 64) == 64) && raw_data(DEBUG_AREA_BASE, &replies[3], 64),
               "area 11: the debug area, raw");
        expect(read_area(11, DEBUG_AREA_END - 16, 16) == 16, "area 11: its last octets");
        expect(read_area(11, DEBUG_AREA_END - 16, 32) == 0, "area 11: a read past its end refused");
        expect(read_area(11, DEBUG_AREA_BASE - 16, 32) == 0, "area 11: a read starting in the fonts refused");
        expect(read_area(7, 0, 16) == 0, "an area of none of ours refused");
        // the radio info (OpenGD77's struct, version 3, little endian): 46 octets whatever length is asked
        expect((read_area(9, 0, 0) == 46) && (replies[3] == 3) && (replies[4] == 0) && (replies[5] == 0) &&
               (replies[6] == 0) && (replies[7] == 11) && (replies[8] == 0) && (replies[9] == 0) && (replies[10] == 0),
               "area 9: the radio info, struct version 3, radio type 11 (the DM-32, as OpenDM32 reports it)");
    } else if (strcmp(how, "raw_write") == 0) { // the language slots and font files: written raw, nothing else
        uint32_t sector = LANGUAGE_FLASH_ADDRESS / 4096;
        expect(prepared(sector | 0x800000) == DONE, "X 1 of the first language sector");
        x2(LANGUAGE_FLASH_ADDRESS + 0x10, 0x3C, 16);
        expect((sector_written() == DONE) && (writes == 1) && (written_at == LANGUAGE_FLASH_ADDRESS),
               "written raw at the language slots, not in the window");
        expect(raw_data(LANGUAGE_FLASH_ADDRESS, written, 16) && all(&written[0x10], 0x3C, 16) &&
               raw_data(LANGUAGE_FLASH_ADDRESS + 0x20, &written[0x20], 4096 - 0x20),
               "the sector as it was, with the CPS's 16 octets at 0x10");
        expect((prepared(((FONT_FLASH_END / 4096) - 1) | 0x800000) == DONE) && (sector_written() == DONE) &&
               (written_at == FONT_FLASH_END - 4096), "the last font sector written");
        expect((prepared((DEBUG_AREA_BASE / 4096) | 0x800000) == REFUSED) && (sector_written() == REFUSED),
               "the debug area: refused");
        expect((prepared(0 | 0x800000) == REFUSED) && (sector_written() == REFUSED),
               "raw sector 0 (the bootloader): refused");
        expect(prepared(((LANGUAGE_FLASH_ADDRESS / 4096) - 1) | 0x800000) == REFUSED,
               "the sector below the slots: refused");
        expect(writes == 2, "two sectors written in all");
        send((const uint8_t *)"C\x08", 2);
        expect(answered("-", 1, 6) && (rescans == 1), "C 8: the languages and fonts read again");
        bool refused;
        uint8_t raw[4096];
        flash_read_raw(LANGUAGE_FLASH_ADDRESS + 4096, raw, sizeof(raw));
        expect(sector_crc(0x80000000 | (LANGUAGE_FLASH_ADDRESS + 4096 + 0x77), &refused) ==
               crc32_bits(raw, sizeof(raw)), "D K raw: the CRC-32 of the language sector the address is in");
        sector_crc(0x80000000 | DEBUG_AREA_BASE, &refused);
        expect(refused, "D K raw of the debug area refused");
    } else if (strcmp(how, "window_write") == 0) { // the codeplug window: its sectors, the calibration, the ID database
        for (uint32_t i = 0; i < FLASH_WINDOW_SIZE; i++) {
            flash[i] = (uint8_t)((i >> 4) ^ ((i >> 12) * 37)); // each sector its own
        }
        expect(prepared(SECTOR) == DONE, "X 1");
        x2(SECTOR * 4096 + 0xFF8, 0x11, 16); // across the sector's end: only its own 8 octets taken
        expect((sector_written() == DONE) && (written_at == FLASH_WINDOW_BASE + (SECTOR * 4096)) &&
               (memcmp(written, &flash[SECTOR * 4096], 0xFF8) == 0) && all(&written[0xFF8], 0x11, 8),
               "its own sector written at the window, the bytes past its end not wrapped into it");
        bool refused;
        expect(sector_crc(SECTOR * 4096 + 0x123, &refused) == crc32_bits(&flash[SECTOR * 4096], 4096),
               "D K: zlib's CRC-32 of the whole sector the address is in");
        expect(sector_crc(0, &refused) == crc32_bits(flash, 4096), "D K of sector 0: its own CRC");
        sector_crc(FLASH_WINDOW_SIZE, &refused);
        expect(refused, "D K past the window refused");
        int before = writes;
        expect(prepared(0x10) == DONE, "X 1 of OpenGD77's calibration sector: accepted");
        x2(0x10000, 0x22, 16);
        expect((sector_written() == DONE) && (writes == before), "the calibration: X 2 and X 3 accepted, never written");
        expect((prepared(FLASH_WINDOW_SIZE / 4096) == REFUSED) && (sector_written() == REFUSED) && (writes == before),
               "the sector past the window: refused");
        expect(sector_written() == REFUSED, "X 3 with no sector prepared: refused");
        // the DMR ID database (dmr_ids.c): read again after a sector of it is written, and only then
        static const struct { uint32_t sector; int init; } ids[] = {
            {0x4F, 0}, {0x50, 1}, {0x8F, 1}, {0x90, 0}, {0xAE, 0}, {0xAF, 1}, {(FLASH_WINDOW_SIZE / 4096) - 1, 1},
        };
        for (uint32_t i = 0; i < sizeof(ids) / sizeof(ids[0]); i++) {
            int inits = id_inits;
            char what[80];
            snprintf(what, sizeof(what), "sector 0x%x: the ID database %s", (unsigned)ids[i].sector,
                     ids[i].init ? "read again" : "left alone");
            expect((prepared(ids[i].sector) == DONE) && (sector_written() == DONE) &&
                   ((id_inits - inits) == ids[i].init), what);
        }
        uint8_t eeprom[] = {'X', 4, 0, 0, 0, 0, 0, 0}; // its whole header, no data (it waits for all 8, #323)
        send(eeprom, sizeof(eeprom));
        expect(answered("X\4", 2, 0), "X 4 (the EEPROM on other radios): answered");
        send((const uint8_t *)"W\2", 2);
        expect(answered("W\2", 2, 6), "W (the old write): answered as it came");
    } else if (strcmp(how, "x2_oversized") == 0) { // #125 (#129): a length past the buffer, refused at once, not waited for
        expect(prepared(SECTOR) == DONE, "X 1");
        uint8_t r[] = {'X', 2, 0, 0x02, 0x00, 0x00, 0x05, 0xF9}; // 1529 octets: one more than a write takes
        send(r, sizeof(r));
        expect(answered("-", 1, 0), "1529 octets: refused as soon as its header came");
        send(DT, sizeof(DT));
        expect(answered("Dt", 2, 0), "the next request answered: the link not deaf");
        expect((sector_written() == REFUSED) && (writes == 0), "the sector dropped: the CPS starts it again");
        uint8_t most[8 + 1528] = {'X', 2, 0, 0x02, 0x00, 0x00, 0x05, 0xF8}; // 1528: the most a write takes
        expect(prepared(SECTOR) == DONE, "X 1 again");
        memset(&most[8], 0x77, 1528);
        send(most, sizeof(most));
        expect(answered("X\2", 2, 0), "a write of 1528 octets taken whole");
        expect((sector_written() == DONE) && all(written, 0x77, 1528) && (written[1528] == 0xFF),
               "its 1528 octets written");
    } else if (strcmp(how, "commands") == 0) { // 'C': what the CPS asks at the end of a read or write
        task_send((const uint8_t *)"C\5", 2, 1000);
        expect((outcome("-", 1) == DONE) && (closes == 1) && (restarts == 0), "C 5: the CPS screen closed");
        events[0] = 0;
        task_send((const uint8_t *)"C\6\2", 3, 2000);
        expect((outcome("-", 1) == DONE) && (saves == 1) && (strcmp(events, "save;reply;") == 0),
               "C 6 2: the settings saved, then answered");
        expect(restarts == 0, "C 6 2: no restart");
        task_send((const uint8_t *)"C\x08", 2, 1000);
        expect((outcome("-", 1) == DONE) && (rescans == 1) && (restarts == 0), "C 8: the languages read again");
        expect(closes == 1, "only C 5 closed the screen");
    } else if ((strcmp(how, "restart0") == 0) || (strcmp(how, "restart1") == 0)) { // C 6 0 / 1: saved, then restarted
        uint8_t r[] = {'C', 6, (uint8_t)(how[7] - '0')};
        events[0] = 0;
        task_send(r, sizeof(r), 2000);
        expect((saves == 1) && (outcome("-", 1) == DONE), "the settings saved, answered");
        expect(restarts == 1, "the radio restarted");
        expect(strcmp(events, "save;reply;delay;") == 0, "saved, answered, a wait, then the restart");
        expect((now_ms - reply_ms) >= 500, "500 ms after the reply: it went out first");
    } else if (strcmp(how, "update") == 0) { // 'D' 'U' "UPD!" (tools/debug/fw_update.py)
        // the reply: 'D' 'U', 1 or 0, then the RAM for the PC's update program and its size (big endian)
        transmitting = true;
        task_send((const uint8_t *)"DUUPD!", 6, 1000);
        expect((replied == 11) && (memcmp(replies, "DU\0", 3) == 0) && (updates == 0), "refused while transmitting");
        transmitting = false;
        trxTransmissionEnabled = true;
        task_send((const uint8_t *)"DUUPD!", 6, 1000);
        expect((replied == 11) && (replies[2] == 0) && (updates == 0), "refused while the transmitter is keyed");
        trxTransmissionEnabled = false;
        task_send((const uint8_t *)"DUUPS!", 6, 1000);
        expect((replied == 11) && (replies[2] == 0) && (updates == 0), "D U without UPD!: refused");
        events[0] = 0;
        delay_ticks = 0;
        task_send((const uint8_t *)"DUUPD!", 6, 5000);
        expect((replied == 11) && (memcmp(replies, "DU\1", 3) == 0) && (be32(&replies[3]) == 0x44400) &&
               (be32(&replies[7]) == 0x1B000), "D U 1, the area and size serial_update.c gives, big endian");
        expect((updates == 1) && (strcmp(events, "reply;off;delay;panel;update;") == 0) && (delay_ticks > 0),
               "answered, the receiver off, a wait for it, the LCD bus taken, then the update");
    } else if (strcmp(how, "speed") == 0) { // 'D' 'S' / 'D' 'Y' (tools/common/cable_speed.py, opendmr-cps link.js)
        expect(speed_asked(3) == REFUSED, "divisor 3 (faster than 1.3 Mbaud) refused");
        expect(speed_asked(BAUD_DIVISOR + 1) == REFUSED, "divisor 47 (slower than 115200) refused");
        expect(speed_asked(0) == REFUSED, "divisor 0 refused");
        expect(divisor_changes == 0, "a refused speed: the UART left alone");
        expect(speed_asked(BAUD_DIVISOR) == DONE, "divisor 46 (115200) taken");
        expect(speed_asked(4) == DONE, "divisor 4 (1.3 Mbaud) taken");
        divisor_changes = 0;
        divisor_now = BAUD_DIVISOR;
        // not confirmed: back to 115200 within the 0.5 s the PC waits (the task answers, as on the radio)
        uint8_t ds[] = {'D', 'S', 0, 7};
        task_send(ds, sizeof(ds), 1000);
        expect((replied == 3) && (memcmp(replies, "DS\1", 3) == 0) && (reply_divisor == BAUD_DIVISOR) &&
               (divisors[0] == 7) && (divisor_ms[0] == reply_ms),
               "750000 baud: answered at 115200, then taken");
        expect((divisor_changes == 2) && (divisors[1] == BAUD_DIVISOR) && ((divisor_ms[1] - reply_ms) >= 400) &&
               ((divisor_ms[1] - reply_ms) <= 500), "not confirmed: back to 115200 between 0.4 and 0.5 s");
        // confirmed: kept while requests come, back to 115200 after 5 s without one
        divisor_changes = 0;
        task_send(ds, sizeof(ds), 100);
        task_send((const uint8_t *)"DY", 2, 3000);
        expect((replied == 2) && (memcmp(replies, "DY", 2) == 0) && (reply_divisor == 7) && (divisor_changes == 1),
               "D Y answered at 750000 baud, the speed kept");
        task_send(DT, sizeof(DT), 4000);
        uint32_t last = reply_ms;
        expect((replied == 2) && (divisor_changes == 1), "a request 3 s later answered, the speed kept 4 s after it");
        run_task(3000);
        expect((divisor_changes == 2) && (divisors[1] == BAUD_DIVISOR) && ((divisor_ms[1] - last) >= 5000) &&
               ((divisor_ms[1] - last) <= 5500), "back to 115200 between 5 and 5.5 s after the last request");
        // D Y at 115200: answered, nothing kept
        divisor_changes = 0;
        task_send((const uint8_t *)"DY", 2, 10000);
        expect((replied == 2) && (memcmp(replies, "DY", 2) == 0) && (divisor_changes == 0),
               "D Y at 115200 answered, the speed left alone");
    } else if (strcmp(how, "busy") == 0) { // the cable's bytes can read as the jack's PTT: busy for 1 s after a request
        expect(!cable_link_is_busy() && !cable_link_used_within(100000), "nothing yet: not busy, not used");
        send(DT, sizeof(DT));
        expect(answered("Dt", 2, 0), "D t answered");
        expect(cable_link_is_busy() && cable_link_used_within(1), "busy and used right after");
        pass(999);
        expect(cable_link_is_busy(), "busy 999 ms later");
        pass(1);
        expect(!cable_link_is_busy(), "not busy 1 s later");
        expect(cable_link_used_within(1001) && !cable_link_used_within(1000), "used 1000 ms ago");
        send((const uint8_t *)"Q", 1);
        expect(answered("-", 1, 6) && !cable_link_is_busy(), "a request of none of ours: refused, the PTT left alone");
    } else if (strcmp(how, "monitor_reentry") == 0) {
        // The stall monitor (systime.c) runs cable_link_handle_pending(true) from the 1 ms interrupt, and can do so
        // while the task is inside it. One whole request must be run once, wherever that happens (Codex review of
        // #323, 2026-12-04: request_length read before handling is set)
        int twice = 0;
        for (int at = 0; at < 16; at++) {
            debug_calls = 0;
            replied = 0;
            for (size_t i = 0; i < sizeof(DT); i++) {
                rx(DT[i]);
            }
            reenter_countdown = at;
            cable_link_handle_pending(false);
            reenter_countdown = -1;
            pass(300);
            if ((debug_calls != 1) || (replied != 2)) {
                if (dump) {
                    printf("  the interrupt at the link's call %d: D t run %d times, %u octets answered\n", at,
                           debug_calls, (unsigned)replied);
                }
                twice++;
            }
        }
        expect(twice == 0, "D t run once, whichever call the interrupt came at");
        // the same with a "mem" line, the one request the monitor answers itself
        uint8_t mem[32];
        uint32_t n = line_request(mem, "mem get 0x20000000 4");
        twice = 0;
        for (int at = 0; at < 16; at++) {
            debug_calls = 0;
            replied = 0;
            for (uint32_t i = 0; i < n; i++) {
                rx(mem[i]);
            }
            reenter_countdown = at;
            cable_link_handle_pending(false);
            reenter_countdown = -1;
            pass(300);
            if ((debug_calls != 1) || (replied != 2)) {
                if (dump) {
                    printf("  mem: the interrupt at the link's call %d: run %d times, %u octets answered\n", at,
                           debug_calls, (unsigned)replied);
                }
                twice++;
            }
        }
        expect(twice == 0, "mem line run once, whichever call the interrupt came at");
    } else if (strcmp(how, "monitor_mem_only") == 0) {
        // The stall monitor (systime.c) runs from the 1 ms interrupt, where the flash lock, the screens, the settings
        // and the UI queue must not be used: there it answers the command line's "mem" commands (plain memory, what
        // dm32dbg.py needs on a stalled radio) and refuses the rest (audit C-04)
        uint8_t r[32];
        fw_allow(0, 0); // every flash_read() counted (fw_stray_reads)
        uint8_t read[] = {'R', 1, 0, 0, 0, 0, 0, 64};
        expect((monitor_only(read, sizeof(read), "", 0) == REFUSED) && (fw_stray_reads == 0) && (raw_reads == 0),
               "R from the monitor: refused, the flash not read");
        uint8_t x1r[] = {'X', 1, 0, 0, SECTOR};
        expect((monitor_only(x1r, sizeof(x1r), "", 0) == REFUSED) && (fw_stray_reads == 0),
               "X 1 from the monitor: refused, the sector not read");
        uint8_t dz[] = {'D', 'Z', 0, 0, 0, 0, 0, 64};
        expect((monitor_only(dz, sizeof(dz), "", 0) == REFUSED) && (fw_stray_reads == 0),
               "D Z from the monitor: refused, the flash not read");
        expect((monitor_only((const uint8_t *)"C\5", 2, "", 0) == REFUSED) && (closes == 0),
               "C 5 from the monitor: refused, the CPS screen not closed");
        expect((monitor_only((const uint8_t *)"C\6\2", 3, "", 0) == REFUSED) && (saves == 0),
               "C 6 2 from the monitor: refused, the settings not saved");
        uint32_t n = line_request(r, "call 0x1000");
        expect((monitor_only(r, n, "", 0) == REFUSED) && (debug_calls == 0),
               "D t call from the monitor: refused, the command line not run");
        n = line_request(r, "memx 0");
        expect((monitor_only(r, n, "", 0) == REFUSED) && (debug_calls == 0),
               "D t memx from the monitor: refused (mem is a whole word)");
        // the link task running (only the main task stalled): its request not taken from it in the 5 ms it waits
        int closed = closes;
        for (const uint8_t *c = (const uint8_t *)"C\5"; *c; c++) {
            rx(*c);
        }
        now_ms += 5;
        cable_link_handle_pending(true);
        expect(replied == 0, "C 5 the link task can still take: left to it by the monitor");
        cable_link_handle_pending(false);
        expect((outcome("-", 1) == DONE) && (closes == closed + 1), "then served by the task");
    } else if (strcmp(how, "monitor_mem") == 0) { // the stall monitor's own requests: the command line's "mem" ones
        uint8_t r[32];
        uint32_t n = line_request(r, "mem get 0x20000000 4");
        replied = 0;
        for (uint32_t i = 0; i < n; i++) {
            rx(r[i]);
        }
        cable_link_handle_pending(true);
        expect((outcome("Dt", 2) == DONE) && (debug_calls == 1) && (memcmp(debug_seen, r, n) == 0),
               "mem get from the monitor: answered at once");
        n = line_request(r, "mem read 0x20000000 16");
        expect((monitor_only(r, n, "Dt", 2) == DONE) && (debug_calls == 2), "mem read from the monitor: answered");
        send(DT, sizeof(DT));
        expect(answered("Dt", 2, 0) && (debug_calls == 3), "the task's own request after them: answered");
        secured = true;
        n = line_request(r, "mem get 0x20000000 4");
        expect((monitor_only(r, n, "", 0) == REFUSED) && (debug_calls == 3), "secured: mem from the monitor refused");
    } else {
        printf("unknown scenario %s\n", how);
        return 2;
    }
    printf("END %d\n", failures);
    return failures ? 1 : 0;
}
