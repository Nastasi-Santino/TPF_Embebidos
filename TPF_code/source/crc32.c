/***************************************************************************//**
  @file     crc32.c
  @brief    CRC-32 with the K64 CRC module, software fallback (iteration 6)
 ******************************************************************************/

#include "crc32.h"
#include "hardware.h"

#define CRC32_POLY          0x04C11DB7U
#define CRC32_POLY_REFLECT  0xEDB88320U
#define TRANSPOSE_BITS_BYTES 2U         /* TOT / TOTR = 10b */

bool crc32_hw_init(void)
{
    SIM->SCGC6 |= SIM_SCGC6_CRC_MASK;
    return crc32_hw_selftest();
}

void crc32_hw_start(void)
{
    uint32_t ctrl = CRC_CTRL_TCRC_MASK |                    /* 32-bit CRC */
                    CRC_CTRL_TOT(TRANSPOSE_BITS_BYTES) |
                    CRC_CTRL_TOTR(TRANSPOSE_BITS_BYTES) |
                    CRC_CTRL_FXOR_MASK;

    CRC0->CTRL  = ctrl;
    CRC0->GPOLY = CRC32_POLY;
    CRC0->CTRL  = ctrl | CRC_CTRL_WAS_MASK;                 /* next write = seed */
    CRC0->DATA  = 0xFFFFFFFFU;
    CRC0->CTRL  = ctrl;
}

void crc32_hw_update(const void *data, uint32_t length)
{
    const uint8_t *p = (const uint8_t *)data;

    /* Single bytes until the address is aligned, then words, then the tail */
    while((length != 0U) && (((uint32_t)p & 3U) != 0U))
    {
        CRC0->ACCESS8BIT.DATALL = *p++;
        length--;
    }
    while(length >= 4U)
    {
        CRC0->DATA = *(const uint32_t *)(const void *)p;
        p += 4;
        length -= 4U;
    }
    while(length != 0U)
    {
        CRC0->ACCESS8BIT.DATALL = *p++;
        length--;
    }
}

uint32_t crc32_hw_result(void)
{
    return CRC0->DATA;
}

uint32_t crc32_sw(uint32_t crc, const void *data, uint32_t length)
{
    const uint8_t *p = (const uint8_t *)data;

    crc = ~crc;
    while(length-- != 0U)
    {
        crc ^= *p++;
        for(uint32_t k = 0; k < 8U; k++)
        {
            crc = ((crc & 1U) != 0U) ? ((crc >> 1) ^ CRC32_POLY_REFLECT) : (crc >> 1);
        }
    }
    return ~crc;
}

bool crc32_hw_selftest(void)
{
    /* Unaligned start on purpose: exercises the byte and the word paths */
    static const uint8_t check[10] = { 0U, '1', '2', '3', '4', '5', '6', '7', '8', '9' };

    crc32_hw_start();
    crc32_hw_update(&check[1], 9U);
    return (crc32_hw_result() == 0xCBF43926U) && (crc32_sw(0U, &check[1], 9U) == 0xCBF43926U);
}
