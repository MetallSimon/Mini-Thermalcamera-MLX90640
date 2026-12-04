#pragma once
#include <stdint.h>
#define MLX_ADDR 0x33

/* One shared buffer: holds the EEPROM (832 words) at start-up, afterwards the latest frame
 * (768 pixels + 64 aux + control register + subpage number = 834 words) */
extern uint16_t mlx_buf[834];

void mlx_init(void);
int  mlx_read(uint16_t reg, uint16_t *buf, int n);   /* 0 = ok, <0 = no ACK */
int  mlx_write(uint16_t reg, uint16_t val);
int  mlx_set_refresh(int code);                      /* 0=0.5Hz 1=1 2=2 3=4 4=8 5=16 6=32 7=64 Hz */
int  mlx_read_eeprom(void);                          /* into mlx_buf */
int  mlx_poll_frame(void);                           /* -1 error, 0 nothing new, 1 = new frame in mlx_buf */
void mlx_i2c_speed(int half_period_us);
