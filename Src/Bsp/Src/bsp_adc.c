/*
 * bsp_adc.c —— ADC1 三通道扫描 + DMA 循环采集实现
 */

#include "bsp_adc.h"

#include <string.h>

HAL_StatusTypeDef BSP_Adc_Init(BSP_Adc *self, ADC_HandleTypeDef *hadc)
{
    if ((self == NULL) || (hadc == NULL))
    {
        return HAL_ERROR;
    }

    /* 清掉上次残留状态；raw[] 等 DMA 启动后再写入。 */
    (void)memset(self, 0, sizeof(*self));
    self->hadc = hadc;

    /*
     * STM32F1 的 ADC 必须先校准再启动转换；CubeMX 只生成了初始化代码，
     * 校准动作由 BSP 在 App_Init() 里显式完成。
     */
    return HAL_ADCEx_Calibration_Start(hadc);
}

HAL_StatusTypeDef BSP_Adc_Start(BSP_Adc *self)
{
    HAL_StatusTypeDef status;

    if ((self == NULL) || (self->hadc == NULL))
    {
        return HAL_ERROR;
    }

    /*
     * hadc1 的 DMA 配置在 CubeMX 生成代码里已经完成：
     * 外设→内存、半字、内存递增、循环模式，长度 3。
     * HAL 的接口参数类型是 uint32_t*，但本工程按半字 DMA，
     * 所以把 uint16_t 缓冲区显式转换后传入。
     */
    status = HAL_ADC_Start_DMA(self->hadc,
                               (uint32_t *)(void *)self->raw,
                               (uint32_t)BOARD_ADC_CHANNEL_COUNT);
    self->started = (status == HAL_OK);
    return status;
}

uint16_t BSP_Adc_GetRaw(const BSP_Adc *self, uint8_t rank)
{
    const volatile uint16_t *raw;

    if ((self == NULL) || (self->started == false) ||
        (rank >= (uint8_t)BOARD_ADC_CHANNEL_COUNT))
    {
        return 0U;
    }

    /* 用 volatile 读取 DMA 目标，防止编译器把值缓存在寄存器里。 */
    raw = &self->raw[rank];
    return *raw;
}
