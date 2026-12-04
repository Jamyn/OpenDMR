// Cable link request framing (src/services/cable_link.c, #323): bytes fed to the UART handler with a clock under the
// test's control, the task's wake ups stood in for by a cable_link_handle_pending() each millisecond. The flash, radio,
// screens and debug commands are fakes; what the radio answered and what it did is checked.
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

static uint32_t now_ms = 1000;
static uart_rx_handler_t rx;
static uint8_t replies[8192];
static uint32_t replied;
static uint8_t flash[0x40000];
static uint8_t written[4096];
static int writes, debug_calls, datetimes;
static uint32_t datetime_value;

// The fakes cable_link.c links against
uint32_t systime_get_ms(void) { return now_ms; }
TickType_t xTaskGetTickCountFromISR(void) { return now_ms; }
volatile uint32_t xPortSwitchRequired;
TaskHandle_t xTaskCreateStatic(TaskFunction_t code, const char *const name, const configSTACK_DEPTH_TYPE depth,
                               void *const parameters, UBaseType_t priority, StackType_t *const stack,
                               StaticTask_t *const tcb)
{
    return NULL; // no task: the test calls cable_link_handle_pending() itself
}
uint32_t ulTaskGenericNotifyTake(UBaseType_t index, BaseType_t clear, TickType_t ticks) { return 0; }
void vTaskGenericNotifyGiveFromISR(TaskHandle_t task, UBaseType_t index, BaseType_t *woken) {}
void vTaskDelay(const TickType_t ticks) {}
void uart0_init(uint32_t baud, uart_rx_handler_t handler) { rx = handler; }
uint32_t uart0_divisor(uint32_t baud) { return 84000000 / 16 / baud; }
void uart0_set_divisor(uint32_t divisor) {}
void uart0_write(const uint8_t *data, uint32_t length)
{
    memcpy(&replies[replied], data, length);
    replied += length;
}
bool hotspot_rx_byte(uint8_t c, bool frame_start) { return false; }
bool flash_read(uint32_t address, uint8_t *data, uint32_t length)
{
    if ((address + length) > sizeof(flash)) {
        return false;
    }
    memcpy(data, &flash[address], length);
    return true;
}
bool flash_read_raw(uint32_t address, uint8_t *data, uint32_t length) { return false; }
bool flash_write_sector_raw(uint32_t address, const uint8_t *data)
{
    memcpy(written, data, sizeof(written));
    writes++;
    return true;
}
uint32_t flash_part_id(void) { return 0x4018; }
bool security_secured(void) { return false; }
void security_keep_block(uint32_t sector_address, uint8_t *sector) {}
void extra_options_keep_block(uint32_t sector_address, uint8_t *sector) {}
void dmr_ids_init(void) {}
void cps_screen_transfer(int area, uint32_t address, uint32_t bytes, bool writing) {}
void cps_screen_close(void) {}
void language_rescan_ask(void) {}
bool settings_save_if_changed(void) { return false; }
bool datetime_set(uint32_t utc_seconds)
{
    datetimes++;
    datetime_value = utc_seconds;
    return true;
}
void watchdog_reset(void) { abort(); }
bool radio_is_transmitting(void) { return false; }
volatile bool trxTransmissionEnabled;
uint32_t serial_update_area(void) { return 0; }
uint32_t serial_update_area_size(void) { return 0; }
void serial_update_run(void) { abort(); }
void radio_set_channel(const codeplug_channel_t *channel) {}
void panel_bus_take(void) {}
// debug.c and test_link.c: 'D' and the command, the command's octets after it recorded
static uint8_t debug_seen[32];
uint32_t debug_handle_command(volatile uint8_t *request, volatile uint8_t *reply, uint32_t reply_size)
{
    debug_calls++;
    for (uint32_t i = 0; i < sizeof(debug_seen); i++) {
        debug_seen[i] = request[i];
    }
    reply[0] = 'D';
    reply[1] = request[1];
    return 2;
}

static int failures;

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

#define SECTOR 0x20

int main(int argc, char **argv)
{
    const char *how = (argc > 1) ? argv[1] : "";

    memset(flash, 0xFF, sizeof(flash));
    cable_link_init();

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
        send((const uint8_t *)"Dq", 2);
        expect(answered("Dq", 2, 0) && (debug_calls == 1), "D q answered at once");
        uint8_t dm[] = {'D', 'm', 0x20, 0, 0, 0, 0, 8};
        send(dm, sizeof(dm));
        expect(answered("Dm", 2, 6) && (debug_calls == 2), "D m answered after the silence");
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
        send((const uint8_t *)"Dq", 2);
        expect(answered("Dq", 2, 0), "a whole request right after the refusal: answered");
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
    } else if (strcmp(how, "lone_byte") == 0) { // a lost octet: 'D' alone after 'D' 'q' (audit 3c-3)
        send((const uint8_t *)"Dq", 2);
        expect(answered("Dq", 2, 0), "D q answered");
        send((const uint8_t *)"D", 1);
        expect(answered("-", 1, 300) && (debug_calls == 1), "a lone D refused, D q not run again");
        send((const uint8_t *)"X", 1);
        expect(answered("-", 1, 300), "a lone X refused");
    } else if (strcmp(how, "debug_short") == 0) { // a debug request of a known length cut short: no longer run
        uint8_t key[] = {'D', 'k', 3};
        send(key, sizeof(key));
        expect(answered("-", 1, 300) && (debug_calls == 0), "D k of 3 octets refused, no key pressed");
        uint8_t dx[] = {'D', 'x', 0, 0, 0x10, 0};
        send(dx, sizeof(dx));
        expect(answered("-", 1, 300) && (debug_calls == 0), "D x cut short: no call");
        uint8_t dw[] = {'D', 'W', 0x20, 0, 0, 0, 0xFF, 0xFF, 1, 2, 3};
        send(dw, sizeof(dw));
        expect(answered("-", 1, 300) && (debug_calls == 0), "D W stating more than the buffer: refused");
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
    } else {
        printf("unknown scenario %s\n", how);
        return 2;
    }
    return failures ? 1 : 0;
}
