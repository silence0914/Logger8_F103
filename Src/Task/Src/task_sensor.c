#include <string.h>

#include "FreeRTOS.h"
#include "event_groups.h"
#include "task.h"

#include "app_config.h"
#include "app_context.h"
#include "app_convert.h"
#include "app_state.h"
#include "app_tasks.h"
#include "bsp_adc.h"
#include "bsp_board.h"
#include "bsp_time.h"
#include "drv_mpu6050.h"
#include "log_store.h"

/*
 * 把角度四舍五入成 0.1 度定点数。
 * 用 float 乘法 + 0.5 手动取整，避免引入额外的 roundf/lroundf 库依赖。
 */
static int16_t TaskSensor_DegreeToX10(float degrees)
{
    float scaled = degrees * 10.0f;

    if (scaled >= 0.0f)
    {
        return (int16_t)(scaled + 0.5f);
    }
    return (int16_t)(scaled - 0.5f);
}

/*
 * 读取 MPU6050。
 *
 * 返回 true 表示本次拿到了有效的 pitch/roll；返回 false 时输出值不可用，
 * 调用方应保留上一次的倾角。I2C 锁被 OLED 长时间占用时也返回 false，
 * 但只有驱动的 last_status 非 HAL_OK 才计入 mpu_error_count。
 */
static bool TaskSensor_ReadMpu(float *pitch_deg, float *roll_deg,
                               bool *mpu_error)
{
    const App_SelfTestStatus *self_test = App_GetSelfTestStatus();
    DRV_Mpu6050 *mpu = App_GetMpu();

    *mpu_error = false;
    if ((self_test == NULL) || (!self_test->mpu_ready) || (mpu == NULL))
    {
        return false;
    }

    if (!App_I2cLock(APP_I2C_LOCK_TIMEOUT_MS))
    {
        return false;
    }

    DRV_Mpu6050_Update(mpu);
    if (mpu->last_status != HAL_OK)
    {
        *mpu_error = true;
        App_I2cUnlock();
        return false;
    }

    *pitch_deg = DRV_Mpu6050_GetPitchDeg(mpu);
    *roll_deg = DRV_Mpu6050_GetRollDeg(mpu);
    App_I2cUnlock();
    return true;
}

void TaskSensor(void *argument)
{
    App_State *state = App_GetState();
    const App_SelfTestStatus *self_test = App_GetSelfTestStatus();
    BSP_Adc *adc = App_GetAdc();
    QueueHandle_t storage_queue = App_Tasks_GetStorageQueue();
    EventGroupHandle_t events = App_Tasks_GetEvents();

    (void)argument;

    for (;;)
    {
        bool adc_valid = false;
        bool mpu_valid;
        bool mpu_error = false;
        bool rtc_valid = false;
        int32_t temp10 = 0;
        uint32_t lux10_raw = 0U;
        uint32_t thr10 = 0U;
        float pitch_deg = 0.0f;
        float roll_deg = 0.0f;
        uint32_t date_bcd = 0U;
        uint32_t time_bcd = 0U;
        uint32_t uptime;
        uint8_t flags;
        uint32_t last_seq;
        Log_Record record;
        App_Snapshot *snap;

        /* 心跳放在等待之前，即使事件/队列异常也能被 Monitor 看到任务还在跑。 */
        (void)App_State_Heartbeat(state, APP_TASK_ID_SENSOR);

        /*
         * 正常由 LogTimer 每秒置 APP_EVENT_SAMPLE_DUE；如果定时器或事件链
         * 出现异常，1 s 超时也会让循环继续采样，保证记录任务不会静默停摆。
         */
        if (events != NULL)
        {
            (void)xEventGroupWaitBits(events,
                                      APP_EVENT_SAMPLE_DUE,
                                      pdTRUE,
                                      pdFALSE,
                                      pdMS_TO_TICKS(APP_LOG_PERIOD_MS));
        }
        else
        {
            vTaskDelay(pdMS_TO_TICKS(APP_LOG_PERIOD_MS));
        }

        uptime = BSP_Time_GetTick();

        /* ADC 三路 DMA 缓冲由任务只读；每路 16 位读取是原子的。 */
        if ((self_test != NULL) && self_test->adc_ready && (adc != NULL))
        {
            uint16_t ntc_raw = BSP_Adc_GetRaw(adc, BOARD_NTC_ADC_RANK);
            uint16_t ldr_raw = BSP_Adc_GetRaw(adc, BOARD_LDR_ADC_RANK);
            uint16_t pot_raw = BSP_Adc_GetRaw(adc, BOARD_POT_ADC_RANK);
            uint32_t span = (uint32_t)(BOARD_THR_MAX_X10 - BOARD_THR_MIN_X10);

            temp10 = Conv_AdcToTemperature10(ntc_raw);
            if (temp10 > 32767)
            {
                temp10 = 32767;
            }
            else if (temp10 < -32768)
            {
                temp10 = -32768;
            }

            lux10_raw = Conv_AdcToLux10(ldr_raw);
            if (lux10_raw > 0xFFFFU)
            {
                lux10_raw = 0xFFFFU;
            }

            /* KICKOFF §4.3：阈值 0.1°C，200..500，按 POT 原始值线性四舍五入。 */
            thr10 = (uint32_t)BOARD_THR_MIN_X10
                    + (((uint32_t)pot_raw * span + ((uint32_t)BOARD_ADC_MAX / 2U))
                       / (uint32_t)BOARD_ADC_MAX);
            adc_valid = true;
        }

        mpu_valid = TaskSensor_ReadMpu(&pitch_deg, &roll_deg, &mpu_error);
        if ((self_test != NULL) && self_test->rtc_ready)
        {
            rtc_valid = App_RtcReadDateTime(&date_bcd, &time_bcd);
        }

        /*
         * 先锁住 App_State 再更新采样快照。MPU/ADC 的读取都在锁外完成，
         * 因此不会在持有状态锁时阻塞在 HAL/I2C 上，TaskDisplay/Comm 不会被拖住。
         */
        snap = App_State_Lock(state, APP_STATE_LOCK_TIMEOUT_MS);
        if (snap == NULL)
        {
            continue;
        }

        if (adc_valid)
        {
            snap->temp_x10 = (int16_t)temp10;
            snap->lux_x10 = (uint16_t)lux10_raw;
            snap->thr_x10 = (uint16_t)thr10;
        }
        if (mpu_valid)
        {
            snap->pitch_x10 = TaskSensor_DegreeToX10(pitch_deg);
            snap->roll_x10 = TaskSensor_DegreeToX10(roll_deg);
        }
        if (rtc_valid)
        {
            snap->date_bcd = date_bcd;
            snap->time_bcd = time_bcd;
        }
        snap->uptime_ms = uptime;

        if (mpu_error)
        {
            snap->mpu_error_count++;
        }

        /*
         * 记录里的 flags：
         *   bit2 记录中（来自 App_State，暂停时仍继续输出 CSV）；
         *   bit3 Flash 错误（状态里已有错误，或启动自检根本没有可用 Flash）。
         *   bit0/bit1 留给 P6 的报警状态，这里直接带上当前快照值。
         */
        flags = 0U;
        if (snap->recording)
        {
            flags |= APP_RECORD_FLAG_RECORDING;
        }
        if (snap->temp_alarm)
        {
            flags |= APP_RECORD_FLAG_TEMP_ALARM;
        }
        if (snap->tilt_alarm)
        {
            flags |= APP_RECORD_FLAG_TILT_ALARM;
        }
        if (snap->flash_error ||
            ((self_test != NULL) && (!self_test->log_ready)))
        {
            flags |= APP_RECORD_FLAG_FLASH_ERROR;
        }

        /*
         * 暂停记录时仍把当前记录送 TaskStorage→dump_queue：TaskStorage 不写
         * Flash，但 CSV 继续；seq 保持最后一条已存记录的序号，重启/恢复后 Next
         * 仍从最后已存值继续。
         */
        last_seq = (snap->log_next_seq > LOG_SEQ_FIRST)
                   ? (snap->log_next_seq - 1U) : 0U;

        memset(&record, 0, sizeof(record));
        record.seq = last_seq; /* TaskStorage 真正写入成功后会由 Log_Store_Append 改写 */
        record.uptime_ms = snap->uptime_ms;
        record.date_bcd = snap->date_bcd;
        record.time_bcd = snap->time_bcd;
        record.temp_x10 = snap->temp_x10;
        record.lux_x10 = snap->lux_x10;
        record.pitch_x10 = snap->pitch_x10;
        record.roll_x10 = snap->roll_x10;
        record.thr_x10 = snap->thr_x10;
        record.flags = flags;
        App_State_Unlock(state);

        /* storage_queue 满（或没有创建）时按 KICKOFF 要求不阻塞并计入丢包。 */
        if ((storage_queue != NULL) &&
            (xQueueSend(storage_queue, &record, 0U) == pdTRUE))
        {
            continue;
        }

        snap = App_State_Lock(state, APP_STATE_LOCK_TIMEOUT_MS);
        if (snap != NULL)
        {
            snap->log_drop_count++;
            App_State_Unlock(state);
        }
    }
}
