/***************************************************************************//**
  @file     flash_storage.h
  @brief    Non-volatile user database and settings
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

#define DB_SECTOR_A    0x000FF000U  /**< Copy A */
#define DB_SECTOR_B    0x000FE000U  /**< Copy B */

/*******************************************************************************
 * ENUMERATIONS AND STRUCTURES AND TYPEDEFS
 ******************************************************************************/

/**
 * @brief A user profile (48 bytes, six flash phrases)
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
 * @brief Everything the application keeps in the database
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

/* What storage_load() found */
typedef enum
{
    DB_LOADED = 0,      /**< A valid v5 copy */
    DB_MIGRATED,        /**< v4 (settings kept) or v3: PINs hashed now, must be saved */
    DB_NONE             /**< Nothing usable: the caller creates the defaults */
} db_load_t;

/* For the console */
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
 * @brief Initializes the flash driver (mutex, semaphore, interrupt)
 * @return True on success
 */
bool flash_storage_INIT(void);

/**
 * @brief Loads the newest valid copy of the database
 * @param db Filled with the database (DB_LOADED, DB_MIGRATED)
 */
db_load_t storage_load(database_t *db);

/**
 * @brief Saves the database over the older copy
 * @return True on success
 */
bool storage_save(const database_t *db);

/**
 * @brief Erases old database sectors (PINs in clear)
 * @return Number of sectors erased
 */
uint32_t storage_scrub(void);

/**
 * @brief Information for the console
 */
void storage_get_info(db_info_t *info);

#endif /* FLASH_STORAGE_H_ */
