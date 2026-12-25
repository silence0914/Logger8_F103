#include "app_tasks.h"
#include "app_config.h"
#include "FreeRTOS.h"
#include "task.h"

void App_Tasks_Create(void)
{
    (void)xTaskCreate(TaskDisplay,
                      "TaskDisplay",
                      APP_TASK_DISPLAY_STACK_WORDS,
                      NULL,
                      APP_TASK_DISPLAY_PRIORITY,
                      NULL);
}
