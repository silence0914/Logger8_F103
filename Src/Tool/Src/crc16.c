#include "crc16.h"

#include <stddef.h>

uint16_t CRC16_Calculate(const uint8_t *data, uint32_t length)
{
    uint16_t crc = CRC16_CCITT_INIT;
    uint32_t index;
    uint8_t bit;

    if (data == NULL)
    {
        return 0U;
    }

    for (index = 0U; index < length; index++)
    {
        crc ^= (uint16_t)((uint16_t)data[index] << 8U);
        for (bit = 0U; bit < 8U; bit++)
        {
            if ((crc & 0x8000U) != 0U)
            {
                crc = (uint16_t)(((uint16_t)(crc << 1U)) ^
                                 CRC16_CCITT_POLY);
            }
            else
            {
                crc = (uint16_t)(crc << 1U);
            }
        }
    }

    return crc;
}
