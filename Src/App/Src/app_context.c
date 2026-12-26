#include "app_context.h"
#include "app_config.h"
#include "bsp_adc.h"
#include "bsp_board.h"
#include "bsp_uart.h"
#include "drv_buzzer.h"
#include "drv_button.h"
#include "drv_led.h"
#include "drv_mpu6050.h"
#include "drv_w25q64.h"
#include "app_state.h"
#include "log_store.h"
#include "adc.h"
#include "i2c.h"
#include "rtc.h"
#include "spi.h"
#include "usart.h"
#include "FreeRTOS.h"
#include "semphr.h"

#include <stdio.h>
#include <string.h>

/* 应用层共享对象：调度器启动前初始化，之后由各任务通过接口访问。 */
static DRV_Oled s_oled;
static DRV_Mpu6050 s_mpu;
static BSP_Adc s_adc;
static BSP_Uart s_uart;
static DRV_W25q64 s_flash;
static Log_Store s_log;
static App_State s_state;
static SemaphoreHandle_t s_i2c_mutex;
static SemaphoreHandle_t s_rtc_mutex;
static App_SelfTestStatus s_self_test;
static DRV_Button s_button_page;
static DRV_Button s_button_record;
static DRV_Buzzer s_buzzer;
static DRV_LedOnOff s_led;

static void App_UartSend(const char *text);
static void App_ReportSelfTest(void);
static bool App_CheckRtc(void);

void App_Init(void)
{
    static const char boot_banner[] = APP_BOOT_BANNER;

    /*
     * P6：先把按键/LED/蜂鸣器对象绑定到 bsp_board 引脚。
     * EXTI0/1 已在 MX_GPIO_Init 中使能，提前初始化可让中断回调看到有效对象；
     * 这些调用只操作 GPIO，不依赖 HAL tick 和 RTOS。
     */
    DRV_Button_Init(&s_button_page,
                    Board_Port(BOARD_SIG_KEY_PAGE),
                    Board_PinOf(BOARD_SIG_KEY_PAGE),
                    BOARD_KEY_ACTIVE_STATE,
                    BOARD_KEY_DEBOUNCE_MS);
    DRV_Button_Init(&s_button_record,
                    Board_Port(BOARD_SIG_KEY_RECORD),
                    Board_PinOf(BOARD_SIG_KEY_RECORD),
                    BOARD_KEY_ACTIVE_STATE,
                    BOARD_KEY_DEBOUNCE_MS);
    DRV_LedOnOff_Init(&s_led,
                      Board_Port(BOARD_SIG_LED),
                      Board_PinOf(BOARD_SIG_LED),
                      BOARD_LED_ON_STATE);
    DRV_Buzzer_Init(&s_buzzer,
                    Board_Port(BOARD_SIG_BUZZER),
                    Board_PinOf(BOARD_SIG_BUZZER),
                    BOARD_BUZZER_ON_STATE);

    /*
     * 先启动串口接收通道，再发启动日志。
     * BSP_Uart_Init() 只挂 1 字节中断接收，不调用 FreeRTOS。
     */
    s_self_test.uart_ready = (BSP_Uart_Init(&s_uart, &huart1) == HAL_OK);
    if (s_self_test.uart_ready)
    {
        (void)BSP_Uart_Transmit(&s_uart, (const uint8_t *)boot_banner,
                                (uint16_t)(sizeof(boot_banner) - 1U),
                                APP_BOOT_UART_TIMEOUT_MS);
    }

    /* 只检查 bsp_board 引脚表本身（空脚、重复脚），不访问外设寄存器。 */
    s_self_test.board_ok = (Board_SelfCheck() == 0);

    /* ADC1 先校准再启动 DMA 循环转换；校准失败就不启动 DMA。 */
    s_self_test.adc_ready =
        (BSP_Adc_Init(&s_adc, &hadc1) == HAL_OK);
    if (s_self_test.adc_ready)
    {
        s_self_test.adc_ready = (BSP_Adc_Start(&s_adc) == HAL_OK);
    }

    /*
     * OLED 和 MPU6050 共用 I2C1（hi2c1）；驱动地址都按 8 位传入。
     * 两个 Init 内部有 HAL_Delay，必须留在调度器启动前执行。
     */
    s_self_test.oled_ready =
        (DRV_Oled_Init(&s_oled, &hi2c1, BOARD_OLED_I2C_ADDR_8BIT) == HAL_OK);
    s_self_test.mpu_ready =
        (DRV_Mpu6050_Init(&s_mpu, &hi2c1, BOARD_MPU6050_I2C_ADDR_8BIT,
                          BOARD_MPU6050_PERIOD_MS) == HAL_OK);

    /* W25Q64：先绑定 SPI/CS，再读 JEDEC ID 判断芯片是否在线。 */
    s_self_test.flash_ready = false;
    s_self_test.flash_jedec_id = 0U;
    if (DRV_W25q64_Init(&s_flash, &hspi1,
                        Board_Port(BOARD_SIG_SPI_CS),
                        Board_PinOf(BOARD_SIG_SPI_CS)) == HAL_OK)
    {
        uint32_t jedec_id = 0U;

        if (DRV_W25q64_ReadJedecId(&s_flash, &jedec_id) == HAL_OK)
        {
            s_self_test.flash_jedec_id = jedec_id;
            s_self_test.flash_ready = (jedec_id == BOARD_W25Q64_JEDEC_ID);
        }
    }

    /*
     * 日志存储初始化：读取两份元数据、必要时格式化，并从写指针扫描
     * 未落盘记录。内部会擦写 W25Q64，必须在调度器启动前、且在任何
     * 互斥锁创建之前完成，否则 FreeRTOS 临界区会屏蔽 TIM4 的 HAL tick，
     * 导致 SPI/HAL 的超时等待卡死。
     */
    s_self_test.log_ready = false;
    if (s_self_test.flash_ready)
    {
        s_self_test.log_ready = (Log_Store_Init(&s_log, &s_flash) == HAL_OK);
    }

    /*
     * RTC 自检：读一次时间和日期并检查字段范围。
     * 计划中的 §5.3 没有单独的 bsp_rtc，因此这里在组合根里做最小检查。
     */
    s_self_test.rtc_ready = App_CheckRtc();

    /* 把自检结果打到串口；必须在创建互斥锁之前，原因见下方注释。 */
    App_ReportSelfTest();

    /*
     * I2C 互斥锁、RTC 互斥锁和 App_State 状态锁必须放在所有 HAL 外设初始化、
     * 日志存储初始化和启动日志之后创建。
     * 在调度器启动前调用 xSemaphoreCreateMutex() 会进入 FreeRTOS 临界区，
     * 此时 port 层的 uxCriticalNesting 尚未归零，退出后 BASEPRI 不会恢复，
     * TIM4 的 HAL tick 中断会被一直屏蔽直到 osKernelStart()；若后面还有
     * HAL_Delay 或 HAL_I2C/HAL_UART 超时等依赖 HAL_GetTick() 的调用，就会卡死。
     * 创建失败也继续启动，任务里会跳过相应访问。
     */
    s_i2c_mutex = xSemaphoreCreateMutex();
    s_self_test.i2c_mutex_ready = (s_i2c_mutex != NULL);
    /*
     * P8：TaskSensor 读时间、TaskComm 执行 SETTIME/STATUS 时都要访问 hrtc，
     * 用独立互斥锁保护，避免日期时间在读取过程中被改写。
     */
    s_rtc_mutex = xSemaphoreCreateMutex();

    /*
     * App_State_Init() 内部同样创建互斥锁，因此放在最后；它之后只允许
     * osKernelInitialize()/任务创建等 RTOS 调用，不能再调用 HAL tick 相关接口。
     */
    s_self_test.state_ready = App_State_Init(&s_state);

    /*
     * 调度器尚未启动，此时没有任务并发访问，直接填写初始快照。
     * 这样 TaskSensor 采样和 TaskComm 的第一次 STATUS 就能拿到正确的
     * 日志计数/序号，不必等 TaskStorage 第一次运行。
     */
    if (s_self_test.state_ready)
    {
        s_state.snapshot.log_ready = s_self_test.log_ready;
        s_state.snapshot.flash_error = !s_self_test.log_ready;
        if (s_self_test.log_ready)
        {
            s_state.snapshot.log_count = Log_Store_GetCount(&s_log);
            s_state.snapshot.log_oldest_seq = Log_Store_GetOldestSeq(&s_log);
            s_state.snapshot.log_next_seq = Log_Store_GetNextSeq(&s_log);
            s_state.snapshot.log_write_sector = (uint32_t)s_log.write_sector;
            s_state.snapshot.log_write_offset = (uint32_t)s_log.write_offset;
        }
    }
}

DRV_Oled *App_GetOled(void)
{
    return &s_oled;
}

DRV_Mpu6050 *App_GetMpu(void)
{
    return &s_mpu;
}

BSP_Adc *App_GetAdc(void)
{
    return &s_adc;
}

BSP_Uart *App_GetUart(void)
{
    return &s_uart;
}

DRV_W25q64 *App_GetFlash(void)
{
    return &s_flash;
}

Log_Store *App_GetLogStore(void)
{
    return &s_log;
}

App_State *App_GetState(void)
{
    return &s_state;
}

const App_SelfTestStatus *App_GetSelfTestStatus(void)
{
    return &s_self_test;
}

DRV_Button *App_GetButtonPage(void)
{
    return &s_button_page;
}

DRV_Button *App_GetButtonRecord(void)
{
    return &s_button_record;
}

DRV_Buzzer *App_GetBuzzer(void)
{
    return &s_buzzer;
}

DRV_LedOnOff *App_GetLed(void)
{
    return &s_led;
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

static void App_UartSend(const char *text)
{
    if ((s_self_test.uart_ready == false) || (text == NULL))
    {
        return;
    }

    (void)BSP_Uart_Transmit(&s_uart, (const uint8_t *)text,
                            (uint16_t)strlen(text),
                            APP_BOOT_UART_TIMEOUT_MS);
}

static void App_ReportSelfTest(void)
{
    char line[32];

    if (s_self_test.uart_ready == false)
    {
        return;
    }

    snprintf(line, sizeof(line), "OLED:%s\r\n",
             s_self_test.oled_ready ? "OK" : "FAIL");
    App_UartSend(line);

    snprintf(line, sizeof(line), "MPU:%s\r\n",
             s_self_test.mpu_ready ? "OK" : "FAIL");
    App_UartSend(line);

    if (s_self_test.flash_ready)
    {
        snprintf(line, sizeof(line), "FLASH:%06lX\r\n",
                 (unsigned long)s_self_test.flash_jedec_id);
    }
    else
    {
        snprintf(line, sizeof(line), "FLASH:ERR\r\n");
    }
    App_UartSend(line);

    snprintf(line, sizeof(line), "RTC:%s\r\n",
             s_self_test.rtc_ready ? "OK" : "FAIL");
    App_UartSend(line);

    /* 额外的运行状态，方便 P3 现场排错；不影响上面的四项自检结果。 */
    snprintf(line, sizeof(line), "ADC:%s\r\n",
             s_self_test.adc_ready ? "OK" : "FAIL");
    App_UartSend(line);

    snprintf(line, sizeof(line), "UART:%s\r\n",
             s_self_test.uart_ready ? "OK" : "FAIL");
    App_UartSend(line);

    /* F9：两份元数据都无效时 Log_Store_Init() 会格式化，这里给出明确提示。 */
    if (s_log.formatted)
    {
        App_UartSend("META:INIT\r\n");
    }
}

/* 将 0~99 的十进制数压成两位 BCD，例如 26 → 0x26。 */
static uint8_t App_ToBcd(uint8_t value)
{
    return (uint8_t)(((value / 10U) << 4U) | (value % 10U));
}

/* 闰年判断：F1 的 RTC 年份按 2000~2099 年解释。 */
static bool App_IsLeapYear(uint16_t year)
{
    return (((year % 4U) == 0U) && ((year % 100U) != 0U)) ||
           ((year % 400U) == 0U);
}

/* 返回指定年月的天数；非法月份返回 0。 */
static uint8_t App_DaysInMonth(uint16_t year, uint8_t month)
{
    static const uint8_t days[12] = {31U, 28U, 31U, 30U, 31U, 30U,
                                     31U, 31U, 30U, 31U, 30U, 31U};

    if ((month < 1U) || (month > 12U))
    {
        return 0U;
    }
    if ((month == 2U) && App_IsLeapYear(year))
    {
        return 29U;
    }
    return days[month - 1U];
}

/* 计算星期：返回 1=周一 ... 7=周日，供 HAL_RTC_SetDate 使用。 */
static uint8_t App_Weekday(uint16_t year, uint8_t month, uint8_t day)
{
    static const uint8_t offsets[12] = {0U, 3U, 2U, 5U, 0U, 3U,
                                        5U, 1U, 4U, 6U, 2U, 4U};
    uint32_t y = year;
    uint32_t w;

    if ((month < 1U) || (month > 12U))
    {
        return 1U;
    }
    if (month < 3U)
    {
        y--;
    }
    w = (y + (y / 4U) - (y / 100U) + (y / 400U) +
         (uint32_t)offsets[month - 1U] + (uint32_t)day) % 7U;
    return (uint8_t)((w == 0U) ? 7U : w);
}

/*
 * RTC 无锁读取实现。
 * 调度器启动前的自检直接调用它；任务上下文通过 App_RtcReadDateTime() 加锁调用。
 */
static bool App_RtcReadDateTimeRaw(uint32_t *date_bcd, uint32_t *time_bcd)
{
    RTC_TimeTypeDef time = {0};
    RTC_DateTypeDef date = {0};
    uint32_t year;

    if ((date_bcd == NULL) || (time_bcd == NULL))
    {
        return false;
    }

    if (HAL_RTC_GetTime(&hrtc, &time, RTC_FORMAT_BIN) != HAL_OK)
    {
        return false;
    }
    /* F1 的 RTC 读取时间后必须再读日期，才能释放影子寄存器。 */
    if (HAL_RTC_GetDate(&hrtc, &date, RTC_FORMAT_BIN) != HAL_OK)
    {
        return false;
    }

    if ((time.Hours > 23U) || (time.Minutes > 59U) || (time.Seconds > 59U))
    {
        return false;
    }
    if ((date.Month < 1U) || (date.Month > 12U) ||
        (date.Date < 1U) || (date.Date > 31U) || (date.Year > 99U))
    {
        return false;
    }

    /* F1 的 RTC 只给 00~99 年，这里按 2000~2099 年换算。 */
    year = 2000U + (uint32_t)date.Year;
    *date_bcd = ((uint32_t)App_ToBcd((uint8_t)(year / 100U)) << 24U) |
                ((uint32_t)App_ToBcd((uint8_t)(year % 100U)) << 16U) |
                ((uint32_t)App_ToBcd((uint8_t)date.Month) << 8U) |
                (uint32_t)App_ToBcd((uint8_t)date.Date);
    *time_bcd = ((uint32_t)App_ToBcd((uint8_t)time.Hours) << 16U) |
                ((uint32_t)App_ToBcd((uint8_t)time.Minutes) << 8U) |
                (uint32_t)App_ToBcd((uint8_t)time.Seconds);
    return true;
}

/*
 * 公共 RTC 读取接口：任务中与 SETTIME/STATUS 串行化。
 * rtc_mutex 可能为 NULL（App_Init 自检阶段尚未创建），此时直接读取即可。
 */
bool App_RtcReadDateTime(uint32_t *date_bcd, uint32_t *time_bcd)
{
    bool locked = false;
    bool ok;

    if (s_rtc_mutex != NULL)
    {
        if (xSemaphoreTake(s_rtc_mutex,
                           pdMS_TO_TICKS(APP_RTC_LOCK_TIMEOUT_MS)) != pdTRUE)
        {
            return false;
        }
        locked = true;
    }

    ok = App_RtcReadDateTimeRaw(date_bcd, time_bcd);
    if (locked)
    {
        (void)xSemaphoreGive(s_rtc_mutex);
    }
    return ok;
}

/*
 * 设置 RTC 时间与日期（SETTIME 命令使用）。
 * 时间寄存器先写，再写日期；星期由日期计算，避免日期正确而 WeekDay 为 0。
 */
bool App_RtcSetDateTime(uint16_t year, uint8_t month, uint8_t day,
                        uint8_t hour, uint8_t minute, uint8_t second)
{
    RTC_TimeTypeDef time = {0};
    RTC_DateTypeDef date = {0};
    HAL_StatusTypeDef status;

    if ((s_rtc_mutex == NULL) ||
        (year < 2000U) || (year > 2099U) ||
        (month < 1U) || (month > 12U) ||
        (day < 1U) || (day > App_DaysInMonth(year, month)) ||
        (hour > 23U) || (minute > 59U) || (second > 59U))
    {
        return false;
    }
    if (xSemaphoreTake(s_rtc_mutex,
                       pdMS_TO_TICKS(APP_RTC_LOCK_TIMEOUT_MS)) != pdTRUE)
    {
        return false;
    }

    time.Hours = hour;
    time.Minutes = minute;
    time.Seconds = second;
    date.WeekDay = App_Weekday(year, month, day);
    date.Month = month;
    date.Date = day;
    date.Year = (uint8_t)(year - 2000U);

    status = HAL_RTC_SetTime(&hrtc, &time, RTC_FORMAT_BIN);
    if (status == HAL_OK)
    {
        status = HAL_RTC_SetDate(&hrtc, &date, RTC_FORMAT_BIN);
    }
    (void)xSemaphoreGive(s_rtc_mutex);
    return (status == HAL_OK);
}

static bool App_CheckRtc(void)
{
    uint32_t date_bcd = 0U;
    uint32_t time_bcd = 0U;
    /* 此时 rtc_mutex 尚未创建，使用无锁版本完成上电自检。 */
    return App_RtcReadDateTimeRaw(&date_bcd, &time_bcd);
}
