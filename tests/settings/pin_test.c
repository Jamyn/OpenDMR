// The power-on and lock PINs (src/services/security.c), PC test: the block it keeps in the data flash (24 bytes at
// 0x6100) on an in-memory flash, the radio's flash ID set per case. A failed write here leaves the flash as it was
// (the real driver can fail after its erase: not played here). The PIN hash scheme (FNV-1a 64 over salt, flash ID and
// digits, 4096 rounds) is pinned by a block made offline: a change to it would make every PIN set before a firmware
// update fail after it.
// pytest -k pin, or: ./settings_pin <scenario>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "datetime.h"
#include "flash.h"
#include "security.h"
#include "systime.h"

#define ADDRESS 0x6100
#define BLOCK   24
#define WINDOW  0x10000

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

/* Fakes: the data flash window, the clock */

static uint8_t window[WINDOW];
static uint64_t unique_id = 0x0123456789ABCDEFull;
static bool write_fails, read_fails;
static int writes;
static uint32_t now_ms = 1000, now_utc = 1767225600u;

uint64_t flash_unique_id(void)
{
    return unique_id;
}

bool flash_read(uint32_t address, uint8_t *data, uint32_t length)
{
    if (read_fails || (address + length > WINDOW)) {
        return false;
    }
    memcpy(data, window + address, length);
    return true;
}

bool flash_write(uint32_t address, const uint8_t *data, uint32_t length)
{
    if (address + length > WINDOW) {
        fail("flash_write at 0x%X, %u bytes: outside the window", (unsigned)address, (unsigned)length);
        return false;
    }
    if (write_fails) {
        return false;
    }
    CHECK((address == ADDRESS) && (length == BLOCK), "flash_write at 0x%X, %u bytes, not the PIN block",
          (unsigned)address, (unsigned)length);
    memcpy(window + address, data, length);
    writes++;
    return true;
}

uint32_t systime_get_ms(void)
{
    return now_ms;
}

uint32_t datetime_now(void)
{
    return now_utc;
}

/* The block as stored */

static uint32_t rd32(const uint8_t *p)
{
    return p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint64_t rd64(const uint8_t *p)
{
    return rd32(p) | ((uint64_t)rd32(p + 4) << 32);
}

static uint64_t model_hash(uint32_t salt, uint64_t id, const char *digits)
{
    uint64_t hash = 0xCBF29CE484222325ull;
    const uint64_t prime = 0x100000001B3ull;

    for (int round = 0; round < 4096; round++) {
        for (int i = 0; i < 4; i++) {
            hash = (hash ^ ((salt >> (8 * i)) & 0xFF)) * prime;
        }
        for (int i = 0; i < 8; i++) {
            hash = (hash ^ ((id >> (8 * i)) & 0xFF)) * prime;
        }
        for (const char *d = digits; *d; d++) {
            hash = (hash ^ (uint8_t)*d) * prime;
        }
    }
    return hash;
}

static const uint8_t *stored(void)
{
    return window + ADDRESS;
}

static void erase(void)
{
    memset(window, 0xFF, sizeof(window));
}

// The block as security_load() reads it; the RAM salt and hash from before stay unless it replaces them, so the
// "stored" scenario checks a load in a fresh process
static void restart(void)
{
    security_set_locked(false);
    security_load();
}

static void expect_pin(const char *when, const char *right)
{
    static const char *wrong[] = {"0000", "9999", "12345", "123456", "123", "", "1234567"};

    CHECK(security_check_pin(right), "%s: %s not accepted", when, right);
    for (size_t i = 0; i < sizeof(wrong) / sizeof(wrong[0]); i++) {
        if (strcmp(wrong[i], right) != 0) {
            CHECK(!security_check_pin(wrong[i]), "%s: \"%s\" accepted (the PIN is %s)", when, wrong[i], right);
        }
    }
}

/* Scenarios */

// A block made offline from the format, in a fresh process before any PIN is set: the PIN a radio had before an
// update. Magic "PIN5", flags power-on + lock, set, salt 0x5A17C0DE, the hash of "4821" under this flash ID; made with
//   import struct
//   def h(salt, rid, pin):
//       x = 0xCBF29CE484222325
//       for _ in range(4096):
//           for b in struct.pack('<IQ', salt, rid) + pin.encode():
//               x = ((x ^ b) * 0x100000001B3) & (2**64 - 1)
//       return x
//   struct.pack('<IBB2xIIQ', 0x354E4950, 3, 1, 0x5A17C0DE, 0, h(0x5A17C0DE, 0x0123456789ABCDEF, '4821'))
static void scenario_stored(void)
{
    static const uint8_t record[BLOCK] = {0x50, 0x49, 0x4E, 0x35, 0x03, 0x01, 0x00, 0x00, 0xDE, 0xC0, 0x17, 0x5A,
                                          0x00, 0x00, 0x00, 0x00, 0x25, 0x43, 0xBF, 0x34, 0xAC, 0x45, 0x7E, 0xEE};

    erase();
    memcpy(window + ADDRESS, record, BLOCK);
    security_load();
    CHECK(security_boot_pin_on() && security_lock_pin_on() && security_has_pin(), "stored: the flags not read");
    CHECK(security_boot_locked() && security_secured(), "stored: the power-on PIN does not hold the radio");
    expect_pin("stored", "4821");
    CHECK(writes == 0, "stored: %d writes on load and check", writes);
    CHECK(model_hash(0x5A17C0DE, unique_id, "4821") == rd64(record + 16), "stored: this test's hash model");
    // each flag bit on its own: 01 the power-on PIN, 02 the lock PIN
    window[ADDRESS + 4] = 0x01;
    restart();
    CHECK(security_boot_pin_on() && !security_lock_pin_on() && security_boot_locked(), "stored: flags 01 read wrong");
    window[ADDRESS + 4] = 0x02;
    restart();
    CHECK(!security_boot_pin_on() && security_lock_pin_on() && !security_boot_locked(), "stored: flags 02 read wrong");
}

// An erased block (new radio, or tools/debug/pin_wipe.py): no PIN, nothing locked, neither PIN can be turned on
static void scenario_blank(void)
{
    erase();
    restart();
    CHECK(!security_has_pin() && !security_boot_pin_on() && !security_lock_pin_on(), "blank: a PIN is on");
    CHECK(!security_boot_locked() && !security_secured(), "blank: secured");
    CHECK(!security_check_pin("1234") && !security_check_pin("FFFF"), "blank: a PIN accepted with none set");
    security_set_boot_pin(true);
    security_set_lock_pin(true);
    CHECK(!security_boot_pin_on() && !security_lock_pin_on() && (writes == 0),
          "blank: a PIN turned on without one set (%d writes)", writes);
    security_set_locked(true);
    CHECK(!security_secured(), "blank: the keypad lock secured the radio with no lock PIN");
}

// A PIN set, turned on, and still there after a restart; the digits not kept, the hash the stated scheme's
static void scenario_set(void)
{
    erase();
    restart();
    CHECK(security_set_pin("4821") && (writes == 1), "set: 4821 refused (%d writes)", writes);
    CHECK(rd32(stored()) == 0x354E4950u, "set: magic 0x%08X, expected \"PIN5\"", (unsigned)rd32(stored()));
    CHECK(stored()[5] == 1, "set: set byte %u", stored()[5]);
    CHECK(rd64(stored() + 16) == model_hash(rd32(stored() + 8), unique_id, "4821"),
          "set: the stored hash is not FNV-1a 64 x 4096 of salt, flash ID and digits");
    for (int i = 0; i + 4 <= BLOCK; i++) {
        CHECK(memcmp(stored() + i, "4821", 4) != 0, "set: the digits are in the block in clear, at %d", i);
    }
    expect_pin("set", "4821");
    CHECK(!security_has_pin(), "set: a PIN set is not yet a PIN on");

    security_set_boot_pin(true);
    CHECK(security_boot_pin_on() && security_has_pin() && (writes == 2), "set: power-on PIN not on (%d writes)",
          writes);
    security_set_boot_pin(true);
    CHECK(writes == 2, "set: turning on a PIN already on wrote the flash");
    CHECK(!security_boot_locked(), "set: turning the power-on PIN on locked the running radio");

    restart();
    CHECK(security_boot_pin_on() && security_boot_locked() && security_secured(),
          "set: after a restart the power-on PIN does not hold the radio");
    expect_pin("restart", "4821");
    security_boot_unlocked();
    CHECK(!security_boot_locked() && !security_secured(), "set: still secured after the PIN was entered");

    // 6 digits, and a new PIN in place of the old one
    CHECK(security_set_pin("905173"), "set: 905173 refused");
    expect_pin("new PIN", "905173");
    CHECK(!security_check_pin("4821"), "set: the old PIN still accepted");
    restart();
    expect_pin("new PIN after a restart", "905173");
    CHECK(security_boot_pin_on(), "set: a new PIN turned the power-on PIN off");
}

// Not 4 - 6 digits: refused, nothing written, the PIN before still the one
static void scenario_refused(void)
{
    static const char *bad[] = {"", "1", "123", "1234567", "12345678901", "12a4", "12 4", "-123", "1234\n", "+1234",
                                "\xEF\xBC\x91\xEF\xBC\x92\xEF\xBC\x93\xEF\xBC\x94"}; // full-width 1234, UTF-8

    erase();
    restart();
    CHECK(security_set_pin("2468"), "refused: 2468 refused");
    int before = writes;
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        CHECK(!security_set_pin(bad[i]), "refused: \"%s\" accepted as a PIN", bad[i]);
    }
    CHECK(writes == before, "refused: %d writes for refused PINs", writes - before);
    expect_pin("refused", "2468");
    CHECK(security_set_pin("0000") && security_check_pin("0000"), "refused: 0000 (all zeros) refused");
    CHECK(security_set_pin("31415") && security_check_pin("31415"), "refused: 5 digits refused");
    CHECK(security_set_pin("999999") && security_check_pin("999999"), "refused: 999999 refused");
}

// A write that fails: the radio keeps what it had in RAM. The fake leaves the flash untouched, so the stored block's
// comparison holds by construction here; the restart at the end checks what RAM and flash agree on
static void scenario_write_fails(void)
{
    erase();
    restart();
    write_fails = true;
    CHECK(!security_set_pin("1357"), "write fails: set_pin reported saved");
    CHECK(!security_check_pin("1357"), "write fails: the unsaved PIN accepted");
    write_fails = false;

    CHECK(security_set_pin("1357"), "write fails: 1357 refused");
    uint8_t saved[BLOCK];
    memcpy(saved, stored(), BLOCK);
    write_fails = true;
    now_ms += 5000;
    CHECK(!security_set_pin("8642"), "write fails: a new PIN reported saved");
    expect_pin("new PIN not saved", "1357");
    security_set_boot_pin(true);
    security_set_lock_pin(true);
    CHECK(!security_boot_pin_on() && !security_lock_pin_on(), "write fails: a PIN shows on but was not saved");
    write_fails = false;
    CHECK(memcmp(saved, stored(), BLOCK) == 0, "write fails: the stored block changed");
    // and turning off
    security_set_lock_pin(true);
    write_fails = true;
    security_set_lock_pin(false);
    CHECK(security_lock_pin_on(), "write fails: the lock PIN shows off but is still on in the flash");
    write_fails = false;
    restart();
    expect_pin("after the failures", "1357");
    CHECK(security_lock_pin_on() && !security_boot_pin_on(), "write fails: the flags after a restart");
}

// The block copied to another radio (another flash ID) does not verify there; a bad block is no PIN
static void scenario_other_radio(void)
{
    erase();
    restart();
    CHECK(security_set_pin("3141"), "other radio: 3141 refused");
    security_set_boot_pin(true);
    unique_id ^= 1;
    restart();
    CHECK(!security_check_pin("3141"), "other radio: the PIN verifies under another flash ID");
    unique_id ^= 1;
    restart();
    expect_pin("this radio again", "3141");

    // the same PIN set twice gets another salt, so another hash
    uint64_t first = rd64(stored() + 16);
    now_ms += 1234;
    now_utc += 77;
    CHECK(security_set_pin("3141"), "other radio: 3141 again refused");
    CHECK(rd64(stored() + 16) != first, "other radio: the same PIN set again stored the same hash");
}

static void scenario_bad_block(void)
{
    // magic wrong, set > 1: no PIN; set 0 with flags on (a block written by hand): the flags dropped
    static const struct {
        const char *what;
        int offset;
        uint8_t value;
    } edits[] = {{"magic", 0, 'X'}, {"set 2", 5, 2}, {"set 0xFF", 5, 0xFF}, {"set 0", 5, 0}};

    for (size_t i = 0; i < sizeof(edits) / sizeof(edits[0]); i++) {
        erase();
        restart();
        CHECK(security_set_pin("2718"), "bad block: 2718 refused");
        security_set_boot_pin(true);
        security_set_lock_pin(true);
        window[ADDRESS + edits[i].offset] = edits[i].value;
        restart();
        CHECK(!security_has_pin() && !security_boot_locked() && !security_secured(), "bad block (%s): a PIN is on",
              edits[i].what);
        CHECK(!security_check_pin("2718"), "bad block (%s): the PIN accepted", edits[i].what);
    }
}

// The keypad lock secures the radio only with the lock PIN on; the power-on PIN until it is entered
static void scenario_secured(void)
{
    erase();
    restart();
    CHECK(security_set_pin("1111"), "secured: 1111 refused");
    security_set_locked(true);
    CHECK(!security_secured(), "secured: keypad lock without the lock PIN secured the radio");
    security_set_lock_pin(true);
    CHECK(security_has_pin() && !security_boot_pin_on(), "secured: has_pin with the lock PIN alone");
    CHECK(security_secured(), "secured: keypad lock with the lock PIN on not secured");
    security_set_locked(false);
    CHECK(!security_secured(), "secured: still secured after unlocking");
    security_set_locked(true);
    security_set_lock_pin(false);
    CHECK(!security_secured(), "secured: lock PIN turned off, still secured");
    CHECK(security_has_pin() == false, "secured: has_pin with both off");
    CHECK(security_check_pin("1111"), "secured: the PIN forgotten when both were turned off");
}

// security_keep_block() on a CPS sector (called here directly, not through cable_link.c): the sector with the block
// gets the stored block put back; other sectors untouched
static void scenario_cps_sector(void)
{
    uint8_t sector[4096], before[4096];

    erase();
    restart();
    CHECK(security_set_pin("5555"), "cps: 5555 refused");
    security_set_boot_pin(true);
    for (uint32_t base = 0x5000; base <= 0x7000; base += 0x1000) {
        memset(sector, 0xA5, sizeof(sector));
        memcpy(before, sector, sizeof(sector));
        security_keep_block(base, sector);
        if (base == 0x6000) {
            CHECK(memcmp(sector + 0x100, stored(), BLOCK) == 0, "cps: sector 0x6000 lost the PIN block");
            CHECK((memcmp(sector, before, 0x100) == 0) &&
                      (memcmp(sector + 0x100 + BLOCK, before + 0x100 + BLOCK, sizeof(sector) - 0x100 - BLOCK) == 0),
                  "cps: sector 0x6000 changed outside the PIN block");
        } else {
            CHECK(memcmp(sector, before, sizeof(sector)) == 0, "cps: sector 0x%X changed", (unsigned)base);
        }
    }
    // the sector written back as the CPS sent it, with the block put back: the PIN still on
    memset(sector, 0, sizeof(sector));
    security_keep_block(0x6000, sector);
    memcpy(window + 0x6000, sector, sizeof(sector));
    restart();
    CHECK(security_boot_pin_on(), "cps: the power-on PIN off after a CPS write");
    expect_pin("after a CPS write", "5555");
    // no PIN: the erased block is kept, so a codeplug from a radio with a PIN does not bring one
    erase();
    restart();
    memset(sector, 0, sizeof(sector));
    security_keep_block(0x6000, sector);
    for (int i = 0; i < BLOCK; i++) {
        CHECK(sector[0x100 + i] == 0xFF, "cps: blank radio, byte %d of the kept block 0x%02X", i, sector[0x100 + i]);
    }
}

static const struct {
    const char *name;
    void (*run)(void);
} scenarios[] = {
    {"stored", scenario_stored},
    {"blank", scenario_blank},
    {"set", scenario_set},
    {"refused", scenario_refused},
    {"write_fails", scenario_write_fails},
    {"other_radio", scenario_other_radio},
    {"bad_block", scenario_bad_block},
    {"secured", scenario_secured},
    {"cps_sector", scenario_cps_sector},
};

int main(int argc, char **argv)
{
    if (argc != 2) {
        printf("usage: %s <scenario>\n", argv[0]);
        return 2;
    }
    for (size_t i = 0; i < sizeof(scenarios) / sizeof(scenarios[0]); i++) {
        if (strcmp(argv[1], scenarios[i].name) == 0) {
            scenarios[i].run();
            return failures ? 1 : 0;
        }
    }
    printf("unknown scenario %s\n", argv[1]);
    return 2;
}
