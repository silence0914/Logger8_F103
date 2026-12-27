#include "app_tasks.h"
#include "app_config.h"
#include "app_context.h"
#include "bsp_uart.h"
#include "log_store.h"

#include "FreeRTOS.h"
#include "event_groups.h"
#include "queue.h"
#include "semphr.h"
#include "task.h"
#include "timers.h"

/*
 * P5 的共享对象。
 *
 * queue/event/semaphore 在 App_Tasks_Create() 中创建；调度器启动前创建同步
 * 对象是安全的（它们不依赖 HAL tick）。LogTimer 必须等调度器启动后再启动，
 * 原因见 App_Tasks_StartLogTimer()。
 */
static EventGroupHandle_t s_events;
static QueueHandle_t s_storage_queue;
static QueueHandle_t s_dump_queue;
static QueueHandle_t s_comm_req_queue;
static SemaphoreHandle_t s_uart_line_sem;
static TimerHandle_t s_log_timer;
/* P8：保存任务句柄，STATUS 用它查询各任务栈高水位。 */
static TaskHandle_t s_task_handles[APP_TASK_ID_COUNT];

/*
 * UART 行完成回调：在 USART1 接收中断里被 BSP 调用。
 * 这里只给 TaskComm 一个二值信号量，不做解析、不打印、不阻塞。
 */
static void App_Tasks_UartLineCallback(BSP_Uart *uart)
{
    BaseType_t woken = pdFALSE;

    (void)uart;
    if (s_uart_line_sem == NULL)
    {
        return;
    }

    (void)xSemaphoreGiveFromISR(s_uart_line_sem, &woken);
    portYIELD_FROM_ISR(woken);
}

/* LogTimer 回调在 Timer daemon 任务上下文执行，只置事件位。 */
static void App_Tasks_LogTimerCallback(TimerHandle_t timer)
{
    (void)timer;
    if (s_events != NULL)
    {
        (void)xEventGroupSetBits(s_events, APP_EVENT_SAMPLE_DUE);
    }
}

void App_Tasks_Create(void)
{
    /* 先创建对象，再创建任务；任务开始运行时所有句柄都已就绪。 */
    s_events = xEventGroupCreate();
    s_storage_queue = xQueueCreate(APP_STORAGE_QUEUE_DEPTH, sizeof(Log_Record));
    /*
     * P8：dump_queue 同时承载实时 CSV 与 DUMP 帧，所以元素改为带 kind 的
     * App_CommMessage；comm_req_queue 只放 TaskComm 发来的 DUMP 请求。
     */
    s_dump_queue = xQueueCreate(APP_DUMP_QUEUE_DEPTH, sizeof(App_CommMessage));
    s_comm_req_queue = xQueueCreate(APP_COMM_REQ_QUEUE_DEPTH,
                                    sizeof(App_CommRequest));
    s_uart_line_sem = xSemaphoreCreateBinary();

    if (s_uart_line_sem != NULL)
    {
        BSP_Uart_SetLineCallback(App_GetUart(), App_Tasks_UartLineCallback);
    }

    /*
     * xTimerCreate() 在调度器启动前只分配定时器对象，命令要等 Timer daemon
     * 启动后才能处理，所以这里只创建，不在这里 xTimerStart()。
     */
    s_log_timer = xTimerCreate("LogTimer",
                               pdMS_TO_TICKS(APP_LOG_PERIOD_MS),
                               pdTRUE,
                               NULL,
                               App_Tasks_LogTimerCallback);

    (void)xTaskCreate(TaskDisplay, "TaskDisplay",
                      APP_TASK_DISPLAY_STACK_WORDS, NULL,
                      APP_TASK_DISPLAY_PRIORITY,
                      &s_task_handles[APP_TASK_ID_DISPLAY]);
    (void)xTaskCreate(TaskSensor, "TaskSensor",
                      APP_TASK_SENSOR_STACK_WORDS, NULL,
                      APP_TASK_SENSOR_PRIORITY,
                      &s_task_handles[APP_TASK_ID_SENSOR]);
    (void)xTaskCreate(TaskStorage, "TaskStorage",
                      APP_TASK_STORAGE_STACK_WORDS, NULL,
                      APP_TASK_STORAGE_PRIORITY,
                      &s_task_handles[APP_TASK_ID_STORAGE]);
    (void)xTaskCreate(TaskComm, "TaskComm",
                      APP_TASK_COMM_STACK_WORDS, NULL,
                      APP_TASK_COMM_PRIORITY,
                      &s_task_handles[APP_TASK_ID_COMM]);
    (void)xTaskCreate(TaskMonitor, "TaskMonitor",
                      APP_TASK_MONITOR_STACK_WORDS, NULL,
                      APP_TASK_MONITOR_PRIORITY,
                      &s_task_handles[APP_TASK_ID_MONITOR]);
}

void App_Tasks_StartLogTimer(void)
{
    if (s_log_timer != NULL)
    {
        (void)xTimerStart(s_log_timer, 0U);
    }
}

QueueHandle_t App_Tasks_GetStorageQueue(void)
{
    return s_storage_queue;
}

QueueHandle_t App_Tasks_GetDumpQueue(void)
{
    return s_dump_queue;
}

QueueHandle_t App_Tasks_GetCommRequestQueue(void)
{
    return s_comm_req_queue;
}

SemaphoreHandle_t App_Tasks_GetUartLineSemaphore(void)
{
    return s_uart_line_sem;
}

EventGroupHandle_t App_Tasks_GetEvents(void)
{
    return s_events;
}

uint32_t App_Tasks_GetStackWatermark(App_TaskId task)
{
    if ((task >= APP_TASK_ID_COUNT) || (s_task_handles[task] == NULL))
    {
        return 0U;
    }

    /*
     * FreeRTOS 返回栈历史最小剩余空间（words）；任务刚创建、尚未运行时
     * 该值可能较大，属于正常现象。
     */
    return (uint32_t)uxTaskGetStackHighWaterMark(s_task_handles[task]);
}
