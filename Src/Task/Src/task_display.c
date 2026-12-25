#include "app_tasks.h"
#include "app_config.h"
#include "FreeRTOS.h"
#include "task.h"
#include "main.h"

void TaskDisplay(void *argument)
{
    TickType_t last_toggle;

    (void)argument;
    last_toggle = xTaskGetTickCount();

    for (;;)
    {
        TickType_t now = xTaskGetTickCount();

        if ((now - last_toggle) >= pdMS_TO_TICKS(APP_LED_HEARTBEAT_PERIOD_MS))
        {
            HAL_GPIO_TogglePin(GPIOC, GPIO_PIN_13);
            last_toggle = now;
        }
        vTaskDelay(pdMS_TO_TICKS(APP_TASK_DISPLAY_PERIOD_MS));
    }
}
