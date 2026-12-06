// src/services/dmr_ids.c: the OpenGD77 ID database (headers "IdB", "IdN", "Idn") built here in the flash window, and
// the database of ours (tools/ids/id_db.py) from an image the wrapper builds. argv[1]: the scenario; the "ours"
// scenarios take the image (argv[2]) and the lookups it must give (argv[3], tab separated).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "flash.h"
#include "codeplug.h"
#include "settings.h"
#include "dmr_ids.h"
#include "dmr_countries.h"
#include "flash_window.h"
#include "extra_options.h"

// The first failed check ends the scenario: its END line, as testlib/known_fault.py reads it
static void stop(void)
{
    printf("END 1\n");
    exit(1);
}

#define CHECK(c)                                                                                                    \
    do {                                                                                                            \
        if (!(c)) {                                                                                                 \
            printf("FAIL %s: line %d\n", #c, __LINE__); /* words first: a known fault names them */              \
            stop();                                                                                                 \
        }                                                                                                           \
    } while (0)

#define LOC1    0x50000 // the OpenGD77 database, in our window
#define LOC2    0xD8000
#define LOC2_N  0xAF400
#define HEADER  12
#define AREA_1  0x40000
#define NEW_HEADER (FLASH_WINDOW_SIZE - FLASH_SECTOR_SIZE)

settings_t settings;
static uint32_t options; // extra_options.c's bits, as the Display options set them
bool extra_option(uint32_t bit) { return (options & bit) != 0; }

/* ---- fakes: the codeplug's contacts ---- */

static uint32_t contact_id; // the one private call contact there is
static char contact_text[CODEPLUG_NAME_LENGTH + 1];
static bool contact_readable = true;

int codeplug_contact_find(uint32_t id, int call_type, int timeslot)
{
    CHECK(call_type == CODEPLUG_CALL_PRIVATE && timeslot == 0);
    return (contact_id && id == contact_id) ? 5 : 0;
}

bool codeplug_get_contact(int index, codeplug_contact_t *contact)
{
    CHECK(index == 5);
    memset(contact, 0xFF, sizeof(*contact));
    memcpy(contact->name, contact_text, strlen(contact_text));
    return contact_readable;
}

void codeplug_name_to_string(const char *name, char *out, int length)
{
    int n = 0;
    while (n < length && (uint8_t)name[n] != 0xFF) {
        out[n] = name[n];
        n++;
    }
    out[n] = 0;
}

/* ---- the OpenGD77 database ---- */

static const char LUT[] = " 0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz.";

static uint32_t bcd(uint32_t v)
{
    uint32_t r = 0;
    for (int s = 0; v; s += 4, v /= 10) {
        r |= (v % 10) << s;
    }
    return r;
}

static uint32_t id_of(uint32_t i) { return 1000 + 7 * i; } // ascending, with gaps

static void text_of(uint32_t i, char *out, int width)
{
    char t[32];
    snprintf(t, sizeof(t), "U%u", (unsigned)id_of(i));
    memset(out, ' ', (size_t)width);
    memcpy(out, t, strlen(t) < (size_t)width ? strlen(t) : (size_t)width);
}

static void encode6(const char *chars, uint8_t *out, int bytes) // 4 characters in 3 octets
{
    int c[64] = {0};
    int n = bytes / 3 * 4;
    for (int i = 0; i < n; i++) {
        c[i] = (int)(strchr(LUT, chars[i]) - LUT);
    }
    for (int k = 0; k < bytes / 3; k++) {
        out[3 * k] = (uint8_t)((c[4 * k] << 2) | (c[4 * k + 1] >> 4));
        out[3 * k + 1] = (uint8_t)(((c[4 * k + 1] & 15) << 4) | (c[4 * k + 2] >> 2));
        out[3 * k + 2] = (uint8_t)(((c[4 * k + 2] & 3) << 6) | c[4 * k + 3]);
    }
}

// n records of rl octets in the format fmt ('B': BCD ids, 'N' / 'n': 3 octet ids, compressed text)
static uint32_t area_2_at;
static int rec_len, id_len;

static void put_record(uint32_t i, const uint8_t *rec)
{
    uint32_t area1 = (uint32_t)rec_len * ((AREA_1 - HEADER) / (uint32_t)rec_len);
    uint32_t off = (uint32_t)rec_len * i;
    fw_put((off >= area1) ? area_2_at + (off - area1) : LOC1 + HEADER + off, rec, (uint32_t)rec_len);
}

static void make_db(char fmt, int rl, uint32_t n)
{
    uint8_t header[HEADER] = {'I', 'd', (uint8_t)fmt, (uint8_t)(rl + 0x4A)};
    uint8_t rec[64];

    rec_len = rl;
    id_len = (fmt == 'B') ? 4 : 3;
    area_2_at = (fmt == 'n') ? LOC2_N : LOC2;
    memcpy(&header[8], &n, 4);
    fw_put(LOC1, header, sizeof(header));
    for (uint32_t i = 0; i < n; i++) {
        uint32_t id = (fmt == 'B') ? bcd(id_of(i)) : id_of(i);
        memcpy(rec, &id, (size_t)id_len);
        if (fmt == 'B') {
            text_of(i, (char *)&rec[4], rl - 4);
        } else {
            char t[64];
            text_of(i, t, (rl - 3) / 3 * 4);
            encode6(t, &rec[3], rl - 3);
        }
        put_record(i, rec);
    }
}

static void guard_legacy(uint32_t n)
{
    uint32_t area1 = (uint32_t)rec_len * ((AREA_1 - HEADER) / (uint32_t)rec_len);
    uint32_t bytes = (uint32_t)rec_len * n;

    fw_allow(NEW_HEADER, NEW_HEADER + 80); // ours_init()
    if (bytes <= area1) {
        fw_allow(LOC1, LOC1 + HEADER + bytes);
    } else {
        fw_allow(LOC1, LOC1 + HEADER + area1);
        fw_allow(area_2_at, area_2_at + (bytes - area1));
    }
}

static void expect_record(char fmt, uint32_t i)
{
    char got[64];

    (void)fmt;
    memset(got, 'x', sizeof(got));
    CHECK(dmr_ids_lookup(id_of(i), got, sizeof(got)));
    // the database's text, its padding trimmed or not
    char prefix[32];
    snprintf(prefix, sizeof(prefix), "U%u", (unsigned)id_of(i));
    CHECK(!strncmp(got, prefix, strlen(prefix)));
    for (size_t k = strlen(prefix); got[k]; k++) {
        CHECK(got[k] == ' ');
    }
}

static void expect_absent(uint32_t id)
{
    char got[64] = "junk";
    CHECK(!dmr_ids_lookup(id, got, sizeof(got)));
    CHECK(got[0] == 0);
}

static void verify(char fmt, uint32_t n)
{
    CHECK(dmr_ids_count() == n);
    for (uint32_t i = 0; i < n; i++) {
        expect_record(fmt, i);
        for (uint32_t gap = 1; gap < 7; gap++) {
            expect_absent(id_of(i) + gap);
        }
    }
    expect_absent(0);
    expect_absent(999);
    expect_absent(id_of(n - 1) + 1);
    expect_absent(id_of(n - 1) + 100000);
    expect_absent(16777215);
}

static void legacy_sizes(void)
{
    static const uint32_t sizes[] = {1, 2, 3, 13, 14, 15, 40, 41, 42, 100, 182, 300};
    for (size_t s = 0; s < sizeof(sizes) / sizeof(sizes[0]); s++) {
        fw_erase();
        make_db('B', 24, sizes[s]);
        guard_legacy(sizes[s]);
        dmr_ids_init();
        verify('B', sizes[s]);
        CHECK(fw_stray_reads == 0);
    }
}

static void legacy_compressed(void)
{
    static const uint32_t sizes[] = {1, 41, 200};
    static const char fmts[] = {'N', 'n'};
    for (int f = 0; f < 2; f++) {
        for (size_t s = 0; s < 3; s++) {
            fw_erase();
            make_db(fmts[f], 12, sizes[s]); // 9 octets: 12 characters
            guard_legacy(sizes[s]);
            dmr_ids_init();
            verify(fmts[f], sizes[s]);
            CHECK(fw_stray_reads == 0);
            // the compressed text is decoded and its trailing spaces trimmed
            char got[64];
            CHECK(dmr_ids_lookup(id_of(0), got, sizeof(got)) && !strcmp(got, "U1000"));
        }
    }
    // text of all the characters
    fw_erase();
    make_db('N', 3 + 12, 1);
    uint8_t rec[15] = {0xE8, 0x03, 0x00};
    encode6("Az09.Zz Hi k    ", &rec[3], 12);
    put_record(0, rec);
    dmr_ids_init();
    char got[64];
    CHECK(dmr_ids_lookup(1000, got, sizeof(got)) && !strcmp(got, "Az09.Zz Hi k"));
    // a buffer too small: cut, never overrun
    char small[8];
    CHECK(dmr_ids_lookup(1000, small, sizeof(small)) && strlen(small) < sizeof(small));
}

static void two_areas(char fmt, int rl, uint32_t n)
{
    fw_erase();
    make_db(fmt, rl, n);
    guard_legacy(n);
    dmr_ids_init();
    CHECK(dmr_ids_count() == n);
    uint32_t area_records = (AREA_1 - HEADER) / (uint32_t)rl;
    CHECK(n > area_records + 10);
    for (uint32_t i = 0; i < n; i += (i + 40 < area_records || i > area_records + 40) ? 97 : 1) {
        expect_record(fmt, i);
        expect_absent(id_of(i) + 3);
    }
    expect_record(fmt, 0);
    expect_record(fmt, area_records - 1);
    expect_record(fmt, area_records);
    expect_record(fmt, n - 1);
    CHECK(fw_stray_reads == 0);
}

static void legacy_two_areas(void)
{
    two_areas('B', 12, 22000);
    two_areas('N', 9, 30000);
    two_areas('n', 12, 22000); // over the voice prompts' address
}

static void legacy_empty(void)
{
    char got[64] = "junk";
    fw_erase(); // an erased flash: no database
    fw_allow(LOC1, LOC1 + HEADER);
    fw_allow(NEW_HEADER, NEW_HEADER + 80);
    dmr_ids_init();
    CHECK(dmr_ids_count() == 0);
    CHECK(!dmr_ids_lookup(1000, got, sizeof(got)) && got[0] == 0);
    CHECK(!dmr_ids_lookup(0, got, sizeof(got)));
    CHECK(fw_stray_reads == 0);
    dmr_ids_info_t info;
    memset(&info, 7, sizeof(info));
    CHECK(!dmr_ids_info(3100001, &info) && !info.callsign[0] && !info.country[0]);
    // the flash not readable
    make_db('B', 24, 10);
    fw_fails = true;
    dmr_ids_init();
    CHECK(dmr_ids_count() == 0 && !dmr_ids_lookup(1000, got, sizeof(got)));
    fw_fails = false;
    dmr_ids_init();
    CHECK(dmr_ids_count() == 10 && dmr_ids_lookup(1000, got, sizeof(got)));
    // a database written over by an erase: nothing found any more
    memset(fw_at(LOC1), 0xFF, 64);
    dmr_ids_init();
    CHECK(dmr_ids_count() == 0 && !dmr_ids_lookup(1000, got, sizeof(got)));
}

static void legacy_bad_header(void)
{
    char got[64];
    uint8_t h[HEADER];

    fw_erase();
    make_db('B', 24, 10);
    memcpy(h, fw_at(LOC1), HEADER);
    // the old "ID" tag, another format letter taken as 4 octet ids
    h[1] = 'D';
    fw_put(LOC1, h, HEADER);
    dmr_ids_init();
    CHECK(dmr_ids_count() == 0 && !dmr_ids_lookup(1000, got, sizeof(got)));
    h[1] = 'd';
    h[0] = 'i';
    fw_put(LOC1, h, HEADER);
    dmr_ids_init();
    CHECK(dmr_ids_count() == 0);
    h[0] = 'I';
    // a record no longer than its id, or longer than an id and 51 characters
    h[3] = 4 + 0x4A;
    fw_put(LOC1, h, HEADER);
    dmr_ids_init();
    CHECK(dmr_ids_count() == 0 && !dmr_ids_lookup(1000, got, sizeof(got)));
    h[3] = 56 + 0x4A;
    fw_put(LOC1, h, HEADER);
    dmr_ids_init();
    CHECK(dmr_ids_count() == 0);
    h[3] = 0;
    fw_put(LOC1, h, HEADER);
    dmr_ids_init();
    CHECK(dmr_ids_count() == 0);
    h[3] = 55 + 0x4A; // the longest allowed
    fw_put(LOC1, h, HEADER);
    dmr_ids_init();
    CHECK(dmr_ids_count() == 10);
    // no records
    h[3] = 24 + 0x4A;
    memset(&h[8], 0, 4);
    fw_put(LOC1, h, HEADER);
    dmr_ids_init();
    CHECK(dmr_ids_count() == 0 && !dmr_ids_lookup(1000, got, sizeof(got)));
    // 3 octet ids need a record of more than 3
    h[2] = 'N';
    h[3] = 3 + 0x4A;
    h[8] = 5;
    fw_put(LOC1, h, HEADER);
    dmr_ids_init();
    CHECK(dmr_ids_count() == 0);
}

static void legacy_text_cut(void)
{
    char got[64];
    fw_erase();
    make_db('B', 24, 5);
    dmr_ids_init();
    CHECK(dmr_ids_lookup(id_of(3), got, 4) && !strcmp(got, "U10"));
    CHECK(dmr_ids_lookup(id_of(3), got, 1) && got[0] == 0);
    CHECK(dmr_ids_lookup(id_of(3), got, 2) && !strcmp(got, "U"));
    fw_erase();
    make_db('N', 12, 5);
    dmr_ids_init();
    CHECK(dmr_ids_lookup(id_of(3), got, 6) && strlen(got) <= 5 && !strncmp(got, "U1021", strlen(got)));
    CHECK(dmr_ids_lookup(id_of(3), got, 1) && got[0] == 0);
}

/* ---- the caller's text ---- */

static void caller_text(void)
{
    char got[64];
    fw_erase();
    make_db('B', 24, 3); // 1000, 1007, 1014
    dmr_ids_init();
    contact_id = 1007;
    strcpy(contact_text, "Contact Seven");
    // 0: the contacts, the database, the talker alias; 2: the talker alias, contacts, database
    for (int prio = 0; prio < 4; prio++) {
        settings.contact_display_priority = (uint8_t)prio;
        CHECK(dmr_ids_talker_alias_first() == (prio >= 2));
        bool db_first = (prio == 1) || (prio == 3);
        dmr_ids_caller_text(1007, got, sizeof(got));
        CHECK(db_first ? !strncmp(got, "U1007", 5) : !strcmp(got, "Contact Seven"));
        dmr_ids_caller_text(1014, got, sizeof(got)); // only in the database
        CHECK(!strncmp(got, "U1014", 5));
        dmr_ids_caller_text(5000, got, sizeof(got)); // in neither
        CHECK(got[0] == 0);
    }
    // a contact the codeplug cannot read: the database's
    contact_readable = false;
    settings.contact_display_priority = 0;
    dmr_ids_caller_text(1007, got, sizeof(got));
    CHECK(!strncmp(got, "U1007", 5));
    contact_readable = true;
    // no database: the contact alone
    fw_erase();
    dmr_ids_init();
    dmr_ids_caller_text(1007, got, sizeof(got));
    CHECK(!strcmp(got, "Contact Seven"));
    settings.contact_display_priority = 1;
    dmr_ids_caller_text(1007, got, sizeof(got));
    CHECK(!strcmp(got, "Contact Seven"));
    contact_id = 0;
    dmr_ids_caller_text(1007, got, sizeof(got));
    CHECK(got[0] == 0);
}

// Which modes' callers are looked up in the DMR IDs (#126): DMR always, P25 unless the option turns it off, never
// NXDN (its IDs are another numbering) or the others
static void lookup_modes(void)
{
    options = 0;
    CHECK(dmr_ids_lookup_for(CODEPLUG_MODE_DMR));
    CHECK(dmr_ids_lookup_for(CODEPLUG_MODE_P25));
    CHECK(!dmr_ids_lookup_for(CODEPLUG_MODE_NXDN));
    CHECK(!dmr_ids_lookup_for(CODEPLUG_MODE_FM));
    options = EXTRA_OPTION_NO_P25_ID_LOOKUP;
    CHECK(dmr_ids_lookup_for(CODEPLUG_MODE_DMR));
    CHECK(!dmr_ids_lookup_for(CODEPLUG_MODE_P25));
    options = 0;
}

static void country_builtin(void)
{
    char c[64];
    fw_erase();
    dmr_ids_init();
    CHECK(dmr_ids_country(3100001, c, sizeof(c)) && !strcmp(c, "United States"));
    CHECK(dmr_ids_country(3020001, c, sizeof(c)) && !strcmp(c, "Canada"));
    CHECK(dmr_ids_country(2620000, c, sizeof(c)) && !strcmp(c, "Germany"));
    CHECK(dmr_ids_country(5050001, c, sizeof(c)) && !strcmp(c, "Australia"));
    CHECK(dmr_ids_country(1020000, c, sizeof(c)) && !strcmp(c, "Canada")); // the first prefix of the table
    // a hotspot's 9 digits: its 7 digit ID's
    CHECK(dmr_ids_country(310000112, c, sizeof(c)) && !strcmp(c, "United States"));
    // outside the table, and the ones it marks as none
    CHECK(!dmr_ids_country(1010000, c, sizeof(c)) && c[0] == 0);
    CHECK(!dmr_ids_country(1030000, c, sizeof(c)) && c[0] == 0);
    CHECK(!dmr_ids_country(9990000, c, sizeof(c)));
    CHECK(!dmr_ids_country(0, c, sizeof(c)));
    CHECK(!dmr_ids_country(16777215, c, sizeof(c)));
    // a short buffer is cut
    CHECK(dmr_ids_country(3100001, c, 7) && !strcmp(c, "United"));
    dmr_ids_info_t info;
    CHECK(!dmr_ids_info(3100001, &info));
}

/* ---- ours ---- */

// An ID of test_dmr_ids.py's database with a callsign, name and city of its own
#define WHOLE_ID 3100001

static uint32_t image_base;

static void load_image(const char *path)
{
    static uint8_t image[0x500000];
    FILE *f = fopen(path, "rb");
    CHECK(f != NULL);
    size_t n = fread(image, 1, sizeof(image), f);
    fclose(f);
    CHECK(n > 0x1000 && n < sizeof(image));
    fw_erase();
    memcpy(&image_base, &image[20], 4);
    fw_put(NEW_HEADER, image, 0x1000);
    fw_put(image_base, image + 0x1000, (uint32_t)(n - 0x1000));
    fw_allow(NEW_HEADER, NEW_HEADER + 0x1000);
    fw_allow(image_base, NEW_HEADER);
    fw_allow(LOC1, LOC1 + HEADER);
    dmr_ids_init();
}

static char *field(char **p)
{
    char *s = *p;
    char *t = strchr(s, '\t');
    if (t) {
        *t = 0;
        *p = t + 1;
    } else {
        *p = s + strlen(s);
    }
    return s;
}

// each line: id, callsign, name, city, state, country (or "-" and an id that is not there)
static unsigned check_lookups(const char *path)
{
    FILE *f = fopen(path, "r");
    char line[512];
    unsigned n = 0;

    CHECK(f != NULL);
    while (fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\r\n")] = 0;
        char *p = line;
        if (line[0] == '-') {
            field(&p);
            uint32_t id = (uint32_t)strtoul(field(&p), NULL, 10);
            dmr_ids_info_t info;
            char text[200] = "junk";
            CHECK(!dmr_ids_info(id, &info) && !info.callsign[0] && !info.name[0] && !info.city[0]);
            CHECK(!dmr_ids_lookup(id, text, sizeof(text)) && !text[0]);
            continue;
        }
        uint32_t id = (uint32_t)strtoul(field(&p), NULL, 10);
        const char *call = field(&p), *name = field(&p), *city = field(&p), *state = field(&p), *country = field(&p);
        dmr_ids_info_t info;
        char text[200], want[200];

        memset(&info, 0xAA, sizeof(info));
        if (!dmr_ids_info(id, &info)) {
            printf("FAIL %u not found\n", (unsigned)id);
            stop();
        }
        if (strcmp(info.callsign, call) || strcmp(info.name, name) || strcmp(info.city, city) ||
            strcmp(info.state, state) || strcmp(info.country, country)) {
            printf("FAIL %u is '%s' '%s' '%s' '%s' '%s', want '%s' '%s' '%s' '%s' '%s'\n", (unsigned)id,
                   info.callsign, info.name, info.city, info.state, info.country, call, name, city, state, country);
            stop();
        }
        CHECK(dmr_ids_lookup(id, text, sizeof(text)));
        snprintf(want, sizeof(want), "%s%s%s", call, name[0] ? " " : "", name);
        CHECK(!strcmp(text, want));
        CHECK(fw_stray_reads == 0);
        n++;
    }
    fclose(f);
    return n;
}

static void ours_lookup(const char *image, const char *lookups)
{
    load_image(image);
    CHECK(dmr_ids_count() > 1000);
    unsigned n = check_lookups(lookups);
    CHECK(n > 1000);
    CHECK(fw_stray_reads == 0);
    CHECK(fw_empty_reads == 0); // flash.c refuses a read of 0 octets
    // callers' text comes from it too
    char text[64];
    contact_id = 0;
    settings.contact_display_priority = 1;
    dmr_ids_info_t info;
    CHECK(dmr_ids_info(WHOLE_ID, &info));
    dmr_ids_caller_text(WHOLE_ID, text, sizeof(text));
    CHECK(!strncmp(text, info.callsign, strlen(info.callsign)));
    // the countries from its prefix map
    char c[64];
    CHECK(dmr_ids_country(3100000, c, sizeof(c)) && !strcmp(c, "United States"));
    CHECK(dmr_ids_country(3020000, c, sizeof(c)) && !strcmp(c, "Canada"));
    CHECK(dmr_ids_country(310000012, c, sizeof(c)) && !strcmp(c, "United States"));
    CHECK(!dmr_ids_country(9990000, c, sizeof(c)) && !c[0]);
    CHECK(!dmr_ids_country(10000000, c, sizeof(c)));
    CHECK(!dmr_ids_country(0, c, sizeof(c)));
    CHECK(dmr_ids_country(3100000, c, 5) && !strcmp(c, "Unit"));
    CHECK(fw_stray_reads == 0);
}

static void ours_header(const char *image, const char *lookups)
{
    static const struct { uint32_t at; uint8_t value; } breaks[] = {
        {0, 'X'},   // the magic
        {4, 2},     // the version
        {8, 0},     // no records (low octet; the others are 0 too below)
        {12, 0},    // no blocks
        {16, 255},  // 255 countries
        {24, 1},    // base + size is not the header
        {56, 25},   // a field class wider than 24 bits
    };
    for (size_t i = 0; i < sizeof(breaks) / sizeof(breaks[0]); i++) {
        load_image(image);
        CHECK(dmr_ids_count() > 1000);
        uint8_t *h = fw_at(NEW_HEADER);
        h[breaks[i].at] = breaks[i].value;
        if (breaks[i].at == 8 || breaks[i].at == 12) {
            memset(&h[breaks[i].at + 1], 0, 3);
        }
        dmr_ids_init();
        dmr_ids_info_t info;
        char text[64];
        CHECK(dmr_ids_count() == 0);
        CHECK(!dmr_ids_info(3100000, &info) && !dmr_ids_lookup(3100000, text, sizeof(text)) && !text[0]);
        // the country still comes from the table built in
        CHECK(dmr_ids_country(3100000, text, sizeof(text)) && !strcmp(text, "United States"));
    }
    // erased header: no database of ours
    load_image(image);
    memset(fw_at(NEW_HEADER), 0xFF, 0x1000);
    dmr_ids_init();
    CHECK(dmr_ids_count() == 0);
    (void)lookups;
}

static void ours_damaged(const char *image, const char *lookups)
{
    (void)lookups;
    // the first block's mark gone: none of its IDs is found
    load_image(image);
    dmr_ids_info_t info;
    uint8_t keep = *fw_at(image_base);
    CHECK(keep == 0xD1);
    CHECK(dmr_ids_info(WHOLE_ID, &info) && (fw_empty_reads == 0));
    *fw_at(image_base) = 0;
    CHECK(!dmr_ids_info(WHOLE_ID, &info));
    *fw_at(image_base) = keep;
    CHECK(dmr_ids_info(WHOLE_ID, &info));
    // the flash not readable
    fw_fails = true;
    CHECK(!dmr_ids_info(WHOLE_ID, &info));
    char text[64];
    CHECK(!dmr_ids_lookup(WHOLE_ID, text, sizeof(text)));
    fw_fails = false;
    // an ID below the first and one beyond the ids of 7 digits
    CHECK(!dmr_ids_info(0, &info) && !dmr_ids_info(999999, &info) && !dmr_ids_info(10000000, &info));
    CHECK(!dmr_ids_info(0xFFFFFFFFu, &info) && !dmr_ids_info(999999999u, &info));
    CHECK(fw_stray_reads == 0);
}

// Garbled tables must not send the reads outside the database: bytes of the image changed one run at a time
static void ours_garbled(const char *image, const char *lookups)
{
    (void)lookups;
    uint32_t seed = 12345;
    for (int run = 0; run < 150; run++) {
        load_image(image);
        uint32_t size;
        memcpy(&size, fw_at(NEW_HEADER) + 24, 4);
        for (int k = 0; k < 3; k++) {
            seed = seed * 1103515245u + 12345u;
            uint32_t at = (seed >> 8) % size;
            seed = seed * 1103515245u + 12345u;
            *fw_at(image_base + at) = (uint8_t)(seed >> 16);
        }
        dmr_ids_info_t info;
        char text[100];
        for (uint32_t id = 3100000; id < 3102000; id += 37) {
            (void)dmr_ids_info(id, &info);
            (void)dmr_ids_lookup(id, text, sizeof(text));
        }
        (void)dmr_ids_info(3020000, &info);
        CHECK(fw_stray_reads == 0);
    }
}

// A name that adds no characters to the one before it (front coded: shared length, 0 new) has nothing to read, and
// flash.c refuses a read of 0 octets (CPS-022); 3100005's name is empty (test_dmr_ids.py)
static void ours_empty_suffix(const char *image, const char *lookups)
{
    (void)lookups;
    load_image(image);
    dmr_ids_info_t info;
    unsigned empty_reads = fw_empty_reads;
    bool found = dmr_ids_info(3100005, &info);
    CHECK(fw_stray_reads == 0);
    if (!found && (fw_empty_reads != empty_reads)) { // the fault itself, not some other way of losing the entry
        printf("FAIL an entry that adds no characters not read: 3100005 lost to a read of 0 octets\n");
        stop();
    }
    CHECK(found);
    CHECK(!strcmp(info.callsign, "W1AWX") && !info.name[0] && !info.city[0]);
}

// The first stray read was the one a scenario set up (at from .. from + span), or it fails with another check
static void stray_was(const char *fail, uint32_t from, uint32_t span)
{
    if (fw_stray_reads == 0) {
        return;
    }
    if ((uint32_t)(fw_first_stray - from) < span) {
        printf("FAIL %s\n", fail);
    } else {
        printf("FAIL a stray read at 0x%X, not the one tested\n", (unsigned)fw_first_stray);
    }
    stop();
}

// The offsets in the header lead to tables inside the database, or the ID is not found
static void ours_bad_offsets(const char *image, const char *lookups)
{
    (void)lookups;
    static const uint32_t fields[] = {32, 36, 40, 44, 48, 52}; // index, prefix, country names, directory, names, other
    for (size_t i = 0; i < sizeof(fields) / sizeof(fields[0]); i++) {
        load_image(image);
        uint32_t bad = (i % 2) ? 0xFFFF0000u : 0xFFFFFF00u; // the sum with the base 256 octets or 64 KB below it
        memcpy(fw_at(NEW_HEADER) + fields[i], &bad, 4);
        dmr_ids_init();
        dmr_ids_info_t info;
        char text[64];
        (void)dmr_ids_info(3100000, &info);
        (void)dmr_ids_info(3020005, &info);
        (void)dmr_ids_lookup(3100001, text, sizeof(text));
        char c[64];
        (void)dmr_ids_country(3100000, c, sizeof(c));
        char fail[64];
        snprintf(fail, sizeof(fail), "header offset at %u read outside the database", (unsigned)fields[i]);
        stray_was(fail, image_base + bad, 0x10000); // a table there, read from its start or its entries
        if (fields[i] == 52) { // other places not readable: 3100001 (a Canadian in the US prefix) without a place
            CHECK(dmr_ids_info(3100001, &info) && !strcmp(info.callsign, "VA3XYZ") && !info.city[0] &&
                  !info.country[0]);
        }
    }
}

// Offsets inside the database (a country's lists, a list's every 16th entry) lead into it too, or the ID is not found
static void ours_bad_tables(const char *image, const char *lookups)
{
    (void)lookups;
    for (int what = 0; what < 4; what++) {
        load_image(image);
        uint32_t directory, names, countries, bad = 0xFFFFFF00u;
        memcpy(&countries, fw_at(NEW_HEADER) + 16, 4);
        memcpy(&directory, fw_at(NEW_HEADER) + 44, 4);
        memcpy(&names, fw_at(NEW_HEADER) + 48, 4);
        for (uint32_t c = 0; c < countries; c++) {
            if (what < 3) { // each country's callsign prefixes, states, places: 256 octets below the base
                memcpy(fw_at(image_base + directory + 12 * c + 4 * (uint32_t)what), &bad, 4);
            }
        }
        if (what == 3) { // the names list's offsets of its 16th entries: each to 256 octets below the base
            uint32_t count;
            memcpy(&count, fw_at(image_base + names), 4);
            for (uint32_t k = 0; k < (count + 15) / 16; k++) {
                uint32_t below = 0u - names - 0x100u;
                memcpy(fw_at(image_base + names + 4 + 4 * k), &below, 4);
            }
        }
        dmr_ids_info_t info;
        char text[100];
        for (uint32_t id = 3020000; id < 3102000; id += 13) { // 3100171: the first names chunk's entry 0
            (void)dmr_ids_info(id, &info);
            (void)dmr_ids_lookup(id, text, sizeof(text));
        }
        char fail[64];
        snprintf(fail, sizeof(fail), "table offset %d read outside the database", what);
        stray_was(fail, image_base - 0x100, 0x100);
    }
}

// A read that starts inside the database and runs past its end (into the header sector) is refused too
static void ours_end_spill(const char *image, const char *lookups)
{
    (void)lookups;
    dmr_ids_info_t info;
    uint32_t size, names;
    for (int what = 0; what < 4; what++) {
        load_image(image);
        memcpy(&size, fw_at(NEW_HEADER) + 24, 4);
        memcpy(&names, fw_at(NEW_HEADER) + 48, 4);
        uint32_t start = 0, span = 1, id_from = 3020000, id_to = 3102000; // where the read across the end starts
        if (what == 0) { // the block index's offset 2 octets before the end: its first ID read across it
            uint32_t at = size - 2;
            memcpy(fw_at(NEW_HEADER) + 32, &at, 4);
            start = size - 2;
        } else if (what == 1) { // the names list's first entry 3 octets before the end, 40 octets long: its text read across it
            uint32_t at = size - 3 - names;
            memcpy(fw_at(image_base + names + 4), &at, 4);
            fw_at(image_base + size - 3)[0] = 0;
            fw_at(image_base + size - 3)[1] = 40;
            start = size - 1;
        } else if (what == 2) { // a full block (the first one) as the database's last 4 KB, all IDs below 9999999
            uint32_t blocks = size / 0x1000, index = 0x1000, value;
            memcpy(fw_at(NEW_HEADER) + 12, &blocks, 4);
            memcpy(fw_at(NEW_HEADER) + 32, &index, 4); // the index where the second block was
            memcpy(fw_at(image_base + size - 0x1000), fw_at(image_base), 0x1000);
            for (uint32_t k = 0; k < blocks; k++) {
                value = (k + 1 < blocks) ? k : 9000000;
                memcpy(fw_at(image_base + index + 4 * k), &value, 4);
            }
            start = size - 32; // the bit reader's last refill of 32 octets
            span = 32;
            id_from = 9999999;
            id_to = 10000000;
        } else { // the names list 4 octets before the end: its count there, its offsets of each 16th entry past it
            uint32_t at = size - 4, count = 256;
            memcpy(fw_at(NEW_HEADER) + 48, &at, 4);
            memcpy(fw_at(image_base + size - 4), &count, 4);
            start = size;
        }
        dmr_ids_init();
        fw_allow_reset();
        fw_allow(image_base, NEW_HEADER);
        for (uint32_t id = id_from; id < id_to; id += 13) {
            (void)dmr_ids_info(id, &info);
        }
        char fail[64];
        snprintf(fail, sizeof(fail), "read %d ran past the end of the database", what);
        stray_was(fail, image_base + start, span);
        if (what == 3) { // 3100171's name, the names list's entry 0, not read: the ID not found (not found without it)
            CHECK(!dmr_ids_info(3100171, &info));
        }
    }
}

// A block count the database can't hold (one more, or a sum in the index search that wraps): the header refused,
// checked before any lookup (with the count taken, a lookup may not end)
static void ours_bad_blocks(const char *image, const char *lookups)
{
    (void)lookups;
    uint32_t size;
    for (int what = 0; what < 2; what++) {
        load_image(image);
        memcpy(&size, fw_at(NEW_HEADER) + 24, 4);
        uint32_t blocks = what ? 0xFFFFFFFFu : (size / 0x1000) + 1;
        memcpy(fw_at(NEW_HEADER) + 12, &blocks, 4);
        dmr_ids_init();
        if (dmr_ids_count() != 0) {
            printf("FAIL a block count of %d past the database taken\n", what);
            stop();
        }
        dmr_ids_info_t info;
        CHECK(!dmr_ids_info(3100001, &info) && (fw_stray_reads == 0));
    }
}

static const struct { const char *name; void (*run)(void); } plain[] = {
    {"legacy_sizes", legacy_sizes}, {"legacy_compressed", legacy_compressed}, {"legacy_two_areas", legacy_two_areas},
    {"legacy_empty", legacy_empty}, {"legacy_bad_header", legacy_bad_header}, {"legacy_text_cut", legacy_text_cut},
    {"caller_text", caller_text}, {"country_builtin", country_builtin}, {"lookup_modes", lookup_modes},
};

static const struct { const char *name; void (*run)(const char *, const char *); } with_image[] = {
    {"ours_lookup", ours_lookup}, {"ours_header", ours_header}, {"ours_damaged", ours_damaged},
    {"ours_garbled", ours_garbled}, {"ours_bad_offsets", ours_bad_offsets}, {"ours_empty_suffix", ours_empty_suffix},
    {"ours_bad_tables", ours_bad_tables}, {"ours_end_spill", ours_end_spill}, {"ours_bad_blocks", ours_bad_blocks},
};

int main(int argc, char **argv)
{
    if (argc < 2) {
        printf("usage: ids_test <scenario> [image lookups]\n");
        return 2;
    }
    fw_quiet = (argc > 4) && !strcmp(argv[argc - 1], "--no-dump");
    for (size_t i = 0; i < sizeof(plain) / sizeof(plain[0]); i++) {
        if (!strcmp(argv[1], plain[i].name)) {
            plain[i].run();
            printf("ok %s\n", argv[1]);
            return 0;
        }
    }
    for (size_t i = 0; i < sizeof(with_image) / sizeof(with_image[0]); i++) {
        if (!strcmp(argv[1], with_image[i].name) && argc >= 4) { // [--no-dump] (testlib/known_fault.py)
            with_image[i].run(argv[2], argv[3]);
            printf("ok %s\n", argv[1]);
            return 0;
        }
    }
    printf("no scenario %s\n", argv[1]);
    return 2;
}
