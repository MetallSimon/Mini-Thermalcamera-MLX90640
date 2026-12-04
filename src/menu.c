/* Settings menu: wheel = move / change value, press = edit / confirm, left button = back */
#include "menu.h"
#include "input.h"
#include "lcd.h"
#include "settings.h"
#include "thermal.h"
#include "mlx.h"
#include "board.h"
#include "fat.h"
#include "spiflash.h"

enum { M_PAL, M_RANGE, M_RMIN, M_RMAX, M_EMIS, M_RATE, M_MARK, M_SR, M_GALLERY, M_USB, M_STREAM, M_UVC, M_INFO, M_BATCAL, M_FORMAT, M_COUNT };
#define ROW_Y(i) (14 + (i) * 15)
static const char *const names[M_COUNT] = { "Palette", "Range", "Range min", "Range max", "Emissivity",
                                            "Frame rate", "Hot/cold marks", "Super-res", "Gallery", "USB drive",
                                            "USB stream", "USB webcam", "Info", "Battery cal.", "Format storage" };
static const char *const pal_names[] = { "Iron", "Rainbow", "White hot", "Black hot" };
static int sel, editing, info_page;
extern int g_storage_ok;
void ensure_viewer(void);

static void itoa_s(int v, char *b)
{
    char t[8]; int n = 0, neg = v < 0;
    if (neg) v = -v;
    do { t[n++] = '0' + v % 10; v /= 10; } while (v);
    int i = 0;
    if (neg) b[i++] = '-';
    while (n) b[i++] = t[--n];
    b[i] = 0;
}

static void value_str(int item, char *b)
{
    switch (item) {
    case M_PAL:   { const char *s = pal_names[g_set.palette]; int i = 0; while ((b[i] = s[i])) i++; } break;
    case M_RANGE: { const char *s = g_set.range_auto ? "Auto" : "Manual"; int i = 0; while ((b[i] = s[i])) i++; } break;
    case M_RMIN:  itoa_s(g_set.range_min, b); break;
    case M_RMAX:  itoa_s(g_set.range_max, b); break;
    case M_EMIS:  b[0] = '0' + g_set.emis / 100; b[1] = '.'; b[2] = '0' + g_set.emis / 10 % 10; b[3] = '0' + g_set.emis % 10; b[4] = 0; break;
    case M_RATE:  b[0] = "  248"[g_set.refresh]; b[1] = ' '; b[2] = 'H'; b[3] = 'z'; b[4] = 0; break;
    case M_MARK:  b[0] = 'O'; b[1] = g_set.markers ? 'n' : 'f'; b[2] = g_set.markers ? 0 : 'f'; b[3] = 0; break;
    case M_BATCAL: {
        int mv = battery_mv_from_raw(battery_raw());
        b[0] = '0' + mv / 1000 % 10; b[1] = '.'; b[2] = '0' + mv / 100 % 10; b[3] = '0' + mv / 10 % 10; b[4] = 'V'; b[5] = 0;
        break; }
    case M_FORMAT:
        if (sel == M_FORMAT && editing) { const char *s = "Press again!"; int i = 0; while ((b[i] = s[i])) i++; }
        else b[0] = 0;
        break;
    default:      b[0] = 0;
    }
}

static void draw_row(int i)
{
    int y = ROW_Y(i);
    int s = (i == sel);
    uint16_t bg = s ? (editing ? RGB(120, 90, 0) : RGB(0, 70, 140)) : BLACK;
    lcd_fill(0, y, LCD_W, 15, bg);
    lcd_text(10, y, names[i], WHITE, bg, 2);
    char b[12]; value_str(i, b);
    lcd_text(200, y, b, s && editing ? YELLOW : CYAN, bg, 2);
}

static void draw_all(void)
{
    lcd_fill(0, 0, LCD_W, LCD_H, BLACK);
    lcd_text(10, 3, "SETTINGS        left button: back", YELLOW, BLACK, 1);
    for (int i = 0; i < M_COUNT; i++) draw_row(i);
}

static void draw_info(const menu_info_t *in)
{
    char b[12];
    lcd_fill(0, 0, LCD_W, LCD_H, BLACK);
    lcd_text(10, 6, "INFO", YELLOW, BLACK, 2);
    lcd_text(10, 40, "Firmware", WHITE, BLACK, 2);   lcd_text(160, 40, "0.11 " __DATE__, CYAN, BLACK, 1);
    lcd_text(10, 64, "Subpages/s", WHITE, BLACK, 2);   itoa_s((int)(in->fps * 10), b);
    { int n = 0; while (b[n]) n++; if (n == 1) { b[2] = 0; b[1] = b[0]; b[0] = '0'; n = 2; }
      b[n + 1] = 0; b[n] = b[n - 1]; b[n - 1] = '.'; }
    lcd_text(160, 64, b, CYAN, BLACK, 2);
    lcd_text(10, 88, "Ambient", WHITE, BLACK, 2);    fmt_temp((int16_t)(in->ta * 100), b); lcd_text(160, 88, b, CYAN, BLACK, 2);
    lcd_text(10, 112, "Sensor Vdd", WHITE, BLACK, 2);
    int mv = (int)(in->vdd * 1000 + 0.5f); itoa_s(mv, b); lcd_text(160, 112, b, CYAN, BLACK, 2); lcd_text(220, 112, "mV", CYAN, BLACK, 2);
    { int mv, chg, pct = battery_read(&mv, &chg);
      lcd_text(10, 136, "Battery", WHITE, BLACK, 2);
      itoa_s(pct, b); int n = 0; while (b[n]) n++; b[n++] = '%'; b[n++] = ' '; b[n] = 0;
      lcd_text(110, 136, b, CYAN, BLACK, 2);
      char v[8] = { '0' + mv / 1000 % 10, '.', '0' + mv / 100 % 10, '0' + mv / 10 % 10, 'V', ' ', 0 };
      lcd_text(170, 136, v, CYAN, BLACK, 2);
      lcd_text(250, 136, "raw", GREY, BLACK, 1); itoa_s(battery_raw(), b); lcd_text(274, 136, b, GREY, BLACK, 1);
      lcd_text(250, 146, chg ? "charging" : "        ", CYAN, BLACK, 1); }
    lcd_text(10, 160, "Clock", WHITE, BLACK, 2);
    lcd_text(160, 160, g_hse_ok ? "96 MHz XTAL" : "48 MHz (no XTAL)", g_hse_ok ? CYAN : RED, BLACK, 2);
    lcd_text(10, 184, "Uptime s", WHITE, BLACK, 2);   itoa_s((int)(g_ms / 1000), b); lcd_text(160, 184, b, CYAN, BLACK, 2);
    lcd_text(10, 208, "Storage", WHITE, BLACK, 1);
    { int fr = fat_free_clusters() / 38; itoa_s(fr, b); lcd_text(70, 208, b, CYAN, BLACK, 1);
      lcd_text(100, 208, "more pictures fit   flash id", GREY, BLACK, 1);
      uint32_t id = sf_id(); static const char hx[] = "0123456789ABCDEF";
      char h[7]; for (int i = 0; i < 6; i++) h[i] = hx[(id >> (20 - 4 * i)) & 15]; h[6] = 0;
      lcd_text(274, 208, h, CYAN, BLACK, 1); }
    lcd_text(10, 226, "press or left: back", GREY, BLACK, 1);
}

void menu_open(void)
{
    sel = 0; editing = 0; info_page = 0;
    draw_all();
}

static void change(int d)
{
    switch (sel) {
    case M_PAL:   g_set.palette = (uint8_t)((g_set.palette + 4 + d) % 4); thermal_set_palette(g_set.palette); break;
    case M_RANGE: g_set.range_auto ^= 1; break;
    case M_RMIN:  if (g_set.range_min + d >= -40 && g_set.range_min + d < g_set.range_max) g_set.range_min += d; break;
    case M_RMAX:  if (g_set.range_max + d <= 300 && g_set.range_max + d > g_set.range_min) g_set.range_max += d; break;
    case M_EMIS:  if (g_set.emis + d >= 10 && g_set.emis + d <= 100) g_set.emis += d; break;
    case M_RATE:  if (g_set.refresh + d >= 2 && g_set.refresh + d <= 4) { g_set.refresh += d; mlx_set_refresh(g_set.refresh); } break;
    case M_MARK:  g_set.markers ^= 1; break;
    case M_BATCAL: {                                   /* set displayed voltage to the multimeter value */
        uint16_t raw = battery_raw();
        if (raw < 500) break;
        int mv = battery_mv_from_raw(raw) + d * 10;
        uint32_t div = (uint32_t)mv * 4095u / raw * 1000u / 3300u;
        if (div >= 1000 && div <= 3000) g_set.bat_div = (uint16_t)div;
        break; }
    }
}

int menu_event(uint8_t ev, const menu_info_t *info)
{
    if (info_page) {
        if (ev & (EV_PRESS | EV_LEFT)) { info_page = 0; draw_all(); }
        else if (ev == 0 && (g_ms & 511) < 20) draw_info(info);   /* refresh about twice a second */
        return 1;
    }
    if (!ev) return 1;
    int old = sel;
    if (editing && sel == M_FORMAT) {
        editing = 0;
        if (ev & EV_PRESS) {
            draw_row(sel); lcd_text(200, ROW_Y(sel), "Formatting", YELLOW, BLACK, 2);
            fat_format(); g_storage_ok = fat_mount() == 0; ensure_viewer();
            lcd_fill(200, ROW_Y(sel), 120, 15, BLACK);
            lcd_text(200, ROW_Y(sel), g_storage_ok ? "Done" : "FAILED", g_storage_ok ? GREEN : RED, BLACK, 2);
            return 1;
        }
        draw_row(sel);
        return 1;
    }
    if (editing) {
        if (ev & EV_WL) change(-1);
        if (ev & EV_WR) change(+1);
        if (ev & (EV_PRESS | EV_LEFT)) editing = 0;
        draw_row(sel);
        return 1;
    }
    if (ev & EV_LEFT) { settings_save(); return 0; }
    if (ev & EV_WL) sel = (sel + M_COUNT - 1) % M_COUNT;
    if (ev & EV_WR) sel = (sel + 1) % M_COUNT;
    if (ev & EV_PRESS) {
        if (sel == M_INFO) { info_page = 1; draw_info(info); return 1; }
        if (sel == M_GALLERY) { if (!g_storage_ok) return 1; settings_save(); return 2; }
        if (sel == M_USB) { settings_save(); return 3; }
        if (sel == M_STREAM) { settings_save(); return 4; }
        if (sel == M_UVC) { settings_save(); return 5; }
        if (sel == M_SR) { settings_save(); return 6; }
        editing = 1;
    }
    if (old != sel) draw_row(old);
    draw_row(sel);
    return 1;
}
