# 架构说明

本文面向维护者，说明 Logger8_F103 的分层、任务与资源所有权、启动顺序和存储设计。规划与验收基准见 `../../PROJECT_08_KICKOFF.md`。

## 1. 分层

| 层 | 目录 | 可以做 | 约束 |
|---|---|---|---|
| Core / 生成层 | `Core/`、`cmake/` | CubeMX 生成的时钟、外设、FreeRTOS 启动代码 | 只改 USER CODE 区；外设配置变化先改 `.ioc` 再生成 |
| BSP | `Src/Bsp/` | GPIO、I2C、ADC、UART、时间基准、板级引脚表 | 不创建任务/队列/信号量；不做业务判断；中断辅助不阻塞 |
| DRV | `Src/Drv/` | OLED、MPU6050、W25Q64、按键、蜂鸣器、LED 的器件协议 | 不创建任务；任务上下文不调用 `HAL_Delay`；不访问 App_State |
| App | `Src/App/` | 配置、快照、采集换算、日志记录/恢复、驱动组装与自检 | 不创建任务；通过驱动接口访问硬件；业务数据集中在状态快照 |
| Task | `Src/Task/` | 任务主循环、同步对象、流程编排、心跳、错误汇总、串口命令 | 不在 ISR 阻塞/打印/延时；不隐藏任务；不忙等 |
| Tool | `Src/Tool/` | CRC、FloatToStr、错误码等纯算法 | 不依赖 HAL/FreeRTOS 对象 |

板级引脚集中在 `Src/Bsp/Inc/bsp_board.h`；除驱动初始化/低层调用外，任务不直接写裸引脚。

## 2. 任务与数据流

```text
LogTimer(1 s, 软件定时器) --EVT_SAMPLE--> TaskSensor --storage_queue(32 B)--> TaskStorage --SPI1--> W25Q64
                                             |  写 App_State(互斥)               |--comm_req_queue--> DUMP 请求
                                             v                                    |--dump_queue--> TaskComm --USART1--> PC
                                       TaskDisplay <-- App_State                  |                 (1 Hz CSV + 命令)
                                  (EXTI → DRV_Button 状态机)                      TaskMonitor --IWDG
```

### 实际任务表

| 任务 | 优先级 | 栈（words） | 等待/周期 | 职责 |
|---|---:|---:|---|---|
| TaskMonitor | 4 | 128 | `vTaskDelay(500 ms)` | 检查 SENSOR/STORAGE/COMM/DISPLAY/MONITOR 共 5 个心跳；正常才喂 IWDG；3 s 无进展先关蜂鸣器再停喂；每 5 s 采样堆/栈 |
| TaskSensor | 3 | 256 | 等 `EVT_SAMPLE` 事件（`portMAX_DELAY`；事件组为 NULL 时退回 1 s 延时） | 读 ADC/MPU/RTC、换算、阈值/报警、更新状态、投递记录；队列满计数 |
| TaskStorage | 2 | 320 | `storage_queue` 接收 500 ms 超时；先处理 `comm_req_queue` | 唯一访问 W25Q64；初始化日志、追加记录、扇区轮转、DUMP 转发 |
| TaskComm | 1 | 448 | 20 ms 轮询行信号量，并同时取 `dump_queue` | 串口 TX 单写者；实时 CSV、HELP/STATUS/DUMP/SETTIME |
| TaskDisplay | 1 | 320 | `vTaskDelay(50 ms)` | 轮询按键、OLED 三页刷新（500 ms）、LED 心跳/报警、蜂鸣器控制 |
| Timer Daemon | 2 | 192 | 软件定时器回调 | `LogTimer` 每 1000 ms 只置 `EVT_SAMPLE` 位 |
| IDLE | 0 | 128 | — | FreeRTOS 空闲任务 |

> 任务表相对 KICKOFF 的实现差异见 [`DEVIATIONS.md`](DEVIATIONS.md)：TaskSensor 刻意取消了同周期 1 s 超时兜底；TaskMonitor 检查 5 个心跳（包括自己）；TaskComm 用 20 ms 轮询兼顾 dump_queue。

### 同步对象与所有权

| 资源/对象 | 类型 | 深度/周期 | 所有者/共享方式 |
|---|---|---|---|
| `storage_queue` | 队列 | 8 × `Log_Record` | TaskSensor → TaskStorage |
| `comm_req_queue` | 队列 | 4 × 请求 | TaskComm → TaskStorage |
| `dump_queue` | 队列 | 8 × `App_CommMessage` | TaskStorage → TaskComm |
| `line_sem` | 二值信号量 | — | ISR 行完成给信号；TaskComm 取 |
| `LogTimer` / `g_events` | 软件定时器/事件组 | 1000 ms / `EVT_SAMPLE_DUE` | Timer Daemon 置位；TaskSensor 等 |
| I2C1（OLED + MPU） | 互斥锁 | 等待 200 ms | TaskSensor、TaskDisplay；App_I2cLock/Unlock |
| `App_State` 快照 | 互斥锁 | 等待 50 ms | 所有任务短暂持锁读写；`App_State_GetSnapshot` 拷贝 |
| RTC | 互斥锁 | 等待 50 ms | 读 RTC、SETTIME 通过 App 层接口 |
| W25Q64 / SPI1 | 无锁所有权 | — | 仅 TaskStorage |
| ADC DMA 缓冲 | 16 位原子读 | — | 仅 TaskSensor 读 |
| USART1 TX | 单写者 | — | 仅 TaskComm 发送 |

## 3. 启动与初始化顺序

1. CubeMX 生成的 `main.c`：`HAL_Init()` → 时钟/GPIO/DMA/ADC1/I2C1/SPI1/USART1/RTC 初始化 → **`MX_IWDG_Init()`** → `App_Init()`。
2. `App_Init()`（`Src/App/Src/app_context.c`）：UART/板级/ADC → OLED → MPU → W25Q64 JEDEC/日志存储 → RTC 自检 → 自检结果输出 → 创建 I2C/RTC 互斥锁 → 创建 `App_State`（放在最后）。
3. `osKernelInitialize()` → `MX_FREERTOS_Init()`（`freertos.c` USER CODE 区调用 `App_Tasks_Create()`）→ `osKernelStart()`。
4. `App_Tasks_Create()` 创建所有队列、信号量、事件组、`LogTimer` 和任务；`LogTimer` 由 TaskStorage 启动。
5. 调度器启动后 TaskMonitor 进入循环并开始喂 IWDG；TaskSensor 等 `LogTimer` 事件；其他任务进入各自等待。

### 关键顺序：互斥锁与 HAL tick

本工程当前 FreeRTOS ARM_CM3 移植在调度器启动前 `uxCriticalNesting` 尚未清零。若在 `App_Init()` 中先创建互斥锁，`xSemaphoreCreateMutex()` 的临界区退出后 BASEPRI 可能仍屏蔽 TIM4 中断（SysTick 也要等调度器启动），导致之后的 `HAL_GetTick()` 停止，依赖 HAL 超时/`HAL_Delay()` 的 OLED/MPU 初始化会卡死。这是 M1 调试中实际遇到的问题。

因此：

- 所有依赖 HAL tick 的驱动初始化必须在创建互斥锁之前完成；
- `App_State` 互斥锁创建放在 `App_Init()` 最后，并用注释保持这个约束；
- 后续若调整初始化顺序，必须重新验证启动自检和任务心跳。

## 4. 看门狗与健康监控

- IWDG 由 CubeMX 配置：预分频 64、重载 1250（LSI 约 40 kHz 时约 2 s）；`MX_IWDG_Init()` 在调度器启动前调用，启动即生效。
- TaskMonitor 每 500 ms 更新自身心跳，读取 5 个心跳计数；每个任务心跳需在 3 s 内变化。正常时调用 `HAL_IWDG_Refresh(&hiwdg)`；异常/状态锁失败时进入故障处理：置 `monitor_fault`、关闭蜂鸣器、停止喂狗，等待 IWDG 复位。
- 故障处理循环不再返回；TaskDisplay 的报警输出会检查 `monitor_fault`，避免重新打开蜂鸣器。
- 每 5 s 采样 `xPortGetFreeHeapSize()`、`xPortGetMinimumEverFreeHeapSize()` 和所有任务栈高水位，写入 `App_State`；清零后第一次循环也会立即采样。
- 当前不记录复位原因；IWDG 复位后由 `MX_RTC_Init()` 重新把 RTC 置为 2000-01-01 00:00:00。

## 5. 应用状态与日志存储

### App_State

`App_State` 包含互斥锁和一个 `App_Snapshot`：传感器值、RTC 日期/时间、报警/记录/Flash 状态、日志统计、最近记录缓存、错误计数、5 个任务心跳、堆/栈水位、`monitor_fault`。任务通过 `App_State_Lock/Unlock` 或 `App_State_GetSnapshot` 短暂访问；禁止持锁进行 Flash/I2C 等阻塞操作。

### 日志记录

- 每条记录 32 B，显式小端序列化；CRC16-CCITT（poly 0x1021，init 0xFFFF）覆盖前 30 字节。
- 元数据 32 B 含 magic、version、generation、write_sector、write_offset、next_seq、oldest_seq 和 CRC。
- 正式布局：2048 个 4 KB 扇区；0/1 为交替元数据，2–2047 为 2046 个数据扇区；每扇区 128 条，容量 261,888 条。
- 启动时先读两份元数据，选 CRC 合法且 generation 最大者；扫描当前扇区中 CRC+seq 连续的记录，补齐元数据未落盘的尾部。两块都无效且读操作本身成功时才执行格式化，读错误不格式化。
- `oldest_seq` 在数据环容量满并切换时增加一个扇区（128 条）；读取按 seq 做环形地址映射，DUMP 按最旧→最新。
- 掉电边界的处理与未处理项见 [`DEVIATIONS.md`](DEVIATIONS.md)。

## 6. 构建、内存与可观测性

- CMake 按 `Bsp → Drv → Tool → App → Task` 建 OBJECT 库，`Src` 为聚合接口目标；根 `CMakeLists.txt` 链接 `stm32cubemx` 与 `Src`。
- `Src/CMakeLists.txt` 对应用层使用 `-Os`，避免 64 KB Flash 下 `-O0` 溢出 1908 B；HAL 与 FreeRTOS 保持 CubeMX 原有优化选项。
- Heap 由 FreeRTOS heap_4 管理，`TOTAL_HEAP_SIZE=12288`；任务栈合计（含 Timer Daemon/IDLE）约 7168 B；OLED 帧缓冲 1032 B、UART RX ring 128 B、Flash 页缓冲 256 B。
- P9 实测：`heap_min=3920 B`，最小任务栈高水位 `stack_monitor=68 words`，均满足 KICKOFF 的 1024 B / 32 words 要求。
- `STATUS` 显示 count/seq/oldest/next_seq/drop/flash/rec/rtc/时间/heap/alarm、任务栈、堆最小值、错误计数和心跳统计；OLED 统计页显示 count/seq/oldest/drop/heap。

## 7. 错误处理原则

- 驱动初始化失败以自检结果降级：OLED/MPU/I2C 失败不创建任务依赖的驱动；Flash 失败只停写，采集/显示/CSV 继续。
- 任务等待使用有界超时（TaskSensor 的 LogTimer 等待为特意例外，由 TaskMonitor/IWDG 监督）；队列满丢弃并计数。
- ISR 只做接收入队、状态置位、信号量通知等短操作，不打印、不延时、不阻塞。
- 所有错误尽量进入 `App_State`/自检输出，不静默吞掉。
