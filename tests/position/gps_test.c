// The GPS / BeiDou module (src/services/gps.c), PC test: NMEA 0183 sentences into its UART handler, the task's
// parsing, the clock and the settings' location it sets. The task runs once; its wait (ulTaskNotifyTake) is where each
// scenario feeds the next lines and checks what the previous ones gave. The checksums are computed here (XOR of the
// characters between '$' and '*'), and the first sentences are the NMEA examples with their published checksums.
// pytest -k position, or: ./position_gps <scenario>
#include <setjmp.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "FreeRTOS.h"
#include "task.h"
#include "cable_link.h"
#include "datetime.h"
#include "gps.h"
#include "hal.h"
#include "settings.h"
#include "uart.h"
#include "ui.h"

static int failures;

static void fail(const char *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    printf("FAIL ");
    vprintf(fmt, ap);
    printf("\n");
    va_end(ap);
    failures++;
}

#define CHECK(cond, ...)                                                                                               \
    do {                                                                                                               \
        if (!(cond)) {                                                                                                 \
            fail(__VA_ARGS__);                                                                                         \
        }                                                                                                              \
    } while (0)

/* Fakes */

settings_t settings;
static int settings_changes;
static uint32_t clock_now;
static bool clock_valid;
static int clock_sets;
static bool cable_busy;
static char uart0_out[2048];
static size_t uart0_length;
static uart_rx_handler_t rx_handler;
static uint32_t uart1_baud;
static bool uart1_on;
static int power_pin = -1;
static int power_level = -1;
static int gps_events;
static int critical_depth;
static int notifications;
static TaskFunction_t task_fn;
static int task_handle;
static jmp_buf task_exit;
volatile uint32_t xPortSwitchRequired;

bool settings_valid(void) { return true; }
void settings_changed(void) { settings_changes++; }
uint32_t datetime_now(void) { return clock_now; }
bool datetime_is_valid(void) { return clock_valid; }

bool datetime_set(uint32_t utc)
{
    clock_now = utc;
    clock_valid = true;
    clock_sets++;
    return true;
}

bool cable_link_is_busy(void) { return cable_busy; }

void uart0_write(const uint8_t *data, uint32_t length)
{
    if (uart0_length + length < sizeof(uart0_out)) {
        memcpy(&uart0_out[uart0_length], data, length);
        uart0_length += length;
        uart0_out[uart0_length] = 0;
    }
}

void uart1_init(uint32_t baud, uart_rx_handler_t handler)
{
    uart1_baud = baud;
    rx_handler = handler;
}

void uart1_receive(bool on) { uart1_on = on; }

void gpio_output(uint32_t pin, bool level)
{
    power_pin = (int)pin;
    power_level = level;
}

bool ui_post(const ui_event_t *ev)
{
    if ((ev->type == UI_EVENT_DATA) && (ev->what == UI_DATA_GPS)) {
        gps_events++;
    }
    return true;
}

void vPortEnterCritical(void) { critical_depth++; }
void vPortExitCritical(void) { critical_depth--; }

void vTaskGenericNotifyGiveFromISR(TaskHandle_t task, UBaseType_t index, BaseType_t *woken)
{
    (void)task, (void)index;
    notifications++;
    *woken = pdTRUE;
}

TaskHandle_t xTaskCreateStatic(TaskFunction_t code, const char *const name, const configSTACK_DEPTH_TYPE depth,
                               void *const parameters, UBaseType_t priority, StackType_t *const stack,
                               StaticTask_t *const tcb)
{
    (void)name, (void)depth, (void)parameters, (void)priority, (void)stack, (void)tcb;
    task_fn = code;
    return (TaskHandle_t)&task_handle;
}

// The scenario's next step, each time the task waits; out of the task when it returns false
static bool (*script)(int step);
static int step;

uint32_t ulTaskGenericNotifyTake(UBaseType_t index, BaseType_t clear, TickType_t ticks)
{
    (void)index, (void)clear, (void)ticks;
    CHECK(critical_depth == 0, "step %d: the task waits inside a critical section", step);
    if (!script(step++)) {
        longjmp(task_exit, 1);
    }
    return 1;
}

/* NMEA */

static void feed_raw(const char *s)
{
    while (*s) {
        rx_handler((uint8_t)*s++);
    }
}

static unsigned checksum(const char *body)
{
    unsigned sum = 0;

    while (*body) {
        sum ^= (uint8_t)*body++;
    }
    return sum;
}

// "$<body>*HH" and CR LF
static void nmea(const char *body)
{
    char line[256];

    snprintf(line, sizeof(line), "$%s*%02X\r\n", body, checksum(body));
    feed_raw(line);
}

static gps_data_t data;

static void read_data(void)
{
    gps_read(&data);
    CHECK(critical_depth == 0, "gps_read() left a critical section open");
}

static uint32_t fixed(int32_t e5)
{
    uint32_t m = (uint32_t)((e5 < 0) ? -e5 : e5);

    return ((m / 100000) << 23) | (m % 100000) | ((e5 < 0) ? 0x80000000UL : 0);
}

/* Scenarios */

// The examples of the NMEA reference (gpsinformation.org), with their published checksums: 48 07.038' N, 11 31.000' E,
// 22.4 knots, course 84.4, 545.4 m, a 3D fix
static bool published(int s)
{
    int32_t lat;
    int32_t lon;

    switch (s) {
    case 0:
        CHECK(uart1_baud == 9600, "UART1 at %u baud", (unsigned)uart1_baud);
        CHECK(uart1_on && power_pin == 0x2C && power_level == 0, "GPS on: receive %d, pin 0x%X level %d", uart1_on,
              power_pin, power_level);
        read_data();
        CHECK(!data.fix && !data.has_position && !gps_has_fix(), "no data yet: fix %d", data.fix);
        feed_raw("$GPGGA,123519,4807.038,N,01131.000,E,1,08,0.9,545.4,M,46.9,M,,*47\r\n");
        feed_raw("$GPGSA,A,3,04,05,,09,12,,,24,,,,,2.5,1.3,2.1*39\r\n");
        // The example's date (23 March 94) would read as 2094 (clock_2040 below): the same sentence in 2026
        nmea("GPRMC,123519,A,4807.038,N,01131.000,E,022.4,084.4,230326,003.1,W");
        CHECK(notifications == 3, "%d task notifications for 3 lines", notifications);
        return true;
    case 1:
        read_data();
        CHECK(data.fix && data.fix_3d && data.has_position && data.has_speed && data.has_height,
              "flags: fix %d 3D %d position %d speed %d height %d", data.fix, data.fix_3d, data.has_position,
              data.has_speed, data.has_height);
        // 48 + 7.038 / 60 = 48.11730; 11 + 31 / 60 = 11.516667
        CHECK(data.latitude == 481173, "latitude %ld, expected 481173", (long)data.latitude);
        CHECK(data.longitude == 115166 || data.longitude == 115167, "longitude %ld, expected 115167",
              (long)data.longitude);
        CHECK(data.speed_ckn == 2240 && data.course_cdeg == 8440, "speed %u, course %u", (unsigned)data.speed_ckn,
              data.course_cdeg);
        CHECK(data.height_m == 545, "height %d", data.height_m);
        CHECK(gps_has_fix() && gps_position(&lat, &lon) && lat == 481173 && lon == data.longitude,
              "gps_position(): %ld %ld", (long)lat, (long)lon);
        CHECK(gps_events == 1, "%d GPS events for the fix", gps_events);
        CHECK(settings.location_lat == fixed(4811730) && (settings.location_lon == fixed(1151666) ||
                                                          settings.location_lon == fixed(1151667)),
              "settings location 0x%08X 0x%08X", (unsigned)settings.location_lat, (unsigned)settings.location_lon);
        CHECK(settings_changes == 1, "%d settings changes", settings_changes);
        // The same again: no new event, no settings change
        nmea("GPRMC,123519,A,4807.038,N,01131.000,E,022.4,084.4,230326,003.1,W");
        return true;
    case 2:
        CHECK(gps_events == 1 && settings_changes == 1, "the same fix again: %d events, %d settings changes",
              gps_events, settings_changes);
        feed_raw("$GPGSV,2,1,08,01,40,083,46,02,17,308,41,12,07,344,39,14,22,228,45*75\r\n");
        nmea("GPGSV,2,2,08,15,05,120,,17,,,30,22,88,359,12,25,45,045,33");
        return true;
    case 3: {
        static const int16_t expected[8][4] = {{1, 40, 83, 46},   {2, 17, 308, 41}, {12, 7, 344, 39},
                                               {14, 22, 228, 45}, {15, 5, 120, 0},  {17, -1, -1, 30},
                                               {22, 88, 359, 12}, {25, 45, 45, 33}};

        read_data();
        CHECK(data.gps_count == 8, "%d GPS satellites in view", data.gps_count);
        for (int i = 0; i < 8; i++) {
            const gps_satellite_t *g = &data.gps[i];

            CHECK(g->number == expected[i][0] && g->elevation == expected[i][1] && g->azimuth == expected[i][2] &&
                      g->snr == expected[i][3],
                  "GPS satellite %d: %u %d %d %d, expected %d %d %d %d", i, g->number, g->elevation, g->azimuth,
                  g->snr, expected[i][0], expected[i][1], expected[i][2], expected[i][3]);
        }
        return false;
    }
    }
    return false;
}

// BeiDou ($BD.., $GB..) apart from GPS; other systems and broken GSV sentences ignored, within the lists
static bool satellites(int s)
{
    switch (s) {
    case 0:
        nmea("BDGSV,1,1,02,201,45,100,40,202,30,200,35");
        nmea("GLGSV,1,1,01,65,10,010,20");
        nmea("GBGSV,2,2,06,205,12,300,25,206,60,050,44");
        return true;
    case 1:
        read_data();
        CHECK(data.beidou_count == 6 && data.gps_count == 0, "counts: BeiDou %d, GPS %d", data.beidou_count,
              data.gps_count);
        CHECK(data.beidou[0].number == 201 && data.beidou[1].snr == 35, "BeiDou sentence 1: %u, snr %d",
              data.beidou[0].number, data.beidou[1].snr);
        CHECK(data.beidou[4].number == 205 && data.beidou[5].elevation == 60, "BeiDou sentence 2: %u, %d",
              data.beidou[4].number, data.beidou[5].elevation);
        nmea("GPGSV,1,,03,01,40,083,46");   // no sentence number
        nmea("GPGSV,0,0,03,02,40,083,46");  // sentence 0
        nmea("GPGSV,99,99,64,03,40,083,46"); // beyond the list
        return true;
    case 2:
        read_data();
        for (int i = 0; i < GPS_SATELLITES_MAX; i++) {
            CHECK(data.gps[i].number == 0, "broken GSV wrote satellite %d: %u", i, data.gps[i].number);
        }
        CHECK(data.gps_count == 64, "count %d", data.gps_count);
        nmea("GPGSV,4,4,16,13,1,2,3,14,4,5,6,15,7,8,9,16,10,11,12");
        nmea("GPGSV");
        nmea("GPGSV,1,1,03,07,10,020,30,08,11"); // the last group cut
        return true;
    case 3:
        read_data();
        CHECK(data.gps[12].number == 13 && data.gps[15].number == 16 && data.gps[15].snr == 12,
              "sentence 4: %u %u %d", data.gps[12].number, data.gps[15].number, data.gps[15].snr);
        CHECK(data.gps[0].number == 7 && data.gps[1].number == 0, "cut group: %u %u", data.gps[0].number,
              data.gps[1].number);
        // More fields than the parser keeps (24): the satellites within them only
        nmea("GPGSV,1,1,16,01,1,1,1,02,2,2,2,03,3,3,3,04,4,4,4,05,5,5,5,06,6,6,6,07,7,7,7");
        return true;
    case 4:
        read_data();
        CHECK(data.gps[0].number == 1 && data.gps[3].number == 4 && data.gps[4].number == 0, "long GSV: %u %u %u",
              data.gps[0].number, data.gps[3].number, data.gps[4].number);
        return false;
    }
    return false;
}

// Lines that are not NMEA sentences with a right checksum change nothing
static bool rejected(int s)
{
    char line[200];

    switch (s) {
    case 0:
        nmea("GPRMC,120000,A,4500.000,N,07500.000,W,000.0,000.0,191126,,");
        return true;
    case 1:
        read_data();
        CHECK(data.fix && data.latitude == 450000, "the first fix: %d %ld", data.fix, (long)data.latitude);
        feed_raw("$GPRMC,120001,A,4600.000,N,07500.000,W,000.0,000.0,191126,,*00\r\n"); // wrong checksum
        feed_raw("GPRMC,120001,A,4600.000,N,07500.000,W,000.0,000.0,191126,,*1F\r\n");  // no '$'
        feed_raw("$GPRMC,120001,A,4600.000,N,07500.000,W,000.0,000.0,191126,,\r\n");    // no checksum
        return true;
    case 2:
        read_data();
        CHECK(data.latitude == 450000, "a rejected line moved the position to %ld", (long)data.latitude);
        snprintf(line, sizeof(line), "$GPRMC,120001,A,4600.000,N,07500.000,W,000.0,000.0,191126,,*%X\r\n",
                 checksum("GPRMC,120001,A,4600.000,N,07500.000,W,000.0,000.0,191126,,") >> 4); // one digit
        feed_raw(line);
        feed_raw("$GPRMC,120001,A,4600.000,N,07500.000,W,000.0,000.0,191126,,*G1\r\n"); // not hex
        // Longer than a sentence (82): cut at the line buffer, its checksum wrong then
        nmea("GPRMC,120001,A,4600.0000000000000000000000000,N,07500.00000000000000000000000,W,000.0,000.0,191126,,");
        return true;
    case 3:
        read_data();
        CHECK(data.latitude == 450000, "a rejected line moved the position to %ld", (long)data.latitude);
        feed_raw("\r\n\r\n\n");
        feed_raw("$*00\r\n");
        nmea(",,,,,,,,,,,,");
        return true;
    case 4:
        read_data();
        CHECK(data.latitude == 450000 && data.fix, "empty lines: %ld", (long)data.latitude);
        nmea("GPXYZ,1,2,3");
        nmea("GP");
        nmea("GPRMC,120002,A"); // too few fields
        return true;
    case 5:
        read_data();
        CHECK(data.latitude == 450000 && data.fix, "short sentences: %ld %d", (long)data.latitude, data.fix);
        return false;
    }
    return false;
}

// A fix lost (V): no position, no speed, the status bar told each time the fix comes or goes
static bool fix_lost(int s)
{
    int32_t lat;
    int32_t lon;

    switch (s) {
    case 0:
        nmea("GPGSA,A,3,01,02,03,,,,,,,,,,2.0,1.0,1.5");
        nmea("GPRMC,120000,A,4500.000,N,07500.000,W,010.0,090.0,191126,,");
        return true;
    case 1:
        CHECK(gps_has_fix() && gps_events == 1, "fix: %d, %d events", gps_has_fix(), gps_events);
        nmea("GPRMC,120001,V,,,,,,,191126,,");
        return true;
    case 2:
        read_data();
        CHECK(!data.fix && !data.fix_3d && !data.has_position && !data.has_speed, "fix lost: %d %d %d %d", data.fix,
              data.fix_3d, data.has_position, data.has_speed);
        CHECK(!gps_has_fix() && !gps_position(&lat, &lon), "fix lost: gps_has_fix() / gps_position() true");
        CHECK(gps_events == 2, "fix lost: %d events", gps_events);
        nmea("GPGSA,A,1,,,,,,,,,,,,,,,");
        nmea("GPGGA,120002,,,,,0,00,,,M,,M,,");
        return true;
    case 3:
        read_data();
        CHECK(!data.fix_3d && !data.has_height, "no fix: 3D %d, height %d", data.fix_3d, data.has_height);
        nmea("GNGSA,A,2,01,02,,,,,,,,,,,2.0,1.0,1.5");
        nmea("GPRMC,120003,A,4500.000,N,07500.000,W,,,191126,,");
        return true;
    case 4:
        read_data();
        CHECK(data.fix && !data.fix_3d && !data.has_speed && data.speed_ckn == 0 && data.course_cdeg == 0,
              "2D fix without speed: fix %d 3D %d speed %d", data.fix, data.fix_3d, data.has_speed);
        CHECK(gps_events == 3, "fix back: %d events", gps_events);
        return false;
    }
    return false;
}

// The clock from RMC: with a fix, or before the clock was ever set; only when it is off
static bool clock_from_rmc(int s)
{
    switch (s) {
    case 0:
        clock_valid = true;
        clock_now = 1795128000;
        nmea("GPRMC,225446.00,V,,,,,,,191126,,"); // no fix, the clock valid: kept
        return true;
    case 1:
        CHECK(clock_sets == 0, "no fix, clock valid: clock set to %u", (unsigned)clock_now);
        nmea("GPRMC,225446.00,A,4916.450,N,12311.120,W,000.5,054.7,191126,020.3,E");
        return true;
    case 2:
        // 2026-11-19 22:54:46 UTC
        CHECK(clock_sets == 1 && clock_now == 1795128886, "fix: clock %u, expected 1795128886", (unsigned)clock_now);
        nmea("GPRMC,225446.00,A,4916.450,N,12311.120,W,000.5,054.7,191126,020.3,E"); // the same second
        return true;
    case 3:
        CHECK(clock_sets == 1, "the same second: set again");
        clock_valid = false;
        clock_now = 0;
        nmea("GPRMC,120000,V,,,,,,,290228,,"); // before a fix, the clock never set: 2028-02-29 12:00:00
        return true;
    case 4:
        CHECK(clock_sets == 2 && clock_now == 1835438400, "no fix, clock unset: clock %u, expected 1835438400",
              (unsigned)clock_now);
        nmea("GPRMC,235959,A,4916.450,N,12311.120,W,,,311225,,"); // 2025-12-31 23:59:59
        nmea("GPRMC,000000,A,4916.450,N,12311.120,W,,,010126,,"); // 2026-01-01 00:00:00
        return true;
    case 5:
        CHECK(clock_sets == 4 && clock_now == 1767225600, "new year: clock %u, expected 1767225600",
              (unsigned)clock_now);
        nmea("GPRMC,000000,A,4916.450,N,12311.120,W,,,010624,,"); // 2024: before any clock this radio had
        nmea("GPRMC,,A,4916.450,N,12311.120,W,,,,,");               // no time
        nmea("GPRMC,1200,A,4916.450,N,12311.120,W,,,0101,,");       // cut
        return true;
    case 6:
        CHECK(clock_sets == 4 && clock_now == 1767225600, "bad times set the clock to %u", (unsigned)clock_now);
        return false;
    }
    return false;
}

// A date after 2038 (int32 seconds): 2040-02-29 12:00:00 UTC, and the NMEA example's 23 March 94 read as 2094
static bool clock_2040(int s)
{
    switch (s) {
    case 0:
        nmea("GPRMC,120000,A,4916.450,N,12311.120,W,,,290240,,");
        return true;
    case 1:
        CHECK(clock_now == 2214129600UL, "2040-02-29 12:00:00: clock %u, expected 2214129600", (unsigned)clock_now);
        feed_raw("$GPRMC,123519,A,4807.038,N,01131.000,E,022.4,084.4,230394,003.1,W*6A\r\n");
        return true;
    case 2:
        CHECK(clock_now == 3920186119UL, "2094-03-23 12:35:19: clock %u, expected 3920186119", (unsigned)clock_now);
        return false;
    }
    return false;
}

// The settings' location follows the fix, only for moves of more than 100 / 100000 degree; south and west signed
static bool location(int s)
{
    switch (s) {
    case 0:
        settings.location_lat = 0x7F000000UL; // never set
        // 33 52.128' S = -33.86880, 151 12.558' E = 151.20930
        nmea("GPRMC,120000,A,3352.128,S,15112.558,E,,,191126,,");
        return true;
    case 1:
        read_data();
        CHECK(data.latitude == -338688 && data.longitude == 1512093, "position %ld %ld", (long)data.latitude,
              (long)data.longitude);
        CHECK(settings.location_lat == fixed(-3386880) && settings.location_lon == fixed(15120930) &&
                  settings_changes == 1,
              "location 0x%08X 0x%08X, %d changes", (unsigned)settings.location_lat, (unsigned)settings.location_lon,
              settings_changes);
        nmea("GPRMC,120001,A,3352.158,S,15112.558,E,,,191126,,"); // 0.030' = 50 / 100000 degree
        return true;
    case 2:
        CHECK(settings_changes == 1 && settings.location_lat == fixed(-3386880), "a 50 / 100000 move: %d changes",
              settings_changes);
        nmea("GPRMC,120002,A,3352.218,S,15112.558,E,,,191126,,"); // 0.090' = 150 / 100000 degree
        return true;
    case 3:
        CHECK(settings_changes == 2 && settings.location_lat == fixed(-3387030), "a 150 / 100000 move: %d changes, "
              "0x%08X", settings_changes, (unsigned)settings.location_lat);
        nmea("GPRMC,120003,A,3352.218,S,15112.648,W,,,191126,,"); // across: west
        return true;
    case 4:
        read_data();
        CHECK(data.longitude == -1512108 && settings.location_lon == fixed(-15121080) && settings_changes == 3,
              "west: %ld 0x%08X", (long)data.longitude, (unsigned)settings.location_lon);
        nmea("GPRMC,120004,A,0000.0012345,N,00000.6,E,,,191126,,"); // decimals beyond 5, then 1
        return true;
    case 5:
        read_data();
        CHECK(data.latitude == 0 && data.longitude == 100, "fine decimals: %ld %ld", (long)data.latitude,
              (long)data.longitude);
        nmea("GPRMC,120005,A,4500,N,07530,W,1,359.99,191126,,"); // no decimals; speed and course
        return true;
    case 6:
        read_data();
        CHECK(data.latitude == 450000 && data.longitude == -755000, "whole minutes: %ld %ld", (long)data.latitude,
              (long)data.longitude);
        CHECK(data.speed_ckn == 100 && data.course_cdeg == 35999, "speed %u, course %u", (unsigned)data.speed_ckn,
              data.course_cdeg);
        nmea("GPRMC,120006,A,4500,N,07530,W,0.123,360.0,191126,,");
        nmea("GPGGA,120006,4500,N,07530,W,1,05,1.0,-12.7,M,,M,,");
        return true;
    case 7:
        read_data();
        CHECK(data.speed_ckn == 12 && data.course_cdeg == 0, "speed %u, course 360: %u", (unsigned)data.speed_ckn,
              data.course_cdeg);
        CHECK(data.has_height && data.height_m == -12, "height %d", data.height_m);
        return false;
    }
    return false;
}

// The NMEA mode: valid sentences out of the cable as received, not while the cable link is busy
static bool nmea_out(int s)
{
    switch (s) {
    case 0:
        settings.gps = GPS_MODE_ON_NMEA;
        nmea("GPGSA,A,3,01,02,03,,,,,,,,,,2.0,1.0,1.5");
        feed_raw("$GPGSA,A,3*00\r\n");
        return true;
    case 1: {
        char expected[100];

        snprintf(expected, sizeof(expected), "$GPGSA,A,3,01,02,03,,,,,,,,,,2.0,1.0,1.5*%02X\r\n",
                 checksum("GPGSA,A,3,01,02,03,,,,,,,,,,2.0,1.0,1.5"));
        CHECK(strcmp(uart0_out, expected) == 0, "NMEA out: \"%s\"", uart0_out);
        uart0_length = 0;
        uart0_out[0] = 0;
        cable_busy = true;
        nmea("GPGSA,A,3,01,02,03,,,,,,,,,,2.0,1.0,1.5");
        return true;
    }
    case 2:
        CHECK(uart0_length == 0, "cable busy: \"%s\" sent", uart0_out);
        cable_busy = false;
        settings.gps = GPS_MODE_ON;
        nmea("GPGSA,A,3,01,02,03,,,,,,,,,,2.0,1.0,1.5");
        return true;
    case 3:
        CHECK(uart0_length == 0, "GPS on, not NMEA: \"%s\" sent", uart0_out);
        return false;
    }
    return false;
}

// Off in the settings: the module unpowered, nothing parsed; on and off again from the menu
static bool switched(int s)
{
    switch (s) {
    case 0:
        CHECK(power_level == 1 && !uart1_on, "GPS off at start: pin level %d, receive %d", power_level, uart1_on);
        nmea("GPRMC,120000,A,4500.000,N,07500.000,W,,,191126,,");
        return true;
    case 1:
        read_data();
        CHECK(!data.fix && !gps_has_fix(), "GPS off: a sentence was parsed");
        gps_set_enabled(true);
        CHECK(power_level == 0 && uart1_on, "GPS on: pin level %d, receive %d", power_level, uart1_on);
        nmea("GPRMC,120000,A,4500.000,N,07500.000,W,,,191126,,");
        return true;
    case 2:
        CHECK(gps_has_fix(), "GPS on: no fix");
        // Half a line, then off: the half line dropped, the data cleared
        feed_raw("$GPRMC,1200");
        gps_set_enabled(false);
        read_data();
        CHECK(!data.fix && !data.has_position && !gps_has_fix(), "GPS off: data kept");
        gps_set_enabled(true);
        nmea("GPGGA,120006,4500,N,07530,W,1,05,1.0,99.0,M,,M,,");
        return true;
    case 3:
        read_data();
        CHECK(data.has_height && data.height_m == 99 && !data.fix, "after on again: height %d", data.height_m);
        return false;
    }
    return false;
}

static const struct {
    const char *name;
    bool (*script)(int step);
    uint8_t gps_mode;
} scenarios[] = {
    {"published", published, GPS_MODE_ON},     {"satellites", satellites, GPS_MODE_ON},
    {"rejected", rejected, GPS_MODE_ON},       {"fix_lost", fix_lost, GPS_MODE_ON},
    {"clock", clock_from_rmc, GPS_MODE_ON},    {"clock_2040", clock_2040, GPS_MODE_ON},
    {"location", location, GPS_MODE_ON},
    {"nmea_out", nmea_out, GPS_MODE_ON_NMEA},  {"switched", switched, GPS_MODE_OFF},
};

int main(int argc, char **argv)
{
    setvbuf(stdout, NULL, _IONBF, 0); // each FAIL line out before a sanitizer stops it (_IOLBF: buffered on Windows)
    if (argc != 2) {
        printf("usage: %s <scenario>\n", argv[0]);
        return 2;
    }
    for (size_t i = 0; i < sizeof(scenarios) / sizeof(scenarios[0]); i++) {
        if (strcmp(argv[1], scenarios[i].name) == 0) {
            memset(&settings, 0, sizeof(settings));
            settings.gps = scenarios[i].gps_mode;
            settings.location_lat = 0x7F000000UL;
            clock_valid = true;
            clock_now = 1795000000;
            script = scenarios[i].script;
            gps_start();
            CHECK(task_fn != NULL && rx_handler != NULL, "gps_start(): no task or no UART handler");
            if (task_fn && rx_handler && (setjmp(task_exit) == 0)) {
                task_fn(NULL);
            }
            if (failures) {
                printf("%s: %d checks failed\n", argv[1], failures);
                return 1;
            }
            printf("%s: passed (%d steps)\n", argv[1], step);
            return 0;
        }
    }
    printf("unknown scenario %s\n", argv[1]);
    return 2;
}
