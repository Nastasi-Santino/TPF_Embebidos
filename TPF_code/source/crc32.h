/***************************************************************************//**
  @file     crc32.h
  @brief    CRC-32 with the K64 CRC module, software fallback
 ******************************************************************************/

#ifndef CRC32_H_
#define CRC32_H_

#include <stdint.h>
#include <stdbool.h>

/**
 * @brief Clock gate and CRC-32 configuration
 */
bool crc32_hw_init(void);

/**
 * @brief Starts a new computation (seed 0xFFFFFFFF)
 */
void crc32_hw_start(void);

/**
 * @brief Feeds bytes (32-bit accesses for the aligned part)
 */
void crc32_hw_update(const void *data, uint32_t length);

/**
 * @brief Result of the bytes fed since crc32_hw_start()
 */
uint32_t crc32_hw_result(void);

/**
 * @brief Software CRC-32 (bitwise)
 */
uint32_t crc32_sw(uint32_t crc, const void *data, uint32_t length);

/**
 * @brief CRC-32("123456789") == 0xCBF43926 with the module
 */
bool crc32_hw_selftest(void);

#endif /* CRC32_H_ */
