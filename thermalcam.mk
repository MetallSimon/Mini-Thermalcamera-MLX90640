# Thermalcam firmware - build with:  make      flash with:  make flash
TARGET  = thermalcam
CC      = arm-none-eabi-gcc
OBJCOPY = arm-none-eabi-objcopy
SIZE    = arm-none-eabi-size

CFLAGS  = -mcpu=cortex-m3 -mthumb -Os -g -std=c11 -Wall -Wextra \
          -ffunction-sections -fdata-sections
LDFLAGS = -mcpu=cortex-m3 -mthumb -T gd32f103c8.ld -nostartfiles \
          -Wl,--gc-sections -Wl,-Map=build/$(TARGET).map \
          -specs=nano.specs -specs=nosys.specs

SRC = $(wildcard src/*.c)
OBJ = $(patsubst src/%.c,build/%.o,$(SRC))

all: build/$(TARGET).bin
	$(SIZE) build/$(TARGET).elf

build/%.o: src/%.c src/*.h
	@mkdir -p build
	$(CC) $(CFLAGS) -c $< -o $@

build/$(TARGET).elf: $(OBJ) gd32f103c8.ld
	$(CC) $(LDFLAGS) $(OBJ) -o $@

build/$(TARGET).bin: build/$(TARGET).elf
	$(OBJCOPY) -O binary $< $@

flash: build/$(TARGET).elf
	openocd -f tools/cam.cfg -c "program build/$(TARGET).elf verify reset exit"

clean:
	rm -rf build

.PHONY: all flash clean
