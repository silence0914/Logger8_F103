#ifndef LOGGER8_F103_CRC16_H
#define LOGGER8_F103_CRC16_H

#include <stdint.h>

/*
 * CRC16-CCITT-FALSE：多项式 0x1021，初始值 0xFFFF，
 * 输入/输出不反射，结果不异或。记录与元数据共用同一实现。
 */
#define CRC16_CCITT_POLY 0x1021U
#define CRC16_CCITT_INIT 0xFFFFU

/* 计算 data[0..length-1] 的 CRC16；data 为空时返回 0。 */
uint16_t CRC16_Calculate(const uint8_t *data, uint32_t length);

#endif /* LOGGER8_F103_CRC16_H */
