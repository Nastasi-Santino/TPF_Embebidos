/***************************************************************************//**
  @file     flash_storage.c
  @brief    Non-volatile user database (last program flash sector)
 ******************************************************************************/

/*******************************************************************************
 * INCLUDE HEADER FILES
 ******************************************************************************/

#include "flash_storage.h"
#include "flash.h"
#include <string.h>
#include <stddef.h>

/*******************************************************************************
 * CONSTANT AND MACRO DEFINITIONS USING #DEFINE
 ******************************************************************************/

#define FLASH_DB_MAGIC      0x55444231U    /**< "1BDU" in memory, same as TP1 */
#define FLASH_DB_VERSION    2U
#define FLASH_DB_VERSION_1  1U             /**< TP1 format, read only */

/*******************************************************************************
 * ENUMERATIONS AND STRUCTURES AND TYPEDEFS
 ******************************************************************************/

/**
 * @brief Database v2. The header is exactly one phrase (8 bytes) and is
 *        programmed last: it is the commit marker.
 */
typedef struct
{
    uint32_t magic;
    uint8_t  version;
    uint8_t  users_cant;
    uint16_t crc;                           /**< CRC-16/CCITT of users[] */
    user_t   users[USERS_IN_SYSTEM_MAX];
} flash_database_t;

/** TP1 user (14 bytes, no floor) */
typedef struct
{
    uint8_t id[USER_ID_LENGTH];
    uint8_t password[USER_PASSWORD_MAX];
    uint8_t password_length;
} user_v1_t;

/** TP1 database */
typedef struct
{
    uint32_t  magic;
    uint8_t   version;
    uint8_t   users_cant;
    uint8_t   reserved[2];
    user_v1_t users[USERS_IN_SYSTEM_MAX];
} flash_database_v1_t;

/* Compile-time layout checks */
_Static_assert(sizeof(user_t) == 16U, "user_t must be 16 bytes");
_Static_assert(offsetof(flash_database_t, users) == 8U, "header must be one phrase");
_Static_assert(sizeof(flash_database_t) <= FLASH_SECTOR_SIZE, "database larger than a sector");

/*******************************************************************************
 * FUNCTION PROTOTYPES FOR PRIVATE FUNCTIONS WITH FILE LEVEL SCOPE
 ******************************************************************************/

static uint16_t crc16(const uint8_t *data, uint32_t length);

/*******************************************************************************
 * STATIC VARIABLES AND CONST VARIABLES WITH FILE LEVEL SCOPE
 ******************************************************************************/

static bool needs_upgrade = false;

/*******************************************************************************
 * GLOBAL FUNCTION DEFINITIONS
 ******************************************************************************/

bool flash_storage_INIT(void)
{
    return flash_INIT();
}

bool loadUsersFromFlash(user_t *users, uint8_t *users_cant)
{
    const flash_database_t *database = (const flash_database_t *)flash_DataSector();

    needs_upgrade = false;

    if((users == NULL) || (users_cant == NULL) || (database->magic != FLASH_DB_MAGIC))
    {
        return false;
    }

    if(database->version == FLASH_DB_VERSION)
    {
        if(database->users_cant >= USERS_IN_SYSTEM_MAX)
        {
            return false;
        }

        if(crc16((const uint8_t *)database->users, sizeof(database->users)) != database->crc)
        {
            return false;
        }

        memcpy(users, database->users, sizeof(database->users));
        *users_cant = database->users_cant;
        return true;
    }

    if(database->version == FLASH_DB_VERSION_1)
    {
        const flash_database_v1_t *old = (const flash_database_v1_t *)flash_DataSector();

        if(old->users_cant >= USERS_IN_SYSTEM_MAX)
        {
            return false;
        }

        memset(users, 0xFF, USERS_IN_SYSTEM_MAX * sizeof(user_t));
        for(uint8_t i = 0; i <= old->users_cant; i++)
        {
            memcpy(users[i].id, old->users[i].id, USER_ID_LENGTH);
            memcpy(users[i].password, old->users[i].password, USER_PASSWORD_MAX);
            users[i].password_length = old->users[i].password_length;
            users[i].floor = USER_FLOOR_NONE;
        }
        *users_cant = old->users_cant;
        needs_upgrade = true;
        return true;
    }

    return false;
}

bool flash_storage_NeedsUpgrade(void)
{
    return needs_upgrade;
}

bool saveUsersToFlash(const user_t *users, uint8_t users_cant)
{
    /* static: 168 bytes kept off the task stack. Only the application task
     * saves the database, and the flash driver serializes the writes. */
    static flash_database_t database;

    if((users == NULL) || (users_cant >= USERS_IN_SYSTEM_MAX))
    {
        return false;
    }

    /* Unused slots stay at the erased value 0xFF */
    memset(&database, 0xFF, sizeof(database));
    memcpy(database.users, users, ((uint32_t)users_cant + 1U) * sizeof(user_t));

    database.magic      = FLASH_DB_MAGIC;
    database.version    = FLASH_DB_VERSION;
    database.users_cant = users_cant;
    database.crc        = crc16((const uint8_t *)database.users, sizeof(database.users));

    if(!flash_WriteDataSector(&database, sizeof(database)))
    {
        return false;
    }

    needs_upgrade = false;
    return true;
}

/*******************************************************************************
 * LOCAL FUNCTION DEFINITIONS
 ******************************************************************************/

/**
 * @brief CRC-16/CCITT-FALSE (poly 0x1021, init 0xFFFF).
 */
static uint16_t crc16(const uint8_t *data, uint32_t length)
{
    uint16_t crc = 0xFFFFU;

    for(uint32_t i = 0; i < length; i++)
    {
        crc ^= (uint16_t)((uint16_t)data[i] << 8);
        for(uint8_t bit = 0; bit < 8U; bit++)
        {
            crc = (crc & 0x8000U) ? (uint16_t)((crc << 1) ^ 0x1021U) : (uint16_t)(crc << 1);
        }
    }

    return crc;
}
