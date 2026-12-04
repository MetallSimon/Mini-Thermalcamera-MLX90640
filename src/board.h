#pragma once
#include <stdint.h>
void     clock_init(void);   /* 96 MHz from crystal, fallback 48 MHz from HSI */
extern int g_hse_ok;
void     delay_ms(uint32_t ms);
void     delay_us(uint32_t us);
extern uint32_t g_sysclk;
extern volatile uint32_t g_ms;   /* milliseconds since start */
extern void (*g_idle_hook)(void);  /* called during long operations (e.g. to keep USB serviced) */

void     adc_init(void);
uint16_t adc_read(int ch);   /* ch0 = PA0 battery, ch1 = PA1 top buttons */

enum { BTN_NONE = 0, BTN_LEFT = 1, BTN_RIGHT = 2, WHEEL_RIGHT = 4, WHEEL_LEFT = 8, WHEEL_PRESS = 16 };
uint8_t  buttons_read(void); /* bitmask of the above */

void battery_init(void);
int  battery_read(int *mv, int *charging);   /* percent 0..100; mv = battery voltage (calibrated) */
uint16_t battery_raw(void);
int  battery_mv_from_raw(uint16_t raw);
