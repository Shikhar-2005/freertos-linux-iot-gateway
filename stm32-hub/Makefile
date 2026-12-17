# Makefile for the STM32F429I-DISC1 hub firmware.
#
#   make            build build/lin-hub.elf/.bin/.hex
#   make flash      program the board over ST-LINK (STM32_Programmer_CLI)
#   make clean
#
# build.ps1 in this folder finds the compiler inside STM32CubeIDE and runs make for you.

TARGET  = lin-hub
BUILD   = build
PREFIX ?= arm-none-eabi-
CC      = $(PREFIX)gcc
AS      = $(PREFIX)gcc -x assembler-with-cpp
CP      = $(PREFIX)objcopy
SZ      = $(PREFIX)size
PROGRAMMER ?= STM32_Programmer_CLI

HAL = Drivers/STM32F4xx_HAL_Driver/Src
BSP = Drivers/BSP/STM32F429I-Discovery
CMP = Drivers/BSP/Components
RTOS = Middlewares/FreeRTOS

C_SOURCES = \
  $(wildcard Core/Src/*.c) \
  $(HAL)/stm32f4xx_hal.c $(HAL)/stm32f4xx_hal_cortex.c $(HAL)/stm32f4xx_hal_rcc.c $(HAL)/stm32f4xx_hal_rcc_ex.c \
  $(HAL)/stm32f4xx_hal_gpio.c $(HAL)/stm32f4xx_hal_dma.c $(HAL)/stm32f4xx_hal_dma2d.c $(HAL)/stm32f4xx_hal_ltdc.c \
  $(HAL)/stm32f4xx_hal_ltdc_ex.c $(HAL)/stm32f4xx_hal_sdram.c $(HAL)/stm32f4xx_ll_fmc.c $(HAL)/stm32f4xx_hal_spi.c \
  $(HAL)/stm32f4xx_hal_i2c.c $(HAL)/stm32f4xx_hal_i2c_ex.c $(HAL)/stm32f4xx_hal_uart.c $(HAL)/stm32f4xx_hal_pwr.c \
  $(HAL)/stm32f4xx_hal_pwr_ex.c $(HAL)/stm32f4xx_hal_flash.c $(HAL)/stm32f4xx_hal_flash_ex.c $(HAL)/stm32f4xx_hal_iwdg.c \
  $(HAL)/stm32f4xx_hal_tim.c $(HAL)/stm32f4xx_hal_tim_ex.c \
  $(BSP)/stm32f429i_discovery.c $(BSP)/stm32f429i_discovery_lcd.c $(BSP)/stm32f429i_discovery_sdram.c \
  $(BSP)/stm32f429i_discovery_gyroscope.c $(BSP)/stm32f429i_discovery_ts.c $(BSP)/stm32f429i_discovery_io.c \
  $(CMP)/ili9341/ili9341.c $(CMP)/l3gd20/l3gd20.c $(CMP)/i3g4250d/i3g4250d.c $(CMP)/stmpe811/stmpe811.c \
  $(RTOS)/tasks.c $(RTOS)/queue.c $(RTOS)/list.c $(RTOS)/timers.c $(RTOS)/event_groups.c $(RTOS)/stream_buffer.c \
  $(RTOS)/portable/GCC/ARM_CM4F/port.c $(RTOS)/portable/MemMang/heap_4.c
# Note: the fonts are #included by stm32f429i_discovery_lcd.c, so they are not listed here.

ASM_SOURCES = Core/Startup/startup_stm32f429zitx.s

MCU  = -mcpu=cortex-m4 -mthumb -mfpu=fpv4-sp-d16 -mfloat-abi=hard
DEFS = -DSTM32F429xx -DUSE_HAL_DRIVER -DUSE_STM32F429I_DISCO -DUSE_STM32F429I_DISCOVERY_REVD  # REVD: also accept the newer I3G4250D gyro
INCS = -ICore/Inc -I../protocol \
       -IDrivers/CMSIS/Include -IDrivers/CMSIS/Device/ST/STM32F4xx/Include \
       -IDrivers/STM32F4xx_HAL_Driver/Inc -I$(BSP) -IUtilities/Fonts \
       -I$(RTOS)/include -I$(RTOS)/portable/GCC/ARM_CM4F

OPT    ?= -Og -g3
CFLAGS  = $(MCU) $(DEFS) $(INCS) $(OPT) -std=gnu11 -Wall -fdata-sections -ffunction-sections -MMD -MP
ASFLAGS = $(MCU) $(OPT)
LDFLAGS = $(MCU) -TSTM32F429ZITX_FLASH.ld --specs=nano.specs --specs=nosys.specs \
          -Wl,-Map=$(BUILD)/$(TARGET).map,--cref -Wl,--gc-sections -Wl,--print-memory-usage -lm

OBJECTS  = $(addprefix $(BUILD)/,$(C_SOURCES:.c=.o))
OBJECTS += $(addprefix $(BUILD)/,$(ASM_SOURCES:.s=.o))

all: $(BUILD)/$(TARGET).elf $(BUILD)/$(TARGET).bin $(BUILD)/$(TARGET).hex

$(BUILD)/%.o: %.c
	@mkdir -p $(dir $@)
	@echo CC $<
	@$(CC) -c $(CFLAGS) $< -o $@

$(BUILD)/%.o: %.s
	@mkdir -p $(dir $@)
	@echo AS $<
	@$(AS) -c $(ASFLAGS) $< -o $@

$(BUILD)/$(TARGET).elf: $(OBJECTS)
	@echo LD $@
	@$(CC) $(OBJECTS) $(LDFLAGS) -o $@
	@$(SZ) $@

$(BUILD)/%.bin: $(BUILD)/%.elf
	@$(CP) -O binary $< $@

$(BUILD)/%.hex: $(BUILD)/%.elf
	@$(CP) -O ihex $< $@

flash: $(BUILD)/$(TARGET).elf
	$(PROGRAMMER) -c port=SWD mode=UR -w $< -v -rst

clean:
	rm -rf $(BUILD)

-include $(OBJECTS:.o=.d)

.PHONY: all flash clean
