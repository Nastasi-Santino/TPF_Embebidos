/***************************************************************************//**
  @file     flash.h
  @brief    Program flash (FTFE) erase/program driver, RTOS aware
  @details  TP1 launched each FTFE command with interrupts disabled and
            polled CCIF until it finished (a sector erase can take tens of ms,
            which would stop the OS tick and the display refresh).
            Now, following the driver pattern of the RTOS lecture:
              - a mutex gives exclusive access to the FTFE to one task at a time;
              - each command is launched and the task blocks on a semaphore
                that the "command complete" interrupt (FTFE_IRQn) posts.
            The CPU keeps running other tasks and ISRs meanwhile. This is
            possible because the code runs from program flash block 0 and the
            data sectors are in block 1 (read-while-write between blocks).
            Nothing in the program may be placed in block 1 (0x80000-0xFFFFF).

            Iteration 5: the data region grew from one sector to six (users
            database A/B and the occupancy log, see flash_storage.h and
            occ_log.h), so erase and program are public, always limited to
            the data region.

            Rules of the K64 program flash that the callers follow:
              - a sector (4 KB) is erased as a whole: 15 ms typical, 115 ms
                worst case; 10 000 erase cycles guaranteed (50 000 typical);
              - a phrase (8 bytes, aligned) is programmed at once: 90 us
                typical, 150 us worst case. A phrase is programmed only once
                after each erase (never "over-programmed").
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

/**
 * Data region: the last 6 sectors of program flash block 1, 0xFA000-0xFFFFF.
 * Only these sectors can be erased or programmed. The linker must not place
 * anything there (in MCUXpresso: PROGRAM_FLASH up to 0x80000, see LEEME).
 */
#define FLASH_DATA_START        0x000FA000U
#define FLASH_DATA_END          0x00100000U     /**< One past the last byte */

/*******************************************************************************
 * ENUMERATIONS AND STRUCTURES AND TYPEDEFS
 ******************************************************************************/

/** Counters since reset (debugger and tests) */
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
 * @brief Creates the mutex and semaphore and enables the FTFE interrupt.
 * @note  Must be called from task level after OSInit().
 * @return true on success.
 */
bool flash_INIT(void);

/**
 * @brief Erases one sector of the data region. Blocks the calling task (not
 *        the CPU) ~15 ms.
 * @param address Start of the sector (multiple of FLASH_SECTOR_SIZE).
 * @return true if the command finished without errors.
 */
bool flash_EraseSector(uint32_t address);

/**
 * @brief Programs one phrase of the data region. The phrase must be erased.
 *        Blocks the calling task ~90 us.
 * @param address Phrase address (multiple of FLASH_PHRASE_SIZE).
 * @param data The 8 bytes, in memory order.
 * @return true if the command finished without errors (including the
 *         hardware verify).
 */
bool flash_ProgramPhrase(uint32_t address, const uint8_t data[FLASH_PHRASE_SIZE]);

/**
 * @brief Erases a sector and programs `length` bytes at its start.
 * @details The first phrase (8 bytes) is programmed LAST, so it can be used as
 *          a commit marker: if power fails in the middle, the marker is still
 *          erased (0xFF) and the reader can detect the incomplete write.
 *          The FTFE stays reserved for the whole sequence.
 * @param address Start of a sector of the data region.
 * @param data Image to program (bytes beyond `length` up to the next phrase are 0xFF).
 * @param length Bytes to program (<= FLASH_SECTOR_SIZE).
 * @return true if every command finished without errors.
 */
bool flash_WriteSector(uint32_t address, const void *data, uint32_t length);

/**
 * @brief Copies the driver counters.
 */
void flash_GetStats(flash_stats_t *stats);

/**
 * @brief Pointer to flash contents (memory mapped, for reading).
 * @note  Do not read the data region while another task may be erasing or
 *        programming it (read-while-write collision). The application reads
 *        it only at start-up, before any write.
 */
static inline const void *flash_Ptr(uint32_t address)
{
    return (const void *)address;
}

#endif /* FLASH_H_ */
