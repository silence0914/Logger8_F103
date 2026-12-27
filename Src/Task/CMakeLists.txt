cmake_minimum_required(VERSION 3.22)

add_library(Task OBJECT
    Src/app_tasks.c
    Src/app_hal_callback.c
    Src/task_comm.c
    Src/task_display.c
    Src/task_monitor.c
    Src/task_sensor.c
    Src/task_storage.c
)
target_include_directories(Task PUBLIC Inc)
target_link_libraries(Task PUBLIC
    stm32cubemx
    Bsp
    Drv
    App
    Tool
)
