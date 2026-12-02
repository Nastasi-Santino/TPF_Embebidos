/***************************************************************************//**
  @file     flash_storage.h
  @brief    Non-volatile user database (last program flash sector)
  @details  Same API as TP1. Changes:
              - Uses the RTOS flash driver (no interrupts disabled, the task
                blocks while the FTFE works).
              - Database format v2: each user has a floor (for the TPF
                occupancy matrix) and the header has a CRC-16 of the users.
              - A v1 database (TP1) is converted on load (floor = none).
 ******************************************************************************/

#ifndef FLASH_STORAGE_H_
#define FLASH_STORAGE_H_

/*******************************************************************************
 * INCLUDE HEADER FILES
 ******************************************************************************/

#include <stdint.h>
#include <stdbool.h>

/*******************************************************************************
 * CONSTANT AND MACRO DEFINITIONS USING #DEFINE
 ******************************************************************************/

#define USERS_IN_SYSTEM_MAX   10U  /**< Administrator + up to 9 users (the UI lists them with one digit) */
#define USER_ID_LENGTH         8U
#define USER_PASSWORD_MAX      5U

#define USER_FLOOR_NONE        0U  /**< Administrator / users not counted in the occupancy */
#define USER_FLOOR_MAX         3U

/*******************************************************************************
 * ENUMERATIONS AND STRUCTURES AND TYPEDEFS
 ******************************************************************************/

/**
 * @brief A user profile (16 bytes, two flash phrases).
 */
typedef struct
{
    uint8_t id[USER_ID_LENGTH];             /**< ID digits */
    uint8_t password[USER_PASSWORD_MAX];    /**< Password digits */
    uint8_t password_length;                /**< 4 or 5 */
    uint8_t floor;                          /**< 1..3, or USER_FLOOR_NONE */
    uint8_t reserved;                       /**< 0xFF */
} user_t;

/*******************************************************************************
 * FUNCTION PROTOTYPES WITH GLOBAL SCOPE
 ******************************************************************************/

/**
 * @brief Initializes the flash driver (mutex, semaphore, interrupt).
 * @return true on success.
 */
bool flash_storage_INIT(void);

/**
 * @brief Loads the database.
 * @param users Array of USERS_IN_SYSTEM_MAX users (users[0] = administrator).
 * @param users_cant Number of regular users (without the administrator).
 * @return false if there is no valid database in flash.
 */
bool loadUsersFromFlash(user_t *users, uint8_t *users_cant);

/**
 * @brief true if the last load found a TP1 (v1) database that should be re-saved.
 */
bool flash_storage_NeedsUpgrade(void);

/**
 * @brief Saves the database (administrator + users_cant users).
 * @details Blocks the calling task ~20 ms; thread-safe (flash mutex).
 * @return true on success.
 */
bool saveUsersToFlash(const user_t *users, uint8_t users_cant);

#endif /* FLASH_STORAGE_H_ */
