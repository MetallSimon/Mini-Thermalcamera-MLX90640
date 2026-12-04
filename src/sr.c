/* Super-resolution ("pixel shift") for static scenes.
 * 1. record SR_N half-frames (subpages) into the work file SRWORK.RAW
 * 2. register every half-frame against a reference frame: integer search, then Lucas-Kanade
 *    (sub-pixel shift dx/dy + temperature offset), using only the pixels measured in that subpage
 * 3. splat all samples onto a 4x finer grid (tent kernel), in strips of 4 rows to fit the RAM,
 *    with a weak prior from the reference frame; result -> SRWORK.RES (128 x 96 int16, 0.01 degC)
 * 4. show / compare / save */
#include "sr.h"
#include "fat.h"
#include "thermal.h"
#include "lcd.h"
#include "settings.h"

#ifndef HOST_TEST
#include "board.h"
#include "input.h"
#include "mlx.h"
#endif

#define STRIP 4
static fat_file_t f_raw;
static int16_t g_lo, g_hi;

static int fresh(int px, int sp) { return (((px >> 5) + px) & 1) == sp; }   /* chess pattern */

/* the reference frame is either int16 (processing) or uint8 in 0.05 degC steps (live estimate while recording) */
static const uint8_t *ref8;
static int16_t ref8_base, ref8_step;
#define REFV(r, p) (ref8 ? (int16_t)(ref8_base + ref8_step * ref8[p]) : (r)[p])

static float bil(const int16_t *r, float x, float y)            /* bilinear, pixel-index coordinates */
{
    if (x < 0) x = 0;
    if (x > 31) x = 31;
    if (y < 0) y = 0;
    if (y > 23) y = 23;
    int x0 = (int)x, y0 = (int)y, x1 = x0 < 31 ? x0 + 1 : 31, y1 = y0 < 23 ? y0 + 1 : 23;
    float fx = x - x0, fy = y - y0;
    float r00 = REFV(r, y0 * 32 + x0), r01 = REFV(r, y0 * 32 + x1), r10 = REFV(r, y1 * 32 + x0), r11 = REFV(r, y1 * 32 + x1);
    float a = r00 + (r01 - r00) * fx;
    float b = r10 + (r11 - r10) * fx;
    return a + (b - a) * fy;
}

static int solve3(float A[3][3], const float b[3], float x[3])
{
    float d = A[0][0] * (A[1][1] * A[2][2] - A[1][2] * A[2][1]) - A[0][1] * (A[1][0] * A[2][2] - A[1][2] * A[2][0])
            + A[0][2] * (A[1][0] * A[2][1] - A[1][1] * A[2][0]);
    if (d > -1e-6f && d < 1e-6f) return -1;
    for (int k = 0; k < 3; k++) {
        float M[3][3];
        for (int i = 0; i < 3; i++) for (int j = 0; j < 3; j++) M[i][j] = j == k ? b[i] : A[i][j];
        x[k] = (M[0][0] * (M[1][1] * M[2][2] - M[1][2] * M[2][1]) - M[0][1] * (M[1][0] * M[2][2] - M[1][2] * M[2][0])
              + M[0][2] * (M[1][0] * M[2][1] - M[1][1] * M[2][0])) / d;
    }
    return 0;
}

/* register current half-frame (fresh pixels of subpage sp) against ref: cur(x) ~ ref(x + d) + off */
static int register_frame(const int16_t *ref, const int16_t *cur, int sp, float *dx, float *dy, float *off, float *rms)
{
    /* integer search (+-3) on mean-free SAD */
    long best = -1; int bx = 0, by = 0;
    for (int sy = -3; sy <= 3; sy++)
        for (int sx = -3; sx <= 3; sx++) {
            long sad = 0, sum = 0; int n = 0;
            for (int y = 3; y < 21; y++)
                for (int x = 3; x < 29; x++) {
                    int p = y * 32 + x;
                    if (!fresh(p, sp)) continue;
                    sum += cur[p] - REFV(ref, (y + sy) * 32 + x + sx); n++;
                }
            long m = n ? sum / n : 0;
            for (int y = 3; y < 21; y++)
                for (int x = 3; x < 29; x++) {
                    int p = y * 32 + x;
                    if (!fresh(p, sp)) continue;
                    long e = cur[p] - REFV(ref, (y + sy) * 32 + x + sx) - m;
                    sad += e < 0 ? -e : e;
                }
            if (best < 0 || sad < best) { best = sad; bx = sx; by = sy; }
        }
    /* Lucas-Kanade refinement with offset */
    float d[3] = { (float)bx, (float)by, 0 };
    for (int it = 0; it < 8; it++) {
        float A[3][3] = { { 0 } }, b[3] = { 0 }, ee = 0; int n = 0;
        for (int y = 2; y < 22; y++)
            for (int x = 2; x < 30; x++) {
                int p = y * 32 + x;
                if (!fresh(p, sp)) continue;
                float X = x + d[0], Y = y + d[1];
                if (X < 1 || X > 30 || Y < 1 || Y > 22) continue;
                float r = bil(ref, X, Y);
                float gx = (bil(ref, X + 0.5f, Y) - bil(ref, X - 0.5f, Y));
                float gy = (bil(ref, X, Y + 0.5f) - bil(ref, X, Y - 0.5f));
                float e = cur[p] - r - d[2];
                float g[3] = { gx, gy, 1.0f };
                for (int i = 0; i < 3; i++) { b[i] += g[i] * e; for (int j = 0; j < 3; j++) A[i][j] += g[i] * g[j]; }
                ee += e * e; n++;
            }
        float u[3];
        if (n < 50 || solve3(A, b, u)) return -1;
        d[0] += u[0]; d[1] += u[1]; d[2] += u[2];
        *rms = n ? ee / n : 1e9f;
        if (d[0] < -3.5f || d[0] > 3.5f || d[1] < -3.5f || d[1] > 3.5f) return -1;
        if (u[0] * u[0] + u[1] * u[1] < 1e-4f) break;
    }
    *dx = d[0]; *dy = d[1]; *off = d[2];
    return 0;
}

int sr_process(void *scratch, uint32_t scratch_size, int16_t *ref, int16_t *cur, sr_info_t *in,
               void (*progress)(int pct))
{
    float *sum = (float *)scratch, *wgt = sum + SR_W * STRIP;
    if (scratch_size < sizeof(float) * 2u * SR_W * STRIP) return -1;
    int di = fat_find("SRWORK  RAW");
    if (di < 0 || fat_open(di, &f_raw)) return -1;
    int nrec = (int)(f_raw.size / SR_REC); if (nrec > SR_N) nrec = SR_N;
    if (nrec < 4) return -1;
    ref8 = 0;

    /* reference: record 1 holds fresh pixels of both subpages */
    fat_read(&f_raw, 1u * SR_REC + 2, ref, 1536);

    /* registration */
    float rms[SR_N]; int nok = 0;
    for (int r = 0; r < nrec; r++) {
        uint8_t h[2];
        fat_read(&f_raw, (uint32_t)r * SR_REC, h, 2);
        fat_read(&f_raw, (uint32_t)r * SR_REC + 2, cur, 1536);
        in->ok[r] = register_frame(ref, cur, h[0] & 1, &in->dx[r], &in->dy[r], &in->off[r], &rms[r]) == 0;
        if (in->ok[r]) nok++;
        if (progress) progress(r * 40 / nrec);
    }
    /* reject outliers: residual > 3x median */
    float tmp[SR_N]; int k = 0;
    for (int r = 0; r < nrec; r++) if (in->ok[r]) tmp[k++] = rms[r];
    for (int i = 1; i < k; i++) { float v = tmp[i]; int j = i - 1; while (j >= 0 && tmp[j] > v) { tmp[j + 1] = tmp[j]; j--; } tmp[j + 1] = v; }
    float med = k ? tmp[k / 2] : 0;
    float mx = 0, my = 0; in->used = 0;
    for (int r = 0; r < nrec; r++) {
        if (in->ok[r] && rms[r] > 3 * med + 100) in->ok[r] = 0;      /* +100: (0.1 degC)^2 noise floor */
        if (in->ok[r]) { in->used++; mx += in->dx[r]; my += in->dy[r]; }
    }
    if (in->used < 2) return -2;
    mx /= in->used; my /= in->used;
    float var = 0;
    for (int r = 0; r < nrec; r++) if (in->ok[r]) var += (in->dx[r] - mx) * (in->dx[r] - mx) + (in->dy[r] - my) * (in->dy[r] - my);
    var /= in->used;
    { float s = var > 0 ? var : 0, g = s > 1 ? s : 1; for (int i = 0; i < 20; i++) g = 0.5f * (g + s / g); in->spread = s > 0 ? g : 0; }

    /* accumulation in strips -> SRWORK.ACC */
    int old = fat_find("SRWORK  ACC"); if (old >= 0) fat_delete(old);
    old = fat_find("SRWORK  RES"); if (old >= 0) fat_delete(old);
    fat_create("SRWORK  ACC");
    const float R = SR_S * 0.5f + 0.5f;                 /* tent radius in fine cells */
    int16_t lo = 32767, hi = -32768;
    for (int s0 = 0; s0 < SR_H; s0 += STRIP) {
        for (int v = 0; v < STRIP; v++)                  /* prior: bilinear reference, small weight */
            for (int u = 0; u < SR_W; u++) {
                float X = (u + 0.5f) / SR_S - 0.5f, Y = (s0 + v + 0.5f) / SR_S - 0.5f;
                sum[v * SR_W + u] = 0.05f * bil(ref, X, Y); wgt[v * SR_W + u] = 0.05f;
            }
        for (int r = 0; r < nrec; r++) {
            if (!in->ok[r]) continue;
            uint8_t h[2];
            fat_read(&f_raw, (uint32_t)r * SR_REC, h, 2);
            fat_read(&f_raw, (uint32_t)r * SR_REC + 2, cur, 1536);
            int sp = h[0] & 1;
            for (int p = 0; p < 768; p++) {
                if (!fresh(p, sp)) continue;
                float V = (p / 32 + 0.5f + in->dy[r]) * SR_S - 0.5f;
                if (V < s0 - R || V > s0 + STRIP - 1 + R) continue;
                float U = (p % 32 + 0.5f + in->dx[r]) * SR_S - 0.5f;
                float val = cur[p] - in->off[r];
                int v0 = (int)(V - R) + 1, v1 = (int)(V + R), u0 = (int)(U - R) + 1, u1 = (int)(U + R);
                if (v0 < s0) v0 = s0;
                if (v1 > s0 + STRIP - 1) v1 = s0 + STRIP - 1;
                if (u0 < 0) u0 = 0;
                if (u1 > SR_W - 1) u1 = SR_W - 1;
                for (int v = v0; v <= v1; v++) {
                    float wv = 1 - (V > v ? V - v : v - V) / R; if (wv <= 0) continue;
                    for (int u = u0; u <= u1; u++) {
                        float wu = 1 - (U > u ? U - u : u - U) / R; if (wu <= 0) continue;
                        float w = wu * wv;
                        sum[(v - s0) * SR_W + u] += w * val; wgt[(v - s0) * SR_W + u] += w;
                    }
                }
            }
        }
        int16_t outrow[SR_W];
        for (int v = 0; v < STRIP; v++) {
            for (int u = 0; u < SR_W; u++) {
                float t = sum[v * SR_W + u] / wgt[v * SR_W + u];
                int16_t o = (int16_t)(t > 32000 ? 32000 : t < -32000 ? -32000 : t);
                outrow[u] = o;
                if (u > 2 && u < SR_W - 3 && s0 + v > 2 && s0 + v < SR_H - 3) { if (o < lo) lo = o; if (o > hi) hi = o; }
            }
            fat_write(outrow, sizeof outrow);
        }
        if (progress) progress(40 + 50 * (s0 + STRIP) / SR_H);
    }
    if (fat_close()) return -3;

    /* sharpening: unsharp mask, 5x5 box, amount up to 1.5 (compensates the pixel footprint) -> SRWORK.RES */
    fat_file_t *f_acc = &f_raw;                          /* raw file no longer needed: reuse */
    if (fat_open(fat_find("SRWORK  ACC"), f_acc)) return -3;
    int16_t *win = (int16_t *)scratch;                   /* 5 cached rows */
    int slot_row[5] = { -1, -1, -1, -1, -1 };
    fat_create("SRWORK  RES");
    lo = 32767; hi = -32768;
    /* sharpen only as much as the movement allows (no movement = no extra detail to bring out) */
    int32_t amt = (int32_t)(in->spread * 2000); if (amt > 1500) amt = 1500;     /* per mille */
    for (int v = 0; v < SR_H; v++) {
        const int16_t *rows[5];
        for (int k = -2; k <= 2; k++) {
            int rr = v + k; if (rr < 0) rr = 0; if (rr > SR_H - 1) rr = SR_H - 1;
            int sl = rr % 5;
            if (slot_row[sl] != rr) { fat_read(f_acc, (uint32_t)rr * SR_W * 2, win + sl * SR_W, SR_W * 2); slot_row[sl] = rr; }
            rows[k + 2] = win + sl * SR_W;
        }
        int16_t outrow[SR_W];
        for (int u = 0; u < SR_W; u++) {
            int32_t bs = 0;
            for (int k = 0; k < 5; k++)
                for (int j = -2; j <= 2; j++) { int uu = u + j; if (uu < 0) uu = 0; if (uu > SR_W - 1) uu = SR_W - 1; bs += rows[k][uu]; }
            int32_t c = rows[2][u], o = c + amt * (c * 25 - bs) / 25000;      /* c + amount * (c - mean) */
            if (o > 32000) o = 32000;
            if (o < -32000) o = -32000;
            outrow[u] = (int16_t)o;
            if (u > 2 && u < SR_W - 3 && v > 2 && v < SR_H - 3) { if (o < lo) lo = (int16_t)o; if (o > hi) hi = (int16_t)o; }
        }
        fat_write(outrow, sizeof outrow);
        if (progress && !(v & 15)) progress(90 + 10 * v / SR_H);
    }
    if (fat_close()) return -3;
    fat_delete(fat_find("SRWORK  ACC"));
    in->lo = lo; in->hi = hi;
    g_lo = lo; g_hi = hi;
    return 0;
}

#ifndef HOST_TEST
/* ---------------- on-camera part: recording, display, saving ---------------- */
#define f_res f_raw                              /* one file handle is enough (saves RAM) */
static const int16_t *s_ref;
static int s_mode;                               /* 0 = super-res, 1 = single frame */
static int16_t *rbuf;                            /* 2 cached result rows (in scratch) */
static int rcache[2];
static uint16_t *rowbuf;

static const int16_t *res_row(int v, int slot)
{
    if (rcache[slot] != v) { fat_read(&f_res, (uint32_t)v * SR_W * 2, rbuf + slot * SR_W, SR_W * 2); rcache[slot] = v; }
    return rbuf + slot * SR_W;
}

static void sr_row(int y, uint16_t *row)
{
    const uint8_t *dummy; const uint16_t *pal;
    thermal_maps(&dummy, &pal);
    int lo = g_set.range_auto ? g_lo : g_set.range_min * 100, hi = g_set.range_auto ? g_hi : g_set.range_max * 100;
    int span = hi - lo; if (span < 200) span = 200;
    if (y < 216) {
        if (s_mode == 0) {
            int sy = y * ((SR_H - 1) * 256) / 215, y0 = sy >> 8, fy = sy & 255, y1 = y0 < SR_H - 1 ? y0 + 1 : SR_H - 1;
            if (rcache[1] == y0) { rcache[0] = rcache[1]; for (int i = 0; i < SR_W; i++) rbuf[i] = rbuf[SR_W + i]; }
            const int16_t *a = res_row(y0, 0), *b = res_row(y1, 1);
            for (int x = 0; x < 288; x++) {
                int sx = (287 - x) * ((SR_W - 1) * 256) / 287, x0 = sx >> 8, fx = sx & 255, x1 = x0 < SR_W - 1 ? x0 + 1 : SR_W - 1;
                int top = a[x0] * (256 - fx) + a[x1] * fx, bot = b[x0] * (256 - fx) + b[x1] * fx;
                int t = (top * (256 - fy) / 256 + bot * fy / 256) / 256;
                int i = (t - lo) * 255 / span; row[x] = pal[i < 0 ? 0 : i > 255 ? 255 : i];
            }
        } else {
            float Y = y * 23.0f / 215;
            for (int x = 0; x < 288; x++) {
                int t = (int)bil(s_ref, (287 - x) * 31.0f / 287, Y);
                int i = (t - lo) * 255 / span; row[x] = pal[i < 0 ? 0 : i > 255 ? 255 : i];
            }
        }
    } else for (int x = 0; x < 288; x++) row[x] = BLACK;
    thermal_overlay_row(y, row);
}

static void draw_screen(void)
{
    rcache[0] = rcache[1] = -1;
    lcd_window(0, 0, LCD_W - 1, LCD_H - 1);
    for (int y = 0; y < LCD_H; y++) {
        sr_row(y, rowbuf);
        for (int x = 0; x < LCD_W; x++) lcd_pixel(rowbuf[x]);
    }
}

static void bar(int pct)
{
    lcd_fill(20, 222, pct * 280 / 100, 12, CYAN);
    lcd_fill(20 + pct * 280 / 100, 222, 280 - pct * 280 / 100, 12, RGB(40, 40, 40));
}

static void itoa_s(int v, char *b)
{
    char t[8]; int n = 0, neg = v < 0; if (neg) v = -v;
    do { t[n++] = '0' + v % 10; v /= 10; } while (v);
    int i = 0; if (neg) b[i++] = '-'; while (n) b[i++] = t[--n]; b[i] = 0;
}

static void cleanup(void)
{
    int d = fat_find("SRWORK  RES"); if (d >= 0) fat_delete(d);
    d = fat_find("SRWORK  ACC"); if (d >= 0) fat_delete(d);
    d = fat_find("SRWORK  RAW"); if (d >= 0) fat_delete(d);
}

extern int g_storage_ok;

void sr_run(mlx_params_t *params, int16_t *temps)
{
    static sr_info_t info;
    lcd_fill(0, 0, LCD_W, LCD_H, BLACK);
    lcd_text(10, 10, "SUPER-RESOLUTION", YELLOW, BLACK, 2);
    if (!g_storage_ok || fat_free_clusters() < 30) { lcd_text(10, 60, "Storage missing/full", RED, BLACK, 2); delay_ms(2500); return; }
    cleanup();
    lcd_text(10, 50, "Aim at a static scene.", WHITE, BLACK, 2);
    lcd_text(10, 70, "Hold steady, move only", WHITE, BLACK, 2);
    lcd_text(10, 90, "very slightly.", WHITE, BLACK, 2);
    for (int i = 3; i > 0; i--) { char b[4] = { (char)('0' + i), 0 }; lcd_text(150, 150, b, YELLOW, BLACK, 4); delay_ms(700); }
    lcd_fill(0, 40, LCD_W, 200, BLACK);
    lcd_text(10, 10, "SUPER-RES: RECORDING ", CYAN, BLACK, 2);

    mlx_set_refresh(4);                                       /* 8 Hz during the burst */
    fat_create("SRWORK  RAW");

    /* live statistics: scatter plot of the estimated shifts (+-1.5 px), sub-pixel coverage, hints */
    const int PX = 150, PY = 64, PS = 150;                    /* plot box, 100 screen px per sensor px */
    lcd_fill(0, 40, LCD_W, 200, BLACK);
    lcd_fill(PX, PY, PS, PS, RGB(20, 20, 30));
    for (int k = 0; k <= 12; k++) {                           /* quarter-pixel grid, integer pixels brighter */
        uint16_t c = (k % 4 == 2) ? GREY : RGB(45, 45, 60);
        int o = k * PS / 12; if (o >= PS) o = PS - 1;
        lcd_fill(PX + o, PY, 1, PS, c); lcd_fill(PX, PY + o, PS, 1, c);
    }
    lcd_text(PX, PY - 12, "shift  +-1.5 px", GREY, BLACK, 1);
    uint8_t *q8; { const uint8_t *ci; const uint16_t *pp; thermal_maps(&ci, &pp); q8 = (uint8_t *)ci; }  /* display index buffer is idle now */
    uint16_t cover = 0;
    float sx = 0, sy = 0, sxx = 0, syy = 0; int ns = 0;
    int n = 0, cancel = 0;
    float ta = 0;
    while (n < SR_N) {
        if (input_poll() & EV_LEFT) { cancel = 1; break; }
        if (mlx_poll_frame() != 1) continue;
        int sp = mlx_buf[833] & 1;
        ta = mlx_calc(mlx_buf, params, g_set.emis / 100.0f, temps, 0);
        uint8_t h[2] = { (uint8_t)sp, 0 };
        fat_write(h, 2); fat_write(temps, 1536);
        n++;
        if (n == 2) {                                         /* reference = record 1, quantised to 8 bit over its range */
            int16_t mn = temps[0], mx = temps[0];
            for (int i = 1; i < 768; i++) { if (temps[i] < mn) mn = temps[i]; if (temps[i] > mx) mx = temps[i]; }
            ref8_base = mn; ref8_step = (int16_t)((mx - mn) / 255 + 1);
            for (int i = 0; i < 768; i++) { int v = (temps[i] - mn + ref8_step / 2) / ref8_step; q8[i] = (uint8_t)(v > 255 ? 255 : v); }
            ref8 = q8;
        } else if (n > 2) {
            float dx, dy, off, rms;
            int ok = register_frame(0, temps, sp, &dx, &dy, &off, &rms) == 0;
            char b[24];
            if (ok) {
                int x = PX + PS / 2 + (int)(dx * 50), y = PY + PS / 2 + (int)(dy * 50);
                if (x > PX + 1 && x < PX + PS - 2 && y > PY + 1 && y < PY + PS - 2)
                    lcd_fill(x - 1, y - 1, 3, 3, RGB(255, 255 * n / SR_N, 40));
                int bx = ((int)((dx + 8) * 4)) & 3, by = ((int)((dy + 8) * 4)) & 3;    /* quarter-pixel phase */
                cover |= (uint16_t)(1u << (by * 4 + bx));
                sx += dx; sy += dy; sxx += dx * dx; syy += dy * dy; ns++;
            }
            float var = ns > 1 ? (sxx - sx * sx / ns + syy - sy * sy / ns) / ns : 0;
            int spread = 0; { float g = 1; for (int i = 0; i < 12; i++) g = 0.5f * (g + (var > 0 ? var : 0) / g); spread = var > 0 ? (int)(g * 100) : 0; }
            int cov = 0; for (int i = 0; i < 16; i++) cov += (cover >> i) & 1;
            /* text column */
            lcd_text(4, 64, "Frame", WHITE, BLACK, 1);
            itoa_s(n, b); lcd_text(64, 64, b, CYAN, BLACK, 1); lcd_text(82, 64, "/40", GREY, BLACK, 1);
            lcd_text(4, 80, "dx", WHITE, BLACK, 1); lcd_text(4, 92, "dy", WHITE, BLACK, 1);
            if (ok) {
                int vx = (int)(dx * 100), vy = (int)(dy * 100);
                for (int k2 = 0; k2 < 2; k2++) {
                    int v = k2 ? vy : vx, a = v < 0 ? -v : v;
                    b[0] = v < 0 ? '-' : '+'; b[1] = '0' + a / 100 % 10; b[2] = '.'; b[3] = '0' + a / 10 % 10; b[4] = '0' + a % 10; b[5] = 'p'; b[6] = 'x'; b[7] = 0;
                    lcd_text(28, 80 + 12 * k2, b, CYAN, BLACK, 1);
                }
            } else { lcd_text(28, 80, " lost   ", RED, BLACK, 1); lcd_text(28, 92, "        ", RED, BLACK, 1); }
            lcd_text(4, 112, "Movement", WHITE, BLACK, 1);
            b[0] = '0' + spread / 100 % 10; b[1] = '.'; b[2] = '0' + spread / 10 % 10; b[3] = '0' + spread % 10; b[4] = 'p'; b[5] = 'x'; b[6] = 0;
            lcd_text(64, 112, b, CYAN, BLACK, 1);
            lcd_text(4, 124, "Coverage", WHITE, BLACK, 1);
            itoa_s(cov, b); lcd_text(64, 124, b, CYAN, BLACK, 1); lcd_text(64 + (cov > 9 ? 12 : 6), 124, "/16 ", GREY, BLACK, 1);
            const char *hint; uint16_t hc;
            if (ns < 4) { hint = "...              "; hc = GREY; }
            else if (spread < 20) { hint = "move a bit more  "; hc = YELLOW; }
            else if (spread > 150) { hint = "too much movement"; hc = RED; }
            else { hint = "good             "; hc = GREEN; }
            lcd_text(4, 144, hint, hc, BLACK, 1);
        }
        bar(n * 100 / SR_N);
    }
    ref8 = 0;
    int closed = fat_close();
    mlx_set_refresh(g_set.refresh);
    if (cancel || closed) { cleanup(); return; }

    lcd_fill(0, 40, 148, 180, BLACK);
    lcd_text(10, 10, "SUPER-RES: PROCESSING", CYAN, BLACK, 2);
    int16_t *ref = temps, *cur = (int16_t *)mlx_buf;
    uint8_t *scr = (uint8_t *)params;                          /* calibration memory used as scratch */
    int r = sr_process(scr, sizeof(mlx_params_t), ref, cur, &info, bar);
    if (r) {
        lcd_text(4, 170, r == -2 ? "Too much movement" : "Processing failed", RED, BLACK, 2);
        delay_ms(2500); cleanup(); return;
    }
    rbuf = (int16_t *)(scr + 4096);                            /* 512 bytes: 2 rows */
    rowbuf = (uint16_t *)(scr + 2048);                         /* 640 bytes, strip memory is free now */
    fat_open(fat_find("SRWORK  RES"), &f_res);
    s_ref = ref; s_mode = 0;

    char b1[14], b2[8]; int k = 0;                              /* status: "SR 38f 0.62px" */
    b1[k++] = 'S'; b1[k++] = 'R'; b1[k++] = ' ';
    itoa_s(info.used, b2); for (int i = 0; b2[i]; i++) b1[k++] = b2[i];
    b1[k++] = 'f'; b1[k++] = ' ';
    { int v = (int)(info.spread * 100 + 0.5f); if (v > 999) v = 999;
      b1[k++] = '0' + v / 100; b1[k++] = '.'; b1[k++] = '0' + v / 10 % 10; b1[k++] = '0' + v % 10; }
    b1[k++] = 'p'; b1[k++] = 'x'; b1[k] = 0;
    int16_t c = res_row(SR_H / 2, 0)[SR_W / 2];
    rcache[0] = -1;
    thermal_set_labels(info.lo, info.hi, c, ta);
    thermal_status(b1, GREEN);
    draw_screen();

    int saved_raw = 0;
    for (;;) {
        uint8_t ev = input_poll();
        if (ev & EV_LEFT) break;
        if (ev & (EV_WL | EV_WR)) {
            s_mode ^= 1;
            thermal_status(s_mode ? "1 frame" : b1, s_mode ? WHITE : GREEN);
            draw_screen();
        }
        if (ev & EV_RIGHT) {
            thermal_status("Saving...", CYAN); draw_screen();
            thermal_status(s_mode ? "1 frame" : b1, s_mode ? WHITE : GREEN);
            int num = bmp_save(sr_row, rowbuf);
            fat_open(fat_find("SRWORK  RES"), &f_res);           /* directory changed: reopen */
            if (num > 0 && !saved_raw) {                          /* keep the raw burst as SR_nnnn.RAW */
                char nm[12] = "SR_0000 RAW";
                nm[3] = '0' + num / 1000 % 10; nm[4] = '0' + num / 100 % 10; nm[5] = '0' + num / 10 % 10; nm[6] = '0' + num % 10;
                fat_rename(fat_find("SRWORK  RAW"), nm);
                saved_raw = 1;
            }
            draw_screen();
            lcd_text(150, 222, num > 0 ? "Saved         " : "Save error    ", num > 0 ? GREEN : RED, BLACK, 2);
        }
        delay_ms(10);
    }
    thermal_status("", BLACK);
    cleanup();
}
#endif
