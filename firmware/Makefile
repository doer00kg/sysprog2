##########################################################################################################################
# Based on the CubeMX project generator Makefile; extended for the layered structure
# (Platform / Devices / App) and stricter warnings for own code.
##########################################################################################################################

######################################
# target
######################################
TARGET = firmware

######################################
# ЛР4: модель виконання і параметри сценаріїв ОС
#   make                      - FreeRTOS (ЛР4)
#   make VARIANT=superloop    - super loop (ЛР3) на тому самому платформному шарі
#   make VARIANT=qpc          - активні об'єкти QP/C поверх того самого FreeRTOS (ЛР5)
#   make TICK_HZ=100          - частота тіку FreeRTOS (сценарій «вплив частоти тіку»)
#   make RTOS_HEAP=3000       - розмір heap ОС (сценарій «вичерпання heap»)
#   make STACK_CHECK=0        - без контролю переповнення стека
# Кожна комбінація збирається у свій каталог build/<варіант>, а результат копіюється в
# build/firmware.elf і build/firmware.hex - їх запускає Wokwi (wokwi.toml).
######################################
VARIANT ?= freertos
TICK_HZ ?= 1000
OPTS_TAG = $(if $(filter-out 1000,$(TICK_HZ)),_t$(TICK_HZ))$(if $(RTOS_HEAP),_h$(RTOS_HEAP))$(if $(filter 0,$(STACK_CHECK)),_nosc)

######################################
# building variables
######################################
# debug build?
DEBUG = 1
# optimization: -Os, because soft-float math and printf need flash space (32 KB)
OPT = -Os

#######################################
# paths
#######################################
OUT_DIR = build
BUILD_DIR = $(OUT_DIR)/$(VARIANT)$(OPTS_TAG)

######################################
# source
######################################
# Vendor / generated code
C_SOURCES =  \
Core/Src/main.c \
Core/Src/stm32c0xx_it.c \
Core/Src/stm32c0xx_hal_msp.c \
Core/Src/syscalls.c \
Core/Src/sysmem.c \
Drivers/STM32C0xx_HAL_Driver/Src/stm32c0xx_hal.c \
Drivers/STM32C0xx_HAL_Driver/Src/stm32c0xx_hal_cortex.c \
Drivers/STM32C0xx_HAL_Driver/Src/stm32c0xx_hal_rcc.c \
Drivers/STM32C0xx_HAL_Driver/Src/stm32c0xx_hal_flash.c \
Drivers/STM32C0xx_HAL_Driver/Src/stm32c0xx_hal_flash_ex.c \
Drivers/STM32C0xx_HAL_Driver/Src/stm32c0xx_hal_gpio.c \
Drivers/STM32C0xx_HAL_Driver/Src/stm32c0xx_hal_pwr.c \
Drivers/STM32C0xx_HAL_Driver/Src/stm32c0xx_hal_pwr_ex.c \
Drivers/STM32C0xx_HAL_Driver/Src/stm32c0xx_hal_exti.c \
Core/Src/system_stm32c0xx.c

# Own code: layers Platform -> Devices / App
OWN_PLATFORM_SOURCES = Platform/platform.c
OWN_PURE_SOURCES = \
Devices/mpu6050.c \
App/motion.c \
App/debounce.c \
App/fmt.c \
App/out.c \
App/metrics.c \
App/cmd.c \
App/traj.c \
App/app.c

ifeq ($(VARIANT),superloop)
OWN_PURE_SOURCES += App/app_loop.c
else ifeq ($(VARIANT),freertos)
OWN_PURE_SOURCES += App/app_rtos.c
RTOS_DIR = Middlewares/FreeRTOS
C_SOURCES += \
$(RTOS_DIR)/tasks.c \
$(RTOS_DIR)/queue.c \
$(RTOS_DIR)/list.c \
$(RTOS_DIR)/portable/GCC/ARM_CM0/port.c \
$(RTOS_DIR)/portable/GCC/ARM_CM0/portasm.c \
$(RTOS_DIR)/portable/MemMang/heap_1.c \
Rtos/rtos_port.c
else ifeq ($(VARIANT),qpc)
OWN_PURE_SOURCES += App/app_qp.c App/bsp.c
RTOS_DIR = Middlewares/FreeRTOS
QPC_DIR = Middlewares/qpc
C_SOURCES += \
$(RTOS_DIR)/tasks.c \
$(RTOS_DIR)/queue.c \
$(RTOS_DIR)/list.c \
$(RTOS_DIR)/portable/GCC/ARM_CM0/port.c \
$(RTOS_DIR)/portable/GCC/ARM_CM0/portasm.c \
Rtos/rtos_port.c \
$(QPC_DIR)/src/qf/qep_hsm.c \
$(QPC_DIR)/src/qf/qf_act.c \
$(QPC_DIR)/src/qf/qf_dyn.c \
$(QPC_DIR)/src/qf/qf_mem.c \
$(QPC_DIR)/src/qf/qf_qact.c \
$(QPC_DIR)/src/qf/qf_time.c \
$(QPC_DIR)/ports/freertos/qf_port.c
else
$(error VARIANT must be superloop, freertos or qpc)
endif

C_SOURCES += $(OWN_PLATFORM_SOURCES) $(OWN_PURE_SOURCES)

# ASM sources
ASM_SOURCES =  \
startup_stm32c031xx.s

#######################################
# binaries
#######################################
PREFIX = arm-none-eabi-
ifdef GCC_PATH
CC = $(GCC_PATH)/$(PREFIX)gcc
AS = $(GCC_PATH)/$(PREFIX)gcc -x assembler-with-cpp
CP = $(GCC_PATH)/$(PREFIX)objcopy
SZ = $(GCC_PATH)/$(PREFIX)size
else
CC = $(PREFIX)gcc
AS = $(PREFIX)gcc -x assembler-with-cpp
CP = $(PREFIX)objcopy
SZ = $(PREFIX)size
endif
HEX = $(CP) -O ihex
BIN = $(CP) -O binary -S

#######################################
# CFLAGS
#######################################
CPU=-mcpu=cortex-m0plus
MCU = $(CPU) -mthumb $(FPU) $(FLOAT-ABI)

AS_DEFS =

C_DEFS =  \
-DUSE_HAL_DRIVER \
-DSTM32C031xx

AS_INCLUDES =

# Vendor headers via -isystem: their warnings are suppressed on purpose (vendor code).
C_INCLUDES =  \
-ICore/Inc \
-isystem Drivers/STM32C0xx_HAL_Driver/Inc \
-isystem Drivers/STM32C0xx_HAL_Driver/Inc/Legacy \
-isystem Drivers/CMSIS/Device/ST/STM32C0xx/Include \
-isystem Drivers/CMSIS/Include \
-IPlatform \
-IDevices \
-IApp

ifneq ($(filter freertos qpc,$(VARIANT)),)
C_DEFS += -DAPP_RTOS -DTICK_HZ=$(TICK_HZ)
ifeq ($(VARIANT),qpc)
C_DEFS += -DAPP_QP
# Перевірки QP (Q_onError) лишаються там, де їх показують сценарії ЛР5: переповнення черги
# (qf_port) і вичерпання пулу (qf_dyn). В інших модулях QP вони вимкнені: без цього прошивка
# не вміщується в 32 КБ flash.
QP_UNSAFE_OBJECTS = $(addprefix $(BUILD_DIR)/,qep_hsm.o qf_act.o qf_mem.o qf_qact.o qf_time.o)
$(QP_UNSAFE_OBJECTS): CFLAGS += -DQ_UNSAFE
C_INCLUDES += -isystem $(QPC_DIR)/include -isystem $(QPC_DIR)/ports/freertos
endif
ifdef RTOS_HEAP
C_DEFS += -DRTOS_HEAP=$(RTOS_HEAP)
endif
ifdef STACK_CHECK
C_DEFS += -DSTACK_CHECK=$(STACK_CHECK)
endif
C_INCLUDES += -IRtos -isystem $(RTOS_DIR)/include -isystem $(RTOS_DIR)/portable/GCC/ARM_CM0
endif

ASFLAGS = $(MCU) $(AS_DEFS) $(AS_INCLUDES) $(OPT) -Wall -fdata-sections -ffunction-sections

CFLAGS += $(MCU) $(C_DEFS) $(C_INCLUDES) $(OPT) -Wall -fdata-sections -ffunction-sections

ifeq ($(DEBUG), 1)
CFLAGS += -g -gdwarf-2
endif

CFLAGS += -MMD -MP -MF"$(@:%.o=%.d)"

# ЛР3: статична оцінка стека - файл .su з розміром кадру кожної функції (поруч з .o)
CFLAGS += -fstack-usage

# Own code is built with -Wextra; Devices/ and App/ also with -Werror (no warnings allowed).
OWN_PURE_OBJECTS = $(addprefix $(BUILD_DIR)/,$(notdir $(OWN_PURE_SOURCES:.c=.o)))
OWN_PLATFORM_OBJECTS = $(addprefix $(BUILD_DIR)/,$(notdir $(OWN_PLATFORM_SOURCES:.c=.o)))
$(OWN_PURE_OBJECTS): CFLAGS += -Wextra -Werror -Wstack-usage=512
$(OWN_PLATFORM_OBJECTS): CFLAGS += -Wextra

#######################################
# LDFLAGS
#######################################
LDSCRIPT = STM32C031C6Tx_FLASH.ld
LIBS = -lc -lm -lnosys
LIBDIR =
LDFLAGS = $(MCU) -specs=nano.specs -T$(LDSCRIPT) $(LIBDIR) $(LIBS) -Wl,-Map=$(BUILD_DIR)/$(TARGET).map,--cref -Wl,--gc-sections -Wl,--print-memory-usage

#######################################
# ЛР3: версія збірки (git-хеш) у прошивці: firmware/build/version.c
#######################################
# -dirty лише за змін у firmware/: логи вимірювань у docs/ на прошивку не впливають
GIT_HASH := $(shell git -c safe.directory='*' describe --always --abbrev=7 2>/dev/null || echo unknown)$(shell git -c safe.directory='*' diff --quiet HEAD -- . 2>/dev/null || echo -dirty)
VERSION_SRC = $(BUILD_DIR)/version.c
OBJECTS_EXTRA = $(BUILD_DIR)/version.o

all: $(BUILD_DIR)/$(TARGET).elf $(BUILD_DIR)/$(TARGET).hex $(BUILD_DIR)/$(TARGET).bin
	@cp $(BUILD_DIR)/$(TARGET).hex $(OUT_DIR)/$(TARGET).hex
	@cp $(BUILD_DIR)/$(TARGET).elf $(OUT_DIR)/$(TARGET).elf
	@echo "Wokwi runs: $(VARIANT)$(OPTS_TAG)"

#######################################
# build the application
#######################################
OBJECTS = $(addprefix $(BUILD_DIR)/,$(notdir $(C_SOURCES:.c=.o)))
vpath %.c $(sort $(dir $(C_SOURCES)))
OBJECTS += $(addprefix $(BUILD_DIR)/,$(notdir $(ASM_SOURCES:.s=.o)))

# FreeRTOSConfig.h підключається з системного заголовка FreeRTOS.h, тому -MMD його не бачить:
# без явної залежності зміна конфігурації не перезбирає ядро.
ifneq ($(filter freertos qpc,$(VARIANT)),)
$(filter %.o,$(OBJECTS)): Rtos/FreeRTOSConfig.h Rtos/rtos_debug.h
$(BUILD_DIR)/tasks.o: Rtos/freertos_tasks_c_additions.h Rtos/rtos_debug.h
endif
vpath %.s $(sort $(dir $(ASM_SOURCES)))

$(BUILD_DIR)/%.o: %.c Makefile | $(BUILD_DIR)
	$(CC) -c $(CFLAGS) -Wa,-a,-ad,-alms=$(BUILD_DIR)/$(notdir $(<:.c=.lst)) $< -o $@

$(BUILD_DIR)/%.o: %.s Makefile | $(BUILD_DIR)
	$(AS) -c $(CFLAGS) $< -o $@

.PHONY: FORCE
$(VERSION_SRC): FORCE | $(BUILD_DIR)
	@echo 'const char g_fw_version[] = "$(GIT_HASH)";' > $@.tmp
	@cmp -s $@.tmp $@ || cp $@.tmp $@
	@rm -f $@.tmp

$(BUILD_DIR)/version.o: $(VERSION_SRC)
	$(CC) -c $(CFLAGS) $< -o $@

$(BUILD_DIR)/$(TARGET).elf: $(OBJECTS) $(OBJECTS_EXTRA) Makefile
	@$(CC) $(OBJECTS) $(OBJECTS_EXTRA) $(LDFLAGS) -o $@ > $(BUILD_DIR)/link.txt 2>&1; st=$$?; cat $(BUILD_DIR)/link.txt; exit $$st
	$(SZ) $@
	@cp $@ $(OUT_DIR)/$(TARGET).elf
	@echo "variant=$(VARIANT)$(OPTS_TAG)" > $(OUT_DIR)/variant.txt

$(BUILD_DIR)/%.hex: $(BUILD_DIR)/%.elf | $(BUILD_DIR)
	$(HEX) $< $@

$(BUILD_DIR)/%.bin: $(BUILD_DIR)/%.elf | $(BUILD_DIR)
	$(BIN) $< $@

$(BUILD_DIR):
	mkdir -p $@

#######################################
# clean up
#######################################
clean:
	-rm -fR $(OUT_DIR)

#######################################
# dependencies
#######################################
-include $(wildcard $(BUILD_DIR)/*.d)

# *** EOF ***
