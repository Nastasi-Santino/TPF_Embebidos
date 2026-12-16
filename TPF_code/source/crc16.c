/***************************************************************************//**
  @file     crc16.c
  @brief    CRC-16/CCITT-FALSE (poly 0x1021, init 0xFFFF), for flash images
 ******************************************************************************/

#include "crc16.h"

uint16_t crc16_ccitt(const uint8_t *data, uint32_t length)
{
    uint16_t crc = 0xFFFFU;

    for(uint32_t i = 0; i < length; i++)
    {
        crc ^= (uint16_t)((uint16_t)data[i] << 8);
        for(uint8_t bit = 0; bit < 8U; bit++)
        {
            crc = (crc & 0x8000U) ? (uint16_t)((crc << 1) ^ 0x1021U) : (uint16_t)(crc << 1);
        }
    }

    return crc;
}
