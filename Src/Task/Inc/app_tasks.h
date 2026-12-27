#ifndef LOGGER8_APP_TASKS_H
#define LOGGER8_APP_TASKS_H

#include "FreeRTOS.h"
#include "event_groups.h"
#include "queue.h"
#include "semphr.h"

#include "app_state.h"
#include "log_store.h"

/* LogTimer 每秒置位的事件位；TaskSensor 等待它，超时也会自行采样。 */
#define APP_EVENT_SAMPLE_DUE (1UL << 0U)

/*
 * Storage→Comm 的统一消息类型。
 *
 * 实时 CSV 和 DUMP 结果共用 dump_queue：
 *   - APP_COMM_MSG_CSV：每秒一条实时 CSV；
 *   - DUMP_BEGIN / DUMP_RECORD / DUMP_END：一次 DUMP 的完整序列；
 *   - DUMP_ERROR：DUMP 读失败或 Flash 不可用，TaskComm 会结束本次导出。
 * DUMP 的 BEGIN/记录/END 由 TaskStorage 连续投递，期间停止投递实时 CSV，
 * 因此不会与实时 CSV 行交错。
 */
typedef enum
{
    APP_COMM_MSG_CSV = 0,
    APP_COMM_MSG_DUMP_BEGIN,
    APP_COMM_MSG_DUMP_RECORD,
    APP_COMM_MSG_DUMP_END,
    APP_COMM_MSG_DUMP_ERROR
} App_CommMessageKind;

typedef struct
{
    App_CommMessageKind kind;
    Log_Record record; /* 仅 CSV 与 DUMP_RECORD 使用，帧标记忽略 */
} App_CommMessage;

/*
 * TaskComm→TaskStorage 的请求类型。P8 只有 DUMP。
 * value：请求导出的最近记录条数（1..APP_DUMP_MAX_RECORDS）。
 */
typedef enum
{
    APP_COMM_REQ_DUMP = 0
} App_CommRequestKind;

typedef struct
{
    App_CommRequestKind kind;
    uint32_t value;
} App_CommRequest;

/* 在调度器启动前由 MX_FREERTOS_Init() 调用：创建队列/事件/信号量/定时器与任务。 */
void App_Tasks_Create(void);

/* LogTimer 必须在调度器启动后启动（Timer daemon 与命令队列此时才存在）。 */
void App_Tasks_StartLogTimer(void);

/* 任务入口：全部由 App_Tasks_Create() 用 FreeRTOS 原生 xTaskCreate() 创建。 */
void TaskDisplay(void *argument);
void TaskSensor(void *argument);
void TaskStorage(void *argument);
void TaskComm(void *argument);
void TaskMonitor(void *argument);

/* 任务间共享对象；创建前返回 NULL，使用方必须判空。 */
QueueHandle_t App_Tasks_GetStorageQueue(void);
QueueHandle_t App_Tasks_GetDumpQueue(void);
QueueHandle_t App_Tasks_GetCommRequestQueue(void);
SemaphoreHandle_t App_Tasks_GetUartLineSemaphore(void);
EventGroupHandle_t App_Tasks_GetEvents(void);

/*
 * 读取指定任务栈的历史最小剩余空间（单位：words）。
 * 供 STATUS 命令展示；任务尚未创建时返回 0。
 * uxTaskGetStackHighWaterMark 已在 FreeRTOSConfig.h 中开启。
 */
uint32_t App_Tasks_GetStackWatermark(App_TaskId task);

#endif /* LOGGER8_APP_TASKS_H */
