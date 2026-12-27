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

/* 把持久化记录转换成最近记录页使用的轻量副本。 */
static App_RecordView TaskStorage_ToRecordView(const Log_Record *record)
{
    App_RecordView view;

    view.seq = record->seq;
    view.date_bcd = record->date_bcd;
    view.time_bcd = record->time_bcd;
    view.temp_x10 = record->temp_x10;
    view.lux_x10 = record->lux_x10;
    view.pitch_x10 = record->pitch_x10;
    view.roll_x10 = record->roll_x10;
    view.thr_x10 = record->thr_x10;
    view.flags = record->flags;
    return view;
}

/*
 * 上电恢复后从 Flash 读出最近几条记录填入状态快照，供最近记录页显示。
 * 只由 TaskStorage 调用，保持 W25Q64 所有权约束；读取失败时保留已读部分。
 */
static void TaskStorage_LoadRecent(const App_SelfTestStatus *self_test,
                                   const Log_Store *log)
{
    App_State *state = App_GetState();
    App_Snapshot *snap;
    uint32_t count;
    uint32_t latest_seq;
    uint32_t i;

    if (state == NULL)
    {
        return;
    }

    snap = App_State_Lock(state, APP_STATE_LOCK_TIMEOUT_MS);
    if (snap == NULL)
    {
        return;
    }
    snap->recent_record_count = 0U;
    App_State_Unlock(state);

    if ((self_test == NULL) || !self_test->log_ready ||
        (log == NULL) || !Log_Store_IsReady(log))
    {
        return;
    }

    count = Log_Store_GetCount(log);
    if (count == 0U)
    {
        return;
    }
    if (count > APP_RECENT_RECORD_COUNT)
    {
        count = APP_RECENT_RECORD_COUNT;
    }

    latest_seq = Log_Store_GetNextSeq(log);
    if (latest_seq <= LOG_SEQ_FIRST)
    {
        return;
    }
    latest_seq--;

    for (i = 0U; i < count; ++i)
    {
        Log_Record record;

        if (Log_Store_Read(log, latest_seq - i, &record) != HAL_OK)
        {
            break;
        }

        snap = App_State_Lock(state, APP_STATE_LOCK_TIMEOUT_MS);
        if (snap == NULL)
        {
            break;
        }
        snap->recent_records[i] = TaskStorage_ToRecordView(&record);
        snap->recent_record_count = (uint8_t)(i + 1U);
        App_State_Unlock(state);
    }
}

/*
 * 把日志存储状态发布到 App_State，供 STATUS/OLED 读取。
 * 只做短暂的状态锁，不调用 Flash/HAL 接口。
 */
static void TaskStorage_PublishState(const App_SelfTestStatus *self_test,
                                     const Log_Store *log,
                                     bool flash_write_error,
                                     const Log_Record *stored_record)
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

    if (stored_record != NULL)
    {
        uint32_t i;

        for (i = APP_RECENT_RECORD_COUNT - 1U; i > 0U; --i)
        {
            snap->recent_records[i] = snap->recent_records[i - 1U];
        }
        snap->recent_records[0] = TaskStorage_ToRecordView(stored_record);
        if (snap->recent_record_count < (uint8_t)APP_RECENT_RECORD_COUNT)
        {
            snap->recent_record_count++;
        }
    }
    App_State_Unlock(state);
}

/* 向 dump_queue 发送一条消息；实时 CSV 用 0 超时，DUMP 用 APP_DUMP_SEND_TIMEOUT_MS。 */
static bool TaskStorage_SendCommMessage(QueueHandle_t dump_queue,
                                        const App_CommMessage *message,
                                        TickType_t wait_ticks)
{
    if ((dump_queue == NULL) || (message == NULL))
    {
        return false;
    }
    return (xQueueSend(dump_queue, message, wait_ticks) == pdTRUE);
}

/*
 * 处理来自 TaskComm 的 DUMP 请求。
 *
 * 只在 TaskStorage 里读取 Flash，保持 W25Q64 单所有权；按 seq 从小到大
 * （时间正序）输出最近 requested 条记录。成功发送 BEGIN/RECORD/END，
 * 任一阶段失败发送 DUMP_ERROR（TaskComm 会输出 DUMP_ERR 与 DUMP_END）。
 */
static void TaskStorage_HandleDumpRequest(const App_SelfTestStatus *self_test,
                                          const Log_Store *log,
                                          QueueHandle_t dump_queue,
                                          uint32_t requested)
{
    App_CommMessage message = {0};
    uint32_t count;
    uint32_t first_seq;
    uint32_t i;

    if ((self_test == NULL) || !self_test->log_ready ||
        (log == NULL) || !Log_Store_IsReady(log))
    {
        message.kind = APP_COMM_MSG_DUMP_ERROR;
        (void)TaskStorage_SendCommMessage(
            dump_queue, &message, pdMS_TO_TICKS(APP_DUMP_SEND_TIMEOUT_MS));
        return;
    }
    if (requested == 0U)
    {
        return;
    }
    if (requested > APP_DUMP_MAX_RECORDS)
    {
        requested = APP_DUMP_MAX_RECORDS;
    }

    count = Log_Store_GetCount(log);
    if (count > requested)
    {
        count = requested;
    }

    message.kind = APP_COMM_MSG_DUMP_BEGIN;
    if (!TaskStorage_SendCommMessage(
            dump_queue, &message, pdMS_TO_TICKS(APP_DUMP_SEND_TIMEOUT_MS)))
    {
        return;
    }

    if (count > 0U)
    {
        first_seq = Log_Store_GetNextSeq(log) - count;
        for (i = 0U; i < count; ++i)
        {
            if (Log_Store_Read(log, first_seq + i, &message.record) != HAL_OK)
            {
                message.kind = APP_COMM_MSG_DUMP_ERROR;
                (void)TaskStorage_SendCommMessage(
                    dump_queue, &message,
                    pdMS_TO_TICKS(APP_DUMP_SEND_TIMEOUT_MS));
                return;
            }
            message.kind = APP_COMM_MSG_DUMP_RECORD;
            if (!TaskStorage_SendCommMessage(
                    dump_queue, &message,
                    pdMS_TO_TICKS(APP_DUMP_SEND_TIMEOUT_MS)))
            {
                message.kind = APP_COMM_MSG_DUMP_ERROR;
                (void)TaskStorage_SendCommMessage(
                    dump_queue, &message,
                    pdMS_TO_TICKS(APP_DUMP_SEND_TIMEOUT_MS));
                return;
            }
        }
    }

    message.kind = APP_COMM_MSG_DUMP_END;
    (void)TaskStorage_SendCommMessage(
        dump_queue, &message, pdMS_TO_TICKS(APP_DUMP_SEND_TIMEOUT_MS));
}

void TaskStorage(void *argument)
{
    Log_Store *log = App_GetLogStore();
    const App_SelfTestStatus *self_test = App_GetSelfTestStatus();
    App_State *state = App_GetState();
    QueueHandle_t storage_queue = App_Tasks_GetStorageQueue();
    QueueHandle_t dump_queue = App_Tasks_GetDumpQueue();
    QueueHandle_t comm_req_queue = App_Tasks_GetCommRequestQueue();

    (void)argument;

    /*
     * 现在已经在任务上下文，Timer daemon 和定时器命令队列都已可用。
     * LogTimer 每秒置 EVT_SAMPLE；TaskSensor 只等待该事件，
     * 不再设置同周期超时兜底，避免超时与事件竞争造成重复采样。
     */
    App_Tasks_StartLogTimer();
    TaskStorage_PublishState(self_test, log, false, NULL);
    TaskStorage_LoadRecent(self_test, log);

    for (;;)
    {
        Log_Record record;
        App_CommRequest request;
        const Log_Record *stored_record = NULL;
        bool recording;
        bool log_ready;
        bool append_failed = false;

        (void)App_State_Heartbeat(state, APP_TASK_ID_STORAGE);

        /*
         * 优先处理 DUMP 请求：整个 DUMP 在本次循环里连续投入 dump_queue，
         * 期间不投递实时 CSV，避免 DUMP 帧与每秒 CSV 行交错。
         */
        if ((comm_req_queue != NULL) &&
            (xQueueReceive(comm_req_queue, &request, 0U) == pdTRUE))
        {
            if (request.kind == APP_COMM_REQ_DUMP)
            {
                TaskStorage_HandleDumpRequest(self_test, log, dump_queue,
                                              request.value);
            }
            continue;
        }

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
            stored_record = &record;
        }
        else
        {
            /* 暂停记录或写入失败时，CSV 里显示最后一条已落盘记录的序号。 */
            record.seq = TaskStorage_LastStoredSeq(log);
        }

        TaskStorage_PublishState(self_test, log, append_failed, stored_record);

        /* dump_queue 满时只丢弃本次 CSV 输出，不影响已经写入 Flash 的记录。 */
        if (dump_queue != NULL)
        {
            App_CommMessage message;

            message.kind = APP_COMM_MSG_CSV;
            message.record = record;
            (void)TaskStorage_SendCommMessage(dump_queue, &message, 0U);
        }
    }
}
