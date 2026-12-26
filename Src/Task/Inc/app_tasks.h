#ifndef LOGGER8_APP_TASKS_H
#define LOGGER8_APP_TASKS_H

#include "FreeRTOS.h"
#include "event_groups.h"
#include "queue.h"
#include "semphr.h"

/* LogTimer 每秒置位的事件位；TaskSensor 等待它，超时也会自行采样。 */
#define APP_EVENT_SAMPLE_DUE (1UL << 0U)

/* 在调度器启动前由 MX_FREERTOS_Init() 调用：创建队列/事件/信号量/定时器与任务。 */
void App_Tasks_Create(void);

/* LogTimer 必须在调度器启动后启动（Timer daemon 与命令队列此时才存在）。 */
void App_Tasks_StartLogTimer(void);

/* 任务入口：全部由 App_Tasks_Create() 用 FreeRTOS 原生 xTaskCreate() 创建。 */
void TaskDisplay(void *argument);
void TaskSensor(void *argument);
void TaskStorage(void *argument);
void TaskComm(void *argument);

/* 任务间共享对象；创建前返回 NULL，使用方必须判空。 */
QueueHandle_t App_Tasks_GetStorageQueue(void);
QueueHandle_t App_Tasks_GetDumpQueue(void);
SemaphoreHandle_t App_Tasks_GetUartLineSemaphore(void);
EventGroupHandle_t App_Tasks_GetEvents(void);

#endif /* LOGGER8_APP_TASKS_H */
