/***************************************************************************//**
  @file     flash_storage.c
  @brief    Non-volatile user database and settings (two copies, A and B)
 ******************************************************************************/

/*******************************************************************************
 * INCLUDE HEADER FILES
 ******************************************************************************/

#include "flash_storage.h"
#include "flash.h"
#include "crc16.h"
#include <string.h>
#include <stddef.h>

/*******************************************************************************
 * CONSTANT AND MACRO DEFINITIONS USING #DEFINE
 ******************************************************************************/

#define FLASH_DB_MAGIC      0x55444231U    /**< "1BDU" in memory, same as TP1 */
#define FLASH_DB_VERSION    4U             /**< v4: iteration 5. v3 iteration 4, v2 iterations 1-3, v1 TP1 */
#define FLASH_DB_V3         3U
#define V3_USERS            10U            /**< Slots of a v3 database */

/*******************************************************************************
 * ENUMERATIONS AND STRUCTURES AND TYPEDEFS
 ******************************************************************************/

/**
 * @brief Database image in a sector (v4): 272 bytes, 34 phrases.
 */
typedef struct
{
    /* Phrase 0: commit marker, programmed last by flash_WriteSector() */
    uint32_t magic;
    uint8_t  version;
    uint8_t  users_cant;
    uint16_t crc;                           /**< CRC-16 of everything after this phrase */

    /* Phrase 1 */
    uint16_t seq;                           /**< Save counter: the newer copy has the larger one (mod 2^16) */
    uint16_t layout;                        /**< Slot layout generation (occ_log.h) */
    uint8_t  brightness;
    uint8_t  color_mode;
    uint16_t reserved;                      /**< 0xFFFF */

    user_t   users[USERS_IN_SYSTEM_MAX];
} flash_database_t;

/**
 * @brief Database image of iteration 4 (v3), only read for the conversion.
 */
typedef struct
{
    uint32_t magic;
    uint8_t  version;
    uint8_t  users_cant;
    uint16_t crc;                           /**< CRC-16 of users[] */
    user_t   users[V3_USERS];
} flash_database_v3_t;

/** Which copy holds the database in use */
typedef enum
{
    COPY_NONE = 0,
    COPY_A,
    COPY_B
} copy_t;

/* Compile-time layout checks */
_Static_assert(sizeof(user_t) == 16U, "user_t must be 16 bytes");
_Static_assert(offsetof(flash_database_t, seq) == FLASH_PHRASE_SIZE, "header must be one phrase");
_Static_assert(offsetof(flash_database_t, users) == (2U * FLASH_PHRASE_SIZE), "settings must be one phrase");
_Static_assert(sizeof(flash_database_t) == 272U, "unexpected database size");
_Static_assert(sizeof(flash_database_t) <= FLASH_SECTOR_SIZE, "database larger than a sector");
_Static_assert((DB_SECTOR_A >= FLASH_DATA_START) && (DB_SECTOR_B >= FLASH_DATA_START), "outside the data region");

/*******************************************************************************
 * FUNCTION PROTOTYPES FOR PRIVATE FUNCTIONS WITH FILE LEVEL SCOPE
 ******************************************************************************/

static const flash_database_t *valid_copy(uint32_t address);
static bool valid_users(const user_t *users, uint8_t users_cant);

/*******************************************************************************
 * STATIC VARIABLES AND CONST VARIABLES WITH FILE LEVEL SCOPE
 ******************************************************************************/

/* Only the application task loads and saves (the flash driver serializes the
 * commands anyway) */
static copy_t   current = COPY_NONE;        /**< Copy in use (the next save writes the other one) */
static uint16_t current_seq;

/*******************************************************************************
 * GLOBAL FUNCTION DEFINITIONS
 ******************************************************************************/

bool flash_storage_INIT(void)
{
    return flash_INIT();
}

db_load_t storage_load(database_t *db)
{
    const flash_database_t *a;
    const flash_database_t *b;
    const flash_database_t *use;

    if(db == (database_t *)0)
    {
        return DB_NONE;
    }

    a = valid_copy(DB_SECTOR_A);
    b = valid_copy(DB_SECTOR_B);

    if((a != (const flash_database_t *)0) && (b != (const flash_database_t *)0))
    {
        use = ((int16_t)(uint16_t)(b->seq - a->seq) > 0) ? b : a;
    } else
    {
        use = (a != (const flash_database_t *)0) ? a : b;
    }

    if(use != (const flash_database_t *)0)
    {
        current     = (use == a) ? COPY_A : COPY_B;
        current_seq = use->seq;

        memcpy(db->users, use->users, sizeof(db->users));
        db->users_cant = use->users_cant;
        db->layout     = use->layout;
        db->brightness = use->brightness;
        db->color_mode = use->color_mode;
        return DB_LOADED;
    }

    /* No v4 copy: the next save goes to B, so A (the old database, if any)
     * stays until the new one is complete */
    current     = COPY_NONE;
    current_seq = 0U;

    /* Database of iteration 4 (v3, sector A): keep its users */
    {
        const flash_database_v3_t *v3 = (const flash_database_v3_t *)flash_Ptr(DB_SECTOR_A);

        if((v3->magic == FLASH_DB_MAGIC) && (v3->version == FLASH_DB_V3) && (v3->users_cant < V3_USERS) &&
           (crc16_ccitt((const uint8_t *)v3->users, sizeof(v3->users)) == v3->crc) &&
           valid_users(v3->users, v3->users_cant))
        {
            memset(db->users, 0xFF, sizeof(db->users));
            memcpy(db->users, v3->users, ((uint32_t)v3->users_cant + 1U) * sizeof(user_t));
            db->users_cant = v3->users_cant;
            return DB_CONVERTED;
        }
    }

    return DB_NONE;
}

bool storage_save(const database_t *db)
{
    /* static: 272 bytes kept off the task stack (only the application task saves) */
    static flash_database_t image;
    uint32_t target;
    uint16_t seq;

    if((db == (const database_t *)0) || (db->users_cant >= USERS_IN_SYSTEM_MAX))
    {
        return false;
    }

    /* The copy NOT in use: the database in use is never erased */
    target = (current == COPY_B) ? DB_SECTOR_A : DB_SECTOR_B;
    seq    = (uint16_t)(current_seq + 1U);

    /* Unused slots stay at the erased value 0xFF */
    memset(&image, 0xFF, sizeof(image));
    memcpy(image.users, db->users, ((uint32_t)db->users_cant + 1U) * sizeof(user_t));

    image.magic      = FLASH_DB_MAGIC;
    image.version    = FLASH_DB_VERSION;
    image.users_cant = db->users_cant;
    image.seq        = seq;
    image.layout     = db->layout;
    image.brightness = db->brightness;
    image.color_mode = db->color_mode;
    image.crc        = crc16_ccitt((const uint8_t *)&image.seq,
                                   (uint32_t)(sizeof(image) - offsetof(flash_database_t, seq)));

    if(!flash_WriteSector(target, &image, sizeof(image)))
    {
        return false;                       /* the copy in use is intact */
    }

    current     = (target == DB_SECTOR_A) ? COPY_A : COPY_B;
    current_seq = seq;
    return true;
}

/*******************************************************************************
 * LOCAL FUNCTION DEFINITIONS
 ******************************************************************************/

/**
 * @brief The v4 copy at `address`, or NULL if it is not complete and intact.
 */
static const flash_database_t *valid_copy(uint32_t address)
{
    const flash_database_t *db = (const flash_database_t *)flash_Ptr(address);

    if((db->magic != FLASH_DB_MAGIC) || (db->version != FLASH_DB_VERSION) ||
       (db->users_cant >= USERS_IN_SYSTEM_MAX))
    {
        return (const flash_database_t *)0;
    }

    if(crc16_ccitt((const uint8_t *)&db->seq, (uint32_t)(sizeof(*db) - offsetof(flash_database_t, seq))) != db->crc)
    {
        return (const flash_database_t *)0;
    }

    if(!valid_users(db->users, db->users_cant))
    {
        return (const flash_database_t *)0;
    }

    return db;
}

/**
 * @brief Sanity of the users of an image whose CRC is correct (a CRC only
 *        proves that the image is the one that was written).
 */
static bool valid_users(const user_t *users, uint8_t users_cant)
{
    for(uint8_t i = 0; i <= users_cant; i++)
    {
        const user_t *u = &users[i];

        if((u->password_length < 4U) || (u->password_length > USER_PASSWORD_MAX) ||
           (u->floor > USER_FLOOR_MAX))
        {
            return false;
        }

        for(uint8_t k = 0; k < USER_ID_LENGTH; k++)
        {
            if(u->id[k] > 9U)
            {
                return false;
            }
        }
    }

    return true;
}
