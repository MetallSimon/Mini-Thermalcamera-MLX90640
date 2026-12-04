/* MLX90640 on bit-banged I2C: SCL = PA9 (push-pull, like stock), SDA = PA15 (out / in with pull-up) */
#include "mlx.h"
#include "regs.h"
#include "board.h"

uint16_t mlx_buf[834];

static int i2c_half_us = 3;                         /* ~100 kHz while testing */

#define SCL_H() (GPIOA->BSRR = 1u << 9)
#define SCL_L() (GPIOA->BRR  = 1u << 9)
#define SDA_H() (GPIOA->BSRR = 1u << 15)
#define SDA_L() (GPIOA->BRR  = 1u << 15)
#define SDA_IN()  gpio_mode(GPIOA, 15, 0x8)         /* input, pull-up (ODR bit set) */
#define SDA_OUT() gpio_mode(GPIOA, 15, 0x3)
#define SDA_READ() ((GPIOA->IDR >> 15) & 1u)
static inline void hd(void) { delay_us(i2c_half_us); }

static void i2c_start(void) { SDA_H(); SDA_OUT(); SCL_H(); hd(); SDA_L(); hd(); SCL_L(); hd(); }
static void i2c_stop(void)  { SDA_L(); SDA_OUT(); hd(); SCL_H(); hd(); SDA_H(); hd(); }

static int i2c_tx(uint8_t b)                        /* returns 1 if ACK */
{
    for (int i = 0; i < 8; i++) {
        if (b & 0x80) SDA_H(); else SDA_L();
        b <<= 1;
        hd(); SCL_H(); hd(); SCL_L();
    }
    SDA_H(); SDA_IN(); hd();
    SCL_H(); hd();
    int ack = !SDA_READ();
    SCL_L();
    SDA_OUT();
    return ack;
}

static uint8_t i2c_rx(int ack)
{
    uint8_t b = 0;
    SDA_H(); SDA_IN();
    for (int i = 0; i < 8; i++) {
        hd(); SCL_H(); hd();
        b = (uint8_t)((b << 1) | SDA_READ());
        SCL_L();
    }
    if (ack) SDA_L(); else SDA_H();
    SDA_OUT();
    hd(); SCL_H(); hd(); SCL_L();
    SDA_H();
    return b;
}

void mlx_init(void)
{
    GPIOA->BSRR = (1u << 9) | (1u << 15);
    gpio_mode(GPIOA, 9, 0x3);
    gpio_mode(GPIOA, 15, 0x3);
    delay_ms(80);                                   /* sensor power-up time */
}

int mlx_read(uint16_t reg, uint16_t *buf, int n)
{
    i2c_start();
    if (!i2c_tx(MLX_ADDR << 1) || !i2c_tx(reg >> 8) || !i2c_tx(reg & 0xFF)) { i2c_stop(); return -1; }
    i2c_start();                                    /* repeated start */
    if (!i2c_tx((MLX_ADDR << 1) | 1)) { i2c_stop(); return -1; }
    for (int i = 0; i < n; i++) {
        uint8_t hi = i2c_rx(1);
        uint8_t lo = i2c_rx(i < n - 1);
        buf[i] = (uint16_t)((hi << 8) | lo);
        if (g_idle_hook && !(i & 7)) g_idle_hook();
    }
    i2c_stop();
    return 0;
}

int mlx_write(uint16_t reg, uint16_t val)
{
    i2c_start();
    int ok = i2c_tx(MLX_ADDR << 1) && i2c_tx(reg >> 8) && i2c_tx(reg & 0xFF) &&
             i2c_tx(val >> 8) && i2c_tx(val & 0xFF);
    i2c_stop();
    delay_ms(1);
    return ok ? 0 : -1;
}

int mlx_set_refresh(int code)
{
    uint16_t ctrl;
    if (mlx_read(0x800D, &ctrl, 1)) return -1;
    ctrl = (uint16_t)((ctrl & ~(7u << 7)) | ((code & 7u) << 7));
    return mlx_write(0x800D, ctrl);
}

int mlx_poll_frame(void)
{
    uint16_t status;
    if (mlx_read(0x8000, &status, 1)) return -1;
    if (!(status & 0x0008)) return 0;               /* no new data yet */
    uint16_t *f = mlx_buf;
    if (mlx_read(0x0400, f, 832)) return -1;
    if (mlx_write(0x8000, 0x0030)) return -1;       /* clear "new data", keep overwrite enabled */
    if (mlx_read(0x800D, &f[832], 1)) return -1;
    f[833] = status & 1;                            /* subpage */
    return 1;
}

int mlx_read_eeprom(void) { return mlx_read(0x2400, mlx_buf, 832); }
void mlx_i2c_speed(int half_period_us) { i2c_half_us = half_period_us; }
