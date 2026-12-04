#pragma once
#include <stdint.h>
#include "regs.h"
#define LCD_W 320
#define LCD_H 240
#define RGB(r, g, b) ((uint16_t)((((r) & 0xF8) << 8) | (((g) & 0xFC) << 3) | ((b) >> 3)))
enum { BLACK = 0x0000, WHITE = 0xFFFF, RED = 0xF800, GREEN = 0x07E0, BLUE = 0x001F,
       YELLOW = 0xFFE0, CYAN = 0x07FF, MAGENTA = 0xF81F, GREY = 0x8410 };

void lcd_init(void);
void lcd_backlight(int on);
void lcd_madctl(uint8_t v);
void lcd_window(int x0, int y0, int x1, int y1);   /* then stream pixels with lcd_pixel() */
#ifdef HOST_TEST
void lcd_pixel(uint16_t c);
#else
static inline void lcd_pixel(uint16_t c)       /* 8-bit bus: high byte, then low byte; WR = PC15 */
{
    GPIOB->ODR = c >> 8;   GPIOC->BRR = 1u << 15; GPIOC->BSRR = 1u << 15;
    GPIOB->ODR = c & 0xFF; GPIOC->BRR = 1u << 15; GPIOC->BSRR = 1u << 15;
}
#endif
void lcd_fill(int x, int y, int w, int h, uint16_t c);
void lcd_char(int x, int y, char ch, uint16_t fg, uint16_t bg, int scale);
void lcd_text(int x, int y, const char *s, uint16_t fg, uint16_t bg, int scale);
