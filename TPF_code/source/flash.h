/***************************************************************************//**
  @file     flash.h
  @brief    Program flash (FTFE) erase/program driver, RTOS aware
 ******************************************************************************/

#ifndef FLASH_H_
#define FLASH_H_

/*******************************************************************************
 * INCLUDE HEADER FILES
 ******************************************************************************/

#include <stdint.h>
#include <stdbool.h>

/*******************************************************************************
 * CONSTANT AND MACRO DEFINITIONS USING #DEFINE
 ******************************************************************************/

#define FLASH_SECTOR_SIZE       4096U
#define FLASH_PHRASE_SIZE       8U

/* Data region: last 6 sectors of block 1 (0xFA000-0xFFFFF) */
#define FLASH_DATA_START        0x000FA000U
#define FLASH_DATA_END          0x00100000U     /**< One past the last byte */

/*******************************************************************************
 * ENUMERATIONS AND STRUCTURES AND TYPEDEFS
 ******************************************************************************/

/* Counters since reset (debugger and tests) */
typedef struct
{
    uint32_t erases;        /**< Sector erase commands completed */
    uint32_t programs;      /**< Phrase program commands completed */
    uint32_t errors;        /**< Commands that failed (or were refused) */
} flash_stats_t;

/*******************************************************************************
 * FUNCTION PROTOTYPES WITH GLOBAL SCOPE
 ******************************************************************************/

/**
 * @brief Creates the mutex and semaphore and enables the FTFE interrupt
 * @return True on success
 */
bool flash_INIT(void);

/**
 * @brief Erases one sector of the data region
 * @param address Start of the sector (multiple of FLASH_SECTOR_SIZE)
 * @return True if the command finished without errors
 */
bool flash_EraseSector(uint32_t address);

/**
 * @brief Programs one phrase of the data region
 * @param address Phrase address (multiple of FLASH_PHRASE_SIZE)
 * @param data The 8 bytes, in memory order
 * @return True if the command finished without errors (including the hardware verify)
 */
bool flash_ProgramPhrase(uint32_t address, const uint8_t data[FLASH_PHRASE_SIZE]);

/**
 * @brief Erases a sector and programs `length` bytes at its start
 * @param address Start of a sector of the data region
 * @param data Image to program (bytes beyond `length` up to the next phrase are 0xFF)
 * @param length Bytes to program (<= FLASH_SECTOR_SIZE)
 * @return True if every command finished without errors
 */
bool flash_WriteSector(uint32_t address, const void *data, uint32_t length);

/**
 * @brief Copies the driver counters
 */
void flash_GetStats(flash_stats_t *stats);

/**
 * @brief Pointer to flash contents (memory mapped, for reading)
 */
static inline const void *flash_Ptr(uint32_t address)
{
    return (const void *)address;
}

#endif /* FLASH_H_ */
