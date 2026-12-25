/*
 * app_hal_callback.c —— HAL 外设回调入口
 *
 * P3 先接入 USART1 的逐字节接收回调；
 * 行完成回调钩子由 BSP 提供，将来 TaskComm 创建后在这里给信号量。
 * 回调在中断上下文执行，不打印、不延时、不阻塞。
 */

#include "app_context.h"
#include "bsp_uart.h"
#include "usart.h"

void HAL_UART_RxCpltCallback(UART_HandleTypeDef *huart)
{
    if (huart == &huart1)
    {
        BSP_Uart_OnRxCplt(App_GetUart());
    }
}

void HAL_UART_ErrorCallback(UART_HandleTypeDef *huart)
{
    if (huart == &huart1)
    {
        BSP_Uart_OnError(App_GetUart());
    }
}
