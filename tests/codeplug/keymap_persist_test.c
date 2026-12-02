/*
 * A key setting kept through a restart (#223), on the PC: src/app/keymap.c, src/services/custom_data.c and
 * src/drivers/flash.c over a played 25Q128 (flashsim.c). Scan up set on SK1 (or SK2), keymap_save() as leaving the
 * key settings does, a restart (RAM back to the defaults, then keymap_load() as main.c does), then the key pressed
 * through keymap_action(). Each case starts the custom data area (window 0x20000) as a radio can have it.
 *
 *   python3 -m pytest tests/codeplug/test_custom_data.py
 */

#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "flashsim.h"
#include "custom_data.h"
#include "keymap.h"
#include "nxdn_id.h"

const char *text(text_id_t id) // keymap_format() only
{
    (void)id;
    return "";
}

uint32_t codeplug_get_dmr_id(void)
{
    return 0x123456;
}

#define AREA        (FLASH_WINDOW_BASE + 0x20000)
#define AREA_SIZE   0x10000
#define FIRST       12         // after "OpenGD77" and the version
#define KEYMAP_SIZE (4 + 128)  // keymap.c: the version, 32 bindings
#define OTHER_TYPE  0x44540003 // another block of ours (fm_radio.c)
#define BOOT_LENGTH 38432      // a boot image, as the CPS writes it

static int failures, checks;
#define CHECK(cond, ...)                                                                                              \
    do {                                                                                                              \
        checks++;                                                                                                     \
        if (!(cond)) {                                                                                                \
            failures++;                                                                                               \
            printf("  FAIL: ");                                                                                       \
            printf(__VA_ARGS__);                                                                                      \
            printf("\n");                                                                                             \
        }                                                                                                             \
    } while (0)

static uint8_t *area(void)
{
    return &flashsim_memory[AREA];
}

static void put32(uint32_t at, uint32_t value)
{
    memcpy(area() + at, &value, 4);
}

static void header(void)
{
    memcpy(area(), "OpenGD77", 8);
    put32(8, 1);
}

static uint32_t block(uint32_t at, uint32_t type, uint32_t length, uint8_t fill) // the address after it
{
    put32(at, type);
    put32(at + 4, length);
    memset(area() + at + 8, fill, length);
    return at + 8 + length;
}

/* ---- the radio's own steps ---- */

static void restart(void)
{
    keymap_defaults(); // what RAM holds doesn't matter: keymap_load() sets all of it either way
    keymap_load();
}

static keymap_action_t press(uint8_t key) // a side key pressed and released alone, on the channel screen
{
    ui_event_t ev = {.type = UI_EVENT_KEY_PRESS, .key = key};

    (void)keymap_action(&ev, KEYMAP_SCREEN_CHANNEL);
    ev.type = UI_EVENT_KEY_RELEASE;
    return keymap_action(&ev, KEYMAP_SCREEN_CHANNEL);
}

static keymap_binding_t alone(uint8_t key)
{
    return (keymap_binding_t){.key = key};
}

/* ---- the areas ---- */

static uint32_t kept_end; // the blocks before this must read the same after a save
static uint32_t other_at; // where the layout's OTHER_TYPE block's 8 octets of 0x11 start; 0: it has none

static void erased(void) // from the factory: no header (#210)
{
    kept_end = 0;
}

static void blocks(void) // a boot image and one of our blocks, free after them
{
    header();
    kept_end = block(block(FIRST, CUSTOM_DATA_TYPE_BOOT_IMAGE, BOOT_LENGTH, 0x55), OTHER_TYPE, 8, 0x11);
    other_at = kept_end - 8;
}

static void zeros(void) // the header, then zeros (#124: a block of length 0)
{
    header();
    memset(area() + FIRST, 0x00, AREA_SIZE - FIRST);
    kept_end = 0;
}

static void blocks_then_zeros(void) // the dev radio of #223 on the bench
{
    blocks();
    memset(area() + kept_end, 0x00, AREA_SIZE - kept_end);
}

static void blocks_then_bytes(void) // other bytes after the last block (#124)
{
    blocks();
    for (uint32_t at = kept_end; at < AREA_SIZE; at++) {
        area()[at] = (uint8_t)((at * 37) + 11);
    }
}

// va3bpf/OpenDMR#223, SK1 and SK2 back to FM radio after a power cycle on 0.10.1: the reporter's area had two stray
// bytes right after the NXDN ID block, where the free slot starts, erased after them (#223, 2026-11-28 18:42). Their
// values weren't published; any two non-0xFF bytes do it. Expected (same comment): the key saved, the NXDN ID kept
#define NXDN_ID 12345
static void nxdn_id_then_two_bytes(void)
{
    static const uint8_t record[4] = {1, 0, NXDN_ID & 0xFF, NXDN_ID >> 8}; // nxdn_id.c: version 1, 0, the ID (LE)
    uint32_t at = block(FIRST, CUSTOM_DATA_TYPE_BOOT_IMAGE, BOOT_LENGTH, 0x55);

    header();
    kept_end = block(at, CUSTOM_DATA_TYPE_NXDN_ID, sizeof(record), 0);
    memcpy(area() + at + 8, record, sizeof(record));
    area()[kept_end] = 0x5A;
    area()[kept_end + 1] = 0x00;
}

static void half_free_slot(void) // a free slot whose length isn't 0xFFFFFFFF, zeros after it
{
    blocks();
    put32(kept_end + 4, 0x20);
    memset(area() + kept_end + 8, 0x00, AREA_SIZE - (kept_end + 8));
}

static void past_the_end(void) // a block whose length runs past the area
{
    blocks();
    put32(kept_end, 0x12345678);
    put32(kept_end + 4, AREA_SIZE);
}

static void keymap_then_zeros(void) // a keymap block saved before the area broke: written in place
{
    header();
    keymap_defaults();
    assert(keymap_save());
    memset(area() + FIRST + 8 + KEYMAP_SIZE, 0x00, AREA_SIZE - (FIRST + 8 + KEYMAP_SIZE));
    kept_end = FIRST; // the header: the keymap block itself changes
}

static void zeros_in_last_sector(void) // broken in the last sector, the area's end not on 64 bytes from the break
{
    header();
    kept_end = block(FIRST, CUSTOM_DATA_TYPE_BOOT_IMAGE, (AREA_SIZE - 0x7FC) - FIRST - 8, 0x55);
    memset(area() + kept_end, 0x00, AREA_SIZE - kept_end);
}

static void zeros_before_a_sector(void) // broken where the keymap block will run into the next sector
{
    header();
    kept_end = block(FIRST, CUSTOM_DATA_TYPE_BOOT_IMAGE, 0xAFC0 - FIRST - 8, 0x55);
    memset(area() + kept_end, 0x00, AREA_SIZE - kept_end);
}

static void empty_type_before_ours(void) // a block of type 0xFFFFFFFF and a real length, ours after it: walked over
{
    header();
    kept_end = block(block(FIRST, 0xFFFFFFFFUL, 0x20, 0x00), OTHER_TYPE, 8, 0x11);
    other_at = kept_end - 8;
}

static void header_across_a_sector(void) // broken where the new block's header will straddle two sectors
{
    header();
    kept_end = block(FIRST, CUSTOM_DATA_TYPE_BOOT_IMAGE, 0xAFFC - FIRST - 8, 0x55);
    memset(area() + kept_end, 0x00, AREA_SIZE - kept_end);
}

static void ours_past_the_end(void) // a keymap header whose block runs past the area: not ours, nothing written there
{
    header();
    kept_end = block(FIRST, CUSTOM_DATA_TYPE_BOOT_IMAGE, (AREA_SIZE - 0x64) - FIRST - 8, 0x55);
    put32(kept_end, 0x44540002);
    put32(kept_end + 4, KEYMAP_SIZE);
}

static void header_at_the_end(void) // 4 octets left: a header there would take its length from past the area
{
    header();
    kept_end = block(FIRST, CUSTOM_DATA_TYPE_BOOT_IMAGE, (AREA_SIZE - 4) - FIRST - 8, 0x55);
    put32(kept_end, OTHER_TYPE);
    put32(AREA_SIZE, 8); // a text message's first octets
}

static void ours_of_length_0(void) // our block's header with length 0, zeros after: made again there
{
    header();
    put32(FIRST, 0x44540002);
    put32(FIRST + 4, 0);
    memset(area() + FIRST + 8, 0x00, AREA_SIZE - (FIRST + 8));
    kept_end = FIRST;
}

static void full(void) // less room left than a keymap block needs
{
    header();
    kept_end = block(FIRST, CUSTOM_DATA_TYPE_BOOT_IMAGE, AREA_SIZE - FIRST - 8 - 100, 0x55);
}

static void full_then_zeros(void) // the same, broken in what is left: nothing cleared for a block that can't fit
{
    full();
    memset(area() + kept_end, 0x00, AREA_SIZE - kept_end);
}

typedef struct {
    const char *name;
    void (*make)(void);
    bool in_place; // the keymap block is there: written in place, the area after it left as it is (no new block)
    bool other;    // the layout has an OTHER_TYPE block (other_at): it must read whole before and after a save
} start_t;

static const start_t kept[] = {
    {"erased (no header)", erased, false, false},
    {"blocks, then free", blocks, false, true},
    {"header, then zeros", zeros, false, false},
    {"blocks, then zeros", blocks_then_zeros, false, true},
    {"blocks, then other bytes", blocks_then_bytes, false, true},
    {"NXDN ID, then two stray bytes (#223)", nxdn_id_then_two_bytes, false, false},
    {"blocks, then a half free slot", half_free_slot, false, true},
    {"blocks, then one past the end", past_the_end, false, true},
    {"keymap block, then zeros", keymap_then_zeros, true, false},
    {"zeros in the last sector", zeros_in_last_sector, false, false},
    {"zeros, the block across a sector", zeros_before_a_sector, false, false},
    {"type 0xFFFFFFFF before our block", empty_type_before_ours, false, true},
    {"zeros, the header across a sector", header_across_a_sector, false, false},
    {"our block of length 0", ours_of_length_0, false, false},
};

static uint8_t before[AREA_SIZE + 64]; // and the start of the text messages after it (sms.h SMS_FLASH_BASE)
static const uint8_t next[64];

static void fresh(const start_t *s)
{
    flashsim_reset();
    assert(flash_init());
    memcpy(area() + AREA_SIZE, next, sizeof(next));
    other_at = 0;
    s->make();
    memcpy(before, area(), sizeof(before));
    restart(); // the radio booting on that area
}

// The chain as the CPS checks it (codeplug.js customDataDamage()): it ends at a free slot, and all after is erased,
// so the next block written there lands on 0xFF
static bool sound(void)
{
    uint32_t at = FIRST;

    if (memcmp(area(), "OpenGD77", 8) != 0) {
        return false;
    }
    while (at + 8 <= AREA_SIZE) {
        uint32_t type, length;

        memcpy(&type, area() + at, 4);
        memcpy(&length, area() + at + 4, 4);
        if ((type == 0xFFFFFFFFUL) && (length == 0xFFFFFFFFUL)) {
            for (uint32_t i = at; i < AREA_SIZE; i++) {
                if (area()[i] != 0xFF) {
                    return false;
                }
            }
            return true;
        }
        if ((length == 0) || (length == 0xFFFFFFFFUL) || (length > AREA_SIZE - at - 8)) {
            return false;
        }
        at += 8 + length;
    }
    return true; // full to the end
}

/* ---- the cases ---- */

static void side_key(const start_t *s, uint8_t key, const char *name)
{
    keymap_action_t old;
    bool saved;

    fresh(s);
    old = press(key);
    (void)keymap_set(KEYMAP_SCAN, alone(key));
    CHECK(press(key) == KEYMAP_SCAN, "%s: %s isn't Scan up before saving", s->name, name);
    saved = keymap_save();
    restart();
    CHECK(saved, "%s: Scan up on %s: keymap_save() failed", s->name, name);
    CHECK(press(key) == KEYMAP_SCAN, "%s: Scan up on %s: after a restart %s is action %d", s->name, name, name,
          (int)press(key));
    CHECK(keymap_binding(old).key == UI_KEY_COUNT, "%s: %s: action %d has its key back", s->name, name, (int)old);
    CHECK(memcmp(before, area(), kept_end) == 0, "%s: the blocks before the keymap changed", s->name);
    CHECK(memcmp(before + AREA_SIZE, area() + AREA_SIZE, 64) == 0, "%s: written past the area", s->name);
    CHECK(s->in_place || sound(), "%s: after saving, the chain doesn't end at a free slot with the rest erased", s->name);
    CHECK((s->make != nxdn_id_then_two_bytes) || (nxdn_id_stored() == NXDN_ID),
          "%s: after saving %s, the NXDN ID reads %u, expected %u", s->name, name, (unsigned)nxdn_id_stored(), NXDN_ID);
}

static void both_and_twice(const start_t *s)
{
    fresh(s);
    (void)keymap_set(KEYMAP_SCAN, alone(UI_KEY_SK2)); // set ...
    (void)keymap_set(KEYMAP_SCAN, alone(UI_KEY_SK1)); // ... and set again before saving
    (void)keymap_set(KEYMAP_SCAN_DOWN, alone(UI_KEY_SK2));
    (void)keymap_save();
    restart();
    CHECK((press(UI_KEY_SK1) == KEYMAP_SCAN) && (press(UI_KEY_SK2) == KEYMAP_SCAN_DOWN),
          "%s: SK1 Scan up, SK2 Scan down: after a restart SK1 %d, SK2 %d", s->name, (int)press(UI_KEY_SK1),
          (int)press(UI_KEY_SK2));
    (void)keymap_set(KEYMAP_SCAN, alone(UI_KEY_SK2)); // a second save, the block now there
    (void)keymap_save();
    restart();
    CHECK(press(UI_KEY_SK2) == KEYMAP_SCAN, "%s: a second save: SK2 is action %d", s->name, (int)press(UI_KEY_SK2));
}

// The layout's other block (other_at) found where it is and read whole, before and after a keymap save
static bool other_reads(void)
{
    static const uint8_t want[8] = {0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11};
    uint8_t data[8] = {0};
    uint32_t length = 0;

    return (custom_data_find(OTHER_TYPE, &length) == 0x20000 + other_at) && (length == sizeof(want)) &&
           custom_data_read(OTHER_TYPE, data, sizeof(data)) && (memcmp(data, want, sizeof(want)) == 0);
}

static void other_block_read(const start_t *s)
{
    fresh(s);
    if (!s->other) { // the layout has none: none found either
        CHECK((other_at == 0) && (custom_data_find(OTHER_TYPE, NULL) == 0),
              "%s: a block type 0x%08lX found in a layout without one", s->name, (unsigned long)OTHER_TYPE);
        return;
    }
    CHECK(other_at != 0, "%s: the layout says it has block type 0x%08lX, but makes none", s->name,
          (unsigned long)OTHER_TYPE);
    CHECK(other_reads(), "%s: block type 0x%08lX doesn't read whole before the save", s->name, (unsigned long)OTHER_TYPE);
    (void)keymap_set(KEYMAP_SCAN, alone(UI_KEY_SK1));
    CHECK(keymap_save(), "%s: keymap_save() failed beside block type 0x%08lX", s->name, (unsigned long)OTHER_TYPE);
    CHECK(other_reads(), "%s: block type 0x%08lX doesn't read whole after the save", s->name, (unsigned long)OTHER_TYPE);
    restart();
    CHECK(other_reads(), "%s: block type 0x%08lX doesn't read whole after a restart", s->name,
          (unsigned long)OTHER_TYPE);
}

// The power going at every step of a save on a broken area. Then a restart has SK1 as FM radio, Scan up or nothing (a
// block across two sectors with only the first written: the rest reads 0xFF, no key), never a binding on key 0 (what
// zeros left in place would give); nothing is lost outside the break's sector (in it, the sector write's erase can
// lose what is before the break, as any write there can: custom_data.c); and a save after it works
static void power_cuts(const start_t *s)
{
    int cuts = 0;

    for (int ops = 0;; ops++) {
        keymap_action_t sk1;
        bool finished, green = false;

        fresh(s);
        (void)keymap_set(KEYMAP_SCAN, alone(UI_KEY_SK1));
        flashsim_ops_left = ops;
        (void)keymap_save();
        finished = (flashsim_ops_left != 0);
        flashsim_ops_left = -1;
        restart();
        sk1 = press(UI_KEY_SK1);
        for (int i = 1; i < KEYMAP_ACTIONS; i++) {
            green |= (keymap_binding((keymap_action_t)i).key == UI_KEY_GREEN);
        }
        CHECK((sk1 == KEYMAP_SCAN) || (sk1 == KEYMAP_FM_RADIO) || (sk1 == KEYMAP_NONE),
              "%s after %d writes: SK1 is action %d", s->name, ops, (int)sk1);
        CHECK(!green, "%s after %d writes: an action on key 0", s->name, ops);
        CHECK(memcmp(before, area(), kept_end & ~(FLASH_SECTOR_SIZE - 1)) == 0,
              "%s after %d writes: lost data outside the break's sector", s->name, ops);
        (void)keymap_set(KEYMAP_SCAN, alone(UI_KEY_SK1));
        CHECK(keymap_save(), "%s after %d writes: the next save failed", s->name, ops);
        restart();
        CHECK(press(UI_KEY_SK1) == KEYMAP_SCAN, "%s after %d writes: the next save isn't kept", s->name, ops);
        CHECK(sound(), "%s after %d writes: the chain isn't sound after the next save", s->name, ops);
        if (finished) {
            break;
        }
        cuts++;
    }
    printf("%-36s %d cut points\n", s->name, cuts);
}

static void nxdn_id_fallback(void)
{
    static const uint8_t invalid[] = {2, 0, 0x34, 0x12};
    static const uint8_t expected[] = {1, 0, 0xCD, 0xAB};
    uint8_t stored[sizeof(expected)];

    flashsim_reset();
    assert(flash_init());
    CHECK(nxdn_id_stored() == 0 && nxdn_id_get() == 0x3456, "absent NXDN ID: no DMR ID fallback");
    CHECK(custom_data_write(CUSTOM_DATA_TYPE_NXDN_ID, invalid, sizeof(invalid)), "seed unsupported NXDN ID version");
    CHECK(nxdn_id_stored() == 0 && nxdn_id_get() == 0x3456, "unsupported NXDN ID version: no DMR ID fallback");
    nxdn_id_set(0xABCD);
    CHECK(custom_data_read(CUSTOM_DATA_TYPE_NXDN_ID, stored, sizeof(stored)) &&
          memcmp(stored, expected, sizeof(stored)) == 0, "NXDN ID saved with the wrong layout or byte order");
    CHECK(nxdn_id_stored() == 0xABCD && nxdn_id_get() == 0xABCD, "explicit NXDN ID did not override DMR ID");
    nxdn_id_set(0);
    CHECK(nxdn_id_stored() == 0 && nxdn_id_get() == 0x3456, "clearing the NXDN ID did not restore DMR fallback");
}

int main(void)
{
    const start_t no_room[] = {
        {"area full", full, false, false},
        {"area full, then zeros", full_then_zeros, false, false},
        {"a keymap header past the area", ours_past_the_end, false, false},
        {"a header at the area's end", header_at_the_end, false, false},
    };

    for (size_t i = 0; i < sizeof(kept) / sizeof(kept[0]); i++) {
        int f = failures;

        side_key(&kept[i], UI_KEY_SK1, "SK1");
        side_key(&kept[i], UI_KEY_SK2, "SK2");
        both_and_twice(&kept[i]);
        other_block_read(&kept[i]);
        printf("%-36s %s\n", kept[i].name, (failures == f) ? "ok" : "FAILED");
    }

    // No room: the save says so, and nothing in the area changes
    for (size_t i = 0; i < sizeof(no_room) / sizeof(no_room[0]); i++) {
        fresh(&no_room[i]);
        (void)keymap_set(KEYMAP_SCAN, alone(UI_KEY_SK1));
        CHECK(!keymap_save(), "%s: keymap_save() said it saved", no_room[i].name);
        CHECK(memcmp(before, area(), AREA_SIZE) == 0, "%s: the area changed", no_room[i].name);
        CHECK(memcmp(before + AREA_SIZE, area() + AREA_SIZE, 64) == 0, "%s: written past the area", no_room[i].name);
        CHECK(custom_data_find(OTHER_TYPE, NULL) == 0, "%s: a block read from past the area", no_room[i].name);
        CHECK(press(UI_KEY_SK1) == KEYMAP_SCAN, "%s: the key setting not kept in RAM", no_room[i].name);
    }

    // A block of length 0 is still found by its own reader, as before the repair existed (satellite.c reads records
    // after it); the chain breaks there for everything else
    {
        uint32_t n = 1;

        flashsim_reset();
        assert(flash_init());
        header();
        put32(FIRST, CUSTOM_DATA_TYPE_SATELLITE_TLE);
        put32(FIRST + 4, 0);
        memset(area() + FIRST + 8, 0x31, 64);
        CHECK((custom_data_find(CUSTOM_DATA_TYPE_SATELLITE_TLE, &n) == 0x20000 + FIRST + 8) && (n == 0),
              "a satellite block of length 0: no longer found by its reader");
        CHECK(custom_data_find(OTHER_TYPE, NULL) == 0, "a satellite block of length 0: another block found after it");
    }

    // Nothing saved: the defaults (SK1 FM radio, SK1 + Up Scan up)
    flashsim_reset();
    assert(flash_init());
    restart();
    CHECK(press(UI_KEY_SK1) == KEYMAP_FM_RADIO, "nothing saved: SK1 isn't FM radio");
    CHECK(keymap_binding(KEYMAP_SCAN).key == UI_KEY_UP, "nothing saved: Scan up isn't on SK1 + Up");

    // The repair erases only from the break's sector to the area's end, each sector at most once
    {
        uint32_t from, to = AREA + AREA_SIZE;

        fresh(&(start_t){"erases", blocks_then_zeros, false, true});
        from = (AREA + kept_end) & ~(uint32_t)(FLASH_SECTOR_SIZE - 1);
        flashsim_reset_counters();
        (void)keymap_set(KEYMAP_SCAN, alone(UI_KEY_SK1));
        (void)keymap_save();
        CHECK((flashsim_erased_from >= from) && (flashsim_erased_to <= to),
              "a save on blocks then zeros: sectors 0x%06lX - 0x%06lX erased, expected within 0x%06lX - 0x%06lX",
              (unsigned long)flashsim_erased_from, (unsigned long)flashsim_erased_to, (unsigned long)from,
              (unsigned long)to);
        CHECK(flashsim_erases <= (to - from) / FLASH_SECTOR_SIZE,
              "a save on blocks then zeros: %u sector erases, more than the %lu sectors from the break to the end",
              flashsim_erases, (unsigned long)((to - from) / FLASH_SECTOR_SIZE));
    }

    power_cuts(&(start_t){"power cut, blocks then zeros", blocks_then_zeros, false, true});
    power_cuts(&(start_t){"power cut, block across a sector", zeros_before_a_sector, false, false});
    power_cuts(&(start_t){"power cut, header across a sector", header_across_a_sector, false, false});
    power_cuts(&(start_t){"power cut, NXDN ID then two bytes", nxdn_id_then_two_bytes, false, false});

    nxdn_id_fallback();

    printf("\n%d of %d checks passed\n", checks - failures, checks);
    return failures ? 1 : 0;
}
