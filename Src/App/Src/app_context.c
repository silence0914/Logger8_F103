#include "app_context.h"
#include "app_config.h"
#include "usart.h"

void App_Init(void)
{
    static const char boot_banner[] = APP_BOOT_BANNER;

    if (HAL_UART_Transmit(&huart1, (uint8_t *)boot_banner,
                          (uint16_t)(sizeof(boot_banner) - 1U),
                          APP_BOOT_UART_TIMEOUT_MS) != HAL_OK)
    {
        /* 启动日志发送失败不阻止调度器启动；P4 接入 App_State 后记录该错误。 */
    }
}
