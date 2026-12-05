// The debug log (src/services/debug_log.c) on the production flash driver over the SPI flash simulator: its formatter
// against the C library's vsnprintf() for the conversions it supports, and the ring of sectors: a line's form, text
// going on after a power off, the oldest sector given up when the ring comes round, a capture's sector taken, stock
// data taken as free, a power cut, a full queue. A ring scenario writes the area to a file and the lines the owner's
// reader (tools/debug/debug_log.py, test_debug_log.py) must print from it.
#include <setjmp.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "FreeRTOS.h"
#include "queue.h"
#include "task.h"

#include "datetime.h"
#include "debug_log.h"
#include "flash.h"
#include "flashsim.h"
#include "systime.h"

static int failures;
static void check(const char *what, bool ok)
{
    if (!ok) {
        printf("FAIL %s\n", what);
        failures++;
    }
}

/* The clock */

static uint32_t now_ms;
static uint32_t utc;
volatile uint32_t systime_last_reset[7];
uint32_t systime_get_ms(void) { return now_ms; }
uint32_t datetime_now(void) { return utc; }
bool datetime_is_valid(void) { return utc >= 1767225600u; } // 2026
void datetime_to_fields(uint32_t seconds, datetime_fields_t *f)
{
    uint32_t days = seconds / 86400, in_day = seconds % 86400;
    int z = (int)days + 719468, era = z / 146097;
    unsigned doe = (unsigned)(z - era * 146097), yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153;
    f->day = (uint8_t)(doy - (153 * mp + 2) / 5 + 1);
    f->month = (uint8_t)(mp < 10 ? mp + 3 : mp - 9);
    f->year = (uint16_t)((int)yoe + era * 400 + (f->month <= 2));
    f->hour = (uint8_t)(in_day / 3600);
    f->minute = (uint8_t)(in_day / 60 % 60);
    f->second = (uint8_t)(in_day % 60);
}

/* FreeRTOS: the log's queue, and its task run here until the queue is empty */

static uint8_t *queue_items;
static UBaseType_t queue_size, queue_item, queue_count, queue_head;
static TaskFunction_t log_task;
static jmp_buf task_done;
// drain() starts the task again each time, so its own state (what it reported) starts again too: a scenario that
// needs it whole posts its next lines from when_empty, within one run
static void (*when_empty)(void);

QueueHandle_t xQueueGenericCreateStatic(const UBaseType_t length, const UBaseType_t size, uint8_t *storage,
                                        StaticQueue_t *buffer, const uint8_t type)
{
    (void)type;
    queue_items = storage;
    queue_size = length;
    queue_item = size;
    queue_count = queue_head = 0;
    return (QueueHandle_t)buffer;
}
BaseType_t xQueueGenericSend(QueueHandle_t q, const void *const item, TickType_t wait, const BaseType_t position)
{
    if (q == NULL) { // FreeRTOS's configASSERT(xQueue)
        printf("FAIL a line posted to no queue\n");
        exit(1);
    }
    (void)wait;
    (void)position;
    if (queue_count == queue_size) {
        return errQUEUE_FULL;
    }
    memcpy(&queue_items[((queue_head + queue_count) % queue_size) * queue_item], item, queue_item);
    queue_count++;
    return pdPASS;
}
BaseType_t xQueueReceive(QueueHandle_t q, void *const item, TickType_t wait)
{
    (void)q;
    (void)wait;
    if ((queue_count == 0) && when_empty) {
        void (*next)(void) = when_empty;
        when_empty = NULL;
        next();
    }
    if (queue_count == 0) {
        longjmp(task_done, 1); // the task would wait here: back to the test
    }
    memcpy(item, &queue_items[queue_head * queue_item], queue_item);
    queue_head = (queue_head + 1) % queue_size;
    queue_count--;
    return pdPASS;
}
BaseType_t xQueueSemaphoreTake(QueueHandle_t q, TickType_t wait)
{
    (void)q;
    (void)wait;
    return pdPASS;
}
TaskHandle_t xTaskCreateStatic(TaskFunction_t fn, const char *const name, const uint32_t depth, void *const arg,
                               UBaseType_t priority, StackType_t *const stack, StaticTask_t *const tcb)
{
    (void)name;
    (void)depth;
    (void)arg;
    (void)priority;
    (void)stack;
    log_task = fn;
    return (TaskHandle_t)tcb;
}

// The log task's turn: it writes what is queued, then would wait
static void drain(void)
{
    if (setjmp(task_done) == 0) {
        log_task(NULL);
    }
}

/* The area */

#define SECTOR(s) (&flashsim_memory[DEBUG_AREA_BASE + ((s) * FLASH_SECTOR_SIZE)])

static bool head_is(int s, uint32_t number, char kind)
{
    uint32_t n;
    memcpy(&n, SECTOR(s) + 4, 4);
    return (memcmp(SECTOR(s), "ODLG", 4) == 0) && (n == number) && (SECTOR(s)[8] == (uint8_t)kind);
}

// What the reader shows: the text sectors by number, each up to its first erased byte
static size_t read_log(char *out, size_t size)
{
    size_t n = 0;
    uint32_t last = 0;

    for (;;) {
        int best = -1;
        uint32_t best_number = 0;
        for (int s = 0; s < DEBUG_AREA_SECTORS; s++) {
            uint32_t number;
            memcpy(&number, SECTOR(s) + 4, 4);
            if ((memcmp(SECTOR(s), "ODLG", 4) == 0) && (SECTOR(s)[8] == 'T') && (number > last) &&
                ((best < 0) || (number < best_number))) {
                best = s;
                best_number = number;
            }
        }
        if (best < 0) {
            break;
        }
        for (int i = DEBUG_SECTOR_HEAD; (i < FLASH_SECTOR_SIZE) && (SECTOR(best)[i] != 0xFF) && (n + 1 < size); i++) {
            out[n++] = (char)SECTOR(best)[i];
        }
        last = best_number;
    }
    out[n] = '\0';
    return n;
}

static const char *dump_path, *expect_path;
static char expected[400 * 1024];
static size_t expected_length;

static void expect_line(const char *line)
{
    size_t n = strlen(line);
    if (expected_length + n + 1 < sizeof(expected)) {
        memcpy(&expected[expected_length], line, n);
        expected_length += n;
        expected[expected_length++] = '\n';
        expected[expected_length] = '\0';
    }
}

// The area and what the reader must print from it, for test_debug_log.py
static void dump(void)
{
    FILE *f;
    if (dump_path && (f = fopen(dump_path, "wb"))) {
        fwrite(SECTOR(0), 1, DEBUG_AREA_SECTORS * FLASH_SECTOR_SIZE, f);
        fclose(f);
    }
    if (expect_path && (f = fopen(expect_path, "wb"))) {
        fwrite(expected, 1, expected_length, f);
        fclose(f);
    }
}

static void power_on(void)
{
    check("the flash found", flash_init());
    debug_log_init();
}

/* ---- the scenarios ---- */

static char got[256], want[256];

static size_t fw(char *out, size_t size, const char *format, ...)
{
    va_list a;
    va_start(a, format);
    size_t n = debug_log_format(out, size, format, a);
    va_end(a);
    return n;
}

// The formatter against vsnprintf(): each conversion with flags, width, precision and size; cut to the buffer
static void format(void)
{
    struct {
        const char *format;
        long long value;
    } cases[] = {
        {"%d", 0},           {"%d", -1},         {"%i", 2147483647}, {"%d", -2147483647 - 1}, {"%5d", 42},
        {"%-5d|", 42},       {"%05d", -42},      {"%+d", 7},         {"% d", 7},             {"%+ d", 7},
        {"% +d", 7},         {"%.3d", 5},        {"%8.3d", -5},      {"%-08.3d|", 5},        {"%.0d", 0},
        {"%+.0d", 0},        {"%5.0d|", 0},      {"%u", 4294967295}, {"%x", 0xBEEF},         {"%X", 0xBEEF},
        {"%08x", 0xBEEF},    {"%o", 8},          {"%.0o", 0},        {"%hhd", 300},          {"%hhu", 300},
        {"%hd", 70000},      {"%hu", 70000},     {"%c", 'A'},        {"%3c|", 'A'},          {"%-3c|", 'A'},
        {"%%", 0},           {"a%%b%d", 1},
    };
    for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        char what[64];
        if ((strstr(cases[i].format, "hh") || strstr(cases[i].format, "h")) || (strchr(cases[i].format, 'c'))) {
            fw(got, sizeof(got), cases[i].format, (int)cases[i].value);
            snprintf(want, sizeof(want), cases[i].format, (int)cases[i].value);
        } else if (strchr(cases[i].format, 'u') || strchr(cases[i].format, 'x') || strchr(cases[i].format, 'X') ||
                   strchr(cases[i].format, 'o')) {
            fw(got, sizeof(got), cases[i].format, (unsigned)cases[i].value);
            snprintf(want, sizeof(want), cases[i].format, (unsigned)cases[i].value);
        } else {
            fw(got, sizeof(got), cases[i].format, (int)cases[i].value);
            snprintf(want, sizeof(want), cases[i].format, (int)cases[i].value);
        }
        snprintf(what, sizeof(what), "%s of %lld: \"%s\", printf \"%s\"", cases[i].format, cases[i].value, got, want);
        check(what, strcmp(got, want) == 0);
    }

    // the sizes, the extremes of each
    fw(got, sizeof(got), "%ld %lu %lld %llu %zu %zd", -2147483647L - 1, 4294967295UL, -9223372036854775807LL - 1,
       18446744073709551615ULL, (size_t)123456789, (ptrdiff_t)-5);
    snprintf(want, sizeof(want), "%ld %lu %lld %llu %zu %zd", -2147483647L - 1, 4294967295UL,
             -9223372036854775807LL - 1, 18446744073709551615ULL, (size_t)123456789, (ptrdiff_t)-5);
    check("l, ll, z at their extremes", strcmp(got, want) == 0);
    fw(got, sizeof(got), "%*d|%-*d|%*d|%.*d|%.*s|%10.3s|%-6s|", 6, 1, 4, 2, -4, 3, 3, 4, 2, "abc", "xyzw", "ab");
    snprintf(want, sizeof(want), "%*d|%-*d|%*d|%.*d|%.*s|%10.3s|%-6s|", 6, 1, 4, 2, -4, 3, 3, 4, 2, "abc", "xyzw",
             "ab");
    check("* widths and precisions, a negative width left aligned; strings cut", strcmp(got, want) == 0);
    fw(got, sizeof(got), "%.*d|%0*d", -1, 7, 5, -3);
    snprintf(want, sizeof(want), "%.*d|%0*d", -1, 7, 5, -3);
    check("a negative precision: none", strcmp(got, want) == 0);
    int x;
    fw(got, sizeof(got), "%p", (void *)&x);
    snprintf(want, sizeof(want), "0x%llx", (unsigned long long)(uintptr_t)&x); // printf's %p differs by C library
    check("a pointer: 0x and its hex", strcmp(got, want) == 0);
    fw(got, sizeof(got), "%s", (const char *)NULL);
    check("a NULL string: (null)", strcmp(got, "(null)") == 0);
    fw(got, sizeof(got), "a %f b %d", 3);
    check("no floating point: shown as written, the next argument not taken", strcmp(got, "a %f b 3") == 0);
    fw(got, sizeof(got), "end %");
    check("a % at the end", strcmp(got, "end %") == 0);

    // many at random (a fixed seed): one conversion each, the flags, width, precision and size as printf has them
    srand(20261205);
    for (int i = 0; i < 20000; i++) {
        static const char *const sizes[] = {"hh", "h", "", "l", "ll", "z"};
        static const char conversions[] = "diuxXocs";
        char f[32], *p = f;
        char c = conversions[rand() % 8];
        int size = rand() % 6;
        long long v = (long long)(((unsigned long long)rand() << 33) ^ ((unsigned long long)rand() << 11) ^
                                  (unsigned long long)rand());
        v = (rand() % 4 == 0) ? (v % 1000) : v;
        v = (rand() % 2) ? -v : v;
        int kept = 1 + rand() % 48;

        *p++ = '[';
        *p++ = '%';
        if (rand() % 4 == 0) *p++ = '-';
        if ((rand() % 4 == 0) && (c != 'c') && (c != 's')) *p++ = '0';
        if ((rand() % 5 == 0) && ((c == 'd') || (c == 'i'))) *p++ = '+';
        if ((rand() % 5 == 0) && ((c == 'd') || (c == 'i'))) *p++ = ' ';
        if (rand() % 2) p += sprintf(p, "%d", rand() % 25);
        if ((rand() % 3 == 0) && (c != 'c')) p += sprintf(p, ".%d", rand() % 22);
        if ((c != 'c') && (c != 's')) p += sprintf(p, "%s", sizes[size]);
        *p++ = c;
        *p++ = ']';
        *p = '\0';

        size_t n;
        if (c == 's') {
            static const char *const texts[] = {"", "a", "OpenDMR", "a much longer string of text"};
            const char *t = texts[rand() % 4];
            n = fw(got, (size_t)kept, f, t);
            snprintf(want, (size_t)kept, f, t);
        } else if (c == 'c') {
            int ch = 'A' + rand() % 26;
            n = fw(got, (size_t)kept, f, ch);
            snprintf(want, (size_t)kept, f, ch);
        } else if ((c == 'd') || (c == 'i')) {
            switch (size) {
                case 3: n = fw(got, (size_t)kept, f, (long)v); snprintf(want, (size_t)kept, f, (long)v); break;
                case 4: n = fw(got, (size_t)kept, f, v); snprintf(want, (size_t)kept, f, v); break;
                case 5: n = fw(got, (size_t)kept, f, (ptrdiff_t)v); snprintf(want, (size_t)kept, f, (ptrdiff_t)v); break;
                default: n = fw(got, (size_t)kept, f, (int)v); snprintf(want, (size_t)kept, f, (int)v); break;
            }
        } else {
            unsigned long long u = (unsigned long long)v;
            switch (size) {
                case 3: n = fw(got, (size_t)kept, f, (unsigned long)u); snprintf(want, (size_t)kept, f, (unsigned long)u); break;
                case 4: n = fw(got, (size_t)kept, f, u); snprintf(want, (size_t)kept, f, u); break;
                case 5: n = fw(got, (size_t)kept, f, (size_t)u); snprintf(want, (size_t)kept, f, (size_t)u); break;
                default: n = fw(got, (size_t)kept, f, (unsigned)u); snprintf(want, (size_t)kept, f, (unsigned)u); break;
            }
        }
        if ((strcmp(got, want) != 0) || (n != strlen(want))) {
            char what[200];
            snprintf(what, sizeof(what), "%s of %lld in %d bytes: \"%s\" (%zu), printf \"%s\"", f, v, kept, got, n,
                     want);
            check(what, false);
            if (failures > 10) {
                return;
            }
        }
    }
    check("size 0: nothing written, 0", fw(got, 0, "abc") == 0);
}

// Lines on an erased area: the first sector taken, numbered 1, text; each line "[s.mmm] file:line text"; ended by a
// newline; a newline or an 0xFF in the text turned into a space; cut at 120 bytes with its newline
static void ring_fresh(void)
{
    char line[200];

    flashsim_reset();
    power_on();
    now_ms = 12345;
    debug_log_line("radio.c", 42, "squelch %d, %s", 3, "open");
    now_ms = 60000;
    debug_log_line("dmr.c", 7, "two\nlines \xff here");
    debug_log_line("long.c", 1, "%s", "0123456789012345678901234567890123456789012345678901234567890123456789"
                                      "0123456789012345678901234567890123456789");
    drain();
    check("sector 0: ODLG, 1, text", head_is(0, 1, 'T'));
    check("only it", memcmp(SECTOR(1), "\xff\xff\xff\xff", 4) == 0);
    read_log(got, sizeof(got));
    snprintf(line, sizeof(line), "[12.345] radio.c:42 squelch 3, open\n[60.000] dmr.c:7 two lines   here\n");
    check("the lines, one each", strncmp(got, line, strlen(line)) == 0);
    const char *third = got + strlen(line);
    check("a long line cut at 120 with its newline", (strlen(third) == 120) && (third[119] == '\n') &&
                                                     (strncmp(third, "[60.000] long.c:1 0123", 22) == 0));
    expect_line("[12.345] radio.c:42 squelch 3, open");
    expect_line("[60.000] dmr.c:7 two lines   here");
    char cut[121];
    memcpy(cut, third, 119);
    cut[119] = '\0';
    expect_line(cut);
    dump();
}

// After a power off: the newest text sector found, the text goes on at its first erased byte, nothing erased
static void ring_continue(void)
{
    flashsim_reset();
    power_on();
    debug_log_line("a.c", 1, "before");
    drain();
    unsigned erases = flashsim_erases;
    power_on();
    debug_log_line("a.c", 2, "after");
    drain();
    check("no erase: the same sector goes on", (flashsim_erases == erases) && head_is(0, 1, 'T'));
    check("nothing in sector 1", SECTOR(1)[0] == 0xFF);
    read_log(got, sizeof(got));
    check("both lines, in order", strcmp(got, "[0.000] a.c:1 before\n[0.000] a.c:2 after\n") == 0);
    expect_line("[0.000] a.c:1 before");
    expect_line("[0.000] a.c:2 after");
    dump();
}

// More text than the ring holds: sectors taken in turn with rising numbers, the oldest erased for the newest; the
// reader shows the newest sectors' lines in order; after a power off the newest sector is found, not the lowest
static void ring_wrap(void)
{
    flashsim_reset();
    power_on();
    // 80 sectors of 4080 bytes; lines of 40 bytes: 102 a sector, 9000 lines: about 88 sectors
    for (int i = 0; i < 9000; i++) {
        debug_log_line("wrap.c", 1, "line %05d ........", i);
        drain();
    }
    int newest = -1;
    uint32_t top = 0;
    for (int s = 0; s < DEBUG_AREA_SECTORS; s++) {
        uint32_t n;
        memcpy(&n, SECTOR(s) + 4, 4);
        check("each sector ours, text", (memcmp(SECTOR(s), "ODLG", 4) == 0) && (SECTOR(s)[8] == 'T'));
        if (n > top) {
            top = n;
            newest = s;
        }
    }
    check("round once: the newest in a low sector", (newest >= 0) && (newest < 20) && (top > 80));
    uint32_t after;
    memcpy(&after, SECTOR((newest + 1) % DEBUG_AREA_SECTORS) + 4, 4);
    check("the next one the oldest", after == top - 79);
    static char all[400 * 1024];
    read_log(all, sizeof(all));
    check("the newest line last", strstr(all, "line 08999 ........\n") != NULL);
    check("the oldest given up", strstr(all, "line 00000 ") == NULL);
    char *p = strstr(all, "\n[0.000]"); // the oldest sector kept starts within a line: from the next whole one
    p = p ? p + 1 : all;
    int from = (strncmp(p, "[0.000] wrap.c:1 line ", 22) == 0) ? atoi(p + 22) : -1;
    bool in_order = (from > 0);
    for (int i = from; in_order && (i < 9000); i++) {
        char l[64];
        int n = snprintf(l, sizeof(l), "[0.000] wrap.c:1 line %05d ........\n", i);
        in_order = (strncmp(p, l, (size_t)n) == 0);
        p += n;
    }
    check("every line from the oldest kept to the newest, in order", in_order && (*p == '\0'));

    power_on();
    debug_log_line("wrap.c", 2, "after the power off");
    drain();
    read_log(all, sizeof(all));
    size_t n = strlen(all);
    check("after a power off: after the newest line", (n > 40) &&
                                                      (strcmp(&all[n - 37], "[0.000] wrap.c:2 after the power off\n") == 0));
    memcpy(expected, all, strlen(all) + 1); // the reader: all of it, the part line first
    expected_length = strlen(all);
    dump();
}

// A capture's sector: the ring's next, its head given; when the ring comes round to the text sector the text goes on
// in a new one, not over the capture
static void ring_capture(void)
{
    uint8_t head[DEBUG_SECTOR_HEAD];

    flashsim_reset();
    power_on();
    debug_log_line("c.c", 1, "text first");
    drain();
    uint32_t a = debug_log_take_sector('C', head);
    check("the next sector, 1", a == DEBUG_AREA_BASE + FLASH_SECTOR_SIZE);
    check("its head: ODLG, 2, capture", (memcmp(head, "ODLG", 4) == 0) && (head[4] == 2) && (head[8] == 'C'));
    flash_erase_sector_raw(a);
    flash_program_raw(a, head, sizeof(head));
    for (int i = 0; i < DEBUG_AREA_SECTORS - 1; i++) { // round to sector 0, the text's
        a = debug_log_take_sector('C', head);
        flash_erase_sector_raw(a);
        flash_program_raw(a, head, sizeof(head));
        memset(got, 0xAA, 64);
        flash_program_raw(a + DEBUG_SECTOR_HEAD, (const uint8_t *)got, 64); // capture data
    }
    check("the capture over the text sector", head_is(0, 81, 'C'));
    debug_log_line("c.c", 2, "text after");
    drain();
    check("the text in a new sector, not the capture's", head_is(1, 82, 'T') && (SECTOR(0)[8] == 'C'));
    read_log(got, sizeof(got));
    check("the reader: the text only", strcmp(got, "[0.000] c.c:2 text after\n") == 0);
    expect_line("[0.000] c.c:2 text after");

    power_on(); // the newest is the text sector 1: the next taken is 2
    a = debug_log_take_sector('C', head);
    check("after a power off: the sector after the newest", (a == DEBUG_AREA_BASE + 2 * FLASH_SECTOR_SIZE) &&
                                                             (head[4] == 83));
    flash_erase_sector_raw(a);
    flash_program_raw(a, head, sizeof(head));
    power_on(); // the newest now a capture (2), the newest text 1: the text goes on in 1, the capture left alone
    debug_log_line("c.c", 3, "text again");
    drain();
    check("the text on in its own sector, not the newer capture's", (SECTOR(2)[DEBUG_SECTOR_HEAD] == 0xFF) &&
                                                                     head_is(2, 83, 'C'));
    read_log(got, sizeof(got));
    check("the reader: both text lines", strcmp(got, "[0.000] c.c:2 text after\n[0.000] c.c:3 text again\n") == 0);
    expect_line("[0.000] c.c:3 text again");
    dump();
}

// Stock data in the area (no mark): free. Sectors of ours among it: the ring goes on after the newest
static void ring_stock(void)
{
    flashsim_reset();
    for (int s = 0; s < DEBUG_AREA_SECTORS; s++) {
        memset(SECTOR(s), 0x5A + s, FLASH_SECTOR_SIZE);
    }
    power_on();
    debug_log_line("s.c", 1, "on stock data");
    drain();
    check("stock data: free, sector 0 taken, numbered 1", head_is(0, 1, 'T'));
    check("the sector erased before its text", SECTOR(0)[DEBUG_SECTOR_HEAD + 40] == 0xFF);

    memcpy(SECTOR(40), "ODLG\x07\x00\x00\x00T", 9); // ours, newer: full of stock bytes after its head
    power_on();
    debug_log_line("s.c", 2, "after 40");
    drain();
    check("a full newest text sector: the next one taken, numbered 8", head_is(41, 8, 'T'));
    expect_line("[0.000] s.c:2 after 40");
    memset(SECTOR(40), 0xFF, FLASH_SECTOR_SIZE); // not a text sector the reader would show
    memset(SECTOR(0), 0xFF, FLASH_SECTOR_SIZE);
    dump();
}

// The power cut while a text sector is being taken (erased, its head not yet written): the line lost, the next start
// takes that sector again
static void ring_power_cut(void)
{
    flashsim_reset();
    power_on();
    debug_log_line("p.c", 1, "kept");
    drain();
    // fill sector 0 until the next line runs past its end
    const char *fill = "fill ..................................................";
    int line = (int)strlen("[0.000] p.c:2 ") + (int)strlen(fill) + 1;
    int at = 0;
    for (;;) {
        at = DEBUG_SECTOR_HEAD;
        while ((at < FLASH_SECTOR_SIZE) && (SECTOR(0)[at] != 0xFF)) {
            at++;
        }
        if (FLASH_SECTOR_SIZE - at < line) {
            break;
        }
        debug_log_line("p.c", 2, "%s", fill);
        drain();
    }
    // the power goes after sector 0's last bytes (a program a page) and the erase of sector 1, before its head
    int programs = 0;
    for (int b = at; b < FLASH_SECTOR_SIZE; b = (b / FLASH_PAGE_SIZE + 1) * FLASH_PAGE_SIZE) {
        programs++;
    }
    for (int b = at; b < FLASH_SECTOR_SIZE; b++) {
        SECTOR(1)[b - at] = 0x00; // sector 1 not erased: the erase must happen to clear it
    }
    flashsim_ops_left = programs + 1;
    debug_log_line("p.c", 2, "%s", fill);
    drain();
    check("sector 0 full, sector 1 erased with no head", (SECTOR(0)[FLASH_SECTOR_SIZE - 1] != 0xFF) &&
                                                         (SECTOR(1)[0] == 0xFF) && (SECTOR(1)[DEBUG_SECTOR_HEAD] == 0xFF));
    flashsim_ops_left = -1;
    power_on();
    debug_log_line("p.c", 4, "after the cut");
    drain();
    check("sector 1 taken again, numbered 2", head_is(1, 2, 'T'));
    static char all[8192];
    size_t n = read_log(all, sizeof(all));
    check("the first line kept", strncmp(all, "[0.000] p.c:1 kept\n", 19) == 0);
    const char *next = "[0.000] p.c:4 after the cut\n";
    size_t k = strlen(next);
    check("the line cut by the power: its start kept, the next line after it", (n > k + 1) &&
                                                                              (strcmp(&all[n - k], next) == 0) &&
                                                                              (all[n - k - 1] != '\n'));
    memcpy(expected, all, n + 1);
    expected_length = n;
    dump();
}

static void later(void) { debug_log_line("q.c", 99, "later"); }

// More lines at once than the queue holds (16): the rest dropped and counted; the task says how many, once, as a
// line of its own queued after those already there
static void queue_full(void)
{
    flashsim_reset();
    power_on();
    for (int i = 0; i < 20; i++) {
        debug_log_line("q.c", i, "burst %d", i);
    }
    when_empty = later;
    drain();
    static char all[8192];
    read_log(all, sizeof(all));
    check("the first 16 written", (strstr(all, "q.c:15 burst 15\n") != NULL) && (strstr(all, "burst 16") == NULL));
    char *drop = strstr(all, "] debug_log.c:");
    check("4 lines dropped, said", strstr(all, " 4 lines dropped (the queue was full)\n") != NULL);
    check("after the lines queued before it, before the next", drop && (drop > strstr(all, "burst 15\n")) &&
                                                                (drop < strstr(all, "later\n")));
    check("said once", drop && strchr(drop, '\n') && (strstr(strchr(drop, '\n'), "lines dropped") == NULL));
}

// The start's lines: the version, the clock, the reset record of ours when there is one. A line before the log is
// made (flash.c's own, at its start): nothing, not kept for later
static void start(void)
{
    flashsim_reset();
    debug_log_line("early.c", 1, "before the log");
    power_on();
    utc = 1775822400u + 3723; // 2026-04-10 13:02:03
    debug_log_start();
    drain();
    static char all[8192];
    read_log(all, sizeof(all));
    check("the version line first", strncmp(all, "[0.000] debug_log.c:", 20) == 0 && strstr(all, "start: OpenDMR ") &&
                                    (strstr(all, "early.c") == NULL) && (strstr(all, "dropped") == NULL));
    check("the clock", strstr(all, "clock: 2026-04-10 13:02:03 UTC\n") != NULL);
    check("no reset record: no line", strstr(all, "reset") == NULL);
    systime_last_reset[1] = 0x2A; // words after the first: not a record without it
    debug_log_start();
    drain();
    read_log(all, sizeof(all));
    check("no record mark: no line", strstr(all, "reset") == NULL);

    utc = 0;
    systime_last_reset[0] = 1;
    systime_last_reset[1] = 0x2A;
    systime_last_reset[2] = 0xDEADBEEF;
    debug_log_start();
    drain();
    read_log(all, sizeof(all));
    check("the clock not set", strstr(all, "clock: not set\n") != NULL);
    check("the reset record", strstr(all, "a reset of ours: what 0x2a, deadbeef 00000000 00000000 00000000\n") != NULL);
}

static const struct {
    const char *name;
    void (*run)(void);
} scenarios[] = {
    {"format", format},         {"ring_fresh", ring_fresh},         {"ring_continue", ring_continue},
    {"ring_wrap", ring_wrap},   {"ring_capture", ring_capture},     {"ring_stock", ring_stock},
    {"ring_power_cut", ring_power_cut}, {"queue_full", queue_full}, {"start", start},
};

int main(int argc, char **argv)
{
    if (argc < 2) {
        return 2;
    }
    dump_path = (argc > 2) ? argv[2] : NULL;
    expect_path = (argc > 3) ? argv[3] : NULL;
    for (unsigned i = 0; i < sizeof(scenarios) / sizeof(scenarios[0]); i++) {
        if (strcmp(scenarios[i].name, argv[1]) == 0) {
            scenarios[i].run();
            printf("END %d\n", failures);
            return failures ? 1 : 0;
        }
    }
    printf("no scenario %s\n", argv[1]);
    return 2;
}
