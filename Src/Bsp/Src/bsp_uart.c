/*
 * bsp_uart.c —— USART1 阻塞发送 + 逐字节中断接收实现
 */

#include "bsp_uart.h"

#include <stdbool.h>
#include <string.h>

HAL_StatusTypeDef BSP_Uart_Init(BSP_Uart *self, UART_HandleTypeDef *huart)
{
    if ((self == NULL) || (huart == NULL))
    {
        return HAL_ERROR;
    }

    (void)memset(self, 0, sizeof(*self));
    self->huart = huart;

    /* 只挂 1 字节接收，后续每收完 1 字节都在回调里重新挂。 */
    return HAL_UART_Receive_IT(self->huart, &self->rx_byte, 1U);
}

HAL_StatusTypeDef BSP_Uart_Transmit(BSP_Uart *self, const uint8_t *data,
                                    uint16_t len, uint32_t timeout_ms)
{
    if ((self == NULL) || (self->huart == NULL) || (data == NULL))
    {
        return HAL_ERROR;
    }
    if (len == 0U)
    {
        return HAL_OK;
    }

    /* HAL 底层只读发送缓冲区，这里保留 const 语义并转成 HAL 需要的指针。 */
    return HAL_UART_Transmit(self->huart, (uint8_t *)data, len, timeout_ms);
}

uint16_t BSP_Uart_Read(BSP_Uart *self, uint8_t *buf, uint16_t max_len)
{
    uint16_t count = 0U;
    uint16_t tail;

    if ((self == NULL) || (buf == NULL) || (max_len == 0U))
    {
        return 0U;
    }

    tail = self->rx_tail;
    while ((tail != self->rx_head) && (count < max_len))
    {
        buf[count] = self->rx_ring[tail];
        count++;

        tail++;
        if (tail >= (uint16_t)BSP_UART_RX_RING_SIZE)
        {
            tail = 0U;
        }
    }
    self->rx_tail = tail;

    return count;
}

uint16_t BSP_Uart_Available(const BSP_Uart *self)
{
    uint16_t used;

    if (self == NULL)
    {
        return 0U;
    }

    used = (uint16_t)(self->rx_head + (uint16_t)BSP_UART_RX_RING_SIZE -
                      self->rx_tail);
    if (used >= (uint16_t)BSP_UART_RX_RING_SIZE)
    {
        used = (uint16_t)(used - (uint16_t)BSP_UART_RX_RING_SIZE);
    }
    return used;
}

uint32_t BSP_Uart_GetDropCount(const BSP_Uart *self)
{
    return (self == NULL) ? 0U : self->rx_drop_count;
}

uint32_t BSP_Uart_GetErrorCount(const BSP_Uart *self)
{
    return (self == NULL) ? 0U : self->rx_error_count;
}

void BSP_Uart_SetLineCallback(BSP_Uart *self, BSP_Uart_LineCallback callback)
{
    if (self != NULL)
    {
        self->line_callback = callback;
    }
}

void BSP_Uart_OnRxCplt(BSP_Uart *self)
{
    uint8_t byte;
    uint16_t head;
    uint16_t next;
    bool line_done = false;

    if ((self == NULL) || (self->huart == NULL))
    {
        return;
    }

    byte = self->rx_byte;
    head = self->rx_head;
    next = (uint16_t)(head + 1U);
    if (next >= (uint16_t)BSP_UART_RX_RING_SIZE)
    {
        next = 0U;
    }

    if (next != self->rx_tail)
    {
        self->rx_ring[head] = byte;
        self->rx_head = next;
    }
    else
    {
        /* 环形缓冲满：丢弃最新字节，保留已有数据供任务处理。 */
        self->rx_drop_count++;
    }

    /*
     * 行结束判断：
     *   - '\r' 先触发一次；紧接着的 '\n' 不再重复触发（CRLF）；
     *   - 单独的 '\n' 也触发一次；
     *   - 其他字符清除 last_was_cr，下一次 CR/LF 正常触发。
     */
    if (byte == (uint8_t)'\r')
    {
        self->last_was_cr = 1U;
        line_done = true;
    }
    else if (byte == (uint8_t)'\n')
    {
        if (self->last_was_cr == 0U)
        {
            line_done = true;
        }
        self->last_was_cr = 0U;
    }
    else
    {
        self->last_was_cr = 0U;
    }

    /* 先重新挂接收，再通知上层，尽量缩短接收空窗。 */
    if (HAL_UART_Receive_IT(self->huart, &self->rx_byte, 1U) != HAL_OK)
    {
        self->rx_error_count++;
    }

    if (line_done && (self->line_callback != NULL))
    {
        self->line_callback(self);
    }
}

void BSP_Uart_OnError(BSP_Uart *self)
{
    if ((self == NULL) || (self->huart == NULL))
    {
        return;
    }

    /*
     * HAL 的错误回调之后重新挂 1 字节接收；如果 HAL 状态还没恢复，
     * 这里只记录失败，上层可以在调试命令里看到错误计数。
     */
    self->rx_error_count++;
    if (HAL_UART_Receive_IT(self->huart, &self->rx_byte, 1U) != HAL_OK)
    {
        self->rx_error_count++;
    }
}
