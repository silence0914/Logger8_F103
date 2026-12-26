/*
 * app_hal_callback.c —— HAL 外设回调入口
 *
 * USART1 逐字节接收/错误回调转发给 BSP；EXTI0/EXTI1 下降沿只触发按键对象；
 * 行完成钩子由 app_tasks.c 注册：BSP 在接收中断内调用它，由它给
 * TaskComm 的串口行信号量。
 * 回调在中断上下文执行，不打印、不延时、不阻塞。
 */

#include "app_context.h"
#include "bsp_board.h"
#include "bsp_uart.h"
#include "drv_button.h"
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

/*
 * 按键 EXTI 回调：PB0/PB1 按下接地产生下降沿。
 * 这里只把对应按键对象置为“刚按下”；业务事件由 TaskDisplay 轮询
 * DRV_Button_IsActive() 在消抖/释放后产生，中断内不做耗时操作。
 */
void HAL_GPIO_EXTI_Callback(uint16_t GPIO_Pin)
{
    if (GPIO_Pin == Board_PinOf(BOARD_SIG_KEY_PAGE))
    {
        DRV_Button_Trigger(App_GetButtonPage());
    }
    else if (GPIO_Pin == Board_PinOf(BOARD_SIG_KEY_RECORD))
    {
        DRV_Button_Trigger(App_GetButtonRecord());
    }
}
