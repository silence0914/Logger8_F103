#ifndef LOGGER8_APP_CONFIG_H
#define LOGGER8_APP_CONFIG_H

#define APP_NAME "Logger8"
#define APP_VERSION "v0.1"
#define APP_BOOT_BANNER "BOOT " APP_NAME " " APP_VERSION "\r\n"

/* 启动日志等待 UART 发送完成的最长时间（毫秒）。 */
#define APP_BOOT_UART_TIMEOUT_MS 100U

/* TaskDisplay 的任务参数：栈以“字”为单位（1 字 = 4 字节）。 */
#define APP_TASK_DISPLAY_STACK_WORDS 320U
#define APP_TASK_DISPLAY_PRIORITY 1U
#define APP_TASK_DISPLAY_PERIOD_MS 50U

/* TaskSensor / TaskStorage / TaskComm 的任务参数（P5 采集→存储→CSV）。 */
#define APP_TASK_SENSOR_STACK_WORDS 256U
#define APP_TASK_SENSOR_PRIORITY 3U
#define APP_TASK_STORAGE_STACK_WORDS 320U
#define APP_TASK_STORAGE_PRIORITY 2U
#define APP_TASK_COMM_STACK_WORDS 448U
#define APP_TASK_COMM_PRIORITY 1U

/* TaskMonitor 的任务参数与监控周期（P9：IWDG + 心跳监控）。 */
#define APP_TASK_MONITOR_STACK_WORDS 128U
#define APP_TASK_MONITOR_PRIORITY 4U
#define APP_TASK_MONITOR_PERIOD_MS 500U
/* 某个任务的心跳超过 3 s 没有变化，判定为卡死。 */
#define APP_MONITOR_STALE_MS 3000U
/* 堆/栈水位采样周期，结果写入 App_Snapshot 供 STATUS 展示。 */
#define APP_MONITOR_STATS_PERIOD_MS 5000U

/* LED 正常心跳（1 Hz，每 500 ms 翻转一次）与 OLED 实时页刷新周期。 */
#define APP_LED_HEARTBEAT_PERIOD_MS 500U
#define APP_DISPLAY_REFRESH_PERIOD_MS 500U

/* 上电自检页停留时间（毫秒），之后进入实时页。 */
#define APP_DISPLAY_SELFTEST_MS 2000U

/*
 * 最近记录页缓存最近落盘记录的条数。
 * 每条记录占 3 行，2 条记录 + 页头 + 页脚正好填满 8 行 OLED。
 */
#define APP_RECENT_RECORD_COUNT 2U

/* 报警声光：LED 5 Hz 快闪（半周期 100 ms），蜂鸣器每秒短鸣 200 ms。 */
#define APP_ALARM_LED_HALF_PERIOD_MS 100U
#define APP_ALARM_BEEP_PERIOD_MS 1000U
#define APP_ALARM_BEEP_DURATION_MS 200U

/* 任务中读取 MPU6050 的周期（毫秒）；驱动内部仍按 100 ms 限速。 */
#define APP_MPU_UPDATE_PERIOD_MS 100U

/* 队列深度：storage_queue 8 条（Sensor→Storage），dump_queue 8 条（Storage→Comm）。 */
#define APP_STORAGE_QUEUE_DEPTH 8U
#define APP_DUMP_QUEUE_DEPTH 8U
/* Comm→Storage 的请求队列深度（P8：DUMP 请求，请求结构见 app_tasks.h）。 */
#define APP_COMM_REQ_QUEUE_DEPTH 4U

/* 单行串口命令最长 64 字符（不含结尾 '\0'），与 KICKOFF §4.3 一致。 */
#define APP_COMMAND_LINE_MAX 64U
/* DUMP n 单次最多导出的记录数，与 KICKOFF 的 F7 一致。 */
#define APP_DUMP_MAX_RECORDS 20U

/* TaskStorage 等队列超时与 TaskComm 轮询间隔（毫秒）。 */
#define APP_STORAGE_WAIT_MS 500U
#define APP_COMM_LOOP_MS 20U
/*
 * TaskStorage 向 dump_queue 投放 DUMP 消息时的最长等待时间（毫秒）。
 * 队列满时由 TaskComm 取走消息即可继续，不无限阻塞。
 */
#define APP_DUMP_SEND_TIMEOUT_MS 200U

/*
 * 获取 I2C 互斥锁的最长等待时间（毫秒）。
 * OLED 整帧约 95 ms（8 页 × 131 B @100 kHz），给 TaskSensor 留出等待余量。
 */
#define APP_I2C_LOCK_TIMEOUT_MS 200U
/* 获取 RTC 互斥锁的最长等待时间（毫秒）；读写 RTC 本身很短。 */
#define APP_RTC_LOCK_TIMEOUT_MS 50U

/* 日志记录 flags 位定义，与 KICKOFF §4.3 对齐。 */
#define APP_RECORD_FLAG_TEMP_ALARM 0x01U
#define APP_RECORD_FLAG_TILT_ALARM 0x02U
#define APP_RECORD_FLAG_RECORDING 0x04U
#define APP_RECORD_FLAG_FLASH_ERROR 0x08U

/* 日志定时周期（毫秒）；P5 的 LogTimer 使用。 */
#define APP_LOG_PERIOD_MS 1000U

/* 获取 App_State 状态锁的最长等待时间（毫秒）。 */
#define APP_STATE_LOCK_TIMEOUT_MS 50U

#endif /* LOGGER8_APP_CONFIG_H */
