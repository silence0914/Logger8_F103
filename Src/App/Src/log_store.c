#include "log_store.h"

#include <stddef.h>
#include <string.h>

#include "bsp_board.h"
#include "crc16.h"

/* 存储布局必须与 bsp_board 的 W25Q64 参数一致，编译期兜底。 */
_Static_assert((LOG_SECTOR_SIZE == (uint32_t)BOARD_W25Q64_SECTOR_SIZE),
               "log_store sector size must match board");
_Static_assert((LOG_SECTOR_COUNT == (uint32_t)BOARD_W25Q64_SECTOR_COUNT),
               "log_store sector count must match board");

/* 数据区是扇区 2..2047 组成的连续逻辑环，用于按序号反推物理地址。 */
#define LOG_DATA_BYTES (LOG_DATA_SECTOR_COUNT * LOG_SECTOR_SIZE)
#define LOG_DATA_START (LOG_DATA_FIRST_SECTOR * LOG_SECTOR_SIZE)
#define LOG_DATA_END (LOG_SECTOR_COUNT * LOG_SECTOR_SIZE)

/* 仅供本文件使用的元数据视图；写入 Flash 时仍走显式字节编码。 */
typedef struct
{
    uint32_t magic;
    uint16_t version;
    uint16_t reserved0;
    uint32_t generation;
    uint16_t write_sector;
    uint16_t write_offset;
    uint32_t next_seq;
    uint32_t oldest_seq;
    uint8_t reserved[6];
} Log_Meta;

static void Log_PutU16(uint8_t *dst, uint16_t value)
{
    dst[0] = (uint8_t)(value & 0xFFU);
    dst[1] = (uint8_t)((value >> 8U) & 0xFFU);
}

static uint16_t Log_GetU16(const uint8_t *src)
{
    return (uint16_t)((uint16_t)src[0] |
                      ((uint16_t)src[1] << 8U));
}

static void Log_PutU32(uint8_t *dst, uint32_t value)
{
    dst[0] = (uint8_t)(value & 0xFFU);
    dst[1] = (uint8_t)((value >> 8U) & 0xFFU);
    dst[2] = (uint8_t)((value >> 16U) & 0xFFU);
    dst[3] = (uint8_t)((value >> 24U) & 0xFFU);
}

static uint32_t Log_GetU32(const uint8_t *src)
{
    return ((uint32_t)src[0]) |
           ((uint32_t)src[1] << 8U) |
           ((uint32_t)src[2] << 16U) |
           ((uint32_t)src[3] << 24U);
}

/* 元数据的 32 B 布局见 log_store.h 顶部说明。 */
static void Log_Meta_Build(Log_Meta *meta, uint32_t generation,
                           uint16_t write_sector, uint16_t write_offset,
                           uint32_t next_seq, uint32_t oldest_seq)
{
    memset(meta, 0, sizeof(*meta));
    meta->magic = LOG_META_MAGIC;
    meta->version = LOG_META_VERSION;
    meta->generation = generation;
    meta->write_sector = write_sector;
    meta->write_offset = write_offset;
    meta->next_seq = next_seq;
    meta->oldest_seq = oldest_seq;
}

static void Log_Meta_Encode(const Log_Meta *meta,
                            uint8_t bytes[LOG_META_SIZE])
{
    uint16_t crc;

    memset(bytes, 0, LOG_META_SIZE);
    Log_PutU32(&bytes[0], meta->magic);
    Log_PutU16(&bytes[4], meta->version);
    Log_PutU16(&bytes[6], meta->reserved0);
    Log_PutU32(&bytes[8], meta->generation);
    Log_PutU16(&bytes[12], meta->write_sector);
    Log_PutU16(&bytes[14], meta->write_offset);
    Log_PutU32(&bytes[16], meta->next_seq);
    Log_PutU32(&bytes[20], meta->oldest_seq);
    memcpy(&bytes[24], meta->reserved, sizeof(meta->reserved));

    crc = CRC16_Calculate(bytes, LOG_META_SIZE - 2U);
    Log_PutU16(&bytes[30], crc);
}

static bool Log_Meta_Decode(const uint8_t bytes[LOG_META_SIZE],
                            Log_Meta *meta)
{
    uint16_t stored_crc;
    uint16_t calculated_crc;

    if ((bytes == NULL) || (meta == NULL))
    {
        return false;
    }

    stored_crc = Log_GetU16(&bytes[30]);
    calculated_crc = CRC16_Calculate(bytes, LOG_META_SIZE - 2U);
    if (stored_crc != calculated_crc)
    {
        return false;
    }

    meta->magic = Log_GetU32(&bytes[0]);
    meta->version = Log_GetU16(&bytes[4]);
    meta->reserved0 = Log_GetU16(&bytes[6]);
    meta->generation = Log_GetU32(&bytes[8]);
    meta->write_sector = Log_GetU16(&bytes[12]);
    meta->write_offset = Log_GetU16(&bytes[14]);
    meta->next_seq = Log_GetU32(&bytes[16]);
    meta->oldest_seq = Log_GetU32(&bytes[20]);
    memcpy(meta->reserved, &bytes[24], sizeof(meta->reserved));
    return true;
}

static bool Log_Meta_IsValid(const Log_Meta *meta)
{
    uint32_t count;

    if ((meta->magic != LOG_META_MAGIC) ||
        (meta->version != LOG_META_VERSION))
    {
        return false;
    }
    if ((meta->write_sector < LOG_DATA_FIRST_SECTOR) ||
        (meta->write_sector > LOG_DATA_LAST_SECTOR))
    {
        return false;
    }
    if ((meta->write_offset > LOG_SECTOR_SIZE) ||
        ((meta->write_offset % LOG_RECORD_SIZE) != 0U))
    {
        return false;
    }

    count = meta->next_seq - meta->oldest_seq;
    if (count > LOG_CAPACITY_RECORDS)
    {
        return false;
    }
    return true;
}

/* 读取并校验一份元数据；valid=false 表示读取成功但内容无效/CRC 错误。 */
static HAL_StatusTypeDef Log_Meta_Read(const Log_Store *self,
                                       uint16_t sector, Log_Meta *meta,
                                       bool *valid)
{
    uint8_t bytes[LOG_META_SIZE];
    HAL_StatusTypeDef status;

    if ((self == NULL) || (meta == NULL) || (valid == NULL))
    {
        return HAL_ERROR;
    }
    *valid = false;
    if (self->flash == NULL)
    {
        return HAL_ERROR;
    }

    status = DRV_W25q64_Read(self->flash,
                             (uint32_t)sector * LOG_SECTOR_SIZE,
                             bytes, LOG_META_SIZE);
    if (status != HAL_OK)
    {
        return status;
    }
    if (!Log_Meta_Decode(bytes, meta))
    {
        return HAL_OK;
    }

    *valid = Log_Meta_IsValid(meta);
    return HAL_OK;
}

/* generation 按 32 位无符号回绕比较，避免跨越 0xFFFFFFFF 时选错。 */
static bool Log_GenNewer(uint32_t left, uint32_t right)
{
    return ((int32_t)(left - right)) > 0;
}

void Log_Record_Encode(const Log_Record *record,
                       uint8_t bytes[LOG_RECORD_SIZE])
{
    uint16_t crc;

    if ((record == NULL) || (bytes == NULL))
    {
        return;
    }

    Log_PutU32(&bytes[0], record->seq);
    Log_PutU32(&bytes[4], record->uptime_ms);
    Log_PutU32(&bytes[8], record->date_bcd);
    Log_PutU32(&bytes[12], record->time_bcd);
    Log_PutU16(&bytes[16], (uint16_t)record->temp_x10);
    Log_PutU16(&bytes[18], record->lux_x10);
    Log_PutU16(&bytes[20], (uint16_t)record->pitch_x10);
    Log_PutU16(&bytes[22], (uint16_t)record->roll_x10);
    Log_PutU16(&bytes[24], record->thr_x10);
    bytes[26] = record->flags;
    bytes[27] = record->rsv[0];
    bytes[28] = record->rsv[1];
    bytes[29] = record->rsv[2];

    crc = CRC16_Calculate(bytes, LOG_RECORD_SIZE - 2U);
    Log_PutU16(&bytes[30], crc);
}

bool Log_Record_Decode(const uint8_t bytes[LOG_RECORD_SIZE],
                       Log_Record *record)
{
    uint16_t stored_crc;
    uint16_t calculated_crc;

    if ((bytes == NULL) || (record == NULL))
    {
        return false;
    }

    stored_crc = Log_GetU16(&bytes[30]);
    calculated_crc = CRC16_Calculate(bytes, LOG_RECORD_SIZE - 2U);
    if (stored_crc != calculated_crc)
    {
        return false;
    }

    record->seq = Log_GetU32(&bytes[0]);
    record->uptime_ms = Log_GetU32(&bytes[4]);
    record->date_bcd = Log_GetU32(&bytes[8]);
    record->time_bcd = Log_GetU32(&bytes[12]);
    record->temp_x10 = (int16_t)Log_GetU16(&bytes[16]);
    record->lux_x10 = Log_GetU16(&bytes[18]);
    record->pitch_x10 = (int16_t)Log_GetU16(&bytes[20]);
    record->roll_x10 = (int16_t)Log_GetU16(&bytes[22]);
    record->thr_x10 = Log_GetU16(&bytes[24]);
    record->flags = bytes[26];
    record->rsv[0] = bytes[27];
    record->rsv[1] = bytes[28];
    record->rsv[2] = bytes[29];
    return true;
}

/*
 * 从当前扇区的 write_offset 开始扫描，CRC 正确且 seq 连续的记录才算有效。
 * 第一条无效/空白记录就是本次追加的起点（与元数据里"未落盘记录"一致）。
 */
static HAL_StatusTypeDef Log_Store_ScanActive(Log_Store *self)
{
    uint32_t offset = self->write_offset;
    uint8_t bytes[LOG_RECORD_SIZE];
    Log_Record record;

    while ((offset + LOG_RECORD_SIZE) <= LOG_SECTOR_SIZE)
    {
        uint32_t address = (uint32_t)self->write_sector * LOG_SECTOR_SIZE +
                           offset;
        HAL_StatusTypeDef status =
            DRV_W25q64_Read(self->flash, address, bytes, LOG_RECORD_SIZE);

        if (status != HAL_OK)
        {
            return status;
        }
        if (!Log_Record_Decode(bytes, &record))
        {
            break;
        }
        if (record.seq != self->next_seq)
        {
            break;
        }
        if ((self->next_seq - self->oldest_seq) >= LOG_CAPACITY_RECORDS)
        {
            return HAL_ERROR;
        }

        self->next_seq++;
        offset += LOG_RECORD_SIZE;
    }

    self->write_offset = (uint16_t)offset;
    return HAL_OK;
}

/*
 * 按 seq 读取并校验一条记录。返回 HAL_OK 时用 *valid 区分：
 * - true：Flash 读取成功且 CRC/seq 都正确；
 * - false：Flash 读取成功但槽位不是有效记录（空白、撕裂等）。
 * 读取本身失败时返回驱动的错误码，调用者不能把它当成“记录无效”。
 * 供 Init 恢复阶段和公开读取共用；不要求 self->ready 已置位。
 */
static HAL_StatusTypeDef Log_Store_ReadRecordAt(const Log_Store *self,
                                                uint32_t seq,
                                                Log_Record *record,
                                                bool *valid)
{
    uint32_t next_pos;
    uint32_t delta;
    uint32_t delta_mod;
    uint32_t relative;
    uint32_t record_relative;
    uint32_t address;
    uint8_t bytes[LOG_RECORD_SIZE];
    Log_Record decoded;
    HAL_StatusTypeDef status;

    if (valid != NULL)
    {
        *valid = false;
    }
    if ((self == NULL) || (record == NULL) || (valid == NULL) ||
        (self->flash == NULL))
    {
        return HAL_ERROR;
    }
    if ((self->next_seq - self->oldest_seq) > LOG_CAPACITY_RECORDS)
    {
        return HAL_ERROR;
    }
    if ((seq < self->oldest_seq) || (seq >= self->next_seq))
    {
        return HAL_ERROR;
    }
    if ((self->write_sector < LOG_DATA_FIRST_SECTOR) ||
        (self->write_sector > LOG_DATA_LAST_SECTOR) ||
        (self->write_offset > LOG_SECTOR_SIZE) ||
        ((self->write_offset % LOG_RECORD_SIZE) != 0U))
    {
        return HAL_ERROR;
    }

    next_pos = (uint32_t)self->write_sector * LOG_SECTOR_SIZE +
               self->write_offset;
    if (next_pos >= LOG_DATA_END)
    {
        next_pos -= LOG_DATA_BYTES;
    }

    delta = (self->next_seq - seq) * LOG_RECORD_SIZE;
    delta_mod = delta % LOG_DATA_BYTES;
    relative = next_pos - LOG_DATA_START;
    record_relative =
        (relative + (LOG_DATA_BYTES - delta_mod)) % LOG_DATA_BYTES;
    address = LOG_DATA_START + record_relative;

    status = DRV_W25q64_Read(self->flash, address, bytes, LOG_RECORD_SIZE);
    if (status != HAL_OK)
    {
        return status;
    }
    if (!Log_Record_Decode(bytes, &decoded) || (decoded.seq != seq))
    {
        return HAL_OK;
    }

    *record = decoded;
    *valid = true;
    return HAL_OK;
}

/*
 * 掉电落在“擦除下一数据扇区 -> 写新元数据”之间时，旧元数据仍把已经
 * 被擦除的最老扇区计入 oldest_seq。启动时读最老记录：只有 Flash 读取
 * 成功但槽位无效才向后跳过，最多跳过一整个扇区，并要求跳过一个扇区
 * 后的新最老记录有效；读取错误直接返回，避免静默丢记录。
 * 修正仅作用于运行时，下一次切扇区写新元数据时会自然持久化。
 */
static HAL_StatusTypeDef Log_Store_RepairOldest(Log_Store *self)
{
    Log_Record record;
    bool valid;
    uint32_t skipped = 0U;
    HAL_StatusTypeDef status;

    while ((self->oldest_seq < self->next_seq) &&
           (skipped < LOG_RECORDS_PER_SECTOR))
    {
        valid = false;
        status = Log_Store_ReadRecordAt(self, self->oldest_seq,
                                        &record, &valid);
        if (status != HAL_OK)
        {
            return status;
        }
        if (valid)
        {
            return HAL_OK;
        }
        self->oldest_seq++;
        skipped++;
    }

    if (self->oldest_seq == self->next_seq)
    {
        return HAL_OK;
    }

    /* 已跳过一个扇区仍找不到有效记录，说明不是这一个掉电窗口造成的。 */
    valid = false;
    status = Log_Store_ReadRecordAt(self, self->oldest_seq, &record, &valid);
    if (status != HAL_OK)
    {
        return status;
    }
    return valid ? HAL_OK : HAL_ERROR;
}

/* 首次使用或两份元数据都损坏时重新初始化：清空两个元数据扇区和首个数据扇区。 */
static HAL_StatusTypeDef Log_Store_Format(Log_Store *self)
{
    Log_Meta meta;
    uint8_t bytes[LOG_META_SIZE];
    HAL_StatusTypeDef status;

    self->ready = false;

    status = DRV_W25q64_SectorErase(
        self->flash, (uint32_t)LOG_META_SECTOR_A * LOG_SECTOR_SIZE);
    if (status != HAL_OK)
    {
        return status;
    }
    status = DRV_W25q64_SectorErase(
        self->flash, (uint32_t)LOG_META_SECTOR_B * LOG_SECTOR_SIZE);
    if (status != HAL_OK)
    {
        return status;
    }
    status = DRV_W25q64_SectorErase(
        self->flash, (uint32_t)LOG_DATA_FIRST_SECTOR * LOG_SECTOR_SIZE);
    if (status != HAL_OK)
    {
        return status;
    }

    Log_Meta_Build(&meta, 1U, LOG_DATA_FIRST_SECTOR, 0U,
                   LOG_SEQ_FIRST, LOG_SEQ_FIRST);
    Log_Meta_Encode(&meta, bytes);
    status = DRV_W25q64_PageProgram(
        self->flash, (uint32_t)LOG_META_SECTOR_A * LOG_SECTOR_SIZE,
        bytes, LOG_META_SIZE);
    if (status != HAL_OK)
    {
        return status;
    }

    self->meta_sector = LOG_META_SECTOR_A;
    self->write_sector = LOG_DATA_FIRST_SECTOR;
    self->write_offset = 0U;
    self->generation = 1U;
    self->next_seq = LOG_SEQ_FIRST;
    self->oldest_seq = LOG_SEQ_FIRST;
    self->formatted = true;
    self->ready = true;
    return HAL_OK;
}

/*
 * 当前数据扇区写满时切到下一个扇区：
 *   擦除下一数据扇区 -> 擦除备用元数据扇区并写入新元数据 -> 更新运行时指针。
 * 若环形缓冲区已满，覆盖的是最老扇区，oldest_seq 前进一个扇区的记录数。
 */
static HAL_StatusTypeDef Log_Store_SwitchSector(Log_Store *self)
{
    uint32_t count;
    uint32_t new_oldest;
    uint16_t next_sector;
    uint16_t target_meta;
    Log_Meta meta;
    uint8_t bytes[LOG_META_SIZE];
    HAL_StatusTypeDef status;

    if (self->write_offset != LOG_SECTOR_SIZE)
    {
        return HAL_ERROR;
    }

    count = self->next_seq - self->oldest_seq;
    if (count > LOG_CAPACITY_RECORDS)
    {
        return HAL_ERROR;
    }
    new_oldest = self->oldest_seq;
    if (count == LOG_CAPACITY_RECORDS)
    {
        new_oldest += LOG_RECORDS_PER_SECTOR;
    }

    next_sector = (self->write_sector == LOG_DATA_LAST_SECTOR) ?
                  LOG_DATA_FIRST_SECTOR : (uint16_t)(self->write_sector + 1U);
    target_meta = (self->meta_sector == LOG_META_SECTOR_A) ?
                  LOG_META_SECTOR_B : LOG_META_SECTOR_A;

    /* 先清空即将写入的数据扇区，再写新元数据，避免元数据指向未擦除扇区。 */
    status = DRV_W25q64_SectorErase(
        self->flash, (uint32_t)next_sector * LOG_SECTOR_SIZE);
    if (status != HAL_OK)
    {
        return status;
    }
    status = DRV_W25q64_SectorErase(
        self->flash, (uint32_t)target_meta * LOG_SECTOR_SIZE);
    if (status != HAL_OK)
    {
        return status;
    }

    Log_Meta_Build(&meta, self->generation + 1U, next_sector, 0U,
                   self->next_seq, new_oldest);
    Log_Meta_Encode(&meta, bytes);
    status = DRV_W25q64_PageProgram(
        self->flash, (uint32_t)target_meta * LOG_SECTOR_SIZE,
        bytes, LOG_META_SIZE);
    if (status != HAL_OK)
    {
        return status;
    }

    self->generation++;
    self->meta_sector = target_meta;
    self->write_sector = next_sector;
    self->write_offset = 0U;
    self->oldest_seq = new_oldest;
    return HAL_OK;
}

HAL_StatusTypeDef Log_Store_Init(Log_Store *self, DRV_W25q64 *flash)
{
    Log_Meta meta_a;
    Log_Meta meta_b;
    const Log_Meta *chosen;
    bool valid_a = false;
    bool valid_b = false;
    uint16_t chosen_sector;
    HAL_StatusTypeDef read_a;
    HAL_StatusTypeDef read_b;
    HAL_StatusTypeDef status;

    if ((self == NULL) || (flash == NULL))
    {
        return HAL_ERROR;
    }

    memset(self, 0, sizeof(*self));
    self->flash = flash;

    read_a = Log_Meta_Read(self, LOG_META_SECTOR_A, &meta_a, &valid_a);
    read_b = Log_Meta_Read(self, LOG_META_SECTOR_B, &meta_b, &valid_b);

    if (!valid_a && !valid_b)
    {
        /*
         * 两个扇区都读成功但都不是有效元数据（例如新 Flash 全 0xFF）时格式化。
         * 如果至少一份是真正的读错误，则返回错误，避免把已有日志误清空。
         */
        if ((read_a != HAL_OK) || (read_b != HAL_OK))
        {
            return HAL_ERROR;
        }
        return Log_Store_Format(self);
    }

    if (valid_a && valid_b)
    {
        if (Log_GenNewer(meta_b.generation, meta_a.generation))
        {
            chosen = &meta_b;
            chosen_sector = LOG_META_SECTOR_B;
        }
        else
        {
            chosen = &meta_a;
            chosen_sector = LOG_META_SECTOR_A;
        }
    }
    else if (valid_a)
    {
        chosen = &meta_a;
        chosen_sector = LOG_META_SECTOR_A;
    }
    else
    {
        chosen = &meta_b;
        chosen_sector = LOG_META_SECTOR_B;
    }

    self->meta_sector = chosen_sector;
    self->write_sector = chosen->write_sector;
    self->write_offset = chosen->write_offset;
    self->generation = chosen->generation;
    self->next_seq = chosen->next_seq;
    self->oldest_seq = chosen->oldest_seq;

    status = Log_Store_ScanActive(self);
    if (status != HAL_OK)
    {
        self->ready = false;
        return status;
    }

    status = Log_Store_RepairOldest(self);
    if (status != HAL_OK)
    {
        self->ready = false;
        return status;
    }

    self->ready = true;
    return HAL_OK;
}

HAL_StatusTypeDef Log_Store_Append(Log_Store *self, Log_Record *record)
{
    Log_Record prepared;
    uint8_t bytes[LOG_RECORD_SIZE];
    uint32_t address;
    HAL_StatusTypeDef status;

    if ((self == NULL) || (record == NULL) ||
        (self->flash == NULL) || (self->ready == false))
    {
        return HAL_ERROR;
    }
    if ((self->write_sector < LOG_DATA_FIRST_SECTOR) ||
        (self->write_sector > LOG_DATA_LAST_SECTOR) ||
        (self->write_offset > LOG_SECTOR_SIZE) ||
        ((self->write_offset % LOG_RECORD_SIZE) != 0U))
    {
        return HAL_ERROR;
    }
    if ((self->next_seq - self->oldest_seq) > LOG_CAPACITY_RECORDS)
    {
        return HAL_ERROR;
    }

    if (self->write_offset == LOG_SECTOR_SIZE)
    {
        status = Log_Store_SwitchSector(self);
        if (status != HAL_OK)
        {
            return status;
        }
    }
    if ((LOG_SECTOR_SIZE - self->write_offset) < LOG_RECORD_SIZE)
    {
        return HAL_ERROR;
    }
    if ((self->next_seq - self->oldest_seq) >= LOG_CAPACITY_RECORDS)
    {
        return HAL_ERROR;
    }

    prepared = *record;
    prepared.seq = self->next_seq;
    prepared.rsv[0] = 0U;
    prepared.rsv[1] = 0U;
    prepared.rsv[2] = 0U;
    Log_Record_Encode(&prepared, bytes);

    address = (uint32_t)self->write_sector * LOG_SECTOR_SIZE +
              self->write_offset;
    status = DRV_W25q64_PageProgram(self->flash, address,
                                    bytes, LOG_RECORD_SIZE);
    if (status != HAL_OK)
    {
        return status;
    }

    self->next_seq++;
    self->write_offset = (uint16_t)(self->write_offset + LOG_RECORD_SIZE);
    record->seq = prepared.seq;
    record->rsv[0] = 0U;
    record->rsv[1] = 0U;
    record->rsv[2] = 0U;
    return HAL_OK;
}

HAL_StatusTypeDef Log_Store_Read(const Log_Store *self, uint32_t seq,
                                 Log_Record *record)
{
    bool valid = false;
    HAL_StatusTypeDef status;

    if ((self == NULL) || (record == NULL) ||
        (self->flash == NULL) || (self->ready == false))
    {
        return HAL_ERROR;
    }

    status = Log_Store_ReadRecordAt(self, seq, record, &valid);
    if (status != HAL_OK)
    {
        return status;
    }

    return valid ? HAL_OK : HAL_ERROR;
}

uint32_t Log_Store_GetCount(const Log_Store *self)
{
    uint32_t count;

    if (self == NULL)
    {
        return 0U;
    }
    count = self->next_seq - self->oldest_seq;
    return (count <= LOG_CAPACITY_RECORDS) ? count : 0U;
}

uint32_t Log_Store_GetOldestSeq(const Log_Store *self)
{
    return (self != NULL) ? self->oldest_seq : 0U;
}

uint32_t Log_Store_GetNextSeq(const Log_Store *self)
{
    return (self != NULL) ? self->next_seq : 0U;
}

bool Log_Store_IsReady(const Log_Store *self)
{
    return (self != NULL) && (self->flash != NULL) && (self->ready == true);
}
