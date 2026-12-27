#include <stdio.h>
#include <string.h>

#include "FreeRTOS.h"
#include "queue.h"
#include "semphr.h"
#include "task.h"

#include "app_config.h"
#include "app_context.h"
#include "app_state.h"
#include "app_tasks.h"
#include "bsp_uart.h"
#include "log_store.h"

/* TaskComm 独占的串口行拼装缓冲区；大小按 KICKOFF 的 64 字符上限。 */
static char s_line[APP_COMMAND_LINE_MAX + 1U];
static uint16_t s_line_len;
static bool s_line_overflow;

static char TaskComm_ToUpper(char c)
{
    if ((c >= 'a') && (c <= 'z'))
    {
        return (char)(c - 'a' + 'A');
    }
    return c;
}

static bool TaskComm_EqualsIgnoreCase(const char *a, const char *b)
{
    while ((*a != '\0') && (*b != '\0'))
    {
        if (TaskComm_ToUpper(*a) != TaskComm_ToUpper(*b))
        {
            return false;
        }
        a++;
        b++;
    }
    return ((*a == '\0') && (*b == '\0'));
}

/* 发送一段以 '\0' 结尾的固定文本；内部统一使用串口发送超时。 */
static void TaskComm_SendText(const char *text)
{
    BSP_Uart *uart = App_GetUart();

    if ((uart == NULL) || (text == NULL))
    {
        return;
    }
    (void)BSP_Uart_Transmit(uart, (const uint8_t *)text,
                            (uint16_t)strlen(text),
                            APP_BOOT_UART_TIMEOUT_MS);
}

/* HELP 的命令清单；V11 只要求列出命令，这里每行给一个命令。 */
static void TaskComm_SendHelp(void)
{
    TaskComm_SendText("HELP\r\n"
                      "STATUS\r\n"
                      "DUMP 1..20\r\n"
                      "SETTIME yyyy-MM-dd HH:mm:ss\r\n");
}

/*
 * 从字符串当前位置解析固定长度的十进制数字。
 * 解析成功时把游标前进 count 个字符，不处理符号、小数点或空格。
 */
static bool TaskComm_ParseDigits(const char **cursor, uint8_t count,
                                 uint32_t *value)
{
    uint32_t parsed = 0U;
    uint8_t i;

    if ((cursor == NULL) || (*cursor == NULL) || (value == NULL))
    {
        return false;
    }
    for (i = 0U; i < count; ++i)
    {
        char c = (*cursor)[i];

        if ((c < '0') || (c > '9'))
        {
            return false;
        }
        parsed = (parsed * 10U) + (uint32_t)(c - '0');
    }
    *cursor += count;
    *value = parsed;
    return true;
}

/* 解析 SETTIME 的参数：yyyy-MM-dd HH:mm:ss（日期与时间之间允许空格）。 */
static bool TaskComm_ParseSetTime(const char *arg,
                                  uint32_t *year, uint32_t *month,
                                  uint32_t *day, uint32_t *hour,
                                  uint32_t *minute, uint32_t *second)
{
    const char *p = arg;
    uint32_t y;
    uint32_t mo;
    uint32_t d;
    uint32_t h;
    uint32_t mi;
    uint32_t s;

    if ((arg == NULL) || (year == NULL) || (month == NULL) ||
        (day == NULL) || (hour == NULL) || (minute == NULL) ||
        (second == NULL))
    {
        return false;
    }

    if (!TaskComm_ParseDigits(&p, 4U, &y) || (*p != '-'))
    {
        return false;
    }
    p++;
    if (!TaskComm_ParseDigits(&p, 2U, &mo) || (*p != '-'))
    {
        return false;
    }
    p++;
    if (!TaskComm_ParseDigits(&p, 2U, &d) || (*p != ' '))
    {
        return false;
    }
    while (*p == ' ')
    {
        p++;
    }
    if (!TaskComm_ParseDigits(&p, 2U, &h) || (*p != ':'))
    {
        return false;
    }
    p++;
    if (!TaskComm_ParseDigits(&p, 2U, &mi) || (*p != ':'))
    {
        return false;
    }
    p++;
    if (!TaskComm_ParseDigits(&p, 2U, &s) || (*p != '\0'))
    {
        return false;
    }

    *year = y;
    *month = mo;
    *day = d;
    *hour = h;
    *minute = mi;
    *second = s;
    return true;
}

/* 把一个 BCD 字节转成十进制数值，例如 0x24 → 24。 */
static uint8_t TaskComm_BcdToDec(uint8_t value)
{
    return (uint8_t)((((uint32_t)(value >> 4U)) * 10U) + (value & 0x0FU));
}

/* 去掉命令首尾的空格/TAB；中间内容保持原样。 */
static void TaskComm_Trim(char *line)
{
    char *start = line;
    size_t len;

    while ((*start == ' ') || (*start == '\t'))
    {
        start++;
    }
    len = strlen(start);
    while ((len > 0U) &&
           ((start[len - 1U] == ' ') || (start[len - 1U] == '\t')))
    {
        start[len - 1U] = '\0';
        len--;
    }
    if (start != line)
    {
        memmove(line, start, len + 1U);
    }
}

/* 串口 CSV：全部整数/定点，不使用浮点 printf。 */
static void TaskComm_PrintCsv(const Log_Record *record)
{
    BSP_Uart *uart = App_GetUart();
    char line[160];
    int len;

    if ((uart == NULL) || (record == NULL))
    {
        return;
    }

    len = snprintf(line, sizeof(line),
                   "CSV,%lu,%lu,%08lX,%06lX,%d,%u,%d,%d,%u,%u\r\n",
                   (unsigned long)record->seq,
                   (unsigned long)record->uptime_ms,
                   (unsigned long)record->date_bcd,
                   (unsigned long)record->time_bcd,
                   (int)record->temp_x10,
                   (unsigned int)record->lux_x10,
                   (int)record->pitch_x10,
                   (int)record->roll_x10,
                   (unsigned int)record->thr_x10,
                   (unsigned int)record->flags);
    if ((len > 0) && (len < (int)sizeof(line)))
    {
        (void)BSP_Uart_Transmit(uart, (const uint8_t *)line,
                                (uint16_t)len, APP_BOOT_UART_TIMEOUT_MS);
    }
}

/*
 * STATUS：保留 P5 的 count/seq/oldest/next_seq/drop/flash/rec/alarm，
 * P8 补齐当前 RTC 日期时间与各任务栈水位（单位 words）；
 * P9 增加堆最小值、Monitor 栈水位、错误计数和各任务心跳统计。
 * 第一行保持原有字段，第二行输出 P9 监控统计，避免第一行超出缓冲区。
 */
static void TaskComm_SendStatus(void)
{
    BSP_Uart *uart = App_GetUart();
    App_Snapshot snapshot;
    char line[300];
    char date_text[11] = "NA";
    char time_text[9] = "NA";
    uint32_t date_bcd = 0U;
    uint32_t time_bcd = 0U;
    bool rtc_ok;
    unsigned int alarm = 0U;
    uint32_t last_seq;
    int len;

    if (uart == NULL)
    {
        return;
    }
    if (!App_State_GetSnapshot(App_GetState(), &snapshot,
                               APP_STATE_LOCK_TIMEOUT_MS))
    {
        TaskComm_SendText("STATUS ERR\r\n");
        return;
    }

    /* 直接读一次 RTC，保证 SETTIME 后立刻发送 STATUS 也能看到新时间。 */
    rtc_ok = App_RtcReadDateTime(&date_bcd, &time_bcd);
    if (rtc_ok)
    {
        uint32_t year = ((uint32_t)TaskComm_BcdToDec((uint8_t)(date_bcd >> 24U)) *
                         100U) +
                        (uint32_t)TaskComm_BcdToDec((uint8_t)(date_bcd >> 16U));
        uint32_t month = (uint32_t)TaskComm_BcdToDec((uint8_t) (date_bcd >> 8U));
        uint32_t day = (uint32_t)TaskComm_BcdToDec((uint8_t)date_bcd);
        uint32_t hour = (uint32_t)TaskComm_BcdToDec((uint8_t)(time_bcd >> 16U));
        uint32_t minute = (uint32_t)TaskComm_BcdToDec((uint8_t)(time_bcd >> 8U));
        uint32_t second = (uint32_t)TaskComm_BcdToDec((uint8_t)time_bcd);

        (void)snprintf(date_text, sizeof(date_text), "%04lu-%02lu-%02lu",
                       (unsigned long)year, (unsigned long)month,
                       (unsigned long)day);
        (void)snprintf(time_text, sizeof(time_text), "%02lu:%02lu:%02lu",
                       (unsigned long)hour, (unsigned long)minute,
                       (unsigned long)second);
    }

    last_seq = (snapshot.log_next_seq > LOG_SEQ_FIRST)
               ? (snapshot.log_next_seq - 1U) : 0U;
    if (snapshot.temp_alarm)
    {
        alarm |= APP_RECORD_FLAG_TEMP_ALARM;
    }
    if (snapshot.tilt_alarm)
    {
        alarm |= APP_RECORD_FLAG_TILT_ALARM;
    }

    len = snprintf(line, sizeof(line),
                   "STATUS count=%lu seq=%lu oldest=%lu next_seq=%lu drop=%lu "
                   "flash=%s rec=%s rtc=%s date=%s time=%s heap=%lu alarm=%u "
                   "stack=sensor=%lu storage=%lu comm=%lu display=%lu\r\n",
                   (unsigned long)snapshot.log_count,
                   (unsigned long)last_seq,
                   (unsigned long)snapshot.log_oldest_seq,
                   (unsigned long)snapshot.log_next_seq,
                   (unsigned long)snapshot.log_drop_count,
                   (snapshot.log_ready && (!snapshot.flash_error)) ? "OK" : "ERR",
                   snapshot.recording ? "ON" : "OFF",
                   rtc_ok ? "OK" : "FAIL",
                   date_text,
                   time_text,
                   (unsigned long)snapshot.heap_free,
                   alarm,
                   (unsigned long)snapshot.stack_watermarks[APP_TASK_ID_SENSOR],
                   (unsigned long)snapshot.stack_watermarks[APP_TASK_ID_STORAGE],
                   (unsigned long)snapshot.stack_watermarks[APP_TASK_ID_COMM],
                   (unsigned long)snapshot.stack_watermarks[APP_TASK_ID_DISPLAY]);
    if ((len > 0) && (len < (int)sizeof(line)))
    {
        (void)BSP_Uart_Transmit(uart, (const uint8_t *)line,
                                (uint16_t)len, APP_BOOT_UART_TIMEOUT_MS);
    }

    len = snprintf(line, sizeof(line),
                   "STATUS heap_min=%lu stack_monitor=%lu "
                   "err=flash:%lu,i2c:%lu,mpu:%lu,adc:%lu,uart:%lu "
                   "hb=mon:%lu,sensor:%lu,storage:%lu,comm:%lu,display:%lu\r\n",
                   (unsigned long)snapshot.heap_min_ever,
                   (unsigned long)snapshot.stack_watermarks[APP_TASK_ID_MONITOR],
                   (unsigned long)snapshot.flash_error_count,
                   (unsigned long)snapshot.i2c_error_count,
                   (unsigned long)snapshot.mpu_error_count,
                   (unsigned long)snapshot.adc_error_count,
                   (unsigned long)snapshot.uart_error_count,
                   (unsigned long)snapshot.heartbeats[APP_TASK_ID_MONITOR],
                   (unsigned long)snapshot.heartbeats[APP_TASK_ID_SENSOR],
                   (unsigned long)snapshot.heartbeats[APP_TASK_ID_STORAGE],
                   (unsigned long)snapshot.heartbeats[APP_TASK_ID_COMM],
                   (unsigned long)snapshot.heartbeats[APP_TASK_ID_DISPLAY]);
    if ((len > 0) && (len < (int)sizeof(line)))
    {
        (void)BSP_Uart_Transmit(uart, (const uint8_t *)line,
                                (uint16_t)len, APP_BOOT_UART_TIMEOUT_MS);
    }
}

/*
 * 处理 DUMP n：只做参数校验并投递请求。
 * 真正读取 Flash 与 DUMP_BEGIN/记录/DUMP_END 由 TaskStorage 完成，
 * TaskComm 只负责串口输出，保持 W25Q64 的单所有权。
 */
static void TaskComm_HandleDump(const char *arg)
{
    const char *p = arg;
    uint32_t value = 0U;
    uint32_t digits = 0U;
    QueueHandle_t request_queue;
    App_CommRequest request;

    if ((p == NULL) || (*p == '\0'))
    {
        TaskComm_SendText("DUMP_ERR\r\n");
        return;
    }
    while (*p != '\0')
    {
        if ((*p < '0') || (*p > '9') || (digits >= 2U))
        {
            TaskComm_SendText("DUMP_ERR\r\n");
            return;
        }
        value = (value * 10U) + (uint32_t)(*p - '0');
        digits++;
        p++;
    }
    if ((digits == 0U) || (value < 1U) || (value > APP_DUMP_MAX_RECORDS))
    {
        TaskComm_SendText("DUMP_ERR\r\n");
        return;
    }

    request_queue = App_Tasks_GetCommRequestQueue();
    if (request_queue == NULL)
    {
        TaskComm_SendText("DUMP_ERR\r\n");
        return;
    }
    request.kind = APP_COMM_REQ_DUMP;
    request.value = value;
    /* 队列满立即报错，不阻塞 TaskComm 的实时 CSV 输出。 */
    if (xQueueSend(request_queue, &request, 0U) != pdTRUE)
    {
        TaskComm_SendText("DUMP_ERR\r\n");
    }
}

/* 处理 SETTIME：解析格式后调用 RTC 设置接口，成功返回 OK。 */
static void TaskComm_HandleSetTime(const char *arg)
{
    uint32_t year;
    uint32_t month;
    uint32_t day;
    uint32_t hour;
    uint32_t minute;
    uint32_t second;

    if (!TaskComm_ParseSetTime(arg, &year, &month, &day,
                               &hour, &minute, &second) ||
        !App_RtcSetDateTime((uint16_t)year, (uint8_t)month, (uint8_t)day,
                            (uint8_t)hour, (uint8_t)minute, (uint8_t)second))
    {
        TaskComm_SendText("ERR SETTIME\r\n");
        return;
    }
    TaskComm_SendText("OK\r\n");
}

/* 处理 dump_queue 中的一条消息：实时 CSV 或 DUMP 帧/记录。 */
static void TaskComm_HandleCommMessage(const App_CommMessage *message)
{
    if (message == NULL)
    {
        return;
    }

    switch (message->kind)
    {
    case APP_COMM_MSG_CSV:
        TaskComm_PrintCsv(&message->record);
        break;
    case APP_COMM_MSG_DUMP_BEGIN:
        TaskComm_SendText("DUMP_BEGIN\r\n");
        break;
    case APP_COMM_MSG_DUMP_RECORD:
        TaskComm_PrintCsv(&message->record);
        break;
    case APP_COMM_MSG_DUMP_END:
        TaskComm_SendText("DUMP_END\r\n");
        break;
    case APP_COMM_MSG_DUMP_ERROR:
        TaskComm_SendText("DUMP_ERR\r\n");
        TaskComm_SendText("DUMP_END\r\n");
        break;
    default:
        break;
    }
}

static void TaskComm_HandleLine(char *line)
{
    char *arg;

    TaskComm_Trim(line);
    if (line[0] == '\0')
    {
        return;
    }

    /*
     * 把首单词和参数分开：命令单词大小写不敏感，参数按原样交给各解析函数。
     * 例如 "settime 2026-12-24 21:00:00" → line="settime"，arg="2026-12-24 21:00:00"。
     */
    arg = line;
    while ((*arg != '\0') && (*arg != ' ') && (*arg != '\t'))
    {
        arg++;
    }
    if (*arg != '\0')
    {
        *arg = '\0';
        arg++;
        while ((*arg == ' ') || (*arg == '\t'))
        {
            arg++;
        }
    }

    if (TaskComm_EqualsIgnoreCase(line, "HELP"))
    {
        if (*arg != '\0')
        {
            TaskComm_SendText("ERR ARG\r\n");
        }
        else
        {
            TaskComm_SendHelp();
        }
    }
    else if (TaskComm_EqualsIgnoreCase(line, "STATUS"))
    {
        if (*arg != '\0')
        {
            TaskComm_SendText("ERR ARG\r\n");
        }
        else
        {
            TaskComm_SendStatus();
        }
    }
    else if (TaskComm_EqualsIgnoreCase(line, "DUMP"))
    {
        TaskComm_HandleDump(arg);
    }
    else if (TaskComm_EqualsIgnoreCase(line, "SETTIME"))
    {
        TaskComm_HandleSetTime(arg);
    }
    else
    {
        TaskComm_SendText("ERR UNKNOWN\r\n");
    }
}

/* 从 BSP 环形缓冲区取出所有可用字节，按 CR/LF 切行。 */
static void TaskComm_ProcessUart(void)
{
    BSP_Uart *uart = App_GetUart();
    uint8_t chunk[16];
    uint16_t count;

    if (uart == NULL)
    {
        return;
    }

    do
    {
        uint16_t i;

        count = BSP_Uart_Read(uart, chunk, (uint16_t)sizeof(chunk));
        for (i = 0U; i < count; i++)
        {
            uint8_t c = chunk[i];

            if ((c == '\r') || (c == '\n'))
            {
                if ((!s_line_overflow) && (s_line_len > 0U))
                {
                    s_line[s_line_len] = '\0';
                    TaskComm_HandleLine(s_line);
                }
                s_line_len = 0U;
                s_line_overflow = false;
            }
            else if (!s_line_overflow)
            {
                if (s_line_len < APP_COMMAND_LINE_MAX)
                {
                    s_line[s_line_len] = (char)c;
                    s_line_len++;
                }
                else
                {
                    /* 超过 64 字符：丢弃整行，等下一个换行符重新同步。 */
                    s_line_overflow = true;
                    s_line_len = 0U;
                }
            }
        }
    } while (count > 0U);
}

void TaskComm(void *argument)
{
    App_State *state = App_GetState();
    QueueHandle_t dump_queue = App_Tasks_GetDumpQueue();
    SemaphoreHandle_t line_sem = App_Tasks_GetUartLineSemaphore();

    (void)argument;

    for (;;)
    {
        App_CommMessage message;

        (void)App_State_Heartbeat(state, APP_TASK_ID_COMM);

        /* 先处理命令，再输出队列里的 CSV，避免状态命令排在大量 CSV 后面。 */
        TaskComm_ProcessUart();

        if (dump_queue != NULL)
        {
            while (xQueueReceive(dump_queue, &message, 0U) == pdTRUE)
            {
                TaskComm_HandleCommMessage(&message);
            }
        }

        /*
         * KICKOFF 要求 TaskComm 等串口行信号量；用短超时轮询是为了同时
         * 响应 dump_queue 中的每条 CSV，避免被 1 s 长阻塞。
         */
        if (line_sem != NULL)
        {
            (void)xSemaphoreTake(line_sem,
                                 pdMS_TO_TICKS(APP_COMM_LOOP_MS));
        }
        else
        {
            vTaskDelay(pdMS_TO_TICKS(APP_COMM_LOOP_MS));
        }
    }
}
