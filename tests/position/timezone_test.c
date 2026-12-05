// The automatic timezone (src/services/timezone_db.c), PC test: the database the firmware embeds
// (src/services/timezone-data/tzdb.bin) asked for the UTC offset at a place and time. The expected offsets come from
// Python's zoneinfo with IANA tzdb 2026f, the release tzdb.bin was built from; each place is a city well inside its
// zone, not on a border or a coast (the grid is 0.125 degree). The CRC32 here is written out, not crc.c's.
// pytest -k timezone, or: ./position_timezone <scenario> (from the repository root)
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "timezone_db.h"

#define DB_PATH     "src/services/timezone-data/tzdb.bin"
#define HEADER_SIZE 28
#define DB_START    1767225600u // 2026-01-01 00:00 UTC
#define DB_END      2240611200u // 2041-01-01 00:00 UTC, the first second not covered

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

static uint8_t db[64 * 1024];
static uint8_t *work; // malloc'd to the database's size: the sanitizer sees a read past its end
static uint32_t db_size;

static void load(void)
{
    FILE *f = fopen(DB_PATH, "rb");

    if (!f) {
        printf("FAIL setup: %s not found (run from the repository root)\n", DB_PATH);
        exit(1);
    }
    db_size = (uint32_t)fread(db, 1, sizeof(db), f);
    fclose(f);
    if ((db_size <= HEADER_SIZE) || (db_size == sizeof(db))) {
        printf("FAIL setup: %s is %u bytes\n", DB_PATH, (unsigned)db_size);
        exit(1);
    }
    work = malloc(db_size);
    if (!work) {
        exit(1);
    }
}

static uint32_t rd32(const uint8_t *p)
{
    return p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void wr32(uint8_t *p, uint32_t v)
{
    for (int i = 0; i < 4; i++) {
        p[i] = (uint8_t)(v >> (8 * i));
    }
}

// CRC-32 as zip: reflected 0xEDB88320, all ones in and out
static uint32_t crc32_ieee(const uint8_t *data, uint32_t length)
{
    static uint32_t table[256];

    if (!table[1]) {
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t c = i;

            for (int k = 0; k < 8; k++) {
                c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            }
            table[i] = c;
        }
    }
    uint32_t crc = 0xFFFFFFFFu;
    for (uint32_t i = 0; i < length; i++) {
        crc = table[(crc ^ data[i]) & 0xFF] ^ (crc >> 8);
    }
    return ~crc;
}

// work[] after a change to its payload: the CRC made right again, so the change gets past the check
static void reseal(void)
{
    wr32(work + 24, crc32_ieee(work + HEADER_SIZE, db_size - HEADER_SIZE));
}

typedef struct {
    const char *name;
    int32_t latitude_e5;
    int32_t longitude_e5;
    uint32_t utc;
    int32_t seconds;
} place_t;

// Midwinter and midsummer in 2026 and 2033, the last second covered, and each change of offset in 2026 and 2040 with
// the second before it. Urumqi: the database gives mainland China's official UTC+8 (Asia/Shanghai).
static const place_t places[] = {
    {"Chicago", 4188000, -8763000, 1768435200u, -21600}, // 2026-01-15 00:00:00 UTC
    {"Chicago", 4188000, -8763000, 1784073600u, -18000}, // 2026-07-15 00:00:00 UTC
    {"Chicago", 4188000, -8763000, 1989360000u, -21600}, // 2033-01-15 00:00:00 UTC
    {"Chicago", 4188000, -8763000, 2004998400u, -18000}, // 2033-07-15 00:00:00 UTC
    {"Chicago", 4188000, -8763000, 2240611199u, -21600}, // 2040-12-31 23:59:59 UTC
    {"Chicago", 4188000, -8763000, 1772956799u, -21600}, // 2026-03-08 07:59:59 UTC
    {"Chicago", 4188000, -8763000, 1772956800u, -18000}, // 2026-03-08 08:00:00 UTC
    {"Chicago", 4188000, -8763000, 1793516399u, -18000}, // 2026-11-01 06:59:59 UTC
    {"Chicago", 4188000, -8763000, 1793516400u, -21600}, // 2026-11-01 07:00:00 UTC
    {"Chicago", 4188000, -8763000, 2215065599u, -21600}, // 2040-03-11 07:59:59 UTC
    {"Chicago", 4188000, -8763000, 2215065600u, -18000}, // 2040-03-11 08:00:00 UTC
    {"Chicago", 4188000, -8763000, 2235625199u, -18000}, // 2040-11-04 06:59:59 UTC
    {"Chicago", 4188000, -8763000, 2235625200u, -21600}, // 2040-11-04 07:00:00 UTC
    {"Sao Paulo", -2355000, -4663000, 1768435200u, -10800}, // 2026-01-15 00:00:00 UTC
    {"Sao Paulo", -2355000, -4663000, 1784073600u, -10800}, // 2026-07-15 00:00:00 UTC
    {"Sao Paulo", -2355000, -4663000, 1989360000u, -10800}, // 2033-01-15 00:00:00 UTC
    {"Sao Paulo", -2355000, -4663000, 2004998400u, -10800}, // 2033-07-15 00:00:00 UTC
    {"Sao Paulo", -2355000, -4663000, 2240611199u, -10800}, // 2040-12-31 23:59:59 UTC
    {"St Johns", 4756000, -5271000, 1768435200u, -12600}, // 2026-01-15 00:00:00 UTC
    {"St Johns", 4756000, -5271000, 1784073600u, -9000}, // 2026-07-15 00:00:00 UTC
    {"St Johns", 4756000, -5271000, 1989360000u, -12600}, // 2033-01-15 00:00:00 UTC
    {"St Johns", 4756000, -5271000, 2004998400u, -9000}, // 2033-07-15 00:00:00 UTC
    {"St Johns", 4756000, -5271000, 2240611199u, -12600}, // 2040-12-31 23:59:59 UTC
    {"St Johns", 4756000, -5271000, 1772947799u, -12600}, // 2026-03-08 05:29:59 UTC
    {"St Johns", 4756000, -5271000, 1772947800u, -9000}, // 2026-03-08 05:30:00 UTC
    {"St Johns", 4756000, -5271000, 1793507399u, -9000}, // 2026-11-01 04:29:59 UTC
    {"St Johns", 4756000, -5271000, 1793507400u, -12600}, // 2026-11-01 04:30:00 UTC
    {"St Johns", 4756000, -5271000, 2215056599u, -12600}, // 2040-03-11 05:29:59 UTC
    {"St Johns", 4756000, -5271000, 2215056600u, -9000}, // 2040-03-11 05:30:00 UTC
    {"St Johns", 4756000, -5271000, 2235616199u, -9000}, // 2040-11-04 04:29:59 UTC
    {"St Johns", 4756000, -5271000, 2235616200u, -12600}, // 2040-11-04 04:30:00 UTC
    {"London", 5151000, -13000, 1768435200u, 0}, // 2026-01-15 00:00:00 UTC
    {"London", 5151000, -13000, 1784073600u, 3600}, // 2026-07-15 00:00:00 UTC
    {"London", 5151000, -13000, 1989360000u, 0}, // 2033-01-15 00:00:00 UTC
    {"London", 5151000, -13000, 2004998400u, 3600}, // 2033-07-15 00:00:00 UTC
    {"London", 5151000, -13000, 2240611199u, 0}, // 2040-12-31 23:59:59 UTC
    {"London", 5151000, -13000, 1774745999u, 0}, // 2026-03-29 00:59:59 UTC
    {"London", 5151000, -13000, 1774746000u, 3600}, // 2026-03-29 01:00:00 UTC
    {"London", 5151000, -13000, 1792889999u, 3600}, // 2026-10-25 00:59:59 UTC
    {"London", 5151000, -13000, 1792890000u, 0}, // 2026-10-25 01:00:00 UTC
    {"London", 5151000, -13000, 2216249999u, 0}, // 2040-03-25 00:59:59 UTC
    {"London", 5151000, -13000, 2216250000u, 3600}, // 2040-03-25 01:00:00 UTC
    {"London", 5151000, -13000, 2234998799u, 3600}, // 2040-10-28 00:59:59 UTC
    {"London", 5151000, -13000, 2234998800u, 0}, // 2040-10-28 01:00:00 UTC
    {"New Delhi", 2861000, 7721000, 1768435200u, 19800}, // 2026-01-15 00:00:00 UTC
    {"New Delhi", 2861000, 7721000, 1784073600u, 19800}, // 2026-07-15 00:00:00 UTC
    {"New Delhi", 2861000, 7721000, 1989360000u, 19800}, // 2033-01-15 00:00:00 UTC
    {"New Delhi", 2861000, 7721000, 2004998400u, 19800}, // 2033-07-15 00:00:00 UTC
    {"New Delhi", 2861000, 7721000, 2240611199u, 19800}, // 2040-12-31 23:59:59 UTC
    {"Kathmandu", 2772000, 8532000, 1768435200u, 20700}, // 2026-01-15 00:00:00 UTC
    {"Kathmandu", 2772000, 8532000, 1784073600u, 20700}, // 2026-07-15 00:00:00 UTC
    {"Kathmandu", 2772000, 8532000, 1989360000u, 20700}, // 2033-01-15 00:00:00 UTC
    {"Kathmandu", 2772000, 8532000, 2004998400u, 20700}, // 2033-07-15 00:00:00 UTC
    {"Kathmandu", 2772000, 8532000, 2240611199u, 20700}, // 2040-12-31 23:59:59 UTC
    {"Urumqi", 4383000, 8762000, 1768435200u, 28800}, // 2026-01-15 00:00:00 UTC
    {"Urumqi", 4383000, 8762000, 1784073600u, 28800}, // 2026-07-15 00:00:00 UTC
    {"Urumqi", 4383000, 8762000, 1989360000u, 28800}, // 2033-01-15 00:00:00 UTC
    {"Urumqi", 4383000, 8762000, 2004998400u, 28800}, // 2033-07-15 00:00:00 UTC
    {"Urumqi", 4383000, 8762000, 2240611199u, 28800}, // 2040-12-31 23:59:59 UTC
    {"Sydney", -3387000, 15121000, 1768435200u, 39600}, // 2026-01-15 00:00:00 UTC
    {"Sydney", -3387000, 15121000, 1784073600u, 36000}, // 2026-07-15 00:00:00 UTC
    {"Sydney", -3387000, 15121000, 1989360000u, 39600}, // 2033-01-15 00:00:00 UTC
    {"Sydney", -3387000, 15121000, 2004998400u, 36000}, // 2033-07-15 00:00:00 UTC
    {"Sydney", -3387000, 15121000, 2240611199u, 39600}, // 2040-12-31 23:59:59 UTC
    {"Sydney", -3387000, 15121000, 1775318399u, 39600}, // 2026-04-04 15:59:59 UTC
    {"Sydney", -3387000, 15121000, 1775318400u, 36000}, // 2026-04-04 16:00:00 UTC
    {"Sydney", -3387000, 15121000, 1791043199u, 36000}, // 2026-10-03 15:59:59 UTC
    {"Sydney", -3387000, 15121000, 1791043200u, 39600}, // 2026-10-03 16:00:00 UTC
    {"Sydney", -3387000, 15121000, 2216822399u, 39600}, // 2040-03-31 15:59:59 UTC
    {"Sydney", -3387000, 15121000, 2216822400u, 36000}, // 2040-03-31 16:00:00 UTC
    {"Sydney", -3387000, 15121000, 2233151999u, 36000}, // 2040-10-06 15:59:59 UTC
    {"Sydney", -3387000, 15121000, 2233152000u, 39600}, // 2040-10-06 16:00:00 UTC
    {"Lord Howe", -3155000, 15908000, 1768435200u, 39600}, // 2026-01-15 00:00:00 UTC
    {"Lord Howe", -3155000, 15908000, 1784073600u, 37800}, // 2026-07-15 00:00:00 UTC
    {"Lord Howe", -3155000, 15908000, 1989360000u, 39600}, // 2033-01-15 00:00:00 UTC
    {"Lord Howe", -3155000, 15908000, 2004998400u, 37800}, // 2033-07-15 00:00:00 UTC
    {"Lord Howe", -3155000, 15908000, 2240611199u, 39600}, // 2040-12-31 23:59:59 UTC
    {"Lord Howe", -3155000, 15908000, 1775314799u, 39600}, // 2026-04-04 14:59:59 UTC
    {"Lord Howe", -3155000, 15908000, 1775314800u, 37800}, // 2026-04-04 15:00:00 UTC
    {"Lord Howe", -3155000, 15908000, 1791041399u, 37800}, // 2026-10-03 15:29:59 UTC
    {"Lord Howe", -3155000, 15908000, 1791041400u, 39600}, // 2026-10-03 15:30:00 UTC
    {"Lord Howe", -3155000, 15908000, 2216818799u, 39600}, // 2040-03-31 14:59:59 UTC
    {"Lord Howe", -3155000, 15908000, 2216818800u, 37800}, // 2040-03-31 15:00:00 UTC
    {"Lord Howe", -3155000, 15908000, 2233150199u, 37800}, // 2040-10-06 15:29:59 UTC
    {"Lord Howe", -3155000, 15908000, 2233150200u, 39600}, // 2040-10-06 15:30:00 UTC
    {"Eucla", -3168000, 12888000, 1768435200u, 31500}, // 2026-01-15 00:00:00 UTC
    {"Eucla", -3168000, 12888000, 1784073600u, 31500}, // 2026-07-15 00:00:00 UTC
    {"Eucla", -3168000, 12888000, 1989360000u, 31500}, // 2033-01-15 00:00:00 UTC
    {"Eucla", -3168000, 12888000, 2004998400u, 31500}, // 2033-07-15 00:00:00 UTC
    {"Eucla", -3168000, 12888000, 2240611199u, 31500}, // 2040-12-31 23:59:59 UTC
    {"Chatham", -4395000, -17655000, 1768435200u, 49500}, // 2026-01-15 00:00:00 UTC
    {"Chatham", -4395000, -17655000, 1784073600u, 45900}, // 2026-07-15 00:00:00 UTC
    {"Chatham", -4395000, -17655000, 1989360000u, 49500}, // 2033-01-15 00:00:00 UTC
    {"Chatham", -4395000, -17655000, 2004998400u, 45900}, // 2033-07-15 00:00:00 UTC
    {"Chatham", -4395000, -17655000, 2240611199u, 49500}, // 2040-12-31 23:59:59 UTC
    {"Chatham", -4395000, -17655000, 1775311199u, 49500}, // 2026-04-04 13:59:59 UTC
    {"Chatham", -4395000, -17655000, 1775311200u, 45900}, // 2026-04-04 14:00:00 UTC
    {"Chatham", -4395000, -17655000, 1790431199u, 45900}, // 2026-09-26 13:59:59 UTC
    {"Chatham", -4395000, -17655000, 1790431200u, 49500}, // 2026-09-26 14:00:00 UTC
    {"Chatham", -4395000, -17655000, 2216815199u, 49500}, // 2040-03-31 13:59:59 UTC
    {"Chatham", -4395000, -17655000, 2216815200u, 45900}, // 2040-03-31 14:00:00 UTC
    {"Chatham", -4395000, -17655000, 2232539999u, 45900}, // 2040-09-29 13:59:59 UTC
    {"Chatham", -4395000, -17655000, 2232540000u, 49500}, // 2040-09-29 14:00:00 UTC
    {"Kiritimati", 187000, -15740000, 1768435200u, 50400}, // 2026-01-15 00:00:00 UTC
    {"Kiritimati", 187000, -15740000, 1784073600u, 50400}, // 2026-07-15 00:00:00 UTC
    {"Kiritimati", 187000, -15740000, 1989360000u, 50400}, // 2033-01-15 00:00:00 UTC
    {"Kiritimati", 187000, -15740000, 2004998400u, 50400}, // 2033-07-15 00:00:00 UTC
    {"Kiritimati", 187000, -15740000, 2240611199u, 50400}, // 2040-12-31 23:59:59 UTC
    {"Casablanca", 3357000, -759000, 1768435200u, 3600}, // 2026-01-15 00:00:00 UTC
    {"Casablanca", 3357000, -759000, 1784073600u, 3600}, // 2026-07-15 00:00:00 UTC
    {"Casablanca", 3357000, -759000, 1989360000u, 0}, // 2033-01-15 00:00:00 UTC
    {"Casablanca", 3357000, -759000, 2004998400u, 0}, // 2033-07-15 00:00:00 UTC
    {"Casablanca", 3357000, -759000, 2240611199u, 0}, // 2040-12-31 23:59:59 UTC
    {"Casablanca", 3357000, -759000, 1771120799u, 3600}, // 2026-02-15 01:59:59 UTC
    {"Casablanca", 3357000, -759000, 1771120800u, 0}, // 2026-02-15 02:00:00 UTC
    {"Casablanca", 3357000, -759000, 1774144799u, 0}, // 2026-03-22 01:59:59 UTC
    {"Casablanca", 3357000, -759000, 1774144800u, 3600}, // 2026-03-22 02:00:00 UTC
    {"Casablanca", 3357000, -759000, 1789865999u, 3600}, // 2026-09-20 00:59:59 UTC
    {"Casablanca", 3357000, -759000, 1789866000u, 0}, // 2026-09-20 01:00:00 UTC
};

#define N(a) (sizeof(a) / sizeof((a)[0]))

static bool lookup(uint32_t utc, int32_t latitude_e5, int32_t longitude_e5, int32_t *seconds)
{
    *seconds = 0x7FFFFFFF;
    return timezone_db_offset(utc, latitude_e5, longitude_e5, seconds);
}

static void check_places(const char *when)
{
    for (size_t i = 0; i < N(places); i++) {
        const place_t *p = &places[i];
        int32_t seconds;
        bool found = lookup(p->utc, p->latitude_e5, p->longitude_e5, &seconds);

        CHECK(found && (seconds == p->seconds), "%s: %s at %u is %s %d s, expected %d s", when, p->name,
              (unsigned)p->utc, found ? "found" : "not found,", (int)seconds, (int)p->seconds);
    }
}

static void scenario_offsets(void)
{
    timezone_db_init(db, db_size);
    check_places("offsets");
}

// The covered years: from the start, not the second before it; up to the exclusive end
static void scenario_window(void)
{
    const int32_t lat = 4188000, lon = -8763000; // Chicago
    int32_t seconds;

    timezone_db_init(db, db_size);
    CHECK(!lookup(DB_START - 1, lat, lon, &seconds), "window: the second before 2026 found (%d s)", (int)seconds);
    CHECK(lookup(DB_START, lat, lon, &seconds) && (seconds == -21600), "window: 2026-01-01 00:00 is %d s",
          (int)seconds);
    CHECK(lookup(DB_END - 1, lat, lon, &seconds) && (seconds == -21600), "window: the last second is %d s",
          (int)seconds);
    CHECK(!lookup(DB_END, lat, lon, &seconds), "window: 2041-01-01 00:00 found (%d s)", (int)seconds);
    CHECK(!lookup(0, lat, lon, &seconds), "window: an unset clock (0) found (%d s)", (int)seconds);
    CHECK(!lookup(0xFFFFFFFFu, lat, lon, &seconds), "window: 0xFFFFFFFF found (%d s)", (int)seconds);
}

static void scenario_coordinates(void)
{
    const uint32_t t = 1768435200u; // 2026-01-15
    int32_t a, b;
    bool fa, fb;

    timezone_db_init(db, db_size);
    // the first lookup after the start: the grid's first cell (90 S 180 W, Antarctica on New Zealand time, +13 in
    // January), not taken for the empty "last cell" the start leaves
    CHECK(lookup(t, -9000000, -18000000, &a) && (a == 46800), "coordinates: 90 S 180 W first is %d s", (int)a);
    // outside the earth: refused, also where the nearest cell is land
    CHECK(!lookup(t, 9000001, 0, &a), "coordinates: latitude 90.00001 found");
    CHECK(!lookup(t, -9000001, 0, &a), "coordinates: latitude -90.00001 found (%d s)", (int)a);
    CHECK(!lookup(t, 6600000, 18000001, &a), "coordinates: 66 N 180.00001 E found (%d s)", (int)a);
    CHECK(!lookup(t, 6600000, -18000001, &a), "coordinates: 66 N 180.00001 W found (%d s)", (int)a);
    CHECK(!lookup(t, INT32_MIN, INT32_MIN, &a), "coordinates: INT32_MIN found");
    CHECK(!lookup(t, INT32_MAX, INT32_MAX, &a), "coordinates: INT32_MAX found");
    // the open ocean has no zone
    CHECK(!lookup(t, 0, -14000000, &a), "coordinates: the Pacific at 0 N 140 W found (%d s)", (int)a);
    CHECK(!lookup(t, 3000000, -4000000, &a), "coordinates: the Atlantic at 30 N 40 W found (%d s)", (int)a);
    // the poles: 90 is the top row, as 89.99999 is (that row is sea, so this cannot tell the top row from a refusal);
    // the South Pole's station keeps New Zealand time
    fa = lookup(t, 9000000, 0, &a);
    fb = lookup(t, 8999999, 0, &b);
    CHECK((fa == fb) && (!fa || (a == b)), "coordinates: latitude 90 %d %d s, 89.99999 %d %d s", fa, (int)a, fb,
          (int)b);
    CHECK(lookup(t, -9000000, 0, &a) && (a == 46800), "coordinates: the South Pole is %d s", (int)a);
    // 180 E is 180 W: Chukotka (Asia/Anadyr, +12) on both sides
    fa = lookup(t, 6600000, 18000000, &a);
    fb = lookup(t, 6600000, -18000000, &b);
    CHECK(fa && fb && (a == 43200) && (b == 43200), "coordinates: 66 N 180 E %d %d s, 180 W %d %d s", fa, (int)a, fb,
          (int)b);
    // and where the two sides differ: the last cell west of the line at 51.8 N is an Aleutian island on Adak's time
    // (-10 in January); 180 E is the first cell east of it, the sea
    CHECK(lookup(t, 5181250, 17999999, &a) && (a == -36000), "coordinates: 51.8 N 179.99999 E is %d s", (int)a);
    CHECK(!lookup(t, 5181250, 18000000, &a), "coordinates: 51.8 N 180 E found (%d s), not 180 W", (int)a);
    CHECK(!lookup(t, 5181250, -18000000, &a), "coordinates: 51.8 N 180 W found (%d s)", (int)a);
}

// The last cell looked up is kept: another cell, then the first again, gives each its own zone
static void scenario_cache(void)
{
    const uint32_t t = 1784073600u; // 2026-07-15
    static const struct {
        int32_t lat, lon, seconds;
    } seq[] = {
        {4188000, -8763000, -18000}, // Chicago
        {4188000, -8763000, -18000},
        {4188012, -8763012, -18000}, // the same cell
        {2861000, 7721000, 19800},   // New Delhi (Asia/Kolkata)
        {4188000, -8763000, -18000},
        {0, -14000000, 0},           // the ocean: not found, and not kept as the city
        {4188000, -8763000, -18000},
        {0, -14000000, 0},
        {0, -14000000, 0},
        {2772000, 8532000, 20700}, // Kathmandu
    };

    timezone_db_init(db, db_size);
    for (size_t i = 0; i < N(seq); i++) {
        int32_t seconds;
        bool found = lookup(t, seq[i].lat, seq[i].lon, &seconds);
        bool want = seq[i].seconds != 0;

        if (want) {
            CHECK(found && (seconds == seq[i].seconds), "cache: step %u is %s %d s, expected %d s", (unsigned)i,
                  found ? "found" : "not found,", (int)seconds, (int)seq[i].seconds);
        } else {
            CHECK(!found, "cache: step %u (the ocean) found, %d s", (unsigned)i, (int)seconds);
        }
    }
    // a new database forgets the kept cell: one with every rank on a single zone of another offset puts Chicago in
    // that zone, and the real one back gives Chicago its own
    int32_t seconds = 0;
    uint32_t rank_count = db[14] | ((uint32_t)db[15] << 8);
    uint8_t *ranks = work + HEADER_SIZE + 4 * 128;
    bool other = false;
    for (uint32_t r = 0; (r < rank_count) && !other; r++) {
        memcpy(work, db, db_size);
        for (uint32_t i = 0; i < rank_count; i++) {
            ranks[2 * i] = ranks[2 * r];
            ranks[2 * i + 1] = ranks[2 * r + 1];
        }
        reseal();
        timezone_db_init(work, db_size);
        other = lookup(t, 4188000, -8763000, &seconds) && (seconds != -18000);
    }
    CHECK(other, "cache: no rank gives Chicago another offset");
    timezone_db_init(db, db_size);
    CHECK(lookup(t, 4188000, -8763000, &seconds) && (seconds == -18000),
          "cache: Chicago is %d s after a database with other zones", (int)seconds);
    memcpy(work, db, db_size);
    work[0] ^= 1;
    timezone_db_init(work, db_size);
    CHECK(!lookup(t, 4188000, -8763000, &seconds), "cache: Chicago found after a refused database (%d s)",
          (int)seconds);
}

static void expect_refused(const char *what, uint32_t size)
{
    int32_t seconds;
    uint8_t *exact = malloc(size ? size : 1); // the given length only: a read past it is outside the allocation

    if (!exact) {
        exit(1);
    }
    memcpy(exact, work, size);
    timezone_db_init(exact, size);
    CHECK(!lookup(1768435200u, 4188000, -8763000, &seconds), "refused: %s accepted (Chicago %d s)", what,
          (int)seconds);
    timezone_db_init(db, db_size); // a refused database can leave the decoder's pointers into it: not to freed memory
    free(exact);
}

// A database the firmware must not use: every lookup not found. Then the real one works again.
static void scenario_refused(void)
{
    static const struct {
        const char *what;
        int offset;
        uint8_t value;
    } edits[] = {
        {"magic", 0, 'X'}, {"version 2", 4, 2}, {"16 cells per degree", 6, 16}, {"8 rows per block", 7, 8},
        {"rank count 0", 14, 0}, {"boundary length", 17, 0xFF}, {"rule length", 20, 0}, {"CRC", 24, 0},
    };

    for (size_t i = 0; i < N(edits); i++) {
        memcpy(work, db, db_size);
        work[edits[i].offset] = (uint8_t)(edits[i].offset == 24 ? ~work[24] : edits[i].value);
        if (edits[i].offset == 14) {
            work[15] = 0;
        }
        expect_refused(edits[i].what, db_size);
    }
    memcpy(work, db, db_size);
    work[db_size - 1] ^= 0x40;
    expect_refused("a byte of the rules changed", db_size);
    memcpy(work, db, db_size);
    work[HEADER_SIZE + 600] ^= 0x01;
    expect_refused("a byte of the boundaries changed", db_size);
    memcpy(work, db, db_size);
    expect_refused("one byte short", db_size - 1);
    expect_refused("the header only", HEADER_SIZE);
    expect_refused("shorter than the header", HEADER_SIZE - 1);
    // the rules' tag (TZR2): an older format with a right CRC is not read
    uint32_t boundary = rd32(work + 16);
    work[HEADER_SIZE + boundary + 3] = '1';
    reseal();
    expect_refused("rules tagged TZR1", db_size);
    // the first block must start at 0, and each after the one before
    memcpy(work, db, db_size);
    work[HEADER_SIZE + 4 * 128 + 2 * (work[14] | (work[15] << 8))] = 1;
    reseal();
    expect_refused("first block not at 0", db_size);
    memcpy(work, db, db_size);
    uint8_t *index = work + HEADER_SIZE + 4 * 128 + 2 * (work[14] | (work[15] << 8));
    index[10] = index[8];
    index[11] = index[9];
    reseal();
    expect_refused("an empty block (two offsets equal)", db_size);

    timezone_db_init(db, db_size);
    check_places("after refused databases");
}

// Damage with the CRC made right (a bad build, not a flash error): the decoder must stay inside the data and finish.
// Each byte of the rules, and of the boundary block with Chicago's row, is changed in turn; whatever the lookup gives
// is allowed, as long as it returns. Run under the sanitizer, a read outside the database fails the test.
static void scenario_damaged(void)
{
    const uint32_t t = 1784073600u;
    uint32_t boundary = rd32(db + 16);
    uint32_t rank_count = db[14] | ((uint32_t)db[15] << 8);
    uint32_t index_end = 4 * 128 + 2 * rank_count + 2 * (1440 / 16 + 1);
    const uint8_t *index = db + HEADER_SIZE + 4 * 128 + 2 * rank_count;
    int block = (4188000 + 9000000) / 12500 / 16;
    uint32_t from = HEADER_SIZE + index_end + (index[2 * block] | ((uint32_t)index[2 * block + 1] << 8));
    uint32_t to = HEADER_SIZE + index_end + (index[2 * block + 2] | ((uint32_t)index[2 * block + 3] << 8));
    static const uint8_t flips[] = {0x01, 0x80, 0xFF};
    unsigned changes = 0, found = 0;

    for (int region = 0; region < 3; region++) {
        // the boundary tables (code lengths, ranks, block index), Chicago's block, the rules
        uint32_t lo = region == 0 ? HEADER_SIZE : region == 1 ? from : HEADER_SIZE + boundary;
        uint32_t hi = region == 0 ? HEADER_SIZE + index_end : region == 1 ? to : db_size;

        for (uint32_t at = lo; at < hi; at++) {
            for (size_t f = region == 1 ? 0 : N(flips) - 1; f < N(flips); f++) { // all three in the block
                memcpy(work, db, db_size);
                work[at] ^= flips[f];
                reseal();
                changes++;
                timezone_db_init(work, db_size);
                for (int row = 0; row < 16; row += 5) {
                    int32_t seconds;
                    int32_t lat = (block * 16 + row) * 12500 - 9000000 + 6250;

                    found += lookup(t, lat, -8763000, &seconds);
                    found += lookup(t, 4188000, -8763000, &seconds);
                    found += lookup(t, -3387000, 15121000, &seconds); // Sydney: another block, the same rules
                }
            }
        }
    }
    printf("damaged: %u databases, %u lookups found\n", changes, found);
    timezone_db_init(db, db_size);
    check_places("after damaged databases");
}

static const struct {
    const char *name;
    void (*run)(void);
} scenarios[] = {
    {"offsets", scenario_offsets},   {"window", scenario_window},     {"coordinates", scenario_coordinates},
    {"cache", scenario_cache},       {"refused", scenario_refused},   {"damaged", scenario_damaged},
};

int main(int argc, char **argv)
{
    if (argc != 2) {
        printf("usage: %s <scenario>\n", argv[0]);
        return 2;
    }
    load();
    for (size_t i = 0; i < N(scenarios); i++) {
        if (strcmp(argv[1], scenarios[i].name) == 0) {
            scenarios[i].run();
            return failures ? 1 : 0;
        }
    }
    printf("unknown scenario %s\n", argv[1]);
    return 2;
}
