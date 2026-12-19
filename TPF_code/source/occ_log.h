/***************************************************************************//**
  @file     occ_log.h
  @brief    Occupancy log in flash (persons per floor and who is inside)
 ******************************************************************************/

#ifndef OCC_LOG_H_
#define OCC_LOG_H_

/*******************************************************************************
 * INCLUDE HEADER FILES
 ******************************************************************************/

#include <stdint.h>
#include <stdbool.h>
#include "flash.h"

/*******************************************************************************
 * CONSTANT AND MACRO DEFINITIONS USING #DEFINE
 ******************************************************************************/

#ifndef OCCLOG_SECTORS
#define OCCLOG_SECTORS      4U                  /**< 2..4 (the data region has room for 4) */
#endif
#define OCCLOG_START        FLASH_DATA_START    /**< 0xFA000 .. 0xFDFFF */
#define OCCLOG_FLOORS       3U
#define OCCLOG_RECORDS_PER_SECTOR  ((FLASH_SECTOR_SIZE / FLASH_PHRASE_SIZE) - 1U)  /**< 511 */

/*******************************************************************************
 * ENUMERATIONS AND STRUCTURES AND TYPEDEFS
 ******************************************************************************/

/* The occupancy that is saved */
typedef struct
{
    uint16_t inside;                    /**< Bit i: users[i] is inside (entry/exit mode) */
    uint8_t  count[OCCLOG_FLOORS];      /**< Persons per floor (0..15) */
} occ_state_t;

/* Location of the log */
typedef struct
{
    uint8_t  sector;            /**< Sector in use (0..OCCLOG_SECTORS-1), 0xFF if none yet */
    uint16_t seq;               /**< Its sequence number (= sectors started since the log exists - 1) */
    uint16_t next_phrase;       /**< Next phrase to program in it (1..512; 512 = full) */
    uint32_t appended;          /**< Records written since reset */
    uint32_t rotations;         /**< Sectors erased and started since reset */
    uint32_t bad_phrases;       /**< Invalid phrases skipped at start-up (a record cut by a power loss) */
    uint32_t write_errors;      /**< Failed program/erase commands since reset */
} occlog_info_t;

/*******************************************************************************
 * FUNCTION PROTOTYPES WITH GLOBAL SCOPE
 ******************************************************************************/

/**
 * @brief Finds the sector in use and the next free phrase
 */
void occlog_init(void);

/**
 * @brief Layout field of the newest valid record
 * @return False if the log has no valid record
 */
bool occlog_latest_layout(uint16_t *layout);

/**
 * @brief The newest valid record of the given layout
 * @return False if there is none (then `state` is not changed)
 */
bool occlog_restore(uint16_t layout, occ_state_t *state);

/**
 * @brief Appends the new state
 * @return False if the flash failed (the previous state is still there)
 */
bool occlog_append(uint16_t layout, const occ_state_t *state);

/**
 * @brief Copies the position and counters of the log
 */
void occlog_get_info(occlog_info_t *info);

#endif /* OCC_LOG_H_ */
