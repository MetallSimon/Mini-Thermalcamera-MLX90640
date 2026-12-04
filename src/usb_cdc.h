#pragma once
#include <stdint.h>
/* USB CDC-ACM (virtual serial port) for live streaming. Host sends 'S' to start, 'P' to pause. */
void usb_cdc_start(void);
void usb_cdc_poll(void);
void usb_cdc_stop(void);
int  usb_cdc_configured(void);
int  usb_cdc_streaming(void);            /* host has sent 'S' */
int  usb_cdc_busy(void);                 /* a transfer is still in progress */
void usb_cdc_send(const uint8_t *d, uint32_t n);   /* data must stay valid until !busy */
extern volatile uint32_t cdc_setups, cdc_linecoding, cdc_dtr, cdc_starts, cdc_frames;   /* debug counters */
