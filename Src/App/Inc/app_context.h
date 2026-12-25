#ifndef LOGGER8_APP_CONTEXT_H
#define LOGGER8_APP_CONTEXT_H

#include <stdbool.h>
#include <stdint.h>

#include "drv_oled.h"

/*
 * 启动自检结果。
 *
 * App_Init() 在调度器启动前一次性填好；之后所有任务只读。
 * 每个字段都是“是否成功”，失败原因由对应驱动返回的 HAL 状态决定，
 * P2 先只显示 OK/FAIL，后续需要时再扩展成错误码。
 */
typedef struct
{
    bool board_ok;          /* bsp_board 引脚表自检通过 */
    bool i2c_mutex_ready;   /* I2C 互斥锁创建成功 */
    bool oled_ready;        /* OLED 在线并且初始化成功 */
    bool mpu_ready;         /* MPU6050 在线并且初始化成功 */
} App_SelfTestStatus;

/* 调度器启动前调用：发启动日志、建互斥锁、初始化 OLED/MPU。 */
void App_Init(void);

/* 取得共享 OLED 对象和只读的自检结果。 */
DRV_Oled *App_GetOled(void);
const App_SelfTestStatus *App_GetSelfTestStatus(void);

/*
 * 共享 I2C1 的最小互斥接口。
 *
 * 约定所有任务访问 OLED/MPU 前先 App_I2cLock()，用完 App_I2cUnlock()；
 * 这样后续 TaskSensor 和 TaskDisplay 不会同时改 I2C1。
 */
bool App_I2cLock(uint32_t timeout_ms);
void App_I2cUnlock(void);

#endif /* LOGGER8_APP_CONTEXT_H */
