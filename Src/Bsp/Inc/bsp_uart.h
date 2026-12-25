/*
 * bsp_uart.h —— USART1 阻塞发送 + 逐字节中断接收封装
 *
 * 设计约定：
 *   - TX 使用 HAL_UART_Transmit() 阻塞发送，超时由调用方给出；
 *   - RX 由 HAL_UART_Receive_IT() 逐字节接收，ISR 只做入环和行完成判断；
 *   - 128 B 环形缓冲只存原始字节，任务通过 BSP_Uart_Read() 取走；
 *   - 行完成回调钩子只负责“通知”（以后由 App 层给信号量），
 *     不在这里解析命令、不调用任何 FreeRTOS API；
 *   - 整个模块不创建任务、不使用 HAL_Delay()。
 */

#ifndef LOGGER8_F103_BSP_UART_H
#define LOGGER8_F103_BSP_UART_H

#include <stdint.h>

#include "stm32f1xx_hal.h"

#define BSP_UART_RX_RING_SIZE 128U

typedef struct BSP_Uart BSP_Uart;
typedef void (*BSP_Uart_LineCallback)(BSP_Uart *uart);

struct BSP_Uart
{
    UART_HandleTypeDef *huart;                 /* CubeMX 生成的串口句柄 */

    uint8_t rx_ring[BSP_UART_RX_RING_SIZE];   /* RX 原始字节环形缓冲 */
    volatile uint16_t rx_head;                 /* 写指针，仅在 ISR 中推进 */
    volatile uint16_t rx_tail;                 /* 读指针，由任务调用 Read 推进 */
    volatile uint32_t rx_drop_count;           /* 环形缓冲满导致的丢字节数 */
    volatile uint32_t rx_error_count;          /* 重挂接收失败/串口错误计数 */

    uint8_t rx_byte;                           /* HAL 逐字节接收的落点 */
    uint8_t last_was_cr;                       /* 用于把 CRLF 当成一次行结束 */
    BSP_Uart_LineCallback line_callback;       /* 行完成钩子，可为 NULL */
};

/*
 * 初始化环形缓冲并启动第一次逐字节接收中断。
 * 成功后由 HAL_UART_RxCpltCallback()（app_hal_callback.c）调用
 * BSP_Uart_OnRxCplt()，形成持续接收。
 */
HAL_StatusTypeDef BSP_Uart_Init(BSP_Uart *self, UART_HandleTypeDef *huart);

/* 阻塞发送一段数据；timeout_ms 传给 HAL 的发送超时。 */
HAL_StatusTypeDef BSP_Uart_Transmit(BSP_Uart *self, const uint8_t *data,
                                    uint16_t len, uint32_t timeout_ms);

/*
 * 任务上下文读取环形缓冲中的原始字节。
 * 返回实际读出的字节数；缓冲区为空时返回 0。
 * 只有一个 ISR 生产者（ISR）和一个任务消费者时不需要关中断。
 */
uint16_t BSP_Uart_Read(BSP_Uart *self, uint8_t *buf, uint16_t max_len);

/* 当前环形缓冲中尚未读走的字节数。 */
uint16_t BSP_Uart_Available(const BSP_Uart *self);

/* 丢字节/重挂接收失败的诊断计数，供调试命令使用。 */
uint32_t BSP_Uart_GetDropCount(const BSP_Uart *self);
uint32_t BSP_Uart_GetErrorCount(const BSP_Uart *self);

/* 设置行完成钩子；钩子在中断上下文调用，必须短小、不能阻塞。 */
void BSP_Uart_SetLineCallback(BSP_Uart *self, BSP_Uart_LineCallback callback);

/*
 * 由 HAL 回调调用的两个入口：
 *   OnRxCplt —— 收到 1 字节后入环、判断行结束、重新挂接收；
 *   OnError  —— 串口错误后重新挂接收，避免一直停在错误状态。
 */
void BSP_Uart_OnRxCplt(BSP_Uart *self);
void BSP_Uart_OnError(BSP_Uart *self);

#endif /* LOGGER8_F103_BSP_UART_H */
