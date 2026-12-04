# Thermalcam firmware - handover / status (2026-12-03)

Custom firmware for the cheap "Simple Handled Thermal Imager" (PCB: www.sz-plaza.com REV:0.0.3,
GD32F103C8T6 + MLX90640 + ST7789 320x240 + XT25F128B 16 MB SPI flash). Pin map and hardware
details: `docs/hardware.md`.

## Build / flash / restore
- Toolchain (Windows): Arm GNU Toolchain (arm-none-eabi), xPack OpenOCD, xPack Windows Build Tools (make).
- Debug probe: ST-LINK of an STM32F4 Discovery (CN3 jumpers removed, CN2 -> camera SWD header).
  OpenOCD config `tools/cam.cfg` (needs `set CPUTAPID 0` for the GD32).
- Build + flash: `tools\flash.bat` (= `make -f thermalcam.mk` + `make -f thermalcam.mk flash`).
  The makefile is called thermalcam.mk (a file named "Makefile" could not be written remotely).
- Original firmware: `backup/stock_fw_64k.bin`, restore with `tools\restore_stock.bat`.
- Last build: ~42 KB flash of 63 KB (last 1 KB page = settings), RAM ~16.5 KB of 20 KB static (+ stack).
  RAM is the tight resource.

## Source overview (src/)
| File | Purpose |
|---|---|
| startup.c, regs.h, gd32f103c8.ld | vector table, register defs, linker script (no vendor library) |
| board.c | 96 MHz clock from 8 MHz crystal (fallback 48 MHz HSI), SysTick ms, ADC, buttons, `g_idle_hook` |
| lcd.c/.h | ST7789 on bit-banged 8-bit 8080 bus (PB0-7), inline `lcd_pixel` |
| input.c | button events (wheel L/R with repeat, press, left short/long, right) |
| mlx.c | bit-banged I2C (SCL PA9, SDA PA15), frame polling |
| mlx_calc.c | port of the Melexis MLX90640 calculation (verified to 0.01 degC vs a Python reference) |
| thermal.c | row-based rendering (palettes, range, markers, labels), BMP writer |
| settings.c | settings in internal flash |
| spiflash.c, fat.c | SPI flash driver + own minimal FAT16 (4 KB clusters, root dir only) |
| gallery.c, menu.c, main.c | UI, modes |
| usb_msc.c | USB mass storage (drive) |
| usb_uvc.c | USB webcam (UVC 1.0, bulk, 160x120 YUY2 generated on the fly) |
| usb_cdc.c, viewer_html.c | USB serial stream + embedded PC viewer (viewer/viewer.htm, regenerate with tools/embed_viewer.py) |
| sr.c | super-resolution from hand-held micro movement |

The three USB modes are separate, polled drivers (no interrupts). Important lesson: during USB enumeration
nothing else may block for more than ~1-2 ms (SET_ADDRESS timing), so modes only do USB until configured,
and long tasks call `g_idle_hook` (I2C read, temperature calc, drawing) to keep USB serviced.

## Feature status
Working (tested on the camera):
- Live image ~7.8 half-frames/s (8 Hz), 4 palettes, auto/manual range, emissivity, hot/cold markers,
  freeze (left short), backlight off (left long), settings persistent
- Save BMP (right button), gallery with delete, format; ~107 pictures fit
- USB drive mode (Windows), VIEWER.HTM is put on the drive automatically
- USB webcam (UVC) - works in the Windows Camera app; a bit slow (sensor and USB share the CPU)
- Super-resolution (menu "Super-res"): 40 half-frames burst with live shift statistics, registration
  (integer search + Lucas-Kanade incl. offset), splatting onto 128x96 in strips, unsharp mask scaled by
  movement; result compare/save, raw burst kept as SR_nnnn.RAW. Simulated gain: RMSE 2.48 -> ~1.8 degC.

Open:
- USB serial stream (CDC): port now enumerates, but opening it in Edge fails ("Failed to open serial port").
  Next step: read the debug counters on the camera screen (Setup req / Line coding / DTR / Start cmd /
  Frames sent) after a failed open, and test with PowerShell System.IO.Ports.SerialPort to separate
  firmware vs. browser. Suspects: one of the CDC class requests during open (SET_LINE_CODING data stage,
  SET_CONTROL_LINE_STATE, CLEAR_FEATURE on the interrupt EP3). Firefox has no Web Serial.
- UVC speed: double-buffered bulk endpoint would help.
- Battery voltage calibration (PA0 ADC raw value on the info page vs. multimeter) -> battery indicator.
- Debug counters in UVC/CDC modes can be removed once everything is stable.
- .gitignore with build/

## Test approach used
Hardware-independent code (mlx_calc, fat, thermal rendering, gallery, menu layout, UVC frame generator,
super-resolution) was compiled on a PC with gcc and stubbed LCD/flash, using real sensor data dumped from
the camera (backup/mlx_eeprom.bin, backup/mlx_frames.bin) and synthetic scenes. USB could only be tested
on the hardware.
