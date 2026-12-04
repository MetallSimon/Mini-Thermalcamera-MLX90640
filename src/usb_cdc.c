/* Minimal USB CDC-ACM device (polled). EP0 control, EP1 IN bulk (data), EP2 OUT bulk, EP3 IN interrupt (unused).
 * Shares the low-level structure with usb_msc.c; only one of the two runs at a time. */
#include "usb_cdc.h"
#include <stdint.h>
#include "regs.h"
#include "board.h"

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

volatile uint32_t cdc_setups, cdc_linecoding, cdc_dtr, cdc_starts, cdc_frames;

static const uint16_t tx_addr[4] = { 0x40, 0xC0, 0, 0x140 }, rx_addr[4] = { 0x80, 0, 0x100, 0 };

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
static int  rx_count(int ep)    { return (int)(PMA(ep * 8 + 6) & 0x3FF); }
static void ep_send(int ep, const uint8_t *d, int n) { pma_wr(tx_addr[ep], d, n); PMA(ep * 8 + 2) = (uint16_t)n; set_tx(ep, ST_VALID); }

static const uint8_t dev_desc[18] = { 18, 1, 0x00, 0x02, 0x02, 0, 0, 64, 0x09, 0x12, 0x02, 0x00, 0x00, 0x01, 1, 2, 3, 1 };
static const uint8_t cfg_desc[67] = {
    9, 2, 67, 0, 2, 1, 0, 0x80, 50,
    9, 4, 0, 0, 1, 0x02, 0x02, 0x00, 0,             /* communication interface, ACM */
    5, 0x24, 0x00, 0x10, 0x01,                      /* header */
    5, 0x24, 0x01, 0x00, 0x01,                      /* call management */
    4, 0x24, 0x02, 0x02,                            /* ACM: line coding + control line state */
    5, 0x24, 0x06, 0x00, 0x01,                      /* union */
    7, 5, 0x83, 3, 8, 0, 0xFF,                      /* notification (interrupt IN) */
    9, 4, 1, 0, 2, 0x0A, 0, 0, 0,                   /* data interface */
    7, 5, 0x02, 2, 64, 0, 0,
    7, 5, 0x81, 2, 64, 0, 0 };
static const char *const strings[] = { 0, "Thermalcam", "Thermal Camera Stream", "THERMCAM0001" };

static uint8_t ctl_buf[68], line_coding[7] = { 0x00, 0xC2, 0x01, 0x00, 0, 0, 8 };   /* 115200 8N1 */
static const uint8_t *ctl_ptr;
static int ctl_left, pending_addr, configured, expect_line_coding, streaming;
static const uint8_t *tx_ptr;
static uint32_t tx_left;
static int tx_active, tx_zlp;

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

static void configure_eps(void)
{
    PMA(1 * 8 + 0) = tx_addr[1]; PMA(1 * 8 + 2) = 0;
    PMA(2 * 8 + 4) = rx_addr[2]; PMA(2 * 8 + 6) = 0x8400;
    PMA(3 * 8 + 0) = tx_addr[3]; PMA(3 * 8 + 2) = 0;
    EPR(1) = 0x0001; EPR(2) = 0x0002; EPR(3) = 0x0603;            /* bulk 1, bulk 2, interrupt 3 */
    clr_dtog(1); clr_dtog(2); clr_dtog(3);
    set_tx(1, ST_NAK); set_rx(2, ST_VALID); set_tx(3, ST_NAK);
    tx_active = 0;
}

static void on_setup(void)
{
    uint8_t s[8];
    pma_rd(rx_addr[0], s, 8);
    clr_ctr_rx(0);
    int rt = s[0], rq = s[1], wval = s[2] | s[3] << 8, widx = s[4] | s[5] << 8, wlen = s[6] | s[7] << 8;
    expect_line_coding = 0;
    cdc_setups++;

    if (rt == 0x80 && rq == 6) {
        int type = wval >> 8, i = wval & 0xFF;
        if (type == 1) ctl_send(dev_desc, 18, wlen);
        else if (type == 2) ctl_send(cfg_desc, 67, wlen);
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
    else if (rt == 0x02 && rq == 1) {
        int ep = widx & 0x7F;
        if (ep == 1) { clr_dtog(1); set_tx(1, ST_NAK); tx_active = 0; }
        if (ep == 2) { clr_dtog(2); set_rx(2, ST_VALID); }
        ctl_zlp();
    } else if (rt == 0x01 && rq == 11) ctl_zlp();
    else if (rt == 0x21 && rq == 0x20) { expect_line_coding = 1; cdc_linecoding++; }             /* SET_LINE_CODING: data follows */
    else if (rt == 0xA1 && rq == 0x21) ctl_send(line_coding, 7, wlen);           /* GET_LINE_CODING */
    else if (rt == 0x21 && rq == 0x22) { cdc_dtr = wval & 1; if (!(wval & 1)) streaming = 0; ctl_zlp(); }  /* SET_CONTROL_LINE_STATE */
    else if (rt == 0x21) ctl_zlp();
    else ctl_stall();
    set_rx(0, ST_VALID);
}

static void on_reset(void)
{
    BTABLE = 0;
    PMA(0) = tx_addr[0]; PMA(2) = 0; PMA(4) = rx_addr[0]; PMA(6) = 0x8400;
    EPR(0) = 0x0200;
    set_rx(0, ST_VALID); set_tx(0, ST_NAK);
    EPR(1) = 0; EPR(2) = 0; EPR(3) = 0;
    DADDR = 0x80;
    configured = 0; pending_addr = 0; streaming = 0; tx_active = 0;
}

static void tx_next(void)
{
    if (!tx_left) {
        if (tx_zlp) { tx_zlp = 0; ep_send(1, 0, 0); return; }
        tx_active = 0; cdc_frames++; return;
    }
    int n = tx_left > 64 ? 64 : (int)tx_left;
    ep_send(1, tx_ptr, n);
    tx_ptr += n; tx_left -= (uint32_t)n;
    if (!tx_left && n == 64) tx_zlp = 1;           /* terminate transfers that end on a full packet */
}

void usb_cdc_send(const uint8_t *d, uint32_t n)
{
    if (!configured || tx_active) return;
    tx_ptr = d; tx_left = n; tx_active = 1; tx_zlp = 0;
    tx_next();
}

void usb_cdc_poll(void)
{
    for (int guard = 0; guard < 16; guard++) {
        uint32_t ist = ISTR;
        if (ist & 0x0400) { ISTR = ~0x0400u & 0xFFFF; on_reset(); continue; }
        if (ist & 0x7800) ISTR = ~(ist & 0x7800u) & 0xFFFF;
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
                    if (expect_line_coding) {
                        int n = rx_count(0); if (n > 7) n = 7;
                        pma_rd(rx_addr[0], line_coding, n);
                        expect_line_coding = 0;
                        clr_ctr_rx(0); ctl_zlp();
                    } else clr_ctr_rx(0);
                    set_rx(0, ST_VALID);
                }
            }
        } else if (ep == 1) { if (r & EP_CTR_TX) { clr_ctr_tx(1); tx_next(); } }
        else if (ep == 2) {
            if (r & EP_CTR_RX) {
                uint8_t b[64]; int n = rx_count(2);
                pma_rd(rx_addr[2], b, n);
                clr_ctr_rx(2);
                for (int i = 0; i < n; i++) { if (b[i] == 'S') { streaming = 1; cdc_starts++; } if (b[i] == 'P') streaming = 0; }
                set_rx(2, ST_VALID);
            }
        } else if (ep == 3) { clr_ctr_tx(3); }
        else EPR(ep) = 0;
    }
}

int usb_cdc_configured(void) { return configured; }
int usb_cdc_streaming(void) { return configured && streaming; }
int usb_cdc_busy(void) { return tx_active; }

void usb_cdc_start(void)
{
    cdc_setups = cdc_linecoding = cdc_dtr = cdc_starts = cdc_frames = 0;
    RCC->APB1ENR |= (1u << 23);
    GPIOA->BRR = 1u << 10; gpio_mode(GPIOA, 10, 0x3);
    CNTR = 1; delay_ms(1); CNTR = 0; ISTR = 0;
    on_reset();
    GPIOA->BSRR = 1u << 10;
}

void usb_cdc_stop(void)
{
    GPIOA->BRR = 1u << 10;
    CNTR = 3;
    RCC->APB1ENR &= ~(1u << 23);
    configured = 0; streaming = 0;
}
