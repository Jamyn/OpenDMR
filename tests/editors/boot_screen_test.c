// The boot screen (src/app/boot_screen.c; docs/manual.en.md 11 Radio options, "Boot screen: Boot screen and boot
// melody at power on (off by default: straight to the main screen)"): the image stored with custom_data.c (a 16 colour
// palette, then 240 x 320 pixels of 4 bits, the high nibble first; boot_screen.c and custom_data.h) shown at power on,
// for a moment or until a key; then the home screen in the user's theme. The image is put in the stub flash; what is
// checked is the LCD's pixels (tests/lib/c/lcd_fake.c).
#include "harness.h"
#include "screens_fakes.h"

#include "boot_screen.h"
#include "framebuffer.h"
#include "lcd_fake.h"
#include "settings.h"

#define IMAGE_ADDRESS 0xF0000u                   // a free part of the stub flash
#define PALETTE_BYTES 32u                        // 16 colours, 16 bits each
#define PIXEL_BYTES   ((240u * 320u) / 2u)       // 4 bits a pixel
#define IMAGE_BYTES   (PALETTE_BYTES + PIXEL_BYTES)

static uint16_t palette[16];

// The colour index of pixel x, y of the test image: the row's number in its first 9 pixels (colour 15 a 1, colour 1 a
// 0: no two rows alike), then every colour, the two of a byte different
static int index_at(int x, int y)
{
    if (x < 9) {
        return ((y >> x) & 1) ? 15 : 1;
    }
    return (x + (3 * y)) % 16;
}

// The image in the flash, its block found by custom_data_find() (fakes.c)
static void put_image(uint32_t length)
{
    static uint8_t pixels[PIXEL_BYTES];

    for (int i = 0; i < 16; i++) {
        palette[i] = (uint16_t)(0x1111u * (uint16_t)i) ^ 0x0841u; // 16 colours, none the same
    }
    for (int y = 0; y < 320; y++) {
        for (int x = 0; x < 240; x += 2) {
            pixels[(y * 120) + (x / 2)] = (uint8_t)((index_at(x, y) << 4) | index_at(x + 1, y));
        }
    }
    flash_stub_put(IMAGE_ADDRESS, palette, PALETTE_BYTES);
    flash_stub_put(IMAGE_ADDRESS + PALETTE_BYTES, pixels, PIXEL_BYTES);
    fake_boot_image_address = IMAGE_ADDRESS;
    fake_boot_image_length = length;
}

static void boot_option(bool on)
{
    screens_fakes_reset();
    settings.bitfield_options = on ? (settings.bitfield_options | SETTINGS_BIT_BOOT_SCREEN)
                                   : (settings.bitfield_options & ~SETTINGS_BIT_BOOT_SCREEN);
}

// As main.c: the boot screen over the home screen when boot_screen_start() gives it
static bool power_on(void)
{
    const ui_screen_t *on_top = boot_screen_start();

    if (on_top) {
        ui_push(on_top, NULL);
    }
    return on_top != NULL;
}

// The LCD shows the image: each pixel the palette's colour of its index; the first wrong one named
static bool image_on_lcd(void)
{
    for (int y = 0; y < 320; y++) {
        for (int x = 0; x < 240; x++) {
            if (lcd_pixel(x, y) != palette[index_at(x, y)]) {
                printf("  pixel %d, %d: 0x%04X, expected 0x%04X (colour %d)\n", x, y, lcd_pixel(x, y),
                       palette[index_at(x, y)], index_at(x, y));
                return false;
            }
        }
    }
    return true;
}

// Off by default, and without an image: straight to the main screen
static void boot_when(void)
{
    boot_option(false);
    put_image(IMAGE_BYTES);
    check("the option off, an image: no boot screen", !power_on() && (ui_unit_depth() == 1));

    boot_option(true);
    fake_boot_image_address = 0;
    check("the option on, no image: no boot screen", !power_on());

    put_image(IMAGE_BYTES - 2);
    check("an image block of another size: no boot screen", !power_on());

    put_image(IMAGE_BYTES);
    static const uint8_t erased[4] = {0xFF, 0xFF, 0xFF, 0xFF};
    flash_stub_put(IMAGE_ADDRESS, erased, sizeof(erased));
    check("its palette's start erased: no boot screen", !power_on());

    put_image(IMAGE_BYTES);
    check("the option on and an image: the boot screen", power_on() && (ui_top_screen() == &boot_screen));
}

// The image as stored, every pixel, nothing written over it
static void boot_image(void)
{
    boot_option(true);
    put_image(IMAGE_BYTES);
    lcd_reset();
    check("shown", power_on());
    screen();
    check("the image on the LCD, each pixel its palette colour", image_on_lcd());
    check("no text over it", shown_count == 0);
}

// For a moment, then the home screen in the user's theme
static void boot_timing(void)
{
    boot_option(true);
    put_image(IMAGE_BYTES);
    uint32_t at = fake_now_ms();

    power_on();
    int32_t in = (int32_t)(ui_unit_timer_due() - at);
    check("a time to go", ui_unit_timer_running());
    check("shown a moment: 1 to 3 s", (in >= 1000) && (in <= 3000));
    ui_event_t battery = {.type = UI_EVENT_DATA, .what = UI_DATA_BATTERY};
    beep = ui_unit_event(&battery);
    check("other events: still shown", ui_top_screen() == &boot_screen);
    check("the theme not applied yet", fake_theme_applies == 0);
    timer();
    check("its time: home", (ui_unit_depth() == 1) && (ui_top_screen() == &fake_home));
    check("home in the user's theme", fake_theme_applies == 1);
}

// A key: home at once, no timer left for it
static void boot_key(void)
{
    boot_option(true);
    put_image(IMAGE_BYTES);
    power_on();
    press(UI_KEY_GREEN);
    check("a key: home at once", ui_unit_depth() == 1);
    check("its timer stopped", !ui_unit_timer_running());
    check("home in the user's theme", fake_theme_applies == 1);
    release(UI_KEY_GREEN);
    check("still home", ui_unit_depth() == 1);
}

const scenario_t boot_screen_scenarios[] = {
    {"boot_when", boot_when},
    {"boot_image", boot_image},
    {"boot_timing", boot_timing},
    {"boot_key", boot_key},
    {NULL, NULL},
};
