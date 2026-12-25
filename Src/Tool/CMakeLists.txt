cmake_minimum_required(VERSION 3.22)

# 工具层：只放与硬件无关的纯软件工具（浮点转字符串、CRC16 等）。
add_library(Tool OBJECT
    Src/ftos_tool.c
    Src/crc16.c
)
target_include_directories(Tool PUBLIC Inc)
