// PR #208: erased flash must not create phantom channels or hide a genuinely full bank.
#include <stdio.h>
#include <string.h>

#include "codeplug.h"
#include "flash_stub.h"

static int failures;

static const uint8_t fm_record[56] = {
    'F', 'M', [16] = 0x00, [17] = 0x20, [18] = 0x65, [19] = 0x14,
    [20] = 0x00, [21] = 0x20, [22] = 0x65, [23] = 0x14,
};

static void check(const char *what, bool ok)
{
    if (!ok) {
        printf("FAIL %s\n", what);
        failures++;
    }
}

static void check_all_channels(int count)
{
    codeplug_zone_t zone;
    bool found = codeplug_get_zone(0, &zone);

    check("only the synthetic All channels zone exists", codeplug_zone_count() == 1);
    check("All channels is readable with the expected count",
          found && zone.index == -1 && zone.channel_count == count);
}

static void blank_codeplug(void)
{
    static const codeplug_channel_t first = {
        .name = "First channel",
        .rx_freq = 14652000, .tx_freq = 14652000,
        .rx_tone = CODEPLUG_CSS_NONE, .tx_tone = CODEPLUG_CSS_NONE,
        .mode = CODEPLUG_MODE_FM,
    };
    codeplug_channel_t readback;

    flash_stub_erase();
    codeplug_init();
    check("blank flash has zero channels", codeplug_channel_count() == 0);
    check_all_channels(0);
    check("blank flash does not contain channel 1", !codeplug_channel_in_use(1));

    flash_stub_fails = true;
    check("failed first save reports failure", codeplug_write_new_channel(&first) == 0);
    flash_stub_fails = false;
    check("failed save did not publish an entry", codeplug_channel_count() == 0 && !codeplug_channel_in_use(1));

    check("first successful save allocates channel 1", codeplug_write_new_channel(&first) == 1);
    check_all_channels(1);
    codeplug_init();
    check("one channel survives a fresh codeplug load", codeplug_channel_count() == 1);
    check_all_channels(1);
    check("channel 1 name, frequencies and mode survive reload",
          codeplug_get_channel(1, &readback) && memcmp(readback.name, first.name, sizeof(first.name)) == 0 &&
          readback.rx_freq == first.rx_freq && readback.tx_freq == first.tx_freq && readback.mode == first.mode);
    check("other slots stay unused", !codeplug_channel_in_use(2) && !codeplug_channel_in_use(CODEPLUG_CHANNELS_MAX));
}

static void full_first_bank(void)
{
    // CPS layout used by tools/debug/tests/codeplug_zone.py: bank 0 starts at 0x3780, then 128 56-byte records.
    // Leave the bitmap at FF. In this case every bit is genuinely set and every record is programmed.

    flash_stub_erase();
    for (int slot = 0; slot < 128; slot++) {
        flash_stub_put(0x3790 + slot * sizeof(fm_record), fm_record, sizeof(fm_record));
    }
    codeplug_init();
    check("fully programmed first bank retains all 128 channels", codeplug_channel_count() == 128);
    check_all_channels(128);
    check("first and last channels in the full bank stay in use",
          codeplug_channel_in_use(1) && codeplug_channel_in_use(128));
    check("next erased bank stays empty", !codeplug_channel_in_use(129));
}

static void append_to_existing_zone(void)
{
    // CPS 80-slot zone records. Physical slots 0 and 2 are populated, so the second
    // displayed zone has index 2. A zero high byte at 0x806F selects the 80-slot layout.
    static const uint8_t zones_in_use[32] = {0x05};
    static const uint8_t first_zone[176] = {'A', [16] = 1, [18] = 2};
    static const uint8_t second_zone[176] = {'B', [16] = 2, [18] = 1};
    static const uint8_t channels_in_use[16] = {0x03};
    static const codeplug_channel_t channel = {
        .name = "New",
        .rx_freq = 14652000, .tx_freq = 14652000,
        .rx_tone = CODEPLUG_CSS_NONE, .tx_tone = CODEPLUG_CSS_NONE,
        .mode = CODEPLUG_MODE_FM,
    };
    codeplug_zone_t zone;

    flash_stub_erase();
    flash_stub_put(0x8010, zones_in_use, sizeof(zones_in_use));
    flash_stub_put(0x8030, first_zone, sizeof(first_zone));
    flash_stub_put(0x8030 + 2 * sizeof(first_zone), second_zone, sizeof(second_zone));
    flash_stub_put(0x3780, channels_in_use, sizeof(channels_in_use));
    flash_stub_put(0x3790, fm_record, sizeof(fm_record));
    flash_stub_put(0x3790 + sizeof(fm_record), fm_record, sizeof(fm_record));
    codeplug_init();
    check("fixture has two real zones and All channels", codeplug_zone_count() == 3);

    // PR #211: the highlighted position in another zone may be newer than the flash table.
    codeplug_set_last_used_channel(0, 1);
    check("next save uses the first free channel", codeplug_write_new_channel(&channel) == 3);
    check("append uses the displayed zone number", codeplug_add_channel_to_zone(1, 3));
    check("duplicate append is refused", !codeplug_add_channel_to_zone(1, 3));
    check("other zone's unsaved position survives", codeplug_get_last_used_channel(0) == 1);

    codeplug_init();
    check("target zone reloads with its original order and the new channel at the end",
          codeplug_get_zone(1, &zone) && zone.index == 2 && zone.channel_count == 3 &&
          zone.channels[0] == 2 && zone.channels[1] == 1 && zone.channels[2] == 3);
    check("untouched zone keeps its original membership",
          codeplug_get_zone(0, &zone) && zone.index == 0 && zone.channel_count == 2 &&
          zone.channels[0] == 1 && zone.channels[1] == 2);
}

int main(void)
{
    blank_codeplug();
    full_first_bank();
    append_to_existing_zone();
    return failures != 0;
}
