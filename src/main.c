/* Thermalcam firmware - step 4a: live image, menu, settings, saving pictures, gallery */
#include "board.h"
#include "lcd.h"
#include "mlx.h"
#include "mlx_calc.h"
#include "thermal.h"
#include "settings.h"
#include "input.h"
#include "menu.h"
#include "gallery.h"
#include "spiflash.h"
#include "fat.h"
#include "usb_msc.h"
#include "usb_cdc.h"
#include "usb_uvc.h"
#include "sr.h"

static mlx_params_t params;
static int16_t temps[768];
int g_storage_ok;
extern const uint8_t viewer_htm[];
extern const uint32_t viewer_htm_len;

void ensure_viewer(void)                     /* puts the PC viewer (VIEWER.HTM) onto the drive */
{
    if (g_storage_ok && !fat_exists("VIEWER  HTM")) fat_write_file("VIEWER  HTM", viewer_htm, viewer_htm_len);
}

static void storage_init(void)
{
    sf_init();
    if (fat_mount() == 0) { g_storage_ok = 1; return; }
    lcd_fill(0, 0, LCD_W, LCD_H, BLACK);
    lcd_text(10, 40, "Storage is not formatted", YELLOW, BLACK, 2);
    lcd_text(10, 60, "for this firmware.", YELLOW, BLACK, 2);
    lcd_text(10, 100, "Wheel press: format now", WHITE, BLACK, 2);
    lcd_text(10, 120, "(erases the USB drive)", GREY, BLACK, 2);
    lcd_text(10, 160, "Left button: skip", WHITE, BLACK, 2);
    for (;;) {
        uint8_t ev = input_poll();
        if (ev & EV_PRESS) {
            lcd_text(10, 200, "Formatting...", CYAN, BLACK, 2);
            fat_format();
            g_storage_ok = fat_mount() == 0;
            ensure_viewer();
            return;
        }
        if (ev & EV_LEFT) return;
        delay_ms(10);
    }
}

static void itoa_u(uint32_t v, char *b)
{
    char t[10]; int n = 0;
    do { t[n++] = '0' + v % 10; v /= 10; } while (v);
    int i = 0; while (n) b[i++] = t[--n]; b[i++] = ' '; b[i++] = ' '; b[i] = 0;
}

/* USB drive mode: runs until the left button is pressed */
static void usb_drive_mode(void)
{
    lcd_fill(0, 0, LCD_W, LCD_H, BLACK);
    lcd_text(10, 10, "USB DRIVE MODE", YELLOW, BLACK, 2);
    if (!g_hse_ok) {
        lcd_text(10, 60, "Not possible: crystal", RED, BLACK, 2);
        lcd_text(10, 80, "did not start", RED, BLACK, 2);
        delay_ms(2500);
        return;
    }
    ensure_viewer();
    lcd_text(10, 170, "Left button: exit", WHITE, BLACK, 2);
    lcd_text(10, 192, "Eject the drive in", GREY, BLACK, 2);
    lcd_text(10, 212, "Windows first!", GREY, BLACK, 2);
    usb_msc_start();
    uint32_t t_ui = 0;
    int last_conf = -1;
    for (;;) {
        usb_msc_poll();
        if (g_ms - t_ui >= 40) {
            t_ui = g_ms;
            if (input_poll() & EV_LEFT) break;
            int conf = usb_configured();
            if (conf != last_conf) {
                last_conf = conf;
                lcd_fill(10, 50, 300, 20, BLACK);
                lcd_text(10, 50, conf ? "Connected to PC" : "Waiting for PC...", conf ? GREEN : CYAN, BLACK, 2);
            }
            char b[16];
            lcd_text(10, 90, "Read  KB", WHITE, BLACK, 2);  itoa_u(usb_rd_kb, b); lcd_text(130, 90, b, CYAN, BLACK, 2);
            lcd_text(10, 114, "Write KB", WHITE, BLACK, 2); itoa_u(usb_wr_kb, b); lcd_text(130, 114, b, CYAN, BLACK, 2);
        }
    }
    lcd_text(10, 140, "Finishing writes...", CYAN, BLACK, 2);
    usb_msc_stop();
    g_storage_ok = fat_mount() == 0;
}

/* USB live stream (CDC serial): camera keeps showing the image and sends every frame to the PC viewer */
static void usb_stream_mode(mlx_params_t *p, int16_t *t, menu_info_t *info)
{
    lcd_fill(0, 0, LCD_W, LCD_H, BLACK);                   /* draw BEFORE switching USB on (timing!) */
    lcd_text(10, 10, "USB STREAM", YELLOW, BLACK, 2);
    if (!g_hse_ok) { lcd_text(10, 60, "Not possible: no crystal", RED, BLACK, 2); delay_ms(2500); return; }
    lcd_text(10, 200, "Left button: exit", WHITE, BLACK, 2);
    usb_cdc_start();
    uint32_t t_ui = 0, t_frame = 0, t_sensor = 0, t_cnt = 0;
    uint16_t counter = 0;
    int last_state = -1, have = 0;
    for (;;) {
        usb_cdc_poll();
        int st = !usb_cdc_configured() ? 0 : !usb_cdc_streaming() ? 1 : 2;
        if (g_ms - t_ui >= 40) {
            t_ui = g_ms;
            if (input_poll() & EV_LEFT) break;
            if (st != last_state && !have) {               /* status text only while no image is shown */
                last_state = st;
                static const char *const txt[] = { "Waiting for PC...   ", "Ready - open viewer ", "Streaming           " };
                lcd_text(10, 50, txt[st], st == 2 ? GREEN : CYAN, BLACK, 2);
            }
            if (!have && g_ms - t_cnt >= 500) {            /* debug counters */
                t_cnt = g_ms;
                static const char *const nm[] = { "Setup req", "Line coding", "DTR", "Start cmd", "Frames sent" };
                uint32_t v[5] = { cdc_setups, cdc_linecoding, cdc_dtr, cdc_starts, cdc_frames };
                for (int i = 0; i < 5; i++) {
                    char b[16]; itoa_u(v[i], b);
                    lcd_text(10, 80 + i * 12, nm[i], WHITE, BLACK, 1);
                    lcd_text(100, 80 + i * 12, b, CYAN, BLACK, 1);
                }
            }
        }
        if (st == 0) continue;                             /* enumeration has strict timing: only do USB */
        if (g_ms - t_sensor < 10) continue;                /* sensor every 10 ms, the rest of the time = USB */
        t_sensor = g_ms;
        g_idle_hook = usb_cdc_poll;
        if (mlx_poll_frame() == 1) {
            info->ta = mlx_calc(mlx_buf, p, g_set.emis / 100.0f, t, &info->vdd);
            thermal_prepare(t, info->ta);
            if (usb_cdc_streaming() && !usb_cdc_busy()) {
                uint8_t *b = g_blk;
                int16_t ta = (int16_t)(info->ta * 100);
                b[0] = 'T'; b[1] = 'C'; b[2] = 'A'; b[3] = 'M'; b[4] = 1; b[5] = (uint8_t)(mlx_buf[833] & 1);
                b[6] = (uint8_t)ta; b[7] = (uint8_t)(ta >> 8); b[8] = g_set.emis; b[9] = g_set.palette;
                b[10] = (uint8_t)counter; b[11] = (uint8_t)(counter >> 8); counter++;
                for (int i = 0; i < 768; i++) { b[12 + 2 * i] = (uint8_t)t[i]; b[13 + 2 * i] = (uint8_t)(t[i] >> 8); }
                usb_cdc_send(b, 12 + 1536);
            }
            if (st == 2 && g_ms - t_frame > 250) {         /* camera screen: ~4 updates/s while streaming */
                t_frame = g_ms; have = 1;
                thermal_status("USB STREAM", GREEN);
                thermal_draw();
            }
        }
        g_idle_hook = 0;
    }
    g_idle_hook = 0;
    usb_cdc_stop();
    thermal_status("", BLACK);
}

/* USB webcam (UVC): the PC sees a camera; the image is generated from the sensor data on the fly */
static void usb_webcam_mode(mlx_params_t *p, int16_t *t, menu_info_t *info)
{
    lcd_fill(0, 0, LCD_W, LCD_H, BLACK);
    lcd_text(10, 10, "USB WEBCAM (UVC)", YELLOW, BLACK, 2);
    if (!g_hse_ok) { lcd_text(10, 60, "Not possible: no crystal", RED, BLACK, 2); delay_ms(2500); return; }
    lcd_text(10, 150, "160x120, palette as set", GREY, BLACK, 2);
    lcd_text(10, 200, "Left button: exit", WHITE, BLACK, 2);
    usb_uvc_start();
    uint32_t t_ui = 0, t_cnt = 0, t_sensor = 0;
    int last_state = -1;
    for (;;) {
        usb_uvc_poll();
        if (g_ms - t_ui >= 40) {
            t_ui = g_ms;
            if (input_poll() & EV_LEFT) break;
            int st = !usb_uvc_configured() ? 0 : !usb_uvc_streaming() ? 1 : 2;
            if (st != last_state) {
                last_state = st;
                static const char *const txt[] = { "Waiting for PC...   ", "Ready - open an app ", "STREAMING           " };
                lcd_text(10, 50, txt[st], st == 2 ? GREEN : CYAN, BLACK, 2);
            }
            if (g_ms - t_cnt >= 500) {                    /* debug counters */
                t_cnt = g_ms;
                static const char *const nm[] = { "Setup req", "Probe", "Commit", "Clear halt", "Packets", "Frames" };
                uint32_t v[6] = { uvc_setups, uvc_probes, uvc_commits, uvc_clears, uvc_packets, uvc_frames_sent };
                for (int i = 0; i < 6; i++) {
                    char b[16]; itoa_u(v[i], b);
                    lcd_text(10, 74 + i * 12, nm[i], WHITE, BLACK, 1);
                    lcd_text(90, 74 + i * 12, b, CYAN, BLACK, 1);
                }
            }
        }
        if (!usb_uvc_configured()) continue;              /* enumeration has strict timing: only do USB */
        if (g_ms - t_sensor < 10) continue;                /* check the sensor only every 10 ms: rest of the time = USB */
        t_sensor = g_ms;
        g_idle_hook = usb_uvc_poll;
        if (mlx_poll_frame() == 1) {
            info->ta = mlx_calc(mlx_buf, p, g_set.emis / 100.0f, t, &info->vdd);
            thermal_prepare(t, info->ta);
        }
        g_idle_hook = 0;
    }
    g_idle_hook = 0;
    usb_uvc_stop();
}

static void itoa4(int v, char *b) { b[0] = '0' + v / 1000 % 10; b[1] = '0' + v / 100 % 10; b[2] = '0' + v / 10 % 10; b[3] = '0' + v % 10; b[4] = 0; }

int main(void)
{
    clock_init();
    adc_init();
    lcd_init();
    mlx_init();
    settings_load();
    battery_init();
    thermal_set_palette(g_set.palette);
    storage_init();

    lcd_fill(0, 0, LCD_W, LCD_H, BLACK);
    lcd_text(4, 4, "Reading sensor calibration...", WHITE, BLACK, 1);
    while (mlx_read_eeprom() != 0) {
        lcd_text(4, 16, "MLX90640 not responding - retrying", RED, BLACK, 1);
        delay_ms(500);
    }
    mlx_extract(mlx_buf, &params);
    mlx_i2c_speed(1);
    mlx_set_refresh(g_set.refresh);

    menu_info_t info = { 0, 3.3f, 0 };
    enum { LIVE, MENU, GALLERY } mode = LIVE;
    int frozen = 0, backlight = 1, frames = 0, have_frame = 0;
    uint32_t fps_t0 = g_ms, msg_until = 0, t_bat = 0;
    int bat_f = -1, low_shown = 0;
    for (;;) {
        uint8_t ev = input_poll();
        int redraw = 0;

        if (!backlight && ev) { backlight = 1; lcd_backlight(1); ev = 0; }

        if (mode == MENU) {
            int r = menu_event(ev, &info);
            if (r == 0) { mode = LIVE; redraw = 1; }
            if (r == 2) { mode = GALLERY; gallery_open(); }
            if (r == 6) {
                sr_run(&params, temps);
                lcd_fill(0, 0, LCD_W, LCD_H, BLACK);
                lcd_text(4, 4, "Reloading sensor calibration...", WHITE, BLACK, 1);
                while (mlx_read_eeprom() != 0) delay_ms(100);      /* params were used as scratch */
                mlx_extract(mlx_buf, &params);
                have_frame = 0;
                mode = LIVE; lcd_fill(0, 0, LCD_W, LCD_H, BLACK);
            }
            if (r == 5) {
                usb_webcam_mode(&params, temps, &info);
                mode = LIVE; thermal_status("", BLACK); lcd_fill(0, 0, LCD_W, LCD_H, BLACK);
            }
            if (r == 4) {
                usb_stream_mode(&params, temps, &info);
                mode = LIVE; lcd_fill(0, 0, LCD_W, LCD_H, BLACK);
            }
            if (r == 3) {
                usb_drive_mode();
                if (!g_storage_ok) storage_init();         /* e.g. formatted differently by the PC */
                mlx_set_refresh(g_set.refresh);
                mode = MENU; menu_open();
            }
        } else if (mode == GALLERY) {
            if (!gallery_event(ev)) { mode = MENU; menu_open(); }
        } else {
            if (ev & EV_PRESS) { mode = MENU; menu_open(); continue; }
            if (ev & EV_LEFT) { frozen ^= 1; thermal_status(frozen ? "FROZEN" : "", YELLOW); redraw = 1; }
            if (ev & EV_LEFT_LONG) { backlight = 0; lcd_backlight(0); }
            if ((ev & EV_RIGHT) && have_frame) {
                if (!g_storage_ok) thermal_status("No storage", RED);
                else {
                    thermal_status("Saving...", CYAN); thermal_draw();
                    thermal_status("", BLACK);                 /* not part of the saved picture */
                    int n = thermal_save_bmp();
                    if (n > 0) { char b[14] = "Saved "; itoa4(n, b + 6); thermal_status(b, GREEN); }
                    else thermal_status(n == -2 ? "Storage full" : "Save error", RED);
                }
                msg_until = g_ms + 2000; redraw = 1;
            }
            if (msg_until && (int32_t)(g_ms - msg_until) >= 0) {
                msg_until = 0; thermal_status(frozen ? "FROZEN" : "", YELLOW); redraw = 1;
            }
        }

        if (g_ms - t_bat >= 1000 || bat_f < 0) {           /* battery: smoothed, once per second */
            t_bat = g_ms;
            int chg, pct = battery_read(0, &chg);
            bat_f = bat_f < 0 ? pct * 8 : bat_f + pct - bat_f / 8;
            thermal_battery(bat_f / 8, chg);
            if (bat_f / 8 <= 3 && !chg && !low_shown && mode == LIVE && !msg_until) {
                thermal_status("LOW BATTERY", RED); msg_until = g_ms + 3000; low_shown = 1; redraw = 1;
            }
            if (chg || bat_f / 8 > 10) low_shown = 0;
        }

        if (!frozen && mlx_poll_frame() == 1) {
            info.ta = mlx_calc(mlx_buf, &params, g_set.emis / 100.0f, temps, &info.vdd);
            thermal_prepare(temps, info.ta);
            have_frame = 1; frames++;
            if (mode == LIVE) redraw = 1;
        }
        if (redraw && mode == LIVE && backlight && have_frame) thermal_draw();

        if (g_ms - fps_t0 >= 2000) {
            info.fps = frames * 1000.0f / (g_ms - fps_t0);
            frames = 0; fps_t0 = g_ms;
        }
        delay_ms(2);
    }
}
