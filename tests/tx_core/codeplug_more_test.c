// The codeplug (src/services/codeplug.c) over the whole data flash window: zones in both formats, channels in every
// bank, the VFOs, contacts, DTMF contacts, RX group lists, the last used table, the power of all channels. Each write
// is checked against a copy of the flash taken before it: only the bytes of its own record may change.
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "flash.h"
#include "codeplug.h"

static int failures;

static void check(bool ok, const char *fmt, ...)
{
    va_list ap;

    if (ok) {
        return;
    }
    va_start(ap, fmt);
    printf("FAIL ");
    vprintf(fmt, ap);
    printf("\n");
    va_end(ap);
    failures++;
}

/* The flash window as far as the codeplug goes (the RX group lists end at 0xAEB20); past it reads erased */

#define FLASH_BYTES 0xB0000
static uint8_t flash[FLASH_BYTES];
static uint8_t before[FLASH_BYTES];
static bool flash_fails;
static int fail_after = -1; // writes that succeed before every one fails
static int batch_depth;
static void (*power_off_save)(void);

bool flash_read(uint32_t address, uint8_t *data, uint32_t length)
{
    if (flash_fails) {
        return false;
    }
    for (uint32_t i = 0; i < length; i++) {
        data[i] = ((address + i) < FLASH_BYTES) ? flash[address + i] : 0xFF;
    }
    return true;
}

bool flash_write(uint32_t address, const uint8_t *data, uint32_t length)
{
    if (flash_fails || (fail_after == 0)) {
        return false;
    }
    if (fail_after > 0) {
        fail_after--;
    }
    if ((address > FLASH_BYTES) || (length > (FLASH_BYTES - address))) {
        printf("FAIL a write of %u octets at 0x%X, past the codeplug\n", (unsigned)length, (unsigned)address);
        exit(1);
    }
    memcpy(&flash[address], data, length);
    return true;
}

void flash_batch_start(void) { batch_depth++; }
bool flash_batch_end(void)
{
    batch_depth--;
    return !flash_fails && (fail_after != 0);
}
void power_off_save_register(void (*save)(void)) { power_off_save = save; }
void vPortEnterCritical(void) {}
void vPortExitCritical(void) {}

static void erase(void)
{
    memset(flash, 0xFF, sizeof(flash));
    flash_fails = false;
    fail_after = -1;
}

static void put(uint32_t address, const void *data, uint32_t length)
{
    memcpy(&flash[address], data, length);
}

static void snapshot(void)
{
    memcpy(before, flash, sizeof(flash));
}

// Every byte changed since snapshot() inside [from, from + length) (several ranges: pairs, ended by length 0)
static void expect_changes_within(const char *label, ...)
{
    uint32_t ranges[16][2];
    int n = 0;
    va_list ap;

    va_start(ap, label);
    for (;;) {
        uint32_t from = va_arg(ap, uint32_t);
        uint32_t length = va_arg(ap, uint32_t);

        if (length == 0) {
            break;
        }
        ranges[n][0] = from;
        ranges[n][1] = length;
        n++;
    }
    va_end(ap);
    for (uint32_t a = 0; a < FLASH_BYTES; a++) {
        if (flash[a] == before[a]) {
            continue;
        }
        bool inside = false;

        for (int i = 0; i < n; i++) {
            inside |= (a >= ranges[i][0]) && (a < ranges[i][0] + ranges[i][1]);
        }
        if (!inside) {
            check(false, "%s: the octet at 0x%X changed (0x%02X to 0x%02X)", label, (unsigned)a, before[a], flash[a]);
            return;
        }
    }
}
#define CHANGES_WITHIN(label, ...) expect_changes_within(label, __VA_ARGS__, (uint32_t)0, (uint32_t)0)

static void expect_unchanged(const char *label)
{
    check(memcmp(before, flash, sizeof(flash)) == 0, "%s: the flash changed", label);
}

/* The layout (OpenGD77 codeplug, DM-32 build): the "flash" part from 128 KB */

#define FLASH_PART            0x20000
#define CHANNEL_SIZE          56
#define BANK0_HEADER          0x3780
#define BANK0_CHANNELS        0x3790
#define BANK1_HEADER          (FLASH_PART + 0x7B1B0)
#define BANK_STRIDE           (16 + (128 * CHANNEL_SIZE)) // a bank: its 16 octet table, then 128 channels
#define ZONE_BITMAP           0x8010
#define ZONE_LIST             0x8030
#define VFO_A                 0x7590
#define LAST_USED             0x6000
#define CONTACTS              (FLASH_PART + 0x87620)
#define CONTACT_SIZE          24
#define RX_GROUP_LENGTHS      (FLASH_PART + 0x8D620)
#define RX_GROUPS             (FLASH_PART + 0x8D6A0)
#define RX_GROUP_SIZE         80
#define DTMF_CONTACTS         0x2F88
#define APRS_CONFIGS          0x1588
#define POWER_OFFSET          25 // libre_dmr_power in a channel record

static uint32_t bank_header(int bank)
{
    return (bank == 0) ? BANK0_HEADER : (BANK1_HEADER + (uint32_t)(bank - 1) * BANK_STRIDE);
}

// Channel n: bank (n - 1) / 128, place (n - 1) % 128 after that bank's table
static uint32_t channel_at(int number)
{
    int bank = (number - 1) / 128;
    int place = (number - 1) % 128;

    return ((bank == 0) ? BANK0_CHANNELS : (bank_header(bank) + 16)) + (uint32_t)place * CHANNEL_SIZE;
}

static void mark_channel(int number)
{
    int bank = (number - 1) / 128;
    int place = (number - 1) % 128;
    uint32_t at = bank_header(bank) + (uint32_t)(place / 8);

    flash[at] |= (uint8_t)(1 << (place % 8));
}

static void clear_tables(void)
{
    for (int bank = 0; bank < 8; bank++) {
        memset(&flash[bank_header(bank)], 0, 16);
    }
    memset(&flash[ZONE_BITMAP], 0, 32);
    memset(&flash[RX_GROUP_LENGTHS], 0, 76);
}

static void put_le32(uint32_t at, uint32_t v)
{
    uint8_t b[4] = {(uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24)};
    put(at, b, 4);
}

static void put_le16(uint32_t at, uint16_t v)
{
    uint8_t b[2] = {(uint8_t)v, (uint8_t)(v >> 8)};
    put(at, b, 2);
}

// A channel record as the CPS writes it: the name, BCD frequencies and CTCSS, mode 0 analog / 1 digital
static void put_channel(int number, const char *name, uint32_t rx_bcd, uint32_t tx_bcd, uint8_t mode,
                        uint8_t opendmr_mode, uint16_t rx_tone, uint16_t tx_tone, uint8_t sql)
{
    uint32_t at = channel_at(number);

    memset(&flash[at], 0, CHANNEL_SIZE);
    memset(&flash[at], 0xFF, 16);
    memcpy(&flash[at], name, strlen(name));
    put_le32(at + 16, rx_bcd);
    put_le32(at + 20, tx_bcd);
    flash[at + 24] = mode;
    put_le16(at + 32, rx_tone);
    put_le16(at + 34, tx_tone);
    flash[at + 37] = opendmr_mode;
    flash[at + 55] = sql;
    mark_channel(number);
}

static void name16(char out[16], const char *s)
{
    memset(out, 0xFF, 16);
    memcpy(out, s, strlen(s));
}

/* Scenarios */

// A never written window: no zones, no channels, no contacts, no DTMF contacts; reads past it erased
static void blank(void)
{
    codeplug_zone_t zone;
    codeplug_channel_t c;
    codeplug_contact_t contact;
    codeplug_dtmf_contact_t dtmf;
    char name[9];

    erase();
    codeplug_init();
    check(codeplug_zone_count() == 1 && codeplug_get_zone(0, &zone) && zone.index == -1 && zone.channel_count == 0,
          "blank: not only the empty All channels zone");
    check(!codeplug_get_zone(1, &zone) && zone.index == -2, "blank: a zone after All channels");
    check(codeplug_channel_count() == 0 && !codeplug_channel_in_use(1) && !codeplug_channel_in_use(1024),
          "blank: channels in use");
    check(codeplug_contact_count(-1) == 0 && codeplug_contact_at(0, -1) == 0 && codeplug_contact_free_index() == 1,
          "blank: contacts");
    check(codeplug_dtmf_contact_count() == 0 && !codeplug_get_dtmf_contact(0, &dtmf) && (uint8_t)dtmf.name[0] == 0xFF,
          "blank: DTMF contacts");
    check(codeplug_contact_find(91, CODEPLUG_CALL_GROUP, 0) == 0, "blank: a contact found");
    check(codeplug_get_last_used_channel(-1) == 1 && codeplug_get_last_used_channel(0) == 0, "blank: last used");
    codeplug_get_radio_name(name);
    check(name[0] == 0, "blank: radio name '%s'", name);
    check(codeplug_get_channel(1, &c) && c.not_in_codeplug_distance_x10 == -1, "blank: channel 1 unreadable");
    check(c.mode == CODEPLUG_MODE_DMR && c.sql == 10, "blank channel: mode %d sql %d", c.mode, c.sql);
    check(!codeplug_get_contact(0, &contact) && !codeplug_get_contact(1025, &contact), "contact out of range read");
    check(codeplug_get_contact(1024, &contact) && contact.index == 1024, "the last contact not readable");
    // an erased RX group length table reads as every list in use: bounded, and no member is a contact
    codeplug_rx_group_t g;
    for (int n = 1; n <= 76; n++) {
        if (codeplug_get_rx_group(n, &g)) {
            check(g.contact_count <= 32, "blank: group %d has %d contacts", n, g.contact_count);
            for (int i = 0; i < g.contact_count; i++) {
                check(!codeplug_get_contact(g.contacts[i], &contact), "blank: group %d member %u is a contact", n,
                      g.contacts[i]);
            }
        }
    }
    // power off with nothing changed: nothing written
    snapshot();
    check(power_off_save != NULL, "no power off save registered");
    power_off_save();
    expect_unchanged("power off without a change");
}

// Zones, 16 channels each (the original format): the n-th zone in use (holes in the list), its channels up to the
// first 0; a zone marked in use but erased stays within 16 channels, those numbers no channel
static void zones16(void)
{
    codeplug_zone_t zone;
    char name[16];
    uint16_t ch[16] = {0};

    erase();
    clear_tables();
    for (int n = 1; n <= 5; n++) {
        put_channel(n, "CH", 0x14652000, 0x14652000, 0, 0, 0xFFFF, 0xFFFF, 5);
    }
    flash[ZONE_BITMAP] = 0xA5; // zones 0, 2, 5, 7
    name16(name, "Zone A");
    put(ZONE_LIST, name, 16);
    ch[0] = 1, ch[1] = 3, ch[2] = 5;
    put(ZONE_LIST + 16, ch, 32);
    name16(name, "Zone C");
    put(ZONE_LIST + 2 * 48, name, 16);
    for (int i = 0; i < 16; i++) {
        ch[i] = (uint16_t)(i % 5 + 1);
    }
    put(ZONE_LIST + 2 * 48 + 16, ch, 32);
    // zone 5: in use, never written (all 0xFF); zone 7: two channels
    memset(ch, 0, sizeof(ch));
    ch[0] = 2, ch[1] = 1;
    name16(name, "Zone H");
    put(ZONE_LIST + 7 * 48, name, 16);
    put(ZONE_LIST + 7 * 48 + 16, ch, 32);
    codeplug_init();
    check(codeplug_zone_count() == 5, "zone count %d, expected 3 + All channels", codeplug_zone_count());
    check(codeplug_get_zone(0, &zone) && zone.index == 0 && strncmp(zone.name, "Zone A", 6) == 0 &&
              zone.channel_count == 3 && zone.channels[2] == 5 && zone.channels[3] == 0,
          "zone 0: index %d count %d", zone.index, zone.channel_count);
    check(codeplug_get_zone(1, &zone) && zone.index == 2 && zone.channel_count == 16 && zone.channels[15] == 1,
          "zone 1 (list place 2): index %d count %d", zone.index, zone.channel_count);
    for (int i = 16; i < CODEPLUG_ZONE_CHANNELS; i++) {
        check(zone.channels[i] == 0, "a full 16 channel zone: slot %d is %u", i, zone.channels[i]);
    }
    check(codeplug_get_zone(2, &zone) && zone.index == 5 && zone.channel_count <= 16, "erased zone: index %d count %d",
          zone.index, zone.channel_count);
    for (int i = 0; i < zone.channel_count; i++) {
        codeplug_channel_t c;

        check(!codeplug_channel_in_use(zone.channels[i]) && !codeplug_get_channel(zone.channels[i], &c),
              "erased zone: slot %d (%u) reads as a channel", i, zone.channels[i]);
    }
    check(codeplug_get_zone(4, &zone) && zone.index == -1 && zone.channel_count == 5 &&
              strcmp(zone.name, "All channels") == 0,
          "the last zone not All channels with the 5 channels");
    check(!codeplug_get_zone(5, &zone) && !codeplug_get_zone(-1, &zone), "a zone past the list");

    // appending writes the zone's own 48 octets only
    snapshot();
    check(codeplug_add_channel_to_zone(0, 4), "channel 4 not added to zone 0");
    CHANGES_WITHIN("zone 0 append", (uint32_t)ZONE_LIST, (uint32_t)48);
    check(codeplug_get_zone(0, &zone) && zone.channel_count == 4 && zone.channels[3] == 4, "append not read back");
    check(memcmp(zone.name, "Zone A", 6) == 0, "the zone name lost");
    snapshot();
    check(!codeplug_add_channel_to_zone(1, 2), "a full zone took a channel");
    check(!codeplug_add_channel_to_zone(0, 4), "a channel added twice");
    check(!codeplug_add_channel_to_zone(0, 6), "a channel not in use added");
    check(!codeplug_add_channel_to_zone(0, 0) && !codeplug_add_channel_to_zone(0, 1025), "channel out of range added");
    check(!codeplug_add_channel_to_zone(4, 1), "added to All channels");
    check(!codeplug_add_channel_to_zone(9, 1), "added to a zone not in the list");
    expect_unchanged("refused appends");
    snapshot();
    check(codeplug_add_channel_to_zone(3, 5), "channel 5 not added to the zone at place 7");
    CHANGES_WITHIN("place 7 append", (uint32_t)(ZONE_LIST + 7 * 48), (uint32_t)48);
    check(codeplug_get_zone(3, &zone) && zone.channel_count == 3 && zone.channels[2] == 5 &&
              memcmp(zone.name, "Zone H", 6) == 0,
          "place 7 append not read back");
    flash_fails = true;
    check(!codeplug_add_channel_to_zone(0, 2), "an append reported done when the flash failed");
    flash_fails = false;
}

// 80 channels a zone (OpenGD77 format, 176 octets): told by the high byte of a channel number at 0x806F
static void zones80(void)
{
    codeplug_zone_t zone;
    char name[16];
    uint16_t ch[80];

    erase();
    clear_tables();
    for (int n = 1; n <= 300; n++) {
        put_channel(n, "CH", 0x43000000, 0x43000000, 1, 0, 0xFFFF, 0xFFFF, 5);
    }
    // zones 0, 33, 67 (the last place) and 70 (past the 68 places)
    flash[ZONE_BITMAP] = 0x01;
    flash[ZONE_BITMAP + 4] = 0x02;
    flash[ZONE_BITMAP + 8] = 0x48;
    for (int i = 0; i < 80; i++) {
        ch[i] = (uint16_t)(i + 200); // 200 .. 279: 0x00C8 .. 0x0117 (high bytes 0 and 1)
    }
    name16(name, "Full");
    put(ZONE_LIST, name, 16);
    put(ZONE_LIST + 16, ch, 160);
    memset(ch, 0, sizeof(ch));
    ch[0] = 129, ch[1] = 256, ch[2] = 257;
    name16(name, "Mid");
    put(ZONE_LIST + 33 * 176, name, 16);
    put(ZONE_LIST + 33 * 176 + 16, ch, 160);
    name16(name, "Last");
    put(ZONE_LIST + 67 * 176, name, 16);
    memset(ch, 0, sizeof(ch));
    ch[0] = 1;
    put(ZONE_LIST + 67 * 176 + 16, ch, 160);
    put(ZONE_LIST + 70 * 176 + 16, ch, 160);
    codeplug_init();
    check(codeplug_zone_count() == 5, "zone count %d", codeplug_zone_count());
    check(codeplug_get_zone(0, &zone) && zone.channel_count == 80 && zone.channels[79] == 279,
          "a full 80 channel zone: %d channels", zone.channel_count);
    check(codeplug_get_zone(1, &zone) && zone.index == 33 && zone.channel_count == 3 && zone.channels[1] == 256,
          "zone place 33: index %d count %d", zone.index, zone.channel_count);
    check(codeplug_get_zone(2, &zone) && zone.index == 67 && zone.channel_count == 1, "zone place 67");

    snapshot();
    check(codeplug_add_channel_to_zone(1, 300), "channel 300 not added to the zone at place 33");
    CHANGES_WITHIN("place 33 append", (uint32_t)(ZONE_LIST + 33 * 176), (uint32_t)176);
    check(codeplug_get_zone(1, &zone) && zone.channel_count == 4 && zone.channels[3] == 300, "not read back");
    snapshot();
    check(codeplug_add_channel_to_zone(2, 2), "channel 2 not added to the last place");
    CHANGES_WITHIN("place 67 append", (uint32_t)(ZONE_LIST + 67 * 176), (uint32_t)176);
    snapshot();
    check(!codeplug_add_channel_to_zone(0, 3), "a full 80 channel zone took a channel");
    check(codeplug_get_zone(3, &zone) && zone.index == 70, "the zone at place 70 not listed");
    check(!codeplug_add_channel_to_zone(3, 3), "written at place 70, past the 68 zones");
    expect_unchanged("refused 80 channel appends");
}

// Channels: each bank's place, the record encoded as the CPS does, the neighbours untouched
static void channels(void)
{
    static const int numbers[] = {1, 2, 128, 129, 200, 256, 257, 640, 897, 1023, 1024};
    codeplug_channel_t c, r;

    erase();
    clear_tables();
    codeplug_init();
    for (size_t i = 0; i < sizeof(numbers) / sizeof(numbers[0]); i++) {
        int n = numbers[i];

        memset(&c, 0, sizeof(c));
        memset(c.name, 0xFF, sizeof(c.name));
        memcpy(c.name, "Ch", 2);
        c.rx_freq = 14652000 + (uint32_t)n;
        c.tx_freq = 14712500;
        c.mode = CODEPLUG_MODE_FM;
        c.rx_tone = 885;    // 88.5 Hz
        c.tx_tone = 0x8023; // D023N
        c.sql = 7;
        c.flag4 = 0x42;
        snapshot();
        check(codeplug_write_channel(n, &c), "channel %d not written", n);
        CHANGES_WITHIN("channel write", channel_at(n), (uint32_t)CHANNEL_SIZE);
        uint32_t at = channel_at(n);
        uint32_t rx_bcd = flash[at + 16] | (flash[at + 17] << 8) | (flash[at + 18] << 16) | ((uint32_t)flash[at + 19] << 24);
        char want[9];

        snprintf(want, sizeof(want), "%08u", (unsigned)c.rx_freq);
        char got[9];
        snprintf(got, sizeof(got), "%08x", (unsigned)rx_bcd);
        check(strcmp(want, got) == 0, "channel %d: rx frequency stored %s, expected BCD %s", n, got, want);
        check(flash[at + 32] == 0x85 && flash[at + 33] == 0x08 && flash[at + 34] == 0x23 && flash[at + 35] == 0x80,
              "channel %d: tones stored %02x%02x %02x%02x", n, flash[at + 33], flash[at + 32], flash[at + 35],
              flash[at + 34]);
        check(flash[at + 24] == 0 && flash[at + 37] == 0 && flash[at + 55] == 7 && flash[at + 51] == 0x42,
              "channel %d: mode / squelch / flags stored", n);
        check(codeplug_get_channel(n, &r) && r.rx_freq == c.rx_freq && r.tx_freq == c.tx_freq && r.rx_tone == 885 &&
                  r.tx_tone == 0x8023 && r.mode == CODEPLUG_MODE_FM && r.sql == 7,
              "channel %d not read back", n);
    }
    snapshot();
    check(!codeplug_write_channel(0, &c) && !codeplug_write_channel(1025, &c) && !codeplug_write_channel(-5, &c),
          "a channel out of range written");
    expect_unchanged("channel out of range");
    check(!codeplug_get_channel(0, &r) && !codeplug_get_channel(1025, &r), "a channel out of range read");

    // each mode as stored: mode 0 analog / 1 digital, the OpenDMR mode byte (0xA0 | n) for the others
    static const struct {
        uint8_t mode, stored_mode, stored_opendmr;
    } modes[] = {{CODEPLUG_MODE_FM, 0, 0x00},   {CODEPLUG_MODE_DMR, 1, 0x00},  {CODEPLUG_MODE_AM, 0, 0xA1},
                 {CODEPLUG_MODE_USB, 0, 0xA2},  {CODEPLUG_MODE_LSB, 0, 0xA3},  {CODEPLUG_MODE_P25, 1, 0xA4},
                 {CODEPLUG_MODE_NXDN, 1, 0xA5}, {CODEPLUG_MODE_M17, 1, 0xA6},  {CODEPLUG_MODE_YSF, 1, 0xA7}};
    for (size_t i = 0; i < sizeof(modes) / sizeof(modes[0]); i++) {
        c.mode = modes[i].mode;
        codeplug_write_channel(300, &c);
        check(flash[channel_at(300) + 24] == modes[i].stored_mode && flash[channel_at(300) + 37] == modes[i].stored_opendmr,
              "mode %d stored as %u / 0x%02x", modes[i].mode, flash[channel_at(300) + 24], flash[channel_at(300) + 37]);
        check(codeplug_get_channel(300, &r) && r.mode == modes[i].mode, "mode %d read back as %d", modes[i].mode,
              r.mode);
    }

    // a codeplug from elsewhere: Tx signalling 0 .. 3 in the OpenDMR byte is FM, a digital mode with any other byte DMR,
    // squelch over 21 the default, tone 0 none, D345 (no such code) D346
    put_channel(400, "Old", 0x14652000, 0x14652000, 0, 0x03, 0x0000, 0x8345, 99);
    check(codeplug_get_channel(400, &r) && r.mode == CODEPLUG_MODE_FM && r.sql == 10 && r.rx_tone == CODEPLUG_CSS_NONE &&
              r.tx_tone == 0x8346,
          "an old record: mode %d sql %d tones %04x %04x", r.mode, r.sql, r.rx_tone, r.tx_tone);
    put_channel(401, "Dig", 0x43000000, 0x43000000, 1, 0x55, 0xC123, 0x1000, 21);
    check(codeplug_get_channel(401, &r) && r.mode == CODEPLUG_MODE_DMR && r.sql == 21 && r.rx_tone == 0xC123 &&
              r.tx_tone == 1000,
          "a digital record: mode %d sql %d tones %04x %u", r.mode, r.sql, r.rx_tone, r.tx_tone);
    flash_fails = true;
    check(!codeplug_get_channel(1, &r) && !codeplug_write_channel(1, &c), "a failed flash read reported");
    flash_fails = false;
}

// A new channel: the first free number in any bank, its bit set in its bank's table; nothing else touched
static void new_channel(void)
{
    codeplug_channel_t c, r;

    erase();
    clear_tables();
    for (int n = 1; n <= 128; n++) {
        put_channel(n, "A", 0x14652000, 0x14652000, 0, 0, 0xFFFF, 0xFFFF, 5);
    }
    for (int n = 129; n <= 140; n++) {
        put_channel(n, "B", 0x14652000, 0x14652000, 0, 0, 0xFFFF, 0xFFFF, 5);
    }
    codeplug_init();
    check(codeplug_channel_count() == 140, "%d channels, expected 140", codeplug_channel_count());
    memset(&c, 0, sizeof(c));
    memset(c.name, 0xFF, sizeof(c.name));
    c.rx_freq = c.tx_freq = 44600000;
    c.mode = CODEPLUG_MODE_DMR;
    snapshot();
    check(codeplug_write_new_channel(&c) == 141, "the new channel not 141");
    CHANGES_WITHIN("new channel 141", channel_at(141), (uint32_t)CHANNEL_SIZE, bank_header(1) + 1,
                   (uint32_t)1);
    check(flash[bank_header(1) + 1] == 0x1F, "bank 1 table byte 1 is 0x%02X, expected 0x1F", flash[bank_header(1) + 1]);
    check(codeplug_channel_in_use(141) && codeplug_channel_count() == 141, "141 not in use after its save");
    check(codeplug_get_channel(141, &r) && r.rx_freq == 44600000 && r.mode == CODEPLUG_MODE_DMR, "141 not read back");

    // a hole is taken first; across a bank boundary
    flash[bank_header(0) + 15] = 0x7F; // channel 128 free
    codeplug_init();
    snapshot();
    check(codeplug_write_new_channel(&c) == 128, "the hole at 128 not taken");
    CHANGES_WITHIN("new channel 128", channel_at(128), (uint32_t)CHANNEL_SIZE, bank_header(0) + 15, (uint32_t)1);

    // the last bank's last place
    erase();
    clear_tables();
    for (int n = 1; n <= 1023; n++) {
        put_channel(n, "A", 0x14652000, 0x14652000, 0, 0, 0xFFFF, 0xFFFF, 5);
    }
    codeplug_init();
    snapshot();
    check(codeplug_write_new_channel(&c) == 1024, "the last place not 1024");
    CHANGES_WITHIN("new channel 1024", channel_at(1024), (uint32_t)CHANNEL_SIZE, bank_header(7) + 15, (uint32_t)1);
    snapshot();
    check(codeplug_write_new_channel(&c) == 0, "a channel added to a full codeplug");
    expect_unchanged("full codeplug");

    // the table write fails: no number given, the channel not counted
    erase();
    clear_tables();
    codeplug_init();
    fail_after = 1; // the record is written, its bit is not
    check(codeplug_write_new_channel(&c) == 0, "a channel without its table bit given a number");
    check(!codeplug_channel_in_use(1) && codeplug_channel_count() == 0, "a failed save counted");
    fail_after = -1;
}

// The VFOs: A and B side by side after channel 128's bank; erased or invalid ones read as 144 MHz FM
static void vfo(void)
{
    codeplug_channel_t c, r;

    erase();
    clear_tables();
    codeplug_init();
    check(!codeplug_read_vfo(2, &r) && !codeplug_read_vfo(-1, &r), "a third VFO read");
    check(codeplug_read_vfo(CODEPLUG_VFO_A, &r), "VFO A unreadable");
    check(r.rx_freq == 14400000 && r.tx_freq == 14400000 && r.mode == CODEPLUG_MODE_FM && r.sql == 10 &&
              r.rx_tone == CODEPLUG_CSS_NONE && r.tx_tone == CODEPLUG_CSS_NONE && (r.vfo_flag5 & 0xF0) == 0 &&
              r.not_in_codeplug_flag == 0x01,
          "erased VFO A: %u Hz mode %d sql %d flag %d", (unsigned)r.rx_freq, r.mode, r.sql, r.not_in_codeplug_flag);
    check(codeplug_read_vfo(CODEPLUG_VFO_B, &r) && r.not_in_codeplug_flag == 0x03, "VFO B's flag %d",
          r.not_in_codeplug_flag);

    memset(&c, 0, sizeof(c));
    memset(c.name, 0xFF, sizeof(c.name));
    c.rx_freq = 43312500;
    c.tx_freq = 43912500;
    c.mode = CODEPLUG_MODE_NXDN;
    c.vfo_flag5 = 0x35;
    c.rx_tone = c.tx_tone = CODEPLUG_CSS_NONE;
    c.sql = 3;
    snapshot();
    check(codeplug_write_vfo(CODEPLUG_VFO_B, &c), "VFO B not written");
    CHANGES_WITHIN("VFO B", (uint32_t)(VFO_A + CHANNEL_SIZE), (uint32_t)CHANNEL_SIZE);
    snapshot();
    c.rx_freq = c.tx_freq = 14652000;
    c.mode = CODEPLUG_MODE_AM;
    check(codeplug_write_vfo(CODEPLUG_VFO_A, &c), "VFO A not written");
    CHANGES_WITHIN("VFO A", (uint32_t)VFO_A, (uint32_t)CHANNEL_SIZE);
    check(codeplug_read_vfo(CODEPLUG_VFO_B, &r) && r.rx_freq == 43312500 && r.tx_freq == 43912500 &&
              r.mode == CODEPLUG_MODE_NXDN && r.vfo_flag5 == 0x35 && r.sql == 3,
          "VFO B not read back");
    check(codeplug_read_vfo(CODEPLUG_VFO_A, &r) && r.rx_freq == 14652000 && r.mode == CODEPLUG_MODE_AM,
          "VFO A not read back");
    snapshot();
    check(!codeplug_write_vfo(2, &c), "a third VFO written");
    expect_unchanged("VFO out of range");

    // a frequency the radio doesn't have: the default, its step back to the first
    c.rx_freq = 10000000;
    c.vfo_flag5 = 0x35;
    codeplug_write_vfo(CODEPLUG_VFO_A, &c);
    check(codeplug_read_vfo(CODEPLUG_VFO_A, &r) && r.rx_freq == 14400000 && r.mode == CODEPLUG_MODE_FM &&
              r.vfo_flag5 == 0x05,
          "an invalid VFO: %u Hz flag5 0x%02x", (unsigned)r.rx_freq, r.vfo_flag5);
    c.rx_freq = 14652000;
    c.tx_freq = 60000000;
    codeplug_write_vfo(CODEPLUG_VFO_A, &c);
    check(codeplug_read_vfo(CODEPLUG_VFO_A, &r) && r.tx_freq == 14400000, "an invalid VFO tx frequency kept");
    flash_fails = true;
    check(!codeplug_read_vfo(CODEPLUG_VFO_A, &r) && r.rx_freq == 14400000, "a failed read not the default");
    flash_fails = false;

    // the frequencies the radio has: the aviation band receive only, gaps between the bands
    static const struct {
        uint32_t f;
        bool valid, tx;
    } bands[] = {{10799999, false, false}, {10800000, true, false}, {13699750, true, false}, {13699751, false, false},
                 {13700000, true, true},   {18000000, true, true},  {18000001, false, false}, {20000000, true, true},
                 {27997500, true, true},   {27997501, false, false}, {28000000, true, true},  {52000000, true, true},
                 {52000001, false, false}};
    for (size_t i = 0; i < sizeof(bands) / sizeof(bands[0]); i++) {
        check(codeplug_frequency_is_valid(bands[i].f) == bands[i].valid &&
                  codeplug_frequency_can_transmit(bands[i].f) == bands[i].tx,
              "%u: valid %d tx %d", (unsigned)bands[i].f, codeplug_frequency_is_valid(bands[i].f),
              codeplug_frequency_can_transmit(bands[i].f));
    }
}

// The power of every channel in use and both VFOs: that byte only, in one batch
static void power_all(void)
{
    static const int used[] = {1, 77, 128, 129, 500, 1024};

    erase();
    clear_tables();
    for (size_t i = 0; i < sizeof(used) / sizeof(used[0]); i++) {
        put_channel(used[i], "P", 0x14652000, 0x14652000, 0, 0, 0xFFFF, 0xFFFF, 5);
    }
    put_channel(2, "unused", 0x14652000, 0x14652000, 0, 0, 0xFFFF, 0xFFFF, 5);
    flash[bank_header(0)] &= (uint8_t)~0x02; // written once, deleted since
    codeplug_init();
    snapshot();
    check(codeplug_set_all_power(7) == 6, "not 6 channels");
    check(batch_depth == 0, "the batch not ended");
    CHANGES_WITHIN("power", channel_at(1) + POWER_OFFSET, (uint32_t)1, channel_at(77) + POWER_OFFSET, (uint32_t)1,
                   channel_at(128) + POWER_OFFSET, (uint32_t)1, channel_at(129) + POWER_OFFSET, (uint32_t)1,
                   channel_at(500) + POWER_OFFSET, (uint32_t)1, channel_at(1024) + POWER_OFFSET, (uint32_t)1,
                   (uint32_t)(VFO_A + POWER_OFFSET), (uint32_t)1, (uint32_t)(VFO_A + CHANNEL_SIZE + POWER_OFFSET),
                   (uint32_t)1);
    for (size_t i = 0; i < sizeof(used) / sizeof(used[0]); i++) {
        check(flash[channel_at(used[i]) + POWER_OFFSET] == 7, "channel %d power not set", used[i]);
    }
    check(flash[VFO_A + POWER_OFFSET] == 7 && flash[VFO_A + CHANNEL_SIZE + POWER_OFFSET] == 7, "VFO power not set");
    check(flash[channel_at(2) + POWER_OFFSET] != 7, "a deleted channel's power set");
    fail_after = 2;
    check(codeplug_set_all_power(3) == -1, "a failed write not reported");
    fail_after = -1;
    check(batch_depth == 0, "the batch not ended after a failure");
}

static void put_contact(int index, const char *name, uint32_t id_bcd, uint8_t type, uint8_t ts)
{
    uint8_t rec[CONTACT_SIZE];

    memset(rec, 0xFF, sizeof(rec));
    memcpy(rec, name, strlen(name));
    rec[16] = (uint8_t)(id_bcd >> 24);
    rec[17] = (uint8_t)(id_bcd >> 16);
    rec[18] = (uint8_t)(id_bcd >> 8);
    rec[19] = (uint8_t)id_bcd;
    rec[20] = type;
    rec[21] = 0;
    rec[22] = 0;
    rec[23] = ts;
    put(CONTACTS + (uint32_t)(index - 1) * CONTACT_SIZE, rec, sizeof(rec));
}

// Contacts: free when the name starts 0xFF or the call type isn't one; found by number, type and timeslot; a save or
// delete writes its 24 octets only
static void contacts(void)
{
    codeplug_contact_t c;

    erase();
    clear_tables();
    put_contact(1, "TG91", 0x00000091, CODEPLUG_CALL_GROUP, CODEPLUG_CONTACT_NO_TS_OVERRIDE);
    put_contact(2, "TG91 TS2", 0x00000091, CODEPLUG_CALL_GROUP, CODEPLUG_CONTACT_TS2);
    put_contact(3, "Bad type", 0x00000092, 7, 1);
    put_contact(5, "Me", 0x03101234, CODEPLUG_CALL_PRIVATE, 1);
    put_contact(6, "All", 0x16777215, CODEPLUG_CALL_ALL, 1);
    put_contact(9, "TG91 TS1", 0x00000091, CODEPLUG_CALL_GROUP, 0);
    put_contact(1024, "Last", 0x00003100, CODEPLUG_CALL_GROUP, 1);
    flash[CONTACTS + 3 * CONTACT_SIZE + 16] = 0x12; // 4: a number but an erased name
    codeplug_init();
    check(codeplug_contact_count(-1) == 6, "%d contacts, expected 6", codeplug_contact_count(-1));
    check(codeplug_contact_count(CODEPLUG_CALL_GROUP) == 4 && codeplug_contact_count(CODEPLUG_CALL_PRIVATE) == 1 &&
              codeplug_contact_count(CODEPLUG_CALL_ALL) == 1 && codeplug_contact_count(3) == 0,
          "counts by type");
    check(codeplug_contact_at(0, -1) == 1 && codeplug_contact_at(2, -1) == 5 && codeplug_contact_at(5, -1) == 1024 &&
              codeplug_contact_at(6, -1) == 0,
          "contact_at over all types");
    check(codeplug_contact_at(0, CODEPLUG_CALL_PRIVATE) == 5 && codeplug_contact_at(2, CODEPLUG_CALL_GROUP) == 9 &&
              codeplug_contact_at(1, CODEPLUG_CALL_ALL) == 0,
          "contact_at by type");
    check(codeplug_contact_free_index() == 3, "the first free contact %d, expected 3 (the bad type)",
          codeplug_contact_free_index());
    check(codeplug_contact_find(91, CODEPLUG_CALL_GROUP, 0) == 1, "TG 91 any timeslot");
    check(codeplug_contact_find(91, CODEPLUG_CALL_GROUP, 2) == 2, "TG 91 on TS2");
    check(codeplug_contact_find(91, CODEPLUG_CALL_GROUP, 1) == 9, "TG 91 on TS1");
    check(codeplug_contact_find(3100, CODEPLUG_CALL_GROUP, 2) == 1024, "a timeslot not found falls back to the first");
    check(codeplug_contact_find(91, CODEPLUG_CALL_PRIVATE, 0) == 0, "TG 91 found as a private call");
    check(codeplug_contact_find(92, CODEPLUG_CALL_GROUP, 0) == 0, "a contact of no call type found");
    check(codeplug_contact_find(3101234 | 0x5000000, CODEPLUG_CALL_PRIVATE, 0) == 5, "the number not 24 bits");
    check(codeplug_contact_find(0xFFFFFF, CODEPLUG_CALL_GROUP, 0) == 6, "the all call not found by its number");
    check(codeplug_get_contact(5, &c) && c.id == 3101234 && c.call_type == CODEPLUG_CALL_PRIVATE && c.index == 5 &&
              memcmp(c.name, "Me", 2) == 0,
          "contact 5 read as %u", (unsigned)c.id);
    check(codeplug_contact_timeslot(&c) == 0, "no override read as %d", codeplug_contact_timeslot(&c));
    codeplug_get_contact(2, &c);
    check(codeplug_contact_timeslot(&c) == 2, "TS2 override");
    check(codeplug_contact_find_same(&c, 0) == 2 && codeplug_contact_find_same(&c, 2) == 0, "find_same TS2");
    codeplug_get_contact(9, &c);
    check(codeplug_contact_timeslot(&c) == 1 && codeplug_contact_find_same(&c, 0) == 9, "find_same TS1");
    memset(&c, 0xFF, sizeof(c));
    check(codeplug_contact_find_same(&c, 0) == 0, "a free contact found the same as another");

    // a save: its own 24 octets, the BCD number byte swapped; the counts follow
    memset(&c, 0xFF, sizeof(c));
    memcpy(c.name, "New", 3);
    c.id = 2350001;
    c.call_type = CODEPLUG_CALL_PRIVATE;
    c.ts_override = 1;
    snapshot();
    check(codeplug_save_contact(3, &c), "contact 3 not saved");
    CHANGES_WITHIN("contact 3", (uint32_t)(CONTACTS + 2 * CONTACT_SIZE), (uint32_t)CONTACT_SIZE);
    uint8_t *rec = &flash[CONTACTS + 2 * CONTACT_SIZE];
    check(rec[16] == 0x02 && rec[17] == 0x35 && rec[18] == 0x00 && rec[19] == 0x01 && rec[20] == 1,
          "contact 3 stored as %02x %02x %02x %02x type %u", rec[16], rec[17], rec[18], rec[19], rec[20]);
    check(codeplug_contact_count(CODEPLUG_CALL_PRIVATE) == 2 && codeplug_contact_free_index() == 4, "counts after save");
    // a group contact becomes private
    c.id = 91;
    snapshot();
    check(codeplug_save_contact(1, &c), "contact 1 not saved");
    CHANGES_WITHIN("contact 1", (uint32_t)CONTACTS, (uint32_t)CONTACT_SIZE);
    check(codeplug_contact_count(CODEPLUG_CALL_GROUP) == 3 && codeplug_contact_count(CODEPLUG_CALL_PRIVATE) == 3,
          "counts after a type change");
    // the last contact: the RX group length table right after it untouched
    c.id = 0x1FFFFFF;
    snapshot();
    check(codeplug_save_contact(1024, &c), "contact 1024 not saved");
    CHANGES_WITHIN("contact 1024", (uint32_t)(CONTACTS + 1023 * CONTACT_SIZE), (uint32_t)CONTACT_SIZE);
    check(codeplug_get_contact(1024, &c) && c.id == 0xFFFFFF, "a 25 bit number saved as %u", (unsigned)c.id);
    // delete: the name and type 0xFF, the number 0
    snapshot();
    check(codeplug_delete_contact(5), "contact 5 not deleted");
    CHANGES_WITHIN("delete 5", (uint32_t)(CONTACTS + 4 * CONTACT_SIZE), (uint32_t)CONTACT_SIZE);
    rec = &flash[CONTACTS + 4 * CONTACT_SIZE];
    check(rec[0] == 0xFF && rec[15] == 0xFF && rec[16] == 0 && rec[19] == 0 && rec[20] == 0xFF, "deleted record");
    check(codeplug_contact_count(CODEPLUG_CALL_PRIVATE) == 3 && codeplug_contact_find(3101234, 1, 0) == 0,
          "a deleted contact still counted or found");
    snapshot();
    check(!codeplug_save_contact(0, &c) && !codeplug_save_contact(1025, &c) && !codeplug_delete_contact(0),
          "a contact out of range saved");
    expect_unchanged("contact out of range");
    flash_fails = true;
    int before_count = codeplug_contact_count(-1);
    check(!codeplug_save_contact(7, &c) && codeplug_contact_count(-1) == before_count,
          "a failed save counted or reported");
    flash_fails = false;
    // read back after a restart
    codeplug_init();
    check(codeplug_contact_count(CODEPLUG_CALL_PRIVATE) == 3 && codeplug_contact_count(CODEPLUG_CALL_GROUP) == 2 &&
              codeplug_contact_count(CODEPLUG_CALL_ALL) == 1,
          "the counts after a restart");
    // the contact table unreadable: all free
    flash_fails = true;
    codeplug_contacts_init();
    flash_fails = false;
    check(codeplug_contact_count(-1) == 0, "an unreadable flash gave contacts");
}

// DTMF contacts: free when the first octet is 0xFF or 0 (an old zone record); RX group lists, their used length
static void lists(void)
{
    codeplug_dtmf_contact_t d;
    codeplug_rx_group_t g;
    uint8_t rec[32];

    erase();
    clear_tables();
    memset(rec, 0xFF, sizeof(rec));
    memcpy(rec, "Node", 4);
    rec[16] = 1, rec[17] = 2;
    put(DTMF_CONTACTS + 2 * 32, rec, 32);
    memcpy(rec, "Last", 4);
    put(DTMF_CONTACTS + 62 * 32, rec, 32);
    flash[DTMF_CONTACTS + 5 * 32] = 0x00; // the old zone basic data
    // groups: 1 with 3 contacts, 2 full (32), 76 the last, 4 written but its length 0
    uint16_t members[32] = {1, 9, 1024};
    char name[16];
    name16(name, "G1");
    put(RX_GROUPS, name, 16);
    put(RX_GROUPS + 16, members, 64);
    flash[RX_GROUP_LENGTHS + 0] = 4;
    for (int i = 0; i < 32; i++) {
        members[i] = (uint16_t)(i + 100);
    }
    put(RX_GROUPS + RX_GROUP_SIZE + 16, members, 64);
    flash[RX_GROUP_LENGTHS + 1] = 33;
    memset(members, 0, sizeof(members));
    members[0] = 77;
    put(RX_GROUPS + 75 * RX_GROUP_SIZE + 16, members, 64);
    flash[RX_GROUP_LENGTHS + 75] = 2;
    put(RX_GROUPS + 3 * RX_GROUP_SIZE + 16, members, 64);
    codeplug_init();
    check(codeplug_dtmf_contact_count() == 2, "%d DTMF contacts, expected 2", codeplug_dtmf_contact_count());
    check(codeplug_get_dtmf_contact(0, &d) && memcmp(d.name, "Node", 4) == 0 && d.code[0] == 1 && d.code[1] == 2,
          "DTMF contact 0");
    check(codeplug_get_dtmf_contact(1, &d) && memcmp(d.name, "Last", 4) == 0, "DTMF contact 1 (place 63)");
    check(!codeplug_get_dtmf_contact(2, &d) && (uint8_t)d.name[0] == 0xFF && !codeplug_get_dtmf_contact(-1, &d),
          "a DTMF contact past the list");

    check(codeplug_get_rx_group(1, &g) && g.contact_count == 3 && g.contacts[2] == 1024 && memcmp(g.name, "G1", 2) == 0,
          "group 1: %d contacts", g.contact_count);
    check(codeplug_get_rx_group(2, &g) && g.contact_count == 32 && g.contacts[31] == 131, "a full group: %d",
          g.contact_count);
    check(codeplug_get_rx_group(76, &g) && g.contact_count == 1 && g.contacts[0] == 77, "the last group");
    check(!codeplug_get_rx_group(4, &g) && g.contact_count == 0, "a group of length 0 read");
    check(!codeplug_get_rx_group(3, &g) && !codeplug_get_rx_group(0, &g) && !codeplug_get_rx_group(77, &g),
          "a group out of range or unused read");
    check(codeplug_contact_in_rx_group(9) && codeplug_contact_in_rx_group(1024) && codeplug_contact_in_rx_group(131) &&
              codeplug_contact_in_rx_group(77),
          "a member not found in its group");
    check(!codeplug_contact_in_rx_group(2) && !codeplug_contact_in_rx_group(132), "a contact found in no group");
    flash_fails = true;
    codeplug_contacts_init();
    flash_fails = false;
    check(!codeplug_get_rx_group(1, &g) && codeplug_dtmf_contact_count() == 0, "an unreadable flash gave lists");
}

// The last used channel of each zone and of All channels: kept until power off, then written with its tag only when
// changed
static void last_used(void)
{
    uint8_t table[4 + 70];

    erase();
    clear_tables();
    put_channel(1, "1", 0x14652000, 0x14652000, 0, 0, 0xFFFF, 0xFFFF, 5);
    put_channel(300, "300", 0x14652000, 0x14652000, 0, 0, 0xFFFF, 0xFFFF, 5);
    memset(table, 0, sizeof(table));
    memcpy(table, "LUCZ", 4);
    table[4 + 3] = 9;
    table[4 + 67] = 4;
    table[4 + 68] = (uint8_t)(299 & 0xFF);
    table[4 + 69] = (uint8_t)(299 >> 8);
    put(LAST_USED, table, sizeof(table));
    codeplug_init();
    check(codeplug_get_last_used_channel(3) == 9 && codeplug_get_last_used_channel(67) == 4, "the zones' last used");
    check(codeplug_get_last_used_channel(200) == 4, "a zone past the table not the last place");
    check(codeplug_get_last_used_channel(-1) == 300, "All channels' last used %d, expected 300",
          codeplug_get_last_used_channel(-1));
    snapshot();
    codeplug_set_last_used_channel(3, 9);
    codeplug_set_last_used_channel(3, 256);
    codeplug_set_last_used_channel(5, -1);
    codeplug_set_last_used_channel(-1, 300);
    codeplug_set_last_used_channel(-1, 0);
    power_off_save();
    expect_unchanged("the same values set again");
    codeplug_set_last_used_channel(5, 200);
    codeplug_set_last_used_channel(99, 7); // the last place
    codeplug_set_last_used_channel(-1, 1);
    expect_unchanged("written before power off");
    power_off_save();
    CHANGES_WITHIN("power off", (uint32_t)LAST_USED, (uint32_t)sizeof(table));
    check(flash[LAST_USED + 4 + 5] == 200 && flash[LAST_USED + 4 + 67] == 7 && flash[LAST_USED + 4 + 68] == 0 &&
              flash[LAST_USED + 4 + 69] == 0,
          "the table written wrong");
    snapshot();
    power_off_save();
    expect_unchanged("written twice");
    // a write that fails is tried again at the next power off
    codeplug_set_last_used_channel(6, 1);
    flash_fails = true;
    power_off_save();
    flash_fails = false;
    snapshot();
    power_off_save();
    check(flash[LAST_USED + 4 + 6] == 1, "a failed save not tried again");
    // All channels on a channel not in use: channel 1
    flash[LAST_USED + 4 + 68] = (uint8_t)(998 & 0xFF);
    flash[LAST_USED + 4 + 69] = (uint8_t)(998 >> 8);
    codeplug_init();
    check(codeplug_get_last_used_channel(-1) == 1 && codeplug_get_last_used_channel(5) == 200,
          "All channels on a channel not in use: %d", codeplug_get_last_used_channel(-1));
    // without its tag the table isn't read
    flash[LAST_USED] = 'X';
    codeplug_init();
    check(codeplug_get_last_used_channel(5) == 0, "an untagged table read");
}

// The radio's name and DMR ID, the APRS configurations, the modes' names and order
static void misc(void)
{
    char name[9];
    codeplug_aprs_config_t a;

    erase();
    put(0xE0, "VA3XYZ\xFF\xFF", 8);
    codeplug_init();
    codeplug_get_radio_name(name);
    check(strcmp(name, "VA3XYZ") == 0, "radio name '%s'", name);
    put(0xE0, "ABCDEFGH", 8);
    codeplug_get_radio_name(name);
    check(strcmp(name, "ABCDEFGH") == 0, "an 8 letter name '%s'", name);
    snapshot();
    check(codeplug_set_dmr_id(3101234), "DMR ID not written");
    CHANGES_WITHIN("DMR ID", (uint32_t)0xE8, (uint32_t)4);
    check(flash[0xE8] == 0x03 && flash[0xE9] == 0x10 && flash[0xEA] == 0x12 && flash[0xEB] == 0x34, "DMR ID bytes");
    check(codeplug_get_dmr_id() == 3101234, "DMR ID read back %u", (unsigned)codeplug_get_dmr_id());
    codeplug_set_dmr_id(16777215);
    check(codeplug_get_dmr_id() == 16777215, "the top DMR ID");
    codeplug_set_dmr_id(0);
    check(codeplug_get_dmr_id() == 0, "DMR ID 0");
    check(codeplug_bcd_to_int(0x99999999) == 99999999 && codeplug_bcd_to_int(0) == 0, "BCD");

    static const struct {
        uint16_t magic;
        const char *name;
        bool valid;
    } aprs[] = {{0x4152, "APRS", true}, {0x4153, "APRS3", true}, {0x4154, "APRS4", false}, {0x4152, "", false}};
    for (size_t i = 0; i < sizeof(aprs) / sizeof(aprs[0]); i++) {
        uint8_t rec[64];

        memset(rec, 0xFF, sizeof(rec));
        memcpy(rec, aprs[i].name, strlen(aprs[i].name));
        rec[62] = (uint8_t)aprs[i].magic;
        rec[63] = (uint8_t)(aprs[i].magic >> 8);
        put(APRS_CONFIGS + (uint32_t)i * 64, rec, 64);
        check(codeplug_get_aprs_config((int)i + 1, &a) == aprs[i].valid, "APRS config %u", (unsigned)i + 1);
    }
    check(!codeplug_get_aprs_config(0, &a) && !codeplug_get_aprs_config(9, &a), "APRS config out of range");
    flash_fails = true;
    check(!codeplug_get_aprs_config(1, &a), "an unreadable APRS config valid");
    flash_fails = false;

    static const uint8_t order[] = {CODEPLUG_MODE_FM, CODEPLUG_MODE_AM, CODEPLUG_MODE_USB, CODEPLUG_MODE_LSB,
                                    CODEPLUG_MODE_DMR, CODEPLUG_MODE_P25, CODEPLUG_MODE_NXDN, CODEPLUG_MODE_M17,
                                    CODEPLUG_MODE_YSF, CODEPLUG_MODE_DSTAR};
    const int modes = (int)(sizeof(order) / sizeof(order[0]));
    for (int i = 0; i < modes; i++) {
        check(codeplug_mode_step(order[i], 1) == order[(i + 1) % modes], "step up from %d", order[i]);
        check(codeplug_mode_step(order[i], -1) == order[(i + modes - 1) % modes], "step down from %d", order[i]);
    }
    check(codeplug_mode_step(200, 1) == CODEPLUG_MODE_AM, "step from an unknown mode");
    check(strcmp(codeplug_mode_name(CODEPLUG_MODE_NXDN), "NXDN") == 0 && strcmp(codeplug_mode_name(200), "FM") == 0 &&
              strcmp(codeplug_mode_name(CODEPLUG_MODE_DSTAR), "D-STAR") == 0,
          "mode names");

    // the DTMF durations at 0x1472: out of range ones to their defaults
    static const struct {
        uint8_t in[5], out[5]; // first digit delay, first duration, other duration, rate, tail
    } dtmf[] = {{{3, 20, 30, 7, 2}, {3, 20, 30, 7, 2}},       {{10, 100, 100, 10, 10}, {10, 100, 100, 10, 10}},
                {{11, 101, 255, 11, 11}, {5, 0, 0, 5, 5}},   {{0, 0, 0, 0, 0}, {0, 0, 0, 5, 0}},
                {{0xFF, 0xFF, 0xFF, 0xFF, 0xFF}, {5, 0, 0, 5, 5}}};
    for (size_t i = 0; i < sizeof(dtmf) / sizeof(dtmf[0]); i++) {
        codeplug_dtmf_durations_t d;

        put(0x1472, dtmf[i].in, 5);
        codeplug_get_dtmf_durations(&d);
        check(d.first_digit_delay == dtmf[i].out[0] && d.first_duration == dtmf[i].out[1] &&
                  d.other_duration == dtmf[i].out[2] && d.rate == dtmf[i].out[3] && d.tail == dtmf[i].out[4],
              "DTMF durations case %u: %u %u %u %u %u", (unsigned)i, d.first_digit_delay, d.first_duration,
              d.other_duration, d.rate, d.tail);
    }
    flash_fails = true;
    codeplug_dtmf_durations_t d;
    codeplug_get_dtmf_durations(&d);
    flash_fails = false;
    check(d.rate == 5 && d.tail == 0 && d.first_digit_delay == 0, "unreadable DTMF durations");

    // the 80 channel format told only by a channel number's high byte (0 - 4)
    erase();
    flash[0x806F] = 0x05;
    memset(&flash[ZONE_BITMAP], 0, 32);
    flash[ZONE_BITMAP] = 0x03;
    codeplug_init();
    codeplug_zone_t z;
    check(codeplug_get_zone(1, &z) && z.channel_count <= 16, "0x05 at 0x806F taken as the 80 channel format");
}

int main(int argc, char **argv)
{
    static const struct {
        const char *name;
        void (*run)(void);
    } scenarios[] = {
        {"blank", blank},       {"zones16", zones16},   {"zones80", zones80},     {"channels", channels},
        {"new_channel", new_channel}, {"vfo", vfo},     {"power_all", power_all}, {"contacts", contacts},
        {"lists", lists},       {"last_used", last_used}, {"misc", misc},
    };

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
