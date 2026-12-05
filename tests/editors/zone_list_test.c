// The zone list (src/app/zone_list.c) from the menus that open it, the real ones (menus.c, quick_menu.c): main menu ->
// Zone ("Choose the zone; All Channels is every channel of the codeplug") and Quick Menu -> Add to zone ("pick the
// zone, then append this channel to it (the zone itself, not All Channels)"), docs/manual.en.md "Zone" and 3. What
// the channel screen does with the zone picked is checked over the real one in tests/home_screens.
#include <stdlib.h>

#include "harness.h"
#include "settings_fakes.h"

#include "list_screen.h"
#include "menus.h"
#include "quick_menu.h"
#include "settings.h"

// The zones as the CPS writes them (codeplug.c): the in-use bitmap at 0x8010, 48 octets a zone from 0x8030 (a 16
// octet name, 16 channel numbers)
static void put_zone(int index, const char *name, const uint16_t *channels, int count)
{
    uint8_t z[48];

    memset(z, 0, sizeof(z));
    memset(z, 0xFF, 16);
    memcpy(z, name, strlen(name));
    for (int i = 0; i < count; i++) {
        z[16 + (2 * i)] = (uint8_t)channels[i];
        z[17 + (2 * i)] = (uint8_t)(channels[i] >> 8);
    }
    flash_stub_put(0x8030 + ((uint32_t)index * 48), z, sizeof(z));
}

// Zone 0 "Local": channels 1, 2; zone 1 "Far": channel 3; then All Channels
static void zones(void)
{
    static const uint16_t local[] = {1, 2};
    static const uint16_t far[] = {3};
    static const uint8_t in_use[32] = {0x03};

    flash_stub_put(0x8010, in_use, sizeof(in_use));
    put_zone(0, "Local", local, 2);
    put_zone(1, "Far", far, 1);
    codeplug_init();
}

// A field of the list or quick menu on top, as the command line reads it (ui_list_describe(), quick_menu_describe())
static const char *field(const char *key)
{
    static char described[256];
    static char out[96];
    size_t n = strlen(key);

    out[0] = '\0';
    if (!ui_list_describe(described, sizeof(described)) && !quick_menu_describe(described, sizeof(described))) {
        return out;
    }
    for (const char *line = described; *line;) {
        const char *end = strchr(line, '\n');
        size_t length = end ? (size_t)(end - line) : strlen(line);

        if ((length > n) && (strncmp(line, key, n) == 0) && (line[n] == '=')) {
            snprintf(out, sizeof(out), "%.*s", (int)(length - n - 1), line + n + 1);
            break;
        }
        line = end ? end + 1 : line + length;
    }
    return out;
}

// DOWN until the row named name is selected
static bool go(const char *name)
{
    int count = atoi(field("count"));

    for (int i = 0; i <= count; i++) {
        if (strcmp(field("row"), name) == 0) {
            return true;
        }
        tap(UI_KEY_DOWN);
    }
    printf("FAIL no row \"%s\" in %s\n", name, field("title"));
    failures++;
    return false;
}

// Main menu -> Zone: the zones and All Channels; the left key makes one current, saved, no TG override; home
static void zl_main_menu(void)
{
    zones();
    home_channel(1);
    ui_push(&list_screen, (void *)&main_menu);
    go("Zone");
    tap(UI_KEY_GREEN);
    check_str("Zone: the zone list", field("title"), "Zones");
    check_str("its rows: Local, Far, All Channels", field("count"), "3");
    check_str("from the zone in use", field("row"), "Local");
    screen();
    check("the rows shown", screen_has("Local") && screen_has("Far") && screen_has("All Channels"));
    go("Far");
    int forgets = fake_target_forgets;
    int saves = fake_settings_saves;
    tap(UI_KEY_GREEN);
    check_int("Far picked: the zone in use", settings.current_zone, 1);
    check("the settings saved", fake_settings_saves == saves + 1);
    check("no TG override left", fake_target_forgets == forgets + 1);
    check("home", ui_unit_depth() == 1);

    ui_push(&list_screen, (void *)&main_menu);
    go("Zone");
    tap(UI_KEY_GREEN);
    check_str("again: from Far", field("row"), "Far");
    go("All Channels");
    tap(UI_KEY_GREEN);
    check_int("All Channels picked", settings.current_zone, 2);
}

// Quick Menu -> Add to zone: the zones only; the channel shown at the zone's end, the channel screen told, the
// confirmation; home
static void zl_quick_menu_add(void)
{
    codeplug_zone_t zone;

    zones();
    settings.current_zone = 1; // Far, on its channel 3
    home_channel(3);
    quick_menu_open_channel();
    go("Add to zone");
    tap(UI_KEY_GREEN);
    check_str("Add to zone: the zone list", field("title"), "Add to zone");
    check_str("the zones, not All Channels", field("count"), "2");
    go("Local");
    press(UI_KEY_GREEN);
    release(UI_KEY_GREEN);
    check("added: the confirmation", beep == SOUND_ACK);
    check("home", ui_unit_depth() == 1);
    check("Local: channel 3 at its end", codeplug_get_zone(0, &zone) && (zone.channel_count == 3) &&
                                             (zone.channels[2] == 3));
    check("the channel screen told (its zone read again)", fake_zone_changed == 1);

    quick_menu_open_channel();
    go("Add to zone");
    tap(UI_KEY_GREEN);
    go("Far"); // channel 3 is there
    press(UI_KEY_GREEN);
    release(UI_KEY_GREEN);
    check("already there: the error beep", beep == SOUND_ERROR);
    check("already there: home, Far unchanged", (ui_unit_depth() == 1) && codeplug_get_zone(1, &zone) &&
                                                    (zone.channel_count == 1));
    check_int("the zone in use still Far", settings.current_zone, 1);
}

const scenario_t zone_list_scenarios[] = {
    {"zl_main_menu", zl_main_menu},
    {"zl_quick_menu_add", zl_quick_menu_add},
    {NULL, NULL},
};
