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

/* LED 心跳周期与 OLED 自检页刷新周期（毫秒）。 */
#define APP_LED_HEARTBEAT_PERIOD_MS 500U
#define APP_DISPLAY_REFRESH_PERIOD_MS 500U

/* 粗测页读取 MPU6050 的周期（毫秒）；驱动内部仍按 100 ms 限速。 */
#define APP_MPU_UPDATE_PERIOD_MS 100U

/* 获取 I2C 互斥锁的最长等待时间（毫秒），拿不到就跳过本轮刷新。 */
#define APP_I2C_LOCK_TIMEOUT_MS 100U

#endif /* LOGGER8_APP_CONFIG_H */
