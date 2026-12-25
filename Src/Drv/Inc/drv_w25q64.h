/*
 * drv_w25q64.h —— W25Q64 SPI NOR Flash 驱动
 *
 * 只做器件级命令：读 JEDEC ID、读数据、页编程、4 KB 扇区擦除、
 * 写使能、读状态、轮询忙状态。记录布局、扇区磨损、日志索引等
 * 业务逻辑不放在这一层。
 *
 * 约束：
 *   - 只使用 SPI + 普通 GPIO 片选，不建任务、不调用 FreeRTOS；
 *   - 忙等待使用 HAL_GetTick() 计超时，不使用 HAL_Delay()；
 *   - 片选极性/扇区大小/超时来自 bsp_board.h，不在驱动里写死引脚；
 *   - SPI 句柄和 CS 端口由 App_Init() 传入，驱动本身不 include CubeMX 句柄。
 */

#ifndef LOGGER8_F103_DRV_W25Q64_H
#define LOGGER8_F103_DRV_W25Q64_H

#include <stdint.h>

#include "stm32f1xx_hal.h"

typedef struct
{
    SPI_HandleTypeDef *hspi;   /* SPI1 句柄 */
    GPIO_TypeDef *cs_port;     /* 片选 GPIO 端口 */
    uint16_t cs_pin;           /* 片选 GPIO 引脚 */
} DRV_W25q64;

/* 绑定 SPI/片选并把片选置为无效（高电平）。 */
HAL_StatusTypeDef DRV_W25q64_Init(DRV_W25q64 *self, SPI_HandleTypeDef *hspi,
                                  GPIO_TypeDef *cs_port, uint16_t cs_pin);

/* 发送 0x9F，读回 24 位 JEDEC ID；正常 W25Q64 为 0xEF4017。 */
HAL_StatusTypeDef DRV_W25q64_ReadJedecId(DRV_W25q64 *self, uint32_t *jedec_id);

/* 从 24 位地址读 len 字节；自动分块，支持超过 64 KB 的读取。 */
HAL_StatusTypeDef DRV_W25q64_Read(DRV_W25q64 *self, uint32_t address,
                                  uint8_t *data, uint32_t len);

/*
 * 页编程（最多 256 字节），要求写入不跨页边界。
 * 函数内部会写使能、发送数据、等待编程完成；超时返回 HAL_TIMEOUT。
 */
HAL_StatusTypeDef DRV_W25q64_PageProgram(DRV_W25q64 *self, uint32_t address,
                                         const uint8_t *data, uint16_t len);

/* 擦除包含 address 的 4 KB 扇区；address 必须按 4 KB 对齐。 */
HAL_StatusTypeDef DRV_W25q64_SectorErase(DRV_W25q64 *self, uint32_t address);

/* 写使能命令 0x06。 */
HAL_StatusTypeDef DRV_W25q64_WriteEnable(DRV_W25q64 *self);

/* 读状态寄存器 1（0x05）；bit0=1 表示内部忙。 */
HAL_StatusTypeDef DRV_W25q64_ReadStatus(DRV_W25q64 *self, uint8_t *status);

/*
 * 轮询状态寄存器直到 BUSY 清零或超时。
 * timeout_ms 由调用方给出；本函数内部不调用 HAL_Delay()。
 */
HAL_StatusTypeDef DRV_W25q64_WaitNotBusy(DRV_W25q64 *self, uint32_t timeout_ms);

#endif /* LOGGER8_F103_DRV_W25Q64_H */
