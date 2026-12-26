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

/* P5 最小 STATUS：覆盖 KICKOFF 要求的 count/seq/oldest/drop/flash/rec/rtc/heap/alarm。 */
static void TaskComm_SendStatus(void)
{
    BSP_Uart *uart = App_GetUart();
    const App_SelfTestStatus *self_test = App_GetSelfTestStatus();
    App_Snapshot snapshot;
    char line[200];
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
        (void)BSP_Uart_Transmit(uart, (const uint8_t *)"STATUS ERR\r\n",
                                12U, APP_BOOT_UART_TIMEOUT_MS);
        return;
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
                   "flash=%s rec=%s rtc=%s heap=%lu alarm=%u\r\n",
                   (unsigned long)snapshot.log_count,
                   (unsigned long)last_seq,
                   (unsigned long)snapshot.log_oldest_seq,
                   (unsigned long)snapshot.log_next_seq,
                   (unsigned long)snapshot.log_drop_count,
                   (snapshot.log_ready && (!snapshot.flash_error)) ? "OK" : "ERR",
                   snapshot.recording ? "ON" : "OFF",
                   ((self_test != NULL) && self_test->rtc_ready) ? "OK" : "FAIL",
                   (unsigned long)xPortGetFreeHeapSize(),
                   alarm);
    if ((len > 0) && (len < (int)sizeof(line)))
    {
        (void)BSP_Uart_Transmit(uart, (const uint8_t *)line,
                                (uint16_t)len, APP_BOOT_UART_TIMEOUT_MS);
    }
}

static void TaskComm_HandleLine(char *line)
{
    TaskComm_Trim(line);
    if (line[0] == '\0')
    {
        return;
    }

    if (TaskComm_EqualsIgnoreCase(line, "STATUS"))
    {
        TaskComm_SendStatus();
    }
    /* P5 只实现 STATUS；HELP/DUMP/SETTIME 留给 P8。 */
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
        Log_Record record;

        (void)App_State_Heartbeat(state, APP_TASK_ID_COMM);

        /* 先处理命令，再输出队列里的 CSV，避免状态命令排在大量 CSV 后面。 */
        TaskComm_ProcessUart();

        if (dump_queue != NULL)
        {
            while (xQueueReceive(dump_queue, &record, 0U) == pdTRUE)
            {
                TaskComm_PrintCsv(&record);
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
