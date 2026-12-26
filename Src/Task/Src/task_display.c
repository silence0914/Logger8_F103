#include "app_tasks.h"
#include "app_config.h"
#include "app_context.h"
#include "app_state.h"
#include "app_convert.h"
#include "bsp_adc.h"
#include "bsp_board.h"
#include "drv_mpu6050.h"
#include "ftos_tool.h"
#include "FreeRTOS.h"
#include "task.h"

#include <string.h>

/*
 * 显示 M1 自检 / 粗测页。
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
    DRV_Oled_Printf(oled, 0, "%s M1", APP_NAME);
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

void TaskDisplay(void *argument)
{
    TickType_t last_toggle;
    TickType_t last_refresh;
    TickType_t last_mpu_update;

    (void)argument;
    last_toggle = xTaskGetTickCount();
    last_refresh = last_toggle;
    last_mpu_update = last_toggle;

    /* P9 的 TaskMonitor 会检查心跳；这里先每轮更新，不改变显示逻辑。 */
    (void)App_State_Heartbeat(App_GetState(), APP_TASK_ID_DISPLAY);

    /* 上电先显示一帧自检/粗测页，之后每 500ms 刷新一次。 */
    TaskDisplay_UpdateMpu();
    Display_ShowSelfTest();

    for (;;)
    {
        TickType_t now = xTaskGetTickCount();
        (void)App_State_Heartbeat(App_GetState(), APP_TASK_ID_DISPLAY);

        if ((now - last_mpu_update) >= pdMS_TO_TICKS(APP_MPU_UPDATE_PERIOD_MS))
        {
            TaskDisplay_UpdateMpu();
            last_mpu_update = now;
        }

        if ((now - last_refresh) >= pdMS_TO_TICKS(APP_DISPLAY_REFRESH_PERIOD_MS))
        {
            Display_ShowSelfTest();
            last_refresh = now;
        }

        if ((now - last_toggle) >= pdMS_TO_TICKS(APP_LED_HEARTBEAT_PERIOD_MS))
        {
            /* 板载 LED 的端口和引脚从 bsp_board 取，任务里不写死 GPIO。 */
            HAL_GPIO_TogglePin(Board_Port(BOARD_SIG_LED),
                               Board_PinOf(BOARD_SIG_LED));
            last_toggle = now;
        }
        vTaskDelay(pdMS_TO_TICKS(APP_TASK_DISPLAY_PERIOD_MS));
    }
}
