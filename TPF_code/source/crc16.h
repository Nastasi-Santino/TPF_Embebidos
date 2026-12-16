/***************************************************************************//**
  @file     crc16.h
  @brief    CRC-16/CCITT-FALSE (poly 0x1021, init 0xFFFF), for flash images
 ******************************************************************************/

#ifndef CRC16_H_
#define CRC16_H_

#include <stdint.h>

/**
 * @brief CRC-16/CCITT-FALSE of `length` bytes ("123456789" -> 0x29B1).
 */
uint16_t crc16_ccitt(const uint8_t *data, uint32_t length);

#endif /* CRC16_H_ */
