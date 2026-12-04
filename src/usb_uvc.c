/* Minimal USB Video Class device (UVC 1.0, bulk streaming, polled).
 * EP0 control, EP1 IN bulk video. Interface 0 = video control, interface 1 = video streaming.
 * Streaming starts with SET_CUR(VS_COMMIT) and stops with CLEAR_FEATURE(ENDPOINT_HALT) on EP1 (bulk UVC). */
#include "usb_uvc.h"
#include <stdint.h>
#include "regs.h"
#include "board.h"
#include "thermal.h"
#include "spiflash.h"

#define USB_BASE  0x40005C00u
#define EPR(n)    (*(volatile uint32_t *)(uintptr_t)(USB_BASE + 4u * (n)))
#define CNTR      REG(USB_BASE + 0x40)
#define ISTR      REG(USB_BASE + 0x44)
#define DADDR     REG(USB_BASE + 0x4C)
#define BTABLE    REG(USB_BASE + 0x50)
#define PMA(off)  (*(volatile uint32_t *)(uintptr_t)(0x40006000u + (uint32_t)(off) * 2u))
#define EP_CTR_RX 0x8000u
#define EP_SETUP  0x0800u
#define EP_CTR_TX 0x0080u
#define EP_MASK   0x8F8Fu
#define ST_STALL 1
#define ST_NAK   2
#define ST_VALID 3

/* generated: 160x120 YUY2 @ 4 fps, bulk */
#define UVC_W 160
#define UVC_H 120
#define UVC_FRAME 38400
#define UVC_INTERVAL 2500000
static const uint8_t cfg_desc[153] = { 0x09, 0x02, 0x99, 0x00, 0x02, 0x01, 0x00, 0x80, 0x32, 0x08, 0x0B, 0x00, 0x02, 0x0E, 0x03, 0x00, 0x02, 0x09, 0x04, 0x00, 0x00, 0x00, 0x0E, 0x01, 0x00, 0x02, 0x0D, 0x24, 0x01, 0x00, 0x01, 0x28, 0x00, 0x80, 0x8D, 0x5B, 0x00, 0x01, 0x01, 0x12, 0x24, 0x02, 0x01, 0x01, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x03, 0x00, 0x00, 0x00, 0x09, 0x24, 0x03, 0x02, 0x01, 0x01, 0x00, 0x01, 0x00, 0x09, 0x04, 0x01, 0x00, 0x01, 0x0E, 0x02, 0x00, 0x00, 0x0E, 0x24, 0x01, 0x01, 0x47, 0x00, 0x81, 0x00, 0x02, 0x00, 0x00, 0x00, 0x01, 0x00, 0x1B, 0x24, 0x04, 0x01, 0x01, 0x59, 0x55, 0x59, 0x32, 0x00, 0x00, 0x10, 0x00, 0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71, 0x10, 0x01, 0x00, 0x00, 0x00, 0x00, 0x1E, 0x24, 0x05, 0x01, 0x00, 0xA0, 0x00, 0x78, 0x00, 0x00, 0xC0, 0x12, 0x00, 0x00, 0xC0, 0x12, 0x00, 0x00, 0x96, 0x00, 0x00, 0xA0, 0x25, 0x26, 0x00, 0x01, 0xA0, 0x25, 0x26, 0x00, 0x07, 0x05, 0x81, 0x02, 0x40, 0x00, 0x00 };

volatile uint32_t uvc_frames_sent, uvc_setups, uvc_probes, uvc_commits, uvc_clears, uvc_packets;
static const uint16_t tx_addr[2] = { 0x40, 0xC0 }, rx_addr0 = 0x80;

static void pma_wr(uint16_t off, const uint8_t *d, int n)
{
    for (int i = 0; i < n; i += 2) PMA(off + i) = (uint16_t)(d[i] | (i + 1 < n ? d[i + 1] << 8 : 0));
}
static void pma_rd(uint16_t off, uint8_t *d, int n)
{
    for (int i = 0; i < n; i += 2) { uint16_t v = (uint16_t)PMA(off + i); d[i] = (uint8_t)v; if (i + 1 < n) d[i + 1] = (uint8_t)(v >> 8); }
}
static void set_tx(int ep, int st) { uint32_t v = EPR(ep) & (EP_MASK | 0x0030u); v ^= (uint32_t)st << 4;  EPR(ep) = v | EP_CTR_RX | EP_CTR_TX; }
static void set_rx(int ep, int st) { uint32_t v = EPR(ep) & (EP_MASK | 0x3000u); v ^= (uint32_t)st << 12; EPR(ep) = v | EP_CTR_RX | EP_CTR_TX; }
static void clr_ctr_rx(int ep) { EPR(ep) = (EPR(ep) & EP_MASK & ~EP_CTR_RX) | EP_CTR_TX; }
static void clr_ctr_tx(int ep) { EPR(ep) = (EPR(ep) & EP_MASK & ~EP_CTR_TX) | EP_CTR_RX; }
static void clr_dtog(int ep)    { uint32_t v = EPR(ep) & (EP_MASK | 0x4040u); EPR(ep) = v | EP_CTR_RX | EP_CTR_TX; }
static void ep_send(int ep, const uint8_t *d, int n) { pma_wr(tx_addr[ep], d, n); PMA(ep * 8 + 2) = (uint16_t)n; set_tx(ep, ST_VALID); }

static const uint8_t dev_desc[18] = { 18, 1, 0x00, 0x02, 0xEF, 0x02, 0x01, 64, 0x09, 0x12, 0x03, 0x00, 0x00, 0x01, 1, 2, 3, 1 };
static const char *const strings[] = { 0, "Thermalcam", "Thermal Camera", "THERMCAM0001" };

/* probe/commit control (UVC 1.0, 26 bytes) */
static uint8_t probe[26];
static void probe_default(uint8_t *p)
{
    for (int i = 0; i < 26; i++) p[i] = 0;
    p[2] = 1; p[3] = 1;                                         /* format 1, frame 1 */
    p[4] = (uint8_t)UVC_INTERVAL; p[5] = (uint8_t)(UVC_INTERVAL >> 8); p[6] = (uint8_t)(UVC_INTERVAL >> 16); p[7] = (uint8_t)(UVC_INTERVAL >> 24);
    uint32_t fs = UVC_FRAME, ps = UVC_FRAME + 2;
    p[18] = (uint8_t)fs; p[19] = (uint8_t)(fs >> 8); p[20] = (uint8_t)(fs >> 16); p[21] = (uint8_t)(fs >> 24);
    p[22] = (uint8_t)ps; p[23] = (uint8_t)(ps >> 8); p[24] = (uint8_t)(ps >> 16); p[25] = (uint8_t)(ps >> 24);
}

static uint8_t ctl_buf[64];
static const uint8_t *ctl_ptr;
static int ctl_left, pending_addr, configured, streaming, expect_out;   /* expect_out: 1 = probe, 2 = commit */

static void ctl_next(void)
{
    int n = ctl_left > 64 ? 64 : ctl_left;
    ep_send(0, ctl_ptr, n);
    ctl_ptr += n; ctl_left -= n;
    if (n < 64) ctl_left = -1;
}
static void ctl_send(const uint8_t *d, int n, int wlen) { if (n > wlen) n = wlen; ctl_ptr = d; ctl_left = n; ctl_next(); }
static void ctl_zlp(void) { ctl_left = -1; PMA(2) = 0; set_tx(0, ST_VALID); }
static void ctl_stall(void) { set_tx(0, ST_STALL); }

/* ---------- frame generator: 2-byte payload header + 160x120 YUY2 ---------- */
static uint32_t gen_pos;          /* byte position inside the payload */
static uint8_t fid, pair[4];
static int tx_active;
/* tables kept in the (otherwise unused) 4 KB block buffer */
#define YLUT   (g_blk)            /* 256 */
#define ULUT   (g_blk + 256)      /* 256 */
#define VLUT   (g_blk + 512)      /* 256 */
#define XI     (g_blk + 768)      /* 160 source x index (mirrored) */
#define XF     (g_blk + 928)      /* 160 fraction */
static const uint8_t *g_idx;

static void build_tables(void)
{
    const uint16_t *pal;
    thermal_maps(&g_idx, &pal);
    for (int i = 0; i < 256; i++) {
        int r = (pal[i] >> 11) * 255 / 31, g = ((pal[i] >> 5) & 63) * 255 / 63, b = (pal[i] & 31) * 255 / 31;
        int y = (66 * r + 129 * g + 25 * b + 128) / 256 + 16;
        int u = (-38 * r - 74 * g + 112 * b + 128) / 256 + 128;
        int v = (112 * r - 94 * g - 18 * b + 128) / 256 + 128;
        YLUT[i] = (uint8_t)y; ULUT[i] = (uint8_t)u; VLUT[i] = (uint8_t)v;
    }
    for (int x = 0; x < UVC_W; x++) {
        int s = (UVC_W - 1 - x) * (31 * 256) / (UVC_W - 1);
        XI[x] = (uint8_t)(s >> 8); XF[x] = (uint8_t)(s & 255);
    }
}

static uint8_t sample(int x, int y)
{
    int sy = y * (23 * 256) / (UVC_H - 1), y0 = sy >> 8, fy = sy & 255, y1 = y0 < 23 ? y0 + 1 : 23;
    int x0 = XI[x], fx = XF[x], x1 = x0 < 31 ? x0 + 1 : 31;
    const uint8_t *r0 = &g_idx[y0 * 32], *r1 = &g_idx[y1 * 32];
    int top = r0[x0] * (256 - fx) + r0[x1] * fx, bot = r1[x0] * (256 - fx) + r1[x1] * fx;
    return (uint8_t)((top * (256 - fy) + bot * fy) >> 16);
}

static int is_cross(int x, int y)
{
    int dx = x - UVC_W / 2, dy = y - UVC_H / 2;
    return (dx == 0 && dy > -5 && dy < 5) || (dy == 0 && dx > -5 && dx < 5);
}

static void gen(uint8_t *d, int n)
{
    for (int i = 0; i < n; i++, gen_pos++) {
        if (gen_pos == 0) { d[i] = 2; continue; }                              /* header length */
        if (gen_pos == 1) { d[i] = (uint8_t)(0x80 | 0x02 | fid); continue; }   /* EOH, EOF, FID */
        uint32_t b = gen_pos - 2;
        if ((b & 3) == 0) {
            uint32_t p = b >> 1; int x = (int)(p % UVC_W), y = (int)(p / UVC_W);
            uint8_t a = sample(x, y), c = sample(x + 1, y);
            int ca = is_cross(x, y), cc = is_cross(x + 1, y);
            pair[0] = ca ? 235 : YLUT[a];
            pair[2] = cc ? 235 : YLUT[c];
            pair[1] = (ca || cc) ? 128 : (uint8_t)((ULUT[a] + ULUT[c]) / 2);
            pair[3] = (ca || cc) ? 128 : (uint8_t)((VLUT[a] + VLUT[c]) / 2);
        }
        d[i] = pair[b & 3];
    }
}

static void tx_next(void)
{
    uint32_t left = UVC_FRAME + 2 - gen_pos;
    if (!left) { tx_active = 0; uvc_frames_sent++; fid ^= 1; return; }
    uint8_t pkt[64];
    int n = left > 64 ? 64 : (int)left;
    gen(pkt, n);
    ep_send(1, pkt, n);
    uvc_packets++;                                          /* last packet (2 bytes) is short: ends the transfer */
}

static void start_frame(void)
{
    build_tables();                                              /* palette may have changed */
    gen_pos = 0; tx_active = 1;
    tx_next();
}

/* ---------- control ---------- */
static void configure_eps(void)
{
    PMA(1 * 8 + 0) = tx_addr[1]; PMA(1 * 8 + 2) = 0;
    EPR(1) = 0x0001;
    clr_dtog(1);
    set_tx(1, ST_NAK);
    tx_active = 0; streaming = 0;
}

static void on_setup(void)
{
    uint8_t s[8];
    pma_rd(rx_addr0, s, 8);
    clr_ctr_rx(0);
    int rt = s[0], rq = s[1], wval = s[2] | s[3] << 8, widx = s[4] | s[5] << 8, wlen = s[6] | s[7] << 8;
    expect_out = 0;
    uvc_setups++;

    if (rt == 0x80 && rq == 6) {
        int type = wval >> 8, i = wval & 0xFF;
        if (type == 1) ctl_send(dev_desc, 18, wlen);
        else if (type == 2) ctl_send(cfg_desc, sizeof cfg_desc, wlen);
        else if (type == 3 && i == 0) { static const uint8_t l[4] = { 4, 3, 0x09, 0x04 }; ctl_send(l, 4, wlen); }
        else if (type == 3 && i < 4) {
            const char *str = strings[i]; int n = 0;
            while (str[n] && n < 30) { ctl_buf[2 + 2 * n] = (uint8_t)str[n]; ctl_buf[3 + 2 * n] = 0; n++; }
            ctl_buf[0] = (uint8_t)(2 + 2 * n); ctl_buf[1] = 3;
            ctl_send(ctl_buf, 2 + 2 * n, wlen);
        } else ctl_stall();
    } else if (rt == 0x00 && rq == 5) { pending_addr = wval & 0x7F; ctl_zlp(); }
    else if (rt == 0x00 && rq == 9) { configured = wval != 0; if (configured) configure_eps(); ctl_zlp(); }
    else if (rt == 0x80 && rq == 8) { ctl_buf[0] = (uint8_t)configured; ctl_send(ctl_buf, 1, wlen); }
    else if ((rt & 0x80) && rq == 0) { ctl_buf[0] = ctl_buf[1] = 0; ctl_send(ctl_buf, 2, wlen); }
    else if (rt == 0x81 && rq == 10) { ctl_buf[0] = 0; ctl_send(ctl_buf, 1, wlen); }          /* GET_INTERFACE */
    else if (rt == 0x02 && rq == 1) {                                                          /* CLEAR_FEATURE(HALT) */
        /* Windows resets the bulk pipe right before (and after) streaming: only restart the frame here */
        if ((widx & 0x7F) == 1) { uvc_clears++; tx_active = 0; set_tx(1, ST_NAK); clr_dtog(1); }
        ctl_zlp();
    } else if (rt == 0x01 && rq == 11) {                                                       /* SET_INTERFACE */
        if ((widx & 0xFF) == 1) { streaming = 0; tx_active = 0; clr_dtog(1); set_tx(1, ST_NAK); }
        ctl_zlp();
    } else if ((rt == 0xA1 || rt == 0x21) && (widx & 0xFF) == 1 && ((wval >> 8) == 1 || (wval >> 8) == 2)) {
        /* video streaming interface: probe (1) / commit (2) control */
        if (rt == 0x21 && rq == 0x01) expect_out = wval >> 8;                                  /* SET_CUR: data follows */
        else if (rq == 0x81 || rq == 0x82 || rq == 0x83 || rq == 0x87) {                       /* GET_CUR/MIN/MAX/DEF */
            static uint8_t d[26];
            if (rq == 0x81) { for (int i = 0; i < 26; i++) d[i] = probe[i]; } else probe_default(d);
            ctl_send(d, 26, wlen);
        } else if (rq == 0x84) { static uint8_t z[26]; ctl_send(z, 26, wlen); }                /* GET_RES */
        else if (rq == 0x85) { ctl_buf[0] = 26; ctl_buf[1] = 0; ctl_send(ctl_buf, 2, wlen); }  /* GET_LEN */
        else if (rq == 0x86) { ctl_buf[0] = 3; ctl_send(ctl_buf, 1, wlen); }                   /* GET_INFO */
        else ctl_stall();
    } else ctl_stall();
    set_rx(0, ST_VALID);
}

static void on_reset(void)
{
    BTABLE = 0;
    PMA(0) = tx_addr[0]; PMA(2) = 0; PMA(4) = rx_addr0; PMA(6) = 0x8400;
    EPR(0) = 0x0200;
    set_rx(0, ST_VALID); set_tx(0, ST_NAK);
    EPR(1) = 0;
    DADDR = 0x80;
    configured = 0; pending_addr = 0; streaming = 0; tx_active = 0;
    probe_default(probe);
}

void usb_uvc_poll(void)
{
    for (int guard = 0; guard < 16; guard++) {
        uint32_t ist = ISTR;
        if (ist & 0x0400) { ISTR = ~0x0400u & 0xFFFF; on_reset(); continue; }
        if (ist & 0x7B00) ISTR = ~(ist & 0x7B00u) & 0xFFFF;    /* PMAOVR, ERR, WKUP, SUSP, SOF, ESOF */
        if (!(ist & 0x8000)) break;
        int ep = ist & 0x0F;
        uint32_t r = EPR(ep);
        if (ep == 0) {
            if (r & EP_CTR_TX) {
                clr_ctr_tx(0);
                if (pending_addr) { DADDR = 0x80u | (uint32_t)pending_addr; pending_addr = 0; }
                if (ctl_left > 0 || (ctl_left == 0 && ctl_ptr)) ctl_next(); else ctl_ptr = 0;
            }
            if (r & EP_CTR_RX) {
                if (r & EP_SETUP) on_setup();
                else {
                    if (expect_out) {
                        uint8_t d[26]; int n = (int)(PMA(6) & 0x3FF); if (n > 26) n = 26;
                        pma_rd(rx_addr0, d, n);
                        for (int i = 0; i < n; i++) probe[i] = d[i];
                        probe[2] = 1; probe[3] = 1;                              /* only one format/frame */
                        probe_default(d);                                         /* fixed interval and sizes */
                        for (int i = 4; i < 8; i++) probe[i] = d[i];
                        for (int i = 18; i < 26; i++) probe[i] = d[i];
                        if (expect_out == 2) { uvc_commits++; streaming = 1; fid = 0; tx_active = 0; set_tx(1, ST_NAK); }  /* COMMIT */
                        else uvc_probes++;
                        expect_out = 0;
                        clr_ctr_rx(0); ctl_zlp();
                    } else clr_ctr_rx(0);
                    set_rx(0, ST_VALID);
                }
            }
        } else if (ep == 1) { if (r & EP_CTR_TX) { clr_ctr_tx(1); if (tx_active) tx_next(); } }
        else EPR(ep) = 0;
    }
    if (streaming && !tx_active) start_frame();
}

int usb_uvc_configured(void) { return configured; }
int usb_uvc_streaming(void) { return configured && streaming; }

void usb_uvc_start(void)
{
    uvc_frames_sent = uvc_setups = uvc_probes = uvc_commits = uvc_clears = uvc_packets = 0;
    RCC->APB1ENR |= (1u << 23);
    GPIOA->BRR = 1u << 10; gpio_mode(GPIOA, 10, 0x3);
    CNTR = 1; delay_ms(1); CNTR = 0; ISTR = 0;
    on_reset();
    GPIOA->BSRR = 1u << 10;
}

void usb_uvc_stop(void)
{
    GPIOA->BRR = 1u << 10;
    CNTR = 3;
    RCC->APB1ENR &= ~(1u << 23);
    configured = 0; streaming = 0; tx_active = 0;
}
