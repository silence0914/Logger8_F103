#ifndef LOGGER8_F103_APP_STATE_H
#define LOGGER8_F103_APP_STATE_H

#include <stdbool.h>
#include <stdint.h>

#include "app_config.h"
#include "FreeRTOS.h"
#include "semphr.h"

/*
 * 任务编号：只用于 App_Snapshot 里的心跳数组下标。
 * 与 KICKOFF 任务表保持一致，新增任务时同步更新枚举和数组长度。
 */
typedef enum
{
    APP_TASK_ID_MONITOR = 0,
    APP_TASK_ID_SENSOR,
    APP_TASK_ID_STORAGE,
    APP_TASK_ID_COMM,
    APP_TASK_ID_DISPLAY,
    APP_TASK_ID_COUNT
} App_TaskId;

/*
 * 最近记录页用的日志记录轻量副本。
 *
 * TaskStorage 在启动恢复和每次成功追加后填充，TaskDisplay 只读状态快照；
 * 不直接包含 Log_Record，避免 App 层依赖 Drv/HAL 头文件。
 */
typedef struct
{
    uint32_t seq;
    uint32_t date_bcd;
    uint32_t time_bcd;
    int16_t temp_x10;
    uint16_t lux_x10;
    int16_t pitch_x10;
    int16_t roll_x10;
    uint16_t thr_x10;
    uint8_t flags;
} App_RecordView;

/*
 * 所有任务共享的运行时快照。
 *
 * 访问规则：必须先通过 App_State_Lock() 取得快照指针（或使用
 * App_State_GetSnapshot() 拷贝），释放前不要调用可能阻塞的 HAL/Flash 接口。
 * 本结构不序列化到 Flash；记录格式由 Log_Record 负责。
 */
typedef struct
{
    /* 最近一次传感器采样与 RTC 时间（TaskSensor 写）。 */
    int16_t temp_x10;
    uint16_t lux_x10;
    int16_t pitch_x10;
    int16_t roll_x10;
    uint16_t thr_x10;
    uint32_t date_bcd;
    uint32_t time_bcd;
    uint32_t uptime_ms;

    /* 记录与报警状态（TaskSensor/TaskStorage/TaskDisplay 写）。 */
    bool recording;
    bool temp_alarm;
    bool tilt_alarm;
    bool log_ready;
    bool flash_error;

    /* 日志存储统计（TaskStorage 写）。 */
    uint32_t log_count;
    uint32_t log_oldest_seq;
    uint32_t log_next_seq;
    uint32_t log_write_sector;
    uint32_t log_write_offset;
    uint32_t log_drop_count;

    /* 最近写入 Flash 的记录（TaskStorage 写，最新在前；TaskDisplay 只读）。 */
    App_RecordView recent_records[APP_RECENT_RECORD_COUNT];
    uint8_t recent_record_count;

    /* 错误统计。 */
    uint32_t flash_error_count;
    uint32_t i2c_error_count;
    uint32_t mpu_error_count;
    uint32_t adc_error_count;
    uint32_t uart_error_count;

    /* 各任务每轮更新一次，TaskMonitor 用来判断是否卡死。 */
    uint32_t heartbeats[APP_TASK_ID_COUNT];

    /*
     * P9 看门狗监控：TaskMonitor 每 5 s 采样一次堆/栈水位；
     * monitor_fault 置位后 TaskDisplay 不再重新打开蜂鸣器。
     */
    uint32_t heap_free;
    uint32_t heap_min_ever;
    uint32_t stack_watermarks[APP_TASK_ID_COUNT];
    bool monitor_fault;
} App_Snapshot;

typedef struct
{
    SemaphoreHandle_t mutex;
    App_Snapshot snapshot;
} App_State;

/*
 * 创建状态互斥锁并把快照清零。
 *
 * 注意：App_State_Init() 必须放在 App_Init() 的所有 HAL 外设/Flash 操作之后、
 * 调度器启动之前调用。调度器启动前创建互斥锁会进入 FreeRTOS 临界区，若在
 * 之后还有依赖 HAL_GetTick() 的 HAL_Delay/超时循环，TIM4 tick 会被屏蔽。
 */
bool App_State_Init(App_State *state);

bool App_State_IsReady(const App_State *state);

/* 获取快照指针；成功时必须配对调用 App_State_Unlock()，失败返回 NULL。 */
App_Snapshot *App_State_Lock(App_State *state, uint32_t timeout_ms);
void App_State_Unlock(App_State *state);

/* 在锁内拷贝一份快照；适合只需读取而不需要修改的调用者。 */
bool App_State_GetSnapshot(App_State *state, App_Snapshot *snapshot,
                           uint32_t timeout_ms);

/* 在锁内递增指定任务的心跳计数。 */
bool App_State_Heartbeat(App_State *state, App_TaskId task);

#endif /* LOGGER8_F103_APP_STATE_H */
