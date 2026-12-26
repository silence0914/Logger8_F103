#ifndef LOGGER8_APP_CONTEXT_H
#define LOGGER8_APP_CONTEXT_H

#include <stdbool.h>
#include <stdint.h>

#include "bsp_adc.h"
#include "bsp_uart.h"
#include "drv_mpu6050.h"
#include "drv_oled.h"
#include "drv_w25q64.h"
#include "app_state.h"
#include "log_store.h"

/*
 * 启动自检结果。
 *
 * App_Init() 在调度器启动前一次性填好；之后所有任务只读。
 * oled/mpu/flash/rtc 是 F1 要求的四项自检；
 * adc/uart/board/i2c_mutex_ready/log_ready/state_ready 是程序运行需要的状态。
 */
typedef struct
{
    bool board_ok;          /* bsp_board 引脚表自检通过 */
    bool i2c_mutex_ready;   /* I2C 互斥锁创建成功 */
    bool oled_ready;        /* OLED 在线并且初始化成功 */
    bool mpu_ready;         /* MPU6050 在线并且初始化成功 */
    bool flash_ready;       /* W25Q64 在线且 JEDEC ID 正确 */
    bool log_ready;         /* 日志存储初始化/恢复成功 */
    bool rtc_ready;         /* RTC 时间/日期读取正常 */
    bool adc_ready;         /* ADC 校准和 DMA 启动成功 */
    bool uart_ready;        /* 串口接收初始化成功 */
    bool state_ready;       /* App_State 互斥状态对象创建成功 */
    uint32_t flash_jedec_id;/* 读回的 JEDEC ID，失败为 0 */
} App_SelfTestStatus;

/* 调度器启动前调用：初始化外设和日志存储、发启动日志和自检结果、最后建互斥锁。 */
void App_Init(void);

/*
 * 读取 RTC 时间/日期并转成 BCD 定点数：
 *   date_bcd = 0xYYYYMMDD，time_bcd = 0x00HHMMSS。
 * 例如 2026-12-25 21:00:00 → date_bcd=0x20261225，time_bcd=0x00210000。
 * 读取失败或字段越界返回 false，输出参数不变。P5 由 TaskSensor 调用。
 */
bool App_RtcReadDateTime(uint32_t *date_bcd, uint32_t *time_bcd);

/* 取得各共享驱动对象和只读的自检结果。 */
DRV_Oled *App_GetOled(void);
DRV_Mpu6050 *App_GetMpu(void);
BSP_Adc *App_GetAdc(void);
BSP_Uart *App_GetUart(void);
DRV_W25q64 *App_GetFlash(void);
Log_Store *App_GetLogStore(void);
App_State *App_GetState(void);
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
