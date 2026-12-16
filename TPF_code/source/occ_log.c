/***************************************************************************//**
  @file     occ_log.c
  @brief    Occupancy log in a ring of flash sectors (see occ_log.h)
 ******************************************************************************/

/*******************************************************************************
 * INCLUDE HEADER FILES
 ******************************************************************************/

#include "occ_log.h"
#include "crc16.h"
#include <string.h>

/*******************************************************************************
 * CONSTANT AND MACRO DEFINITIONS USING #DEFINE
 ******************************************************************************/

#define LOG_MAGIC           0x314C434FU     /**< "OCL1" in memory */
#define RECORD_TAG          0xA000U         /**< High nibble of the counts field (never 0xF) */
#define RECORD_TAG_MASK     0xF000U
#define PHRASES             (FLASH_SECTOR_SIZE / FLASH_PHRASE_SIZE)     /**< 512 */
#define NO_SECTOR           0xFFU

#define SECTOR_ADDR(s)      (OCCLOG_START + ((uint32_t)(s) * FLASH_SECTOR_SIZE))

_Static_assert((OCCLOG_SECTORS >= 2U) && (OCCLOG_SECTORS <= 4U), "2 to 4 sectors");
_Static_assert((OCCLOG_START + (OCCLOG_SECTORS * FLASH_SECTOR_SIZE)) <= 0x000FE000U,
               "the log would overlap the users database");

/*******************************************************************************
 * ENUMERATIONS AND STRUCTURES AND TYPEDEFS
 ******************************************************************************/

/** First phrase of a sector */
typedef struct
{
    uint32_t magic;
    uint16_t seq;
    uint16_t crc;           /**< CRC-16 of magic and seq */
} log_header_t;

/** Every other phrase: one state */
typedef struct
{
    uint16_t inside;
    uint16_t counts;        /**< floor 1 bits 0-3, floor 2 bits 4-7, floor 3 bits 8-11, tag bits 12-15 */
    uint16_t layout;
    uint16_t crc;           /**< CRC-16 of the 6 bytes above */
} log_record_t;

_Static_assert(sizeof(log_header_t) == FLASH_PHRASE_SIZE, "header must be one phrase");
_Static_assert(sizeof(log_record_t) == FLASH_PHRASE_SIZE, "record must be one phrase");

/*******************************************************************************
 * FUNCTION PROTOTYPES FOR PRIVATE FUNCTIONS WITH FILE LEVEL SCOPE
 ******************************************************************************/

static bool read_header(uint8_t sector, uint16_t *seq);
static bool record_valid(const log_record_t *r);
static bool phrase_erased(const uint8_t *p);
static uint8_t sectors_by_age(uint8_t order[OCCLOG_SECTORS]);
static bool newest_record(bool filter, uint16_t layout, log_record_t *out);
static bool start_sector(void);

/*******************************************************************************
 * STATIC VARIABLES AND CONST VARIABLES WITH FILE LEVEL SCOPE
 ******************************************************************************/

static occlog_info_t log_info = { NO_SECTOR, 0U, PHRASES, 0U, 0U, 0U, 0U };

/*******************************************************************************
 * GLOBAL FUNCTION DEFINITIONS
 ******************************************************************************/

void occlog_init(void)
{
    uint8_t order[OCCLOG_SECTORS];
    uint8_t valid = sectors_by_age(order);

    log_info.sector      = NO_SECTOR;
    log_info.next_phrase = PHRASES;             /* nothing yet: the first append starts a sector */

    if(valid != 0U)
    {
        uint8_t        s    = order[valid - 1U];                   /* the newest */
        const uint8_t *base = (const uint8_t *)flash_Ptr(SECTOR_ADDR(s));
        uint16_t       last = PHRASES - 1U;

        /* Last used phrase (0 = only the header): from the end, erased
         * phrases are skipped with a quick comparison */
        while((last > 0U) && phrase_erased(&base[(uint32_t)last * FLASH_PHRASE_SIZE]))
        {
            last--;
        }

        (void)read_header(s, &log_info.seq);
        log_info.sector = s;

        /* Skip one phrase: a program cut by a reset or a power loss may have
         * left it half programmed while it still reads as erased */
        log_info.next_phrase = ((uint32_t)last + 2U < PHRASES) ? (uint16_t)(last + 2U) : (uint16_t)PHRASES;
    }
}

bool occlog_latest_layout(uint16_t *layout)
{
    log_record_t r;

    if((layout == (uint16_t *)0) || !newest_record(false, 0U, &r))
    {
        return false;
    }

    *layout = r.layout;
    return true;
}

bool occlog_restore(uint16_t layout, occ_state_t *state)
{
    log_record_t r;

    if((state == (occ_state_t *)0) || !newest_record(true, layout, &r))
    {
        return false;
    }

    state->inside   = r.inside;
    state->count[0] = (uint8_t)(r.counts & 0x0FU);
    state->count[1] = (uint8_t)((r.counts >> 4) & 0x0FU);
    state->count[2] = (uint8_t)((r.counts >> 8) & 0x0FU);
    return true;
}

bool occlog_append(uint16_t layout, const occ_state_t *state)
{
    log_record_t r;

    if(state == (const occ_state_t *)0)
    {
        return false;
    }

    r.inside = state->inside;
    r.counts = (uint16_t)(((uint16_t)state->count[0] & 0x0FU) | (((uint16_t)state->count[1] & 0x0FU) << 4) |
                          (((uint16_t)state->count[2] & 0x0FU) << 8) | RECORD_TAG);
    r.layout = layout;
    r.crc    = crc16_ccitt((const uint8_t *)&r, 6U);

    /* Two attempts: a phrase that failed is never used again (it may be half
     * programmed), the record goes to the next one */
    for(uint8_t attempt = 0; attempt < 2U; attempt++)
    {
        uint32_t address;

        if((log_info.sector == NO_SECTOR) || (log_info.next_phrase >= PHRASES))
        {
            if(!start_sector())
            {
                return false;
            }
        }

        address = SECTOR_ADDR(log_info.sector) + ((uint32_t)log_info.next_phrase * FLASH_PHRASE_SIZE);
        log_info.next_phrase++;

        if(flash_ProgramPhrase(address, (const uint8_t *)&r))
        {
            log_info.appended++;
            return true;
        }

        log_info.write_errors++;
    }

    return false;
}

void occlog_get_info(occlog_info_t *out)
{
    if(out != (occlog_info_t *)0)
    {
        *out = log_info;
    }
}

/*******************************************************************************
 * LOCAL FUNCTION DEFINITIONS
 ******************************************************************************/

/**
 * @brief Header of a sector, if it is complete and intact.
 */
static bool read_header(uint8_t sector, uint16_t *seq)
{
    log_header_t h;

    memcpy(&h, flash_Ptr(SECTOR_ADDR(sector)), sizeof(h));

    if((h.magic != LOG_MAGIC) || (crc16_ccitt((const uint8_t *)&h, 6U) != h.crc))
    {
        return false;
    }

    *seq = h.seq;
    return true;
}

static bool record_valid(const log_record_t *r)
{
    return ((r->counts & RECORD_TAG_MASK) == RECORD_TAG) &&
           (crc16_ccitt((const uint8_t *)r, 6U) == r->crc);
}

static bool phrase_erased(const uint8_t *p)
{
    for(uint8_t i = 0; i < FLASH_PHRASE_SIZE; i++)
    {
        if(p[i] != 0xFFU)
        {
            return false;
        }
    }

    return true;
}

/**
 * @brief The sectors with a valid header, oldest first.
 * @return How many.
 */
static uint8_t sectors_by_age(uint8_t order[OCCLOG_SECTORS])
{
    uint16_t seq[OCCLOG_SECTORS];
    uint8_t  n = 0U;

    for(uint8_t s = 0; s < OCCLOG_SECTORS; s++)
    {
        uint16_t q;

        if(read_header(s, &q))
        {
            /* Insertion by age: a is older than b if (int16)(a - b) < 0
             * (the sequence numbers wrap around at 65536) */
            uint8_t k = n;

            while((k > 0U) && ((int16_t)(uint16_t)(q - seq[k - 1U]) < 0))
            {
                seq[k]   = seq[k - 1U];
                order[k] = order[k - 1U];
                k--;
            }
            seq[k]   = q;
            order[k] = s;
            n++;
        }
    }

    return n;
}

/**
 * @brief The newest valid record (optionally, the newest of one layout).
 *        Searched backwards (newest sector first, last phrase first), so it
 *        usually stops at the first record it checks.
 */
static bool newest_record(bool filter, uint16_t layout, log_record_t *out)
{
    uint8_t order[OCCLOG_SECTORS];
    uint8_t valid = sectors_by_age(order);

    for(uint8_t k = valid; k > 0U; k--)                 /* newest to oldest */
    {
        const uint8_t *base = (const uint8_t *)flash_Ptr(SECTOR_ADDR(order[k - 1U]));

        for(uint16_t p = PHRASES - 1U; p > 0U; p--)
        {
            const uint8_t *ph = &base[(uint32_t)p * FLASH_PHRASE_SIZE];
            log_record_t   r;

            if(phrase_erased(ph))
            {
                continue;
            }

            memcpy(&r, ph, sizeof(r));
            if(!record_valid(&r))
            {
                log_info.bad_phrases++;                     /* e.g. cut while it was programmed */
            } else if(!filter || (r.layout == layout))
            {
                *out = r;
                return true;
            } else
            {
                /* a record of another layout (an interrupted deletion): older ones may match */
            }
        }
    }

    return false;
}

/**
 * @brief Erases the next sector of the ring and writes its header. The
 *        sector in use (the one with the newest records) is never erased.
 */
static bool start_sector(void)
{
    uint8_t  target = (log_info.sector == NO_SECTOR) ? 0U : (uint8_t)((log_info.sector + 1U) % OCCLOG_SECTORS);
    uint16_t seq    = (log_info.sector == NO_SECTOR) ? 0U : (uint16_t)(log_info.seq + 1U);

    /* A sector that fails (worn out) is skipped: the next one is tried */
    for(uint8_t tries = 0; tries < (OCCLOG_SECTORS - 1U); tries++)
    {
        log_header_t h;

        h.magic = LOG_MAGIC;
        h.seq   = seq;
        h.crc   = crc16_ccitt((const uint8_t *)&h, 6U);

        if(flash_EraseSector(SECTOR_ADDR(target)) &&
           flash_ProgramPhrase(SECTOR_ADDR(target), (const uint8_t *)&h))
        {
            log_info.sector      = target;
            log_info.seq         = seq;
            log_info.next_phrase = 1U;
            log_info.rotations++;
            return true;
        }

        log_info.write_errors++;
        target = (uint8_t)((target + 1U) % OCCLOG_SECTORS);
        if((log_info.sector != NO_SECTOR) && (target == log_info.sector))
        {
            target = (uint8_t)((target + 1U) % OCCLOG_SECTORS);
        }
    }

    return false;
}
