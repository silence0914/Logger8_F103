/*
 * bsp_adc.h —— ADC1 三通道扫描 + DMA 循环采集封装
 *
 * CubeMX 已经把 ADC1 配成 3 个规则通道、连续扫描、DMA1_Channel1 循环模式；
 * 这一层只负责：
 *   1. 启动前做 ADC 校准；
 *   2. 启动 DMA 循环转换；
 *   3. 给上层提供按 Rank 读取最新码值的只读接口。
 *
 * 注意：本模块不创建任务、不使用 FreeRTOS。ISR 不访问 raw 数组，
 * DMA 会持续把三个通道的结果写到 raw[]，读取时按 volatile 方式取值，
 * 避免编译器把旧值缓存到寄存器里。
 */

#ifndef LOGGER8_F103_BSP_ADC_H
#define LOGGER8_F103_BSP_ADC_H

#include <stdbool.h>
#include <stdint.h>

#include "bsp_board.h"
#include "stm32f1xx_hal.h"

typedef struct
{
    ADC_HandleTypeDef *hadc;                        /* CubeMX 生成的 ADC 句柄 */
    uint16_t raw[BOARD_ADC_CHANNEL_COUNT];          /* DMA 目标，顺序与 ADC Rank 一致 */
    bool started;                                   /* DMA 循环转换是否已启动 */
} BSP_Adc;

/*
 * 初始化并校准 ADC。
 * 返回值沿用 HAL 状态：HAL_OK 表示校准完成，可以调用 BSP_Adc_Start()。
 */
HAL_StatusTypeDef BSP_Adc_Init(BSP_Adc *self, ADC_HandleTypeDef *hadc);

/*
 * 启动 ADC 的 DMA 循环转换。
 * 成功后 raw[] 会持续更新，直到 ADC 停止或系统复位。
 */
HAL_StatusTypeDef BSP_Adc_Start(BSP_Adc *self);

/*
 * 读取指定 Rank 的最新 ADC 码值。
 * rank 越小越早采样：0=LDR、1=POT、2=NTC（见 bsp_board.h）。
 * 未启动或 rank 越界时返回 0，调用方应结合 App 自检结果判断数据有效性。
 */
uint16_t BSP_Adc_GetRaw(const BSP_Adc *self, uint8_t rank);

#endif /* LOGGER8_F103_BSP_ADC_H */
