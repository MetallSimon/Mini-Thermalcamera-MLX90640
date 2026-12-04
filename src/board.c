/* Clock, delays, ADC and buttons */
#include "board.h"
#include "regs.h"

uint32_t g_sysclk = 8000000;
volatile uint32_t g_ms;
void (*g_idle_hook)(void);

void SysTick_Handler(void) { g_ms++; }

int g_hse_ok;

void clock_init(void)
{
    /* Try the external crystal (8 MHz assumed, as used by the stock firmware):
     * HSE/2 * 24 = 96 MHz, USB = 96/2 = 48 MHz, APB1 /2, APB2 /1, ADC /8 = 12 MHz.
     * Falls back to HSI/2 * 12 = 48 MHz if the crystal does not start. */
    RCC->CR |= (1u << 16);                                   /* HSE on */
    for (volatile int i = 0; i < 200000 && !(RCC->CR & (1u << 17)); i++) {}
    g_hse_ok = (RCC->CR >> 17) & 1u;
    FLASH_ACR = 0x12;                                        /* 2 wait states + prefetch */
    if (g_hse_ok) {
        RCC->CFGR = (1u << 16) | (1u << 17)                  /* PLL source HSE/2 */
                  | (7u << 18) | (1u << 27)                  /* GD32 PLLMF = 0b10111 -> x24 */
                  | (4u << 8) | (3u << 14) | (3u << 22);     /* APB1 /2, ADC /8, USB /2 */
        g_sysclk = 96000000;
    } else {
        RCC->CR &= ~(1u << 16);
        RCC->CFGR = (10u << 18) | (4u << 8) | (1u << 14);    /* HSI/2 x12, APB1 /2, ADC /4 */
        g_sysclk = 48000000;
    }
    RCC->CR |= (1u << 24);                                   /* PLL on */
    while (!(RCC->CR & (1u << 25))) {}
    RCC->CFGR |= 2u;                                         /* switch to PLL */
    while (((RCC->CFGR >> 2) & 3u) != 2u) {}

    SYSTICK->LOAD = g_sysclk / 1000 - 1;                     /* 1 ms tick interrupt */
    SYSTICK->VAL = 0;
    SYSTICK->CTRL = 7;

    /* GPIO clocks + AFIO; JTAG off / SWD on so PA15, PB3, PB4 are usable */
    RCC->APB2ENR |= (1u << 0) | (1u << 2) | (1u << 3) | (1u << 4);
    AFIO->MAPR = (AFIO->MAPR & ~(7u << 24)) | (2u << 24);
}

void delay_ms(uint32_t ms)
{
    uint32_t t0 = g_ms;
    while (g_ms - t0 < ms) {}
}

void delay_us(uint32_t us)
{
    volatile uint32_t n = us * (g_sysclk / 4000000);
    while (n--) {}
}

void adc_init(void)
{
    RCC->APB2ENR |= (1u << 9);                   /* ADC1 */
    gpio_mode(GPIOA, 0, 0x0);                    /* PA0, PA1 analog */
    gpio_mode(GPIOA, 1, 0x0);
    ADC1->SMPR2 = (7u << 0) | (7u << 3);         /* 239.5 cycles on ch0/ch1 */
    ADC1->CR2 = 1u;                              /* ADON */
    delay_ms(1);
    ADC1->CR2 |= (1u << 3);                      /* reset calibration */
    while (ADC1->CR2 & (1u << 3)) {}
    ADC1->CR2 |= (1u << 2);                      /* calibrate */
    while (ADC1->CR2 & (1u << 2)) {}
    ADC1->CR2 |= (7u << 17) | (1u << 20);        /* software trigger */
}

uint16_t adc_read(int ch)
{
    ADC1->SQR3 = (uint32_t)ch;
    ADC1->CR2 |= (1u << 22);                     /* SWSTART */
    while (!(ADC1->SR & (1u << 1))) {}
    return (uint16_t)ADC1->DR;
}

uint8_t buttons_read(void)
{
    uint8_t b = 0;
    uint16_t a = adc_read(1);
    if (a < 500) b |= BTN_RIGHT;
    else if (a > 1000 && a < 3000) b |= BTN_LEFT;

    /* wheel shares the LCD data bus: briefly make PB8/PB9/PB15 inputs with pull-down */
    uint32_t odr = GPIOB->ODR;
    GPIOB->BRR = (1u << 8) | (1u << 9) | (1u << 15);
    gpio_mode(GPIOB, 8, 0x8);
    gpio_mode(GPIOB, 9, 0x8);
    gpio_mode(GPIOB, 15, 0x8);
    delay_us(20);
    uint32_t idr = GPIOB->IDR;
    gpio_mode(GPIOB, 8, 0x3);
    gpio_mode(GPIOB, 9, 0x3);
    gpio_mode(GPIOB, 15, 0x3);
    GPIOB->ODR = odr;
    if (idr & (1u << 15)) b |= WHEEL_RIGHT;   /* PB15 */
    if (idr & (1u << 8))  b |= WHEEL_LEFT;    /* PB8 */
    if (idr & (1u << 9))  b |= WHEEL_PRESS;
    return b;
}

/* ---- battery ----
 * PA0 = battery via a resistor divider, ADC ch0 (the stock firmware uses this pin, too).
 * Divider ratio is a setting (calibrate with a multimeter); default 1.3 was derived from the stock thresholds.
 * PC13 = charger status, low while charging (input with pull-up). */
#include "settings.h"

void battery_init(void)
{
    GPIOC->BSRR = 1u << 13;                        /* pull-up */
    gpio_mode(GPIOC, 13, 0x8);
}

uint16_t battery_raw(void)
{
    uint32_t raw = 0;
    for (int i = 0; i < 16; i++) raw += adc_read(0);
    return (uint16_t)(raw / 16);
}

int battery_mv_from_raw(uint16_t raw) { return (int)((uint32_t)raw * 3300u / 4095u * g_set.bat_div / 1000u); }

int battery_read(int *mv, int *charging)
{
    int v = battery_mv_from_raw(battery_raw());
    if (mv) *mv = v;
    if (charging) *charging = !(GPIOC->IDR & (1u << 13));
    /* typical Li-ion discharge curve under light load: mV -> % */
    static const int16_t tab[][2] = { {3400, 0}, {3600, 5}, {3680, 10}, {3740, 20}, {3770, 30}, {3800, 40},
                                      {3840, 50}, {3880, 60}, {3930, 70}, {3990, 80}, {4060, 90}, {4150, 100} };
    if (v <= tab[0][0]) return 0;
    for (int i = 1; i < 12; i++)
        if (v < tab[i][0]) return tab[i - 1][1] + (v - tab[i - 1][0]) * (tab[i][1] - tab[i - 1][1]) / (tab[i][0] - tab[i - 1][0]);
    return 100;
}
