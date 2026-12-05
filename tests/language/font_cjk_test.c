/*
 * The font files in the flash (src/graphics/font_cjk.c), driven by a script test_font_cjk.py writes: the flash images
 * it built in the font tool's format (tools/fonts/mkfont_pack.py), what each lookup must find and the levels each glyph
 * must draw. The flash and the frame buffer are faked: every read counted, the levels drawn kept in a canvas.
 *
 * font_cjk_test <script> [--no-dump]: FAIL <command>: <what> for each check that fails, then END <failures>.
 *
 * The script, a command a line:
 *   load <path>                          the flash erased, then the image's pieces (u32 address, u32 length, bytes)
 *   fail <from> <to>                     reads touching [from, to) fail (fail 0 0: none)
 *   reload | prefer <name or -> | window <top> <bottom> | mark
 *   has <name> <0|1>
 *   glyph <code> <ascent> -              not found
 *   glyph <code> <ascent> <w> <h> <x offset> <top> <advance> <levels>
 *                                        found as that, then drawn at x 100, baseline 150: the canvas must show the
 *                                        levels (a hex digit a pixel, row after row) in the window, nothing else
 *   box <code> <ascent>                  drawn whatever its levels: nothing outside its box (a damaged bitmap)
 *   reads <n>                            the flash reads since the last mark
 *   gb <high> <low> <unicode>
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "flash.h"
#include "font_cjk.h"
#include "framebuffer.h"

#define PEN_X     100
#define BASELINE  150
#define COLOUR    0x1234
#define CW        400
#define CH        400

static uint8_t *image;
static uint32_t fail_from, fail_to;
static unsigned reads;

bool flash_read_raw(uint32_t address, uint8_t *data, uint32_t length)
{
    reads++;
    if (((uint64_t)address + length) > FLASH_SIZE) {
        return false;
    }
    if ((fail_to > fail_from) && (address < fail_to) && ((address + length) > fail_from)) {
        return false;
    }
    memcpy(data, image + address, length);
    return true;
}

static int32_t win_top = 0, win_bottom = CH;
static bool solid = true;
static uint8_t canvas[CH][CW];
static int drawn_outside;  // levels given for a place off the canvas or outside the window
static int bad_calls;      // a call wider than 64 or taller than a row, or in another colour

int32_t fb_window_top(void)
{
    return win_top;
}

int32_t fb_window_bottom(void)
{
    return win_bottom;
}

void fb_set_solid_levels(bool on)
{
    solid = on;
}

// framebuffer.h: 2 levels a byte, the first in the high nibble, rows of (width + 1) / 2 bytes
void fb_draw_levels(int32_t x0, int32_t y0, const uint8_t *levels, int32_t width, int32_t height, uint16_t colour)
{
    if ((width > 64) || (height != 1) || (colour != COLOUR)) {
        bad_calls++;
    }
    for (int32_t gy = 0; gy < height; gy++) {
        for (int32_t gx = 0; gx < width; gx++) {
            uint8_t two = levels[(gy * ((width + 1) / 2)) + (gx / 2)];
            uint8_t level = (gx & 1) ? (two & 0x0F) : (two >> 4);
            int32_t x = x0 + gx, y = y0 + gy;

            if ((x < 0) || (x >= CW) || (y < 0) || (y >= CH) || (y < win_top) || (y >= win_bottom)) {
                drawn_outside += (level != 0);
                continue;
            }
            canvas[y][x] = level;
        }
    }
}

/* ---- the script ---- */

static int failures;
static char command[104];

static void fail(const char *what, long got, long want)
{
    printf("FAIL %s: %s is %ld, expected %ld\n", command, what, got, want);
    failures++;
}

static void load(const char *path)
{
    FILE *f = fopen(path, "rb");
    uint8_t head[8];

    memset(image, 0xFF, FLASH_SIZE);
    if (!f) {
        printf("FAIL %s: cannot open\n", command);
        failures++;
        return;
    }
    while (fread(head, 1, sizeof(head), f) == sizeof(head)) {
        uint32_t address = head[0] | (head[1] << 8) | (head[2] << 16) | ((uint32_t)head[3] << 24);
        uint32_t length = head[4] | (head[5] << 8) | (head[6] << 16) | ((uint32_t)head[7] << 24);

        if (((uint64_t)address + length > FLASH_SIZE) || (fread(image + address, 1, length, f) != length)) {
            printf("FAIL %s: a piece beyond the flash or cut short\n", command);
            failures++;
            break;
        }
    }
    fclose(f);
}

static int hex(char c)
{
    return (c >= '0' && c <= '9') ? c - '0' : (c >= 'a' && c <= 'f') ? c - 'a' + 10 : -1;
}

// the glyph drawn: the canvas holds levels (NULL: anything) in its box (the first 64 columns), within the window
static void draw_check(const font_cjk_glyph_t *g, const char *levels)
{
    int32_t x0 = PEN_X + g->x_offset, y0 = BASELINE + g->top;
    int32_t shown_w = (g->width > 64) ? 64 : g->width;
    int wrong = 0, extra = 0;

    memset(canvas, 0, sizeof(canvas));
    drawn_outside = bad_calls = 0;
    solid = true;
    font_cjk_draw_glyph(PEN_X, BASELINE, g, COLOUR);
    if (solid) {
        fail("anti-aliased (fb_set_solid_levels(false))", 1, 0);
    }
    for (int32_t y = 0; y < CH; y++) {
        for (int32_t x = 0; x < CW; x++) {
            int32_t gx = x - x0, gy = y - y0;
            bool in_box = (gx >= 0) && (gx < shown_w) && (gy >= 0) && (gy < g->height);
            bool in_window = (y >= win_top) && (y < win_bottom);

            if (!in_box || !in_window) {
                extra += (canvas[y][x] != 0);
            } else if (levels && (canvas[y][x] != hex(levels[(gy * g->width) + gx]))) {
                wrong++;
            }
        }
    }
    if (wrong) {
        fail("pixels with another level", wrong, 0);
    }
    if (extra || drawn_outside) {
        fail("pixels drawn outside the box or the window", extra + drawn_outside, 0);
    }
    if (bad_calls) {
        fail("rows drawn wider than 64, more than a row at once or in another colour", bad_calls, 0);
    }
}

static void run(char *line)
{
    char word[16], name[64], levels[8192];
    int code, ascent, w, h, adv, a, b, n, x_offset, top;
    font_cjk_glyph_t g;

    if (sscanf(line, "%15s", word) != 1) {
        return;
    }
    if (!strcmp(word, "load")) {
        load(line + 5);
    } else if (sscanf(line, "fail %i %i", &a, &b) == 2) {
        fail_from = (uint32_t)a;
        fail_to = (uint32_t)b;
    } else if (!strcmp(word, "reload")) {
        font_cjk_reload();
    } else if (sscanf(line, "prefer %63s", name) == 1) {
        font_cjk_prefer(strcmp(name, "-") ? name : "");
    } else if (sscanf(line, "window %i %i", &a, &b) == 2) {
        win_top = (int32_t)a;
        win_bottom = (int32_t)b;
    } else if (!strcmp(word, "mark")) {
        reads = 0;
    } else if (sscanf(line, "reads %i", &n) == 1) {
        if (reads != (unsigned)n) {
            fail("flash reads", (long)reads, (long)n);
        }
    } else if (sscanf(line, "has %63s %i", name, &n) == 2) {
        if (font_cjk_has(name) != (n != 0)) {
            fail("installed", !n, n);
        }
    } else if (sscanf(line, "gb %i %i %i", &a, &b, &n) == 3) {
        uint16_t u = font_cjk_gb2312_to_unicode((uint8_t)a, (uint8_t)b);
        if (u != n) {
            fail("Unicode", u, n);
        }
    } else if (sscanf(line, "box %i %i", &code, &ascent) == 2) {
        if (!font_cjk_get_glyph((uint32_t)code, (uint8_t)ascent, &g)) {
            fail("found", 0, 1);
        } else {
            draw_check(&g, NULL);
        }
    } else if (sscanf(line, "glyph %i %i %8191s", &code, &ascent, levels) == 3 && !strcmp(levels, "-")) {
        memset(&g, 0, sizeof(g));
        if (font_cjk_get_glyph((uint32_t)code, (uint8_t)ascent, &g)) {
            fail("found", 1, 0);
        }
    } else if (sscanf(line, "glyph %i %i %i %i %i %i %i %8191s", &code, &ascent, &w, &h, &x_offset, &top, &adv,
                      levels) == 8) {
        if (!font_cjk_get_glyph((uint32_t)code, (uint8_t)ascent, &g)) {
            fail("found", 0, 1);
            return;
        }
        if ((g.width != w) || (g.height != h) || (g.x_offset != x_offset) || (g.top != top) || (g.advance != adv)) {
            printf("FAIL %s: metrics %u %u %d %d %u\n", command, g.width, g.height, g.x_offset, g.top, g.advance);
            failures++;
            return;
        }
        if (strlen(levels) != (size_t)(w * h) && strcmp(levels, "=")) {
            printf("FAIL %s: the script's levels are not %d x %d\n", command, w, h);
            failures++;
            return;
        }
        draw_check(&g, strcmp(levels, "=") ? levels : NULL);
    } else {
        printf("FAIL %s: unknown command\n", command);
        failures++;
    }
}

int main(int argc, char **argv)
{
    static char line[16384];
    FILE *f;

    if (argc < 2) {
        printf("usage: font_cjk_test <script> [--no-dump]\n");
        return 2;
    }
    f = fopen(argv[1], "r");
    image = malloc(FLASH_SIZE);
    if (!f || !image) {
        printf("FAIL cannot open %s\n", argv[1]);
        return 2;
    }
    memset(image, 0xFF, FLASH_SIZE);
    while (fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\r\n")] = '\0';
        if ((line[0] == '\0') || (line[0] == '#')) {
            continue;
        }
        // the command as the check's name: a load's path left out (a temporary folder's), a glyph's levels cut short
        snprintf(command, sizeof(command), "%.97s%s", strncmp(line, "load ", 5) ? line : "load",
                 (strlen(line) > 100) ? "..." : "");
        run(line);
    }
    fclose(f);
    free(image);
    printf("END %d\n", failures);
    return failures ? 1 : 0;
}
