/* Thermal image composition: palettes, auto/manual range, bilinear 32x24 -> 288x216, markers, labels.
 * The whole 320x240 screen is composed row by row, so the same output goes to the LCD or into a BMP file. */
#include "thermal.h"
#include "lcd.h"
#include "settings.h"
#include "font5x7.h"
#include "fat.h"
#include "board.h"

#define IMG_W 288
#define IMG_H 216

static uint16_t pal[256];
static uint8_t idx[768];
static uint8_t xi[IMG_W], xf[IMG_W];
static uint16_t row[LCD_W];

typedef struct { int16_t x, y; uint8_t scale; uint16_t fg; char s[14]; } label_t;
static label_t labels[8];
static int nlabels;
static int mk_x[2], mk_y[2];                     /* marker centres: hot, cold */
static char status_txt[14];
static int bat_pct = -1, bat_chg;                  /* -1 = not shown */
static uint16_t status_col;

static const uint8_t pal_iron[][4]    = { {0, 0, 0, 0}, {50, 40, 0, 140}, {100, 170, 0, 150}, {160, 235, 80, 0},
                                          {210, 255, 190, 0}, {255, 255, 255, 230} };
static const uint8_t pal_rainbow[][4] = { {0, 0, 0, 90}, {45, 0, 0, 255}, {90, 0, 220, 255}, {135, 0, 230, 0},
                                          {180, 255, 255, 0}, {225, 255, 0, 0}, {255, 255, 255, 255} };
static const uint8_t pal_white[][4]   = { {0, 0, 0, 0}, {255, 255, 255, 255} };
static const uint8_t pal_black[][4]   = { {0, 255, 255, 255}, {255, 0, 0, 0} };

void thermal_set_palette(int n)
{
    for (int x = 0; x < IMG_W; x++) {
        int s = (IMG_W - 1 - x) * (31 * 256) / (IMG_W - 1);     /* mirrored */
        xi[x] = (uint8_t)(s >> 8); xf[x] = (uint8_t)(s & 255);
    }
    const uint8_t (*k)[4]; int cnt;
    switch (n) {
    case 1:  k = pal_rainbow; cnt = 7; break;
    case 2:  k = pal_white;   cnt = 2; break;
    case 3:  k = pal_black;   cnt = 2; break;
    default: k = pal_iron;    cnt = 6; break;
    }
    for (int i = 0; i < 256; i++) {
        int s = 0;
        while (s < cnt - 2 && i > k[s + 1][0]) s++;
        int a = k[s][0], b = k[s + 1][0], w = b > a ? (i - a) * 256 / (b - a) : 0;
        pal[i] = RGB(k[s][1] + ((k[s + 1][1] - k[s][1]) * w >> 8),
                     k[s][2] + ((k[s + 1][2] - k[s][2]) * w >> 8),
                     k[s][3] + ((k[s + 1][3] - k[s][3]) * w >> 8));
    }
}

void fmt_temp(int16_t v, char *b)
{
    int t = v >= 0 ? (v + 5) / 10 : (v - 5) / 10;
    char tmp[8]; int n = 0, neg = t < 0;
    if (neg) t = -t;
    tmp[n++] = '0' + t % 10; tmp[n++] = '.'; t /= 10;
    do { tmp[n++] = '0' + t % 10; t /= 10; } while (t);
    if (neg) tmp[n++] = '-';
    int i = 0;
    while (i + n < 5) b[i++] = ' ';
    while (n) b[i++] = tmp[--n];
    b[i] = 0;
}

static void add_label(int x, int y, int scale, uint16_t fg, const char *s)
{
    if (nlabels >= 8) return;
    label_t *l = &labels[nlabels++];
    l->x = (int16_t)x; l->y = (int16_t)y; l->scale = (uint8_t)scale; l->fg = fg;
    int i = 0; while (s[i] && i < 13) { l->s[i] = s[i]; i++; } l->s[i] = 0;
}

void thermal_battery(int pct, int charging) { bat_pct = pct; bat_chg = charging; }

void thermal_status(const char *msg, uint16_t col)
{
    int i = 0; while (msg[i] && i < 13) { status_txt[i] = msg[i]; i++; } status_txt[i] = 0;
    status_col = col;
}

void thermal_set_labels(int16_t lo, int16_t hi, int16_t centre, float ta)
{
    char b[8];
    nlabels = 0;
    fmt_temp(hi, b); add_label(289, 2, 1, WHITE, b);
    fmt_temp(lo, b); add_label(289, 204, 1, WHITE, b);
    add_label(290, 214, 1, GREY, g_set.range_auto ? "AUTO" : "MAN");
    fmt_temp(centre, b); b[5] = 'C'; b[6] = 0; add_label(4, 220, 2, WHITE, b);
    add_label(90, 220, 1, GREY, "Ta");
    fmt_temp((int16_t)(ta * 100), b); add_label(90, 230, 1, GREY, b);
    char es[8] = { 'e', '=', '0' + g_set.emis / 100, '.', '0' + g_set.emis / 10 % 10, '0' + g_set.emis % 10, 0 };
    add_label(126, 230, 1, GREY, es);
}

void thermal_prepare(const int16_t *t, float ta)
{
    int imn = 0, imx = 0;
    for (int i = 1; i < 768; i++) { if (t[i] < t[imn]) imn = i; if (t[i] > t[imx]) imx = i; }
    int lo = t[imn], hi = t[imx];
    if (!g_set.range_auto) { lo = g_set.range_min * 100; hi = g_set.range_max * 100; }
    int span = hi - lo; if (span < 200) span = 200;
    for (int i = 0; i < 768; i++) {
        int v = (t[i] - lo) * 255 / span;
        idx[i] = (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v);
    }
    int pm[2] = { imx, imn };
    for (int k = 0; k < 2; k++) {
        int x = (31 - pm[k] % 32) * (IMG_W - 1) / 31, y = (pm[k] / 32) * (IMG_H - 1) / 23;
        mk_x[k] = x < 5 ? 5 : x > IMG_W - 6 ? IMG_W - 6 : x;
        mk_y[k] = y < 5 ? 5 : y > IMG_H - 6 ? IMG_H - 6 : y;
    }
    int16_t c = (int16_t)((t[11 * 32 + 15] + t[11 * 32 + 16] + t[12 * 32 + 15] + t[12 * 32 + 16]) / 4);
    thermal_set_labels((int16_t)lo, (int16_t)hi, c, ta);
}

void thermal_overlay_row(int y, uint16_t *row);

static void compose_row(int y)
{
    if (y < IMG_H) {
        int sy = y * (23 * 256) / (IMG_H - 1), y0 = sy >> 8, fy = sy & 255, y1 = y0 < 23 ? y0 + 1 : 23;
        const uint8_t *r0 = &idx[y0 * 32], *r1 = &idx[y1 * 32];
        int dy = y - IMG_H / 2, cross_row = (dy == 0), cross_col = (dy > -8 && dy < 8);
        for (int x = 0; x < IMG_W; x++) {
            int x0 = xi[x], fx = xf[x], x1 = x0 < 31 ? x0 + 1 : 31;
            int top = r0[x0] * (256 - fx) + r0[x1] * fx;
            int bot = r1[x0] * (256 - fx) + r1[x1] * fx;
            uint16_t c = pal[(top * (256 - fy) + bot * fy) >> 16];
            int dx = x - IMG_W / 2;
            if ((cross_col && dx == 0) || (cross_row && dx > -8 && dx < 8)) c = WHITE;
            row[x] = c;
        }
        if (g_set.markers)
            for (int k = 0; k < 2; k++) {
                int my = y - mk_y[k], mx = mk_x[k];
                uint16_t c = k ? CYAN : WHITE;
                if (my < -5 || my > 5) continue;
                if (my <= -4 || my >= 4) for (int x = mx - 5; x <= mx + 5; x++) row[x] = c;
                else { row[mx - 5] = row[mx - 4] = row[mx + 4] = row[mx + 5] = c; }
            }
    } else {
        for (int x = 0; x < IMG_W; x++) row[x] = BLACK;
    }
    thermal_overlay_row(y, row);
}

void thermal_overlay_row(int y, uint16_t *row)
{
    for (int x = IMG_W; x < LCD_W; x++) row[x] = BLACK;
    if (y >= 14 && y < 200) { uint16_t c = pal[255 - (y - 14) * 255 / 185]; for (int x = 296; x < 312; x++) row[x] = c; }
    if (bat_pct >= 0 && y >= 227 && y <= 236) {          /* battery icon 24 x 10 at (292, 227) + tip */
        uint16_t fill = bat_chg ? CYAN : bat_pct > 40 ? GREEN : bat_pct > 15 ? YELLOW : RED;
        int level = 292 + 2 + bat_pct * 20 / 100;
        for (int x = 292; x <= 315; x++) {
            if (y == 227 || y == 236 || x == 292 || x == 315) row[x] = WHITE;
            else if (y >= 229 && y <= 234 && x >= 294 && x <= 313) row[x] = x < level || bat_chg ? fill : BLACK;
        }
        if (y >= 230 && y <= 233) { row[316] = WHITE; row[317] = WHITE; }
        if (bat_chg && y >= 229 && y <= 234) {               /* lightning bolt */
            static const uint8_t bolt[6] = { 0x18, 0x30, 0x7C, 0x18, 0x30, 0x20 };
            for (int k = 0; k < 8; k++) if ((bolt[y - 229] >> (7 - k)) & 1) row[300 + k] = BLACK;
        }
    }

    for (int i = 0; i <= nlabels; i++) {              /* last pass = status text */
        const label_t *l = &labels[i];
        int lx, ly, sc; const char *s; uint16_t fg;
        if (i == nlabels) { if (!status_txt[0]) break; lx = 150; ly = 222; sc = 2; s = status_txt; fg = status_col; }
        else { lx = l->x; ly = l->y; sc = l->scale; s = l->s; fg = l->fg; }
        int gy = (y - ly) / sc;
        if (y < ly || gy >= 8) continue;
        for (; *s; s++, lx += 6 * sc) {
            char ch = *s < 32 || *s > 126 ? '?' : *s;
            const uint8_t *g = font5x7[ch - 32];
            for (int col = 0; col < 5; col++)
                if ((g[col] >> gy) & 1)
                    for (int k = 0; k < sc; k++) { int x = lx + col * sc + k; if (x < LCD_W) row[x] = fg; }
        }
    }
}

void thermal_draw(void)
{
    lcd_window(0, 0, LCD_W - 1, LCD_H - 1);
    for (int y = 0; y < LCD_H; y++) {
        compose_row(y);
        for (int x = 0; x < LCD_W; x++) lcd_pixel(row[x]);
        if (g_idle_hook && !(y & 3)) g_idle_hook();      /* lcd_window stays open: hook must not touch the LCD */
    }
}

int bmp_save(void (*row_fn)(int y, uint16_t *row), uint16_t *rowbuf)
{
    static const uint8_t hdr[66] = {
        'B', 'M', 0x42, 0x58, 0x02, 0x00, 0, 0, 0, 0, 66, 0, 0, 0,          /* file size 153666, data offset 66 */
        40, 0, 0, 0, 0x40, 0x01, 0, 0, 0x10, 0xFF, 0xFF, 0xFF,              /* width 320, height -240 (top-down) */
        1, 0, 16, 0, 3, 0, 0, 0, 0x00, 0x58, 0x02, 0x00,                    /* 16 bpp, BI_BITFIELDS, 153600 bytes */
        0x13, 0x0B, 0, 0, 0x13, 0x0B, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
        0x00, 0xF8, 0, 0, 0xE0, 0x07, 0, 0, 0x1F, 0, 0, 0 };                /* RGB565 masks */
    if (fat_free_clusters() < 38) return -2;
    int num = fat_next_img_number();
    char name[12] = "IMG_0000BMP";
    name[4] = '0' + num / 1000 % 10; name[5] = '0' + num / 100 % 10; name[6] = '0' + num / 10 % 10; name[7] = '0' + num % 10;
    fat_create(name);
    fat_write(hdr, 66);
    for (int y = 0; y < LCD_H; y++) {
        row_fn(y, rowbuf);
        uint8_t b[2];
        for (int x = 0; x < LCD_W; x++) { b[0] = (uint8_t)rowbuf[x]; b[1] = (uint8_t)(rowbuf[x] >> 8); fat_write(b, 2); }
    }
    return fat_close() == 0 ? num : -1;
}

static void compose_cb(int y, uint16_t *r) { (void)r; compose_row(y); }

int thermal_save_bmp(void) { return bmp_save(compose_cb, row); }

void thermal_maps(const uint8_t **index32x24, const uint16_t **palette)
{
    *index32x24 = idx; *palette = pal;
}
