/***************************************************************************//**
  @file     occ_log.h
  @brief    Occupancy log: the persons per floor (and who is inside) survive
            resets and power cuts, with very little flash wear (TPF 3.3.d)
  @details  The occupancy changes on every access. Erasing a sector each time
            (as the users database does) would wear it out in months: 10 000
            guaranteed erase cycles / a few hundred accesses a day. Instead,
            each change APPENDS one 8-byte record (one phrase: one program
            command, ~90 us, no erase) to a log of OCCLOG_SECTORS sectors used
            as a ring:

              sector = [header: magic, seq, CRC] [record] [record] ... (511)
              record = inside (16 bits) | counts (3 x 4 bits + tag) | layout | CRC

            When the sector in use is full, the next one of the ring is erased
            and starts with seq + 1. One erase every 511 changes, spread over
            the 4 sectors: each sector is erased once every 2044 changes, so
            10 000 cycles are 20 million accesses (over 50 years at 1000 a day).

            Start-up: the sector with the newest seq is the one in use; the
            newest valid record is the state (searched backwards: usually
            the first one checked). Robustness against power cuts:
              - a record is valid only if its CRC is right: a half-programmed
                one is skipped (the previous one is the state);
              - a phrase is never programmed twice: after a reset the log goes
                on one phrase AFTER the last used one (the next phrase might
                have been half programmed and still read as erased);
              - the sector being erased is never the one that holds the newest
                record (with 2 sectors or more);
              - a header is valid only if its CRC is right (an interrupted
                erase or header write leaves an invalid sector, which is just
                skipped and erased again later).

            The layout field ties each record to the slot layout of the users
            database: bit i of `inside` means users[i], and deleting a user
            shifts the slots. See App.c (delete_user) for the order of the
            two writes.

            Only the application task uses this module (no locking needed
            besides the flash driver's own mutex).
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

/** The occupancy that is saved */
typedef struct
{
    uint16_t inside;                    /**< Bit i: users[i] is inside (entry/exit mode) */
    uint8_t  count[OCCLOG_FLOORS];      /**< Persons per floor (0..15) */
} occ_state_t;

/** Where the log is (debugger, tests, LEEME) */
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
 * @brief Finds the sector in use and the next free phrase. Start-up only
 *        (reads the flash), after flash_storage_INIT().
 */
void occlog_init(void);

/**
 * @brief Layout field of the newest valid record.
 * @return false if the log has no valid record.
 */
bool occlog_latest_layout(uint16_t *layout);

/**
 * @brief The newest valid record of the given layout. Start-up only.
 * @return false if there is none (then `state` is not changed).
 */
bool occlog_restore(uint16_t layout, occ_state_t *state);

/**
 * @brief Appends the new state. Blocks the calling task ~90 us (one phrase),
 *        or ~15 ms when a sector has to be started.
 * @return false if the flash failed (the previous state is still there).
 */
bool occlog_append(uint16_t layout, const occ_state_t *state);

/**
 * @brief Copies the position and counters of the log.
 */
void occlog_get_info(occlog_info_t *info);

#endif /* OCC_LOG_H_ */
