/*
 * app_hal_callback.c —— HAL 外设回调入口
 *
 * USART1 逐字节接收/错误回调转发给 BSP；
 * 行完成钩子由 app_tasks.c 注册：BSP 在接收中断内调用它，由它给
 * TaskComm 的串口行信号量。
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
