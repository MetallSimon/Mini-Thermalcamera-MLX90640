/* Gallery: wheel = previous/next, right button = delete (press wheel to confirm), left = back */
#include "gallery.h"
#include "input.h"
#include "lcd.h"
#include "fat.h"
#include "spiflash.h"

static uint16_t files[128];
static int count, cur, confirm;
static fat_file_t f;

static void itoa_s(int v, char *b)
{
    char t[8]; int n = 0;
    do { t[n++] = '0' + v % 10; v /= 10; } while (v);
    int i = 0; while (n) b[i++] = t[--n]; b[i] = 0;
}

static void show(void)
{
    if (!count) {
        lcd_fill(0, 0, LCD_W, LCD_H, BLACK);
        lcd_text(70, 110, "No pictures yet", WHITE, BLACK, 2);
        return;
    }
    fat_open(files[cur], &f);
    uint8_t h[54];
    fat_read(&f, 0, h, 54);
    uint32_t off = h[10] | h[11] << 8 | (uint32_t)h[12] << 16;
    int32_t w = (int32_t)(h[18] | h[19] << 8 | (uint32_t)h[20] << 16 | (uint32_t)h[21] << 24);
    int32_t ht = (int32_t)(h[22] | h[23] << 8 | (uint32_t)h[24] << 16 | (uint32_t)h[25] << 24);
    int bpp = h[28];
    if (h[0] != 'B' || h[1] != 'M' || w != 320 || (ht != 240 && ht != -240) || bpp != 16) {
        lcd_fill(0, 0, LCD_W, LCD_H, BLACK);
        lcd_text(40, 110, "Unsupported BMP format", RED, BLACK, 2);
    } else {
        lcd_window(0, 0, LCD_W - 1, LCD_H - 1);
        for (int y = 0; y < 240; y++) {
            int fy = ht > 0 ? 239 - y : y;                   /* positive height = bottom-up */
            fat_read(&f, off + (uint32_t)fy * 640, g_blk, 640);
            lcd_window(0, y, LCD_W - 1, y);
            for (int x = 0; x < 320; x++) lcd_pixel((uint16_t)(g_blk[2 * x] | g_blk[2 * x + 1] << 8));
        }
    }
    char b[24], n[8]; int k = 0;
    itoa_s(cur + 1, n); for (int i = 0; n[i]; i++) b[k++] = n[i];
    b[k++] = '/'; itoa_s(count, n); for (int i = 0; n[i]; i++) b[k++] = n[i];
    b[k++] = ' '; for (int i = 0; f.name[i]; i++) b[k++] = f.name[i];
    b[k] = 0;
    lcd_text(2, 2, b, YELLOW, BLACK, 1);
    if (confirm) lcd_text(40, 110, " Delete? press wheel ", WHITE, RED, 2);
}

static void name_of(uint16_t di, uint8_t *n) { sf_read(40u * 512u + di * 32u, n, 11); }

static void list_sorted(void)                                /* by file name, oldest first */
{
    count = fat_list_bmp(files, 128);
    for (int i = 1; i < count; i++) {
        uint16_t v = files[i]; uint8_t a[11], b[11];
        name_of(v, a);
        int j = i - 1;
        for (; j >= 0; j--) {
            name_of(files[j], b);
            int k = 0; while (k < 11 && a[k] == b[k]) k++;
            if (k == 11 || a[k] > b[k]) break;
            files[j + 1] = files[j];
        }
        files[j + 1] = v;
    }
}

void gallery_open(void)
{
    list_sorted();
    cur = count ? count - 1 : 0;                             /* newest first */
    confirm = 0;
    show();
}

int gallery_event(uint8_t ev)
{
    if (!ev) return 1;
    if (confirm) {
        if (ev & EV_PRESS) {
            lcd_text(40, 110, "     Deleting...     ", WHITE, RED, 2);
            fat_delete(files[cur]);
            list_sorted();
            if (cur >= count) cur = count ? count - 1 : 0;
        }
        confirm = 0;
        show();
        return 1;
    }
    if (ev & EV_LEFT) return 0;
    if (count && (ev & EV_WL)) { cur = (cur + count - 1) % count; show(); }
    if (count && (ev & EV_WR)) { cur = (cur + 1) % count; show(); }
    if (count && (ev & EV_RIGHT)) { confirm = 1; show(); }
    return 1;
}
