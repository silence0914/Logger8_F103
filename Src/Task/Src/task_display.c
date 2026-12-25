#include "app_tasks.h"
#include "app_config.h"
#include "app_context.h"
#include "bsp_board.h"
#include "FreeRTOS.h"
#include "task.h"

/*
 * 显示 P2 自检页。
 *
 * DRV_Oled_Printf 只改显存，必须再调 DRV_Oled_DrawFrame 才会通过 I2C 上屏；
 * 上屏前拿 I2C 互斥锁，避免和后续 MPU 读取同时访问 hi2c1。
 */
static void Display_ShowSelfTest(void)
{
    const App_SelfTestStatus *status = App_GetSelfTestStatus();
    DRV_Oled *oled = App_GetOled();

    if ((status == NULL) || (oled == NULL) || !status->oled_ready)
    {
        return;
    }

    if (!App_I2cLock(APP_I2C_LOCK_TIMEOUT_MS))
    {
        return;
    }

    DRV_Oled_ClearBuf(oled);
    DRV_Oled_Printf(oled, 0, "%s P2", APP_NAME);
    DRV_Oled_Printf(oled, 1, "Self-Test");
    DRV_Oled_Printf(oled, 2, "OLED : %s", status->oled_ready ? "OK" : "FAIL");
    DRV_Oled_Printf(oled, 3, "MPU  : %s", status->mpu_ready ? "OK" : "FAIL");
    DRV_Oled_Printf(oled, 4, "I2C  : %s", status->i2c_mutex_ready ? "OK" : "FAIL");
    DRV_Oled_Printf(oled, 5, "BOARD: %s", status->board_ok ? "OK" : "FAIL");
    (void)DRV_Oled_DrawFrame(oled);

    App_I2cUnlock();
}

void TaskDisplay(void *argument)
{
    TickType_t last_toggle;
    TickType_t last_refresh;

    (void)argument;
    last_toggle = xTaskGetTickCount();
    last_refresh = last_toggle;

    /* 上电先显示一帧自检页，之后每 500ms 刷新一次。 */
    Display_ShowSelfTest();

    for (;;)
    {
        TickType_t now = xTaskGetTickCount();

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
