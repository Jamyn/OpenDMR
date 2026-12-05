// The LCD on the PC (lcd_fake.h)
#include <string.h>
#include "lcd_fake.h"
#include "panel.h"
#include "framebuffer.h"

static uint16_t lcd[FB_HEIGHT][FB_WIDTH];
static uint8_t lcd_cmd;
static int lcd_x0, lcd_x1, lcd_y0, lcd_y1, lcd_x, lcd_y;
static int lcd_byte;
static uint8_t lcd_low;
int lcd_pixels;

void lcd_reset(void)
{
    memset(lcd, 0, sizeof(lcd));
    lcd_pixels = 0;
}

void panel_write_cmd(uint8_t cmd)
{
    lcd_cmd = cmd;
    lcd_x = lcd_x0;
    lcd_y = lcd_y0;
    lcd_byte = 0;
}

void panel_write_cmd_data(uint8_t cmd, const uint8_t *data, int len)
{
    lcd_cmd = cmd;
    if ((len == 4) && (cmd == PANEL_CMD_CASET)) {
        lcd_x0 = (data[0] << 8) | data[1];
        lcd_x1 = (data[2] << 8) | data[3];
    } else if ((len == 4) && (cmd == PANEL_CMD_RASET)) {
        lcd_y0 = (data[0] << 8) | data[1];
        lcd_y1 = (data[2] << 8) | data[3];
    }
}

void panel_write_data(uint8_t data)
{
    if (lcd_cmd != PANEL_CMD_RAMWR) {
        return;
    }
    if (lcd_byte++ % 2 == 0) {
        lcd_low = data;
        return;
    }
    if ((lcd_y <= lcd_y1) && (lcd_y < FB_HEIGHT) && (lcd_x < FB_WIDTH)) {
        lcd[lcd_y][lcd_x] = (uint16_t)(lcd_low | (data << 8));
        lcd_pixels++;
    }
    if (++lcd_x > lcd_x1) {
        lcd_x = lcd_x0;
        lcd_y++;
    }
}

uint16_t panel_rgb888_to_native(uint32_t rgb)
{
    uint16_t c = (uint16_t)(((rgb >> 8) & 0xF800) | ((rgb >> 5) & 0x07E0) | ((rgb >> 3) & 0x001F));

    return (uint16_t)((c >> 8) | (c << 8));
}

uint16_t lcd_pixel(int32_t x, int32_t y)
{
    return lcd[y][x];
}
