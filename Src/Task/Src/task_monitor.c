#include "app_tasks.h"
#include "app_config.h"
#include "app_context.h"
#include "app_state.h"
#include "bsp_time.h"
#include "drv_buzzer.h"
#include "iwdg.h"

#include "FreeRTOS.h"
#include "portable.h"
#include "task.h"

#include <stddef.h>

/*
 * 心跳异常后进入故障处理：
 *   1. 先关闭蜂鸣器；
 *   2. 不再调用 HAL_IWDG_Refresh()，让 IWDG 约 2 s 后复位 MCU；
 *   3. 复位前仍尝试置 Snapshot.monitor_fault，避免仍存活的 TaskDisplay
 *      根据报警状态重新打开蜂鸣器。
 *
 * 这个函数不会返回；IWDG 会完成复位。
 */
static void TaskMonitor_EnterFault(App_State *state)
{
    DRV_Buzzer *buzzer = App_GetBuzzer();

    for (;;)
    {
        App_Snapshot *snapshot = App_State_Lock(state, APP_STATE_LOCK_TIMEOUT_MS);

        if (snapshot != NULL)
        {
            snapshot->monitor_fault = true;
            App_State_Unlock(state);
        }
        if (buzzer != NULL)
        {
            DRV_Buzzer_Off(buzzer);
        }
        vTaskDelay(pdMS_TO_TICKS(APP_TASK_MONITOR_PERIOD_MS));
    }
}

/*
 * TaskMonitor（P9）：
 *   - 每 500 ms 检查 5 个任务的心跳；
 *   - 任意任务超过 3 s 没有更新心跳就进入故障处理，停止喂 IWDG；
 *   - 全部正常才刷新一次 IWDG；
 *   - 每 5 s 把堆/栈水位写入 App_Snapshot，供 STATUS 命令查看。
 */
void TaskMonitor(void *argument)
{
    App_State *state = App_GetState();
    uint32_t last_heartbeat[APP_TASK_ID_COUNT];
    uint32_t last_change_ms[APP_TASK_ID_COUNT];
    uint32_t now_ms;
    uint32_t last_stats_ms = 0U;
    uint32_t index;
    bool baseline_ready = false;
    bool stats_sampled = false;
    App_Snapshot *snapshot;
    bool healthy;

    (void)argument;

    /* 初始化心跳基线数组，避免首次采样使用未初始化值。 */
    for (index = 0U; index < (uint32_t)APP_TASK_ID_COUNT; index++)
    {
        last_heartbeat[index] = 0U;
        last_change_ms[index] = 0U;
    }

    for (;;)
    {
        now_ms = BSP_Time_GetTick();

        /*
         * 先更新监控任务自己的心跳。状态锁拿不到时无法确认其他任务，
         * 直接进入故障处理，不喂狗。
         */
        if (!App_State_Heartbeat(state, APP_TASK_ID_MONITOR))
        {
            TaskMonitor_EnterFault(state);
        }

        snapshot = App_State_Lock(state, APP_STATE_LOCK_TIMEOUT_MS);
        if (snapshot == NULL)
        {
            TaskMonitor_EnterFault(state);
        }

        /*
         * 第一次循环只建立基线：以当前心跳值为起点，给各任务留出
         * APP_MONITOR_STALE_MS 的启动宽限期。
         */
        if (!baseline_ready)
        {
            for (index = 0U; index < (uint32_t)APP_TASK_ID_COUNT; index++)
            {
                last_heartbeat[index] = snapshot->heartbeats[index];
                last_change_ms[index] = now_ms;
            }
            baseline_ready = true;
        }
        else
        {
            for (index = 0U; index < (uint32_t)APP_TASK_ID_COUNT; index++)
            {
                if (snapshot->heartbeats[index] != last_heartbeat[index])
                {
                    last_heartbeat[index] = snapshot->heartbeats[index];
                    last_change_ms[index] = now_ms;
                }
            }
        }

        healthy = true;
        for (index = 0U; index < (uint32_t)APP_TASK_ID_COUNT; index++)
        {
            if ((now_ms - last_change_ms[index]) >= APP_MONITOR_STALE_MS)
            {
                healthy = false;
                break;
            }
        }

        /*
         * 采样堆/栈水位。堆函数和无锁的栈水位查询都在状态锁内调用，
         * 查询本身很短，不会在持锁期间进行 Flash/I2C 阻塞操作。
         */
        if ((!stats_sampled) ||
            ((now_ms - last_stats_ms) >= APP_MONITOR_STATS_PERIOD_MS))
        {
            snapshot->heap_free = (uint32_t)xPortGetFreeHeapSize();
            snapshot->heap_min_ever = (uint32_t)xPortGetMinimumEverFreeHeapSize();
            /* BSP 只在中断里累加错误数；这里直接同步到状态快照。 */
            snapshot->uart_error_count = BSP_Uart_GetErrorCount(App_GetUart());
            for (index = 0U; index < (uint32_t)APP_TASK_ID_COUNT; index++)
            {
                snapshot->stack_watermarks[index] =
                    App_Tasks_GetStackWatermark((App_TaskId)index);
            }
            last_stats_ms = now_ms;
            stats_sampled = true;
        }

        if (!healthy)
        {
            snapshot->monitor_fault = true;
            App_State_Unlock(state);
            TaskMonitor_EnterFault(state);
        }
        App_State_Unlock(state);

        if (HAL_IWDG_Refresh(&hiwdg) != HAL_OK)
        {
            TaskMonitor_EnterFault(state);
        }
        vTaskDelay(pdMS_TO_TICKS(APP_TASK_MONITOR_PERIOD_MS));
    }
}
