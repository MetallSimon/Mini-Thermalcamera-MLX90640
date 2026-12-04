# ThermalCam firmware

Custom firmware for the cheap handheld thermal camera with an MLX90640 32×24 sensor, a 320×240 ST7789 LCD, and a GD32F103C8T6 microcontroller (sz-plaza REV:0.0.3).

## Features

- Live thermal view with palettes (iron, rainbow, white, black), auto or manual range, hot/cold markers
- Settings menu, emissivity, frame rate
- Saving pictures as BMP, gallery view, delete
- 16 MB internal storage with FAT16 file system (USB drive mode)
- USB webcam mode (UVC, 160×120 YUY2)
- USB serial stream with a browser viewer (`VIEWER.HTM`, Chrome or Edge)
- Super-resolution mode for static scenes (hand-held, 40 frames combined to 128×96)
- Battery level and charging indicator

## Requirements

- Arm GNU Toolchain (`arm-none-eabi-gcc`)
- `make`
- OpenOCD (xPack build recommended)
- ST-LINK V2 or compatible SWD programmer (an STM32F4 Discovery works, with the CN3 jumpers removed)

On Windows, the easiest route is the xPack Windows Build Tools, which include `make`.

## Build

```
make -f thermalcam.mk
```

Output goes to `build/thermalcam.elf` and `build/thermalcam.bin`.

## Flash

Connect the programmer to the camera's SWD pads (see `docs/hardware.md` for the pin map), then run:

```
make -f thermalcam.mk flash
```

On Windows you can also run `tools/flash.bat`, which builds and flashes in one step.

The OpenOCD configuration is in `tools/cam.cfg`. It uses `set CPUTAPID 0`, which is required for this chip.

## Back up the stock firmware first

Before flashing, dump the original firmware so you can restore it later. The backup script is in `tools/`. Keep the backup file private: it is the vendor's firmware and should not be committed to this repository.

## Project layout

| Path | Contents |
|---|---|
| `src/` | Firmware source code |
| `viewer/viewer.htm` | Browser viewer for the USB serial stream |
| `tools/` | Flash, backup, restore, and debug scripts |
| `docs/` | Hardware notes and project status |
| `releases/` | Prebuilt `.bin` files |

## Notes

- `src/viewer_html.c` is generated from `viewer/viewer.htm`.
- The USB serial stream is untested

## License

Add your license here.
