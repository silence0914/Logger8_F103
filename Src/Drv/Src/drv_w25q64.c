/*
 * drv_w25q64.c —— W25Q64 SPI NOR Flash 驱动实现
 */

#include "drv_w25q64.h"

#include <stdbool.h>

#include "bsp_board.h"

#define DRV_W25Q64_CMD_JEDEC_ID       0x9FU
#define DRV_W25Q64_CMD_WRITE_ENABLE   0x06U
#define DRV_W25Q64_CMD_READ_STATUS    0x05U
#define DRV_W25Q64_CMD_READ_DATA      0x03U
#define DRV_W25Q64_CMD_PAGE_PROGRAM   0x02U
#define DRV_W25Q64_CMD_SECTOR_ERASE   0x20U

#define DRV_W25Q64_STATUS_BUSY        0x01U
#define DRV_W25Q64_SPI_TIMEOUT_MS     100U
#define DRV_W25Q64_PROGRAM_TIMEOUT_MS 100U   /* W25Q64 页编程典型 <3 ms */

static uint32_t DRV_W25q64_CapacityBytes(void)
{
    return (uint32_t)BOARD_W25Q64_SECTOR_SIZE *
           (uint32_t)BOARD_W25Q64_SECTOR_COUNT;
}

static void DRV_W25q64_SetCs(DRV_W25q64 *self, bool active)
{
    GPIO_PinState state;

    if (active)
    {
        state = BOARD_W25Q64_CS_ACTIVE_STATE;
    }
    else
    {
        /* 板级常量给出选中电平，反向就是默认无效电平。 */
        state = (BOARD_W25Q64_CS_ACTIVE_STATE == GPIO_PIN_SET) ?
                GPIO_PIN_RESET : GPIO_PIN_SET;
    }

    HAL_GPIO_WritePin(self->cs_port, self->cs_pin, state);
}

/* 发送 1 字节命令 + 24 位地址；调用前片选已拉低。 */
static HAL_StatusTypeDef DRV_W25q64_SendCmdAddr(DRV_W25q64 *self,
                                                 uint8_t command,
                                                 uint32_t address)
{
    uint8_t header[4];

    header[0] = command;
    header[1] = (uint8_t)(address >> 16);
    header[2] = (uint8_t)(address >> 8);
    header[3] = (uint8_t)address;

    return HAL_SPI_Transmit(self->hspi, header, 4U, DRV_W25Q64_SPI_TIMEOUT_MS);
}

HAL_StatusTypeDef DRV_W25q64_Init(DRV_W25q64 *self, SPI_HandleTypeDef *hspi,
                                  GPIO_TypeDef *cs_port, uint16_t cs_pin)
{
    if ((self == NULL) || (hspi == NULL) || (cs_port == NULL) || (cs_pin == 0U))
    {
        return HAL_ERROR;
    }

    self->hspi = hspi;
    self->cs_port = cs_port;
    self->cs_pin = cs_pin;

    /* 先确保片选无效，避免上电后误选中 Flash。 */
    DRV_W25q64_SetCs(self, false);
    return HAL_OK;
}

HAL_StatusTypeDef DRV_W25q64_ReadJedecId(DRV_W25q64 *self, uint32_t *jedec_id)
{
    uint8_t command = DRV_W25Q64_CMD_JEDEC_ID;
    uint8_t id[3] = {0U, 0U, 0U};
    HAL_StatusTypeDef status;

    if ((self == NULL) || (jedec_id == NULL))
    {
        return HAL_ERROR;
    }

    DRV_W25q64_SetCs(self, true);
    status = HAL_SPI_Transmit(self->hspi, &command, 1U,
                              DRV_W25Q64_SPI_TIMEOUT_MS);
    if (status == HAL_OK)
    {
        status = HAL_SPI_Receive(self->hspi, id, 3U,
                                 DRV_W25Q64_SPI_TIMEOUT_MS);
    }
    DRV_W25q64_SetCs(self, false);

    if (status != HAL_OK)
    {
        return status;
    }

    *jedec_id = ((uint32_t)id[0] << 16) |
                ((uint32_t)id[1] << 8) |
                (uint32_t)id[2];
    return HAL_OK;
}

HAL_StatusTypeDef DRV_W25q64_Read(DRV_W25q64 *self, uint32_t address,
                                  uint8_t *data, uint32_t len)
{
    HAL_StatusTypeDef status;
    uint8_t *destination;
    uint32_t remaining;
    uint32_t capacity;

    if ((self == NULL) || (self->hspi == NULL))
    {
        return HAL_ERROR;
    }
    if (len == 0U)
    {
        return HAL_OK;
    }
    if (data == NULL)
    {
        return HAL_ERROR;
    }

    capacity = DRV_W25q64_CapacityBytes();
    if ((address >= capacity) || (len > (capacity - address)))
    {
        return HAL_ERROR;
    }

    DRV_W25q64_SetCs(self, true);
    status = DRV_W25q64_SendCmdAddr(self, DRV_W25Q64_CMD_READ_DATA, address);

    destination = data;
    remaining = len;
    while ((status == HAL_OK) && (remaining > 0U))
    {
        /* HAL 长度是 uint16_t，大块读取按 64 KB 分块。 */
        uint16_t chunk = (remaining > 0xFFFFU) ?
                         0xFFFFU : (uint16_t)remaining;
        status = HAL_SPI_Receive(self->hspi, destination, chunk,
                                 DRV_W25Q64_SPI_TIMEOUT_MS);
        destination += chunk;
        remaining -= (uint32_t)chunk;
    }
    DRV_W25q64_SetCs(self, false);

    return status;
}

HAL_StatusTypeDef DRV_W25q64_WriteEnable(DRV_W25q64 *self)
{
    uint8_t command = DRV_W25Q64_CMD_WRITE_ENABLE;
    HAL_StatusTypeDef status;

    if ((self == NULL) || (self->hspi == NULL))
    {
        return HAL_ERROR;
    }

    DRV_W25q64_SetCs(self, true);
    status = HAL_SPI_Transmit(self->hspi, &command, 1U,
                              DRV_W25Q64_SPI_TIMEOUT_MS);
    DRV_W25q64_SetCs(self, false);
    return status;
}

HAL_StatusTypeDef DRV_W25q64_ReadStatus(DRV_W25q64 *self, uint8_t *status_reg)
{
    uint8_t command = DRV_W25Q64_CMD_READ_STATUS;
    uint8_t value = 0U;
    HAL_StatusTypeDef status;

    if ((self == NULL) || (self->hspi == NULL) || (status_reg == NULL))
    {
        return HAL_ERROR;
    }

    DRV_W25q64_SetCs(self, true);
    status = HAL_SPI_Transmit(self->hspi, &command, 1U,
                              DRV_W25Q64_SPI_TIMEOUT_MS);
    if (status == HAL_OK)
    {
        status = HAL_SPI_Receive(self->hspi, &value, 1U,
                                 DRV_W25Q64_SPI_TIMEOUT_MS);
    }
    DRV_W25q64_SetCs(self, false);

    if (status == HAL_OK)
    {
        *status_reg = value;
    }
    return status;
}

HAL_StatusTypeDef DRV_W25q64_WaitNotBusy(DRV_W25q64 *self, uint32_t timeout_ms)
{
    uint32_t start_tick;

    if (self == NULL)
    {
        return HAL_ERROR;
    }

    start_tick = HAL_GetTick();
    for (;;)
    {
        uint8_t status_reg = 0U;
        HAL_StatusTypeDef status = DRV_W25q64_ReadStatus(self, &status_reg);

        if (status != HAL_OK)
        {
            return status;
        }
        if ((status_reg & DRV_W25Q64_STATUS_BUSY) == 0U)
        {
            return HAL_OK;
        }
        if ((HAL_GetTick() - start_tick) >= timeout_ms)
        {
            return HAL_TIMEOUT;
        }
    }
}

HAL_StatusTypeDef DRV_W25q64_PageProgram(DRV_W25q64 *self, uint32_t address,
                                         const uint8_t *data, uint16_t len)
{
    HAL_StatusTypeDef status;
    uint32_t capacity;

    if ((self == NULL) || (self->hspi == NULL) || (data == NULL) ||
        (len == 0U) || (len > (uint16_t)BOARD_W25Q64_PAGE_SIZE))
    {
        return HAL_ERROR;
    }

    /* 一次页编程不能跨 256 字节页边界，否则会回卷到本页开头。 */
    if (((address % BOARD_W25Q64_PAGE_SIZE) + (uint32_t)len) >
        BOARD_W25Q64_PAGE_SIZE)
    {
        return HAL_ERROR;
    }

    capacity = DRV_W25q64_CapacityBytes();
    if ((address >= capacity) || ((uint32_t)len > (capacity - address)))
    {
        return HAL_ERROR;
    }

    status = DRV_W25q64_WriteEnable(self);
    if (status != HAL_OK)
    {
        return status;
    }

    DRV_W25q64_SetCs(self, true);
    status = DRV_W25q64_SendCmdAddr(self, DRV_W25Q64_CMD_PAGE_PROGRAM, address);
    if (status == HAL_OK)
    {
        status = HAL_SPI_Transmit(self->hspi, data, len,
                                  DRV_W25Q64_SPI_TIMEOUT_MS);
    }
    DRV_W25q64_SetCs(self, false);

    if (status != HAL_OK)
    {
        return status;
    }
    return DRV_W25q64_WaitNotBusy(self, DRV_W25Q64_PROGRAM_TIMEOUT_MS);
}

HAL_StatusTypeDef DRV_W25q64_SectorErase(DRV_W25q64 *self, uint32_t address)
{
    HAL_StatusTypeDef status;
    uint32_t capacity;

    if ((self == NULL) || (self->hspi == NULL))
    {
        return HAL_ERROR;
    }

    capacity = DRV_W25q64_CapacityBytes();
    if ((address >= capacity) ||
        ((address % (uint32_t)BOARD_W25Q64_SECTOR_SIZE) != 0U))
    {
        return HAL_ERROR;
    }

    status = DRV_W25q64_WriteEnable(self);
    if (status != HAL_OK)
    {
        return status;
    }

    DRV_W25q64_SetCs(self, true);
    status = DRV_W25q64_SendCmdAddr(self, DRV_W25Q64_CMD_SECTOR_ERASE, address);
    DRV_W25q64_SetCs(self, false);

    if (status != HAL_OK)
    {
        return status;
    }
    return DRV_W25q64_WaitNotBusy(self, BOARD_W25Q64_ERASE_TIMEOUT_MS);
}
