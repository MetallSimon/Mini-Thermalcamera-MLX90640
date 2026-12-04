#include "spiflash.h"
#include "regs.h"

typedef struct { volatile uint32_t CR1, CR2, SR, DR; } SPI_t;
#define SPI1 ((SPI_t *)0x40013000)
#define CS_L() (GPIOA->BRR = 1u << 4)
#define CS_H() (GPIOA->BSRR = 1u << 4)

uint8_t g_blk[4096];

static uint8_t xfer(uint8_t b)
{
    while (!(SPI1->SR & 2u)) {}          /* TXE */
    SPI1->DR = b;
    while (!(SPI1->SR & 1u)) {}          /* RXNE */
    return (uint8_t)SPI1->DR;
}

static void cmd_addr(uint8_t c, uint32_t a)
{
    xfer(c); xfer((uint8_t)(a >> 16)); xfer((uint8_t)(a >> 8)); xfer((uint8_t)a);
}

static void wait_ready(void)
{
    CS_L(); xfer(0x05);
    while (xfer(0xFF) & 1u) {}
    CS_H();
}

static void wren(void) { CS_L(); xfer(0x06); CS_H(); }

void sf_init(void)
{
    RCC->APB2ENR |= (1u << 12);                      /* SPI1 */
    CS_H();
    gpio_mode(GPIOA, 4, 0x3);
    gpio_mode(GPIOA, 5, 0xB);                        /* AF push-pull */
    gpio_mode(GPIOA, 6, 0x4);                        /* input */
    gpio_mode(GPIOA, 7, 0xB);
    SPI1->CR1 = (1u << 2) | (2u << 3) | (1u << 8) | (1u << 9);   /* master, fPCLK/8 = 12 MHz, SSM, SSI */
    SPI1->CR1 |= (1u << 6);                          /* enable */
    CS_L(); xfer(0xAB); CS_H();                      /* release from deep power-down, if any */
}

uint32_t sf_id(void)
{
    CS_L(); xfer(0x9F);
    uint32_t id = (uint32_t)xfer(0xFF) << 16; id |= (uint32_t)xfer(0xFF) << 8; id |= xfer(0xFF);
    CS_H();
    return id;
}

void sf_read(uint32_t addr, void *buf, uint32_t n)
{
    uint8_t *p = buf;
    CS_L(); cmd_addr(0x03, addr);
    while (n--) *p++ = xfer(0xFF);
    CS_H();
}

void sf_write_block(uint32_t addr, const uint8_t *data)
{
    addr &= ~0xFFFu;
    wren(); CS_L(); cmd_addr(0x20, addr); CS_H();    /* 4 KB sector erase */
    wait_ready();
    for (int page = 0; page < 16; page++) {
        const uint8_t *d = data + page * 256;
        int blank = 1;
        for (int i = 0; i < 256; i++) if (d[i] != 0xFF) { blank = 0; break; }
        if (blank) continue;                         /* erased already */
        wren(); CS_L(); cmd_addr(0x02, addr + page * 256);
        for (int i = 0; i < 256; i++) xfer(d[i]);
        CS_H();
        wait_ready();
    }
}
