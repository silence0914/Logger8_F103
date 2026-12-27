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
 * 温度报警回差：
 *   - 当前未报警：temp >= 阈值才打开；
 *   - 当前已报警：temp > 阈值 - 0.5 °C 保持，降到 <= 阈值 - 0.5 °C 关闭。
 * 全部使用 0.1 °C 定点数，避免浮点和阈值附近抖动。
 */
static bool TaskSensor_UpdateTempAlarm(bool was_on, int32_t temp10, int32_t thr10)
{
    if (was_on)
    {
        return (temp10 > (thr10 - (int32_t)BOARD_THR_HYST_X10));
    }
    return (temp10 >= thr10);
}

/*
 * 倾斜报警回差：
 *   - 当前未报警：|pitch| 或 |roll| 大于 30° 才打开；
 *   - 当前已报警：两侧都小于 25° 才关闭（任一侧 >= 25° 仍保持报警）。
 */
static bool TaskSensor_UpdateTiltAlarm(bool was_on, int32_t pitch10, int32_t roll10)
{
    const int32_t abs_pitch = (pitch10 < 0) ? -pitch10 : pitch10;
    const int32_t abs_roll = (roll10 < 0) ? -roll10 : roll10;

    if (was_on)
    {
        return ((abs_pitch >= (int32_t)BOARD_TILT_OFF_X10) ||
                (abs_roll >= (int32_t)BOARD_TILT_OFF_X10));
    }
    return ((abs_pitch > (int32_t)BOARD_TILT_ON_X10) ||
            (abs_roll > (int32_t)BOARD_TILT_ON_X10));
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
         * 只等待 LogTimer 每秒置位的 APP_EVENT_SAMPLE_DUE。
         * 不再设同周期的 1 s 超时兜底：超时与 LogTimer 周期竞争时，
         * 超时先返回会留下尚未消费的事件，下一次循环会立即再采样一次，
         * 实测会把 1 Hz 记录变成约 1.67 Hz。
         * 事件链异常由 TaskMonitor 的心跳检查发现并复位。
         */
        if (events != NULL)
        {
            (void)xEventGroupWaitBits(events,
                                      APP_EVENT_SAMPLE_DUE,
                                      pdTRUE,
                                      pdFALSE,
                                      portMAX_DELAY);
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
        if (adc_valid)
        {
            /* 用本次新温度和阈值更新温度报警；ADC 无效时保持上次状态。 */
            snap->temp_alarm = TaskSensor_UpdateTempAlarm(
                snap->temp_alarm, (int32_t)snap->temp_x10, (int32_t)snap->thr_x10);
        }
        if (mpu_valid)
        {
            /* 用本次新倾角更新倾斜报警；MPU 读失败时保持上次状态。 */
            snap->tilt_alarm = TaskSensor_UpdateTiltAlarm(
                snap->tilt_alarm, (int32_t)snap->pitch_x10, (int32_t)snap->roll_x10);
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
         *   bit0/bit1 温度/倾斜报警（已在锁内按回差更新到快照）。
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
