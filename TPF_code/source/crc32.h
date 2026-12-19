/***************************************************************************//**
  @file     crc32.h
  @brief    CRC-32 with the K64 CRC module, software fallback (iteration 6)
  @details  CRC-32 as zlib/Ethernet/PNG (polynomial 0x04C11DB7, reflected
            input and output, initial value and final XOR 0xFFFFFFFF), so
            tools/seal_image.py computes the same value with Python's
            zlib.crc32().

            The CRC module computes MSB first. The reflected variant is
            obtained with its transposition options:
              - TOT  = 10b (bits and bytes) on writes: a 32-bit little-endian
                word is fed byte 0 first, each byte LSB first;
              - TOTR = 10b on reads: the result is bit-reversed;
              - FXOR = 1: final XOR with 0xFFFFFFFF.
            32-bit writes process 4 bytes per bus access (~4x faster than
            software). crc32_hw_selftest() checks the configuration with the
            standard test value CRC-32("123456789") = 0xCBF43926.
 ******************************************************************************/

#ifndef CRC32_H_
#define CRC32_H_

#include <stdint.h>
#include <stdbool.h>

/**
 * @brief Clock gate and CRC-32 configuration. Returns the self-test result.
 */
bool crc32_hw_init(void);

/**
 * @brief Starts a new computation (seed 0xFFFFFFFF).
 */
void crc32_hw_start(void);

/**
 * @brief Feeds bytes (32-bit accesses for the aligned part).
 */
void crc32_hw_update(const void *data, uint32_t length);

/**
 * @brief Result of the bytes fed since crc32_hw_start().
 */
uint32_t crc32_hw_result(void);

/**
 * @brief Software CRC-32 (bitwise). Start with crc = 0, chain the result.
 */
uint32_t crc32_sw(uint32_t crc, const void *data, uint32_t length);

/**
 * @brief CRC-32("123456789") == 0xCBF43926 with the module.
 */
bool crc32_hw_selftest(void);

#endif /* CRC32_H_ */
