/* Minimal USB full-speed device for the GD32F103 USBD peripheral (STM32F103-compatible),
 * mass storage class, bulk-only transport. Polled, no interrupts.
 * EP0 control, EP1 IN bulk, EP2 OUT bulk. D+ pull-up switched by PA10. */
#include "usb_msc.h"
#include <stdint.h>
#include "regs.h"
#include "board.h"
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
#define EP_MASK   0x8F8Fu                   /* CTR_RX, SETUP, TYPE, KIND, CTR_TX, EA */
#define ST_STALL 1
#define ST_NAK   2
#define ST_VALID 3

#define DISK_SECTORS 32768u                 /* 16 MB / 512 */

volatile uint32_t usb_rd_kb, usb_wr_kb;

/* ---------- PMA helpers ---------- */
static const uint16_t tx_addr[3] = { 0x40, 0xC0, 0 }, rx_addr[3] = { 0x80, 0, 0x100 };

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
static void clr_dtog(int ep)    { uint32_t v = EPR(ep) & (EP_MASK | 0x4040u); EPR(ep) = v | EP_CTR_RX | EP_CTR_TX; }  /* writing 1 toggles -> 0 */
static int  rx_count(int ep)    { return (int)(PMA(ep * 8 + 6) & 0x3FF); }
static void ep_send(int ep, const uint8_t *d, int n) { pma_wr(tx_addr[ep], d, n); PMA(ep * 8 + 2) = (uint16_t)n; set_tx(ep, ST_VALID); }

/* ---------- descriptors ---------- */
static const uint8_t dev_desc[18] = { 18, 1, 0x00, 0x02, 0, 0, 0, 64, 0x09, 0x12, 0x01, 0x00, 0x00, 0x01, 1, 2, 3, 1 };
static const uint8_t cfg_desc[32] = {
    9, 2, 32, 0, 1, 1, 0, 0x80, 50,
    9, 4, 0, 0, 2, 0x08, 0x06, 0x50, 0,          /* mass storage, SCSI, bulk-only */
    7, 5, 0x81, 2, 64, 0, 0,
    7, 5, 0x02, 2, 64, 0, 0 };
static const char *const strings[] = { 0, "Thermalcam", "Thermal Camera Drive", "THERMCAM0001" };

static uint8_t ctl_buf[64];
static const uint8_t *ctl_ptr;
static int ctl_left, pending_addr, configured;

static void ctl_next(void)
{
    int n = ctl_left > 64 ? 64 : ctl_left;
    ep_send(0, ctl_ptr, n);
    ctl_ptr += n; ctl_left -= n;
    if (n < 64) ctl_left = -1;                   /* short packet ends the data stage */
}
static void ctl_send(const uint8_t *d, int n, int wlen)
{
    if (n > wlen) n = wlen;
    ctl_ptr = d; ctl_left = n;
    ctl_next();
}
static void ctl_zlp(void) { ctl_left = -1; PMA(2) = 0; set_tx(0, ST_VALID); }
static void ctl_stall(void) { set_tx(0, ST_STALL); }

/* ---------- mass storage state ---------- */
enum { MS_CBW, MS_DATA_IN, MS_DATA_OUT, MS_CSW, MS_WAIT_CLEAR };
static int ms_state;
static uint32_t ms_tag, ms_left, ms_residue, ms_addr;
static uint8_t ms_status, sense_key, sense_asc;
static uint8_t pkt[64];
static const uint8_t *small_ptr; static int small_len;

/* 4 KB write-back cache in g_blk */
static uint32_t c_blk = 0xFFFFFFFFu, c_time;
static int c_dirty;
static void cache_flush(void) { if (c_dirty) { sf_write_block(c_blk, g_blk); c_dirty = 0; } }
static void cache_load(uint32_t blk) { if (c_blk != blk) { cache_flush(); sf_read(blk, g_blk, 4096); c_blk = blk; } }

static void send_csw(void)
{
    uint8_t c[13] = { 'U', 'S', 'B', 'S' };
    c[4] = (uint8_t)ms_tag; c[5] = (uint8_t)(ms_tag >> 8); c[6] = (uint8_t)(ms_tag >> 16); c[7] = (uint8_t)(ms_tag >> 24);
    c[8] = (uint8_t)ms_residue; c[9] = (uint8_t)(ms_residue >> 8); c[10] = (uint8_t)(ms_residue >> 16); c[11] = (uint8_t)(ms_residue >> 24);
    c[12] = ms_status;
    ep_send(1, c, 13);
    ms_state = MS_CSW;
}

static void send_in_packet(void)
{
    int n = ms_left > 64 ? 64 : (int)ms_left;
    if (small_ptr) {                            /* fixed response */
        if (n > small_len) n = small_len;
        ep_send(1, small_ptr, n); small_ptr += n; small_len -= n;
        ms_left -= n; ms_residue -= n;
        if (!small_len) ms_left = 0;             /* short response: rest stays in residue */
        return;
    }
    if (c_dirty && (ms_addr & ~0xFFFu) == c_blk) { for (int i = 0; i < n; i++) pkt[i] = g_blk[(ms_addr & 0xFFF) + i]; }
    else sf_read(ms_addr, pkt, (uint32_t)n);
    ep_send(1, pkt, n);
    ms_addr += n; ms_left -= n; ms_residue -= n;
    if (!(ms_addr & 1023)) usb_rd_kb++;
}

static void fail(uint8_t key, uint8_t asc, int dir_in)
{
    sense_key = key; sense_asc = asc; ms_status = 1;
    if (ms_left) { ms_state = MS_WAIT_CLEAR; if (dir_in) set_tx(1, ST_STALL); else set_rx(2, ST_STALL); }
    else send_csw();
}

static void start_in(const uint8_t *d, int n)
{
    small_ptr = d; small_len = n;
    ms_state = MS_DATA_IN;
    if (!ms_left) { send_csw(); return; }
    send_in_packet();
}

static void handle_cbw(const uint8_t *b, int n)
{
    static uint8_t resp[36];
    if (n != 31 || b[0] != 'U' || b[1] != 'S' || b[2] != 'B' || b[3] != 'C') { set_rx(2, ST_VALID); return; }
    ms_tag = b[4] | b[5] << 8 | (uint32_t)b[6] << 16 | (uint32_t)b[7] << 24;
    ms_left = ms_residue = b[8] | b[9] << 8 | (uint32_t)b[10] << 16 | (uint32_t)b[11] << 24;
    int dir_in = b[12] & 0x80;
    const uint8_t *cb = b + 15;
    uint32_t lba = (uint32_t)cb[2] << 24 | (uint32_t)cb[3] << 16 | cb[4] << 8 | cb[5];
    uint32_t cnt = (uint32_t)(cb[7] << 8 | cb[8]);
    ms_status = 0; small_ptr = 0;

    switch (cb[0]) {
    case 0x00: case 0x1E: case 0x35: case 0x2F:      /* test unit ready, prevent removal, sync cache, verify */
        if (cb[0] == 0x35) cache_flush();
        send_csw(); break;
    case 0x1B:                                       /* start/stop (eject) */
        cache_flush(); send_csw(); break;
    case 0x03:                                       /* request sense */
        for (int i = 0; i < 18; i++) resp[i] = 0;
        resp[0] = 0x70; resp[2] = sense_key; resp[7] = 10; resp[12] = sense_asc;
        sense_key = sense_asc = 0;
        start_in(resp, 18); break;
    case 0x12: {                                     /* inquiry */
        static const uint8_t inq[36] = { 0, 0x80, 2, 2, 31, 0, 0, 0, 'T', 'H', 'E', 'R', 'M', 'C', 'A', 'M',
            'T', 'h', 'e', 'r', 'm', 'a', 'l', ' ', 'S', 't', 'o', 'r', 'a', 'g', 'e', ' ', '0', '.', '6', ' ' };
        start_in(inq, 36); break; }
    case 0x25: {                                     /* read capacity (10) */
        static const uint8_t cap[8] = { 0, 0, (DISK_SECTORS - 1) >> 8, (DISK_SECTORS - 1) & 0xFF, 0, 0, 2, 0 };
        start_in(cap, 8); break; }
    case 0x23: {                                     /* read format capacities */
        static const uint8_t fc[12] = { 0, 0, 0, 8, 0, 0, DISK_SECTORS >> 8, DISK_SECTORS & 0xFF, 2, 0, 2, 0 };
        start_in(fc, 12); break; }
    case 0x1A: { static const uint8_t ms6[4] = { 3, 0, 0, 0 }; start_in(ms6, 4); break; }
    case 0x5A: { static const uint8_t ms10[8] = { 0, 6, 0, 0, 0, 0, 0, 0 }; start_in(ms10, 8); break; }
    case 0x28:                                       /* read (10) */
        if (lba + cnt > DISK_SECTORS) { fail(5, 0x21, 1); break; }
        ms_addr = lba * 512u; ms_state = MS_DATA_IN;
        if (!ms_left) send_csw(); else send_in_packet();
        break;
    case 0x2A:                                       /* write (10) */
        if (lba + cnt > DISK_SECTORS) { fail(5, 0x21, 0); break; }
        ms_addr = lba * 512u; ms_state = MS_DATA_OUT;
        if (!ms_left) send_csw(); else set_rx(2, ST_VALID);
        break;
    default:
        fail(5, 0x20, dir_in);                        /* illegal request / invalid command */
    }
}

static void on_ep2_out(void)
{
    int n = rx_count(2);
    pma_rd(rx_addr[2], pkt, n);
    clr_ctr_rx(2);
    if (ms_state == MS_CBW) { handle_cbw(pkt, n); return; }
    if (ms_state == MS_DATA_OUT) {
        cache_load(ms_addr & ~0xFFFu);
        for (int i = 0; i < n; i++) g_blk[(ms_addr & 0xFFF) + i] = pkt[i];
        c_dirty = 1; c_time = g_ms;
        ms_addr += n; ms_left -= n; ms_residue -= n;
        if (!(ms_addr & 1023)) usb_wr_kb++;
        if (!ms_left) send_csw(); else set_rx(2, ST_VALID);
        return;
    }
    set_rx(2, ST_VALID);
}

static void on_ep1_in(void)
{
    clr_ctr_tx(1);
    if (ms_state == MS_DATA_IN) { if (ms_left) send_in_packet(); else send_csw(); }
    else if (ms_state == MS_CSW) { ms_state = MS_CBW; set_rx(2, ST_VALID); }
}

/* ---------- control endpoint ---------- */
static void configure_eps(void)
{
    PMA(1 * 8 + 0) = tx_addr[1]; PMA(1 * 8 + 2) = 0;
    PMA(2 * 8 + 4) = rx_addr[2]; PMA(2 * 8 + 6) = 0x8400;          /* 64-byte buffer */
    EPR(1) = 0x0001; EPR(2) = 0x0002;                               /* bulk, address 1 / 2 */
    clr_dtog(1); clr_dtog(2);
    set_tx(1, ST_NAK); set_rx(2, ST_VALID);
    ms_state = MS_CBW;
}

static void on_setup(void)
{
    uint8_t s[8];
    pma_rd(rx_addr[0], s, 8);
    clr_ctr_rx(0);
    int rt = s[0], rq = s[1], wval = s[2] | s[3] << 8, widx = s[4] | s[5] << 8, wlen = s[6] | s[7] << 8;

    if (rt == 0x80 && rq == 6) {                                    /* GET_DESCRIPTOR */
        int type = wval >> 8, i = wval & 0xFF;
        if (type == 1) ctl_send(dev_desc, 18, wlen);
        else if (type == 2) ctl_send(cfg_desc, 32, wlen);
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
    else if (rt == 0x02 && rq == 1) {                               /* CLEAR_FEATURE(ENDPOINT_HALT) */
        int ep = widx & 0x7F;
        if (ep == 1) { clr_dtog(1); set_tx(1, ST_NAK); }
        if (ep == 2) { clr_dtog(2); set_rx(2, ST_VALID); }
        ctl_zlp();
        if (ms_state == MS_WAIT_CLEAR) send_csw();
    } else if (rt == 0x02 && rq == 3) {                             /* SET_FEATURE(ENDPOINT_HALT) */
        if ((widx & 0x7F) == 1) set_tx(1, ST_STALL);
        if ((widx & 0x7F) == 2) set_rx(2, ST_STALL);
        ctl_zlp();
    } else if (rt == 0x01 && rq == 11) ctl_zlp();                   /* SET_INTERFACE */
    else if (rt == 0xA1 && rq == 0xFE) { ctl_buf[0] = 0; ctl_send(ctl_buf, 1, wlen); }   /* GET_MAX_LUN */
    else if (rt == 0x21 && rq == 0xFF) { ms_state = MS_CBW; set_rx(2, ST_VALID); ctl_zlp(); } /* BOT reset */
    else ctl_stall();
    set_rx(0, ST_VALID);
}

static void on_reset(void)
{
    BTABLE = 0;
    PMA(0) = tx_addr[0]; PMA(2) = 0; PMA(4) = rx_addr[0]; PMA(6) = 0x8400;
    EPR(0) = 0x0200;                                                /* control, address 0 */
    set_rx(0, ST_VALID); set_tx(0, ST_NAK);
    EPR(1) = 0; EPR(2) = 0;
    DADDR = 0x80;
    configured = 0; pending_addr = 0; ms_state = MS_CBW;
}

void usb_msc_poll(void)
{
    for (int guard = 0; guard < 16; guard++) {
        uint32_t ist = ISTR;
        if (ist & 0x0400) { ISTR = ~0x0400u & 0xFFFF; on_reset(); continue; }
        if (ist & 0x0800) ISTR = ~0x0800u & 0xFFFF;                    /* suspend: ignore */
        if (ist & 0x1000) ISTR = ~0x1000u & 0xFFFF;                    /* wakeup */
        if (ist & 0x2000) ISTR = ~0x2000u & 0xFFFF;                    /* error */
        if (ist & 0x4000) ISTR = ~0x4000u & 0xFFFF;                    /* PMA overrun */
        if (!(ist & 0x8000)) break;
        int ep = ist & 0x0F;
        uint32_t r = EPR(ep);
        if (ep == 0) {
            if (r & EP_CTR_TX) {
                clr_ctr_tx(0);
                if (pending_addr) { DADDR = 0x80u | (uint32_t)pending_addr; pending_addr = 0; }
                if (ctl_left > 0 || (ctl_left == 0 && ctl_ptr)) ctl_next();
                else ctl_ptr = 0;
            }
            if (r & EP_CTR_RX) {
                if (r & EP_SETUP) on_setup();
                else { clr_ctr_rx(0); set_rx(0, ST_VALID); }
            }
        } else if (ep == 1) { if (r & EP_CTR_TX) on_ep1_in(); }
        else if (ep == 2) { if (r & EP_CTR_RX) on_ep2_out(); }
        else { EPR(ep) = 0; }
    }
    if (c_dirty && ms_state == MS_CBW && g_ms - c_time > 300) cache_flush();   /* idle: write back */
}

int usb_configured(void) { return configured; }

void usb_msc_start(void)
{
    c_blk = 0xFFFFFFFFu; c_dirty = 0; usb_rd_kb = usb_wr_kb = 0;
    RCC->APB1ENR |= (1u << 23);                                     /* USB clock (48 MHz from PLL/2) */
    GPIOA->BRR = 1u << 10; gpio_mode(GPIOA, 10, 0x3);               /* D+ pull-up off */
    CNTR = 1;                                                       /* power on, reset held */
    delay_ms(1);
    CNTR = 0;
    ISTR = 0;
    on_reset();
    GPIOA->BSRR = 1u << 10;                                         /* connect */
}

void usb_msc_stop(void)
{
    cache_flush();
    GPIOA->BRR = 1u << 10;                                          /* disconnect */
    CNTR = 3;                                                       /* reset + power down */
    RCC->APB1ENR &= ~(1u << 23);
    c_blk = 0xFFFFFFFFu;
}
