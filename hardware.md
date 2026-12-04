# sz-plaza "Simple Handled Thermal Imager" REV:0.0.3 – hardware notes

Sources: register dump of the running stock firmware, button probing, multimeter,
and disassembly of the stock firmware (backup/stock_fw.dis). Items marked (?) are not confirmed yet.

## MCU / clocks
- GD32F103C8T6, Cortex-M3, 64 KB flash (upper 64 KB also readable, erased), 20 KB RAM
- Stock firmware: ~45 KB, GigaDevice SPL + GD USB MSC demo, read protection OFF
- HSE (8 MHz assumed) / 2 * 27 = **108 MHz** SYSCLK, APB1 /2, APB2 /1
- SWD only (JTAG disabled -> PA15, PB3, PB4 used as GPIO)
- Stock firmware is fully polled (no interrupts, no timers)

## Pin map (confirmed from disassembly unless marked)
### Display: ST7789(V) 240x320, **8-bit** 8080 parallel, bit-banged (pixel = 2 writes, high byte first)
| Pin | Function |
|---|---|
| PB0-PB7 | D0-D7 data bus |
| PA3 | CS (active low) |
| PA2 | RS / DC (low = command, high = data) |
| PC15 | WR (strobe low->high) |
| PC14 | RD (kept high) |
| PA8 | **Backlight**, high = on |
| - | no LCD reset pin found (probably RC reset on the module) |

Stock init sequence: 0x11, delay 120 ms, 0x13, 0x36=00, 0xB6=0A 82, 0xB0=00 E0, 0x3A=05 (RGB565),
0xB2=0C 0C 00 33 33, 0xB7=35, 0xBB=28, 0xC0=0C, 0xC2=01 FF, 0xC3=10, 0xC4=20, 0xC6=0F, 0xD0=A4 A1, 0xE0/0xE1 gamma ...

### MLX90640: bit-banged I2C
| Pin | Function |
|---|---|
| PA9 | SCL |
| PA15 | SDA (switched between output and input) |

### SPI flash XT25F128B (16 MB)
| Pin | Function |
|---|---|
| PA5 / PA6 / PA7 | SPI1 SCK / MISO / MOSI (108/8 = 13.5 MHz in stock fw) |
| PA4 | CS (active low) |

### Controls
| Control | Pin | Reading |
|---|---|---|
| Wheel turned RIGHT | PB15 | digital, HIGH when active (wheel sits on top of the case) |
| Wheel turned LEFT | PB8 | digital, HIGH when active |
| Wheel press | PB9 | digital, HIGH when active. Stock reads PB as input pull-down, mask 0x8300 |
| Left top button | PA1 (ADC ch1) | ~2053 (2k resistor + 10k pull-up). Stock: backlight on/off |
| Right top button | PA1 (ADC ch1) | ~0. Stock: take picture |
| nothing pressed | PA1 | ~4073 |
Thresholds: >3500 none, 1000-3000 left, <500 right (both -> reads as right).

### Power / USB / misc
| Pin | Function |
|---|---|
| PA0 (ADC ch0) | battery / supply voltage via divider (~3600-3790 counts) (?) - calibrate |
| PA11 / PA12 | USB D- / D+ |
| PA10 | USB D+ pull-up enable (set high after USB init = "connect") |
| PC13 | input pull-up, probably charger status (?) |
| PA13 / PA14 | SWD |

## Storage (stock)
- USB drive = FAT16, 512-byte sectors, 1 sector/cluster, 32768 sectors (16 MB)
- Pictures: 320x240 BMP, RGB565 (BI_BITFIELDS), 153666 bytes, names 00.BMP, 01.BMP ...
- Defect: directory entries stay at size 0 / no clusters allocated although data is written
  -> stock firmware's file close / FAT update fails.
