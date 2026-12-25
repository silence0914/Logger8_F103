cmake_minimum_required(VERSION 3.22)

# 板级支持层：引脚表、GPIO、I2C、毫秒时基、ADC、串口。
# Bsp 不依赖 Drv/App/Task；所有上层都通过它拿板级资源。
add_library(Bsp OBJECT
    Src/bsp_board.c
    Src/bsp_adc.c
    Src/bsp_gpio.c
    Src/bsp_i2c.c
    Src/bsp_time.c
    Src/bsp_uart.c
)
target_include_directories(Bsp PUBLIC Inc)
target_link_libraries(Bsp PUBLIC stm32cubemx)
