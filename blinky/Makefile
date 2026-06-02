# Minimal bare-metal blinky for NUCLEO-H753ZI (STM32H753ZI, Cortex-M7).
#
#   make          build blinky.elf / .bin / .hex and print size
#   make flash     build + download to the board over USB (on-board ST-LINK)
#   make clean     remove build artifacts

CROSS   ?= arm-none-eabi-
CC       = $(CROSS)gcc
OBJCOPY  = $(CROSS)objcopy
SIZE     = $(CROSS)size

TARGET   = blinky
LDSCRIPT = stm32h753zi.ld

# STM32H753ZI: Cortex-M7 with double-precision FPU, hard-float ABI.
MCU      = -mcpu=cortex-m7 -mthumb -mfpu=fpv5-d16 -mfloat-abi=hard

CFLAGS   = $(MCU) -std=c11 -Wall -Wextra -O2 -ffreestanding \
           -ffunction-sections -fdata-sections
# -nostartfiles: we supply our own vector table + Reset_Handler, but keep libc
# /libgcc available (the compiler may lower the data/bss loops to memcpy/memset).
LDFLAGS  = $(MCU) -T $(LDSCRIPT) -nostartfiles -Wl,--gc-sections \
           -Wl,-Map=$(TARGET).map

SRCS = startup.c main.c
OBJS = $(SRCS:.c=.o)

all: $(TARGET).bin $(TARGET).hex size

%.o: %.c
	$(CC) $(CFLAGS) -c $< -o $@

$(TARGET).elf: $(OBJS) $(LDSCRIPT)
	$(CC) $(LDFLAGS) $(OBJS) -o $@

$(TARGET).bin: $(TARGET).elf
	$(OBJCOPY) -O binary $< $@

$(TARGET).hex: $(TARGET).elf
	$(OBJCOPY) -O ihex $< $@

size: $(TARGET).elf
	$(SIZE) $<

flash: $(TARGET).bin
	./flash.sh $(TARGET).bin

clean:
	rm -f $(OBJS) $(TARGET).elf $(TARGET).bin $(TARGET).hex $(TARGET).map

.PHONY: all size flash clean
