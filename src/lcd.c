/* ST7789 on a bit-banged 8-bit 8080 bus (each RGB565 pixel = 2 writes, high byte first).
 * PB0-7 data, PA3 CS, PA2 RS(DC), PC15 WR, PC14 RD, PA8 backlight */
#include "lcd.h"
#include "regs.h"
#include "board.h"
#include "font5x7.h"

#define CS_L()  (GPIOA->BRR  = 1u << 3)
#define CS_H()  (GPIOA->BSRR = 1u << 3)
#define RS_L()  (GPIOA->BRR  = 1u << 2)
#define RS_H()  (GPIOA->BSRR = 1u << 2)
#define WR_L()  (GPIOC->BRR  = 1u << 15)
#define WR_H()  (GPIOC->BSRR = 1u << 15)

static inline void bus_write(uint16_t v)
{
    GPIOB->ODR = v;
    WR_L();
    WR_H();
}

static void cmd(uint8_t c)
{
    CS_L(); RS_L(); bus_write(c); CS_H();
}

static void data(uint8_t d)
{
    CS_L(); RS_H(); bus_write(d); CS_H();
}

static void cmd_data(uint8_t c, const uint8_t *d, int n)
{
    cmd(c);
    while (n--) data(*d++);
}

void lcd_backlight(int on)
{
    if (on) GPIOA->BSRR = 1u << 8; else GPIOA->BRR = 1u << 8;
}

void lcd_madctl(uint8_t v)
{
    cmd_data(0x36, &v, 1);
}

void lcd_init(void)
{
    GPIOA->BRR = 1u << 8;                          /* backlight off during init */
    GPIOA->BSRR = (1u << 3) | (1u << 2);           /* CS, RS high */
    GPIOC->BSRR = (1u << 15) | (1u << 14);         /* WR, RD high */
    gpio_mode(GPIOA, 2, 0x3);
    gpio_mode(GPIOA, 3, 0x3);
    gpio_mode(GPIOA, 8, 0x3);
    gpio_mode(GPIOC, 14, 0x3);
    gpio_mode(GPIOC, 15, 0x3);
    GPIOB->CRL = 0x33333333;
    GPIOB->CRH = 0x33333333;

    /* init sequence copied from the stock firmware */
    cmd(0x01); delay_ms(120);                      /* software reset (no reset pin) */
    cmd(0x11); delay_ms(120);
    cmd(0x13);
    static const uint8_t b6[] = {0x0A, 0x82}, b0[] = {0x00, 0xE0}, b2[] = {0x0C, 0x0C, 0x00, 0x33, 0x33},
        c2[] = {0x01, 0xFF}, d0[] = {0xA4, 0xA1},
        e0[] = {0xD0, 0x00, 0x02, 0x07, 0x0A, 0x28, 0x32, 0x44, 0x42, 0x06, 0x0E, 0x12, 0x14, 0x17},
        e1[] = {0xD0, 0x00, 0x02, 0x07, 0x0A, 0x28, 0x31, 0x54, 0x47, 0x0E, 0x1C, 0x17, 0x1B, 0x1E};
    static const uint8_t v05 = 0x05, v35 = 0x35, v28 = 0x28, v0c = 0x0C, v10 = 0x10, v20 = 0x20, v0f = 0x0F;
    cmd_data(0xB6, b6, 2);
    cmd_data(0xB0, b0, 2);
    cmd_data(0x3A, &v05, 1); delay_ms(10);         /* RGB565 */
    cmd_data(0xB2, b2, 5);
    cmd_data(0xB7, &v35, 1);
    cmd_data(0xBB, &v28, 1);
    cmd_data(0xC0, &v0c, 1);
    cmd_data(0xC2, c2, 2);
    cmd_data(0xC3, &v10, 1);
    cmd_data(0xC4, &v20, 1);
    cmd_data(0xC6, &v0f, 1);
    cmd_data(0xD0, d0, 2);
    cmd_data(0xE0, e0, 14);
    cmd_data(0xE1, e1, 14);
    cmd(0x21);                                     /* inversion on (as stock) */
    lcd_madctl(0x60);                              /* landscape 320x240 - may need flipping */
    lcd_fill(0, 0, LCD_W, LCD_H, BLACK);
    cmd(0x29); delay_ms(20);                       /* display on */
    lcd_backlight(1);
}

void lcd_window(int x0, int y0, int x1, int y1)
{
    uint8_t ca[4] = {x0 >> 8, x0 & 0xFF, x1 >> 8, x1 & 0xFF};
    uint8_t ra[4] = {y0 >> 8, y0 & 0xFF, y1 >> 8, y1 & 0xFF};
    cmd_data(0x2A, ca, 4);
    cmd_data(0x2B, ra, 4);
    cmd(0x2C);
    CS_L(); RS_H();                                /* leave CS low for pixel streaming */
}


void lcd_fill(int x, int y, int w, int h, uint16_t c)
{
    if (w <= 0 || h <= 0) return;
    lcd_window(x, y, x + w - 1, y + h - 1);
    uint16_t hi = c >> 8, lo = c & 0xFF;
    for (uint32_t n = (uint32_t)w * h; n; n--) {
        GPIOB->ODR = hi; WR_L(); WR_H();
        GPIOB->ODR = lo; WR_L(); WR_H();
    }
    CS_H();
}

void lcd_char(int x, int y, char ch, uint16_t fg, uint16_t bg, int scale)
{
    if (ch < 32 || ch > 126) ch = '?';
    const uint8_t *g = font5x7[ch - 32];
    lcd_window(x, y, x + 6 * scale - 1, y + 8 * scale - 1);
    for (int row = 0; row < 8; row++)
        for (int sy = 0; sy < scale; sy++)
            for (int col = 0; col < 6; col++) {
                uint16_t c = (col < 5 && (g[col] >> row) & 1) ? fg : bg;
                for (int sx = 0; sx < scale; sx++) lcd_pixel(c);
            }
    CS_H();
}

void lcd_text(int x, int y, const char *s, uint16_t fg, uint16_t bg, int scale)
{
    while (*s) { lcd_char(x, y, *s++, fg, bg, scale); x += 6 * scale; }
}
