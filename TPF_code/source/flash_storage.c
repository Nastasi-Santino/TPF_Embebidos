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
#define FLASH_DB_VERSION    5U             /**< v5: iteration 6 (hashed PINs) */
#define FLASH_DB_V4         4U             /**< iteration 5 */
#define FLASH_DB_V3         3U             /**< iteration 4 */
#define V3_USERS            10U            /**< Slots of a v3 database */

#if (PIN_KDF_ITERATIONS == 0U) || (PIN_KDF_ITERATIONS > 0xFFFFU)
#error "PIN_KDF_ITERATIONS must be 1..65535 (it is stored in 16 bits)"
#endif

/*******************************************************************************
 * ENUMERATIONS AND STRUCTURES AND TYPEDEFS
 ******************************************************************************/

/**
 * @brief Database image in a sector (v5): 784 bytes, 98 phrases.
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
    uint16_t kdf_iter;                      /**< PBKDF2 iterations of the hashes (v4: reserved 0xFFFF) */

    user_t   users[USERS_IN_SYSTEM_MAX];
} flash_database_t;

/**
 * @brief User of the formats v3 and v4 (PIN in clear), only read to migrate.
 */
typedef struct
{
    uint8_t id[USER_ID_LENGTH];
    uint8_t password[USER_PASSWORD_MAX];
    uint8_t password_length;
    uint8_t floor;
    uint8_t reserved;
} legacy_user_t;

/** Database image of iteration 5 (v4) */
typedef struct
{
    uint32_t      magic;
    uint8_t       version;
    uint8_t       users_cant;
    uint16_t      crc;
    uint16_t      seq;
    uint16_t      layout;
    uint8_t       brightness;
    uint8_t       color_mode;
    uint16_t      reserved;
    legacy_user_t users[USERS_IN_SYSTEM_MAX];
} flash_database_v4_t;

/** Database image of iteration 4 (v3) */
typedef struct
{
    uint32_t      magic;
    uint8_t       version;
    uint8_t       users_cant;
    uint16_t      crc;                      /**< CRC-16 of users[] */
    legacy_user_t users[V3_USERS];
} flash_database_v3_t;

/** Which copy holds the database in use */
typedef enum
{
    COPY_NONE = 0,
    COPY_A,
    COPY_B
} copy_t;

/* Compile-time layout checks */
_Static_assert(sizeof(user_t) == 48U, "user_t must be 48 bytes (6 phrases)");
_Static_assert(sizeof(legacy_user_t) == 16U, "legacy user_t must be 16 bytes");
_Static_assert(offsetof(flash_database_t, seq) == FLASH_PHRASE_SIZE, "header must be one phrase");
_Static_assert(offsetof(flash_database_t, users) == (2U * FLASH_PHRASE_SIZE), "settings must be one phrase");
_Static_assert(sizeof(flash_database_t) == 784U, "unexpected database size");
_Static_assert(sizeof(flash_database_v4_t) == 272U, "unexpected v4 size");
_Static_assert(sizeof(flash_database_t) <= FLASH_SECTOR_SIZE, "database larger than a sector");
_Static_assert((DB_SECTOR_A >= FLASH_DATA_START) && (DB_SECTOR_B >= FLASH_DATA_START), "outside the data region");

/*******************************************************************************
 * FUNCTION PROTOTYPES FOR PRIVATE FUNCTIONS WITH FILE LEVEL SCOPE
 ******************************************************************************/

static const flash_database_t *valid_copy(uint32_t address);
static const flash_database_v4_t *valid_v4(uint32_t address);
static bool valid_users(const user_t *users, uint8_t users_cant);
static bool valid_legacy(const legacy_user_t *users, uint8_t users_cant);
static void migrate_users(database_t *db, const legacy_user_t *old, uint8_t users_cant);
static bool blank(uint32_t address);

/*******************************************************************************
 * STATIC VARIABLES AND CONST VARIABLES WITH FILE LEVEL SCOPE
 ******************************************************************************/

/* Only the application task loads and saves (the flash driver serializes the
 * commands anyway) */
static copy_t    current = COPY_NONE;       /**< Copy in use (the next save writes the other one) */
static uint16_t  current_seq;
static db_info_t info;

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
        db->kdf_iter   = use->kdf_iter;
        info.found_version = FLASH_DB_VERSION;
        info.copy = (current == COPY_A) ? 'A' : 'B';
        info.seq  = current_seq;
        return DB_LOADED;
    }

    /* No v5 copy: the next save goes to B (or to the copy that does not hold
     * the old database), so the old one stays until the new one is complete */
    current     = COPY_NONE;
    current_seq = 0U;
    info.copy   = '-';

    /* Iteration 5 (v4): users and settings kept, PINs hashed now */
    {
        const flash_database_v4_t *va = valid_v4(DB_SECTOR_A);
        const flash_database_v4_t *vb = valid_v4(DB_SECTOR_B);
        const flash_database_v4_t *v4;

        if((va != (const flash_database_v4_t *)0) && (vb != (const flash_database_v4_t *)0))
        {
            v4 = ((int16_t)(uint16_t)(vb->seq - va->seq) > 0) ? vb : va;
        } else
        {
            v4 = (va != (const flash_database_v4_t *)0) ? va : vb;
        }

        if(v4 != (const flash_database_v4_t *)0)
        {
            migrate_users(db, v4->users, v4->users_cant);
            db->layout     = v4->layout;
            db->brightness = v4->brightness;
            db->color_mode = v4->color_mode;
            info.found_version = FLASH_DB_V4;
            info.settings_kept = true;
            /* The save must not overwrite the v4 copy before the v5 one exists */
            current = (v4 == va) ? COPY_A : COPY_B;
            current_seq = v4->seq;
            return DB_MIGRATED;
        }
    }

    /* Iteration 4 (v3, sector A): keep its users */
    {
        const flash_database_v3_t *v3 = (const flash_database_v3_t *)flash_Ptr(DB_SECTOR_A);

        if((v3->magic == FLASH_DB_MAGIC) && (v3->version == FLASH_DB_V3) && (v3->users_cant < V3_USERS) &&
           (crc16_ccitt((const uint8_t *)v3->users, sizeof(v3->users)) == v3->crc) &&
           valid_legacy(v3->users, v3->users_cant))
        {
            migrate_users(db, v3->users, v3->users_cant);
            info.found_version = FLASH_DB_V3;
            current = COPY_A;                   /* write B first, then A can be scrubbed */
            return DB_MIGRATED;
        }
    }

    info.found_version = 0U;
    return DB_NONE;
}

bool storage_save(const database_t *db)
{
    /* static: 784 bytes kept off the task stack (only the application task saves) */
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
    image.kdf_iter   = db->kdf_iter;
    image.crc        = crc16_ccitt((const uint8_t *)&image.seq,
                                   (uint32_t)(sizeof(image) - offsetof(flash_database_t, seq)));

    if(!flash_WriteSector(target, &image, sizeof(image)))
    {
        return false;                       /* the copy in use is intact */
    }

    current     = (target == DB_SECTOR_A) ? COPY_A : COPY_B;
    current_seq = seq;
    info.copy   = (current == COPY_A) ? 'A' : 'B';
    info.seq    = seq;
    info.saves++;
    return true;
}

uint32_t storage_scrub(void)
{
    static const uint32_t sectors[2] = { DB_SECTOR_A, DB_SECTOR_B };
    uint32_t erased = 0U;

    /* Only with a v5 copy in use (never leave the system without a database) */
    if((current == COPY_NONE) || (valid_copy((current == COPY_A) ? DB_SECTOR_A : DB_SECTOR_B) ==
                                  (const flash_database_t *)0))
    {
        return 0U;
    }

    for(uint32_t i = 0; i < 2U; i++)
    {
        uint32_t s = sectors[i];

        if((s == ((current == COPY_A) ? DB_SECTOR_A : DB_SECTOR_B)) ||
           (valid_copy(s) != (const flash_database_t *)0) || blank(s))
        {
            continue;               /* the copy in use, the older v5 copy, or empty */
        }
        if(flash_EraseSector(s))
        {
            erased++;
        }
    }
    info.scrubbed += erased;
    return erased;
}

void storage_get_info(db_info_t *out)
{
    if(out != (db_info_t *)0)
    {
        *out = info;
    }
}

/*******************************************************************************
 * LOCAL FUNCTION DEFINITIONS
 ******************************************************************************/

/**
 * @brief The v5 copy at `address`, or NULL if it is not complete and intact.
 */
static const flash_database_t *valid_copy(uint32_t address)
{
    const flash_database_t *db = (const flash_database_t *)flash_Ptr(address);

    if((db->magic != FLASH_DB_MAGIC) || (db->version != FLASH_DB_VERSION) ||
       (db->users_cant >= USERS_IN_SYSTEM_MAX) || (db->kdf_iter == 0U) || (db->kdf_iter == 0xFFFFU))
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
 * @brief The v4 copy (iteration 5) at `address`, or NULL.
 */
static const flash_database_v4_t *valid_v4(uint32_t address)
{
    const flash_database_v4_t *db = (const flash_database_v4_t *)flash_Ptr(address);

    if((db->magic != FLASH_DB_MAGIC) || (db->version != FLASH_DB_V4) ||
       (db->users_cant >= USERS_IN_SYSTEM_MAX))
    {
        return (const flash_database_v4_t *)0;
    }
    if(crc16_ccitt((const uint8_t *)&db->seq, (uint32_t)(sizeof(*db) - offsetof(flash_database_v4_t, seq))) != db->crc)
    {
        return (const flash_database_v4_t *)0;
    }
    if(!valid_legacy(db->users, db->users_cant))
    {
        return (const flash_database_v4_t *)0;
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

        if(u->floor > USER_FLOOR_MAX)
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

static bool valid_legacy(const legacy_user_t *users, uint8_t users_cant)
{
    for(uint8_t i = 0; i <= users_cant; i++)
    {
        const legacy_user_t *u = &users[i];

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
        for(uint8_t k = 0; k < u->password_length; k++)
        {
            if(u->password[k] > 9U)
            {
                return false;
            }
        }
    }

    return true;
}

/**
 * @brief v3/v4 users -> v5: a new salt and the hash of each PIN.
 */
static void migrate_users(database_t *db, const legacy_user_t *old, uint8_t users_cant)
{
    memset(db->users, 0xFF, sizeof(db->users));
    db->users_cant = users_cant;
    db->kdf_iter   = (uint16_t)PIN_KDF_ITERATIONS;

    for(uint8_t i = 0; i <= users_cant; i++)
    {
        user_t *u = &db->users[i];

        memcpy(u->id, old[i].id, USER_ID_LENGTH);
        u->floor = old[i].floor;
        (void)pin_new_salt(u->salt);
        pin_hash(old[i].password, old[i].password_length, u->id, u->salt, db->kdf_iter, u->hash);
    }
}

/**
 * @brief true if the whole sector reads 0xFF.
 */
static bool blank(uint32_t address)
{
    const uint32_t *p = (const uint32_t *)flash_Ptr(address);

    for(uint32_t i = 0; i < (FLASH_SECTOR_SIZE / 4U); i++)
    {
        if(p[i] != 0xFFFFFFFFU)
        {
            return false;
        }
    }
    return true;
}
