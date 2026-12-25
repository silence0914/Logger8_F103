cmake_minimum_required(VERSION 3.22)

# 器件驱动层：OLED、MPU6050、W25Q64、按键、蜂鸣器、LED。
# Drv 只依赖 Bsp；不含任务、不调用 FreeRTOS。
add_library(Drv OBJECT
    Src/drv_oled.c
    Src/drv_mpu6050.c
    Src/drv_button.c
    Src/drv_buzzer.c
    Src/drv_led.c
    Src/drv_w25q64.c
)
target_include_directories(Drv PUBLIC Inc)
target_link_libraries(Drv PUBLIC stm32cubemx Bsp)
