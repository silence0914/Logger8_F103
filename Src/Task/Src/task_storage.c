#include "FreeRTOS.h"
#include "queue.h"
#include "task.h"

#include "app_config.h"
#include "app_context.h"
#include "app_state.h"
#include "app_tasks.h"
#include "log_store.h"

/* 最后一条已经落盘的记录序号；没有记录时返回 0。 */
static uint32_t TaskStorage_LastStoredSeq(const Log_Store *log)
{
    uint32_t next_seq;

    if (log == NULL)
    {
        return 0U;
    }
    next_seq = Log_Store_GetNextSeq(log);
    return (next_seq > LOG_SEQ_FIRST) ? (next_seq - 1U) : 0U;
}

/*
 * 把日志存储状态发布到 App_State，供 STATUS/OLED 读取。
 * 只做短暂的状态锁，不调用 Flash/HAL 接口。
 */
static void TaskStorage_PublishState(const App_SelfTestStatus *self_test,
                                     const Log_Store *log,
                                     bool flash_write_error)
{
    App_State *state = App_GetState();
    App_Snapshot *snap;
    bool log_ready;

    log_ready = (self_test != NULL) &&
                self_test->log_ready &&
                (log != NULL) &&
                Log_Store_IsReady(log);

    snap = App_State_Lock(state, APP_STATE_LOCK_TIMEOUT_MS);
    if (snap == NULL)
    {
        return;
    }

    snap->log_ready = log_ready;
    if (!log_ready)
    {
        /* Flash 不在线或日志存储初始化失败，属于持续降级状态。 */
        snap->flash_error = true;
    }
    if (log != NULL)
    {
        snap->log_count = Log_Store_GetCount(log);
        snap->log_oldest_seq = Log_Store_GetOldestSeq(log);
        snap->log_next_seq = Log_Store_GetNextSeq(log);
        snap->log_write_sector = (uint32_t)log->write_sector;
        snap->log_write_offset = (uint32_t)log->write_offset;
    }
    if (flash_write_error)
    {
        snap->flash_error = true;
        snap->flash_error_count++;
    }
    App_State_Unlock(state);
}

void TaskStorage(void *argument)
{
    Log_Store *log = App_GetLogStore();
    const App_SelfTestStatus *self_test = App_GetSelfTestStatus();
    App_State *state = App_GetState();
    QueueHandle_t storage_queue = App_Tasks_GetStorageQueue();
    QueueHandle_t dump_queue = App_Tasks_GetDumpQueue();

    (void)argument;

    /*
     * 现在已经在任务上下文，Timer daemon 和定时器命令队列都已可用。
     * LogTimer 每秒置 EVT_SAMPLE；TaskSensor 另外有 1 s 超时兜底。
     */
    App_Tasks_StartLogTimer();
    TaskStorage_PublishState(self_test, log, false);

    for (;;)
    {
        Log_Record record;
        bool recording;
        bool log_ready;
        bool append_failed = false;

        (void)App_State_Heartbeat(state, APP_TASK_ID_STORAGE);

        if (storage_queue == NULL)
        {
            vTaskDelay(pdMS_TO_TICKS(APP_STORAGE_WAIT_MS));
            continue;
        }

        if (xQueueReceive(storage_queue, &record,
                          pdMS_TO_TICKS(APP_STORAGE_WAIT_MS)) != pdTRUE)
        {
            continue;
        }

        /* TaskSensor 在 flags 中标记本次是否处于“记录中”。 */
        recording = ((record.flags & APP_RECORD_FLAG_RECORDING) != 0U);
        log_ready = (self_test != NULL) &&
                    self_test->log_ready &&
                    (log != NULL) &&
                    Log_Store_IsReady(log);

        if (recording && log_ready)
        {
            if (Log_Store_Append(log, &record) != HAL_OK)
            {
                append_failed = true;
                record.flags |= APP_RECORD_FLAG_FLASH_ERROR;
            }
        }
        else if (!log_ready)
        {
            /* 降级写入：没有 Flash 时不写，但记录仍转给 TaskComm 输出 CSV。 */
            record.flags |= APP_RECORD_FLAG_FLASH_ERROR;
        }

        if (recording && log_ready && (!append_failed))
        {
            /* 成功时 record.seq 已由 Log_Store_Append() 填好。 */
        }
        else
        {
            /* 暂停记录或写入失败时，CSV 里显示最后一条已落盘记录的序号。 */
            record.seq = TaskStorage_LastStoredSeq(log);
        }

        TaskStorage_PublishState(self_test, log, append_failed);

        /* dump_queue 满时只丢弃本次 CSV 输出，不影响已经写入 Flash 的记录。 */
        if (dump_queue != NULL)
        {
            (void)xQueueSend(dump_queue, &record, 0U);
        }
    }
}
