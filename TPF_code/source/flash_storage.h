/***************************************************************************//**
  @file     flash_storage.h
  @brief    Non-volatile user database and settings
  @details  Changes since TP1:
              - Uses the RTOS flash driver (no interrupts disabled, the task
                blocks while the FTFE works).
              - Each user has a floor (TPF 1.4) and the image has a CRC-16.
              - Iteration 5 (format v4):
                  * Two copies, A (0xFF000) and B (0xFE000). Each save
                    writes the OLDER copy, so the last good database is never
                    erased: a power cut during a save loses only that save.
                    It also halves the wear.
                  * The first phrase (magic, version, CRC) is programmed
                    last: a copy is valid only if the write finished.
                  * Save counter (which copy is newer), layout generation
                    (see occ_log.h), matrix brightness and color mode.
                  * Administrator + up to 15 users.
              - Iteration 6 (format v5): the PINs are no longer stored.
                Each user has a random salt and the PBKDF2 hash of its PIN
                (pin_hash.h); the iteration count used is in the header.
                A v4 database (iteration 5) or v3 (iteration 4) is MIGRATED:
                each PIN is hashed once, the v5 image is saved, and then the
                sector that still holds the PINs in clear is ERASED
                (storage_scrub()), so they do not stay readable in the flash.
                Older formats (TP1 v1, v2) start with the TPF defaults.

            Wear: the database is written only when the administrator changes
            something (or a user changes the PIN): a few times a day at most,
            far from the 2 x 10 000 erase cycles of the two copies. What
            changes on every access (the occupancy) goes to occ_log.
 ******************************************************************************/

#ifndef FLASH_STORAGE_H_
#define FLASH_STORAGE_H_

/*******************************************************************************
 * INCLUDE HEADER FILES
 ******************************************************************************/

#include <stdint.h>
#include <stdbool.h>
#include "pin_hash.h"

/*******************************************************************************
 * CONSTANT AND MACRO DEFINITIONS USING #DEFINE
 ******************************************************************************/

#define USERS_IN_SYSTEM_MAX   16U  /**< Administrator + up to 15 users (one bit each in occ_log) */
#define USER_ID_LENGTH         8U
#define USER_PASSWORD_MAX      5U

#define USER_FLOOR_NONE        0U  /**< Administrator: not counted in the occupancy */
#define USER_FLOOR_MAX         3U

#define DB_SECTOR_A    0x000FF000U  /**< Copy A (the sector used up to iteration 4) */
#define DB_SECTOR_B    0x000FE000U  /**< Copy B */

/*******************************************************************************
 * ENUMERATIONS AND STRUCTURES AND TYPEDEFS
 ******************************************************************************/

/**
 * @brief A user profile (48 bytes, six flash phrases). No PIN: its hash.
 */
typedef struct
{
    uint8_t id[USER_ID_LENGTH];             /**< ID digits */
    uint8_t floor;                          /**< 1..3, or USER_FLOOR_NONE */
    uint8_t reserved[7];                    /**< 0xFF */
    uint8_t salt[PIN_SALT_SIZE];            /**< Random, different for every user (RNGA) */
    uint8_t hash[PIN_HASH_SIZE];            /**< PBKDF2-HMAC-SHA256(PIN, salt || ID) */
} user_t;

/**
 * @brief Everything the application keeps in the database.
 */
typedef struct
{
    user_t   users[USERS_IN_SYSTEM_MAX];    /**< users[0] = administrator */
    uint8_t  users_cant;                    /**< Regular users (without the administrator) */
    uint16_t layout;                        /**< Generation of the slot layout (occ_log.h) */
    uint8_t  brightness;                    /**< Matrix brightness level (vis.h) */
    uint8_t  color_mode;                    /**< vis_colors_t */
    uint16_t kdf_iter;                      /**< PBKDF2 iterations of the hashes */
} database_t;

/** What storage_load() found */
typedef enum
{
    DB_LOADED = 0,      /**< A valid v5 copy */
    DB_MIGRATED,        /**< v4 (settings kept) or v3: PINs hashed now, must be saved */
    DB_NONE             /**< Nothing usable: the caller creates the defaults */
} db_load_t;

/** For the console */
typedef struct
{
    uint8_t  found_version;     /**< Format found at start-up (5, 4, 3; 0 = none) */
    bool     settings_kept;     /**< DB_MIGRATED from v4: layout, brightness, colors kept */
    uint8_t  copy;              /**< Copy in use: 'A', 'B' or '-' */
    uint16_t seq;               /**< Its save counter */
    uint32_t saves;             /**< Saves since reset */
    uint32_t scrubbed;          /**< Sectors with PINs in clear erased since reset */
} db_info_t;

/*******************************************************************************
 * FUNCTION PROTOTYPES WITH GLOBAL SCOPE
 ******************************************************************************/

/**
 * @brief Initializes the flash driver (mutex, semaphore, interrupt).
 * @return true on success.
 */
bool flash_storage_INIT(void);

/**
 * @brief Loads the newest valid copy of the database.
 * @param db Filled with the database (DB_LOADED, DB_MIGRATED). With
 *        DB_MIGRATED from v3 the layout, brightness and color mode are not
 *        set (see storage_get_info()).
 * @note  Start-up only (reads the flash). A migration hashes every PIN
 *        (~1/10 s per user with the MMCAU).
 */
db_load_t storage_load(database_t *db);

/**
 * @brief Saves the database over the older copy.
 * @details Blocks the calling task ~30 ms (erase + 98 phrases); thread-safe
 *          (flash mutex). If it fails, the previous copy is still valid.
 * @return true on success.
 */
bool storage_save(const database_t *db);

/**
 * @brief Erases every database sector that is not a valid v5 copy and is
 *        not blank: the old databases with the PINs in clear. Only once a v5
 *        copy is in use (the database is never left without a copy).
 * @return Number of sectors erased.
 */
uint32_t storage_scrub(void);

/**
 * @brief Information for the console.
 */
void storage_get_info(db_info_t *info);

#endif /* FLASH_STORAGE_H_ */
