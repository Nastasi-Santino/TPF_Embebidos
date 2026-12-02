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
            data sector is in block 1 (read-while-write between blocks).
            Nothing in the program may be placed in block 1 (0x80000-0xFFFFF).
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

/** Only this sector may be erased/programmed (excluded from the linker memory map) */
#define FLASH_DATA_SECTOR       0x000FF000U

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
 * @brief Erases the data sector and programs `length` bytes at its start.
 * @details The first phrase (8 bytes) is programmed LAST, so it can be used as
 *          a commit marker: if power fails in the middle, the marker is still
 *          erased (0xFF) and the reader can detect the incomplete write.
 *          Blocks the calling task (not the CPU) for the duration (~20 ms).
 * @param data Image to program (bytes beyond `length` up to the next phrase are 0xFF).
 * @param length Bytes to program (<= FLASH_SECTOR_SIZE).
 * @return true if every command finished without errors.
 */
bool flash_WriteDataSector(const void *data, uint32_t length);

/**
 * @brief Pointer to the data sector (memory mapped, for reading).
 */
static inline const void *flash_DataSector(void)
{
    return (const void *)FLASH_DATA_SECTOR;
}

#endif /* FLASH_H_ */
