//
// Created by wangm on 2026/12/23.
//

#ifndef METER6_RTOS_F103_FTOS_TOOL_H
#define METER6_RTOS_F103_FTOS_TOOL_H

/**
 * float 转 str（不依赖 %f）
 * @param val 待转换的 float
 * @param str 输出缓冲区
 * @param buf_size 缓冲区大小
 * @param decimals 保留小数位数
 */
void FloatToStr(float val, char* str, int buf_size, int decimals);

#endif //METER6_RTOS_F103_FTOS_TOOL_H
