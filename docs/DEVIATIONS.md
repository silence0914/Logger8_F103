# KICKOFF 偏差与已知限制

本文记录实现相对 `PROJECT_08_KICKOFF.md` 的偏差、实现取舍和已知限制。功能范围未扩大；这些项在 P10 评审后保留。

## 1. 任务等待与监控语义

### 1.1 TaskSensor 不使用 1 s 超时兜底

- **KICKOFF**：任务表写的是“等事件组 `EVT_SAMPLE`（1 s 超时也循环）”。
- **实际**：`Src/Task/Src/task_sensor.c:144-150` 使用 `xEventGroupWaitBits(..., portMAX_DELAY)` 只等 `LogTimer` 事件；事件组为 NULL 时才退回 `vTaskDelay(1 s)`。
- **原因**：P9 测试发现 1 s 等待超时和 1 s LogTimer 周期竞争，超时先返回后会留下事件位，导致下一次等待立即返回并产生约 1.67 Hz 的重复采样。修复后实测 1 Hz。
- **安全网**：若 LogTimer/事件链停止，TaskSensor 心跳停止，TaskMonitor 3 s 后停止喂 IWDG 并复位。因此这条静态检查规则“所有任务等待有超时”有一个明确例外。

### 1.2 TaskComm 使用 20 ms 等待周期

- **KICKOFF**：行信号量等待 1 s 超时，同时处理 `dump_queue`。
- **实际**：`Src/Task/Src/task_comm.c:576-584` 使用 `APP_COMM_LOOP_MS`（20 ms）等待行信号量，并每轮排空 `dump_queue`。
- **原因**：短超时便于在 1 Hz CSV 之间及时发送 DUMP 消息；串口命令仍由行回调信号量触发，不依赖超时轮询。

### 1.3 TaskMonitor 检查 5 个心跳

- **KICKOFF**：F10 写“检查和 5 个任务心跳”，任务表写“检查 Sensor/Storage/Display/Comm 心跳”。
- **实际**：`Src/Task/Src/task_monitor.c:47,108-126` 遍历 `APP_TASK_ID_COUNT=5`，包括 TaskMonitor 自己。
- **说明**：Monitor 自己若停止运行，就不会再喂 IWDG；把自己纳入心跳可保持状态统计一致。

### 1.4 Monitor 对状态锁失败的立即故障处理

- 若 `App_State_Heartbeat()` 或 `App_State_Lock()` 失败，`TaskMonitor` 立即进入故障处理（置 `monitor_fault`、关蜂鸣器、停止喂狗），而不是等待 3 s；状态锁本身有 50 ms 超时。这是 fail-closed 取舍，普通心跳超时仍按 3 s 判定。

## 2. 存储与参数命名

### 2.1 V14 的扇区宏实际名称

- KICKOFF V14 写“把 `LOG_DATA_SECTORS` 改为 2”。
- 实际代码在 `Src/App/Inc/log_store.h:51` 定义 `LOG_DATA_SECTOR_COUNT (LOG_SECTOR_COUNT - LOG_DATA_FIRST_SECTOR)`；`LOG_DATA_LAST_SECTOR` 为 `(LOG_DATA_FIRST_SECTOR + LOG_DATA_SECTOR_COUNT - 1U)`，数据环末端/容量都由它推导。
- V14 压测时应临时把 `LOG_DATA_SECTOR_COUNT` 设为 `2U`；`LOG_DATA_SECTORS` 这个名字在代码中不存在。测完必须恢复为派生表达式。

### 2.2 DUMP 输出顺序

- `DUMP n` 按最旧→最新（时间正序）输出最近 n 条，包在 `DUMP_BEGIN`/`DUMP_END` 之间；KICKOFF 未规定方向，此选择与“序号连续、无乱序”一致。
- `STATUS` 在 KICKOFF 要求字段之外分两行输出扩展字段（堆最小值、monitor 栈、错误计数、5 个心跳值）。

## 3. 掉电恢复边界

### 3.1 已处理：擦除下一扇区→写元数据窗口

当切换扇区时先擦除了最老数据扇区、但还没来得及写新元数据就掉电，旧元数据会把已擦除的记录误算进 `oldest_seq/count`。启动恢复会逐条检查最老记录，修正运行时的 `oldest_seq/count`（最多跳过一个完整扇区）；不额外写 Flash，在下一次正常切换扇区时持久化。这是用户 2026-12-25 选择处理的第 2 条。

### 3.2 未处理：32 B 页编程被打断

若记录写入过程中掉电，32 B 槽可能变成非空但 CRC 无效的残记录。当前恢复扫描遇到首个无效记录即停止，后续追加会继续使用该槽，存在重复编程/数据风险。这是 KICKOFF 原行为；用户决定只补第 2 条，暂不修改。V14 的“双扇区压测”通过强制格式清空做边界验证，不代表该第 1 条已被解决。

### 3.3 无持久格式化命令

没有 `FORMAT` 串口命令；正常上电只在两块元数据都无效且读操作成功时自动格式化。V14 测试中的 `LOG_STORE_TEST_FORCE_FORMAT` 是临时编译开关，已从最终代码删除。

## 4. RTC 与时间

- KICKOFF 已说明无 VBAT、需要 `SETTIME`。实际生成代码 `MX_RTC_Init()` 在每次启动时都会把 RTC 日期/时间置为 2000-01-01 00:00:00，因此 IWDG 复位或普通复位后时间也会归零；每次启动后如需正确时间应重新 `SETTIME`。这是当前生成代码的行为。

## 5. 构建优化

- P6 编译时 64 KB Flash 在 `-O0` 下溢出 1908 B（`region FLASH overflowed by 1908 bytes`）。
- `Src/CMakeLists.txt:3-5` 对 Bsp/Drv/Tool/App/Task 应用层增加 `add_compile_options(-Os)`，保留构建类型的调试信息；HAL/FreeRTOS 保持原优化选项。该改动未影响功能，后续编译/测试通过。

## 6. 工程约定补充

- **defaultTask**：按用户 D1 决定保留 CubeMX 的 `defaultTask`；业务任务全部在 `Src/Task/Src/app_tasks.c` 显式创建。
- **调度器启动前的互斥锁**：`App_Init()` 中 `App_State` 互斥锁最后创建，避免 FreeRTOS ARM_CM3 临界区嵌套计数导致 BASEPRI 屏蔽 TIM4 HAL tick；详见 `ARCHITECTURE.md` §3。
- **无复位原因日志**：当前不打印 `RCC_CSR` 复位源；IWDG 复位与引脚/电源复位只能通过串口启动日志/uptime 变化推断。
- **§5.1 原样文件**：21 个复用文件截至 2026-12-27 仍与源工程逐字节一致；`bsp_board` 是 §5.2 修改文件，不在此列。
