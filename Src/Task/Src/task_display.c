#include "app_tasks.h"
#include "app_config.h"
#include "app_context.h"
#include "app_state.h"
#include "app_convert.h"
#include "bsp_adc.h"
#include "bsp_board.h"
#include "bsp_time.h"
#include "drv_buzzer.h"
#include "drv_button.h"
#include "drv_led.h"
#include "drv_mpu6050.h"
#include "ftos_tool.h"
#include "FreeRTOS.h"
#include "task.h"

#include <stdio.h>
#include <string.h>

/* 三页 OLED：实时 / 统计 / 最近记录；PB0 短按循环翻页。 */
typedef enum
{
    DISPLAY_PAGE_REALTIME = 0,
    DISPLAY_PAGE_STATS,
    DISPLAY_PAGE_RECENT,
    DISPLAY_PAGE_COUNT
} DisplayPage;

/*
 * 上电启动自检页（保留 F1 的四项检查与 V1-V4 粗测读数）。
 *
 * 页面同时给出：
 *   - F1 要求的四项自检：OLED / MPU6050 / W25Q64 / RTC；
 *   - V1-V4 粗测需要的温度、照度、pitch/roll 数值；
 *   - ADC/UART 的运行状态。
 *
 * DRV_Oled_Printf 只改显存，必须再调 DRV_Oled_DrawFrame 才会通过 I2C 上屏；
 * 上屏前拿 I2C 互斥锁，避免和后续 MPU 读取或 TaskSensor 同时访问 hi2c1。
 */
static void Display_ShowSelfTest(void)
{
    const App_SelfTestStatus *status = App_GetSelfTestStatus();
    DRV_Oled *oled = App_GetOled();
    DRV_Mpu6050 *mpu = App_GetMpu();
    BSP_Adc *adc = App_GetAdc();
    char temp_str[12];
    char pitch_str[12];
    char roll_str[12];
    uint32_t lux10 = 0U;

    if ((status == NULL) || (oled == NULL) || !status->oled_ready)
    {
        return;
    }

    if (!App_I2cLock(APP_I2C_LOCK_TIMEOUT_MS))
    {
        return;
    }

    /* 没有对应数据时统一显示 "--"，避免把 0 误认为真实测量值。 */
    strcpy(temp_str, "--");
    strcpy(pitch_str, "--");
    strcpy(roll_str, "--");

    if (status->adc_ready && (adc != NULL))
    {
        const uint16_t ntc_raw = BSP_Adc_GetRaw(adc, BOARD_NTC_ADC_RANK);
        const uint16_t ldr_raw = BSP_Adc_GetRaw(adc, BOARD_LDR_ADC_RANK);

        (void)Conv_Temp10ToStr(Conv_AdcToTemperature10(ntc_raw),
                               temp_str, (uint32_t)sizeof(temp_str));
        lux10 = Conv_AdcToLux10(ldr_raw);
    }

    if (status->mpu_ready && (mpu != NULL))
    {
        /*
         * 这两个取值函数在首次调用时会用当前加速度原始值做 atan2/sqrtf，
         * 之后直接返回缓存值；必须在同一任务里顺序更新、顺序读取。
         */
        FloatToStr(DRV_Mpu6050_GetPitchDeg(mpu),
                   pitch_str, (int)sizeof(pitch_str), 1);
        FloatToStr(DRV_Mpu6050_GetRollDeg(mpu),
                   roll_str, (int)sizeof(roll_str), 1);
    }

    DRV_Oled_ClearBuf(oled);
    DRV_Oled_Printf(oled, 0, "%s BOOT", APP_NAME);
    DRV_Oled_Printf(oled, 1, "OLED:%s MPU:%s",
                    status->oled_ready ? "OK" : "FAIL",
                    status->mpu_ready ? "OK" : "FAIL");
    DRV_Oled_Printf(oled, 2, "FLASH:%s RTC:%s",
                    status->flash_ready ? "OK" : "ERR",
                    status->rtc_ready ? "OK" : "FAIL");

    if (status->flash_ready)
    {
        DRV_Oled_Printf(oled, 3, "ID:%06lX",
                        (unsigned long)status->flash_jedec_id);
    }
    else
    {
        DRV_Oled_Printf(oled, 3, "ID:------");
    }

    DRV_Oled_Printf(oled, 4, "T:%sC", temp_str);
    if (status->adc_ready)
    {
        DRV_Oled_Printf(oled, 5, "L:%lu.%lulx",
                        (unsigned long)(lux10 / 10U),
                        (unsigned long)(lux10 % 10U));
    }
    else
    {
        DRV_Oled_Printf(oled, 5, "L:--");
    }

    DRV_Oled_Printf(oled, 6, "P:%s R:%s", pitch_str, roll_str);
    DRV_Oled_Printf(oled, 7, "ADC:%s UART:%s",
                    status->adc_ready ? "OK" : "FAIL",
                    status->uart_ready ? "OK" : "FAIL");
    (void)DRV_Oled_DrawFrame(oled);

    App_I2cUnlock();
}

/*
 * 定期更新 MPU6050。更新必须拿 I2C 锁，因为 MPU 和 OLED 共用 hi2c1；
 * 驱动内部的 BSP_Time_PeriodControl() 会把实际读取限制在 100 ms 一次。
 */
static void TaskDisplay_UpdateMpu(void)
{
    const App_SelfTestStatus *status = App_GetSelfTestStatus();
    DRV_Mpu6050 *mpu = App_GetMpu();

    if ((status == NULL) || (mpu == NULL) || !status->mpu_ready)
    {
        return;
    }

    if (!App_I2cLock(APP_I2C_LOCK_TIMEOUT_MS))
    {
        return;
    }

    DRV_Mpu6050_Update(mpu);
    App_I2cUnlock();
}

/* 把 0.1 单位的有符号定点数格式化成“x.y”，实时页不用浮点 printf。 */
static void Display_FormatX10(int16_t value, char *text, size_t text_size)
{
    int32_t scaled = (int32_t)value;
    uint32_t magnitude = (scaled < 0) ? (uint32_t)(-scaled) : (uint32_t)scaled;

    (void)snprintf(text, text_size, "%s%lu.%lu",
                   (scaled < 0) ? "-" : "",
                   (unsigned long)(magnitude / 10U),
                   (unsigned long)(magnitude % 10U));
}

/*
 * 实时页：时间/阈值/温度/光照/倾角/报警/记录状态。
 * 先拷贝快照再拿 I2C 锁，避免与 TaskSensor 的“先 I2C、后状态锁”交叉。
 */
static void Display_ShowRealtime(void)
{
    const App_SelfTestStatus *status = App_GetSelfTestStatus();
    DRV_Oled *oled = App_GetOled();
    App_Snapshot snap;
    char date_str[16];
    char time_str[16];
    char temp_str[12];
    char thr_str[12];
    char lux_str[12];
    char pitch_str[12];
    char roll_str[12];

    if ((status == NULL) || (oled == NULL) || !status->oled_ready)
    {
        return;
    }
    if (!App_State_GetSnapshot(App_GetState(), &snap, APP_STATE_LOCK_TIMEOUT_MS))
    {
        return;
    }
    if (!App_I2cLock(APP_I2C_LOCK_TIMEOUT_MS))
    {
        return;
    }

    /* date_bcd=0xYYYYMMDD、time_bcd=0x00HHMMSS，每个字节是两位 BCD。 */
    (void)snprintf(date_str, sizeof(date_str), "%02lX%02lX-%02lX-%02lX",
                   (unsigned long)((snap.date_bcd >> 24) & 0xFFU),
                   (unsigned long)((snap.date_bcd >> 16) & 0xFFU),
                   (unsigned long)((snap.date_bcd >> 8) & 0xFFU),
                   (unsigned long)(snap.date_bcd & 0xFFU));
    (void)snprintf(time_str, sizeof(time_str), "%02lX:%02lX:%02lX",
                   (unsigned long)((snap.time_bcd >> 16) & 0xFFU),
                   (unsigned long)((snap.time_bcd >> 8) & 0xFFU),
                   (unsigned long)(snap.time_bcd & 0xFFU));

    (void)Conv_Temp10ToStr((int32_t)snap.temp_x10, temp_str,
                           (uint32_t)sizeof(temp_str));
    (void)Conv_Temp10ToStr((int32_t)snap.thr_x10, thr_str,
                           (uint32_t)sizeof(thr_str));
    (void)snprintf(lux_str, sizeof(lux_str), "%lu.%lu",
                   (unsigned long)(snap.lux_x10 / 10U),
                   (unsigned long)(snap.lux_x10 % 10U));
    Display_FormatX10(snap.pitch_x10, pitch_str, sizeof(pitch_str));
    Display_FormatX10(snap.roll_x10, roll_str, sizeof(roll_str));

    DRV_Oled_ClearBuf(oled);
    DRV_Oled_Printf(oled, 0, "%s %s", date_str, time_str);
    DRV_Oled_Printf(oled, 1, "REC:%s TMP-ALM:%s",
                    snap.recording ? "ON" : "OFF",
                    snap.temp_alarm ? "ON" : "OFF");
    DRV_Oled_Printf(oled, 2, "TEMP:%sC THR:%sC", temp_str, thr_str);
    DRV_Oled_Printf(oled, 3, "LUX:%s", lux_str);
    DRV_Oled_Printf(oled, 4, "PITCH:%s", pitch_str);
    DRV_Oled_Printf(oled, 5, "ROLL:%s", roll_str);
    DRV_Oled_Printf(oled, 6, "TILT-ALM:%s", snap.tilt_alarm ? "ON" : "OFF");
    DRV_Oled_Printf(oled, 7, "UP:%lus REALTIME",
                    (unsigned long)(snap.uptime_ms / 1000U));
    (void)DRV_Oled_DrawFrame(oled);
    App_I2cUnlock();
}

/*
 * 统计页：日志计数/最新序号/最老序号/丢弃数/剩余堆/Flash 状态。
 * 数据来自 App_Snapshot，不直接访问 Flash，保持 W25Q64 只归 TaskStorage。
 */
static void Display_ShowStats(void)
{
    const App_SelfTestStatus *status = App_GetSelfTestStatus();
    DRV_Oled *oled = App_GetOled();
    App_Snapshot snap;
    uint32_t last_seq;

    if ((status == NULL) || (oled == NULL) || !status->oled_ready)
    {
        return;
    }
    if (!App_State_GetSnapshot(App_GetState(), &snap, APP_STATE_LOCK_TIMEOUT_MS))
    {
        return;
    }
    if (!App_I2cLock(APP_I2C_LOCK_TIMEOUT_MS))
    {
        return;
    }

    last_seq = (snap.log_next_seq > 0U) ? (snap.log_next_seq - 1U) : 0U;

    DRV_Oled_ClearBuf(oled);
    DRV_Oled_Printf(oled, 0, "STATS REC:%s", snap.recording ? "ON" : "OFF");
    DRV_Oled_Printf(oled, 1, "COUNT:%lu", (unsigned long)snap.log_count);
    DRV_Oled_Printf(oled, 2, "SEQ:%lu", (unsigned long)last_seq);
    DRV_Oled_Printf(oled, 3, "OLDEST:%lu", (unsigned long)snap.log_oldest_seq);
    DRV_Oled_Printf(oled, 4, "DROP:%lu", (unsigned long)snap.log_drop_count);
    DRV_Oled_Printf(oled, 5, "HEAP:%luB",
                    (unsigned long)xPortGetFreeHeapSize());
    DRV_Oled_Printf(oled, 6, "FLASH:%s", snap.log_ready ? "OK" : "ERR");
    DRV_Oled_Printf(oled, 7, "UP:%lus",
                    (unsigned long)(snap.uptime_ms / 1000U));
    (void)DRV_Oled_DrawFrame(oled);
    App_I2cUnlock();
}

/*
 * 最近记录页：显示 TaskStorage 缓存的最近落盘记录，最新在前。
 * 每条记录占 3 行，2 条记录加页头/页脚正好填满 8 行 OLED。
 */
static void Display_ShowRecent(void)
{
    const App_SelfTestStatus *status = App_GetSelfTestStatus();
    DRV_Oled *oled = App_GetOled();
    App_Snapshot snap;
    uint8_t record_count;
    uint8_t i;

    if ((status == NULL) || (oled == NULL) || !status->oled_ready)
    {
        return;
    }
    if (!App_State_GetSnapshot(App_GetState(), &snap, APP_STATE_LOCK_TIMEOUT_MS))
    {
        return;
    }
    if (!App_I2cLock(APP_I2C_LOCK_TIMEOUT_MS))
    {
        return;
    }

    record_count = snap.recent_record_count;
    if (record_count > (uint8_t)APP_RECENT_RECORD_COUNT)
    {
        record_count = (uint8_t)APP_RECENT_RECORD_COUNT;
    }

    DRV_Oled_ClearBuf(oled);
    DRV_Oled_Printf(oled, 0, "RECENT %u REC:%s",
                    (unsigned)record_count,
                    snap.recording ? "ON" : "OFF");

    if (record_count == 0U)
    {
        DRV_Oled_Printf(oled, 1, "NO RECORDS");
    }
    else
    {
        for (i = 0U; i < record_count; ++i)
        {
            const App_RecordView *record = &snap.recent_records[i];
            char temp_str[12];
            char pitch_str[12];
            char roll_str[12];
            uint8_t row = (uint8_t)(1U + ((uint32_t)i * 3U));

            (void)Conv_Temp10ToStr((int32_t)record->temp_x10, temp_str,
                                   (uint32_t)sizeof(temp_str));
            Display_FormatX10(record->pitch_x10, pitch_str, sizeof(pitch_str));
            Display_FormatX10(record->roll_x10, roll_str, sizeof(roll_str));

            /* date_bcd=0xYYYYMMDD、time_bcd=0x00HHMMSS，取月和日、时和分。 */
            DRV_Oled_Printf(oled, row, "#%lu %02lX-%02lX %02lX:%02lX",
                            (unsigned long)record->seq,
                            (unsigned long)((record->date_bcd >> 8) & 0xFFU),
                            (unsigned long)(record->date_bcd & 0xFFU),
                            (unsigned long)((record->time_bcd >> 16) & 0xFFU),
                            (unsigned long)((record->time_bcd >> 8) & 0xFFU));
            DRV_Oled_Printf(oled, (uint8_t)(row + 1U), "T:%sC L:%lu.%lu",
                            temp_str,
                            (unsigned long)(record->lux_x10 / 10U),
                            (unsigned long)(record->lux_x10 % 10U));
            DRV_Oled_Printf(oled, (uint8_t)(row + 2U), "P:%s R:%s F%02X",
                            pitch_str, roll_str,
                            (unsigned)record->flags);
        }
    }

    DRV_Oled_Printf(oled, 7, "TOTAL:%lu", (unsigned long)snap.log_count);
    (void)DRV_Oled_DrawFrame(oled);
    App_I2cUnlock();
}

/* PB1 短按切换记录开关；只改状态位，下一次 TaskSensor/TaskStorage 自然生效。 */
static void TaskDisplay_ToggleRecording(void)
{
    App_State *state = App_GetState();
    App_Snapshot *snapshot;

    if (state == NULL)
    {
        return;
    }
    snapshot = App_State_Lock(state, APP_STATE_LOCK_TIMEOUT_MS);
    if (snapshot != NULL)
    {
        snapshot->recording = !snapshot->recording;
        App_State_Unlock(state);
    }
}

/*
 * LED/蜂鸣器输出：
 *   - 无报警：LED 1 Hz 心跳；
 *   - 有报警：LED 5 Hz 快闪，蜂鸣器每秒短鸣 200 ms。
 * 时间基准与 BSP tick 一致，方便和驱动里的 DRV_Buzzer_Update 配合。
 */
static void TaskDisplay_UpdateAlarmOutputs(bool alarm, uint32_t now_ms,
                                           bool *alarm_was_on,
                                           uint32_t *last_beep_ms,
                                           uint32_t *last_led_ms)
{
    DRV_Buzzer *buzzer = App_GetBuzzer();
    DRV_LedOnOff *led = App_GetLed();
    const uint32_t led_period_ms = alarm ? APP_ALARM_LED_HALF_PERIOD_MS
                                         : APP_LED_HEARTBEAT_PERIOD_MS;

    if (buzzer != NULL)
    {
        DRV_Buzzer_Update(buzzer);
        if (alarm)
        {
            if (!(*alarm_was_on) ||
                ((now_ms - *last_beep_ms) >= APP_ALARM_BEEP_PERIOD_MS))
            {
                DRV_Buzzer_BeepForMs(buzzer, APP_ALARM_BEEP_DURATION_MS);
                *last_beep_ms = now_ms;
            }
        }
        else if (*alarm_was_on)
        {
            DRV_Buzzer_Off(buzzer);
        }
    }

    if (led != NULL)
    {
        if ((now_ms - *last_led_ms) >= led_period_ms)
        {
            DRV_LedOnOff_Toggle(led);
            *last_led_ms = now_ms;
        }
    }
    *alarm_was_on = alarm;
}

void TaskDisplay(void *argument)
{
    uint32_t now_ms = BSP_Time_GetTick();
    uint32_t last_mpu_ms = now_ms;
    uint32_t last_refresh_ms = now_ms;
    uint32_t last_led_ms = now_ms;
    uint32_t last_beep_ms = 0U;
    uint32_t selftest_start_ms;
    DisplayPage page = DISPLAY_PAGE_REALTIME;
    bool selftest_done = false;
    bool force_refresh = false;
    bool alarm_was_on = false;

    (void)argument;

    /* P9 的 TaskMonitor 会检查心跳；每轮循环都更新。 */
    (void)App_State_Heartbeat(App_GetState(), APP_TASK_ID_DISPLAY);

    /*
     * 上电先显示一帧自检/粗测页（F1），停留 2 s 后进入实时页
     * （默认页，PB0 可在实时/统计/最近记录三页间循环）。
     * 页面切换和刷新状态都在任务内，不阻塞其他任务。
     */
    TaskDisplay_UpdateMpu();
    Display_ShowSelfTest();
    selftest_start_ms = BSP_Time_GetTick();

    for (;;)
    {
        DRV_Button *button_page = App_GetButtonPage();
        DRV_Button *button_record = App_GetButtonRecord();
        bool alarm = alarm_was_on;

        now_ms = BSP_Time_GetTick();
        (void)App_State_Heartbeat(App_GetState(), APP_TASK_ID_DISPLAY);

        /*
         * PB0/PB1 事件由 EXTI 触发对象、这里周期性轮询产生。
         * 只处理短按；长按/双击不在本项目需求内，驱动返回 LONG 时忽略。
         */
        if ((button_page != NULL) &&
            (DRV_Button_IsActive(button_page) == DRV_BUTTON_EVENT_SHORT))
        {
            page = (DisplayPage)(((uint32_t)page + 1U) %
                                 (uint32_t)DISPLAY_PAGE_COUNT);
            force_refresh = true;
        }
        if ((button_record != NULL) &&
            (DRV_Button_IsActive(button_record) == DRV_BUTTON_EVENT_SHORT))
        {
            TaskDisplay_ToggleRecording();
            force_refresh = true;
        }

        if ((now_ms - last_mpu_ms) >= APP_MPU_UPDATE_PERIOD_MS)
        {
            TaskDisplay_UpdateMpu();
            last_mpu_ms = now_ms;
        }

        /* 报警状态由 TaskSensor 按回差更新；状态锁失败时沿用上次值。 */
        {
            App_Snapshot snapshot;

            if (App_State_GetSnapshot(App_GetState(), &snapshot,
                                      APP_STATE_LOCK_TIMEOUT_MS))
            {
                /*
                 * P9：TaskMonitor 判定心跳超时后会置 monitor_fault 并关闭
                 * 蜂鸣器；TaskDisplay 不能再按报警状态重新打开蜂鸣器。
                 */
                alarm = (!snapshot.monitor_fault) &&
                        (snapshot.temp_alarm || snapshot.tilt_alarm);
            }
        }
        TaskDisplay_UpdateAlarmOutputs(alarm, now_ms, &alarm_was_on,
                                       &last_beep_ms, &last_led_ms);

        if (!selftest_done)
        {
            if ((now_ms - selftest_start_ms) >= APP_DISPLAY_SELFTEST_MS)
            {
                selftest_done = true;
                force_refresh = true;
            }
        }

        if (selftest_done &&
            (force_refresh ||
             ((now_ms - last_refresh_ms) >= APP_DISPLAY_REFRESH_PERIOD_MS)))
        {
            if (page == DISPLAY_PAGE_REALTIME)
            {
                Display_ShowRealtime();
            }
            else if (page == DISPLAY_PAGE_STATS)
            {
                Display_ShowStats();
            }
            else if (page == DISPLAY_PAGE_RECENT)
            {
                Display_ShowRecent();
            }
            last_refresh_ms = now_ms;
            force_refresh = false;
        }
        vTaskDelay(pdMS_TO_TICKS(APP_TASK_DISPLAY_PERIOD_MS));
    }
}
