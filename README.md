# Logger8_F103 — 环境数据记录仪

STM32F103C8T6 + FreeRTOS + CMake 的环境数据记录仪。系统每秒采集温度、光照和倾角，带序号与 RTC 时间戳写入 W25Q64 环形日志；OLED 提供实时/统计/最近记录三页，USART1 输出 CSV 并支持查询/导出/校时命令。

- 项目规划：`../PROJECT_08_KICKOFF.md`
- 工作计划与阶段验收记录：`../PROJECT_08_WORKPLAN.md`

**当前状态**：P1–P10 已完成，M0–M6 最终验收通过；版本 tag `v1.0.0-logger8`。最终验收记录见 [`docs/VALIDATION.md`](docs/VALIDATION.md)。

## 功能

- F1：上电自检 OLED、MPU6050、W25Q64、RTC，OLED/串口报告结果；Flash 故障时降级运行，实时采集、显示、CSV 继续。
- F2：1 Hz 采集 LDR→光照、NTC→温度、MPU6050→pitch/roll，显示与 CSV 一致。
- F3/F4：电位器设置 20.0–50.0 °C 温度阈值；温度/倾斜超限报警，带回差，LED 快闪 + 蜂鸣器每秒短鸣 200 ms。
- F5：32 B 记录写 W25Q64，双元数据扇区交替 + 数据环，容量 261,888 条。
- F6：OLED 实时页、统计页、最近记录页，PB0 短按循环翻页。
- F7：串口 `HELP` / `STATUS` / `DUMP n` / `SETTIME yyyy-MM-dd HH:mm:ss`。
- F8：PB1 短按切换记录启停；暂停时实时采集与 CSV 继续，Flash 不写。
- F9：上电选择合法且 generation 最大的元数据，扫描当前数据扇区补齐记录；两块元数据都不可用时 `META:INIT`。
- F10：TaskMonitor 监控 5 个任务心跳，正常才喂 IWDG；异常时先关闭蜂鸣器，再停止喂狗。

## 硬件与接线

主控为 STM32F103C8T6（72 MHz，64 KB Flash / 20 KB RAM），HSE 8 MHz，LSE 32.768 kHz。

| 功能 | 引脚 | 说明 |
|---|---|---|
| OLED 0.96" I2C | PB6=SCL，PB7=SDA | I2C1 100 kHz，7 位/8 位地址约定见驱动；OLED 地址 0x78 |
| MPU6050 I2C | PB6/PB7（与 OLED 共用） | I2C 地址 0xD0，pitch/roll 输出 |
| W25Q64 SPI1 | PA5=SCK，PA6=MISO，PA7=MOSI，PA4=CS | Mode 0、8 bit、MSB，SPI 时钟 9 MHz；CS 为普通 GPIO，初始高 |
| 光敏电阻 LDR | PA1 | ADC1_IN1，rank 0 |
| 电位器 POT | PA2 | ADC1_IN2，rank 1，用作温度阈值 |
| NTC 热敏电阻 | PA3 | ADC1_IN3，rank 2 |
| USART1 | PA9=TX，PA10=RX | 115200 8N1；CH340 TX/RX 交叉连接，只接 TX/RX/GND |
| 蜂鸣器 | PA0 | 推挽输出，初始高；低电平响 |
| 板载 LED | PC13 | 推挽输出，初始高；低电平亮 |
| 按键 PB0 | PB0 | EXTI0 下降沿、内部上拉、按下接地；翻页 |
| 按键 PB1 | PB1 | EXTI1 下降沿、内部上拉、按下接地；记录启停 |
| RTC LSE | PC14/PC15 | 32.768 kHz，晶振；无 VBAT 电池 |
| SWD | PA13/PA14 | ST-LINK 下载调试 |

**W25Q64 接线提醒**：D0=DI 接 PA7（MOSI），D1=DO 接 PA6（MISO）。D0/D1 接反时自检显示 `FLASH:ERR` / `FLASHID:ERR`，软件配置本身正常。8 脚芯片的 WP、HOLD 接 3.3 V。

**RTC 提醒**：当前 CubeMX 生成的 `MX_RTC_Init()` 在每次启动时把日期/时间置为 2000-01-01 00:00:00；无 VBAT 电池，复位后需要重新 `SETTIME`。

## 目录结构

```text
Logger8_F103/
├─ Core/              CubeMX 生成代码（只在 USER CODE 区加入应用调用）
├─ Drivers/           STM32F1 HAL / CMSIS
├─ Middlewares/       FreeRTOS
├─ Src/
│  ├─ Bsp/            bsp_board、bsp_gpio、bsp_i2c、bsp_time、bsp_adc、bsp_uart
│  ├─ Drv/            drv_oled、drv_mpu6050、drv_w25q64、drv_button、drv_buzzer、drv_led
│  ├─ App/            app_config、app_context、app_state、app_convert、log_store
│  ├─ Task/           app_tasks、task_sensor、task_storage、task_comm、task_display、task_monitor、app_hal_callback
│  └─ Tool/           crc16、error_code、ftos_tool
├─ cmake/             CubeMX/CMake 生成脚本
├─ docs/              架构、最终验收、偏差和代码审查记录
└─ CMakeLists.txt / CMakePresets.json
```

## 构建与下载

1. 在 CLion 中用 CMake 打开本工程，使用 Debug 构建配置。
2. 由用户编译并用 ST-LINK（SWD）下载；本仓库不要求自动编译。
3. 应用层在 `Src/CMakeLists.txt:5` 使用 `-Os`，解决 64 KB Flash 下 `-O0` 超出 1908 B 的问题；CubeMX 生成的 HAL/FreeRTOS 保持原有优化级别。
4. 串口助手设置为 115200 8N1，打开对应 COM 口。

## 使用

### 上电与自检

上电后先执行外设/Flash/OLED/MPU 初始化与自检，OLED 启动页停留约 2 秒，串口输出：

```text
BOOT Logger8 v0.1
OLED:OK
MPU:OK
FLASH:EF4017
RTC:OK
ADC:OK
UART:OK
```

Flash 缺失或故障时显示 `FLASH:ERR`，记录功能停止，其他功能继续运行。当前启动时不会自动清空 Flash；元数据无效时才初始化存储。

### OLED 页面与按键

- **实时页**：温度、光照、pitch/roll、阈值、报警、`REC:ON/OFF`。
- **统计页**：日志 `count/seq/oldest/drop/heap` 等统计。
- **最近记录页**：最近 2 条落盘记录的序号、时间、温度、光照、倾角和 flags。
- **PB0 短按**：实时页 → 统计页 → 最近记录页 → 实时页。
- **PB1 短按**：切换记录启停。暂停期间采集、OLED、CSV 继续，Flash 不写。

### 报警

- 阈值：`thr_x10 = 200 + pot_raw * 300 / 4095`，范围 20.0–50.0 °C。
- 温度报警：当前温度 ≥ 阈值时打开；≤ 阈值 − 0.5 °C 时关闭。
- 倾斜报警：`|pitch|` 或 `|roll|` > 30.0° 时打开；两者都 < 25.0° 时关闭。
- 正常 LED 以 1 Hz 心跳翻转；报警时 LED 5 Hz 快闪，蜂鸣器每秒短鸣 200 ms。

### 串口命令

命令大小写不敏感，行尾 `\r\n` 或 `\n` 均可，单行最长 64 字符。

| 命令 | 功能 |
|---|---|
| `HELP` | 列出支持的命令 |
| `STATUS` | 输出统计、日志、堆/栈水位、错误计数和心跳；分两行 `STATUS ...` |
| `DUMP n` | 输出最近 n 条记录（1–20），先 `DUMP_BEGIN`，再按最旧→最新输出 CSV，最后 `DUMP_END` |
| `SETTIME yyyy-MM-dd HH:mm:ss` | 设置 RTC 日期时间 |

每秒实时输出一行：

```text
CSV,<seq>,<uptime_ms>,<date_bcd>,<time_bcd>,<temp_x10>,<lux_x10>,<pitch_x10>,<roll_x10>,<thr_x10>,<flags>
```

`flags` 位：bit0 温度报警，bit1 倾斜报警，bit2 记录中，bit3 Flash 错误。时间为 BCD 打包值，例如日期 `20261224`、时间 `210000`。

## 数据记录

每条记录 32 B，显式按小端序列化后写入 W25Q64；不是把结构体直接拷贝进 Flash。布局如下：

| 偏移 | 大小 | 字段 |
|---|---|---|
| 0 | 4 | `seq` |
| 4 | 4 | `uptime_ms` |
| 8 | 4 | `date_bcd` |
| 12 | 4 | `time_bcd` |
| 16 | 2 | `temp_x10` |
| 18 | 2 | `lux_x10` |
| 20 | 2 | `pitch_x10` |
| 22 | 2 | `roll_x10` |
| 24 | 2 | `thr_x10` |
| 26 | 1 | `flags` |
| 27 | 3 | 保留 |
| 30 | 2 | CRC16-CCITT（覆盖偏移 0–29） |

存储布局：扇区 0/1 为两份交替元数据，扇区 2–2047 为数据环；每扇区 128 条，正式容量 2046×128=261,888 条（1 Hz 约 72.7 小时）。加载时选择 CRC 合法且 generation 最大的元数据，扫描当前数据扇区补齐元数据未覆盖的记录；具体恢复策略与已知边界见 [`docs/DEVIATIONS.md`](docs/DEVIATIONS.md)。

## 软件结构

- 外设初始化在 CubeMX 生成的 `main.c` 中完成，随后调用 `App_Init()`；`App_Tasks_Create()` 在 `freertos.c` 的 USER CODE 区调用；CubeMX 生成的 `defaultTask` 保留，业务任务全部显式创建。
- 任务层：`TaskSensor`（1 Hz 采集）、`TaskStorage`（W25Q64 唯一所有者）、`TaskComm`（UART TX 单写者，CSV/命令/导出）、`TaskDisplay`（OLED/按键/声光）、`TaskMonitor`（心跳/IWDG/堆栈统计）。
- 共享资源：I2C1 由互斥锁保护；`App_State` 快照由互斥锁保护；RTC 由互斥锁保护；W25Q64 只由 TaskStorage 访问；ADC DMA 缓冲只由 TaskSensor 读取。
- 应用层纯逻辑（`app_convert`、`log_store`、`crc16`、`app_state`）不创建任务；BSP/DRV 不创建任务，ISR 不阻塞、不打印。

完整分层、任务参数、数据流、初始化顺序和内存预算见 [`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md)。

## 验证与文档

- [`docs/VALIDATION.md`](docs/VALIDATION.md)：V1–V15 最终验收证据、静态检查和确认清单。
- [`docs/DEVIATIONS.md`](docs/DEVIATIONS.md)：相对 KICKOFF 的偏差、实现取舍和已知限制。
- [`docs/CODE_REVIEW.md`](docs/CODE_REVIEW.md)：P10 代码审查记录。

P10 最终全量 V1–V15 验收于 2026-12-27 由用户确认通过；M0–M6 全部完成，Git tag 为 `v1.0.0-logger8`。
