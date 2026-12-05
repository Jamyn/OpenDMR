// The interface language (src/services/language.c) over slots built by the CPS's own tool (tools/text/langfile.py,
// test_language.py writes them to a flash image): which slots count as installed, the strings shown and the English
// in place of a string missing, unknown or with other format specifiers, the choice kept and the older ones read,
// choosing one, and reading the slots again after the CPS wrote them.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "custom_data.h"
#include "font_cjk.h"
#include "language.h"
#include "settings.h"
#include "text.h"

#define IMAGE_SIZE (LANGUAGE_SLOTS * LANGUAGE_SLOT_SIZE)

static int failures;
static void check(const char *what, bool ok)
{
    if (!ok) {
        printf("FAIL %s\n", what);
        failures++;
    }
}
static void check_str(const char *what, const char *got, const char *want)
{
    bool ok = got && want && (strcmp(got, want) == 0);
    if (!ok) {
        printf("FAIL %s: got \"%s\", want \"%s\"\n", what, got ? got : "(null)", want ? want : "(null)");
        failures++;
    }
}

/* The external flash: the image of the language slots */

static uint8_t image[IMAGE_SIZE];
static uint8_t second_image[IMAGE_SIZE]; // the CPS's next write (rescan)

static void read_image(const char *path, uint8_t *to)
{
    FILE *f = fopen(path, "rb");
    if (!f || (fread(to, 1, IMAGE_SIZE, f) != IMAGE_SIZE)) {
        printf("FAIL cannot read %s\n", path);
        exit(2);
    }
    fclose(f);
}

bool flash_read_raw(uint32_t address, uint8_t *data, uint32_t length)
{
    if ((address < LANGUAGE_FLASH_ADDRESS) || ((address + length) > LANGUAGE_FLASH_END)) {
        return false;
    }
    memcpy(data, &image[address - LANGUAGE_FLASH_ADDRESS], length);
    return true;
}

/* The codeplug's custom data: "DT" 8 (the code) and "DT" 4 (the number before it) */

typedef struct {
    bool present;
    uint32_t length;
    uint8_t data[16];
    int writes;
} block_t;
static block_t dt8, dt4;

static block_t *block(uint32_t type)
{
    return (type == CUSTOM_DATA_TYPE_LANGUAGE) ? &dt8 : ((type == CUSTOM_DATA_TYPE_LANGUAGE_NUMBER) ? &dt4 : NULL);
}
uint32_t custom_data_find(uint32_t type, uint32_t *length)
{
    block_t *b = block(type);
    if (!b || !b->present) {
        return 0;
    }
    if (length) {
        *length = b->length;
    }
    return 0x1000;
}
bool custom_data_read(uint32_t type, uint8_t *data, uint32_t length)
{
    block_t *b = block(type);
    if (!b || !b->present || (b->length != length)) {
        return false;
    }
    memcpy(data, b->data, length);
    return true;
}
bool custom_data_write(uint32_t type, const uint8_t *data, uint32_t length)
{
    block_t *b = block(type);
    if (!b || (length > sizeof(b->data)) || (b->present && (b->length != length))) {
        return false;
    }
    b->present = true;
    b->length = length;
    memcpy(b->data, data, length);
    b->writes++;
    return true;
}
static void set_dt8(uint8_t version, const char *code)
{
    uint8_t d[12] = {version};
    strncpy((char *)&d[4], code, 7);
    dt8 = (block_t){.present = true, .length = 12};
    memcpy(dt8.data, d, sizeof(d));
}
static void set_dt4(uint8_t version, uint8_t number)
{
    dt4 = (block_t){.present = true, .length = 2, .data = {version, number}};
}
static const char *dt8_code(void) { return dt8.present ? (const char *)&dt8.data[4] : ""; }

/* The settings */

settings_t settings;
static bool valid = true;
static int changes;
bool settings_valid(void) { return valid; }
void settings_set_option(uint32_t bit, bool on)
{
    settings.bitfield_options = on ? (settings.bitfield_options | bit) : (settings.bitfield_options & ~bit);
}
void settings_changed(void) { changes++; }

/* The CJK font files */

static const char *font_installed = "";
static char preferred[16] = "(none)";
static int reloads;
bool font_cjk_has(const char *name) { return (name[0] != '\0') && (strcmp(name, font_installed) == 0); }
void font_cjk_prefer(const char *name) { snprintf(preferred, sizeof(preferred), "%s", name); }
void font_cjk_reload(void) { reloads++; }

static int index_of(const char *code)
{
    for (int i = 0; i < language_count(); i++) {
        if (strcmp(language_code((uint8_t)i), code) == 0) {
            return i;
        }
    }
    return -1;
}

/* ---- the scenarios (test_language.py builds each one's image) ---- */

// Slots: 0 zh (font "cjk"), 1 erased, 2 es, 3 fr with its CRC wrong, 4 es again, 5 en, 6 de, 7 its length past the
// slot. Installed: zh, es, de in slot order, each code once, English first and not from a slot
static void installed(void)
{
    font_installed = "cjk";
    language_load();
    check("English and 3 installed", language_count() == 4);
    check_str("0: English", language_code(0), "en");
    check_str("then zh", language_code(1), "zh");
    check_str("then es", language_code(2), "es");
    check_str("then de (fr's CRC wrong, es once, en built in)", language_code(3), "de");
    check_str("English's name", language_name(0), "English");
    check_str("zh in its own script, its font there", language_name(1), "中文");
    check_str("es: no font needed", language_name(2), "Español");
    check_str("out of the list: English", language_code(9), "en");
    check_str("out of the list: English's name", language_name(9), "English");

    font_installed = "";
    check_str("zh without its font: in English", language_name(1), "Chinese");
}

// The chosen language's strings; English for a string missing, a TEXT_x name the radio doesn't know, other format
// specifiers, and one whose NUL is past the slot's length
static void strings(void)
{
    set_dt8(1, "es");
    language_load();
    check("es chosen", language_get() == (uint8_t)index_of("es"));
    check_str("translated", text(TEXT_BATTERY), "Batería");
    check_str("translated, the right one for its name", text(TEXT_TIME), "Hora");
    check_str("the same specifiers: taken", text(TEXT_UI_PIN_WAIT), "Espere %u s");
    check_str("missing: English", text(TEXT_DATE), text_en[TEXT_DATE]);
    check("missing: none of its own", language_string(TEXT_DATE) == NULL);
    check_str("font: none", preferred, "");
    check("out of range: none", language_string(TEXT_COUNT) == NULL);
}

static void wrong_specs(void)
{
    set_dt8(1, "es");
    language_load();
    check("es chosen", language_get() == (uint8_t)index_of("es"));
    check_str("%d where English has %u: English", text(TEXT_UI_PIN_WAIT), text_en[TEXT_UI_PIN_WAIT]);
    check_str("the others still taken", text(TEXT_BATTERY), "Batería");
}

static void unterminated(void)
{
    set_dt8(1, "es");
    language_load();
    check_str("the last string's NUL past the length: English", text(TEXT_TIME), text_en[TEXT_TIME]);
    check_str("the others still taken", text(TEXT_BATTERY), "Batería");
}

// An entry's offset into the header (where the name is) or past the length: English for it, the others taken
static void bad_offsets(void)
{
    set_dt8(1, "es");
    language_load();
    check_str("into the header: English", text(TEXT_BATTERY), text_en[TEXT_BATTERY]);
    check_str("past the length: English", text(TEXT_TIME), text_en[TEXT_TIME]);
    check_str("the others still taken", text(TEXT_UI_PIN_WAIT), "Espere %u s");
}

// An entry's offset past the 16 KB slot (0xFFFF): English for it, the others taken
static void far_offset(void)
{
    set_dt8(1, "es");
    language_load();
    check_str("past the slot: English", text(TEXT_BATTERY), text_en[TEXT_BATTERY]);
    check_str("the others still taken", text(TEXT_TIME), "Hora");
}

// A slot filled to its 16 KB: its last string, near the end, still found
static void full_slot(void)
{
    set_dt8(1, "es");
    language_load();
    check("es chosen", language_get() == (uint8_t)index_of("es"));
    const char *s = language_string(TEXT_TIME);
    check("the last string, at the slot's end", s && (strncmp(s, "Hora", 4) == 0) && (strlen(s) > 1000));
}

// A string count past the slot's length: nothing taken from it, all English, the radio not reading past it
static void bad_count(void)
{
    set_dt8(1, "es");
    language_load();
    check_str("English", text(TEXT_BATTERY), text_en[TEXT_BATTERY]);
}

// The choice: "DT" 8's code; without it "DT" 4 version 1 (1 zh, 2 es); without that bit 19 (zh); one not installed or
// another version: the next way, then English. Slots: zh (font "cjk"), es, por-BRA
static void choice(void)
{
    font_installed = "cjk";
    set_dt8(1, "zh");
    language_load();
    check_str("DT 8 zh", language_code(language_get()), "zh");
    check_str("its font first", preferred, "cjk");
    check_str("its strings", text(TEXT_BATTERY), "电池");

    set_dt8(2, "zh");
    set_dt4(1, 2);
    language_load();
    check_str("DT 8 of another version: DT 4's 2, es", language_code(language_get()), "es");

    dt8.present = false;
    set_dt4(1, 1);
    language_load();
    check_str("DT 4's 1: zh", language_code(language_get()), "zh");
    set_dt4(1, 0);
    language_load();
    check_str("DT 4's 0: English", language_code(language_get()), "en");
    check_str("English: no font", preferred, "");
    check_str("English's own", text(TEXT_BATTERY), text_en[TEXT_BATTERY]);

    dt4.present = false;
    settings.bitfield_options = SETTINGS_BIT_SECONDARY_LANGUAGE;
    language_load();
    check_str("bit 19: zh", language_code(language_get()), "zh");
    valid = false;
    language_load();
    check_str("bit 19 of settings not valid: English", language_code(language_get()), "en");
    valid = true;
    settings.bitfield_options = 0;

    set_dt8(1, "pt-BR");
    language_load();
    check_str("DT 8's not installed: English", language_code(language_get()), "en");
    set_dt8(1, "");
    memcpy(&dt8.data[4], "por-BRAx", 8); // 8 characters, no NUL: a code is 7 at most
    language_load();
    check_str("its field ends at 7 characters", language_code(language_get()), "por-BRA");
}

// Choosing: "DT" 8 written with the code; bit 19 for zh only; "DT" 4 kept in step where it is, not made; the settings
// marked changed. Slots: zh, es
static void choose(void)
{
    language_load();
    int zh = index_of("zh"), es = index_of("es");
    check("installed", (zh > 0) && (es > 0));

    language_set((uint8_t)zh);
    check_str("DT 8: zh", dt8_code(), "zh");
    check("DT 8 version 1", dt8.data[0] == 1);
    check("bit 19 for zh", (settings.bitfield_options & SETTINGS_BIT_SECONDARY_LANGUAGE) != 0);
    check("settings changed", changes == 1);
    check("no DT 4 made", !dt4.present);
    check_str("its strings at once", text(TEXT_BATTERY), "电池");

    set_dt4(1, 1);
    language_set((uint8_t)es);
    check_str("DT 8: es", dt8_code(), "es");
    check("bit 19 off", (settings.bitfield_options & SETTINGS_BIT_SECONDARY_LANGUAGE) == 0);
    check("DT 4 in step: 2", dt4.data[0] == 1 && dt4.data[1] == 2);
    check_str("es strings", text(TEXT_BATTERY), "Batería");

    int writes = dt8.writes;
    language_set((uint8_t)es);
    check("the same again: nothing written", (dt8.writes == writes) && (changes == 2));

    language_set(200);
    check_str("out of the list: English", dt8_code(), "en");
    check("DT 4: 0", dt4.data[1] == 0);
    check("English chosen", language_get() == 0);
    check_str("English strings", text(TEXT_BATTERY), text_en[TEXT_BATTERY]);

    language_load();
    check("kept: English at power on", language_get() == 0);
    language_set((uint8_t)es);
    language_load();
    check_str("kept: es at power on", language_code(language_get()), "es");
}

// Reading again after the CPS wrote: only when asked; the fonts read again; the current language kept where it moved
// to, English when it is gone. First image: zh, es; second: es moved to slot 5, zh gone
static void rescan(void)
{
    set_dt8(1, "zh");
    language_load();
    check_str("zh", language_code(language_get()), "zh");
    memcpy(image, second_image, IMAGE_SIZE);
    language_poll();
    check("not asked: as it was", (reloads == 0) && (language_count() == 3));
    language_set((uint8_t)index_of("es"));
    language_rescan_ask();
    language_poll();
    check("asked: the fonts read again", reloads == 1);
    check("es only now", language_count() == 2);
    check_str("es kept, from its new slot", language_code(language_get()), "es");
    check_str("its strings", text(TEXT_BATTERY), "Batería");
    language_poll();
    check("once per ask", reloads == 1);

    memset(image, 0xFF, IMAGE_SIZE);
    language_rescan_ask();
    language_poll();
    check("all gone: English", (language_count() == 1) && (language_get() == 0));
    check_str("English strings", text(TEXT_BATTERY), text_en[TEXT_BATTERY]);
}

static const struct {
    const char *name;
    void (*run)(void);
} scenarios[] = {
    {"bad_offsets", bad_offsets}, {"far_offset", far_offset}, {"installed", installed}, {"strings", strings},     {"wrong_specs", wrong_specs}, {"unterminated", unterminated},
    {"full_slot", full_slot}, {"bad_count", bad_count}, {"choice", choice},           {"choose", choose},
    {"rescan", rescan},
};

int main(int argc, char **argv)
{
    if (argc < 3) {
        printf("usage: %s scenario image [second image]\n", argv[0]);
        return 2;
    }
    read_image(argv[2], image);
    if (argc > 3) {
        read_image(argv[3], second_image);
    }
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
