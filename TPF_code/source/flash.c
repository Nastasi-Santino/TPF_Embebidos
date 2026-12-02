/***************************************************************************//**
  @file     flash.c
  @brief    Program flash (FTFE) erase/program driver, RTOS aware
 ******************************************************************************/

/*******************************************************************************
 * INCLUDE HEADER FILES
 ******************************************************************************/

#include "flash.h"
#include "hardware.h"
#include "board.h"
#include "isr_os.h"
#include <string.h>

/*******************************************************************************
 * CONSTANT AND MACRO DEFINITIONS USING #DEFINE
 ******************************************************************************/

#define FTFE_CMD_PROGRAM_PHRASE   0x07U
#define FTFE_CMD_ERASE_SECTOR     0x09U

#define FTFE_ERROR_MASK  (FTFE_FSTAT_ACCERR_MASK | FTFE_FSTAT_FPVIOL_MASK | \
                          FTFE_FSTAT_RDCOLERR_MASK | FTFE_FSTAT_MGSTAT0_MASK)

#define FLASH_CMD_TIMEOUT_MS    500U    /**< Sector erase is < 115 ms worst case */
#define FLASH_LOCK_TIMEOUT_MS   2000U   /**< Another task writing for longer = error */

#define MS_TO_TICKS(ms)  ((OS_TICK)((((ms) * (uint32_t)OSCfg_TickRate_Hz) + 999U) / 1000U))

/*******************************************************************************
 * FUNCTION PROTOTYPES FOR PRIVATE FUNCTIONS WITH FILE LEVEL SCOPE
 ******************************************************************************/

static bool flashLaunchCommand(void);
static bool flashPrepare(uint8_t command, uint32_t address);
static bool flashEraseSector(uint32_t address);
static bool flashProgramPhrase(uint32_t address, const uint8_t data[FLASH_PHRASE_SIZE]);
static void flashInvalidateCache(void);

/* Interrupt vector (declared weak in the startup file) */
void FTFE_IRQHandler(void);

/*******************************************************************************
 * STATIC VARIABLES AND CONST VARIABLES WITH FILE LEVEL SCOPE
 ******************************************************************************/

static OS_MUTEX flashMutex;     /**< Exclusive access to the FTFE (shared resource) */
static OS_SEM   flashDoneSem;   /**< Posted by FTFE_IRQHandler on command complete */

/*******************************************************************************
 * GLOBAL FUNCTION DEFINITIONS
 ******************************************************************************/

bool flash_INIT(void)
{
    OS_ERR err;

    OSMutexCreate(&flashMutex, "Flash", &err);
    if(err != OS_ERR_NONE)
    {
        return false;
    }

    OSSemCreate(&flashDoneSem, "Flash done", (OS_SEM_CTR)0, &err);
    if(err != OS_ERR_NONE)
    {
        return false;
    }

    FTFE->FCNFG &= (uint8_t)~FTFE_FCNFG_CCIE_MASK;

    NVIC_SetPriority(FTFE_IRQn, IRQ_PRIO_FLASH);
    NVIC_ClearPendingIRQ(FTFE_IRQn);
    NVIC_EnableIRQ(FTFE_IRQn);

    return true;
}

bool flash_WriteDataSector(const void *data, uint32_t length)
{
    const uint8_t *src = (const uint8_t *)data;
    uint8_t phrase[FLASH_PHRASE_SIZE];
    OS_ERR err;
    bool ok;

    if((data == (const void *)0) || (length == 0U) || (length > FLASH_SECTOR_SIZE))
    {
        return false;
    }

    OSMutexPend(&flashMutex, MS_TO_TICKS(FLASH_LOCK_TIMEOUT_MS), OS_OPT_PEND_BLOCKING,
                (CPU_TS *)0, &err);
    if(err != OS_ERR_NONE)
    {
        return false;
    }

    ok = flashEraseSector(FLASH_DATA_SECTOR);

    /* Every phrase except the first one */
    for(uint32_t offset = FLASH_PHRASE_SIZE; ok && (offset < length); offset += FLASH_PHRASE_SIZE)
    {
        uint32_t n = ((length - offset) < FLASH_PHRASE_SIZE) ? (length - offset) : FLASH_PHRASE_SIZE;

        memset(phrase, 0xFF, sizeof(phrase));
        memcpy(phrase, &src[offset], n);
        ok = flashProgramPhrase(FLASH_DATA_SECTOR + offset, phrase);
    }

    /* First phrase last: commit marker */
    if(ok)
    {
        uint32_t n = (length < FLASH_PHRASE_SIZE) ? length : FLASH_PHRASE_SIZE;

        memset(phrase, 0xFF, sizeof(phrase));
        memcpy(phrase, src, n);
        ok = flashProgramPhrase(FLASH_DATA_SECTOR, phrase);
    }

    flashInvalidateCache();

    OSMutexPost(&flashMutex, OS_OPT_POST_NONE, &err);

    return ok;
}

/*******************************************************************************
 * LOCAL FUNCTION DEFINITIONS
 ******************************************************************************/

/**
 * @brief Launches the command loaded in FCCOB and blocks the task until the
 *        command complete interrupt. Called with the mutex held.
 */
static bool flashLaunchCommand(void)
{
    OS_ERR err;

    OSSemSet(&flashDoneSem, (OS_SEM_CTR)0, &err);      /* discard any stale post */

    FTFE->FSTAT  = FTFE_FSTAT_CCIF_MASK;                /* launch: CCIF goes to 0 */
    FTFE->FCNFG |= FTFE_FCNFG_CCIE_MASK;                /* IRQ when CCIF returns to 1 */

    (void)OSSemPend(&flashDoneSem, MS_TO_TICKS(FLASH_CMD_TIMEOUT_MS), OS_OPT_PEND_BLOCKING,
                    (CPU_TS *)0, &err);

    FTFE->FCNFG &= (uint8_t)~FTFE_FCNFG_CCIE_MASK;     /* already off unless it timed out */

    if(err != OS_ERR_NONE)
    {
        return false;
    }

    return (FTFE->FSTAT & FTFE_ERROR_MASK) == 0U;
}

/**
 * @brief Loads the common part of a command. Returns false if the FTFE is busy.
 */
static bool flashPrepare(uint8_t command, uint32_t address)
{
    /* With the mutex and the semaphore a command can only be running here if
     * a previous one timed out: report the error instead of waiting. */
    if((FTFE->FSTAT & FTFE_FSTAT_CCIF_MASK) == 0U)
    {
        return false;
    }

    /* Clear previous errors (w1c). Never use |= on FSTAT: it would launch a command. */
    FTFE->FSTAT = FTFE_FSTAT_RDCOLERR_MASK | FTFE_FSTAT_ACCERR_MASK | FTFE_FSTAT_FPVIOL_MASK;

    FTFE->FCCOB0 = command;
    FTFE->FCCOB1 = (uint8_t)(address >> 16);
    FTFE->FCCOB2 = (uint8_t)(address >> 8);
    FTFE->FCCOB3 = (uint8_t)(address);

    return true;
}

static bool flashEraseSector(uint32_t address)
{
    if(address != FLASH_DATA_SECTOR)
    {
        return false;
    }

    if(!flashPrepare(FTFE_CMD_ERASE_SECTOR, address))
    {
        return false;
    }

    return flashLaunchCommand();
}

static bool flashProgramPhrase(uint32_t address, const uint8_t data[FLASH_PHRASE_SIZE])
{
    if(((address & (FLASH_PHRASE_SIZE - 1U)) != 0U) ||
       (address < FLASH_DATA_SECTOR) ||
       (address > (FLASH_DATA_SECTOR + FLASH_SECTOR_SIZE - FLASH_PHRASE_SIZE)))
    {
        return false;
    }

    if(!flashPrepare(FTFE_CMD_PROGRAM_PHRASE, address))
    {
        return false;
    }

    /* Byte order verified in TP1 (see report, section 10.4.1) */
    FTFE->FCCOB4 = data[3];
    FTFE->FCCOB5 = data[2];
    FTFE->FCCOB6 = data[1];
    FTFE->FCCOB7 = data[0];

    FTFE->FCCOB8 = data[7];
    FTFE->FCCOB9 = data[6];
    FTFE->FCCOBA = data[5];
    FTFE->FCCOBB = data[4];

    return flashLaunchCommand();
}

/**
 * @brief The flash controller caches flash reads: invalidate it so that the
 *        new content is read back correctly.
 */
static void flashInvalidateCache(void)
{
    FMC->PFB0CR |= FMC_PFB0CR_CINV_WAY_MASK | FMC_PFB0CR_S_B_INV_MASK;
}

/*******************************************************************************
 * INTERRUPT SERVICE ROUTINES
 ******************************************************************************/

/**
 * @brief FTFE command complete. CCIE is level sensitive (CCIF stays 1), so it
 *        is disabled here before signaling the waiting task.
 */
void FTFE_IRQHandler(void)
{
    OS_ERR err;

    ISR_OS_ENTER();

    FTFE->FCNFG &= (uint8_t)~FTFE_FCNFG_CCIE_MASK;
    (void)FTFE->FCNFG;                  /* read back: request removed before leaving */
    OSSemPost(&flashDoneSem, OS_OPT_POST_1, &err);

    ISR_OS_EXIT();
}
