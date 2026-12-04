# Пам'ять прошивки (збірка e92f085)

STM32C031C6: flash 32 КБ, RAM 12 КБ. Згенеровано tools/mem_report.sh.

## Заповнення регіонів (--print-memory-usage)
```
Memory region         Used Size  Region Size  %age Used
             RAM:        7144 B        12 KB     58.14%
           FLASH:       27468 B        32 KB     83.83%
```

## Секції (arm-none-eabi-size)
```
   text	   data	    bss	    dec	    hex	filename
  27064	    404	   6748	  34216	   85a8	firmware/build/firmware.elf

section               size        addr
.isr_vector            192   134217728
.text                24088   134217920
.rodata               2784   134242008
.data                  396   536870912
.bss                  5212   536871308
._user_heap_stack     1536   536876520
```

text + data лежать у flash; data + bss - у RAM. Стек і heap size показує лише як резерв (_user_heap_stack).

## Модулі (верхня оцінка до --gc-sections)
```
    680	      0	     24	    704	    2c0	firmware/build/stm32c0xx_hal_flash.o
    736	      0	      0	    736	    2e0	firmware/build/stm32c0xx_hal_gpio.o
    766	      0	      0	    766	    2fe	firmware/build/stm32c0xx_hal_exti.o
    820	      0	      0	    820	    334	firmware/build/stm32c0xx_hal_rcc_ex.o
    928	      0	      0	    928	    3a0	firmware/build/stm32c0xx_hal_flash_ex.o
   1370	      0	      0	   1370	    55a	firmware/build/stm32c0xx_hal_uart_ex.o
   1508	      0	      0	   1508	    5e4	firmware/build/stm32c0xx_hal_dma.o
   1680	      0	      0	   1680	    690	firmware/build/stm32c0xx_hal_rcc.o
   2034	      0	    405	   2439	    987	firmware/build/platform.o
   4122	      0	      0	   4122	   101a	firmware/build/stm32c0xx_hal_tim_ex.o
   4156	      0	      0	   4156	   103c	firmware/build/stm32c0xx_hal_adc.o
   8643	      0	      0	   8643	   21c3	firmware/build/stm32c0xx_hal_uart.o
   6263	    278	   4260	  10801	   2a31	firmware/build/app.o
  11344	      0	      0	  11344	   2c50	firmware/build/stm32c0xx_hal_tim.o
  11822	      0	      0	  11822	   2e2e	firmware/build/stm32c0xx_hal_i2c.o
```

## Найбільші символи (flash і RAM)
```
134236552 00000296 T fmt_vsnprintf
134238480 00000296 t task_log
134223760 00000316 T main
134228464 00000328 T HAL_I2C_IsDeviceReady
134225536 00000356 T HAL_RCC_ClockConfig
134226208 00000360 T HAL_GPIO_Init
134228944 00000380 T UART_SetConfig
134234808 00000488 T platform_init
134230756 00000556 T HAL_ADC_ConfigChannel
134220860 00000560 T __aeabi_fdiv
134238836 00000584 t task_imu
134221772 00000588 T __aeabi_fmul
134218932 00000588 T atanf
134229964 00000596 T HAL_ADC_Init
134224804 00000660 T HAL_RCC_OscConfig
134220032 00000828 T __aeabi_fadd
134240848 00000828 T app_init
134222360 00000860 T __aeabi_fsub
134239572 00001276 t task_cmd
536872508 00004006 b s_traj
```

## Змінні в RAM (b/B = .bss, d/D = .data)
```
536872408 00000026 b s_line
536871784 00000032 b s_eol_t
536872340 00000048 b s_jit
536871336 00000076 B hi2c1
536871664 00000076 b htim3
536870916 00000096 d impure_data
536871564 00000100 b hadc1
536871840 00000128 b s_rx
536871168 00000140 d s_task
536871412 00000144 B huart2
536871996 00000256 b s_line
536872508 00004006 b s_traj
```

## Статична оцінка стека (-fstack-usage), найбільші кадри
```
Drivers/STM32C0xx_HAL_Driver/Inc/stm32c0xx_hal_i2c.h:645:19:HAL_I2C_Mem_Read_IT	56	static
Drivers/STM32C0xx_HAL_Driver/Inc/stm32c0xx_hal_i2c.h:667:19:HAL_I2C_Mem_Write_DMA	56	static
Drivers/STM32C0xx_HAL_Driver/Inc/stm32c0xx_hal_i2c.h:669:19:HAL_I2C_Mem_Read_DMA	56	static
Drivers/STM32C0xx_HAL_Driver/Inc/stm32c0xx_hal_i2c.h:672:19:HAL_I2C_Master_Seq_Transmit_DMA	56	static
Drivers/STM32C0xx_HAL_Driver/Inc/stm32c0xx_hal_i2c.h:674:19:HAL_I2C_Master_Seq_Receive_DMA	56	static
Drivers/STM32C0xx_HAL_Driver/Inc/stm32c0xx_hal_i2c.h:600:6:HAL_I2C_MspInit	64	static
Drivers/STM32C0xx_HAL_Driver/Inc/stm32c0xx_hal_i2c.h:631:19:HAL_I2C_Mem_Read	64	static
Drivers/STM32C0xx_HAL_Driver/Inc/stm32c0xx_hal_tim.h:2300:19:HAL_TIM_OnePulse_ConfigChannel	64	static
Drivers/STM32C0xx_HAL_Driver/Inc/stm32c0xx_hal_tim_ex.h:219:19:HAL_TIMEx_HallSensor_Init	64	static
App/fmt.c:47:5:fmt_vsnprintf	72	static
App/app.c:146:5:app_init	96	static
App/app.c:315:12:task_imu	96	static
App/app.c:611:12:task_log	96	static
Platform/platform.c:549:5:platform_init	112	static
App/app.c:577:12:task_cmd	184	static
```

## Чи підтягнуто stdio / malloc
```
printf: немає
vfprintf: немає
_vfprintf_r: немає
malloc: немає
_malloc_r: немає
free: немає
_sbrk: є
```
