/* Minimal register definitions for GD32F103 (register-compatible with STM32F103) */
#pragma once
#include <stdint.h>
#define REG(a) (*(volatile uint32_t *)(a))

typedef struct { volatile uint32_t CRL, CRH, IDR, ODR, BSRR, BRR, LCKR; } GPIO_t;
#define GPIOA ((GPIO_t *)0x40010800)
#define GPIOB ((GPIO_t *)0x40010C00)
#define GPIOC ((GPIO_t *)0x40011000)

typedef struct { volatile uint32_t CR, CFGR, CIR, APB2RSTR, APB1RSTR, AHBENR, APB2ENR, APB1ENR, BDCR, CSR; } RCC_t;
#define RCC ((RCC_t *)0x40021000)

typedef struct { volatile uint32_t EVCR, MAPR, EXTICR[4], MAPR2; } AFIO_t;
#define AFIO ((AFIO_t *)0x40010000)

#define FLASH_ACR REG(0x40022000)

typedef struct { volatile uint32_t SR, CR1, CR2, SMPR1, SMPR2, JOFR[4], HTR, LTR, SQR1, SQR2, SQR3, JSQR, JDR[4], DR; } ADC_t;
#define ADC1 ((ADC_t *)0x40012400)

typedef struct { volatile uint32_t CTRL, LOAD, VAL, CALIB; } SysTick_t;
#define SYSTICK ((SysTick_t *)0xE000E010)

/* set the 4-bit mode/config nibble of one pin (mode: 0x3 = out PP 50MHz, 0x8 = in pull, 0x4 = in float, 0x0 = analog) */
static inline void gpio_mode(GPIO_t *g, int pin, uint32_t mode)
{
    volatile uint32_t *cr = pin < 8 ? &g->CRL : &g->CRH;
    int sh = (pin & 7) * 4;
    *cr = (*cr & ~(0xFu << sh)) | (mode << sh);
}
