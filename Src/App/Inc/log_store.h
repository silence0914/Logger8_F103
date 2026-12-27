#ifndef LOGGER8_F103_LOG_STORE_H
#define LOGGER8_F103_LOG_STORE_H

#include <stdbool.h>
#include <stdint.h>

#include "drv_w25q64.h"

/*
 * 32 B 记录，按小端显式序列化：
 *   0..3   seq          uint32
 *   4..7   uptime_ms    uint32
 *   8..11  date_bcd     uint32
 *   12..15 time_bcd     uint32
 *   16..17 temp_x10     int16
 *   18..19 lux_x10      uint16
 *   20..21 pitch_x10    int16
 *   22..23 roll_x10     int16
 *   24..25 thr_x10      uint16
 *   26     flags        uint8
 *   27..29 rsv[3]       uint8
 *   30..31 crc16        uint16（覆盖 0..29 字节）
 */
#define LOG_RECORD_SIZE 32U
#define LOG_META_SIZE 32U

/*
 * 元数据 32 B（两份，放在扇区 0 和 1，交替写入），小端：
 *   0..3   magic = "LOG8" (0x38474F4C)
 *   4..5   version = 1
 *   6..7   保留
 *   8..11  generation
 *   12..13 write_sector
 *   14..15 write_offset
 *   16..19 next_seq
 *   20..23 oldest_seq
 *   24..29 保留
 *   30..31 crc16（覆盖 0..29 字节）
 */
#define LOG_META_MAGIC 0x38474F4CUL
#define LOG_META_VERSION 1U

/* W25Q64 物理布局：前两个扇区放元数据，其余 2046 个扇区环形存记录。 */
#define LOG_SECTOR_SIZE 4096U
#define LOG_SECTOR_COUNT 2048U
#define LOG_META_SECTOR_A 0U
#define LOG_META_SECTOR_B 1U
#define LOG_META_SECTOR_COUNT 2U
#define LOG_DATA_FIRST_SECTOR 2U
/* 正式值；V14 压测时可临时改为 2，数据环容量与末尾都随它推导。 */
#define LOG_DATA_SECTOR_COUNT (LOG_SECTOR_COUNT - LOG_DATA_FIRST_SECTOR)
#define LOG_DATA_LAST_SECTOR (LOG_DATA_FIRST_SECTOR + LOG_DATA_SECTOR_COUNT - 1U)
#define LOG_RECORDS_PER_SECTOR (LOG_SECTOR_SIZE / LOG_RECORD_SIZE)
#define LOG_CAPACITY_RECORDS (LOG_DATA_SECTOR_COUNT * LOG_RECORDS_PER_SECTOR)
#define LOG_SEQ_FIRST 1U

typedef struct
{
    uint32_t seq;          /* 由 Log_Store_Append() 分配 */
    uint32_t uptime_ms;
    uint32_t date_bcd;
    uint32_t time_bcd;
    int16_t temp_x10;
    uint16_t lux_x10;
    int16_t pitch_x10;
    int16_t roll_x10;
    uint16_t thr_x10;
    uint8_t flags;
    uint8_t rsv[3];
} Log_Record;

typedef struct
{
    DRV_W25q64 *flash;
    uint16_t meta_sector;   /* 当前有效元数据所在扇区：0 或 1 */
    uint16_t write_sector;  /* 当前写入的数据扇区：2..2047 */
    uint16_t write_offset;  /* 当前数据扇区内的下一写入偏移：0..4096 */
    uint32_t generation;    /* 元数据代号，每次切换扇区递增 */
    uint32_t next_seq;      /* 下一条待写记录序号 */
    uint32_t oldest_seq;    /* 环形缓冲区中最老的有效记录序号 */
    bool ready;             /* 初始化/恢复成功 */
    bool formatted;         /* 本次 Init 是否执行了格式化 */
} Log_Store;

/* 把 record 显式序列化成 32 B（含 CRC）；调用者保证参数非空。 */
void Log_Record_Encode(const Log_Record *record,
                       uint8_t bytes[LOG_RECORD_SIZE]);

/* 反序列化并校验 CRC；失败返回 false，record 内容不可用。 */
bool Log_Record_Decode(const uint8_t bytes[LOG_RECORD_SIZE],
                       Log_Record *record);

/*
 * 初始化/恢复日志存储。
 *
 * 读取扇区 0/1 的元数据，选择合法且 generation 最大的一份，再扫描当前
 * 扇区中 seq 连续、CRC 正确的记录来恢复 next_seq/write_offset。两份元数据
 * 都合法且 CRC 正常但内容无效时格式化；如果读取本身失败则返回错误，不
 * 会贸然擦除。format 成功时 self->formatted 为 true，供上层提示 META:INIT。
 *
 * 启动时还会校验最老记录：如果掉电发生在“擦除下一数据扇区 -> 写新
 * 元数据”之间，旧元数据会把已擦除扇区算进 oldest/count；此时最多跳过
 * 一整个最老扇区，把 oldest_seq 修正到仍存在的记录，count 随之恢复。
 * 该修正只改运行时状态，下一次切扇区写新元数据时自然持久化。
 *
 * 本模块不含锁；调用者必须保证同一时刻只有一个任务/上下文访问。
 */
HAL_StatusTypeDef Log_Store_Init(Log_Store *self, DRV_W25q64 *flash);

/*
 * 追加一条记录。调用者填好除 seq、rsv 外的字段；本函数分配 seq、把 rsv
 * 清零并写 Flash。成功返回后 record->seq 为实际写入的序号；失败时
 * next_seq/write_offset 不变，调用者可重试或转入降级。
 */
HAL_StatusTypeDef Log_Store_Append(Log_Store *self, Log_Record *record);

/* 按序号读取记录；seq 不在 [oldest_seq, next_seq) 或校验失败返回错误。 */
HAL_StatusTypeDef Log_Store_Read(const Log_Store *self, uint32_t seq,
                                 Log_Record *record);

uint32_t Log_Store_GetCount(const Log_Store *self);
uint32_t Log_Store_GetOldestSeq(const Log_Store *self);
uint32_t Log_Store_GetNextSeq(const Log_Store *self);
bool Log_Store_IsReady(const Log_Store *self);

#endif /* LOGGER8_F103_LOG_STORE_H */
