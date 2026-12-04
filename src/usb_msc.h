#pragma once
#include <stdint.h>
/* USB mass storage (bulk-only, SCSI) exposing the 16 MB SPI flash as a 512-byte-sector disk */
void usb_msc_start(void);
void usb_msc_poll(void);          /* call continuously */
void usb_msc_stop(void);          /* flushes the write cache and disconnects */
extern volatile uint32_t usb_rd_kb, usb_wr_kb;
int  usb_configured(void);
