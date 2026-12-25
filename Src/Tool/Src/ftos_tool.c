//
// Created by wangm on 2026/12/23.
//

#include "../Inc/ftos_tool.h"

#include <stdio.h>
// ---------------------------------------- public ----------------------------------------

void FloatToStr(float val, char *str, int buf_size, int decimals)
{
    int pos = 0;
    int int_part;
    float frac_part;
    int i;

    /* 1. 处理符号 */
    if (val < 0.0f) {
        if (pos < buf_size - 1) str[pos++] = '-';
        val = -val;
    }

    /* 2. 分离整数和小数部分 */
    int_part   = (int)val;
    frac_part  = val - (float)int_part;

    /* 3. 整数部分转字符串（用 %d，不用 %f） */
    pos += snprintf(str + pos, buf_size - pos, "%d", int_part);

    /* 4. 小数部分 */
    if (decimals > 0) {
        if (pos < buf_size - 1) str[pos++] = '.';

        /* 逐位取出小数 */
        for (i = 0; i < decimals; i++) {
            frac_part *= 10.0f;
            int digit = (int)frac_part;
            frac_part -= (float)digit;

            if (pos < buf_size - 1) {
                str[pos++] = (char)('0' + digit);
            }
        }
    }

    str[pos] = '\0';
}
// ---------------------------------------- private ----------------------------------------
