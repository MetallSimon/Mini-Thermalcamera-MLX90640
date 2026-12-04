#pragma once
#include <stdint.h>
/* XT25F128B 16 MB SPI NOR flash on SPI1 (PA5 SCK, PA6 MISO, PA7 MOSI, PA4 CS) */
extern uint8_t g_blk[4096];              /* shared 4 KB block buffer (erase unit) */
void     sf_init(void);
uint32_t sf_id(void);                    /* JEDEC id, XT25F128B = 0x0B4018 */
void     sf_read(uint32_t addr, void *buf, uint32_t n);
void     sf_write_block(uint32_t addr, const uint8_t *data);   /* erase 4 KB at addr and program it */
