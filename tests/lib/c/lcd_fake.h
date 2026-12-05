// The LCD on the PC: the CASET / RASET / RAMWR that fb_flush() sends, decoded into an image of what the screen shows.
// Only changed pixels are sent, so the image is the sum of all frames, as on the radio. A harness that links this
// defines panel_bus_take() and panel_bus_give() (the start and end of each strip's flush) itself.
#ifndef LCD_FAKE_H
#define LCD_FAKE_H

#include <stdint.h>

extern int lcd_pixels; // pixels the LCD was sent

uint16_t lcd_pixel(int32_t x, int32_t y); // native colour (panel_rgb888_to_native()); x, y on the screen
void lcd_reset(void);                     // all 0, nothing sent

#endif
