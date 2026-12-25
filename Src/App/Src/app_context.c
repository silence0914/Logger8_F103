#include "app_context.h"
#include "app_config.h"
#include "bsp_board.h"
#include "drv_mpu6050.h"
#include "i2c.h"
#include "usart.h"
#include "FreeRTOS.h"
#include "semphr.h"

/* 应用层共享对象：调度器启动前初始化，之后由各任务通过接口访问。 */
static DRV_Oled s_oled;
static DRV_Mpu6050 s_mpu;
static SemaphoreHandle_t s_i2c_mutex;
static App_SelfTestStatus s_self_test;

void App_Init(void)
{
    static const char boot_banner[] = APP_BOOT_BANNER;

    if (HAL_UART_Transmit(&huart1, (uint8_t *)boot_banner,
                          (uint16_t)(sizeof(boot_banner) - 1U),
                          APP_BOOT_UART_TIMEOUT_MS) != HAL_OK)
    {
        /* 启动日志发送失败不阻止调度器启动；P4 接入 App_State 后记录该错误。 */
    }

    /* 只检查 bsp_board 引脚表本身（空脚、重复脚），不访问外设寄存器。 */
    s_self_test.board_ok = (Board_SelfCheck() == 0);

    /*
     * OLED 和 MPU6050 共用 I2C1（hi2c1）；驱动地址都按 8 位传入。
     * 两个 Init 内部有 HAL_Delay，必须留在调度器启动前执行。
     */
    s_self_test.oled_ready =
        (DRV_Oled_Init(&s_oled, &hi2c1, BOARD_OLED_I2C_ADDR_8BIT) == HAL_OK);
    s_self_test.mpu_ready =
        (DRV_Mpu6050_Init(&s_mpu, &hi2c1, BOARD_MPU6050_I2C_ADDR_8BIT,
                          BOARD_MPU6050_PERIOD_MS) == HAL_OK);

    /*
     * 互斥锁必须放在所有 HAL 外设初始化之后创建。
     * 在调度器启动前调用 xSemaphoreCreateMutex() 会进入 FreeRTOS 临界区，
     * 此时 port 层的 uxCriticalNesting 尚未归零，退出后 BASEPRI 不会恢复，
     * TIM4 的 HAL tick 中断会被一直屏蔽直到 osKernelStart()；若后面还有
     * HAL_Delay 或 HAL_I2C 超时等依赖 HAL_GetTick() 的调用，就会卡死。
     * 创建失败也继续启动，任务里只显示 I2C: FAIL，不会访问 I2C。
     */
    s_i2c_mutex = xSemaphoreCreateMutex();
    s_self_test.i2c_mutex_ready = (s_i2c_mutex != NULL);
}

DRV_Oled *App_GetOled(void)
{
    return &s_oled;
}

const App_SelfTestStatus *App_GetSelfTestStatus(void)
{
    return &s_self_test;
}

bool App_I2cLock(uint32_t timeout_ms)
{
    if (s_i2c_mutex == NULL)
    {
        return false;
    }

    return (xSemaphoreTake(s_i2c_mutex, pdMS_TO_TICKS(timeout_ms)) == pdTRUE);
}

void App_I2cUnlock(void)
{
    if (s_i2c_mutex != NULL)
    {
        (void)xSemaphoreGive(s_i2c_mutex);
    }
}
